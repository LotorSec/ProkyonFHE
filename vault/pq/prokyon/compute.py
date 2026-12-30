"""Optional synthetic BGV sum. This module never opens files from the vault."""

from collections.abc import Mapping
from itertools import islice
import json
from pathlib import Path
import subprocess

_NATIVE = Path(__file__).resolve().parents[1] / "fhe" / "build" / "count"
MAX_BITS = 4096


def _checked_job(bits, *, enabled=False):
    """Return the checked owner result and internal benchmark diagnostics."""
    if enabled is not True:
        raise PermissionError("synthetic encrypted computation is disabled")
    if isinstance(bits, (str, Mapping)):
        raise ValueError("expected bits")
    values = tuple(islice(bits, MAX_BITS + 1))
    if len(values) > MAX_BITS or any(
        type(bit) not in (int, bool) or bit not in (0, 1) for bit in values
    ):
        raise ValueError("expected at most 4096 bits")
    # Only the owner reads this pipe. Do not propagate application credentials.
    try:
        completed = subprocess.run(
            [_NATIVE], input=bytes(values), capture_output=True,
            env={"OMP_NUM_THREADS": "1"}, timeout=25, check=True,
        )
        report = json.loads(completed.stdout)
    except (OSError, subprocess.SubprocessError, ValueError) as exc:
        raise RuntimeError("synthetic BGV owner unavailable or failed") from exc
    if (
        type(report) is not dict
        or type(report.get("count")) is not int
        or report["count"] != sum(values)
    ):
        raise RuntimeError("synthetic BGV count failed verification")
    return report


def count_bits(bits, *, enabled=False) -> int:
    """Return one exact, locally verified integer for 0..4096 synthetic bits.

    Explicit opt-in is required. A missing native build or a failed check stops
    the request. No consent, delivery or remote computation is provided here.
    """
    return _checked_job(bits, enabled=enabled)["count"]
