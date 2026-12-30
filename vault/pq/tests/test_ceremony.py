"""Functional scope checks for the one-use synthetic policy signer."""

import socket
import subprocess
from concurrent.futures import ThreadPoolExecutor
from secrets import token_bytes

import pytest
from cryptography.hazmat.primitives.asymmetric import mldsa

from prokyon.ceremony import _accept, _records, ceremony
from prokyon.custody import RecoveryCustodian
from prokyon.providers import (
    LEGACY,
    Device,
    OfflineRoot,
    Refused,
    encode,
)
from prokyon.vault import Anchor, clock, policy_at, seal, verify_copy


@pytest.fixture(scope="module")
def credentials():
    signer = mldsa.MLDSA87PrivateKey.generate()
    owner = Device.generate(b"owner")
    recovery = Device.generate(b"recovery")
    return signer, (owner, recovery)


def test_root_public_precedes_custody_and_verified_readback(tmp_path):
    signer = mldsa.MLDSA87PrivateKey.generate()
    owner = Device.generate(b"owner")
    vault, file = token_bytes(16), token_bytes(16)
    with ceremony(vault, file) as root:
        anchor = Anchor(vault, file, root.public)
        recovery = RecoveryCustodian.enroll(
            tmp_path / "credential", anchor, token_bytes(32)
        )
        signed = root.authorize(signer, (recovery, owner))
        assert root._worker.poll() == 0
        assert not hasattr(root, "sign") and not hasattr(root, "_der")
        with pytest.raises(Refused):
            root.authorize(signer, (owner, recovery))
    assert not list(tmp_path.glob("*.der"))
    body = policy_at(anchor, signed, clock(), "issue", False)
    assert body[:3] == [vault, file, 1] and body[4] == body[3] + 86400
    assert body[6] == signer.public_key().public_bytes_raw()
    assert body[7] == sorted([owner.record, recovery.record])
    package = seal(anchor, signed, signer, b"synthetic")
    assert verify_copy(anchor, package, owner, package.head) == b"synthetic"
    assert recovery.verify(anchor, package, package.head) is None


def test_only_public_enrollment_and_signed_policy_cross_socket(
    monkeypatch, credentials
):
    signer, devices = credentials
    vault, file = token_bytes(16), token_bytes(16)
    sent, received, workers = [], [], []
    send, recv, launch = socket.socket.send, socket.socket.recv, subprocess.Popen

    def check_send(channel, packet):
        sent.append(packet)
        return send(channel, packet)

    def check_receive(channel, size):
        reply = recv(channel, size)
        received.append(reply)
        return reply

    def check_launch(command, **kw):
        if command[3].endswith("_ceremony.py"):
            workers.append(command)
            assert command[1:3] == ["-I", "-B"] and len(command) == 5
            assert kw["close_fds"] and kw["env"] == {"LC_ALL": "C"}
            assert kw["pass_fds"] == (int(command[4]),)
            assert kw["cwd"] == "/"
            assert kw["stdin"] == kw["stdout"] == kw["stderr"] == subprocess.DEVNULL
        return launch(command, **kw)

    def disallow_secret(*args, **kwargs):
        pytest.fail("SLH-DSA root operation in parent")

    monkeypatch.setattr(socket.socket, "send", check_send)
    monkeypatch.setattr(socket.socket, "recv", check_receive)
    monkeypatch.setattr(subprocess, "Popen", check_launch)
    monkeypatch.setattr(OfflineRoot, "__init__", disallow_secret)
    monkeypatch.setattr(OfflineRoot, "sign", disallow_secret)
    with ceremony(vault, file) as root:
        policy = root.authorize(signer, devices)
    request = [
        vault,
        file,
        signer.public_key().public_bytes_raw(),
        sorted(d.record for d in devices),
    ]
    assert len(workers) == 1 and sent == [encode(request)]
    assert received == [root.public, encode(policy), b""]


def test_scope_rechecked_by_owner(credentials):
    signer, devices = credentials
    vault, file = token_bytes(16), token_bytes(16)
    with ceremony(vault, file) as root:
        anchor = Anchor(vault, file, root.public)
        policy = root.authorize(signer, devices)
    start = policy[0][3]
    request = [
        vault,
        file,
        signer.public_key().public_bytes_raw(),
        sorted(d.record for d in devices),
    ]
    assert _accept(anchor, request, policy, start) == policy
    altered = request[:3] + [[devices[0].record, Device.generate(b"recovery").record]]
    other = mldsa.MLDSA87PrivateKey.generate().public_key().public_bytes_raw()
    for candidate in (
        [file, vault, *request[2:]],
        [vault, file, other, request[3]],
        altered,
    ):
        with pytest.raises(Refused):
            _accept(anchor, candidate, policy, start)
    with pytest.raises(Refused):
        _accept(anchor, request, policy, start + 1)
    with pytest.raises(Refused):
        _accept(anchor, request, [policy[0], bytes(len(policy[1]))], start)


def test_exact_device_records(credentials):
    _, (owner, recovery) = credentials
    duplicate = owner.record
    duplicate[1] = b"recovery"
    invalid_pin = recovery.record
    invalid_pin[0] = token_bytes(48)
    for records in (
        [],
        [owner.record],
        [owner.record, recovery.record, owner.record],
        [owner.record, duplicate],
        [owner.record, invalid_pin],
        [owner.record, Device.generate(b"owner").record],
        [owner.record, Device.generate(b"recovery", LEGACY).record],
    ):
        with pytest.raises(Refused):
            _records(records)


def test_invalid_attempt_consumes_capability(credentials):
    signer, devices = credentials
    with ceremony(token_bytes(16), token_bytes(16)) as root:
        with pytest.raises(Refused):
            root.authorize(signer, devices[:1])
        with pytest.raises(Refused, match="already consumed"):
            root.authorize(signer, devices)


def test_parallel_attempts_sign_once(credentials):
    with ceremony(token_bytes(16), token_bytes(16)) as root:

        def enroll(_):
            try:
                return root.authorize(*credentials)
            except Refused:
                return None

        with ThreadPoolExecutor(max_workers=2) as pool:
            replies = list(pool.map(enroll, range(2)))
    assert replies.count(None) == 1 and root._worker.returncode == 0


@pytest.mark.parametrize(
    "fault", ["bad-id", "arbitrary-message", "extra-epoch", "same-role", "oversize"]
)
def test_worker_independently_rejects_out_of_scope_requests(credentials, fault):
    signer, devices = credentials
    vault, file = token_bytes(16), token_bytes(16)
    request = [
        vault,
        file,
        signer.public_key().public_bytes_raw(),
        [d.record for d in devices],
    ]
    if fault == "bad-id":
        request[1] = b"short"
    elif fault == "arbitrary-message":
        request = [b"sign", b"unrelated"]
    elif fault == "extra-epoch":
        request.append(2)
    elif fault == "same-role":
        request[3][1] = Device.generate(b"owner").record
    else:
        request = [bytes(8192)]
    with ceremony(vault, file) as root:
        root._channel.send(encode(request))
        assert root._channel.recv(40960) == b""
        assert root._worker.wait(timeout=5) != 0


def test_context_exit_and_worker_loss(credentials):
    with ceremony(token_bytes(16), token_bytes(16)) as first:
        pass
    assert first._worker.poll() is not None
    with pytest.raises(Refused):
        first.authorize(*credentials)
    with ceremony(token_bytes(16), token_bytes(16)) as second:
        assert first.public != second.public
        second._worker.kill()
        second._worker.wait(timeout=5)
        with pytest.raises(Refused):
            second.authorize(*credentials)


def test_nonzero_worker_exit_refuses_even_valid_reply(credentials, monkeypatch):
    with ceremony(token_bytes(16), token_bytes(16)) as root:
        wait = root._worker.wait

        def unsuccessful(*args, **kwargs):
            wait(*args, **kwargs)
            return 1

        monkeypatch.setattr(root._worker, "wait", unsuccessful)
        with pytest.raises(Refused):
            root.authorize(*credentials)


def test_startup_refuses_missing_worker_and_invalid_identity(monkeypatch):
    with pytest.raises(Refused), ceremony(b"bad-id", token_bytes(16)):
        pytest.fail("accepted invalid identity")

    def unavailable(*args, **kwargs):
        raise OSError("worker missing")

    monkeypatch.setattr(subprocess, "Popen", unavailable)
    with (
        pytest.raises(Refused, match="worker unavailable"),
        ceremony(token_bytes(16), token_bytes(16)),
    ):
        pytest.fail("missing worker silently replaced")
