"""Exercise the actual archive and broker together, including worker-free recovery."""

import json
from pathlib import Path

import pytest

from tools.desktop_bridge import Session
from prokyon.broker import fixture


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
