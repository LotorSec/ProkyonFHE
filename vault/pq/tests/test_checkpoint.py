"""Signed witness and independent owner receipt drills on synthetic SQLite files."""

import os
import shutil
from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace
from secrets import token_bytes

import pytest
from cryptography.hazmat.primitives.asymmetric import mldsa

from prokyon.checkpoint import CURRENT, HISTORY, answer_message, serve
from prokyon.owner_pin import OwnerPin, guarded
from prokyon.providers import ZERO, Refused, decode, encode
from prokyon.transactions import Store, Vault, database, transaction_id
from prokyon.vault import change, clock, inspect, seal, synthetic


@pytest.fixture(scope="module")
def fixture():
    a, _, writer, devices, policy = synthetic()
    first = seal(a, policy, writer, b"1")
    second = seal(a, policy, writer, b"2", previous=inspect(a, first.metadata, clock()))
    fork = change(a, first, first.head, devices[0], policy, writer, "rekey")
    return a, devices, first, second, fork, mldsa.MLDSA87PrivateKey.generate()


def commit(v, package, old, devices):
    return v.commit(package, old, devices, review_by=clock() + 600)


def test_offline_restart_exact_identity_and_known_ack(tmp_path, fixture):
    a, devices, first, second, fork, key = fixture
    store = Store(tmp_path / "s", initialize=True)
    path = tmp_path / "w"
    with serve(path, a, key, initialize=True) as w:
        v = Vault(a, store, w)
        genesis = w.checkpoint()
        commit(v, first, ZERO, devices)
        prior = w.checkpoint()
        commit(v, second, first.head, devices)
        latest = w.checkpoint()
        assert v.read(devices[1]) == b"2"
        assert v.historical(first.head, devices[1], owner_confirmed=True) == b"1"
        assert not w.has_head(fork.head)
        assert w.committed(ZERO) is None
        assert w.committed(transaction_id(ZERO, first.head)) == (first.head,)
        assert commit(v, first, ZERO, devices) == first.head
        assert w.current() == second.head
        with pytest.raises(Refused), serve(path, a, key, checkpoint=latest):
            pytest.fail("duplicate service")
    with pytest.raises(Refused):
        w.current()
    for bad in (None, prior, genesis, latest[:-1], latest + b"x"):
        with pytest.raises(Refused), serve(path, a, key, checkpoint=bad):
            pytest.fail("unauthorized restart")
    with pytest.raises(Refused), serve(path, a, key, initialize=True):
        pytest.fail("reinitialized")
    with (
        pytest.raises(Refused),
        serve(path, a, key, checkpoint=prior, pending=fork.head),
    ):
        pytest.fail("fork")
    with (
        pytest.raises(Refused),
        serve(path, a, key, checkpoint=genesis, pending=second.head),
    ):
        pytest.fail("gap")
    for wrong in (
        replace(a, vault=token_bytes(16)),
        replace(a, file=token_bytes(16)),
        replace(a, root=b"wrong"),
    ):
        with pytest.raises(Refused), serve(path, wrong, key, checkpoint=latest):
            pytest.fail("wrong binding")
    with (
        pytest.raises(Refused),
        serve(path, a, mldsa.MLDSA87PrivateKey.generate(), checkpoint=latest),
    ):
        pytest.fail("wrong witness key")
    for params in (
        {"checkpoint": latest},
        {"checkpoint": prior, "pending": second.head},
    ):
        with serve(path, a, key, **params) as reopened:
            assert reopened.checkpoint() == latest
            assert Vault(a, store, reopened).read(devices[0]) == b"2"


def test_challenge_is_bound_to_query_receipt_and_result(tmp_path, fixture):
    a, d, first, _, _, key = fixture
    with serve(tmp_path / "w", a, key, initialize=True) as w:
        nonce = token_bytes(32)
        query = [CURRENT]
        raw = w.checkpoint()
        response = [
            raw,
            b"",
            key.sign(answer_message(w._enrollment, nonce, query, raw, b"")),
        ]
        assert w._accept(nonce, query, response)[0] == raw
        with pytest.raises(Refused):
            w._accept(token_bytes(32), query, response)
        with pytest.raises(Refused):
            w._accept(nonce, [HISTORY, first.head], response)
        with pytest.raises(Refused):
            w._accept(nonce, query, [raw, b"changed", response[2]])
        with pytest.raises(Refused):
            w._accept(nonce, query, [raw[:-1], b"", response[2]])
        commit(Vault(a, Store(tmp_path / "s", initialize=True), w), first, ZERO, d)
        with pytest.raises(Refused):
            w._accept(nonce, query, response)


def test_signed_proposal_rechecked_by_service(tmp_path, fixture):
    a, _, first, _, _, key = fixture
    view = inspect(a, first.metadata, clock())
    metadata = decode(first.metadata)
    metadata[3][1] = bytes(4627)
    with serve(tmp_path / "w", a, key, initialize=True) as w:
        with pytest.raises(Refused):
            w._commit(
                ZERO, view, transaction_id(ZERO, first.head), metadata=encode(metadata)
            )
        with pytest.raises(Refused):
            w._commit(ZERO, view, ZERO, metadata=first.metadata)
        assert w.current() == ZERO


@pytest.mark.parametrize("mode", ["older", "missing", "changed", "gap"])
def test_log_damage_never_falls_back(tmp_path, fixture, mode):
    a, d, first, second, _, key = fixture
    with serve(tmp_path / "w", a, key, initialize=True) as w:
        v = Vault(a, Store(tmp_path / "s", initialize=True), w)
        commit(v, first, ZERO, d)
        commit(v, second, first.head, d)
        receipt = w.checkpoint()
        if mode == "missing":
            w.path.rename(tmp_path / "unavailable")
        else:
            with database(w.path, write=True) as db:
                if mode == "changed":
                    db.execute("UPDATE log SET receipt=? WHERE revision=1", (receipt,))
                else:
                    db.execute(
                        "DELETE FROM log WHERE revision=?", (1 if mode == "gap" else 2,)
                    )
        with pytest.raises(Refused):
            v.read(d[0])
        with pytest.raises(Refused):
            v.historical(first.head, d[1], owner_confirmed=True)
    with pytest.raises(Refused), serve(tmp_path / "w", a, key, checkpoint=receipt):
        pytest.fail("damaged log")


def test_paired_restore_needs_separate_high_water_mark(tmp_path, fixture):
    a, d, first, second, _, key = fixture
    args = (tmp_path / "w", tmp_path / "owner", a, key)
    store = Store(tmp_path / "s", initialize=True)
    with guarded(*args, initialize=True) as w:
        v = Vault(a, store, w)
        commit(v, first, ZERO, d)
        assert v.read(d[0]) == b"1"
        prior = w.checkpoint()
        shutil.copyfile(w.path, tmp_path / "old-w")
        shutil.copyfile(store.path, tmp_path / "old-s")
        commit(v, second, first.head, d)
        assert v.read(d[0]) == b"2"
        assert w._owner_pin.restart() == (w.checkpoint(), None)
    shutil.copyfile(tmp_path / "old-w", w.path)
    shutil.copyfile(tmp_path / "old-s", store.path)
    with pytest.raises(Refused), guarded(*args):
        pytest.fail("paired rollback")
    # An operator who also loses the independent pin has no freshness guarantee.
    with serve(args[0], a, key, checkpoint=prior) as old:
        assert Vault(a, store, old).read(d[0]) == b"1"


def test_pin_missing_during_and_after_session(tmp_path, fixture):
    a, d, first, _, _, key = fixture
    args = (tmp_path / "w", tmp_path / "p", a, key)
    with guarded(*args, initialize=True) as w:
        vault = Vault(a, Store(tmp_path / "s", initialize=True), w)
        commit(vault, first, ZERO, d)
        path = w._owner_pin.path
        path.rename(tmp_path / "held")
        with pytest.raises(Refused):
            vault.read(d[0])
    with pytest.raises(Refused), guarded(*args):
        pytest.fail("missing pin")
    assert not path.exists()


@pytest.mark.parametrize("after_publish", [False, True])
def test_process_loss_on_each_side_of_pin_update(tmp_path, fixture, after_publish):
    a, d, first, second, fork, key = fixture
    args = (tmp_path / "w", tmp_path / "p", a, key)
    store = Store(tmp_path / "s", initialize=True)
    with guarded(*args, initialize=True) as w:
        commit(Vault(a, store, w), first, ZERO, d)
        prior = w.checkpoint()
    pid = os.fork()
    if pid == 0:
        try:
            with guarded(*args) as child:
                if after_publish:
                    observe = child._owner_pin.observe

                    def stop(raw):
                        if raw != prior:
                            os._exit(88)
                        observe(raw)

                    child._owner_pin.observe = stop
                else:
                    reserve = child._owner_pin.reserve

                    def stop(*args):
                        reserve(*args)
                        os._exit(88)

                    child._owner_pin.reserve = stop
                commit(Vault(a, store, child), second, first.head, d)
        except BaseException:  # noqa: BLE001 - Any child exception must fail the drill.
            os._exit(89)
        os._exit(90)
    assert os.waitpid(pid, 0)[1] == 88 << 8
    assert OwnerPin(args[1], a, key.public_key().public_bytes_raw()).restart() == (
        prior,
        second.head,
    )
    with guarded(*args) as resumed:
        v = Vault(a, store, resumed)
        assert v.read(d[0]) == (b"2" if after_publish else b"1")
        with pytest.raises(Refused):
            commit(v, fork, first.head, d)
        assert commit(v, second, first.head, d) == second.head
        assert commit(v, second, first.head, d) == second.head
        assert resumed._owner_pin.restart() == (resumed.checkpoint(), None)
        assert v.read(d[1]) == b"2"


def test_single_successor_with_owner_reservation(tmp_path, fixture):
    a, d, first, second, fork, key = fixture
    with guarded(tmp_path / "w", tmp_path / "p", a, key, initialize=True) as w:
        v = Vault(a, Store(tmp_path / "s", initialize=True), w)
        commit(v, first, ZERO, d)

        def writer(package):
            try:
                return commit(v, package, first.head, d)
            except Refused:
                return None

        with ThreadPoolExecutor(max_workers=2) as pool:
            results = list(pool.map(writer, [fork, second]))
        assert results.count(None) == 1 and w.current() in results
        assert w._owner_pin.restart() == (w.checkpoint(), None)
