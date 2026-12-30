"""Read-only receipt placement in a trusted, stable Linux mount namespace.

Receipt and ordinary ext4 peers use placement's direct-disk journal profile.
Only peers may also use single-device Btrfs on PCIe NVMe, directly or via one
single-slave mapper labelled LUKS. This checks only visible block ancestry.
"""

import os
import re
import struct
import sys
from contextlib import ExitStack
from pathlib import Path
from uuid import UUID

from . import placement
from .providers import Refused, require


def _btrfs_info(fd, mount_id):
    """Bind the filesystem ID to the open directory, never the source name."""
    import fcntl

    # Linux uapi linux/btrfs.h, _IOR(0x94, 31, struct btrfs_ioctl_fs_info_args).
    require(os.uname().machine in ("x86_64", "aarch64"))
    buf = bytearray(1024)
    # The path walk retains an O_PATH fd. Reopen that directory for ioctl.
    reader = os.open(".", os.O_DIRECTORY | os.O_RDONLY | os.O_NOFOLLOW, dir_fd=fd)
    try:
        require(placement._mount_id(reader) == mount_id)
        fcntl.ioctl(reader, 0x8400941F, buf)
    finally:
        os.close(reader)
    max_id, count, fsid = struct.unpack_from("=QQ16s", buf)
    require(max_id > 0 and count == 1 and any(fsid))
    return str(UUID(bytes=fsid)), str(max_id)


def _only_device(directory):
    (link,) = directory.iterdir()
    node = link.resolve(strict=True)
    require(link.name == node.name)
    number = (node / "dev").read_text().strip()
    require(re.fullmatch(r"[0-9]+:[0-9]+", number))
    require((placement._SYS / "dev/block" / number).resolve(strict=True) == node)
    return node


def _btrfs_ancestry(fd, mount_id):
    # Btrfs subvolumes have anonymous st_dev values which can differ from
    # mountinfo. Match the fd's mount ID and verify the whole subvolume mount.
    with (placement._PROC / "self/mountinfo").open("rb") as mounts:
        (fields,) = (row for row in map(bytes.split, mounts) if row[0] == mount_id)
    sep = fields.index(b"-", 6)
    require(len(fields) == sep + 4 and fields[sep + 1] == b"btrfs")
    require(re.fullmatch(rb"0:[0-9]+", fields[2]))
    options = fields[-1].split(b",")
    for flags in (fields[5].split(b","), options):
        require(b"rw" in flags and b"ro" not in flags)
    subvols = [f for f in options if f.startswith(b"subvol=")]
    require(fields[3].startswith(b"/") and subvols == [b"subvol=" + fields[3]])

    fsid, devid = _btrfs_info(fd, mount_id)
    fs = placement._SYS / "fs/btrfs" / fsid
    (info,) = (fs / "devinfo").iterdir()
    require(info.name == devid and (info / "fsid").read_text().strip() == fsid)
    for key, expected in (
        ("in_fs_metadata", "1"),
        ("missing", "0"),
        ("replace_target", "0"),
        ("writeable", "1"),
    ):
        require((info / key).read_text().strip() == expected)
    device = node = _only_device(fs / "devices")
    if re.fullmatch(r"dm-[0-9]+", device.name):
        require(device.parent == placement._SYS / "devices/virtual/block")
        require(re.match(r"CRYPT-LUKS[12]-", (device / "dm/uuid").read_text()))
        require((device / "dm/suspended").read_text().strip() == "0")
        node = _only_device(device / "slaves")

    # Same PCIe NVMe grouping as placement._domain, without ext4 journaling.
    lineage = node.relative_to(placement._SYS / "devices").parts
    require(re.fullmatch(r"pci[0-9a-f]{4}:[0-9a-f]{2}", lineage[0]))
    require(not any(p.startswith(("virtual", "virtio", "vmbus")) for p in lineage))
    disk = node.parent if (node / "partition").is_file() else node
    require(not any((disk / "slaves").iterdir()))
    require(re.fullmatch(r"nvme[0-9]+n[0-9]+", disk.name))
    controller = disk.parent
    require(re.fullmatch(r"nvme[0-9]+", controller.name))
    require((controller / "transport").read_text().strip() == "pcie")
    return controller, fsid, devid, device, node


def _snapshot(paths, files):
    receipt, *peers = [placement._directory(path, files) for path in paths]
    fd, dev, ino = receipt
    require(all(d != dev for _, d, _ in peers))
    require(len({(d, i) for _, d, i in peers}) == len(peers))
    placement._check_mounts([receipt])
    receipt_mount = placement._mount_id(fd)
    receipt_domain = placement._domain(dev)
    result = [(dev, ino, receipt_mount, (receipt_domain,))]
    for peer in peers:
        fd, dev, ino = peer
        mid = placement._mount_id(fd)
        require(mid != receipt_mount)
        if os.major(dev) == 0:
            ancestry = _btrfs_ancestry(fd, mid)
        else:
            placement._check_mounts([peer])
            ancestry = (placement._domain(dev),)
        require(ancestry[0] != receipt_domain)
        result.append((dev, ino, mid, ancestry))
    return tuple(result)


def require_independent(receipt_directory, others) -> tuple:
    """Return an ephemeral identity tuple in input order, receipt at index 0.

    Compare the original prefix if a later call appends peers. Peers may share
    media with each other. Do not persist this token or rely on it after changes.
    """
    try:
        require(sys.platform == "linux" and not isinstance(others, (str, bytes)))
        supplied = (receipt_directory, *others)
        require(len(supplied) > 1 and all(os.fspath(p) for p in supplied))
        paths = [Path(p).absolute() for p in supplied]
        require(not any(q in p.parents for p in paths for q in paths))
        with ExitStack() as files:
            initial = _snapshot(paths, files)
            require(initial == _snapshot(paths, files))
            return initial
    except (OSError, ValueError, TypeError, IndexError, OverflowError):
        raise Refused("independent receipt placement unconfirmed") from None
