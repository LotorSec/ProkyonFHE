"""Read-only, deliberately narrow Linux placement check for the synthetic lab."""

import os
import re
import stat
import sys
from contextlib import ExitStack
from dataclasses import dataclass
from pathlib import Path

from .providers import Refused, require

_SYS = Path("/sys")
_PROC = Path("/proc")
_COUNT = 9 + 2  # shard holders, recovery credential, witness


@dataclass(frozen=True)
class Placement:
    distinct_filesystems: int
    reasons: tuple[str, ...]

    @property
    def eligible(self) -> bool:
        return not self.reasons and self.distinct_filesystems == _COUNT

    def require_separate(self) -> None:
        require(self.eligible, "independent placement unconfirmed")


def _directory(path, stack):
    """Walk one component at a time and retain the final descriptor."""
    flags = os.O_PATH | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC
    require(path.anchor == "/" and ".." not in path.parts)
    fd = os.open("/", flags)
    try:
        for name in path.parts[1:]:
            child = os.open(name, flags, dir_fd=fd)
            os.close(fd)
            fd = child
    except BaseException:
        os.close(fd)
        raise
    stack.callback(os.close, fd)
    info = os.fstat(fd)
    require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700)
    return fd, info.st_dev, info.st_ino


def _mount_id(fd):
    rows = (_PROC / f"self/fdinfo/{fd}").read_bytes().splitlines()
    ids = [row.split()[1] for row in rows if row.startswith(b"mnt_id:")]
    require(len(ids) == 1 and ids[0].isdigit())
    return ids[0]


def _check_mounts(directories):
    """Match open handles to mount records, without trusting source names."""
    pending = {_mount_id(fd): dev for fd, dev, _ in directories}
    require(len(pending) == len(directories))
    matched = set()
    with (_PROC / "self/mountinfo").open("rb") as mounts:
        for line in mounts:
            fields = line.split()
            mid = fields[0]
            if mid not in pending:
                continue
            require(mid not in matched)
            matched.add(mid)
            dev = pending[mid]
            expected = f"{os.major(dev)}:{os.minor(dev)}".encode()
            require(fields[2] == expected and fields[3] == b"/")
            sep = fields.index(b"-", 6)
            require(len(fields) == sep + 4 and fields[sep + 1] == b"ext4")
            for raw in (fields[5], fields[-1]):
                flags = raw.split(b",")
                require(b"rw" in flags and b"ro" not in flags)
    require(matched == pending.keys())


def _domain(dev):
    """Collapse partitions, namespaces and USB LUNs. Reject stacked devices."""
    number = f"{os.major(dev)}:{os.minor(dev)}"
    node = (_SYS / "dev/block" / number).resolve(strict=True)
    lineage = node.relative_to(_SYS / "devices").parts
    require(re.fullmatch(r"pci[0-9a-f]{4}:[0-9a-f]{2}", lineage[0]))
    require(
        not any(part.startswith(("virtual", "virtio", "vmbus")) for part in lineage)
    )
    require((node / "dev").read_text().strip() == number)
    # This profile requires a visible inode-8 internal journal on this device.
    require((_PROC / "fs/jbd2" / f"{node.name}-8/info").is_file())
    disk = node.parent if (node / "partition").is_file() else node
    require(not any((disk / "slaves").iterdir()))
    if re.fullmatch(r"nvme[0-9]+n[0-9]+", disk.name):
        controller = disk.parent
        require(re.fullmatch(r"nvme[0-9]+", controller.name))
        require((controller / "transport").read_text().strip() == "pcie")
        return controller
    require(re.fullmatch(r"sd[a-z]+", disk.name) and disk.parent.name == "block")
    # Group ports of one USB controller, including multiple LUNs and hubs.
    for parent in disk.parents:
        if re.fullmatch(r"usb[0-9]+", parent.name):
            return parent.parent
        if re.fullmatch(r"ata[0-9]+", parent.name):
            return parent
    raise Refused("unsupported block topology")


def assess(roots, custody, witness) -> Placement:
    """Inspect existing private directories. Never creates or mounts storage."""
    count = 0
    reason = "expected nine holders and two private directories"
    try:
        require(sys.platform == "linux" and isinstance(roots, (tuple, list)))
        require(len(roots) == 9)
        reason = "private directory unavailable or unsafe"
        supplied = (*roots, custody, witness)
        require(all(os.fspath(p) for p in supplied))
        paths = [Path(p).absolute() for p in supplied]
        with ExitStack() as files:
            directories = [_directory(p, files) for p in paths]
            devs = {dev for _, dev, _ in directories}
            count = len(devs)
            reason = "duplicate or nested directories"
            require(len({(d, i) for _, d, i in directories}) == _COUNT)
            require(not any(q in p.parents for p in paths for q in paths))
            reason = "roles share a filesystem"
            require(count == _COUNT)
            reason = "unsupported, read-only or ambiguous mount"
            _check_mounts(directories)
            reason = "block ancestry or internal journal unconfirmed"
            domains = {dev: _domain(dev) for dev in devs}
            reason = "roles share a block ancestor"
            require(len(set(domains.values())) == _COUNT)
            reason = "placement changed during inspection"
            for path, (fd, dev, ino) in zip(paths, directories):
                again, d, i = _directory(path, files)
                require((dev, ino, _mount_id(fd)) == (d, i, _mount_id(again)))
            _check_mounts(directories)
            require(domains == {dev: _domain(dev) for dev in devs})
    except (OSError, ValueError, TypeError, IndexError):
        return Placement(count, (reason,))
    return Placement(count, ())
