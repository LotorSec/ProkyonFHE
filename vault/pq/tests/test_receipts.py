"""Real file and witness behavior. Only physical separation is substituted."""

import os
import shutil
import stat
from dataclasses import replace
from secrets import token_bytes

import pytest
from cryptography.hazmat.primitives.asymmetric.mldsa import MLDSA87PrivateKey

from prokyon import receipts
from prokyon.custody import RecoveryCustodian
from prokyon.owner_pin import guarded
from prokyon.providers import ZERO, Refused, require
from prokyon.receipts import confirmed, owner_code, receipted
from prokyon.recovery import RecoveryVault, restore_current
from prokyon.transactions import Store, Vault, transaction_id
from prokyon.vault import authorize, change, clock, inspect, seal, synthetic


@pytest.fixture(scope="module")
def fixture():
    a, root, writer, devices, policy = synthetic()
    first = seal(a, policy, writer, b"first")
    second = seal(
        a, policy, writer, b"second", previous=inspect(a, first.metadata, clock())
    )
    fork = change(a, first, first.head, devices[0], policy, writer, "rekey")
    return a, devices, first, second, fork, MLDSA87PrivateKey.generate(), root, writer


def locations(tmp_path, fixture):
    a, _, _, _, _, key, *_ = fixture
    w, p, r = (tmp_path / name for name in ("witness", "owner", "receipts"))
    for folder in (w, p, r):
        folder.mkdir(mode=0o700)
    return (w, p, a, key), r, Store(tmp_path / "store", initialize=True)


@pytest.fixture
def lab(tmp_path, fixture, monkeypatch):
    def same_host(receipt, peers):
        try:
            stats = tuple(path.stat() for path in (receipt, *peers))
        except OSError:
            raise Refused("unavailable test volume") from None
        ids = tuple((s.st_dev, s.st_ino) for s in stats)
        require(len(set(ids)) == len(ids))
        return ids

    monkeypatch.setattr(receipts, "require_independent", same_host)
    return locations(tmp_path, fixture)


def commit(vault, package, previous, devices):
    return vault.commit(package, previous, devices, review_by=clock() + 600)


def test_real_same_disk_refused_before_initialization(tmp_path, fixture):
    args, path, _ = locations(tmp_path, fixture)
    with pytest.raises(Refused), receipted(*args, receipts=path, initialize=True):
        pytest.fail("no external disk")
    assert all(not list(p.iterdir()) for p in (*args[:2], path))


def test_restore_all_local_state_then_entire_disk_set(tmp_path, lab, fixture):
    args, path, store = lab
    a, devices, first, second, _, key, *_ = fixture
    public = key.public_key().public_bytes_raw()
    with receipted(*args, receipts=path, initialize=True) as witness:
        vault = Vault(a, store, witness)
        with pytest.raises(Refused):
            owner_code(a, public, witness.checkpoint())
        commit(vault, first, ZERO, devices)
        old = owner_code(a, public, witness.checkpoint())
        for directory in (*args[:2], store.path.parent, path):
            shutil.copytree(directory, tmp_path / ("old-" + directory.name))
        commit(vault, second, first.head, devices)
        raw = witness.checkpoint()
        latest = owner_code(a, public, raw)
        assert latest != old and latest.startswith("PQR1-2-")
        assert (path / receipts._name(4)).read_bytes() == raw
        assert all(stat.S_IMODE(p.stat().st_mode) == 0o400 for p in path.iterdir())
        with pytest.raises(Refused):
            owner_code(replace(a, file=token_bytes(16)), public, raw)
        with pytest.raises(Refused):
            owner_code(a, public, raw[:-1])

    def session():
        return receipted(*args, receipts=path)

    with pytest.raises(Refused, match="profile mismatch"), guarded(*args):
        pytest.fail("implicit downgrade")
    for code in (old, "", None, latest + "X"):
        with pytest.raises(Refused), confirmed(session(), code=code):
            pytest.fail("inexact confirmation")
    with confirmed(session(), code=latest) as witness:
        vault = Vault(a, store, witness)
        assert vault.read(devices[0]) == b"second"
        with pytest.raises(Refused, match="read-only"):
            vault.reconcile(transaction_id(first.head, second.head))
        with pytest.raises(Refused, match="read-only"):
            commit(vault, second, first.head, devices)

    def rewind(directory):
        directory.rename(tmp_path / ("new-" + directory.name))
        (tmp_path / ("old-" + directory.name)).rename(directory)

    for folder in (*args[:2], store.path.parent):
        rewind(folder)
    with pytest.raises(Refused, match="independent receipt mismatch"), session():
        pytest.fail("all three local databases returned to revision one")
    rewind(path)
    with (
        pytest.raises(Refused, match="offline owner receipt mismatch"),
        confirmed(session(), code=latest),
    ):
        pytest.fail("offline confirmation must survive a full disk rollback")
    # No source of freshness remains if the operator also supplies a stale code.
    with confirmed(session(), code=old) as witness:
        assert Vault(a, store, witness).read(devices[0]) == b"first"


@pytest.mark.parametrize(
    "phase",
    ["local-reserved", "external-reserved", "witness", "linked", "external", "local"],
)
def test_interruption_and_exact_retry(lab, fixture, phase):
    args, path, store = lab
    a, devices, first, second, fork, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        commit(Vault(a, store, witness), first, ZERO, devices)
    pid = os.fork()
    if pid == 0:
        try:
            with receipted(*args, receipts=path) as child:
                book = child._owner_pin
                append = book._append
                observe = book.local.observe
                link = os.link

                def interrupt(index, raw):
                    if (index == 3 and phase == "local-reserved") or (
                        index == 4 and phase == "witness"
                    ):
                        os._exit(77)
                    append(index, raw)
                    if (index == 3 and phase == "external-reserved") or (
                        index == 4 and phase == "external"
                    ):
                        os._exit(77)

                def linked(src, dst, **kwargs):
                    link(src, dst, **kwargs)
                    if phase == "linked" and dst == receipts._name(4):
                        os._exit(77)

                def after_local(raw):
                    observe(raw)
                    if phase == "local":
                        os._exit(77)

                os.link = linked
                book._append = interrupt
                book.local.observe = after_local
                commit(Vault(a, store, child), second, first.head, devices)
        except BaseException:  # noqa: BLE001 - no child failures may count as a drill exit.
            os._exit(78)
        os._exit(79)
    assert os.waitpid(pid, 0)[1] == 77 << 8
    with receipted(*args, receipts=path) as witness:
        vault = Vault(a, store, witness)
        assert witness.current() == (
            first.head if phase.endswith("reserved") else second.head
        )
        with pytest.raises(Refused):
            commit(vault, fork, first.head, devices)
        for _ in range(2):
            assert commit(vault, second, first.head, devices) == second.head
        assert vault.read(devices[1]) == b"second"
        assert sorted(p.name for p in path.iterdir()) == [
            receipts._name(i) for i in range(5)
        ]


@pytest.mark.parametrize(
    "damage",
    ["missing", "gap", "intent", "altered", "symlink", "extra", "volume", "replace"],
)
def test_loss_during_reads_and_after_restart(lab, fixture, tmp_path, damage):
    args, path, store = lab
    a, devices, first, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        vault = Vault(a, store, witness)
        commit(vault, first, ZERO, devices)
        target = path / receipts._name(2)
        if damage == "missing":
            target.rename(tmp_path / "lost")
        elif damage == "gap":
            (path / receipts._name(0)).rename(tmp_path / "gap")
        elif damage in ("intent", "altered"):
            if damage == "intent":
                target = path / receipts._name(1)
            data = target.read_bytes()
            target.chmod(0o600)
            target.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
            target.chmod(0o400)
        elif damage == "symlink":
            target.rename(tmp_path / "held")
            target.symlink_to(tmp_path / "held")
        elif damage == "extra":
            (path / "unexpected").touch()
        else:
            path.rename(tmp_path / "unmounted")
            if damage == "replace":
                path.mkdir(mode=0o700)
        with pytest.raises(Refused):
            vault.read(devices[0])
    with pytest.raises(Refused), receipted(*args, receipts=path):
        pytest.fail("lost receipt state")


def test_external_failure_during_owner_restore(lab, fixture, tmp_path, monkeypatch):
    args, path, store = lab
    a, devices, _, _, _, _, root, writer = fixture
    backup = RecoveryCustodian.enroll(tmp_path / "backup", a, token_bytes(32))
    pair = (devices[0], backup)
    policy = authorize(a, root, writer, pair, 1)
    package = seal(a, policy, writer, b"verified")
    roots = [tmp_path / f"shard-{i}" for i in range(9)]
    for r in roots:
        r.mkdir(mode=0o700)
    with receipted(*args, receipts=path, initialize=True) as witness:
        vault = RecoveryVault(a, store, witness, roots, same_host_drill=True)
        commit(vault, package, ZERO, pair)
    store.path.rename(tmp_path / "unavailable")
    for r in roots[:4]:
        r.rename(tmp_path / ("missing-" + r.name))
    with receipted(*args, receipts=path) as witness:
        assert (
            restore_current(witness, backup, roots, approved_head=package.head)
            == b"verified"
        )
        original = RecoveryCustodian.restore

        def detached(self, *args):
            result = original(self, *args)
            path.rename(tmp_path / "detached")
            return result

        monkeypatch.setattr(RecoveryCustodian, "restore", detached)
        with pytest.raises(Refused):
            restore_current(witness, backup, roots, approved_head=package.head)


def test_valid_conflicting_branch_at_same_revision(tmp_path, lab, fixture):
    args, path, store = lab
    a, devices, first, second, fork, key, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        commit(Vault(a, store, witness), first, ZERO, devices)

    def copy(src):
        return shutil.copytree(src, tmp_path / ("alternate-" + src.name))

    alternate = (copy(args[0]), copy(args[1]), a, key)
    other = copy(path)
    previous = Store(copy(store.path.parent))
    with receipted(*args, receipts=path) as witness:
        commit(Vault(a, store, witness), second, first.head, devices)
        code = owner_code(a, key.public_key().public_bytes_raw(), witness.checkpoint())
    with receipted(*alternate, receipts=other) as witness:
        commit(Vault(a, previous, witness), fork, first.head, devices)
    with pytest.raises(Refused), receipted(*alternate, receipts=path):
        pytest.fail("a signed sibling is not the owner's receipt")
    with (
        pytest.raises(Refused),
        confirmed(receipted(*alternate, receipts=other), code=code),
    ):
        pytest.fail("a signed sibling must not match the independent code")


def test_directory_sync_failure_blocks_acknowledgement(lab, fixture, monkeypatch):
    args, path, store = lab
    a, devices, first, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        real_sync = os.fsync
        original = witness.checkpoint()
        fd = witness._owner_pin.fd

        def incomplete(target):
            if target == fd and (path / receipts._name(2)).exists():
                raise OSError("interrupted sync")
            real_sync(target)

        with monkeypatch.context() as patch:
            patch.setattr(os, "fsync", incomplete)
            with pytest.raises(Refused):
                commit(Vault(a, store, witness), first, ZERO, devices)
            assert witness._owner_pin.local.restart() == (original, first.head)
            with pytest.raises(Refused):
                witness.current()
            assert witness._owner_pin.local.restart() == (original, first.head)
    with receipted(*args, receipts=path) as witness:
        assert witness.current() == first.head
        assert commit(Vault(a, store, witness), first, ZERO, devices) == first.head


def test_external_intent_alone_cannot_authorize(lab, fixture):
    args, path, _ = lab
    _, _, first, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        original = witness.checkpoint()
        witness._owner_pin._append(
            1, receipts.digest(b"witness-link/v1", original) + first.head
        )
        with pytest.raises(Refused, match="reservation mismatch"):
            witness.current()
        assert witness._owner_pin.local.restart() == (original, None)


def test_caller_io_error_is_preserved(lab):
    args, path, _ = lab
    with (
        pytest.raises(FileNotFoundError, match="owner file"),
        receipted(*args, receipts=path, initialize=True),
    ):
        raise FileNotFoundError("owner file")


def test_fresh_enumeration_keeps_pinned_directory(tmp_path):
    fd = os.open(tmp_path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        assert receipts._entries(fd) == []
        for i in range(4):
            (tmp_path / str(i)).touch()
            assert receipts._entries(fd) == [str(j) for j in range(i + 1)]
        moved = tmp_path.with_name(tmp_path.name + "-relocated")
        tmp_path.rename(moved)
        tmp_path.mkdir(mode=0o700)
        assert receipts._entries(fd) == ["0", "1", "2", "3"]
    finally:
        os.close(fd)


@pytest.mark.parametrize("role", ["store", "witness", "owner"])
def test_read_recovers_sqlite_hot_journal(lab, fixture, role):
    import sqlite3

    args, path, store = lab
    a, devices, first, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        commit(Vault(a, store, witness), first, ZERO, devices)
        target = {
            "store": store.path,
            "witness": witness.path,
            "owner": witness._owner_pin.path,
        }[role]
    pid = os.fork()
    if pid == 0:
        try:
            db = sqlite3.connect(target, isolation_level=None)
            db.execute("PRAGMA cache_size=1")
            db.execute("PRAGMA synchronous=FULL")
            db.execute("BEGIN IMMEDIATE")
            db.execute("CREATE TABLE unfinished (scratch BLOB)")
            db.execute("INSERT INTO unfinished VALUES(zeroblob(262144))")
            os._exit(91)
        except BaseException:  # noqa: BLE001 - child errors must be distinguishable from test exits.
            os._exit(92)
    assert os.waitpid(pid, 0)[1] == 91 << 8
    journal = target.with_name(target.name + "-journal")
    assert journal.stat().st_size > 512
    with receipted(*args, receipts=path) as witness:
        assert Vault(a, store, witness).read(devices[0]) == b"first"
    assert not journal.exists()
    with sqlite3.connect(target) as db:
        assert (
            db.execute(
                "SELECT name FROM sqlite_master WHERE name='unfinished'"
            ).fetchone()
            is None
        )


def test_detach_after_topology_check_before_append(lab, fixture, tmp_path, monkeypatch):
    args, path, store = lab
    a, devices, first, *_ = fixture
    with receipted(*args, receipts=path, initialize=True) as witness:
        vault = Vault(a, store, witness)
        validate = receipts.require_independent
        book = witness._owner_pin
        append = book._append

        def detach_after_check(*args):
            result = validate(*args)
            path.rename(tmp_path / "gone")
            return result

        def detach_when_publishing(index, raw):
            monkeypatch.setattr(receipts, "require_independent", detach_after_check)
            append(index, raw)

        monkeypatch.setattr(book, "_append", detach_when_publishing)
        with pytest.raises(Refused, match="independent receipt unavailable"):
            commit(vault, first, ZERO, devices)
        assert [p.name for p in (tmp_path / "gone").iterdir()] == [receipts._name(0)]
