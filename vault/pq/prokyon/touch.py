"""Optional owner receipt protection using a local USB WebAuthn PRF.

The receipt's outer Argon2id/AES-GCM layer authenticates all inputs before
a device is contacted. No account, web server, PIN collection or resident
credential is required. Recovery credentials never use this provider.
"""
from contextlib import contextmanager
from secrets import token_bytes

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .providers import array, decode, encode, fixed, require

MAGIC = b"Prokyon-Key\x00\x03"
RP = "prokyon.invalid"
ORIGIN = "https://" + RP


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


def _request(credential, salt, step):
    # Import on demand. Opening the independent recovery credential must
    # work even if device support or its Python package isn't available.
    from fido2.client import DefaultClientDataCollector, Fido2Client, UserInteraction
    from fido2.ctap2.extensions import HmacSecretExtension
    from fido2.server import Fido2Server, reject_cross_origin
    from fido2.webauthn import (
        AttestedCredentialData, PublicKeyCredentialRpEntity,
        PublicKeyCredentialUserEntity, ResidentKeyRequirement, UserVerificationRequirement,
    )

    class TouchOnly(UserInteraction):
        # Some keys only report the extra requirement after a request. The
        # client must not retry this credential with another PRF profile.
        def request_pin(self, permissions, rp_id):
            raise TouchPolicy

        def request_uv(self, permissions, rp_id):
            raise TouchPolicy

    server = Fido2Server(PublicKeyCredentialRpEntity(id=RP, name="Prokyon Vault"),
                         timeout=45000, verify_top_origin=reject_cross_origin,
                         verify_origin=lambda origin: origin == ORIGIN)
    with _device() as device:
        client = Fido2Client(device, DefaultClientDataCollector(ORIGIN),
                             user_interaction=TouchOnly(), extensions=[HmacSecretExtension()])
        require("hmac-secret" in client.info.extensions)
        _check_profile(client.info, credential is None)
        uv = UserVerificationRequirement.DISCOURAGED
        if credential is None:
            options, state = server.register_begin(
                PublicKeyCredentialUserEntity(id=token_bytes(32), name="Prokyon Vault"),
                resident_key_requirement=ResidentKeyRequirement.DISCOURAGED,
                user_verification=uv, extensions={"prf": {}},
            )
            print("T register", flush=True)
            registration = client.make_credential(options.public_key)
            data = server.register_complete(state, registration)
            require(data.credential_data is not None)
            require(registration.client_extension_results.prf.enabled is True)
            credential = bytes(data.credential_data)
        require(type(credential) is bytes and 0 < len(credential) <= 2048)
        record = AttestedCredentialData(credential)
        options, state = server.authenticate_begin(
            [record], user_verification=uv, extensions={"prf": {"eval": {"first": salt}}},
        )
        print("T " + step, flush=True)
        response = client.get_assertion(options.public_key).get_response(0)
        # Verifies signature, origin, RP, fresh challenge and user presence.
        server.authenticate_complete(state, [record], response)
        if response.response.authenticator_data.is_user_verified():
            raise TouchPolicy
        return credential, fixed(response.client_extension_results.prf.results.first, 32)


def _touch(credential, salt, step):
    try:
        return _request(credential, salt, step)
    except TouchPolicy:
        raise
    except Exception:
        # No device identifiers or library diagnostics cross the helper boundary.
        raise TouchUnavailable from None


def protect(payload, prefix):
    salt, nonce = token_bytes(32), token_bytes(12)
    credential, key = _touch(None, salt, "protect")
    body = AESGCM(key).encrypt(nonce, payload, prefix)
    return encode([credential, salt, nonce, body])


def recover(payload, prefix):
    credential, salt, nonce, body = array(decode(payload, 4096), 4)
    fixed(nonce, 12)
    require(type(body) is bytes and len(body) >= 16)
    _, key = _touch(credential, fixed(salt, 32), "verify")
    return AESGCM(key).decrypt(nonce, body, prefix)
