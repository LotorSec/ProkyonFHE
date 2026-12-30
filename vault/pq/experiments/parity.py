"""Coding-only controls. The weaker thresholds never enter a vault provider."""

import json
import os
import random
from concurrent.futures import ThreadPoolExecutor
from contextlib import nullcontext
from itertools import combinations
from statistics import median

import zfec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .baseline import MIB, PICKS, SEED, check, disk, metadata, streams
from .codecs import isolated, timed


def encode(data, k):
    width = (len(data) + k - 1) // k
    padded = data.ljust(width * k, b"\0")
    blocks = [padded[i : i + width] for i in range(0, len(padded), width)]
    return zfec.Encoder(k, 9).encode(blocks)


def decode(parts, indexes, size):
    k = len(indexes)
    blocks = zfec.Decoder(k, 9).decode([parts[i] for i in indexes], list(indexes))
    return b"".join(blocks)[:size]


def profile(k, data):
    """Replay every minimum subset for the same single encrypted object."""
    parts = encode(data, k)
    with streams() as store:
        for f, part in zip(store.files, parts, strict=True):
            check(len(part), f.write(part))
        size = disk(store.files)
        parts = [os.pread(f.fileno(), len(parts[0]), 0) for f in store.files]
        count = 0
        for indexes in combinations(range(9), k):
            check(data, decode(parts, indexes, len(data)))
            count += 1
        return size | {
            "threshold": k, "lost_tolerance": 9 - k, "coded_input": len(data),
            "expansion": size["logical"] / len(data), "subsets_verified": count,
        }


def batch(data, stride, workers):
    """A bounded, ordered stream of equal-sized stripes and a final short stripe."""
    runtime = ThreadPoolExecutor(workers) if workers > 1 else nullcontext()
    enc, dec = [], []
    with runtime as pool:
        def apply(function, inputs):
            if pool is None:
                return map(function, inputs)
            return pool.map(function, inputs, buffersize=workers * 2)

        stripes = [data[i:i + stride] for i in range(0, len(data), stride)]

        def recover(pair):
            parts, block = pair
            return decode(parts, PICKS, len(block))

        for i in range(6):
            parts, write = timed(lambda: list(apply(lambda block: encode(block, 5), stripes)))
            pairs = zip(parts, stripes, strict=True)
            output, read = timed(lambda: b"".join(apply(recover, pairs)))
            check(data, output)
            if i:
                enc.append(write)
                dec.append(read)
        with streams() as store:
            for group in parts:
                for f, part in zip(store.files, group, strict=True):
                    check(len(part), f.write(part))
            size = disk(store.files)
        return size | {
            "workers": workers, "stripe": stride, "coded_input": len(data),
            "encode_ns": enc, "decode_ns": dec,
            "encode_median_ns": median(p[0] for p in enc),
            "decode_median_ns": median(p[0] for p in dec),
        }


def run():
    source = random.Random(SEED + 2).randbytes(8 * MIB)
    cipher = AESGCM(AESGCM.generate_key(bit_length=256))
    nonce = os.urandom(12)
    coded = nonce + cipher.encrypt(nonce, source, b"parity trial")
    result = {
        "environment": metadata() | {
            "measurement": "same AES-GCM input, changing zfec threshold or stripe schedule",
        },
        "profiles": [profile(k, coded) for k in range(5, 9)],
        "schedule": [
            isolated(batch, coded, stride, workers) for stride, workers in (
                (len(coded), 1), (65536, 1), (65536, 4), (MIB, 1), (MIB, 4),
            )
        ],
    }
    check(source, cipher.decrypt(nonce, coded[12:], b"parity trial"))
    result["verified"] = True
    return result


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
