"""One-object vault with an independent logical witness and crash-safe publication.

SQLite is a laboratory durability model. Only the trusted writer can invoke
commit. A storage journal can never make a candidate authoritative by itself.
"""

import sqlite3
from contextlib import contextmanager
from pathlib import Path

from .providers import ZERO, Device, Refused, digest, fixed, integer, require
from .storage import Fragment
from .vault import Package, clock, inspect, verify_copy

BOUNDARIES = ("intent", "staged", "checked", "witness", "recorded")


class Interrupted(RuntimeError):
    pass


@contextmanager
def database(path, *, write=False, create=False, recover=False):
    db = None
    try:
        # A read can require SQLite to roll back an interrupted write. Permit
        # this on existing files without requesting a write lock or CREATE.
        mode = "rwc" if create else "rw" if write or recover else "ro"
        db = sqlite3.connect(
            path.resolve().as_uri() + "?mode=" + mode,
            uri=True,
            isolation_level=None,
            timeout=10,
        )
        db.execute("PRAGMA trusted_schema=OFF")
        db.execute("PRAGMA synchronous=FULL")
        if recover and not write:
            db.execute("PRAGMA query_only=ON")
        db.execute("BEGIN IMMEDIATE" if write else "BEGIN")
        yield db
        db.commit()
    except sqlite3.Error:
        raise Refused("durable state unavailable") from None
    finally:
        if db is not None:
            db.close()


def private(path):
    path = Path(path)
    path.mkdir(mode=0o700, exist_ok=True)
    require(not path.is_symlink() and not path.stat().st_mode & 0o077)
    return path


class Witness:
    """Separate trust domain in the design. Local DB test double here."""

    def __init__(self, directory, anchor, *, initialize=False):
        self.path = private(directory) / "checkpoints.sqlite"
        self.anchor = anchor
        self.available = True
        if initialize:
            with database(self.path, create=True, write=True) as db:
                db.execute("CREATE TABLE enrollment(vault BLOB, object BLOB, pin BLOB)")
                db.execute(
                    "INSERT INTO enrollment VALUES(?,?,?)",
                    (anchor.vault, anchor.file, anchor.fingerprint),
                )
                db.execute("""CREATE TABLE receipts(
                       rev INTEGER PRIMARY KEY, head BLOB NOT NULL UNIQUE, manifest BLOB,
                       epoch INTEGER, policy BLOB, parent BLOB, tx BLOB UNIQUE)""")

    def _last(self, db):
        require(self.available, "witness unavailable")
        enrolled = db.execute("SELECT * FROM enrollment").fetchall()
        require(
            enrolled == [(self.anchor.vault, self.anchor.file, self.anchor.fingerprint)]
        )
        return db.execute("SELECT * FROM receipts ORDER BY rev DESC LIMIT 1").fetchone()

    def current(self):
        with database(self.path) as db:
            last = self._last(db)
            return last[1] if last else ZERO

    def committed(self, tx):
        with database(self.path) as db:
            self._last(db)
            return db.execute("SELECT head FROM receipts WHERE tx=?", (tx,)).fetchone()

    def has_head(self, head):
        with database(self.path) as db:
            self._last(db)
            return (
                db.execute("SELECT 1 FROM receipts WHERE head=?", (head,)).fetchone()
                is not None
            )

    def _commit(self, expected, view, tx, *, metadata):
        with database(self.path, write=True) as db:
            last = self._last(db)
            db.execute(
                "INSERT INTO receipts VALUES(?,?,?,?,?,?,?)",
                successor(last, expected, view, tx),
            )


def successor(last, expected, view, tx):
    """The local and process-backed witnesses enforce the same transition."""
    revision, head, mid, epoch, policy = last[:5] if last else (0, ZERO, ZERO, 0, ZERO)
    require(
        head == expected == view.previous and mid == view.previous_manifest,
        "stale predecessor or fork",
    )
    require(view.revision == revision + 1)
    new_policy = digest(b"policy-id", view.policy)
    require(
        view.epoch == epoch + 1 or (view.epoch == epoch and new_policy == policy),
        "policy rollback or fork",
    )
    require(tx == transaction_id(expected, view.head))
    return (
        view.revision,
        view.head,
        view.manifest_id,
        view.epoch,
        new_policy,
        head,
        tx,
    )


def transaction_id(expected, head):
    return digest(b"transition", fixed(expected, 48), fixed(head, 48))


class Store:
    """Storage sees no private keys or cleartext. Pieces carry replica metadata."""

    filename = "objects.sqlite"
    query = "SELECT idx,meta,data FROM copies WHERE head=? ORDER BY idx LIMIT 32"

    @staticmethod
    def _rows(db, package):
        head = package.head
        return [
            (head, part.index, package.metadata, part.data)
            for part in package.fragments
        ]

    def __init__(self, directory, *, initialize=False):
        self.path = private(directory) / self.filename
        if initialize:
            with database(self.path, write=True, create=True) as db:
                db.execute("""CREATE TABLE journal(
                    tx BLOB PRIMARY KEY, old BLOB, new BLOB UNIQUE, state TEXT)""")
                db.execute("""CREATE TABLE copies(
                    head BLOB, idx INTEGER, meta BLOB, data BLOB, PRIMARY KEY(head,idx))""")
                db.execute("""CREATE TABLE holders(
                    head BLOB, holder BLOB, kind TEXT, review_by INTEGER,
                    PRIMARY KEY(head,holder,kind))""")

    def intent(self, expected, candidate, tx):
        with database(self.path, write=True) as db:
            db.execute(
                "INSERT OR IGNORE INTO journal VALUES(?,?,?,'intent')",
                (tx, expected, candidate),
            )
            row = db.execute("SELECT old,new FROM journal WHERE tx=?", (tx,)).fetchone()
            require(row == (expected, candidate))

    def stage(self, prepared, expected, txid, *, view, review_by):
        head = prepared.head
        require(txid == transaction_id(expected, head))
        with database(self.path, write=True) as db:
            row = db.execute("SELECT state FROM journal WHERE tx=?", (txid,)).fetchone()
            require(row is not None)
            if row[0] != "intent":
                return
            pairs = self._rows(db, prepared)
            require(sorted(p[1] for p in pairs) == list(range(9)))
            db.executemany("INSERT INTO copies VALUES(?,?,?,?)", pairs)
            # Inventory and bytes become durable together, even on an interrupted write.
            records = [(view.head, d[0], "envelope", review_by) for d in view.envelopes]
            records += [
                (view.head, digest(b"local-store", i), "replica", review_by)
                for i in range(9)
            ]
            db.executemany("INSERT OR IGNORE INTO holders VALUES(?,?,?,?)", records)
            db.execute("UPDATE journal SET state='staged' WHERE tx=?", (txid,))

    def reserve_media(self, head, review_by):
        """Track all possible offline copies before the first external write."""
        with database(self.path, write=True) as db:
            row = db.execute(
                "SELECT state FROM journal WHERE new=?", (head,)
            ).fetchone()
            require(row and row[0] in ("staged", "checked"))
            db.executemany(
                "INSERT OR IGNORE INTO holders VALUES(?,?,?,?)",
                [
                    (head, digest(b"offline-position/v1", i), "offline", review_by)
                    for i in range(9)
                ],
            )

    def pending(self):
        """Return opaque references only, including abandoned staged versions."""
        with database(self.path, recover=True) as db:
            return db.execute(
                "SELECT tx, old, new, state FROM journal WHERE state != 'committed'"
            ).fetchall()

    def load(self, head, *, complete=False):
        with database(self.path, recover=True) as db:
            rows = db.execute(self.query, (head,)).fetchall()
        require(rows, "no stored version")
        for _, metadata, _ in rows:
            try:
                if Package(metadata, ()).head == head and self._consistent(metadata):
                    break
            except (Refused, TypeError, IndexError):
                continue
        else:
            raise Refused("no intact manifest replica")
        if complete:
            require(len(rows) == 9 and all(m == metadata for _, m, _ in rows))
        return Package(metadata, tuple(Fragment(i, data) for i, _, data in rows))

    @staticmethod
    def _consistent(metadata):
        from .providers import MAGIC, array, decode

        magic, flags, policy, manifest, head = array(decode(metadata), 5)
        require(magic == MAGIC and flags == 0)
        body = array(array(head, 2)[0], 7)
        return body[2] == digest(b"policy-id", policy) and array(
            array(body[4], 1)[0], 4
        )[3] == digest(b"manifest-id", manifest)

    def checked(self, tx):
        with database(self.path, write=True) as db:
            db.execute(
                "UPDATE journal SET state='checked' WHERE tx=? AND state='staged'",
                (tx,),
            )

    def finish(self, tx):
        with database(self.path, write=True) as db:
            db.execute("UPDATE journal SET state='committed' WHERE tx=?", (tx,))

    def inventory(self, current):
        with database(self.path, recover=True) as db:
            return [
                (
                    h,
                    holder,
                    kind,
                    deadline,
                    "current"
                    if h == current
                    else "retained"
                    if phase == "committed"
                    else phase,
                )
                for h, holder, kind, deadline, phase in db.execute(
                    "SELECT holders.*,journal.state FROM holders JOIN journal ON holders.head=journal.new"
                )
            ]


class ExtentStore(Store):
    """Optional storage experiment. Only identical encrypted generations share extents."""

    query = """SELECT c.idx,c.meta,e.payload FROM copies AS c
               LEFT JOIN extents AS e ON c.data=e.content AND c.idx=e.idx
               WHERE c.head=? ORDER BY c.idx LIMIT 32"""

    def __init__(self, directory, *, initialize=False):
        super().__init__(directory, initialize=initialize)
        if initialize:
            with database(self.path, write=True) as db:
                db.execute("""CREATE TABLE extents(
                    content BLOB, idx INTEGER, payload BLOB, PRIMARY KEY(content,idx))""")

    @staticmethod
    def _rows(db, package):
        from .providers import decode

        # The verified candidate's manifest identifies the immutable ciphertext.
        content = fixed(decode(package.metadata)[3][0][1], 48)
        head = package.head
        db.executemany(
            "INSERT OR IGNORE INTO extents VALUES(?,?,?)",
            [(content, p.index, p.data) for p in package.fragments],
        )
        # The publisher reads all referenced bytes back before its CAS.
        return [(head, p.index, package.metadata, content) for p in package.fragments]


class Vault:
    def __init__(self, anchor, store, witness):
        require(
            anchor == witness.anchor
            and not store.path.parent.samefile(witness.path.parent)
        )
        self.anchor, self.store, self.witness = anchor, store, witness
        self._store_token = self._receipt_placement()

    def _receipt_placement(self):
        from .checkpoint import SignedWitness

        if isinstance(self.witness, SignedWitness):
            return self.witness._check_receipt_media(self.store.path.parent)

    def _check_store(self):
        require(
            self._store_token == self._receipt_placement(), "store placement changed"
        )

    def read(self, device):
        self._check_store()
        head = self.witness.current()
        require(head != ZERO)
        data = verify_copy(self.anchor, self.store.load(head), device, head)
        require(head == self.witness.current(), "changed during read")
        self._check_store()
        return data

    def invoices(self, device, handle):
        """Trusted adapter. Bind the returned rows to the precise verified head."""
        from .consent import Snapshot
        from .vault import unpack

        self._check_store()
        require(handle == self.anchor.file)
        head = self.witness.current()
        stored = self.store.load(head)
        view = inspect(self.anchor, stored.metadata, clock())
        data = verify_copy(self.anchor, stored, device, head)
        _, kind, rows = unpack(data)
        require(kind == b"invoices/v1" and head == self.witness.current())
        self._check_store()
        return Snapshot(
            self.anchor.vault,
            view.generation,
            view.content,
            view.revision,
            view.epoch,
            rows,
        )

    def historical(self, head, device, *, owner_confirmed=False):
        # This method belongs to the trusted owner interface alone.
        self._check_store()
        require(owner_confirmed is True)
        current = self.witness.current()
        require(head != current)
        require(self.witness.has_head(fixed(head, 48)))
        data = verify_copy(self.anchor, self.store.load(head), device, head, lab=True)
        require(current == self.witness.current())
        self._check_store()
        return data

    def reconcile(self, tx):
        """Resolve unknown commit status first. Never publish an unapproved journal."""
        self._check_store()
        require(
            getattr(self.witness, "_frozen_receipt", None) is None,
            "read-only receipt session",
        )
        committed = self.witness.committed(tx)
        if committed:
            self.store.finish(tx)
            return committed[0]
        return None

    def _before_publish(self, staged, devices, review_by):
        """Optional additional checks. Ordinary lab vaults have no offline media."""

    def commit(self, package, expected, devices, *, review_by, stop=None, drill=False):
        """Trusted caller supplies its original signed proposal, including on retry."""
        require(integer(review_by) > clock())
        tx = transaction_id(expected, package.head)
        prior = self.reconcile(tx)
        if prior:
            return prior
        require(expected == self.witness.current(), "stale predecessor")

        def boundary(point):
            if stop == point:
                raise Interrupted(point)

        view = inspect(self.anchor, package.metadata, clock(), lab=drill)
        require(view.previous == expected)
        require(sorted(d.record for d in devices) == view.policy[0][7])
        self.store.intent(expected, view.head, tx)
        boundary("intent")
        self.store.stage(package, expected, tx, view=view, review_by=review_by)
        boundary("staged")
        staged = self.store.load(view.head, complete=True)
        require(staged == package)
        # Validate every stored piece in addition to a full authenticated
        # round trip through every enrolled test device.
        from .storage import Ninefold

        require(Ninefold.catalogue(view.content, staged.fragments) == view.parts)
        for device in devices:
            if isinstance(device, Device):
                verify_copy(self.anchor, staged, device, view.head, lab=drill)
            else:
                from .custody import RecoveryCustodian

                require(type(device) is RecoveryCustodian and not drill)
                device.verify(self.anchor, staged, view.head)
        self._before_publish(staged, devices, review_by)
        self.store.checked(tx)
        boundary("checked")
        require(clock() < view.policy[0][4])
        self._check_store()
        self.witness._commit(expected, view, tx, metadata=staged.metadata)
        boundary("witness")
        self.store.finish(tx)
        boundary("recorded")
        return view.head
