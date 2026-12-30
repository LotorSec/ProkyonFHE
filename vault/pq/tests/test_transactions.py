import os
from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace

import pytest
from cryptography.hazmat.primitives.asymmetric import mldsa

from prokyon.consent import OPERATION, Recipient, Release, synthetic_cases
from prokyon.providers import LEGACY, ZERO, Refused
from prokyon.transactions import (
    BOUNDARIES,
    ExtentStore,
    Interrupted,
    Store,
    Vault,
    Witness,
    database,
)
from prokyon.vault import (
    Device,
    authorize,
    change,
    clock,
    pack,
    seal,
    synthetic,
)


@pytest.fixture(scope="module")
def fixture():
    a, root, signer, devices, policy = synthetic()
    rows, _, _ = next(synthetic_cases())
    value = pack(b"test", b"invoices/v1", rows)
    first = seal(a, policy, signer, value)
    new = change(a, first, first.head, devices[0], policy, signer, "rekey")
    return a, root, signer, devices, policy, value, first, new


def connect(path, a, create=False, backend=Store):
    return Vault(
        a,
        backend(path / "replicas", initialize=create),
        Witness(path / "witness", a, initialize=create),
    )


def commit(v, pkg, parent, devices, **kw):
    return v.commit(pkg, parent, devices, review_by=clock() + 86400, **kw)


@pytest.mark.parametrize("point", BOUNDARIES)
@pytest.mark.parametrize("backend", [Store, ExtentStore])
def test_loss_of_process(tmp_path, fixture, point, backend):
    a, _, signer, d, policy, value, old, new = fixture
    v = connect(tmp_path, a, True, backend)
    commit(v, old, ZERO, d)
    # Exit the child before any further Python-level cleanup.
    pid = os.fork()
    if pid == 0:
        try:
            commit(v, new, old.head, d, stop=point)
        except Interrupted:
            os._exit(79)
        except BaseException:
            os._exit(80)
        os._exit(81)
    assert os.waitpid(pid, 0)[1] == 79 << 8
    resumed = connect(tmp_path, a, backend=backend)
    expected = new.head if point in ("witness", "recorded") else old.head
    assert resumed.witness.current() == expected
    inventory = resumed.store.inventory(expected)
    assert len(inventory) == (11 if point == "intent" else 22)
    if point in ("staged", "checked"):
        assert sum(r[-1] == point for r in inventory) == 11
    assert sum(r[-1] == "current" for r in inventory) == 11
    assert resumed.read(d[1]) == value
    assert commit(resumed, new, old.head, d) == new.head
    assert commit(resumed, new, old.head, d) == new.head
    assert resumed.read(d[0]) == value
    with database(v.witness.path) as db:
        assert db.execute("SELECT count(*) FROM receipts").fetchone() == (2,)
    with database(v.store.path) as db:
        assert db.execute("SELECT count(*) FROM copies").fetchone() == (18,)
    assert len(resumed.store.inventory(new.head)) == 22


def test_airgap_and_loss(tmp_path, fixture):
    a, root, signer, d, p, value, old, new = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    commit(v, new, old.head, d)
    # Independent anchor and recovery credential, no daily or root signing key.
    clean = connect(tmp_path, replace(a))
    assert clean.read(d[1]) == value
    with pytest.raises(Refused):
        clean.read(Device.generate(b"recovery"))
    with pytest.raises(Refused):
        clean.historical(old.head, d[1])
    assert clean.historical(old.head, d[1], owner_confirmed=True) == value
    with pytest.raises(Refused):
        connect(tmp_path, replace(a, root=b"")).read(d[1])
    clean.witness.available = False
    with pytest.raises(Refused):
        clean.read(d[1])
    with pytest.raises(Refused):
        commit(clean, new, old.head, d)
    with pytest.raises(Refused):
        clean.historical(old.head, d[1], owner_confirmed=True)
    with database(v.store.path, write=True) as db:
        db.execute("DELETE FROM copies WHERE head=? AND idx<4", (new.head,))
        db.execute(
            "UPDATE copies SET meta=? WHERE head=? AND idx=4", (b"damaged", new.head)
        )
    assert v.read(d[1]) == value
    with database(v.store.path, write=True) as db:
        db.execute("DELETE FROM copies WHERE head=? AND idx=4", (new.head,))
    with pytest.raises(Refused):
        v.read(d[1])


def test_fork(tmp_path, fixture):
    a, _, signer, d, p, value, old, new = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    fork = change(a, old, old.head, d[0], p, signer, "recoding")
    assert fork.fragments == old.fragments

    def writer(pkg):
        try:
            return commit(connect(tmp_path, a), pkg, old.head, d)
        except Refused:
            return None

    with ThreadPoolExecutor(max_workers=2) as pool:
        result = list(pool.map(writer, [new, fork]))
    assert result.count(None) == 1 and v.witness.current() in result
    assert v.read(d[0]) == value
    assert commit(v, old, ZERO, d) == old.head  # Receipt only. No rewind.
    assert v.witness.current() != old.head


def test_incomplete_stage(tmp_path, fixture):
    a, _, signer, d, p, value, old, new = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    with pytest.raises(Interrupted):
        commit(v, new, old.head, d, stop="staged")
    with database(v.store.path, write=True) as db:
        db.execute("DELETE FROM copies WHERE head=? AND idx=7", (new.head,))
    with pytest.raises(Refused):
        commit(v, new, old.head, d)
    assert v.witness.current() == old.head
    assert v.read(d[1]) == value


def test_rotate_signer(tmp_path, fixture):
    a, root, signer, d, p, value, old, new = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    replacement = mldsa.MLDSA87PrivateKey.generate()
    approved = authorize(a, root, replacement, d, 2)
    with pytest.raises(Refused):
        change(a, old, old.head, d[0], approved, signer, "rotate")
    candidate = change(a, old, old.head, d[0], approved, replacement, "rotate")
    commit(v, candidate, old.head, d)
    assert v.read(d[1]) == value
    assert candidate.fragments == old.fragments


def test_legacy_to_current(tmp_path):
    a, root, sign, d, p = synthetic(LEGACY)
    v = connect(tmp_path, a, True)
    old = seal(a, p, sign, b"X", lab=True)
    commit(v, old, ZERO, d, drill=True)
    with pytest.raises(Refused):
        v.read(d[0])
    new_devices = tuple(Device.generate(device.role) for device in d)
    new_policy = authorize(a, root, sign, new_devices, 2)
    current = change(a, old, old.head, d[0], new_policy, sign, "upgrade")
    commit(v, current, old.head, new_devices)
    assert current.fragments == old.fragments and v.read(new_devices[1]) == b"X"
    assert v.historical(old.head, d[0], owner_confirmed=True) == b"X"
    with pytest.raises(Refused):
        v.read(d[0])


@pytest.mark.parametrize("event", ["success", "update", "loss"])
def test_release_integrated(tmp_path, fixture, event):
    a, _, signer, d, p, value, old, new = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    target = Recipient(tmp_path / "receiver")
    service = Release(
        tmp_path / "ledger",
        lambda handle: v.invoices(d[0], handle),
        target,
        signer=mldsa.MLDSA87PrivateKey.generate(),
    )
    _, cutoff, expected = next(synthetic_cases())
    job = service.assistant.request(a.file, OPERATION, cutoff, target.fingerprint)
    preview = service.preview(job)
    assert preview.count == expected
    service.approve(preview)
    if event == "success":
        assert service.deliver(job)
        assert target.inbox == {job: expected}
    else:
        if event == "update":
            commit(v, new, old.head, d)
        else:
            v.witness.available = False
        with pytest.raises(ValueError):
            service.deliver(job)
        assert target.inbox == {}


def test_extent_reuse(tmp_path, fixture):
    a, _, signer, d, p, value, old, _ = fixture
    v = connect(tmp_path, a, True, ExtentStore)
    commit(v, old, ZERO, d)
    recode = change(a, old, old.head, d[0], p, signer, "recoding")
    commit(v, recode, old.head, d)
    with database(v.store.path) as db:
        assert db.execute("SELECT count(*) FROM extents").fetchone() == (9,)
    new = change(a, recode, recode.head, d[0], p, signer, "rekey")
    commit(v, new, recode.head, d)
    with database(v.store.path, write=True) as db:
        assert db.execute("SELECT count(*) FROM extents").fetchone() == (18,)
        db.execute("DELETE FROM extents WHERE idx<4")
    assert v.read(d[1]) == value
    assert v.historical(old.head, d[0], owner_confirmed=True) == value


def test_enroll_refresh_and_revoke(tmp_path, fixture):
    a, root, signer, d, _, value, old, _ = fixture
    v = connect(tmp_path, a, True)
    commit(v, old, ZERO, d)
    extended = (*d, Device.generate(b"owner"))
    cert = authorize(a, root, signer, extended, 2)
    extra = change(a, old, old.head, d[0], cert, signer, "enroll")
    assert extra.fragments == old.fragments
    commit(v, extra, old.head, extended)
    assert v.read(extended[-1]) == value
    rotated = (d[0], d[1], Device.generate(b"owner"))
    renewed = authorize(a, root, signer, rotated, 3)
    newer = change(a, extra, extra.head, d[0], renewed, signer, "refresh")
    commit(v, newer, extra.head, rotated)
    assert newer.fragments == old.fragments and v.read(rotated[-1]) == value
    revoke = authorize(a, root, signer, d, 4)
    with pytest.raises(Refused):
        change(a, newer, newer.head, d[0], revoke, signer, "refresh")
    latest = change(a, newer, newer.head, d[0], revoke, signer, "revoke")
    commit(v, latest, newer.head, d)
    assert latest.fragments != old.fragments and v.read(d[1]) == value
    with pytest.raises(Refused):
        v.read(rotated[-1])
    assert v.historical(newer.head, rotated[-1], owner_confirmed=True) == value
    assert v.store.pending() == []
