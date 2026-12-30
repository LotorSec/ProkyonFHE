"""End-to-end checks over synthetic media only. Every location is on one host."""

from secrets import token_bytes

import pytest
from cryptography.hazmat.primitives.asymmetric import mldsa

from prokyon import media
from prokyon.ceremony import ceremony
from prokyon.custody import RecoveryCustodian
from prokyon.owner_pin import guarded
from prokyon.providers import ZERO, Device, Refused
from prokyon.recovery import RecoveryVault, restore_current
from prokyon.transactions import Store
from prokyon.vault import Anchor, clock, inspect, seal


@pytest.fixture(scope="module")
def enrollment(tmp_path_factory):
    vid, fid = token_bytes(16), token_bytes(16)
    writer = mldsa.MLDSA87PrivateKey.generate()
    wrap = token_bytes(32)
    with ceremony(vid, fid) as root:
        a = Anchor(vid, fid, root.public)
        recovery = RecoveryCustodian.enroll(
            tmp_path_factory.mktemp("credential"), a, wrap
        )
        devices = (Device.generate(b"owner"), recovery)
        policy = root.authorize(writer, devices)
    first = seal(a, policy, writer, b"previous")
    next_file = seal(
        a, policy, writer, b"current", previous=inspect(a, first.metadata, clock())
    )
    return a, devices, first, next_file, wrap


@pytest.fixture
def session(enrollment, tmp_path):
    a, devices, first, new, wrap = enrollment
    roots = tuple(tmp_path / f"r{i}" for i in range(9))
    for path in roots:
        path.mkdir(mode=0o700)
    store = Store(tmp_path / "local", initialize=True)
    key = mldsa.MLDSA87PrivateKey.generate()
    args = (tmp_path / "witness", tmp_path / "owner", a, key)
    with guarded(*args, initialize=True) as witness:
        vault = RecoveryVault(a, store, witness, roots, same_host_drill=True)
        yield vault, devices, first, new, wrap


def _commit(v, package, prior, devices):
    return v.commit(package, prior, devices, review_by=clock() + 3600)


def test_placement_is_strict_by_default(session):
    v, d, old, _, _ = session
    strict = RecoveryVault(v.anchor, v.store, v.witness, v.roots)
    assert not strict.placement(d[1]).eligible
    with pytest.raises(Refused):
        _commit(strict, old, ZERO, d)
    assert v.witness.current() == ZERO
    assert not any(list(p.iterdir()) for p in v.roots)


def test_byte_exact_recovery_without_primary_store(session, tmp_path):
    v, d, old, new, wrap = session
    assert _commit(v, old, ZERO, d) == old.head
    assert _commit(v, new, old.head, d) == new.head
    inventory = v.store.inventory(new.head)
    assert sum(row[2] == "offline" for row in inventory) == 18
    assert sum(row[2] == "offline" and row[-1] == "retained" for row in inventory) == 9
    v.store.path.rename(tmp_path / "unavailable")
    with pytest.raises(Refused):
        v.read(d[0])
    backup = RecoveryCustodian(d[1].directory, v.anchor, wrap, d[1].record)
    for no_permission in [None, old.head, ZERO, True]:
        with pytest.raises(Refused):
            restore_current(v.witness, backup, v.roots, approved_head=no_permission)
    assert (
        restore_current(v.witness, backup, v.roots[::-1][:5], approved_head=new.head)
        == b"current"
    )
    with pytest.raises(Refused):
        restore_current(v.witness, backup, v.roots[:4], approved_head=new.head)


def test_partial_media_never_advances_witness(session, monkeypatch):
    v, d, old, new, _ = session
    _commit(v, old, ZERO, d)
    publish = media._publish
    calls = 0

    def partial(*args):
        nonlocal calls
        calls += 1
        if calls == 7:
            raise OSError("simulated offline media failure")
        publish(*args)

    with monkeypatch.context() as patch:
        patch.setattr(media, "_publish", partial)
        with pytest.raises(Refused):
            _commit(v, new, old.head, d)
    assert calls == 7 and v.witness.current() == old.head
    assert v.read(d[0]) == b"previous"
    assert (
        sum(
            r[2] == "offline" and r[-1] == "staged" for r in v.store.inventory(old.head)
        )
        == 9
    )
    assert _commit(v, new, old.head, d) == new.head
    assert v.read(d[0]) == b"current"


def test_media_reassignment_refuses_publication(session, monkeypatch):
    v, d, old, _, _ = session
    verify = RecoveryCustodian.verify
    calls = 0

    def swapped(self, *args):
        nonlocal calls
        verify(self, *args)
        calls += 1
        if calls == 2:
            a, b = v.roots[:2]
            tmp = a.with_name("spare")
            a.rename(tmp)
            b.rename(a)
            tmp.rename(b)

    monkeypatch.setattr(RecoveryCustodian, "verify", swapped)
    with pytest.raises(Refused, match="locations changed"):
        _commit(v, old, ZERO, d)
    assert calls == 2 and v.witness.current() == ZERO


def test_change_during_restore_withholds_plaintext(session, monkeypatch):
    v, d, old, new, _ = session
    _commit(v, old, ZERO, d)
    restore = RecoveryCustodian.restore

    def change(self, *args):
        data = restore(self, *args)
        _commit(v, new, old.head, d)
        return data

    monkeypatch.setattr(RecoveryCustodian, "restore", change)
    with pytest.raises(Refused, match="changed during recovery"):
        restore_current(v.witness, d[1], v.roots, approved_head=old.head)
    assert v.witness.current() == new.head


def test_worker_failure_blocks_successor(session, monkeypatch):
    v, d, old, new, _ = session
    _commit(v, old, ZERO, d)
    original = RecoveryCustodian.verify
    checks = 0

    def check(self, *args):
        nonlocal checks
        checks += 1
        if checks == 2:
            raise Refused("recovery readback failed")
        return original(self, *args)

    monkeypatch.setattr(RecoveryCustodian, "verify", check)
    with pytest.raises(Refused):
        _commit(v, new, old.head, d)
    assert checks == 2 and v.witness.current() == old.head
    with pytest.raises(Refused):
        restore_current(v.witness, d[1], v.roots, approved_head=new.head)
