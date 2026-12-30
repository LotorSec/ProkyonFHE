"""Boundary and fail-closed checks for the optional synthetic owner."""

from itertools import repeat
import json
import subprocess

import pytest

from prokyon import compute

needs_native = pytest.mark.skipif(
    not compute._NATIVE.is_file(), reason="optional BGV owner not built"
)


def test_disabled_before_iteration():
    def trap():
        raise AssertionError("disabled adapter accessed input")
        yield

    with pytest.raises(PermissionError):
        compute.count_bits(trap())
    for enabled in (False, "1", 1, None):
        with pytest.raises(PermissionError):
            compute.count_bits(trap(), enabled=enabled)


@pytest.mark.parametrize("bits", [[-1], [2], [1.0], [None], [{}], "", {}, repeat(1)])
def test_bad_input(bits):
    with pytest.raises(ValueError):
        compute.count_bits(bits, enabled=True)


def test_no_fallback(monkeypatch, tmp_path):
    monkeypatch.setattr(compute, "_NATIVE", tmp_path / "missing")
    with pytest.raises(RuntimeError):
        compute.count_bits((1, 1), enabled=True)


@pytest.mark.parametrize("fake", [b"{}", b"[]", b'{"count":true}', b'{"count":2}', b""])
def test_fail_closed_on_malformed_owner_report(monkeypatch, fake):
    def broken(*args, **kwargs):
        return subprocess.CompletedProcess(args, 0, fake)

    monkeypatch.setattr(subprocess, "run", broken)
    with pytest.raises(RuntimeError):
        compute.count_bits((1,), enabled=True)


@needs_native
@pytest.mark.parametrize("bits", [
    (), (True,), (0, 1, 0, 1, 0), (0,) * 4096, (1,) * 4096,
    (1, 0) * 2048, (0,) * 2047 + (1, 1), (0,) * 4095 + (1,),
])
def test_packed_total(bits):
    answer = compute.count_bits(iter(bits), enabled=True)
    assert type(answer) is int and answer == sum(bits)


@needs_native
@pytest.mark.parametrize("payload", [b"\x00" * 4097, b"\x01\x02", b"\xff"])
def test_native_oversize_or_invalid(payload):
    proc = subprocess.run([compute._NATIVE], input=payload, capture_output=True, timeout=25)
    assert proc.returncode != 0 and not proc.stdout


@needs_native
def test_corrupted_reply_stops_before_decryption():
    proc = subprocess.run(
        [compute._NATIVE, "--test-mismatch"], input=b"\x01", capture_output=True,
        check=True, timeout=25,
    )
    assert json.loads(proc.stdout) == {"mismatch_rejected_before_decryption": True}
