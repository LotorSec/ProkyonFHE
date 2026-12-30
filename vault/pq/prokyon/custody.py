"""Opt-in, process-separated recovery credential for the synthetic Linux lab.

The owner explicitly chooses a software wrapping key or a systemd TPM2 credential.
This adapter never receives the unwrapped ML-KEM seed or the file data key.
"""

import os
import stat
import subprocess
import sys
from contextlib import contextmanager
from pathlib import Path

from . import tpm
from .providers import (
    CURRENT,
    MAX,
    Policy,
    Refused,
    array,
    decode,
    digest,
    encode,
    fixed,
    integer,
    require,
)
from .storage import Ninefold
from .vault import Anchor, Package, clock, inspect

_NAME = "recovery.pqk"
_TPM_NAME = "recovery.pqt"
_TPM = b"systemd-tpm2/v1"
_VERSION = b"PQK1"
_SIZE = len(_VERSION) + 12 + 64 + 16
_LIMIT = MAX + (256 << 10)
_DIRECTORY = os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW


def _pin(record):
    pin, role, suite, public = array(record, 4)
    require(fixed(role, 8) == b"recovery" and integer(suite) == CURRENT)
    fixed(public, Policy.profiles[CURRENT][3])
    require(fixed(pin, 48) == digest(b"device", CURRENT, public))
    return tuple(record)


@contextmanager
def _directory(path, create=False):
    """Open each component by descriptor and create only a missing leaf."""
    path = path.absolute()
    require(".." not in path.parts and len(path.parts) > 1)
    try:
        fd = os.open(path.anchor, _DIRECTORY)
        try:
            for i, part in enumerate(path.parts[1:], 1):
                if create and i == len(path.parts) - 1:
                    try:
                        os.mkdir(part, mode=0o700, dir_fd=fd)
                    except FileExistsError:
                        pass
                    else:
                        os.fsync(fd)
                previous = fd
                fd = os.open(part, _DIRECTORY, dir_fd=previous)
                os.close(previous)
            info = os.fstat(fd)
            require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700)
            yield fd
        finally:
            os.close(fd)
    except OSError:
        raise Refused("recovery credential unavailable") from None


def _publish(path, sealed, *, hardware=False):
    if hardware:
        tpm.checked(sealed)
    else:
        fixed(sealed, _SIZE)
    with _directory(path, create=True) as directory:
        # An interruption before link leaves no named partial credential.
        fd = os.open(".", os.O_TMPFILE | os.O_WRONLY, 0o600, dir_fd=directory)
        try:
            require(os.write(fd, sealed) == len(sealed), "short credential write")
            os.fsync(fd)
            os.link(
                f"/proc/self/fd/{fd}",
                _TPM_NAME if hardware else _NAME,
                dst_dir_fd=directory,
                follow_symlinks=True,
            )
            os.fsync(directory)
        finally:
            os.close(fd)


def _read(path, *, hardware=False):
    with _directory(path) as directory:
        fd = os.open(
            _TPM_NAME if hardware else _NAME,
            os.O_PATH | os.O_NOFOLLOW | os.O_CLOEXEC,
            dir_fd=directory,
        )
        try:
            info = os.fstat(fd)
            require(
                stat.S_ISREG(info.st_mode)
                and info.st_uid == os.geteuid()
                and stat.S_IMODE(info.st_mode) == 0o600
                and info.st_nlink == 1
                and (
                    0 < info.st_size <= tpm.LIMIT if hardware else info.st_size == _SIZE
                )
            )
            with open(f"/proc/self/fd/{fd}", "rb") as stream:
                raw = fixed(stream.read(info.st_size + 1), info.st_size)
                return tpm.checked(raw) if hardware else raw
        finally:
            os.close(fd)


def _run(action, anchor, key, *args):
    require(isinstance(anchor, Anchor) and type(anchor.root) is bytes)
    require(0 < len(anchor.root) < 256)
    identity = [fixed(anchor.vault, 16), fixed(anchor.file, 16), anchor.root]
    request = encode(
        [action, identity, _TPM if key is _TPM else fixed(key, 32), list(args)]
    )
    require(len(request) <= _LIMIT)
    worker = Path(__file__).resolve().with_name("_custodian.py")
    try:
        reply = subprocess.run(
            [sys.executable, "-I", "-B", str(worker)],
            input=request,
            check=False,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            close_fds=True,
            cwd="/",
            env={"LC_ALL": "C"},
            timeout=60,
        )
    except (OSError, subprocess.SubprocessError):
        raise Refused("recovery worker unavailable") from None
    require(reply.returncode == 0, "recovery refused")
    operation, result = array(decode(reply.stdout, _LIMIT), 2)
    require(operation == action)
    return result


class RecoveryCustodian:
    """Owner-only handle. A caller holding this object has full recovery power."""

    __slots__ = ("_anchor", "_key", "_path", "_record")

    @classmethod
    def enroll(cls, directory, anchor, wrapping_key):
        """Use a fresh independently generated 256-bit key for every enrollment."""
        record, sealed = array(_run(b"enroll", anchor, fixed(wrapping_key, 32)), 2)
        _pin(record)
        _publish(Path(directory), sealed)
        return cls(directory, anchor, wrapping_key, record)

    @classmethod
    def enroll_tpm(cls, directory, anchor):
        """Create a separate device. Require cold, authenticated hardware readback."""
        record, sealed = array(_run(b"enroll", anchor, _TPM), 2)
        _pin(record)
        _publish(Path(directory), sealed, hardware=True)
        return cls.open_tpm(directory, anchor, record)

    @classmethod
    def open_tpm(cls, directory, anchor, record):
        handle = cls.__new__(cls)
        handle._open(directory, anchor, _TPM, record)
        return handle

    def __init__(self, directory, anchor, wrapping_key, record):
        self._open(directory, anchor, fixed(wrapping_key, 32), record)

    def _open(self, directory, anchor, key, record):
        self._path = Path(directory).absolute()
        self._anchor = anchor
        self._key = key
        self._record = _pin(record)
        require(self._invoke(b"check") == b"")

    def __reduce__(self):
        raise TypeError("recovery handle cannot be serialized")

    @property
    def directory(self):
        return self._path

    @property
    def record(self):
        return list(self._record)

    def _invoke(self, action, *args):
        return _run(
            action,
            self._anchor,
            self._key,
            self.record,
            _read(self._path, hardware=self._key is _TPM),
            *args,
        )

    def _check_copy(self, action, anchor, package, expected):
        require(anchor == self._anchor and isinstance(package, Package))
        # Limit IPC to exactly five authenticated fragments. The fresh process
        # independently checks all signatures, the checkpoint, coding and AEAD.
        view = inspect(anchor, package.metadata, clock())
        require(view.head == fixed(expected, 48))
        parts = Ninefold.select(
            view.content, view.parts, view.header[7] + 16, package.fragments
        )
        result = self._invoke(
            action, expected, package.metadata, [[s.index, s.data] for s in parts]
        )
        require(view.policy[0][3] <= clock() < view.policy[0][4], "policy inactive")
        return fixed(result, view.header[7] if action == b"restore" else 0)

    def verify(self, anchor, package, expected):
        """Check full authenticated recovery in a worker. Return no plaintext."""
        self._check_copy(b"verify", anchor, package, expected)

    def restore(self, anchor, package, expected):
        """Owner only. The caller checks current head before and after this call."""
        return self._check_copy(b"restore", anchor, package, expected)
