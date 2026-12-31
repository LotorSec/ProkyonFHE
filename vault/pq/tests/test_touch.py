"""Exercise owner key wrapping and WebAuthn verification without opening HID."""
import os
from contextlib import ExitStack, nullcontext
from hashlib import sha256
from secrets import token_bytes
from tempfile import TemporaryFile

import pytest
from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import ec
from fido2.cose import ES256
from fido2.ctap import CtapError
from fido2.ctap2 import AssertionResponse, AttestationResponse, Info
from fido2.ctap2.pin import PinProtocolV1
from fido2.webauthn import AttestedCredentialData, AuthenticatorData

from prokyon import streaming, touch

PASSES = (b"disposable owner phrase", b"independent offline recovery phrase")
DATA = b"temporary owner document" * 1987


class TestDevice:
    """Keep the real FIDO2 client, PRF adapter and server. No USB access."""
    device = None

    def get_info(self):
        return self.info

    def make_credential(self, challenge, rp, user, types, exclude, extensions, *args, **kwargs):
        assert extensions["hmac-secret"] is True
        self.signer = ec.generate_private_key(ec.SECP256R1())
        self.record = AttestedCredentialData.create(
            bytes(16), token_bytes(32), ES256.from_cryptography_key(self.signer.public_key()))
        self.rp_hash = sha256(rp["id"].encode()).digest()
        flags = AuthenticatorData.FLAG
        data = AuthenticatorData.create(self.rp_hash, flags.UP | flags.AT | flags.ED,
                                        0, self.record, {"hmac-secret": True})
        return AttestationResponse("none", data, {})

    def get_assertions(self, rp, challenge, credentials, extensions, options, *args, **kwargs):
        assert credentials[0]["id"] == self.record.credential_id
        if options == {"up": False}:  # Library credential selection pass.
            return []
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
        return [AssertionResponse(credentials[0], data, sig)]


@pytest.fixture
def device(monkeypatch):
    client = TestDevice()
    client.info = Info(["FIDO_2_1"], extensions=["hmac-secret"], pin_uv_protocols=[1])
    client.secrets, client.challenges, client.flags = {}, [], AuthenticatorData.FLAG.UP
    client.transport = token_bytes(32)
    monkeypatch.setattr(touch, "_device", lambda: nullcontext(None))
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
