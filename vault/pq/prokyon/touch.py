"""Optional owner receipt protection using a local USB WebAuthn PRF.

The receipt's outer Argon2id/AES-GCM layer authenticates all inputs before
a device is contacted on restore. V3 fixes presence-only operation. V4
requires built-in verification and separately enrolled main and spare keys.
Recovery credentials never use this provider.
"""
import time
from contextlib import contextmanager
from secrets import token_bytes

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .providers import array, decode, encode, fixed, require

MAGIC = b"Prokyon-Key\x00\x03"
VERIFIED_MAGIC = b"Prokyon-Key\x00\x04"
RP = "prokyon.invalid"
ORIGIN = "https://" + RP
SLOTS = ("main", "spare")


class TouchUnavailable(Exception):
    """Device operation was unavailable, cancelled or refused."""


class TouchPolicy(TouchUnavailable):
    """The device requires a different user-verification policy."""


def _check_profile(info, registering):
    # Version 3 always uses the PRF without user verification. Changing UV
    # policy can change the output. Never retry a different profile.
    configured = any(info.options.get(k) for k in ("clientPin", "uv", "bioEnroll"))
    if info.options.get("alwaysUv") or (
        registering and configured and not info.options.get("makeCredUvNotRqd")
    ):
        raise TouchPolicy


@contextmanager
def _device():
    from fido2.hid import CtapHidDevice

    devices = []
    try:
        for device in CtapHidDevice.list_devices():
            devices.append(device)
            require(len(devices) == 1)
        require(len(devices) == 1)
        yield devices[0]
    finally:
        for device in devices:
            device.close()


def _different(first, second):
    require(first.credential_id and second.credential_id)
    require(first.credential_id != second.credential_id and first.public_key != second.public_key)


def _verified(data):
    # Require a device-bound credential. Never accept a syncable passkey.
    if (not data.is_user_present() or not data.is_user_verified()
            or data.is_backup_eligible() or data.is_backed_up()):
        raise TouchPolicy


@contextmanager
def _session(*, verified, registering=False):
    # Import on demand. Opening the independent recovery credential must
    # work even if device support or its Python package isn't available.
    try:
        from fido2.client import DefaultClientDataCollector, Fido2Client, UserInteraction
        from fido2.ctap2.extensions import HmacSecretExtension
        from fido2.server import Fido2Server, reject_cross_origin
        from fido2.webauthn import PublicKeyCredentialRpEntity, UserVerificationRequirement

        class Interaction(UserInteraction):
            # The client may request PIN after a blocked built-in verification.
            # Never collect a PIN or switch profiles, including on a late retry.
            def request_pin(self, permissions, rp_id):
                raise TouchPolicy

            def request_uv(self, permissions, rp_id):
                if verified and rp_id == RP:
                    return True
                raise TouchPolicy

        server = Fido2Server(PublicKeyCredentialRpEntity(id=RP, name="Prokyon Vault"),
                             timeout=45000, verify_top_origin=reject_cross_origin,
                             verify_origin=lambda origin: origin == ORIGIN)
        with _device() as device:
            client = Fido2Client(device, DefaultClientDataCollector(ORIGIN),
                                 user_interaction=Interaction(), extensions=[HmacSecretExtension()])
            require("hmac-secret" in client.info.extensions)
            if verified:
                if client.info.options.get("uv") is not True:
                    raise TouchPolicy
                uv = UserVerificationRequirement.REQUIRED
            else:
                _check_profile(client.info, registering)
                uv = UserVerificationRequirement.DISCOURAGED
            yield server, client, uv
    except TouchPolicy:
        raise
    except Exception:
        # No device identifiers or library diagnostics cross the helper boundary.
        raise TouchUnavailable from None


def _register(server, client, uv, *, label, exclude=None):
    from fido2.webauthn import (
        AttestedCredentialData, PublicKeyCredentialUserEntity, ResidentKeyRequirement,
        UserVerificationRequirement,
    )

    previous = AttestedCredentialData(exclude) if exclude is not None else None
    options, state = server.register_begin(
        PublicKeyCredentialUserEntity(id=token_bytes(32), name="Prokyon Vault"),
        credentials=[previous] if previous else None,
        resident_key_requirement=ResidentKeyRequirement.DISCOURAGED,
        user_verification=uv, extensions={"prf": {}},
    )
    print("T " + label + "register", flush=True)
    registration = client.make_credential(options.public_key)
    data = server.register_complete(state, registration)
    require(data.credential_data is not None)
    require(registration.client_extension_results.prf.enabled is True)
    if uv == UserVerificationRequirement.REQUIRED:
        _verified(data)
        require(data.credential_data.credential_id)
        if previous:
            _different(previous, data.credential_data)
    return bytes(data.credential_data)


def _assertion(server, client, uv, entries, step):
    from fido2.utils import websafe_encode
    from fido2.webauthn import AttestedCredentialData, UserVerificationRequirement

    records = []
    for credential, salt in entries:
        require(type(credential) is bytes and 0 < len(credential) <= 2048)
        records.append(AttestedCredentialData(credential))
    if len(records) == 2:
        _different(*records)
        prf = {"evalByCredential": {
            websafe_encode(record.credential_id): {"first": entry[1]}
            for record, entry in zip(records, entries, strict=True)
        }}
    else:
        require(len(records) == 1)
        prf = {"eval": {"first": entries[0][1]}}
    options, state = server.authenticate_begin(
        records, user_verification=uv, extensions={"prf": prf},
    )
    print("T " + step, flush=True)
    response = client.get_assertion(options.public_key).get_response(0)
    # Verifies signature, origin, RP, fresh challenge, presence and required UV.
    matched = server.authenticate_complete(state, records, response)
    if uv == UserVerificationRequirement.REQUIRED:
        _verified(response.response.authenticator_data)
    elif response.response.authenticator_data.is_user_verified():
        raise TouchPolicy
    return bytes(matched), fixed(response.client_extension_results.prf.results.first, 32)


def _enroll(payload, prefix, *, verified, label="", exclude=None):
    salt, nonce = token_bytes(32), token_bytes(12)
    with _session(verified=verified, registering=True) as session:
        credential = _register(*session, label=label, exclude=exclude)
        _, key = _assertion(*session, [(credential, salt)], label + "protect")
    body = AESGCM(key).encrypt(nonce, payload, prefix)
    return [credential, salt, nonce, body]


def protect(payload, prefix):
    return encode(_enroll(payload, prefix, verified=False))


def recover(payload, prefix):
    credential, salt, nonce, body = array(decode(payload, 4096), 4)
    fixed(nonce, 12)
    require(type(body) is bytes and len(body) >= 16)
    fixed(salt, 32)
    with _session(verified=False) as session:
        _, key = _assertion(*session, [(credential, salt)], "verify")
    return AESGCM(key).decrypt(nonce, body, prefix)


def wait_swap(*, back=False):
    """Observe disconnection before accepting exactly one replacement."""
    try:
        from fido2.hid import list_descriptors

        print("T swap-back" if back else "T swap", flush=True)
        deadline = time.monotonic() + 45
        removed = False
        while time.monotonic() < deadline:
            count = len(list_descriptors())
            require(count <= 1)
            if count == 0:
                removed = True
            elif removed:
                return
            time.sleep(0.1)
    except Exception:
        raise TouchUnavailable from None
    raise TouchUnavailable


def protect_verified(payload, prefix):
    main = _enroll(payload, prefix + b"main", verified=True, label="main-")
    wait_swap()
    # WebAuthn excludes the first credential even if the same device was
    # unplugged and reinserted. Also require distinct IDs and public keys.
    spare = _enroll(payload, prefix + b"spare", verified=True, label="spare-", exclude=main[0])
    return encode([main, spare])


def recover_verified(payload, prefix, *, slot=None):
    rows = array(decode(payload, 4096), 2)
    entries = []
    for row in rows:
        credential, salt, nonce, body = array(row, 4)
        require(type(credential) is bytes and 0 < len(credential) <= 2048)
        fixed(nonce, 12)
        require(type(body) is bytes and len(body) >= 16)
        entries.append((credential, fixed(salt, 32)))
    require(entries[0][0] != entries[1][0])
    with _session(verified=True) as session:
        if slot is None:
            # Only the authenticated credential determines which wrap to open.
            matched, key = _assertion(*session, entries, "verified")
            slot = next(i for i, row in enumerate(rows) if row[0] == matched)
        else:
            # Seal-time readback tests each device separately, with no fallback.
            require(slot in (0, 1))
            _, key = _assertion(*session, [entries[slot]], SLOTS[slot] + "-verify")
    _, _, nonce, body = rows[slot]
    return AESGCM(key).decrypt(nonce, body, prefix + SLOTS[slot].encode("ascii"))
