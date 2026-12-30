"""All block, mount and journal metadata in the positive tests is synthetic."""

import os

import pytest

from prokyon import placement
from prokyon.providers import Refused


@pytest.fixture
def private(tmp_path):
    paths = [tmp_path / str(i) for i in range(11)]
    for path in paths:
        path.mkdir(mode=0o700)
    return paths


def report(paths):
    return placement.assess(paths[:9], paths[9], paths[10])


def test_local_directory_check_is_read_only(private):
    before = [p.stat().st_mtime_ns for p in private]
    result = report(private)
    assert result.distinct_filesystems == 1 and not result.eligible
    assert result.reasons == ("roles share a filesystem",)
    with pytest.raises(Refused):
        result.require_separate()
    assert [p.stat().st_mtime_ns for p in private] == before
    assert not any(list(p.iterdir()) for p in private)


@pytest.mark.parametrize(
    "fault",
    [
        "duplicate",
        "nested",
        "link",
        "parent-link",
        "unsafe",
        "missing",
        "empty",
        "traversal",
    ],
)
def test_directory_refusals(private, fault):
    last = private[-1]
    if fault == "duplicate":
        private[-1] = private[1]
    elif fault == "nested":
        private[-1] = private[1] / "sub"
        private[-1].mkdir(mode=0o700)
    elif fault == "link":
        private[-1] = last.parent / "alias"
        private[-1].symlink_to(last)
    elif fault == "parent-link":
        alias = last.parent / "alias"
        alias.symlink_to(last.parent)
        private[-1] = alias / last.name
    elif fault == "unsafe":
        last.chmod(0o750)
    elif fault == "missing":
        private[-1] = last / "never-create"
    elif fault == "empty":
        private[-1] = ""
    elif fault == "traversal":
        private[-1] = last / ".." / last.name
    result = report(private)
    assert not result.eligible and result.reasons
    assert result.reasons != ("roles share a filesystem",)
    assert str(last.parent) not in repr(result)
    assert not (last / "never-create").exists()


def test_wrong_holder_count(private):
    for roots in (None, private[:8], private[:10], str(private[0])):
        assert not placement.assess(roots, *private[-2:]).eligible


def make_kernel(monkeypatch, private, *, bus="ata", shared=False):
    base = private[0].parent
    sysfs, proc = base / "sys", base / "proc"
    monkeypatch.setattr(placement, "_SYS", sysfs)
    monkeypatch.setattr(placement, "_PROC", proc)
    (proc / "self/fdinfo").mkdir(parents=True)
    (sysfs / "dev/block").mkdir(parents=True)
    mounts = []
    devices = []
    for i in range(11):
        # In the shared examples the witness shares the last holder's disk,
        # controller, or USB bridge despite a distinct filesystem number.
        host = 8 if shared and i == 10 else i
        controller = sysfs / f"devices/pci0000:00/0000:00:{host:02d}.0"
        number = f"8:{i}"
        if bus == "nvme":
            disk = controller / f"nvme/nvme{host}/nvme{host}n{i + 1}"
        elif bus == "usb":
            disk = controller / f"usb{host}/1-1/host{i}/block/sd{chr(97 + i)}"
        else:
            disk = controller / f"ata{host}/host{host}/block/sd{chr(97 + host)}"
        (disk / "slaves").mkdir(parents=True, exist_ok=True)
        if bus == "nvme":
            (disk.parent / "transport").write_text("pcie\n")
        if bus == "ata":
            node = disk / (disk.name + str(i + 1))
            node.mkdir()
            (node / "partition").write_text(str(i + 1))
        else:
            node = disk
        (node / "dev").write_text(number)
        devices.append(node)
        (sysfs / "dev/block" / number).symlink_to(node)
        journal = proc / "fs/jbd2" / (node.name + "-8")
        journal.mkdir(parents=True)
        (journal / "info").touch()
        (proc / f"self/fdinfo/{i}").write_text(f"mnt_id:\t{i + 1}\n")
        mounts.append(
            f"{i + 1} 0 {number} / /m{i} rw,nosuid shared:5 - ext4 /dev/synthetic rw\n"
        )
    (proc / "self/mountinfo").write_text("".join(mounts))

    def directory(path, stack):
        i = private.index(path)
        return i, os.makedev(8, i), 17

    monkeypatch.setattr(placement, "_directory", directory)
    return devices


@pytest.mark.parametrize("bus", ["ata", "nvme", "usb"])
@pytest.mark.parametrize("shared", [True, False])
def test_synthetic_ancestry(private, monkeypatch, bus, shared):
    make_kernel(monkeypatch, private, bus=bus, shared=shared)
    result = report(private)
    assert result.distinct_filesystems == 11
    if shared:
        assert not result.eligible and result.reasons == (
            "roles share a block ancestor",
        )
    else:
        assert result.eligible and not result.reasons
        result.require_separate()


@pytest.mark.parametrize(
    "fault",
    [
        "network",
        "overlay",
        "btrfs",
        "readonly",
        "super-ro",
        "bind",
        "missing",
        "wrong-device",
        "ambiguous",
        "bad-header",
        "malformed-id",
    ],
)
def test_rejected_mounts(private, monkeypatch, fault):
    make_kernel(monkeypatch, private)
    mounts = placement._PROC / "self/mountinfo"
    original = mounts.read_text()
    altered = {
        "network": original.replace("ext4", "nfs4", 1),
        "overlay": original.replace("ext4", "overlay", 1),
        "btrfs": original.replace("ext4", "btrfs", 1),
        "readonly": original.replace("rw,", "ro,", 1),
        "super-ro": original.replace(" rw\n", " ro\n", 1),
        "bind": original.replace(" / ", " /nested ", 1),
        "missing": original.partition("\n")[2],
        "wrong-device": original.replace("8:0", "8:1", 1),
        "ambiguous": original * 2,
        "bad-header": original.replace(" - ", " ", 1),
        "malformed-id": original,
    }
    mounts.write_text(altered[fault])
    if fault == "malformed-id":
        (placement._PROC / "self/fdinfo/0").write_text("mnt_id:\n")
    assert report(private).reasons == ("unsupported, read-only or ambiguous mount",)


@pytest.mark.parametrize(
    "fault",
    [
        "missing-sysfs",
        "no-journal",
        "dm-0",
        "md1",
        "no-slaves",
        "stack",
        "bad-number",
        "network",
    ],
)
def test_unverified_topology(private, monkeypatch, fault):
    devices = make_kernel(monkeypatch, private, bus="nvme")
    node = devices[0]
    by_number = placement._SYS / "dev/block/8:0"
    if fault == "missing-sysfs":
        by_number.unlink()
    elif fault == "no-journal":
        (placement._PROC / f"fs/jbd2/{node.name}-8/info").unlink()
    elif fault in ("dm-0", "md1"):
        stack = placement._SYS / "devices/virtual/block" / fault
        (stack / "slaves").mkdir(parents=True)
        (stack / "slaves" / devices[-1].name).symlink_to(devices[-1])
        (stack / "dev").write_text("8:0")
        by_number.unlink()
        by_number.symlink_to(stack)
    elif fault == "no-slaves":
        (node / "slaves").rmdir()
    elif fault == "stack":
        (node / "slaves" / devices[-1].name).symlink_to(devices[-1])
    elif fault == "bad-number":
        (node / "dev").write_text("8:3")
    elif fault == "network":
        (node.parent / "transport").write_text("tcp")
    assert report(private).reasons == (
        "block ancestry or internal journal unconfirmed",
    )


def test_changed_placement(private, monkeypatch):
    make_kernel(monkeypatch, private)
    directory = placement._directory
    calls = 0

    def changed(path, stack):
        nonlocal calls
        calls += 1
        fd, dev, ino = directory(path, stack)
        return fd, dev, ino if calls <= 11 else ino + 1

    monkeypatch.setattr(placement, "_directory", changed)
    assert report(private).reasons == ("placement changed during inspection",)
