"""Private child for checkpoint.serve. One socket, one enrolled vault, no listener."""

import ctypes
import fcntl
import os
import resource
import socket
import stat
import sys
from pathlib import Path

from cryptography.hazmat.primitives.asymmetric import mldsa

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon.checkpoint import (
    CURRENT,
    GENESIS,
    HISTORY,
    PUBLISH,
    TRANSACTION,
    answer_message,
    binding,
    receipt_fields,
    receive_frame,
    send_frame,
)
from prokyon.providers import (
    ZERO,
    Refused,
    array,
    digest,
    encode,
    fixed,
    message,
    require,
)
from prokyon.transactions import database, successor
from prokyon.vault import Anchor, clock, inspect


class Ledger:
    """Full signed-chain check per operation, intentionally for short lab histories."""

    def __init__(self, path, fd, anchor, key, checkpoint, pending):
        self.path, self.fd, self.anchor = path, fd, anchor
        self.key = key
        self.public = key.public_key().public_bytes_raw()
        self.enrollment = binding(anchor, self.public)
        if not checkpoint:
            require(not pending)
            with database(path, write=True) as db:
                db.execute(
                    "CREATE TABLE log(revision INTEGER PRIMARY KEY, receipt BLOB NOT NULL)"
                )
                self.tip = self._append(db, GENESIS, ZERO)
            folder = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(folder)
            finally:
                os.close(folder)
        else:
            # Allow SQLite to recover an interrupted transaction, without CREATE.
            with database(path, recover=True) as db:
                fields, raw, prior, _ = self._chain(db, [CURRENT])
                if raw != checkpoint:
                    require(
                        pending
                        and fields[1] == pending
                        and prior == digest(b"witness-link/v1", checkpoint),
                        "exact restart checkpoint required",
                    )
                self.tip = raw

    def _append(self, db, fields, prior):
        body = [self.enrollment, list(fields), prior]
        raw = encode([body, self.key.sign(message(b"witness-receipt/v1", body))])
        db.execute("INSERT INTO log VALUES(?,?)", (fields[0], raw))
        return raw

    def _chain(self, db, query):
        require(
            os.path.samestat(os.fstat(self.fd), self.path.stat(follow_symlinks=False))
        )
        last, link, result = None, ZERO, 0 if query[0] == HISTORY else b""
        for index, (revision, raw) in enumerate(
            db.execute("SELECT revision, receipt FROM log ORDER BY revision")
        ):
            fields, prior = receipt_fields(raw, self.enrollment, self.public)
            require(revision == fields[0] == index and prior == link)
            if last:
                require(fields[5] == last[1])
                require(fields[3] == last[3] + 1 or fields[3:5] == last[3:5])
                if query == [HISTORY, fields[1]]:
                    result = 1
                if query == [TRANSACTION, fields[6]]:
                    result = fields[1]
            last, link = fields, digest(b"witness-link/v1", raw)
        require(last is not None, "missing checkpoint")
        return last, raw, prior, result

    def answer(self, nonce, query):
        fixed(nonce, 32)
        require(type(query) is list and query)
        op = query[0]
        require(op in (CURRENT, HISTORY, TRANSACTION, PUBLISH))
        if op in (HISTORY, TRANSACTION):
            fixed(array(query, 2)[1], 48)
        elif op == CURRENT:
            array(query, 1)
        else:
            _, expected, tx, metadata = array(query, 4)
            fixed(expected, 48)
            fixed(tx, 48)
        with database(self.path, write=op == PUBLISH) as db:
            last, raw, _, result = self._chain(db, query)
            require(raw == self.tip, "durable checkpoint changed")
            if op == PUBLISH:
                # Verify the signed proposal again here. Never accept a caller's parsed View.
                view = inspect(self.anchor, metadata, clock())
                require(view.policy[0][6] != self.public, "separate authority required")
                fields = successor(last, expected, view, tx)
                require(clock() < view.policy[0][4])
                raw = self._append(db, fields, digest(b"witness-link/v1", raw))
        # Only acknowledge once SQLite's synchronous transaction has completed.
        self.tip = raw
        proof = self.key.sign(
            answer_message(self.enrollment, nonce, query, raw, result)
        )
        return [raw, result, proof]


def main(channel):
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    require(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)  # Linux PR_SET_DUMPABLE
    name, identity, seed, checkpoint, pending = array(receive_frame(channel), 5)
    anchor = Anchor(*array(identity, 3))
    key = mldsa.MLDSA87PrivateKey.from_seed_bytes(fixed(seed, 32))
    del seed
    path = Path(os.fsdecode(name))
    flags = os.O_RDWR | os.O_NOFOLLOW | os.O_NONBLOCK
    if not checkpoint:
        flags |= os.O_CREAT | os.O_EXCL
    fd = os.open(path, flags, 0o600)
    try:
        info = os.fstat(fd)
        require(
            stat.S_ISREG(info.st_mode)
            and info.st_nlink == 1
            and info.st_uid == os.geteuid()
            and stat.S_IMODE(info.st_mode) == 0o600
        )
        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        ledger = Ledger(path, fd, anchor, key, checkpoint, pending)
        while True:
            nonce, query = array(receive_frame(channel), 2)
            try:
                reply = ledger.answer(nonce, query)
            except Refused:
                reply = []
            send_frame(channel, reply)
    finally:
        os.close(fd)


if __name__ == "__main__":
    try:
        with socket.socket(fileno=int(sys.argv[1])) as channel:
            main(channel)
    except Exception:  # noqa: BLE001 - One error outcome at the process boundary.
        # EOF, invalid bootstrap, or unavailable state. No diagnostic over IPC.
        sys.exit(1)
