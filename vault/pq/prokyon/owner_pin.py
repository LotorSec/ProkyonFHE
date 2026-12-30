"""Separate owner-held high-water mark for the signed witness, synthetic lab only."""

import os
import stat
from contextlib import contextmanager
from pathlib import Path

from .checkpoint import binding, receipt_fields, serve
from .providers import ZERO, Refused, digest, fixed, require
from .transactions import database, private


def check_successor(prior, last, pending, fields, link):
    require(
        pending == fields[1]
        and fields[0] == last[0] + 1
        and fields[5] == last[1]
        and (fields[3] == last[3] + 1 or fields[3:5] == last[3:5])
        and link == digest(b"witness-link/v1", prior),
        "witness does not match owner state",
    )


class OwnerPin:
    """Keep the last acknowledged receipt and at most one authorized successor.

    This location is a *trusted input* on restart. Never include it in the
    rollback domain of the witness and media. Its SQLite file holds no secret.
    """

    _profile = 0

    def __init__(self, directory, anchor, public, *, initialize=False):
        directory = Path(directory).absolute()
        require(initialize or directory.is_dir(), "owner state missing")
        require(directory.resolve() == directory)
        self.path = private(directory) / "owner.sqlite"
        self.public = public
        self.enrollment = binding(anchor, public)
        if initialize:
            require(not os.path.lexists(self.path), "owner state already exists")
        else:
            self._check()

    def check_placement(self, *others):
        """The original software pin makes no physical placement claim."""

    def _check(self):
        try:
            st = self.path.lstat()
        except OSError:
            raise Refused("owner state missing") from None
        require(
            stat.S_ISREG(st.st_mode)
            and st.st_uid == os.geteuid()
            and st.st_nlink == 1
            and stat.S_IMODE(st.st_mode) == 0o600
        )

    def create(self, raw):
        fields, _ = receipt_fields(raw, self.enrollment, self.public)
        require(fields[0] == 0)
        try:
            fd = os.open(self.path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
            os.close(fd)
            with database(self.path, write=True) as db:
                db.execute(f"PRAGMA user_version={self._profile}")
                db.execute(
                    "CREATE TABLE state(id INTEGER PRIMARY KEY CHECK(id=1), tip BLOB NOT NULL, pending BLOB)"
                )
                db.execute("INSERT INTO state VALUES(1,?,NULL)", (raw,))
            parent = os.open(self.path.parent, os.O_DIRECTORY | os.O_RDONLY)
            try:
                os.fsync(parent)
            finally:
                os.close(parent)
        except OSError:
            raise Refused("owner enrollment incomplete") from None

    def _read(self, db):
        require(
            db.execute("PRAGMA user_version").fetchone() == (self._profile,),
            "owner receipt profile mismatch",
        )
        rows = db.execute("SELECT id,tip,pending FROM state LIMIT 2").fetchall()
        require(len(rows) == 1 and rows[0][0] == 1)
        _, raw, pending = rows[0]
        fields, _ = receipt_fields(raw, self.enrollment, self.public)
        require(pending is None or fixed(pending, 48) != ZERO)
        return raw, pending, fields

    def restart(self):
        self._check()
        # Open an existing database read/write so SQLite can recover a hot journal.
        with database(self.path, recover=True) as db:
            raw, pending, _ = self._read(db)
            return raw, pending

    def reserve(self, expected, head):
        self._check()
        require(fixed(head, 48) != ZERO)
        with database(self.path, write=True) as db:
            _, pending, fields = self._read(db)
            require(
                fields[1] == expected and (pending is None or pending == head),
                "another transition requires reconciliation",
            )
            db.execute("UPDATE state SET pending=? WHERE id=1", (head,))

    def observe(self, raw):
        """Only an exact repeat or the one reserved signed successor may pass."""
        self._check()
        with database(self.path, write=True) as db:
            prior, pending, last = self._read(db)
            if prior == raw:
                return
            fields, link = receipt_fields(raw, self.enrollment, self.public)
            check_successor(prior, last, pending, fields, link)
            db.execute("UPDATE state SET tip=?, pending=NULL WHERE id=1", (raw,))


@contextmanager
def guarded(directory, owner_directory, anchor, signer, *, initialize=False):
    """Use an independent durable pin instead of a caller-managed restart receipt."""
    require(type(initialize) is bool)
    directory, owner_directory = (
        Path(directory).absolute(),
        Path(owner_directory).absolute(),
    )
    require(
        directory.resolve() == directory
        and owner_directory.resolve() == owner_directory
    )
    require(
        directory != owner_directory
        and directory not in owner_directory.parents
        and owner_directory not in directory.parents
    )
    book = OwnerPin(
        owner_directory,
        anchor,
        signer.public_key().public_bytes_raw(),
        initialize=initialize,
    )
    with _session(directory, anchor, signer, book, initialize) as witness:
        yield witness


@contextmanager
def _session(directory, anchor, signer, book, initialize):
    raw, pending = (None, None) if initialize else book.restart()
    with serve(
        directory,
        anchor,
        signer,
        initialize=initialize,
        checkpoint=raw,
        pending=pending,
    ) as witness:
        require(not directory.samefile(book.path.parent))
        if initialize:
            book.create(witness.checkpoint())
        witness._owner_pin = book
        witness.current()  # Resolve any acknowledged-but-not-recorded proposal first.
        yield witness
