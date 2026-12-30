"""Prokyon Personal's opt-in PC1 archive provider, using the PQL1 trust path."""

import hashlib
import itertools
import sqlite3
from compression import zstd
from dataclasses import dataclass
from secrets import token_bytes
from typing import Protocol

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .custody import RecoveryCustodian
from .providers import (
    AES,
    MAX,
    ZERO,
    Policy,
    Refused,
    array,
    decode,
    encode,
    fixed,
    integer,
    require,
)
from .storage import Ninefold as FEC, Fragment
from .transactions import Store, Vault, database
from .vault import Package, View, change, clock, inspect, seal, verify_copy

MAGIC = b"PC1"
APP_ID = 0x50433101
CHUNK = 256 << 10
MAX_CHUNK = 8 << 20
POSITIONS = tuple(range(9))
META_LIMIT = 128 << 10
TELEMETRY = b"application/x-prokyon-u32-i32-i32"


class Compression(Protocol):
    def pack(self, data: bytes, *, telemetry: bool = False) -> tuple[int, bytes]: ...
    def unpack(self, codec: int, data: bytes, size: int) -> bytes: ...


def compress(data, *, telemetry=False):
    """Private, per-extent decision. No inter-file history or external dictionary."""
    require(type(data) is bytes and len(data) <= MAX_CHUNK)
    if len(data) < 64:
        return 0, data
    if not telemetry and len(data) >= 32768:
        sample = b"".join(
            data[i : i + 2048] for i in (0, len(data) // 2, len(data) - 2048)
        )
        if len(zstd.compress(sample, level=1)) >= len(sample):
            return 0, data
    packed = zstd.compress(data, level=3)
    best = (1, packed) if len(packed) < len(data) else (0, data)
    if telemetry:
        # Byte-stream split for an owner-declared 12-byte record layout.
        # Every chunk is self-contained, including a final partial record.
        split = b"".join(data[i::12] for i in range(12))
        other = zstd.compress(split, level=3)
        if len(other) < len(best[1]):
            return 2, other
    return best


def decompress(codec, data, size):
    integer(size, 0, MAX_CHUNK)
    integer(codec, 0, 2)
    if not codec:
        return fixed(data, size)
    require(type(data) is bytes and 0 < len(data) < size)
    try:
        info = zstd.get_frame_info(data)
        require(info.decompressed_size == size and info.dictionary_id == 0)
        reader = zstd.ZstdDecompressor(
            options={zstd.DecompressionParameter.window_log_max: 23}
        )
        value = reader.decompress(data, max_length=size + 1)
        require(reader.eof and not reader.unused_data)
        fixed(value, size)
        if codec == 2:
            raw = bytearray(size)
            start = 0
            for i in range(12):
                count = len(range(i, size, 12))
                raw[i::12] = value[start : start + count]
                start += count
            return bytes(raw)
        return value
    except zstd.ZstdError:
        raise Refused("invalid compression frame") from None


class Adaptive:
    pack = staticmethod(compress)
    unpack = staticmethod(decompress)


def layout(data, method):
    if method == "fixed":
        for start in range(0, len(data), CHUNK):
            yield data[start : start + CHUNK]
    elif method == "cdc":
        from pyfastcdc import FastCDC

        if data:
            for cut in FastCDC(64 << 10).cut_buf(data):
                yield data[cut.offset : cut.offset + cut.length]
    else:
        raise Refused("unknown chunking strategy")


def selected(indices):
    indices = tuple(indices)
    require(5 <= len(indices) <= 9)
    for i in indices:
        integer(i, 0, 8)
    require(len(set(indices)) == len(indices))
    return indices


def rows(db, query, key, indices):
    # The only variable SQL is the number of placeholders, bounded by selected().
    db.setlimit(sqlite3.SQLITE_LIMIT_LENGTH, 3 << 20)
    params = ",".join("?" for _ in indices)
    return db.execute(
        query + f" AND idx IN ({params}) ORDER BY idx LIMIT 10", (key, *indices)
    ).fetchall()


class ArchiveStore(Store):
    """All new parts and their private index become durable in the same stage."""

    filename = "archive.prokyon"

    def __init__(self, directory, *, initialize=False, additions=()):
        super().__init__(directory, initialize=initialize)
        self.additions = additions
        self.stage_bytes = self.stage_allocated = 0
        if initialize:
            with database(self.path, write=True) as db:
                db.execute(f"PRAGMA application_id={APP_ID}")
                db.execute("PRAGMA user_version=1")
                db.execute("""CREATE TABLE chunks(
                    id BLOB, idx INTEGER, data BLOB NOT NULL, PRIMARY KEY(id,idx))""")
        with database(self.path, recover=True) as db:
            require(db.execute("PRAGMA application_id").fetchone() == (APP_ID,))
            require(db.execute("PRAGMA user_version").fetchone() == (1,))

    def _rows(self, db, package):
        db.executemany("INSERT INTO chunks VALUES(?,?,?)", self.additions)
        meta = FEC.split(package.metadata)
        length = len(package.metadata).to_bytes(4)
        return [
            (package.head, p.index, length + m.data, p.data)
            for p, m in zip(package.fragments, meta, strict=True)
        ]

    def stage(self, *args, **kwargs):
        super().stage(*args, **kwargs)
        stat = self.path.stat()
        self.stage_bytes, self.stage_allocated = stat.st_size, stat.st_blocks * 512

    def load(self, head, *, complete=False, indices=POSITIONS):
        indices = selected(indices)
        with database(self.path, recover=True) as db:
            records = rows(
                db, "SELECT idx,meta,data FROM copies WHERE head=?", head, indices
            )
        require(5 <= len(records) <= 9)
        pieces = tuple(Fragment(i, part) for i, _, part in records)
        # Metadata is also 5/9. The trusted head pins its signed contents.
        # Trying at most C(9,5) sets tolerates damaged metadata among extras.
        for group in itertools.combinations(records, 5):
            try:
                length = int.from_bytes(group[0][1][:4])
                integer(length, 16, META_LIMIT)
                subset = [
                    Fragment(i, m[4:])
                    for i, m, _ in group
                    if type(m) is bytes and int.from_bytes(m[:4]) == length
                ]
                raw = FEC.join(subset, length)
                package = Package(raw, pieces)
                require(package.head == head and self._consistent(raw))
            except (Refused, TypeError, IndexError, ValueError):
                continue
            if complete:
                encoded = FEC.split(raw)
                require(
                    len(records) == 9
                    and all(
                        m == length.to_bytes(4) + encoded[i].data for i, m, _ in records
                    )
                )
            return package
        raise Refused("insufficient intact metadata")


@dataclass(frozen=True)
class Snapshot:
    view: View
    data: bytes
    codecs: tuple
    name: bytes
    media: bytes


def aad(anchor, descriptor):
    return encode([MAGIC, anchor.vault, anchor.file, AES, *descriptor])


def encode_chunk(anchor, chunk, adaptive, telemetry):
    codec, coded = Adaptive.pack(chunk, telemetry=telemetry) if adaptive else (0, chunk)
    key = AESGCM.generate_key(bit_length=256)
    descriptor = [token_bytes(16), token_bytes(12), codec, len(chunk), len(coded) + 16]
    encrypted = Policy.cipher(AES, key).encrypt(
        descriptor[1], coded, aad(anchor, descriptor)
    )
    parts = FEC.split(encrypted)
    record = [descriptor, key, FEC.catalogue(descriptor[0], parts)]
    return record, [(descriptor[0], p.index, p.data) for p in parts]


def open_chunk(db, anchor, record, indices, *, complete):
    uid = fixed(array(array(record, 3)[0], 5)[0], 16)
    parts = tuple(
        Fragment(i, p)
        for i, p in rows(db, "SELECT idx,data FROM chunks WHERE id=?", uid, indices)
    )
    return open_fragments(anchor, record, parts, complete=complete)


def open_fragments(anchor, record, parts, *, complete):
    """Authenticate one extent from either SQLite or a bounded portable frame."""
    desc, key, catalogue = array(record, 3)
    uid, nonce, codec, size, length = array(desc, 5)
    fixed(uid, 16)
    fixed(nonce, 12)
    integer(codec, 0, 2)
    integer(size, 1, MAX_CHUNK)
    integer(length, 17, size + 16)
    if complete:
        require(len(parts) == 9 and FEC.catalogue(uid, parts) == catalogue)
    encoded = FEC.join(FEC.select(uid, catalogue, length, parts), length)
    try:
        clear = Policy.cipher(AES, fixed(key, 32)).decrypt(
            nonce, encoded, aad(anchor, desc)
        )
    except InvalidTag:
        raise Refused("chunk authentication failed") from None
    return Adaptive.unpack(codec, clear, size)


def check_label(value):
    require(type(value) is bytes and 1 <= len(value) <= 255)
    return value


def restore(store, anchor, package, device, head, indices, *, complete=False):
    view = inspect(anchor, package.metadata, clock())
    if type(device) is RecoveryCustodian:
        # Only the enrolled owner-side custodian may open a separately sealed
        # recovery credential. Do not pass this handle to a compute worker.
        require(not store.path.parent.samefile(device.directory))
        raw = device.restore(anchor, package, head)
    else:
        raw = verify_copy(anchor, package, device, head)
    magic, version, name, media, size, checksum, pages = array(decode(raw, 1 << 20), 7)
    require(magic == MAGIC and version == 1 and type(pages) is list)
    check_label(name)
    check_label(media)
    integer(size, 0, MAX)
    require(all(type(page) is list and page for page in pages))
    entries = [item for page in pages for item in page]
    output = bytearray()
    codecs = []
    with database(store.path, recover=True) as db:
        for record in entries:
            desc = array(array(record, 3)[0], 5)
            require(desc[2] != 2 or media == TELEMETRY)
            require(len(output) + integer(desc[3], 1, MAX_CHUNK) <= size)
            output.extend(open_chunk(db, anchor, record, indices, complete=complete))
            codecs.append(record[0][2])
    require(
        len(output) == size and hashlib.sha384(output).digest() == fixed(checksum, 48)
    )
    require(clock() < view.policy[0][4])
    return Snapshot(view, bytes(output), tuple(codecs), name, media), entries


class Publication(Vault):
    def __init__(self, store, witness, expected):
        super().__init__(witness.anchor, store, witness)
        self.expected = expected

    def _before_publish(self, staged, devices, review_by):
        for device in devices:
            snapshot, _ = restore(
                self.store,
                self.anchor,
                staged,
                device,
                staged.head,
                POSITIONS,
                complete=True,
            )
            require(snapshot.data == self.expected)


class Archive:
    """Trusted local owner interface. Receipts and keys stay outside the archive."""

    def __init__(self, directory, witness, *, initialize=False):
        self.store = ArchiveStore(directory, initialize=initialize)
        self.witness = witness
        self.anchor = witness.anchor
        self.vault = Vault(self.anchor, self.store, witness)

    def _read(self, device, indices, historical=None):
        self.vault._check_store()
        current = self.witness.current()
        head = historical if historical is not None else current
        require(head != ZERO and self.witness.has_head(fixed(head, 48)))
        package = self.store.load(head, indices=indices)
        snapshot, records = restore(
            self.store, self.anchor, package, device, head, indices
        )
        require(self.witness.current() == current)
        self.vault._check_store()
        return snapshot, records

    def read(self, device, indices=POSITIONS):
        return self._read(device, selected(indices))[0]

    def historical(self, head, device, *, owner_confirmed=False):
        require(owner_confirmed is True and head != self.witness.current())
        return self._read(device, POSITIONS, head)[0]

    def rotate_signer(self, owner, policy, signer, devices, *, stop=None):
        """Preserve the generation only for a root-approved same-recipient rotation."""
        require(owner.role == b"owner")
        current = self.read(owner)
        prior = current.view
        package = self.store.load(prior.head)
        proposal = change(
            self.anchor, package, prior.head, owner, policy, signer, "rotate"
        )
        require(policy[0][6] != prior.policy[0][6], "unchanged signer")
        require(self.witness.current() == prior.head)
        return Publication(self.store, self.witness, current.data).commit(
            proposal, prior.head, devices, review_by=clock() + 86400, stop=stop
        )

    def write(
        self,
        data,
        policy,
        signer,
        devices,
        *,
        name=b"example",
        media=b"application/octet-stream",
        adaptive=True,
        reuse=False,
        method="fixed",
        prior_owner=None,
        stop=None,
    ):
        require(type(data) is bytes and len(data) <= MAX)
        require(type(reuse) is bool and type(adaptive) is bool)
        head = self.witness.current()
        previous = None
        candidates = {}
        if head != ZERO:
            owner = prior_owner if prior_owner is not None else devices[0]
            require(owner.role == b"owner")
            prior, records = self._read(owner, POSITIONS)
            previous = prior.view
            require(previous.head == head)
            if reuse:
                require(
                    policy == previous.policy
                    and name == prior.name
                    and media == prior.media,
                    "new trust scope requires fresh encryption",
                )
                offset = 0
                for item in records:
                    length = item[0][3]
                    value = prior.data[offset : offset + length]
                    candidates[hashlib.sha384(value).digest()] = (offset, item)
                    offset += length
        entries, additions = [], []
        payload = reused = 0
        for chunk in layout(data, method):
            old = candidates.get(hashlib.sha384(chunk).digest()) if candidates else None
            if old and prior.data[old[0] : old[0] + len(chunk)] == chunk:
                entries.append(old[1])
                reused += 1
            else:
                record, parts = encode_chunk(
                    self.anchor, chunk, adaptive, media == TELEMETRY
                )
                additions.extend(parts)
                entries.append(record)
                payload += record[0][4]
        require(len(entries) <= 1024, "index capacity exceeded")
        pages = [entries[i : i + 32] for i in range(0, len(entries), 32)]
        index = encode(
            [
                MAGIC,
                1,
                check_label(name),
                check_label(media),
                len(data),
                hashlib.sha384(data).digest(),
                pages,
            ]
        )
        package = seal(self.anchor, policy, signer, index, previous=previous)
        store = ArchiveStore(self.store.path.parent, additions=additions)
        Publication(store, self.witness, data).commit(
            package, head, devices, review_by=clock() + 86400, stop=stop
        )
        view = inspect(self.anchor, package.metadata, clock())
        return dict(
            chunks=len(entries),
            reused=reused,
            compressed=sum(x[0][2] for x in entries),
            payload=payload,
            fragments=sum(len(p) for _, _, p in additions),
            parity=sum(len(p) for _, i, p in additions if i >= 5),
            index=len(index),
            index_fragments=sum(len(p.data) for p in package.fragments),
            metadata=sum(4 + len(p.data) for p in FEC.split(package.metadata)),
            signed_packet=len(package.metadata),
            envelopes=len(encode(view.envelopes)),
            archive=store.stage_bytes,
            archive_allocated=store.stage_allocated,
        )
