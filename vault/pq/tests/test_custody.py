"""Functional checks of the synthetic Linux recovery process and owner boundary."""

import os
import pickle
import stat
import subprocess
from dataclasses import replace
from secrets import token_bytes

import pytest
from cryptography.hazmat.primitives.asymmetric import mldsa

from prokyon import custody
from prokyon.custody import RecoveryCustodian
from prokyon.providers import MAX, Device, OfflineRoot, Refused, decode, encode
from prokyon.vault import Anchor, authorize, seal


@pytest.fixture(scope="module")
def enrolled(tmp_path_factory):
    anchor_root = OfflineRoot()
    anchor = Anchor(token_bytes(16), token_bytes(16), anchor_root.public)
    signer = mldsa.MLDSA87PrivateKey.generate()
    key = token_bytes(32)
    directory = tmp_path_factory.mktemp("custody") / "device"
    recovery = RecoveryCustodian.enroll(directory, anchor, key)
    owner = Device.generate(b"owner")
    policy = authorize(anchor, anchor_root, signer, (owner, recovery), 1)
    return anchor, directory, key, recovery.record, signer, policy


@pytest.mark.parametrize("size", [0, 1, 1 << 20, MAX])
def test_cold_recovery(enrolled, size):
    a, directory, key, record, signer, policy = enrolled
    credential = directory / "recovery.pqk"
    assert list(directory.iterdir()) == [credential]
    assert stat.S_IMODE(directory.stat().st_mode) == 0o700
    assert stat.S_IMODE(credential.stat().st_mode) == 0o600
    assert credential.stat().st_size == 96
    sealed = credential.read_bytes()
    assert sealed.startswith(b"PQK1") and key not in sealed
    data = token_bytes(size)
    item = seal(a, policy, signer, data)
    five = replace(item, fragments=item.fragments[4:])
    handle = RecoveryCustodian(directory, a, key, record)
    assert handle.record == record
    assert handle.directory.samefile(directory)
    with pytest.raises(AttributeError):
        handle.directory = directory
    handle.record.clear()
    assert handle.record == record
    assert handle.verify(a, five, item.head) is None
    reopened = RecoveryCustodian(directory, a, key, record)
    assert reopened.restore(a, five, item.head) == data
    assert sealed == credential.read_bytes()
    with pytest.raises(TypeError):
        pickle.dumps(reopened)


def test_worker_pipes_and_fresh_process(enrolled, monkeypatch, tmp_path):
    a, directory, key, record, signer, policy = enrolled
    marker = b"synthetic-answer-only-for-restore-35132"
    item = seal(a, policy, signer, marker)
    original = subprocess.run
    actions = []

    def trace_worker(command, **kwargs):
        if command[-1].endswith("_custodian.py"):
            action = decode(kwargs["input"])[0]
            actions.append(action)
            assert command[1:3] == ["-I", "-B"]
            assert kwargs["env"] == {"LC_ALL": "C"}
            assert kwargs["close_fds"] and kwargs["stderr"] == subprocess.DEVNULL
            assert marker not in kwargs["input"]
            assert key not in os.fsencode(repr(command))
            reply = original(command, **kwargs)
            assert reply.returncode == 0 and key not in reply.stdout
            if action in (b"verify", b"check"):
                assert reply.stdout == encode([action, b""])
            return reply
        return original(command, **kwargs)

    def no_generation(*args, **kwargs):
        pytest.fail("recovery ML-KEM generation reached the parent")

    monkeypatch.setattr(subprocess, "run", trace_worker)
    monkeypatch.setattr(Device, "generate", no_generation)
    RecoveryCustodian.enroll(tmp_path, a, token_bytes(32))
    handle = RecoveryCustodian(directory, a, key, record)
    handle.verify(a, item, item.head)
    assert handle.restore(a, item, item.head) == marker
    assert actions == [b"enroll", b"check", b"check", b"verify", b"restore"]


def test_binding_and_unavailable_key(enrolled):
    a, directory, key, record, *_ = enrolled
    other = Device.generate(b"recovery").record
    for anchor, wrapping, trusted in (
        (a, None, record),
        (a, b"short", record),
        (a, token_bytes(32), record),
        (replace(a, file=token_bytes(16)), key, record),
        (replace(a, vault=token_bytes(16)), key, record),
        (replace(a, root=token_bytes(len(a.root))), key, record),
        (a, key, other),
        (a, key, Device.generate(b"owner").record),
    ):
        with pytest.raises(Refused):
            RecoveryCustodian(directory, anchor, wrapping, trusted)


def test_authenticated_read_and_exact_head(enrolled):
    a, directory, key, record, signer, policy = enrolled
    handle = RecoveryCustodian(directory, a, key, record)
    item = seal(a, policy, signer, b"synthetic")
    other = seal(a, policy, signer, b"other")
    four = item.fragments[:4]
    for candidate, pin in (
        (item, other.head),
        (other, item.head),
        (replace(item, fragments=four), item.head),
        (replace(item, fragments=four + other.fragments[4:]), item.head),
    ):
        for method in (handle.verify, handle.restore):
            with pytest.raises(Refused):
                method(a, candidate, pin)
    with pytest.raises(Refused):
        handle.restore(replace(a, file=token_bytes(16)), item, item.head)


def test_recheck_on_each_use(enrolled, tmp_path):
    a, directory, key, record, signer, policy = enrolled
    item = seal(a, policy, signer, b"synthetic")
    target = tmp_path / "recovery.pqk"
    raw = (directory / target.name).read_bytes()
    target.write_bytes(raw)
    target.chmod(0o600)
    handle = RecoveryCustodian(tmp_path, a, key, record)
    for index in (0, 4, 16, len(raw) - 1):
        changed = bytearray(raw)
        changed[index] ^= 1
        target.write_bytes(changed)
        with pytest.raises(Refused):
            handle.verify(a, item, item.head)
        with pytest.raises(Refused):
            handle.restore(a, item, item.head)
    target.unlink()
    with pytest.raises(Refused):
        handle.restore(a, item, item.head)


def test_refuse_unsafe_storage(enrolled, tmp_path):
    a, directory, key, record, *_ = enrolled
    source = directory / "recovery.pqk"
    target = tmp_path / source.name

    def refused():
        with pytest.raises(Refused):
            RecoveryCustodian(tmp_path, a, key, record)

    refused()
    target.symlink_to(source)
    refused()
    target.unlink()
    os.mkfifo(target, 0o600)
    refused()
    target.unlink()
    for suffix in (b"X", b""):
        target.write_bytes(source.read_bytes() + suffix)
        target.chmod(0o600 if suffix else 0o640)
        refused()
    target.chmod(0o600)
    os.link(target, tmp_path / "second")
    refused()
    (tmp_path / "second").unlink()
    tmp_path.chmod(0o750)
    refused()
    tmp_path.chmod(0o700)
    alias = tmp_path / "alias"
    alias.symlink_to(directory)
    with pytest.raises(Refused):
        RecoveryCustodian(alias, a, key, record)
    with pytest.raises(Refused):
        RecoveryCustodian.enroll(alias / "new", a, token_bytes(32))
    assert not (directory / "new").exists()


def test_no_replacement_or_partial_publication(enrolled, tmp_path, monkeypatch):
    a, *_ = enrolled
    key = token_bytes(32)

    def interrupted(*args, **kwargs):
        raise OSError("synthetic interruption before link")

    with monkeypatch.context() as scoped:
        scoped.setattr(os, "link", interrupted)
        with pytest.raises(Refused):
            RecoveryCustodian.enroll(tmp_path, a, key)
    assert not list(tmp_path.iterdir())
    key = token_bytes(32)
    created = RecoveryCustodian.enroll(tmp_path, a, key)
    sealed = (tmp_path / "recovery.pqk").read_bytes()
    with pytest.raises(Refused):
        RecoveryCustodian.enroll(tmp_path, a, token_bytes(32))
    assert sealed == (tmp_path / "recovery.pqk").read_bytes()
    RecoveryCustodian(tmp_path, a, key, created.record)


def test_no_fallback_when_worker_unavailable(enrolled, monkeypatch):
    a, directory, key, record, *_ = enrolled

    def unavailable(*args, **kwargs):
        raise subprocess.TimeoutExpired("worker", 60)

    monkeypatch.setattr(custody.subprocess, "run", unavailable)
    with pytest.raises(Refused, match="worker unavailable"):
        RecoveryCustodian(directory, a, key, record)


def test_policy_lifetime_checked_again_before_release(enrolled, monkeypatch):
    a, directory, key, record, signer, policy = enrolled
    item = seal(a, policy, signer, b"synthetic")
    handle = RecoveryCustodian(directory, a, key, record)
    times = iter(policy[0][3:5])
    monkeypatch.setattr(custody, "clock", lambda: next(times))
    with pytest.raises(Refused, match="policy inactive"):
        handle.restore(a, item, item.head)
