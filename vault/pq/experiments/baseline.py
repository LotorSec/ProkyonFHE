"""Replayable synthetic storage baseline. Only the temporary fragments touch disk."""

from __future__ import annotations

import json
import os
import platform
import random
import sys
from compression import zstd
from contextlib import ExitStack, contextmanager
from dataclasses import dataclass
from importlib.metadata import version
from pathlib import Path
from struct import pack
from tempfile import TemporaryDirectory
from time import perf_counter_ns

import cbor2
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from prokyon.storage import Fragment, Ninefold

MIB = 1 << 20
SEED = 21475
HISTORY = 6
LOCAL = Path(__file__).resolve().parent / ".local"
PICKS = (0, 3, 5, 7, 8)


def fixtures():
    """Generate exactly one MiB of each, independently of optional dependencies."""
    rng = random.Random(SEED)
    rows = b"".join(small(i) for i in range(8000))[:MIB]
    telemetry = b"".join(
        pack("<IhH", i, 2012 + rng.randrange(50), (i // 100) % 256)
        for i in range(MIB // 8)
    )
    sparse = bytearray(MIB)
    for start in range(0, MIB, 65536):
        sparse[start : start + 4096] = rng.randbytes(4096)
    return {
        "records": rows,
        "telemetry": telemetry,
        "sparse": bytes(sparse),
        "compressed": zstd.compress(rng.randbytes(MIB), level=3)[:MIB],
        "random": rng.randbytes(MIB),
    }


def small(i):
    return (
        f'{{"visit":{i},"asset":"compressor-{i % 97}","status":"inspection due",'
        f'"zone":{i % 17},"run_hours":{i * 27},"service":"replace pressure sensor",'
        f'"cost_cents":{3000 + i % 127},"requester":"maintenance"}}\n'
    ).encode()


def revisions(pattern, size=24 * MIB):
    """Six cumulative 1% edits. Insertions displace every subsequent boundary."""
    rng = random.Random(SEED + 1)
    data = bytearray(rng.randbytes(size))
    yield bytes(data)
    amount = size // 100
    for i in range(1, HISTORY):
        start = i * size // 12
        end = start if pattern == "insert" else start + amount
        data[start:end] = rng.randbytes(amount)
        yield bytes(data)


def check(expected, actual):
    if expected != actual:
        raise ValueError("synthetic byte comparison failed")


def disk(files):
    for f in files:
        f.flush()
        os.fsync(f.fileno())
    stats = [os.fstat(f.fileno()) for f in files]
    return {
        "logical": sum(s.st_size for s in stats),
        "allocated": sum(s.st_blocks * 512 for s in stats),
    }


@dataclass(frozen=True)
class Location:
    ordinal: int
    offset: int
    size: int


class Streams:
    """Payload accounting using the app's coder, never a persistent vault.

    Every object, including each revision's map, gets a fresh in-memory AES
    key. The private map records ordinal, stream offset and ciphertext size.
    No keys leave this process. There is no user-supplied input.
    """

    def __init__(self, files):
        self.files = files
        self.keys = []
        self.index_bytes = 0
        self.payload_bytes = 0
        self.coded_bytes = 0

    def put(self, data):
        cipher = AESGCM(AESGCM.generate_key(bit_length=256))
        nonce = os.urandom(12)
        ordinal = len(self.keys)
        self.keys.append(cipher)
        blob = nonce + cipher.encrypt(nonce, data, pack(">Q", ordinal))
        location = Location(ordinal, self.files[0].tell(), len(blob))
        self.payload_bytes += len(data)
        for f, part in zip(self.files, Ninefold.split(blob), strict=True):
            check(len(part.data), f.write(part.data))
            self.coded_bytes += len(part.data)
        return location

    def get(self, item):
        width = (item.size + 4) // 5
        parts = [
            Fragment(i, os.pread(self.files[i].fileno(), width, item.offset))
            for i in PICKS
        ]
        blob = Ninefold.join(parts, item.size)
        return self.keys[item.ordinal].decrypt(
            blob[:12], blob[12:], pack(">Q", item.ordinal)
        )

    def index(self, locations):
        data = cbor2.dumps([[e.ordinal, e.offset, e.size] for e in locations])
        self.index_bytes += len(data)
        return self.put(data)

    def lookup(self, item):
        return [Location(*fields) for fields in cbor2.loads(self.get(item))]

    def stats(self):
        size = disk(self.files)
        check(self.coded_bytes, size["logical"])
        return {
            **size,
            "objects_incl_indexes": len(self.keys),
            "payload": self.payload_bytes - self.index_bytes,
            "index": self.index_bytes,
            "nonces_and_tags": 28 * len(self.keys),
        }


@contextmanager
def streams():
    LOCAL.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=LOCAL) as directory, ExitStack() as stack:
        files = [
            stack.enter_context((Path(directory) / str(i)).open("x+b", buffering=0))
            for i in range(9)
        ]
        yield Streams(files)


def measure(blobs, unpack=lambda x: x):
    """Verify encoded objects by reading five of nine files, including parity."""
    with streams() as store:
        items = [store.put(blob) for blob in blobs]
        index = store.index(items)
        size = store.stats()
        start = perf_counter_ns()
        recovered = [unpack(store.get(item)) for item in store.lookup(index)]
        return size | {"read_ns": perf_counter_ns() - start}, recovered


def full_snapshots(pattern):
    with streams() as store:
        original = 0
        indexes = []
        for data in revisions(pattern):
            original += len(data)
            indexes.append(store.index([store.put(data)]))
        size = store.stats()
        for data, index in zip(revisions(pattern), indexes, strict=True):
            (record,) = store.lookup(index)
            check(data, store.get(record))
        return size | {"source": original, "revisions": len(indexes)}


def metadata():
    return {
        "python": sys.version,
        "system": platform.platform(),
        "zstd": zstd.zstd_version,
        "cryptography": version("cryptography"),
        "zfec": version("zfec"),
        "cbor2": version("cbor2"),
        "seed": SEED,
        "measurement": "CPU only, AES-GCM + five of nine payload streams, ephemeral keys, no PQ vault overhead",
    }


def run():
    result = {"environment": metadata(), "fixtures": {}}
    for name, source in fixtures().items():
        raw, recovered = measure([source])
        check([source], recovered)
        zipped = zstd.compress(source, level=3)
        compressed, recovered = measure([zipped], zstd.decompress)
        check([source], recovered)
        result["fixtures"][name] = {
            "source": len(source), "raw": raw, "zstd3_forced": compressed,
        }
    tiny = [small(i) for i in range(256)]
    result["tiny_raw"], restored = measure(tiny)
    check(tiny, restored)
    result["history"] = {
        pattern: full_snapshots(pattern) for pattern in ("replace", "insert")
    }
    result["verified"] = True
    return result


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
