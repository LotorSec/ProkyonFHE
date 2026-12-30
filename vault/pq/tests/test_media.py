"""Disposable PQM1 export, recovery and process-restart exercises."""

import errno
import os
import stat
import subprocess
import sys
from dataclasses import replace
from itertools import combinations
from pathlib import Path

import pytest

from prokyon import media
from prokyon.providers import ZERO, Refused
from prokyon.vault import change, seal, synthetic, verify_copy

SAMPLE = b"synthetic-media-fixture" * 37


@pytest.fixture(scope="module")
def vault():
    anchor, _, signer, devices, policy = synthetic()
    first = seal(anchor, policy, signer, SAMPLE)
    current = change(anchor, first, first.head, devices[0], policy, signer, "rekey")
    return anchor, devices[1], first, current


@pytest.fixture
def roots(tmp_path):
    paths = tuple(tmp_path / f"holder-{i}" for i in range(9))
    for root in paths:
        root.mkdir(mode=0o700)
    return paths


def files(package, roots):
    return [path / (package.head.hex() + ".pqm") for path in roots]


def test_subsets_and_storage_evidence(roots, vault):
    anchor, recovery, _, current = vault
    evidence = media.export_set(anchor, current, current.head, roots)
    records = files(current, roots)
    assert evidence.holders == len(records) == 9
    assert evidence.filesystems == len({p.stat().st_dev for p in records})
    assert evidence.total_bytes == sum(p.stat().st_size for p in records)
    for record in records:
        assert stat.S_IMODE(record.stat().st_mode) == 0o400
        assert SAMPLE not in record.read_bytes()
    for count, subset in enumerate(combinations(roots, 5), 1):
        recovered = media.load_set(anchor, current.head, reversed(subset))
        assert verify_copy(anchor, recovered, recovery, current.head) == SAMPLE
    assert count == 126
    for count, subset in enumerate(combinations(roots, 4), 1):
        with pytest.raises(Refused):
            media.load_set(anchor, current.head, subset)
        with pytest.raises(Refused):
            media.load_set(anchor, current.head, (*subset, subset[-1]))
    assert count == 126


def test_only_selected_version_and_enrollment(roots, vault):
    anchor, _, first, current = vault
    media.export_set(anchor, first, first.head, roots)
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots)
    with pytest.raises(Refused):
        media.export_set(anchor, first, current.head, roots)
    media.export_set(anchor, current, current.head, roots)
    assert all(len(list(root.iterdir())) == 2 for root in roots)
    assert media.load_set(anchor, current.head, roots) == current
    with pytest.raises(Refused):
        media.load_set(replace(anchor, file=bytes(16)), current.head, roots)
    for wrong in (ZERO, current.head[:-1], None):
        with pytest.raises(Refused):
            media.load_set(anchor, wrong, roots)
    # Old records cannot be promoted by changing their paths.
    for old, new in zip(files(first, roots), files(current, roots)):
        old.replace(new)
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots)


def test_erasures_and_distinct_indexes(roots, vault):
    anchor, _, _, current = vault
    media.export_set(anchor, current, current.head, roots)
    records = files(current, roots)
    records[0].unlink()
    records[1].chmod(0o600)
    raw = records[1].read_bytes()
    records[1].write_bytes(raw[:-1] + bytes([raw[-1] ^ 1]))
    records[2].chmod(0o600)
    records[2].write_bytes(records[3].read_bytes())
    roots[4].rename(roots[4].with_suffix(".offline"))
    package = media.load_set(anchor, current.head, roots)
    assert [f.index for f in package.fragments] == [3, 5, 6, 7, 8]
    records[5].unlink()
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots)


@pytest.mark.parametrize(
    "damage",
    ["version", "position", "length", "metadata", "short", "tail", "oversized"],
)
def test_bad_records_are_discarded(roots, vault, damage):
    anchor, _, _, current = vault
    media.export_set(anchor, current, current.head, roots)
    target = files(current, roots)[0]
    target.chmod(0o600)
    raw = target.read_bytes()
    if damage == "oversized":
        with target.open("wb") as f:
            f.truncate(media._LIMIT + 1)
    else:
        invalid = {
            "version": b"PQM2" + raw[4:],
            "position": raw[:4] + b"\x01" + raw[5:],
            "length": raw[:5] + bytes(4) + raw[9:],
            "metadata": raw[:9] + b"\x00" + raw[10:],
            "short": raw[:7],
            "tail": raw + b"\x00",
        }[damage]
        target.write_bytes(invalid)
    assert len(media.load_set(anchor, current.head, roots).fragments) == 8
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots[:5])


def test_preflight_before_any_write(roots, vault):
    anchor, _, _, current = vault
    parts = current.fragments
    for candidate in (
        replace(current, fragments=parts[:-1]),
        replace(current, fragments=parts[:-1] + parts[:1]),
        replace(current, fragments=parts[:-1] + (replace(parts[-1], data=b""),)),
    ):
        with pytest.raises(Refused):
            media.export_set(anchor, candidate, current.head, roots)
    for paths in (roots[:-1], roots + roots[:1], roots[:-1] + roots[:1]):
        with pytest.raises(Refused):
            media.export_set(anchor, current, current.head, paths)
    roots[-1].chmod(0o750)
    with pytest.raises(Refused):
        media.export_set(anchor, current, current.head, roots)
    assert all(not list(root.iterdir()) for root in roots)


def test_disallow_symlink_in_directory_chain(tmp_path, roots, vault):
    anchor, _, _, current = vault
    alias = tmp_path / "alias"
    alias.symlink_to(tmp_path)
    paths = (alias / roots[0].name, *roots[1:])
    with pytest.raises(Refused):
        media.export_set(anchor, current, current.head, paths)
    media.export_set(anchor, current, current.head, roots)
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, paths[:5])


@pytest.mark.parametrize("kind", ["fifo", "symlink", "hardlink", "public"])
def test_only_regular_private_records(tmp_path, roots, vault, kind):
    anchor, _, _, current = vault
    media.export_set(anchor, current, current.head, roots)
    path = files(current, roots)[0]
    other = tmp_path / "other"
    if kind == "fifo":
        path.unlink()
        os.mkfifo(path, mode=0o600)
    elif kind == "symlink":
        path.rename(other)
        path.symlink_to(other)
    elif kind == "hardlink":
        other.hardlink_to(path)
    else:
        path.chmod(0o644)
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots[:5])
    with pytest.raises(Refused):
        media.export_set(anchor, current, current.head, roots)


def test_create_only_and_idempotent(roots, vault):
    anchor, _, _, current = vault
    evidence = media.export_set(anchor, current, current.head, roots)
    records = files(current, roots)
    identities = [p.stat().st_ino for p in records]
    assert media.export_set(anchor, current, current.head, roots) == evidence
    assert identities == [p.stat().st_ino for p in records]
    records[-1].chmod(0o600)
    records[-1].write_bytes(b"conflicting record")
    with pytest.raises(Refused):
        media.export_set(anchor, current, current.head, roots)
    assert records[-1].read_bytes() == b"conflicting record"


def test_expired_policy(roots, vault, monkeypatch):
    anchor, _, _, current = vault
    media.export_set(anchor, current, current.head, roots)
    monkeypatch.setattr(media, "clock", lambda: 2**62)
    with pytest.raises(Refused):
        media.load_set(anchor, current.head, roots)
    with pytest.raises(Refused):
        media.export_set(anchor, current, current.head, roots)


@pytest.mark.parametrize("stage", ["file", "directory"])
def test_sync_failure_requires_retry(roots, vault, stage, monkeypatch):
    anchor, _, _, current = vault
    sync = os.fsync

    def interrupted(fd):
        if stat.S_ISDIR(os.fstat(fd).st_mode) == (stage == "directory"):
            raise OSError(errno.ENOSPC, "synthetic sync failure")
        sync(fd)

    with monkeypatch.context() as m:
        m.setattr(os, "fsync", interrupted)
        with pytest.raises(Refused):
            media.export_set(anchor, current, current.head, roots)
    assert len(list(roots[0].iterdir())) == int(stage == "directory")
    media.export_set(anchor, current, current.head, roots)
    assert media.load_set(anchor, current.head, roots) == current


@pytest.mark.parametrize("visible", [4, 5])
def test_interrupted_after_link_and_recovered_by_fresh_process(roots, vault, visible):
    anchor, _, _, current = vault
    pid = os.fork()
    if pid == 0:
        link = os.link
        count = 0

        def exit_after_link(*args, **kwargs):
            nonlocal count
            link(*args, **kwargs)
            count += 1
            if count == visible:
                os._exit(79)

        os.link = exit_after_link
        try:
            media.export_set(anchor, current, current.head, roots)
        finally:
            os._exit(80)
    assert os.waitpid(pid, 0)[1] == 79 << 8
    assert sum(len(list(root.iterdir())) for root in roots) == visible
    if visible == 4:
        with pytest.raises(Refused):
            media.load_set(anchor, current.head, roots)
    else:
        assert len(media.load_set(anchor, current.head, roots).fragments) == visible
    media.export_set(anchor, current, current.head, roots)
    # The second interpreter receives only public pins and five file locations.
    code = """
import sys
sys.path.insert(0, sys.argv[1])
from prokyon.media import load_set
from prokyon.vault import Anchor
anchor = Anchor(*map(bytes.fromhex, sys.argv[2:5]))
head = bytes.fromhex(sys.argv[5])
result = load_set(anchor, head, sys.argv[6:])
assert result.head == head and len(result.fragments) == 5
"""
    subprocess.run(
        [
            sys.executable,
            "-I",
            "-B",
            "-c",
            code,
            str(Path(media.__file__).parents[1]),
            anchor.vault.hex(),
            anchor.file.hex(),
            anchor.root.hex(),
            current.head.hex(),
            *roots[4:],
        ],
        check=True,
        timeout=30,
    )


def test_holder_moved_mid_export(roots, vault, monkeypatch):
    anchor, _, _, current = vault
    publish = media._publish
    moved = roots[0].with_suffix(".offline")

    def swap(*args):
        publish(*args)
        if not moved.exists():
            roots[0].rename(moved)
            roots[0].mkdir(mode=0o700)

    with monkeypatch.context() as m:
        m.setattr(media, "_publish", swap)
        with pytest.raises(Refused, match="placement changed"):
            media.export_set(anchor, current, current.head, roots)
    assert not list(roots[0].iterdir())
    assert len(list(moved.iterdir())) == 1
