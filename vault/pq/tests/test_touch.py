"""Exercise owner key wrapping and WebAuthn verification without opening HID."""
import os
from contextlib import ExitStack, nullcontext
from hashlib import sha256
from secrets import token_bytes
from tempfile import TemporaryFile
from types import SimpleNamespace

import pytest
from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from fido2.cose import ES256
from fido2.ctap import CtapError
from fido2.ctap2 import AssertionResponse, AttestationResponse, Info
from fido2.ctap2.pin import ClientPin, PinProtocolV1
from fido2.webauthn import AttestedCredentialData, AuthenticatorData

from prokyon import portable, streaming, touch
from prokyon.providers import Refused, decode, encode

PASSES = (b"disposable owner phrase", b"independent offline recovery phrase")
DATA = b"temporary owner document" * 1987


class FakeDevice:
    """Keep the real FIDO2 client, PRF adapter and server. No USB access."""
    device = None
    record = None

    def __init__(self, *, verified=False):
        options = {"uv": True, "alwaysUv": True} if verified else {}
        self.info = Info(["FIDO_2_1"], extensions=["hmac-secret"], pin_uv_protocols=[1],
                         options=options)
        self.secrets, self.challenges = {}, []
        self.flags = AuthenticatorData.FLAG.UP
        if verified:
            self.flags |= AuthenticatorData.FLAG.UV
        self.registration_flags = self.flags
        self.transport = token_bytes(32)

    def get_info(self):
        return self.info

    def client_pin(self, version, cmd, **kwargs):
        assert version == 1 and cmd == ClientPin.CMD.GET_TOKEN_USING_UV
        assert kwargs["permissions_rpid"] == touch.RP
        self.token = token_bytes(32)
        return {ClientPin.RESULT.PIN_UV_TOKEN: PinProtocolV1().encrypt(self.transport, self.token)}

    def check_uv_requested(self, challenge, options, args):
        if self.info.options.get("pinUvAuthToken"):
            assert args[:2] == (PinProtocolV1().authenticate(self.token, challenge), 1)
        elif self.info.options.get("uv"):
            assert options == {"uv": True}

    def make_credential(self, challenge, rp, user, types, exclude, extensions, options,
                        *args, **kwargs):
        if exclude and exclude[0]["id"] == self.record.credential_id:
            raise CtapError(CtapError.ERR.CREDENTIAL_EXCLUDED)
        self.check_uv_requested(challenge, options, args)
        assert extensions["hmac-secret"] is True
        self.signer = ec.generate_private_key(ec.SECP256R1())
        self.record = AttestedCredentialData.create(
            bytes(16), token_bytes(32), ES256.from_cryptography_key(self.signer.public_key()))
        self.rp_hash = sha256(rp["id"].encode()).digest()
        flags = AuthenticatorData.FLAG
        data = AuthenticatorData.create(self.rp_hash, self.registration_flags | flags.AT | flags.ED,
                                        0, self.record, {"hmac-secret": True})
        return AttestationResponse("none", data, {})

    def get_assertions(self, rp, challenge, credentials, extensions, options, *args, **kwargs):
        found = next((c for c in credentials if self.record and
                      c["id"] == self.record.credential_id), None)
        if found is None:
            raise CtapError(CtapError.ERR.NO_CREDENTIALS)
        if options == {"up": False}:  # Library credential selection pass.
            return [SimpleNamespace(credential=found)]
        self.check_uv_requested(challenge, options, args)
        request = extensions["hmac-secret"]
        protocol = PinProtocolV1()
        assert request[3] == protocol.authenticate(self.transport, request[2])
        salt = protocol.decrypt(self.transport, request[2])
        secret = self.secrets.setdefault(salt, token_bytes(32))
        self.challenges.append(challenge)
        reply = {"hmac-secret": protocol.encrypt(self.transport, secret)}
        data = AuthenticatorData.create(self.rp_hash, self.flags | AuthenticatorData.FLAG.ED,
                                        1, extensions=reply)
        sig = self.signer.sign(data + challenge, ec.ECDSA(hashes.SHA256()))
        return [AssertionResponse(found, data, sig)]


@pytest.fixture
def device(monkeypatch):
    client = FakeDevice()
    monkeypatch.setattr(touch, "_device", lambda: nullcontext(None))
    monkeypatch.setattr("fido2.hid.list_descriptors", lambda: pytest.fail("unexpected swap"))
    monkeypatch.setattr("fido2.client.Ctap2", lambda _: client)
    monkeypatch.setattr("fido2.ctap2.pin.ClientPin._get_shared_secret",
                        lambda _: ({}, client.transport))
    return client


def test_hardware_stream_and_offline_recovery(device, monkeypatch):
    with ExitStack() as stack:
        source, archive, owner, backup = [stack.enter_context(TemporaryFile()).fileno() for _ in range(4)]
        os.write(source, DATA)

        def progress(*_):
            pass

        streaming.seal_file(source, archive, (owner, backup), PASSES, progress, hardware=True)
        assert len(set(device.challenges)) == 2  # fresh assertion for readback
        assert os.pread(owner, 13, 0) == touch.MAGIC
        assert os.pread(backup, 13, 0) == streaming.KEY_MAGIC

        def restore(key, password):
            with TemporaryFile() as output:
                streaming.open_file(archive, output.fileno(), key, password, progress)
                assert os.pread(output.fileno(), len(DATA) + 1, 0) == DATA

        with pytest.raises(InvalidTag):
            restore(owner, PASSES[1])
        assert len(device.challenges) == 2
        restore(owner, PASSES[0])
        assert len(set(device.challenges)) == 3
        device.flags = AuthenticatorData.FLAG(0)
        with pytest.raises(touch.TouchUnavailable):
            restore(owner, PASSES[0])
        device.flags = AuthenticatorData.FLAG.UP
        device.secrets.clear()
        with pytest.raises(InvalidTag):
            restore(owner, PASSES[0])

        def disconnected():
            raise OSError("disconnected")

        monkeypatch.setattr(touch, "_device", disconnected)
        with pytest.raises(touch.TouchUnavailable):
            restore(owner, PASSES[0])
        restore(backup, PASSES[1])


def test_no_prf_no_receipt(device):
    device.info = Info(["FIDO_2_1"])
    with pytest.raises(touch.TouchUnavailable):
        touch.protect(b"sample", b"binding")
    assert not device.challenges


def test_device_verification_policy(device):
    device.info.options["clientPin"] = True
    with pytest.raises(touch.TouchPolicy):
        touch.protect(DATA[:8], b"binding")
    assert not device.challenges
    device.info.options["makeCredUvNotRqd"] = True
    protected = touch.protect(DATA[:8], b"binding")
    assert touch.recover(protected, b"binding") == DATA[:8]
    device.info.options["alwaysUv"] = True
    with pytest.raises(touch.TouchPolicy):
        touch.recover(protected, b"binding")
    device.info.options.clear()
    device.flags |= AuthenticatorData.FLAG.UV
    with pytest.raises(touch.TouchPolicy):
        touch.recover(protected, b"binding")


def test_late_verification_request(device, monkeypatch):
    protected = touch.protect(DATA[:8], b"binding")
    device.info.options["clientPin"] = True

    def needs_pin(*args, **kwargs):
        raise CtapError(CtapError.ERR.PUAT_REQUIRED)

    monkeypatch.setattr(device, "get_assertions", needs_pin)
    with pytest.raises(touch.TouchPolicy):
        touch.recover(protected, b"binding")


@pytest.fixture
def pair(monkeypatch):
    main, spare = FakeDevice(verified=True), FakeDevice(verified=True)
    bus = SimpleNamespace(main=main, spare=spare, active=main, clock=0, absent=False)

    def connected():
        if bus.active is None:
            raise OSError("disconnected")
        return nullcontext(bus.active)

    def descriptors():
        bus.absent = not bus.absent
        if bus.absent:
            return []
        bus.active = bus.spare if bus.active is bus.main else bus.main
        return [bus.active]

    def advance(seconds):
        bus.clock += seconds

    monkeypatch.setattr(touch, "_device", connected)
    monkeypatch.setattr(touch, "time", SimpleNamespace(monotonic=lambda: bus.clock, sleep=advance))
    monkeypatch.setattr("fido2.hid.list_descriptors", descriptors)
    monkeypatch.setattr("fido2.client.Ctap2", lambda device: device)
    monkeypatch.setattr("fido2.ctap2.pin.ClientPin._get_shared_secret",
                        lambda pin: ({}, pin.ctap.transport))
    return bus


def test_verified_devices_and_recovery(pair, capsys, monkeypatch):
    with ExitStack() as stack:
        def file(data=b""):
            fd = stack.enter_context(TemporaryFile()).fileno()
            os.write(fd, data)
            return fd

        source, archive, owner, backup = file(DATA), file(), file(), file()
        progress = streaming.Progress()
        hashes = streaming.seal_file(source, archive, (owner, backup), PASSES, progress,
                                     verified=True)
        lines = capsys.readouterr().out.splitlines()
        assert [line for line in lines if line.startswith("T ")] == [
            "T main-register", "T main-protect", "T swap", "T spare-register",
            "T spare-protect", "T spare-verify", "T swap-back", "T main-verify",
        ]
        assert any(line.startswith("P 3 ") for line in lines[lines.index("T spare-verify") + 1:
                                                              lines.index("T swap-back")])
        assert len(set(pair.main.challenges + pair.spare.challenges)) == 4
        assert len(pair.main.challenges) == len(pair.spare.challenges) == 2
        assert pair.main.record.credential_id != pair.spare.record.credential_id
        assert pair.main.record.public_key != pair.spare.record.public_key
        assert not set(pair.main.secrets).intersection(pair.spare.secrets)
        credential = os.pread(owner, portable.MAX_KEY + 1, 0)
        assert credential.startswith(touch.VERIFIED_MAGIC) and len(credential) <= portable.MAX_KEY
        assert os.pread(backup, 13, 0) == streaming.KEY_MAGIC
        assert os.pread(archive, 13, 0) == streaming.FILE_MAGIC

        def restore(key, password, *, rehearsal=False):
            output = file()
            assert streaming.open_file(archive, output, key, password, streaming.Progress(),
                                       recovery_only=rehearsal) == hashes
            assert os.pread(output, len(DATA) + 1, 0) == DATA

        for active in (pair.main, pair.spare):
            pair.active = active
            restore(owner, PASSES[0])
            assert len(set(active.challenges)) == 3
            assert capsys.readouterr().out.splitlines()[0] == "T verified"

        pair.active = FakeDevice(verified=True)
        with pytest.raises(touch.TouchUnavailable):
            restore(owner, PASSES[0])
        pair.active = None
        with pytest.raises(touch.TouchUnavailable):
            restore(owner, PASSES[0])

        def forbidden():
            pytest.fail("device contacted before authentication or for recovery")

        monkeypatch.setattr(touch, "_device", forbidden)
        with pytest.raises(InvalidTag):
            restore(owner, PASSES[1])
        for magic in (touch.MAGIC, streaming.KEY_MAGIC):
            with pytest.raises(InvalidTag):
                restore(file(magic + credential[len(magic):]), PASSES[0])
        with pytest.raises(Refused):
            restore(owner, PASSES[0], rehearsal=True)
        with pytest.raises(Refused):
            restore(file(touch.MAGIC + credential[len(touch.MAGIC):]), PASSES[0], rehearsal=True)
        restore(backup, PASSES[1], rehearsal=True)
        restore(backup, PASSES[1])


def test_verified_excludes_main_and_requires_disconnection(pair, monkeypatch):
    pair.spare = pair.main
    with pytest.raises(touch.TouchUnavailable):
        touch.protect_verified(b"test", b"prefix")
    assert len(pair.main.challenges) == 1
    monkeypatch.setattr("fido2.hid.list_descriptors", lambda: [pair.main])
    with pytest.raises(touch.TouchUnavailable):
        touch.wait_swap()
    assert pair.clock >= 45
    monkeypatch.setattr("fido2.hid.list_descriptors", lambda: [pair.main, pair.spare])
    with pytest.raises(touch.TouchUnavailable):
        touch.wait_swap()


def test_verified_pin_only_and_blocked_uv(pair, monkeypatch):
    pair.main.info.options.clear()
    pair.main.info.options.update(clientPin=True)
    with pytest.raises(touch.TouchPolicy):
        touch.protect_verified(b"test", b"prefix")
    assert pair.main.record is None
    pair.main.info.options.update(uv=True)

    def blocked(*args, **kwargs):
        raise CtapError(CtapError.ERR.UV_BLOCKED)

    monkeypatch.setattr(pair.main, "make_credential", blocked)
    with pytest.raises(touch.TouchPolicy):
        touch.protect_verified(b"test", b"prefix")
    assert not pair.main.challenges and pair.spare.record is None


FLAGS = AuthenticatorData.FLAG


@pytest.mark.parametrize("flags", [FLAGS.UP, FLAGS.UV, FLAGS.UP | FLAGS.UV | FLAGS.BE,
                                   FLAGS.UP | FLAGS.UV | FLAGS.BS])
def test_verified_requires_presence_verification_and_device_bound_key(pair, flags):
    pair.main.registration_flags = flags
    with pytest.raises(touch.TouchUnavailable):
        touch.protect_verified(b"test", b"prefix")
    assert not pair.main.challenges
    pair.main.registration_flags = FLAGS.UP | FLAGS.UV
    protected = touch.protect_verified(b"test", b"prefix")
    pair.spare.flags = flags
    with pytest.raises(touch.TouchUnavailable):
        touch.recover_verified(protected, b"prefix")
    assert len(pair.spare.challenges) == 2


def test_verified_slot_binding_and_signed_assertions(pair):
    protected = touch.protect_verified(b"test", b"prefix")
    rows = decode(protected)
    with pytest.raises(Refused):
        touch.recover_verified(encode(rows[:1] * 2), b"prefix")
    with pytest.raises(InvalidTag):
        touch.recover_verified(encode(rows[::-1]), b"prefix")
    with pytest.raises(InvalidTag):
        touch.recover_verified(protected, b"another prefix")
    with pytest.raises(touch.TouchUnavailable):
        touch.recover_verified(protected, b"prefix", slot=0)
    pair.spare.signer = ec.generate_private_key(ec.SECP256R1())
    with pytest.raises(touch.TouchUnavailable):
        touch.recover_verified(protected, b"prefix")


def test_verified_failed_readback_stops_before_recovery(pair, monkeypatch):
    original = touch.wait_swap

    def disconnected(*, back=False):
        original(back=back)
        if back:
            pair.main.secrets.clear()

    monkeypatch.setattr(touch, "wait_swap", disconnected)
    with ExitStack() as stack:
        source, archive, owner, backup = [stack.enter_context(TemporaryFile()).fileno()
                                          for _ in range(4)]
        os.write(source, DATA)
        with pytest.raises(InvalidTag):
            streaming.seal_file(source, archive, (owner, backup), PASSES, lambda *_: None,
                                verified=True)
        assert len(pair.main.challenges) == len(pair.spare.challenges) == 2
        assert os.fstat(backup).st_size == 0
        assert all(os.fstat(fd).st_nlink == 0 for fd in (archive, owner, backup))


def test_verified_authenticator_uv_tokens_and_multiple_allowed_credentials(pair):
    for device in (pair.main, pair.spare):
        device.info = Info(["FIDO_2_1"], extensions=["hmac-secret"], pin_uv_protocols=[1],
                           max_creds_in_list=8,
                           options={"uv": True, "pinUvAuthToken": True, "clientPin": True})
    protected = touch.protect_verified(b"test", b"prefix")
    for device in (pair.main, pair.spare):
        pair.active = device
        assert touch.recover_verified(protected, b"prefix") == b"test"


def test_cancelled_spare_registration(pair, monkeypatch):
    def cancel(*args, **kwargs):
        raise CtapError(CtapError.ERR.KEEPALIVE_CANCEL)

    monkeypatch.setattr(pair.spare, "make_credential", cancel)
    with pytest.raises(touch.TouchUnavailable):
        touch.protect_verified(b"test", b"prefix")
    assert len(pair.main.challenges) == 1 and not pair.spare.challenges
