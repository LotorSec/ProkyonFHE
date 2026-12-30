"""Synthetic owner-only consent service. Only Assistant.request is an agent tool."""

from __future__ import annotations

import json
import os
import sqlite3
import stat
import time
from collections.abc import Callable, Iterator
from contextlib import contextmanager
from dataclasses import dataclass
from datetime import date, timedelta
from hashlib import sha384
from pathlib import Path
from secrets import token_bytes
from threading import Lock

import cbor2
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.mldsa import MLDSA87PrivateKey

OPERATION = "count_overdue_invoices"
FIELDS = ("due_date", "paid")
SCHEMA = "invoice-count-v1"
LIFETIME = 300
MAX_ROWS = 4096
MAX_JSON = 512 * 1024
_CONTEXT = b"prokyon-local-consent-grant-v1"
_RECIPIENT_NAME = "Ledger Assistant"


class Refused(ValueError):
    """No private values in diagnostics."""


def _require(condition: bool) -> None:
    if not condition:
        raise Refused("consent check failed")


def _opaque(value: bytes, length: int = 16) -> bool:
    return type(value) is bytes and len(value) == length


def _date(text: str) -> date:
    _require(type(text) is str and len(text) == 10)
    try:
        result = date.fromisoformat(text)
    except ValueError:
        raise Refused("invalid date") from None
    _require(result.isoformat() == text)
    return result


def _row(pairs: list[tuple[str, object]]) -> dict[str, object]:
    row = dict(pairs)
    _require(len(pairs) == 2 and row.keys() == set(FIELDS))
    _require(type(row["paid"]) is bool)
    return row


def prepare(rows: bytes, cutoff: str) -> tuple[int, ...]:
    """Trusted input preparation. All rows must validate before returning any bits."""
    before = _date(cutoff)
    _require(type(rows) is bytes and len(rows) <= MAX_JSON)
    try:
        data = json.loads(rows.decode("utf-8"), object_pairs_hook=_row)
    except (ValueError, RecursionError):
        raise Refused("invalid invoice document") from None
    _require(type(data) is list and len(data) <= MAX_ROWS)
    bits = []
    for row in data:
        _require(type(row) is dict)
        due = _date(row["due_date"])  # Validate even a paid row.
        bits.append(int(due < before and not row["paid"]))
    return tuple(bits)


def synthetic_cases() -> Iterator[tuple[bytes, str, int]]:
    """Matched synthetic inputs. Reference counts use offsets, independent of parsing."""
    for i in range(100):
        cutoff = date(2024, 2, 29) + timedelta(days=i * 11)
        rows, expected = [], 0
        for j in range(64):
            delta = (i + 7 * j) % 31 - (i % 32)
            paid = (i + j) % 5 < i % 5
            due = cutoff + timedelta(days=delta)
            rows.append({"due_date": due.isoformat(), "paid": paid})
            expected += int(delta < 0 and not paid)
        yield json.dumps(rows).encode(), cutoff.isoformat(), expected


@dataclass(frozen=True, slots=True, repr=False)
class Snapshot:
    """Supplied only after successful current policy, witness and vault checks."""

    vault: bytes
    generation: bytes
    digest: bytes
    revision: int
    epoch: int
    rows: bytes


@dataclass(frozen=True, slots=True, repr=False)
class Preview:
    job: bytes
    handle: bytes
    vault: bytes
    generation: bytes
    digest: bytes
    revision: int
    epoch: int
    cutoff: str
    count: int
    recipient: bytes
    name: str = _RECIPIENT_NAME
    operation: str = OPERATION
    fields: tuple[str, str] = FIELDS
    schema: str = SCHEMA

    def render(self) -> str:
        """Render only on the trusted owner surface."""
        return (
            f"Send the overdue invoice count of {self.count} to {self.name}?\n"
            f"Verified recipient {self.recipient.hex()}\n"
            f"Vault {self.vault.hex()} · File {self.handle.hex()}\n"
            f"Generation {self.generation.hex()} · Access revision {self.revision} · "
            f"Policy epoch {self.epoch}\n"
            f"{self.operation} · {', '.join(self.fields)} · Before {self.cutoff} · "
            f"{self.schema}\nOne answer · Expires 5 minutes after approval"
        )

    def _record(self) -> bytes:
        cutoff = self.cutoff.encode("ascii")
        params = cbor2.dumps([b"cutoff-v1", cutoff], canonical=True)
        return cbor2.dumps([
            self.job, self.vault, self.handle, self.generation, self.digest,
            self.revision, self.epoch, self.operation.encode("ascii"),
            [name.encode("ascii") for name in self.fields], cutoff, sha384(params).digest(),
            self.schema.encode("ascii"), self.count, self.recipient, self.name.encode("ascii"),
        ], canonical=True)


def _grant(view: Preview, owner: bytes, issued: int) -> bytes:
    return cbor2.dumps([
        _CONTEXT, owner, view._record(), issued, issued + LIFETIME, 1
    ], canonical=True)


def _private_file(directory: Path, name: str) -> Path:
    root = Path(directory).absolute()
    root.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = root.lstat()
    _require(stat.S_ISDIR(info.st_mode) and info.st_uid == os.getuid())
    _require(info.st_mode & 0o077 == 0)
    path = root / name
    fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW, 0o600)
    try:
        info = os.fstat(fd)
        _require(stat.S_ISREG(info.st_mode) and info.st_nlink == 1)
        _require(info.st_uid == os.getuid() and info.st_mode & 0o077 == 0)
    finally:
        os.close(fd)
    return path


@contextmanager
def _transaction(path: Path) -> Iterator[sqlite3.Connection]:
    # Independent connections also serialize reservations across service restarts.
    db = None
    try:
        db = sqlite3.connect(path.as_uri() + "?mode=rw", uri=True, isolation_level=None)
        db.row_factory = sqlite3.Row
        db.execute("PRAGMA synchronous=FULL")
        db.execute("PRAGMA foreign_keys=ON")
        db.execute("BEGIN IMMEDIATE")
        yield db
        db.commit()
    except sqlite3.Error:
        raise Refused("local ledger unavailable") from None
    finally:
        if db is not None:
            db.close()  # Rolls back an unfinished transaction.


class Recipient:
    """Local receiver double with a simulated pinned identity and unique delivery IDs."""

    def __init__(self, directory: Path | None = None):
        self._lock = Lock()
        self._received: dict[bytes, int] = {}
        self._path = None
        if directory is None:
            self._pin = sha384(token_bytes(32)).digest()
        else:
            self._path = _private_file(directory, "inbox.sqlite")
            with _transaction(self._path) as db:
                db.execute("CREATE TABLE IF NOT EXISTS identity(id INTEGER PRIMARY KEY, pin BLOB) STRICT")
                db.execute("INSERT OR IGNORE INTO identity VALUES(1, ?)", (sha384(token_bytes(32)).digest(),))
                self._pin = self._identity(db)
                db.execute("CREATE TABLE IF NOT EXISTS inbox(job BLOB PRIMARY KEY, count INTEGER) STRICT")
        _require(_opaque(self._pin, 48))

    @property
    def fingerprint(self) -> bytes:
        return self._pin

    @staticmethod
    def _identity(db: sqlite3.Connection) -> bytes:
        row = db.execute("SELECT pin FROM identity WHERE id=1").fetchone()
        _require(row is not None)
        return row[0]

    @property
    def inbox(self) -> dict[bytes, int]:
        if self._path is None:
            with self._lock:
                return self._received.copy()
        with _transaction(self._path) as db:
            _require(self._identity(db) == self._pin)
            return dict(db.execute("SELECT job, count FROM inbox"))

    def _receive(self, pin: bytes, job: bytes, count: int) -> None:
        _require(pin == self.fingerprint)
        if self._path is None:
            with self._lock:
                _require(self._received.setdefault(job, count) == count)
            return
        with _transaction(self._path) as db:
            _require(self._identity(db) == pin)
            db.execute("INSERT OR IGNORE INTO inbox VALUES(?, ?)", (job, count))
            stored = db.execute("SELECT count FROM inbox WHERE job=?", (job,)).fetchone()
            _require(stored[0] == count)


def _event(db: sqlite3.Connection, job: bytes, status: str) -> None:
    db.execute("INSERT INTO audit VALUES(?, ?)", (job, status))


class Assistant:
    """Only the request signature and its opaque return value cross the tool boundary."""

    __slots__ = ("__enqueue",)

    def __init__(self, ledger: Path, pin: bytes):
        # Keep the tool independent of the owner's current-state callback, key and receiver.
        def enqueue(handle: bytes, operation: str, cutoff: str, recipient: bytes) -> bytes:
            _require(_opaque(handle) and _opaque(recipient, 48) and recipient == pin)
            _require(type(operation) is str and operation == OPERATION)
            _date(cutoff)
            job = token_bytes(16)
            with _transaction(ledger) as db:
                db.execute("INSERT INTO jobs VALUES(?, ?, ?, 'pending')", (job, handle, cutoff))
                _event(db, job, "requested")
            return job

        self.__enqueue = enqueue

    def request(self, handle: bytes, operation: str, cutoff: str, recipient: bytes) -> bytes:
        return self.__enqueue(handle, operation, cutoff, recipient)


def _unix_seconds() -> int:
    return int(time.time())


class Release:
    """Trusted owner and delivery methods. Never register this object as an agent tool."""

    def __init__(
        self,
        directory: Path,
        current: Callable[[bytes], Snapshot],
        recipient: Recipient,
        *,
        signer: MLDSA87PrivateKey,
        clock: Callable[[], int] = _unix_seconds,
    ):
        _require(isinstance(signer, MLDSA87PrivateKey))
        self._signer = signer
        self._verifier = signer.public_key()
        self._owner = sha384(self._verifier.public_bytes_raw()).digest()
        self._current = current
        self._recipient = recipient
        self._pin = recipient.fingerprint
        self._clock = clock
        self._shown: dict[bytes, bytes] = {}
        self._path = _private_file(directory, "consent.sqlite")
        with _transaction(self._path) as db:
            db.execute("""CREATE TABLE IF NOT EXISTS pins(
                id INTEGER PRIMARY KEY, version INTEGER, owner BLOB, recipient BLOB) STRICT""")
            db.execute("INSERT OR IGNORE INTO pins VALUES(1, 1, ?, ?)", (self._owner, self._pin))
            pins = db.execute("SELECT version, owner, recipient FROM pins WHERE id=1").fetchone()
            _require(tuple(pins) == (1, self._owner, self._pin))
            db.execute("""CREATE TABLE IF NOT EXISTS jobs(
                job BLOB PRIMARY KEY, handle BLOB, cutoff TEXT, state TEXT) STRICT""")
            db.execute("""CREATE TABLE IF NOT EXISTS outbox(
                job BLOB PRIMARY KEY REFERENCES jobs(job), vault BLOB NOT NULL,
                handle BLOB NOT NULL, issued INTEGER, grant BLOB, signature BLOB,
                UNIQUE(vault, handle)) STRICT""")
            db.execute("CREATE TABLE IF NOT EXISTS audit(ref BLOB, status TEXT) STRICT")
        self.assistant = Assistant(self._path, self._pin)

    def _now(self) -> int:
        now = self._clock()
        _require(type(now) is int and 0 <= now < 2**63 - LIFETIME)
        return now

    @staticmethod
    def _lookup(db: sqlite3.Connection, job: bytes) -> sqlite3.Row:
        _require(_opaque(job))
        row = db.execute("SELECT * FROM jobs WHERE job=?", (job,)).fetchone()
        _require(row is not None)
        return row

    def _fresh(self, row: sqlite3.Row) -> Preview:
        _require(self._recipient.fingerprint == self._pin)
        handle = row["handle"]
        _require(_opaque(handle))
        try:
            s = self._current(handle)
        except Exception:
            # A witness outage or policy rejection must never trigger a cached read.
            raise Refused("current state unavailable") from None
        _require(type(s) is Snapshot)
        _require(_opaque(s.vault) and _opaque(s.generation) and _opaque(s.digest, 48))
        for counter in (s.revision, s.epoch):
            _require(type(counter) is int and 0 < counter < 2**63)
        count = sum(prepare(s.rows, row["cutoff"]))
        return Preview(row["job"], handle, s.vault, s.generation, s.digest,
                       s.revision, s.epoch, row["cutoff"], count, self._pin)

    def preview(self, job: bytes) -> Preview:
        with _transaction(self._path) as db:
            row = self._lookup(db, job)
            _require(row["state"] == "pending")
            view = self._fresh(row)
            self._shown[job] = view._record()
            _event(db, job, "previewed")
        return view

    def approve(self, preview: Preview) -> None:
        """One explicit owner decision. Sign and reserve in one transaction."""
        _require(type(preview) is Preview and _opaque(preview.job))
        job = preview.job
        with _transaction(self._path) as db:
            row = self._lookup(db, job)
            _require(row["state"] == "pending")
            shown = self._shown.get(job)
            _require(shown is not None and shown == preview._record())
            view = self._fresh(row)
            _require(view._record() == shown)
            issued = self._now()
            grant = _grant(view, self._owner, issued)
            signature = self._signer.sign(grant, context=_CONTEXT)
            # A reservation consumes the single disclosure even if later cancelled.
            cursor = db.execute(
                """INSERT INTO outbox VALUES(?, ?, ?, ?, ?, ?)
                   ON CONFLICT(vault, handle) DO NOTHING""",
                (job, view.vault, view.handle, issued, grant, signature),
            )
            _require(cursor.rowcount == 1)
            db.execute("UPDATE jobs SET state='reserved' WHERE job=?", (job,))
            _event(db, job, "reserved")
            self._shown.pop(job, None)

    def _stop(self, job: bytes, status: str) -> None:
        with _transaction(self._path) as db:
            row = self._lookup(db, job)
            _require(row["state"] == "pending" or
                     (status == "revoked" and row["state"] == "reserved"))
            db.execute("UPDATE jobs SET state=? WHERE job=?", (status, job))
            _event(db, job, status)
            self._shown.pop(job, None)

    def deny(self, job: bytes) -> None:
        self._stop(job, "denied")

    def revoke(self, job: bytes) -> None:
        self._stop(job, "revoked")

    def deliver(self, job: bytes) -> bool:
        """Return True on a new completion, False on an already completed job."""
        # Commit attempts separately so a failed check or lost ACK cannot erase them.
        with _transaction(self._path) as db:
            known = _opaque(job) and db.execute("SELECT 1 FROM jobs WHERE job=?", (job,)).fetchone()
            _event(db, job if known else token_bytes(16), "attempted")
        with _transaction(self._path) as db:
            row = self._lookup(db, job)
            if row["state"] == "completed":
                return False
            _require(row["state"] == "reserved")
            out = db.execute("SELECT * FROM outbox WHERE job=?", (job,)).fetchone()
            _require(out is not None and type(out["issued"]) is int)
            issued = out["issued"]
            _require(issued <= self._now() < issued + LIFETIME)
            view = self._fresh(row)
            _require((out["vault"], out["handle"]) == (view.vault, view.handle))
            grant = _grant(view, self._owner, issued)
            _require(out["grant"] == grant and _opaque(out["signature"], 4627))
            try:
                self._verifier.verify(out["signature"], grant, context=_CONTEXT)
            except InvalidSignature:
                raise Refused("invalid approval") from None
            # Hold the cancellation lock through local handoff. Expiry can pass
            # during the authenticated read, computation or signature verification.
            _require(issued <= self._now() < issued + LIFETIME)
            self._recipient._receive(self._pin, job, view.count)
            db.execute("UPDATE jobs SET state='completed' WHERE job=?", (job,))
            _event(db, job, "completed")
        return True

    def stats(self) -> dict[str, int]:
        with _transaction(self._path) as db:
            return {
                event: db.execute("SELECT count(*) FROM audit WHERE status=?", (event,)).fetchone()[0]
                for event in ("attempted", "completed")
            }
