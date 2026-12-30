"""Local-only checks. Optional native tests require the app's CPU build."""

from concurrent.futures import ThreadPoolExecutor
from dataclasses import replace
import json
from pathlib import Path
import sqlite3
import subprocess
from threading import Event

import pytest

from prokyon import broker
from prokyon.broker import Broker, Source, Refused, fixture


@pytest.fixture
def source():
    return Source(b"V"*16, b"F"*16, b"G"*16, 1, 1, fixture())


@pytest.fixture
def mock_cpu(monkeypatch):
    # Policy-only tests never require an installed evaluator or contact a service.
    def checked(_self, _op, _rows):
        return 321, {}
    monkeypatch.setattr(broker._Cpu, "checked", checked)


def prepare(b, op="sum"):
    q = b.request(op)
    b.preview(q)
    b.approve(q)
    return q


@pytest.mark.parametrize("message", [
    b"select", b"affine", b"decrypt", b"sum\0", b"SUM", b"/tmp/x", b"sum:42",
    b'{"op":"sum","path":"file"}', "sum", None, 0, b"a"*5000,
])
def test_request_schema_has_no_general_operations(tmp_path, message):
    b = Broker(tmp_path, lambda: pytest.fail("request reached storage"))
    with pytest.raises(Refused):
        b.request_assistant(message)


def test_requests_bounded_and_expired(tmp_path):
    clock = [20]
    b = Broker(tmp_path, lambda: pytest.fail("request reached storage"), clock=lambda: clock[0])
    ids = {b.request_assistant(b"sum") for _ in range(16)}
    assert len(ids) == 16
    with pytest.raises(Refused):
        b.request("sum")
    clock[0] += broker.LIFETIME
    assert b.request_assistant(b"sum") not in ids


@pytest.mark.parametrize("bad", [
    b"[]", b"{}", b"[" * 2000, b"1" * (broker.MAX_JSON + 1),
    b'[{"value":1,"other":2,"flag":0,"flag":1}]',
    b'[{"value":1,"other":2,"flag":true}]',
    b'[{"value":1,"other":2,"flag":1,"x":2}]',
    b'[{"value":1.0,"other":2,"flag":0}]',
    b'[{"value":1,"other":-1,"flag":0}]',
    b'[{"value":65536,"other":1,"flag":1}]',
    b'[{"value":0,"other":1,"flag":2}]',
    b'[{"value":0,"other":1}]',
    b'[' + b'{"value":0,"other":1,"flag":0},' * 4096 + b'{}]',
])
def test_invalid_document_never_approved(tmp_path, source, bad):
    b = Broker(tmp_path, lambda: replace(source, rows=bad))
    q = b.request("count")
    with pytest.raises(Refused):
        b.preview(q)
    with pytest.raises(Refused):
        b.approve(q)


def test_preview_and_separate_release(tmp_path, source, mock_cpu):
    b = Broker(tmp_path, lambda: source)
    q = b.request_assistant(b"sum")
    with pytest.raises(Refused):
        b.approve(q)
    text = b.preview(q)
    for required in ("sum(value)", "32 rows", "One integer", "UID", "Expires", "Revision 1",
                     "Policy 1", source.vault.hex(), source.file.hex(), source.generation.hex()):
        assert required in text
    with pytest.raises(Refused):
        b.evaluate(q)
    b.approve(q)
    with pytest.raises(Refused):
        b.release(q, confirmed=True)
    assert b.evaluate(q) == 321
    for bad in (False, 1, None, "yes"):
        with pytest.raises(Refused):
            b.release(q, confirmed=bad)
    assert b.release(q, confirmed=True) == 321
    with pytest.raises(Refused):
        b.release(q, confirmed=True)
    with pytest.raises(Refused):
        b.revoke(q)
    blob = (tmp_path / "numeric-consent.sqlite").read_bytes()
    assert source.rows not in blob and broker.sha384(source.rows).digest() not in blob


@pytest.mark.parametrize("change", [
    {"vault": b"v"*16}, {"file": b"f"*16}, {"generation": b"g"*16},
    {"epoch": 2}, {"revision": 2}, {"rows": fixture(31)},
    {"rows": fixture().replace(b'"value":7,', b'"value":8,', 1)},
])
@pytest.mark.parametrize("stage", ["approve", "evaluate", "release"])
def test_freshness_required_at_each_step(tmp_path, source, change, stage, mock_cpu):
    b = Broker(tmp_path, lambda: source)
    q = b.request("sum")
    b.preview(q)
    if stage != "approve":
        b.approve(q)
    if stage == "release":
        b.evaluate(q)
    source = replace(source, **change)
    with pytest.raises(Refused):
        getattr(b, stage)(q, **({"confirmed": True} if stage == "release" else {}))


@pytest.mark.parametrize("bad", [
    {"vault": b""}, {"file": b""}, {"generation": b""}, {"revision": 0},
    {"epoch": True}, {"revision": -1}, {"epoch": 2**63},
])
def test_source_ids_and_counters(tmp_path, source, bad):
    b = Broker(tmp_path, lambda: replace(source, **bad))
    with pytest.raises(Refused):
        prepare(b)


def test_policy_recheck_after_evaluation(tmp_path, source, monkeypatch):
    def replaced_file(*args):
        nonlocal source
        source = replace(source, revision=2)
        return 1, {}
    monkeypatch.setattr(broker._Cpu, "checked", replaced_file)
    b = Broker(tmp_path, lambda: source)
    q = prepare(b)
    with pytest.raises(Refused):
        b.evaluate(q)
    with pytest.raises(Refused):
        b.release(q, confirmed=True)


@pytest.mark.parametrize("stale", [-1, 300, 301])
def test_expired_or_reversed_time(tmp_path, source, stale, mock_cpu):
    now = [1000]
    b = Broker(tmp_path, lambda: source, clock=lambda: now[0])
    q = prepare(b)
    b.evaluate(q)
    now[0] += stale
    with pytest.raises(Refused):
        b.release(q, confirmed=True)


def test_approval_is_bound_to_one_session_and_signature(tmp_path, source, mock_cpu):
    b = Broker(tmp_path, lambda: source)
    q = prepare(b)
    with pytest.raises(Refused):
        Broker(tmp_path, lambda: source).evaluate(q)
    with sqlite3.connect(tmp_path / "numeric-consent.sqlite") as db:
        db.execute("UPDATE approvals SET signature=? WHERE id=?", (b"-", q))
    with pytest.raises(Refused):
        b.evaluate(q)


def test_revocation_in_flight(tmp_path, source, monkeypatch):
    started, finish = Event(), Event()

    def wait(*args):
        started.set()
        assert finish.wait(5)
        return 321, {}

    monkeypatch.setattr(broker._Cpu, "checked", wait)
    b = Broker(tmp_path, lambda: source)
    q = prepare(b)
    with ThreadPoolExecutor(max_workers=1) as pool:
        future = pool.submit(b.evaluate, q)
        assert started.wait(5)
        b.revoke(q)
        finish.set()
        with pytest.raises(Refused):
            future.result(timeout=5)
    with pytest.raises(Refused):
        b.release(q, confirmed=True)


@pytest.mark.parametrize("phase", ["pending", "previewed", "approved", "checked"])
def test_revoke(tmp_path, source, phase, mock_cpu):
    b = Broker(tmp_path, lambda: source)
    q = b.request("sum")
    if phase != "pending":
        b.preview(q)
    if phase in ("approved", "checked"):
        b.approve(q)
    if phase == "checked":
        b.evaluate(q)
    b.revoke(q)
    with pytest.raises(Refused):
        b.evaluate(q)
    with pytest.raises(Refused):
        b.release(q, confirmed=True)


def test_concurrent_budget_survives_restart_and_rewrap(tmp_path, source, mock_cpu):
    def run(op):
        b = Broker(tmp_path, lambda: source)
        q = prepare(b, op)
        b.evaluate(q)
        try:
            return b.release(q, confirmed=True)
        except Refused as exc:
            assert "disclosure limit" in str(exc)
            return None

    with ThreadPoolExecutor(max_workers=3) as pool:
        assert list(pool.map(run, ("sum", "weighted", "average"))).count(321) == 1
    source = replace(source, revision=2, epoch=2)
    assert run("sum") is None and run("count") == 321 and run("count") is None
    source = replace(source, generation=b"g"*16)
    assert run("sum") == 321


@pytest.mark.parametrize("op,n", [("select", 32), ("affine", 32), ("sum", 7), ("average", 1)])
def test_no_row_or_small_cohort_release(tmp_path, source, mock_cpu, op, n):
    b = Broker(tmp_path, lambda: replace(source, rows=fixture(n)))
    q = prepare(b, op)
    b.evaluate(q)
    with pytest.raises(Refused):
        b.release(q, confirmed=True)


def test_invalid_worker_output_fails_closed(tmp_path, source, monkeypatch):
    def malformed(*args):
        return {"verified": True, "sum": True, "gpu": False, "remote": False,
                "values": [0] * 32, "backend": "bgv-cpu", "ninefold": False}
    monkeypatch.setattr(broker, "_run", malformed)
    b = Broker(tmp_path, lambda: source)
    for op in broker._OPS:
        q = prepare(b, op)
        with pytest.raises(Refused):
            b.evaluate(q)
        with pytest.raises(Refused):
            b.release(q, confirmed=True)


def test_worker_unavailable_has_no_plaintext_fallback(tmp_path, source):
    b = Broker(tmp_path, lambda: source, bin_dir=tmp_path, count=tmp_path / "missing")
    for op in broker._OPS:
        q = prepare(b, op)
        with pytest.raises(Refused):
            b.evaluate(q)


def test_unavailable_source_is_private(tmp_path, source, mock_cpu):
    def current():
        if unavailable:
            raise RuntimeError("private file path")
        return source
    unavailable = False
    b = Broker(tmp_path, current)
    q = prepare(b)
    b.evaluate(q)
    unavailable = True
    with pytest.raises(Refused, match="^current file unavailable$"):
        b.release(q, confirmed=True)


def test_ckks_range_checked_before_approval(tmp_path, source):
    b = Broker(tmp_path, lambda: replace(source, rows=b'[{"value":101,"other":1,"flag":0}]'))
    for op in ("average", "affine", "weighted"):
        with pytest.raises(Refused):
            prepare(b, op)


def native(path: Path) -> None:
    if not path.is_file():
        pytest.skip(f"optional CPU owner {path.name} was not built")


@pytest.mark.parametrize("n", [1, 7, 8, 4095, 4096])
def test_native_maximum_sum(tmp_path, source, n):
    native(broker._NATIVE)
    payload = json.dumps([{"value": 65535, "other": 0, "flag": 1}] * n).encode()
    b = Broker(tmp_path, lambda: replace(source, rows=payload))
    q = prepare(b)
    assert b.evaluate(q) == 65535 * n
    if n >= 8:
        assert b.release(q, confirmed=True) == 65535 * n


def test_native_rejects_partial_or_oversize_sum():
    native(broker._NATIVE)
    for payload in (b"\x01", b"\x00"*8194):
        result = subprocess.run([broker._NATIVE, "--sum-u16"], input=payload,
                                capture_output=True, timeout=25)
        assert result.returncode != 0 and not result.stdout


@pytest.mark.parametrize("owner", ["prokyon-compute", "prokyon-select"])
def test_inline_local_only_rejects_paths_and_oversize(owner):
    path = broker._CPU_DIR / owner
    native(path)
    for payload in (b'{"path":"/tmp/test.prokyon"}', b" " * (2*1024*1024 + 1)):
        result = subprocess.run([path, "--pipe-inline"], input=payload, capture_output=True, timeout=30)
        assert result.returncode != 0 and "error" in json.loads(result.stdout)


@pytest.mark.parametrize("op", list(broker._OPS))
def test_native_full_batch(tmp_path, source, op):
    if op in ("count", "sum"):
        native(broker._NATIVE)
    elif op == "select":
        native(broker._CPU_DIR / "prokyon-select")
    else:
        native(broker._CPU_DIR / "prokyon-compute")
        native(broker._CPU_DIR / "prokyon-worker")
    payload = fixture(4096)
    rows = json.loads(payload)
    expected = {
        "count": sum(r["flag"] for r in rows),
        "sum": sum(r["value"] for r in rows),
        "select": [r["value"] if r["flag"] else r["other"] for r in rows],
        "average": sum(r["value"] for r in rows) / 4096,
        "weighted": sum((3*r["value"] + r["other"]) / 4 for r in rows),
        "affine": [1 + r["value"] / 2 for r in rows],
    }[op]
    b = Broker(tmp_path, lambda: replace(source, rows=payload))
    q = prepare(b, op)
    answer = b.evaluate(q)
    assert answer == expected
    if isinstance(answer, list):
        with pytest.raises(Refused):
            b.release(q, confirmed=True)
    else:
        assert b.release(q, confirmed=True) == expected
