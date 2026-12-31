"""Exercise the actual archive and broker together, including worker-free recovery."""

from contextlib import closing
from hashlib import sha256
import json
import os
from pathlib import Path

import pytest

from tools import desktop_bridge as bridge
from tools.desktop_bridge import Session
from prokyon.broker import fixture
from prokyon.consent import MAX_JSON
from prokyon.providers import Refused


@pytest.mark.parametrize(
    "action", ["preview", "preview-count", "preview-weighted", "preview-average"]
)
def test_verified_local_answer(tmp_path, action):
    rows = json.loads(fixture(4096))
    total = sum(row["value"] for row in rows)
    expected = {
        "preview": total,
        "preview-count": sum(row["flag"] for row in rows),
        "preview-weighted": sum(
            0.75 * row["value"] + 0.25 * row["other"] for row in rows
        ),
        "preview-average": total / len(rows),
    }
    owner = Session(tmp_path, Path(__file__).resolve().parents[2] / "build/cpu")
    start = owner.step("create")
    preview = owner.step(action)
    assert start["generation"] in preview["preview"] and not preview["result"]
    with pytest.raises(ValueError):
        owner.step("release")
    assert not owner.step("approve")["result"]
    reply = owner.step("release")
    assert float(reply["result"]) == pytest.approx(expected[action], abs=1e-6)
    assert owner.step("revoke")["state"] == "ready"
    with pytest.raises(ValueError):
        owner.step("preview-count")


def test_storage_alone(tmp_path):
    owner = Session(tmp_path, tmp_path / "no-workers")
    owner.step("create")
    assert owner.step("verify")["ok"] and owner.step("recover")["ok"]
    assert owner.broker is None
    with pytest.raises(ValueError):
        owner.step("preview-export")


@pytest.mark.parametrize("data", [
    b"", b"[]", b"[0,1,2,3,4,5,6]", b"[1,2,3,4,5,6,7,true]",
    b"[1,2,3,4,5,6,7,1.0]", b"[1,2,3,4,5,6,7,65536]", b"[1,2,3,4,5,6,7,-1]",
    b'[1,2,3,4,5,6,7,"1"]', b"[1,2,3,4,5,6,7,[8]]", b'{"value":42}',
    b"[1,2,3,4,5,6,7,8]\n[1]", b"[1,2,3,4,5,6,7,8]\xff",
    json.dumps([1] * 4097).encode(), b" " * MAX_JSON + b"[1,2,3,4,5,6,7,8]",
])
def test_file_rejects_noncanonical_input(data):
    with pytest.raises((Refused, ValueError)):
        bridge.integers(data)


def test_selection_is_one_bounded_regular_file(tmp_path):
    huge = tmp_path / "oversized.json"
    huge.write_bytes(b" " * (MAX_JSON + 1))
    pipe = tmp_path / "pipe.json"
    os.mkfifo(pipe)
    for path in (huge, pipe, tmp_path):
        fd = os.open(path, os.O_PATH)
        with pytest.raises(Refused):
            bridge.read_selection(fd)
        with pytest.raises(OSError):
            os.fstat(fd)


@pytest.fixture
def local_owner(tmp_path):
    if not bridge._NATIVE.is_file():
        pytest.skip("Build the optional BGV owner to test file totals.")
    pin = sha256(bridge._NATIVE.read_bytes()).hexdigest()
    with closing(Session(tmp_path, tmp_path, owner_digest=pin)) as owner:
        yield owner


@pytest.mark.parametrize("values", [[0, 1, 65535, 10, 20, 30, 40, 50], [65535] * 4096])
def test_file_local_bgv_total(tmp_path, local_owner, values):
    path = tmp_path / "chosen.json"
    raw = json.dumps(values).encode()
    path.write_bytes(raw)
    owner = local_owner
    preview = owner.step("import", selection=os.open(path, os.O_PATH))
    assert preview["bytes"] == len(raw) and preview["rows"] == len(values)
    assert preview["state"] == "pending" and not preview["result"]
    assert preview["preview"].startswith(f"sum(value) · {len(values)} rows · value\n")
    assert "local owner" in preview["preview"] and "Expires" in preview["preview"]
    assert path.read_bytes() == raw
    path.unlink()  # Subsequent steps can only use the reviewed encrypted copy.
    for action in ("create", "verify", "recover", "preview", "preview-count", "preview-average"):
        with pytest.raises(Refused):
            owner.step(action)
    with pytest.raises(ValueError):
        owner.step("release")
    approved = owner.step("approve")
    assert approved["preview"] == preview["preview"] and not approved["result"]
    assert owner.step("release")["result"] == str(sum(values))
    with pytest.raises(ValueError):
        owner.step("release")
    assert not owner.step("revoke")["result"]
    with pytest.raises(Refused):
        owner.step("import")


def test_file_stale_consent_cannot_release(tmp_path, local_owner):
    path = tmp_path / "integers.json"
    path.write_bytes(b"[1,2,3,4,5,6,7,8]")
    local_owner.step("import", selection=os.open(path, os.O_PATH))
    assert not local_owner.step("approve")["result"]
    broker = local_owner.broker
    expired_at = broker._clock() + bridge.LIFETIME
    broker._clock = lambda: expired_at
    with pytest.raises(ValueError):
        local_owner.step("release")


def test_file_requires_the_matching_cpu_owner(monkeypatch, tmp_path, local_owner):
    path = tmp_path / "integers.json"
    path.write_bytes(b"[1,2,3,4,5,6,7,8]")
    local_owner.step("import", selection=os.open(path, os.O_PATH))
    different = tmp_path / "count"
    monkeypatch.setattr(bridge, "_NATIVE", different)
    with pytest.raises(OSError):
        local_owner.step("approve")
    different.write_bytes(b"not a trusted executable")
    different.chmod(0o700)
    with pytest.raises(Refused):
        local_owner.step("approve")
    with pytest.raises(ValueError):
        local_owner.step("release")
