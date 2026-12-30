"""The actual same-disk check must fail. All hardware in other tests is fake."""

import fcntl
import os
import stat
import struct
from uuid import UUID

import pytest

from prokyon import placement
from prokyon.providers import Refused
from prokyon.receipt_media import require_independent


@pytest.fixture
def paths(tmp_path):
    dirs = [tmp_path / name for name in ("receipt", "store", "witness")]
    for path in dirs:
        path.mkdir(mode=0o700)
    return dirs


def test_same_host_read_only(paths):
    before = [p.stat().st_mtime_ns for p in paths]
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])
    assert [p.stat().st_mtime_ns for p in paths] == before
    assert not any(list(p.iterdir()) for p in paths)


@pytest.fixture
def kernel(tmp_path, paths, monkeypatch):
    """Keep the real path walk and override device numbers and kernel metadata."""
    sysfs, proc = tmp_path / "sys", tmp_path / "proc"
    monkeypatch.setattr(placement, "_SYS", sysfs)
    monkeypatch.setattr(placement, "_PROC", proc)
    (sysfs / "dev/block").mkdir(parents=True)
    (proc / "self").mkdir(parents=True)
    mounts = proc / "self/mountinfo"
    mounts.write_text(
        "1 0 259:1 / /r rw - ext4 /dev/ignored rw\n"
        "2 0 259:2 / /s rw - ext4 /dev/ignored rw\n"
    )

    def device(node, number):
        node.mkdir(parents=True)
        (node / "dev").write_text(number)
        (sysfs / "dev/block" / number).symlink_to(node)
        return node

    def nvme(index, controller):
        root = sysfs / f"devices/pci0000:00/nvme/nvme{controller}"
        disk = root / f"nvme{controller}n{index}"
        (disk / "slaves").mkdir(parents=True)
        (root / "transport").write_text("pcie")
        part = device(disk / f"{disk.name}p1", f"259:{index}")
        (part / "partition").write_text("1")
        journal = proc / f"fs/jbd2/{part.name}-8"
        journal.mkdir(parents=True)
        (journal / "info").touch()
        return part

    receipt = nvme(1, 0)
    store = nvme(2, 1)
    same_controller = nvme(3, 0)
    peer_dev = os.makedev(259, 2)
    walk = placement._directory
    receipt_ino = paths[0].stat().st_ino

    def directory(path, files):
        fd, _, ino = walk(path, files)
        return fd, os.makedev(259, 1) if ino == receipt_ino else peer_dev, ino

    def mount_id(fd):
        return b"1" if os.fstat(fd).st_ino == receipt_ino else b"2"

    monkeypatch.setattr(placement, "_directory", directory)
    monkeypatch.setattr(placement, "_mount_id", mount_id)

    def configure(profile="ext4", fault=""):
        nonlocal peer_dev
        if fault == "journal":
            (proc / f"fs/jbd2/{receipt.name}-8/info").unlink()
        if profile == "ext4":
            if fault == "controller":
                peer_dev = os.makedev(259, 3)
                mounts.write_text(mounts.read_text().replace("259:2", "259:3"))
            return

        peer_dev = os.makedev(0, 46)
        mounts.write_text(
            mounts.read_text().splitlines()[0] + "\n"
            "2 0 0:41 /@ /s rw - btrfs /dev/ignored rw,subvolid=256,subvol=/@\n"
        )
        # A misleading source string must not determine the physical ancestry.
        backing = same_controller if fault == "controller" else store
        if profile == "luks":
            mapper = device(sysfs / "devices/virtual/block/dm-0", "253:0")
            (mapper / "dm").mkdir()
            (mapper / "dm/uuid").write_text(
                "LVM-1" if fault == "dm" else "CRYPT-LUKS2-synthetic"
            )
            (mapper / "dm/suspended").write_text("0")
            slaves = mapper / "slaves"
            slaves.mkdir()
            (slaves / backing.name).symlink_to(backing)
            if fault == "multiple-slaves":
                (slaves / receipt.name).symlink_to(receipt)
            backing = mapper

        fsid = UUID(int=1)
        fs = sysfs / "fs/btrfs" / str(fsid)
        info = fs / "devinfo/3"
        info.mkdir(parents=True)
        (info / "fsid").write_text(str(fsid))
        (info / "in_fs_metadata").write_text("1")
        (info / "missing").write_text("1" if fault == "missing" else "0")
        (info / "writeable").write_text("1")
        (info / "replace_target").write_text("0")
        devices = fs / "devices"
        devices.mkdir()
        (devices / backing.name).symlink_to(backing)
        if fault == "multiple-devices":
            (devices / receipt.name).symlink_to(receipt)
        if fault == "alias":
            (backing / "dev").write_text("259:1")
        if fault == "bind":
            mounts.write_text(mounts.read_text().replace(" /@ ", " /@/sub "))

        def ioctl(fd, request, buf):
            assert mount_id(fd) == b"2" and request == 0x8400941F
            count = 2 if fault == "degraded" else 1
            struct.pack_into("=QQ16s", buf, 0, 3, count, fsid.bytes)
            return 0

        monkeypatch.setattr(fcntl, "ioctl", ioctl)

    return configure


@pytest.mark.parametrize("profile", ["ext4", "btrfs", "luks"])
def test_shared_peer_media_and_stable_prefix(kernel, paths, profile):
    kernel(profile)
    original = require_independent(paths[0], iter(paths[1:2]))
    assert len(original) == 2
    assert require_independent(paths[0], paths[1:])[:2] == original


@pytest.mark.parametrize("profile", ["ext4", "btrfs", "luks"])
def test_two_namespaces_one_controller(kernel, paths, profile):
    kernel(profile, "controller")
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])


@pytest.mark.parametrize(
    "fault",
    [
        "journal",
        "bind",
        "dm",
        "multiple-slaves",
        "missing",
        "multiple-devices",
        "degraded",
        "alias",
    ],
)
def test_ambiguous_or_unsupported(kernel, paths, fault):
    kernel("luks", fault)
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])


@pytest.mark.parametrize("index", [0, 1])
def test_read_only_mount(kernel, paths, index):
    kernel("btrfs")
    mounts = placement._PROC / "self/mountinfo"
    lines = mounts.read_text().splitlines(keepends=True)
    lines[index] = lines[index].replace(" rw ", " ro ")
    mounts.write_text("".join(lines))
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])


def test_btrfs_only_allowed_for_peers(kernel, paths):
    kernel("btrfs")
    with pytest.raises(Refused):
        require_independent(paths[1], [paths[0]])


@pytest.mark.parametrize("field", [stat.ST_MODE, stat.ST_UID])
def test_unsafe_receipt_directory(kernel, paths, field, monkeypatch):
    fstat = os.fstat
    receipt_ino = paths[0].stat().st_ino

    def unsafe(fd):
        info = fstat(fd)
        if info.st_ino != receipt_ino:
            return info
        values = list(info)
        values[field] += 1
        return os.stat_result(values)

    monkeypatch.setattr(os, "fstat", unsafe)
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])


def test_invalid_paths_and_inputs(kernel, paths):
    receipt, store, witness = paths
    duplicate = receipt.parent / "alias"
    duplicate.symlink_to(receipt)
    child = store / "child"
    child.mkdir(mode=0o700)
    for candidate in (
        duplicate,
        receipt / "missing",
        "",
        store,
        receipt / ".." / "receipt",
    ):
        with pytest.raises(Refused):
            require_independent(candidate, [store])
    for peers in ([], [store, store], [store, child], str(witness), None):
        with pytest.raises(Refused):
            require_independent(receipt, peers)


def test_changed_during_check(kernel, paths, monkeypatch):
    walk = placement._directory
    calls = 0

    def changed(path, files):
        nonlocal calls
        calls += 1
        fd, dev, ino = walk(path, files)
        return fd, dev, ino + (calls > len(paths))

    monkeypatch.setattr(placement, "_directory", changed)
    with pytest.raises(Refused):
        require_independent(paths[0], paths[1:])
