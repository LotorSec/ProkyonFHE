"""Owner-retained signed receipts on an independently mounted Linux volume."""

import fcntl
import os
import stat
from base64 import b32encode
from contextlib import ExitStack, contextmanager
from pathlib import Path
from threading import RLock

from .checkpoint import binding, receipt_fields
from .media import _directory, _publish
from .owner_pin import OwnerPin, _session, check_successor
from .providers import ZERO, Refused, digest, fixed, require
from .receipt_media import require_independent


def owner_code(anchor, public, receipt):
    """Printable public checkpoint for a second owner-controlled offline channel."""
    fields, _ = receipt_fields(receipt, binding(anchor, public), public)
    require(fields[0] > 0)
    code = b32encode(digest(b"owner-code/v1", receipt)[:32]).decode().rstrip("=")
    return f"PQR1-{fields[0]}-" + "-".join(
        code[i : i + 4] for i in range(0, len(code), 4)
    )


def _name(index):
    # Even slots contain a receipt. Each odd slot reserves its successor.
    return f"{(index + 1) // 2:020d}." + ("intent" if index % 2 else "pqr")


def _entries(fd):
    # Duplication alone shares the open directory description. On Btrfs a
    # long-lived stream can omit entries created since its first enumeration.
    scan = os.open(".", os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW, dir_fd=fd)
    try:
        return sorted(os.listdir(scan))
    finally:
        os.close(scan)


def _read(fd, name):
    pin = os.open(name, os.O_PATH | os.O_NOFOLLOW, dir_fd=fd)
    try:
        info = os.fstat(pin)
        require(
            stat.S_ISREG(info.st_mode)
            and stat.S_IMODE(info.st_mode) == 0o400
            and info.st_uid == os.geteuid()
            and info.st_nlink == 1
            and 0 < info.st_size <= 8192
        )
        with open(f"/proc/self/fd/{pin}", "rb") as source:
            return fixed(source.read(info.st_size + 1), info.st_size)
    finally:
        os.close(pin)


class _LocalPin(OwnerPin):
    # Accidentally reopening this database with guarded() must fail.
    _profile = 1


class _ReceiptPin:
    """Reserve locally and on the medium. Confirm externally before acknowledging."""

    def __init__(self, local, path, fd, peers, token):
        self.local, self.path = local, local.path
        self.directory, self.fd = path, fd
        self.peers, self.token = peers, token
        self._lock = RLock()

    def check_placement(self, *others):
        current = require_independent(self.directory, (*self.peers, *others))
        require(current[: len(self.token)] == self.token, "receipt placement changed")
        try:
            require(
                os.path.samestat(os.fstat(self.fd), self.directory.stat()),
                "receipt directory changed",
            )
        except OSError:
            raise Refused("independent receipt unavailable") from None
        return current

    def _fields(self, raw):
        return receipt_fields(raw, self.local.enrollment, self.local.public)

    def _scan(self):
        try:
            return self._history()
        except OSError:
            raise Refused("independent receipt unavailable") from None

    def _history(self):
        """Authenticate the entire short history. No latest-file guessing."""
        self.check_placement()
        names = _entries(self.fd)
        require(names, "missing independent receipt")
        prior = pending = last = None
        for index, name in enumerate(names):
            require(name == _name(index), "incomplete receipt sequence")
            raw = _read(self.fd, name)
            if index % 2:
                require(fixed(raw, 96)[:48] == digest(b"witness-link/v1", prior))
                pending = raw[48:]
                require(pending != ZERO)
            else:
                fields, link = self._fields(raw)
                if index:
                    check_successor(prior, last, pending, fields, link)
                else:
                    require(fields[0] == 0)
                prior, last, pending = raw, fields, None
        # A previous process may have died immediately after linking a file.
        # Finish the directory sync before adopting any surviving entry.
        os.fsync(self.fd)
        return prior, pending, last

    def create(self, raw):
        require(not _entries(self.fd), "receipt directory must be empty")
        require(self._fields(raw)[0][0] == 0)
        self._append(0, raw)
        self.local.create(raw)

    def _append(self, index, raw):
        self.check_placement()
        name = _name(index)
        try:
            _publish(self.fd, name, raw)
            require(_read(self.fd, name) == raw)
        except OSError:
            raise Refused("independent receipt write incomplete") from None
        self.check_placement()

    def _sync(self):
        tip, pending, fields = self._scan()
        local, reserved = self.local.restart()
        # A linked receipt may be one step ahead of an exact local reservation.
        # An unsigned external intent alone can never grant permission.
        if tip != local:
            require(
                pending is None and reserved == fields[1],
                "independent receipt mismatch",
            )
            self.local.observe(tip)
        elif pending is not None:
            require(reserved == pending, "independent reservation mismatch")
        # If only local.reserve completed, the service must still be at tip.
        # Only an explicit retry of that exact proposal may finish the intent.
        return tip, pending, fields

    def restart(self):
        with self._lock:
            return self._sync()[:2]

    def reserve(self, expected, head):
        with self._lock:
            tip, pending, fields = self._sync()
            require(fields[1] == expected and fixed(head, 48) != ZERO)
            require(
                pending is None or pending == head, "conflicting receipt reservation"
            )
            self.local.reserve(expected, head)
            if pending is None:
                self._append(2 * fields[0] + 1, digest(b"witness-link/v1", tip) + head)

    def observe(self, raw):
        with self._lock:
            tip, pending, last = self._sync()
            if tip != raw:
                fields, link = self._fields(raw)
                check_successor(tip, last, pending, fields, link)
                self._append(2 * fields[0], raw)
                self.local.observe(raw)
                require(self._sync()[:2] == (raw, None))


@contextmanager
def receipted(
    directory, owner_directory, anchor, signer, *, receipts, initialize=False
):
    """All three private directories must already exist. Never provision on restart."""
    require(type(initialize) is bool)
    peers = (Path(directory).absolute(), Path(owner_directory).absolute())
    path = Path(receipts).absolute()
    token = require_independent(path, peers)
    with ExitStack() as resources:
        try:
            fd = resources.enter_context(_directory(path))
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            require(
                not initialize or not _entries(fd), "receipt directory must be empty"
            )
            local = _LocalPin(
                peers[1],
                anchor,
                signer.public_key().public_bytes_raw(),
                initialize=initialize,
            )
            book = _ReceiptPin(local, path, fd, peers, token)
            book.check_placement()
            witness = resources.enter_context(
                _session(peers[0], anchor, signer, book, initialize)
            )
        except OSError:
            raise Refused("independent receipt unavailable") from None
        yield witness


@contextmanager
def confirmed(session, *, code):
    """Open for reads against the owner's last code, even after a full disk restore.

    Supply an unopened guarded() or receipted() context, and a code retained
    independently before the restore. Never derive that input from the backup.
    """
    from .checkpoint import SignedWitness

    require(type(code) is str and 0 < len(code) < 128)
    with session as witness:
        require(type(witness) is SignedWitness and witness._owner_pin is not None)
        receipt = witness.checkpoint()
        require(
            owner_code(witness.anchor, witness._public, receipt) == code,
            "offline owner receipt mismatch",
        )
        witness._frozen_receipt = receipt
        witness.current()
        yield witness
