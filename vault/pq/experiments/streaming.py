"""Recheck striped scheduling with the app coder, synchronous files and page-cache reads."""

import io
import json
import os
import random
from concurrent.futures import ThreadPoolExecutor
from contextlib import nullcontext
from statistics import median

from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from prokyon.storage import Fragment, Ninefold

from .baseline import MIB, PICKS, SEED, check, disk, metadata, streams
from .codecs import isolated, timed


def spans(length, stripe):
    """Both input offset and fragment offset include a short final stripe."""
    offset = 0
    for start in range(0, length, stripe):
        count = min(stripe, length - start)
        if count < 16:
            raise ValueError("synthetic stripe shorter than coder minimum")
        yield start, count, offset
        offset += (count + 4) // 5


def stream(source, stripe, workers):
    runtime = ThreadPoolExecutor(workers) if workers > 1 else nullcontext()
    writes, reads = [], []
    with runtime as pool:
        def apply(function, source):
            if pool is None:
                return map(function, source)
            return pool.map(function, source, buffersize=workers * 2)

        for i in range(6):
            with streams() as store:
                # Fixed suite and known geometry. Fresh independent key per run.
                key = AESGCM(AESGCM.generate_key(bit_length=256))
                nonce = os.urandom(12)
                payload = nonce + key.encrypt(nonce, source, b"stream timing")

                def split(span):
                    start, count, _ = span
                    return Ninefold.split(payload[start : start + count])

                def combine(span):
                    _, count, off = span
                    pieces = [
                        Fragment(j, os.pread(store.files[j].fileno(), (count + 4) // 5, off))
                        for j in PICKS
                    ]
                    return Ninefold.join(pieces, count)

                def write():
                    for parts in apply(split, spans(len(payload), stripe)):
                        for f, part in zip(store.files, parts, strict=True):
                            check(len(part.data), f.write(part.data))
                    return disk(store.files)

                def read():
                    result = io.BytesIO()
                    for section in apply(combine, spans(len(payload), stripe)):
                        result.write(section)
                    return result.getvalue()

                size, encode = timed(write)
                output, decode = timed(read)
                check(payload, output)
                check(source, key.decrypt(output[:12], output[12:], b"stream timing"))
                if i:
                    writes.append(encode)
                    reads.append(decode)
                del payload, output
    return size | {
        "workers": workers, "stripe": stripe, "coded_input": len(source) + 28,
        "write_ns": writes, "read_ns": reads,
        "write_median_ns": median(pair[0] for pair in writes),
        "read_median_ns": median(pair[0] for pair in reads),
    }


def run():
    source = random.Random(SEED + 2).randbytes(8 * MIB)
    return {
        "environment": metadata(),
        "measurement": "one warmup, five trials [wall_ns, cpu_ns]. Split to fsync, pread to restored ciphertext. AES outside timings.",
        "cases": [
            isolated(stream, source, stripe, workers) for stripe, workers in (
                (len(source) + 28, 1), (65536, 1), (65536, 4), (MIB, 1), (MIB, 4),
            )
        ],
        "verified": True,
    }


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
