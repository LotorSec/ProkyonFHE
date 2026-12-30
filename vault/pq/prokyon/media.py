"""Opt-in PQL1 recovery media. Trusted callers supply roots, anchor and current head.

No plaintext or keys. Publication is create-only per holder, never a transaction
across disks. A successful load still needs an authorized, fresh authenticated open.
"""

import os
import stat
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
from itertools import islice
from pathlib import Path
from struct import Struct

from .providers import MAX, ZERO, Refused, array, fixed, integer, require
from .storage import Fragment, Ninefold
from .vault import Package, clock, inspect, reconstruct

_HEADER = Struct(">4sBI")  # transport version, position, PQL1 metadata length
_METADATA = 128 << 10
_WIDTH = (MAX + 16 + 4) // 5
_LIMIT = _HEADER.size + _METADATA + _WIDTH


@dataclass(frozen=True)
class MediaEvidence:
    holders: int
    filesystems: int  # distinct st_dev numbers, not an assertion of independence
    total_bytes: int  # logical size of all nine records, regardless of retries


def _name(expected):
    require(fixed(expected, 48) != ZERO, "current checkpoint required")
    return expected.hex() + ".pqm"


def _roots(roots, minimum):
    require(not isinstance(roots, (str, bytes, os.PathLike)))
    paths = tuple(islice(roots, 10))
    require(minimum <= len(paths) <= 9, "incorrect holder count")
    return paths


def _private(info):
    require(info.st_uid == os.geteuid() and not info.st_mode & 0o077)


@contextmanager
def _directory(root):
    """Pin an existing private directory without following any symlink."""
    path = Path(root)
    require(".." not in path.parts)
    flags = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC
    fd = os.open(path.anchor or ".", flags)
    try:
        for part in path.parts[1 if path.anchor else 0 :]:
            previous = fd
            fd = os.open(part, flags, dir_fd=previous)
            os.close(previous)
        _private(os.fstat(fd))
        yield fd
    finally:
        os.close(fd)


def _read(directory, name, *, publication=None):
    # O_PATH pins the inode without opening a device or waiting on a FIFO.
    entry = os.open(name, os.O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC, dir_fd=directory)
    try:
        info = os.fstat(entry)
        _private(info)
        require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1)
        require(_HEADER.size < info.st_size <= _LIMIT)
        with open(f"/proc/self/fd/{entry}", "rb") as stream:
            raw = stream.read(info.st_size + 1)
            require(len(raw) == info.st_size)
            if publication is not None:
                require(
                    stat.S_IMODE(info.st_mode) == 0o400 and raw == publication,
                    "conflicting recovery record",
                )
                os.fsync(stream.fileno())
        return raw
    finally:
        os.close(entry)


def _publish(directory, name, record):
    """Link a fully synced anonymous file. Only byte-identical retries count."""
    try:
        _read(directory, name, publication=record)
    except FileNotFoundError:
        fd = os.open(".", os.O_TMPFILE | os.O_WRONLY, 0o600, dir_fd=directory)
        with os.fdopen(fd, "wb") as stream:
            require(stream.write(record) == len(record), "short media write")
            stream.flush()
            os.fchmod(fd, 0o400)
            os.fsync(fd)
            try:
                os.link(
                    f"/proc/self/fd/{fd}",
                    name,
                    dst_dir_fd=directory,
                    follow_symlinks=True,
                )
            except FileExistsError:
                pass  # A concurrent publisher won. Verify its bytes below.
        _read(directory, name, publication=record)
    os.fsync(directory)  # Also finish a prior interrupted publication on retry.


def _pinned(anchor, metadata, expected):
    view = inspect(anchor, metadata, clock())
    require(view.head == expected, "checkpoint mismatch")
    return view


def _check_part(view, part):
    require(isinstance(part, Fragment))
    index = integer(part.index, 0, 8)
    fixed(part.data, (view.header[7] + 16 + 4) // 5)
    require(array(view.parts, 9)[index] == Ninefold.catalogue(view.content, (part,))[0])


def _current(view):
    require(view.policy[0][3] <= clock() < view.policy[0][4], "policy expired")


def export_set(anchor, package, expected, roots):
    """Publish all nine original positions to nine private synthetic roots in order."""
    name = _name(expected)
    paths = _roots(roots, 9)
    view = _pinned(anchor, package.metadata, expected)
    require(len(package.fragments) == 9)
    for index, part in enumerate(package.fragments):
        _check_part(view, part)
        require(part.index == index)
    # Prove the signed parity positions agree with a fresh encoding, too.
    require(Ninefold.split(reconstruct(view, package.fragments)) == package.fragments)
    total = 0
    try:
        with ExitStack() as stack:
            directories = [stack.enter_context(_directory(root)) for root in paths]
            stats = [os.fstat(fd) for fd in directories]
            require(len({(s.st_dev, s.st_ino) for s in stats}) == 9, "repeated holder")
            for directory, part in zip(directories, package.fragments, strict=True):
                prefix = _HEADER.pack(b"PQM1", part.index, len(package.metadata))
                record = prefix + package.metadata + part.data
                _publish(directory, name, record)
                total += len(record)
            # A root may have moved while its descriptor remained usable.
            for path, original in zip(paths, stats, strict=True):
                with _directory(path) as current:
                    require(
                        os.path.samestat(original, os.fstat(current)),
                        "media placement changed",
                    )
    except OSError:
        raise Refused("media publication incomplete") from None
    _current(view)
    return MediaEvidence(9, len({s.st_dev for s in stats}), total)


def _unpack(raw):
    version, index, length = _HEADER.unpack_from(raw)
    require(version == b"PQM1" and 0 < length <= _METADATA)
    end = _HEADER.size + length
    require(0 < len(raw) - end <= _WIDTH)
    return raw[_HEADER.size : end], Fragment(index, raw[end:])


def load_set(anchor, expected, roots):
    """Load any five to nine roots. Count only distinct authenticated positions."""
    return load_with_sources(anchor, expected, roots)[0]


def load_with_sources(anchor, expected, roots):
    """Track only authenticated sources, so missing holders remain erasures."""
    name = _name(expected)
    found, sources = {}, {}
    metadata = view = None
    for root in _roots(roots, 5):
        try:
            with _directory(root) as directory:
                wire, part = _unpack(_read(directory, name))
            if metadata is None:
                candidate = _pinned(anchor, wire, expected)
            else:
                require(wire == metadata)
                candidate = view
            _check_part(candidate, part)
        except (OSError, Refused):
            continue  # One unavailable or invalid holder consumes one erasure.
        metadata, view = wire, candidate
        found[part.index] = part
        sources[part.index] = Path(root).absolute()

    require(len(found) >= 5, "insufficient authenticated recovery media")
    fragments = tuple(found[i] for i in sorted(found))
    reconstruct(view, fragments)
    _current(view)
    return Package(metadata, fragments), tuple(sources[i] for i in sorted(found))
