"""Offline study of intra-history reuse. Opt-in even for the synthetic benchmark."""

import argparse
import json
from importlib.metadata import version
from time import perf_counter_ns

from .baseline import MIB, check, metadata, revisions, streams
from .codecs import isolated

SIZES = (65536, 262144, MIB, 4 * MIB, 8 * MIB)


def chunks(data, target, method):
    if method == "fixed":
        for start in range(0, len(data), target):
            yield data[start : start + target]
        return
    from pyfastcdc import FastCDC

    # PyFastCDC caps its nominal mean at 4 MiB. Keep pairs explicit.
    if method == "paired" and target == 8 * MIB:
        boundaries = FastCDC(target // 2).cut_buf(data)
        for first in boundaries:
            second = next(boundaries, None)
            length = first.length + (0 if second is None else second.length)
            yield data[first.offset : first.offset + length]
    elif method == "fastcdc" and target <= 4 * MIB:
        for boundary in FastCDC(target).cut_buf(data):
            yield data[boundary.offset : boundary.offset + boundary.length]
    else:
        raise ValueError("unsupported CDC study")


def read_range(store, index, start, count):
    """Raw inputs only. The authenticated index stores ciphertext sizes."""
    position = 0
    result = bytearray()
    for item in store.lookup(index):
        end = position + item.size - 28  # AES-GCM nonce and tag
        if end > start:
            data = store.get(item)
            result.extend(data[max(start - position, 0) : start + count - position])
        if end >= start + count:
            break
        position = end
    check(count, len(result))
    return bytes(result)


def trial(pattern, method, target, size=24 * MIB):
    # One fixture and one implicit owner per ephemeral store. Dictionary keys
    # are complete byte strings, with exact equality and no public fingerprints.
    seen = {}
    indexes = []
    snapshots = []
    with streams() as store:
        for data in revisions(pattern, size):
            start = perf_counter_ns()
            parts = list(chunks(data, target, method))
            split_ns = perf_counter_ns() - start
            check(data, b"".join(parts))
            start = perf_counter_ns()
            items = []
            hits = 0
            retained = 0
            for value in parts:
                if value in seen:
                    hits += 1
                    retained += len(value)
                else:
                    seen[value] = store.put(value)
                items.append(seen[value])
            indexes.append(store.index(items))
            snapshots.append({
                "source": len(data), "references": len(parts), "reused": hits,
                "reused_bytes": retained, "split_ns": split_ns,
                "append_ns": perf_counter_ns() - start,
            })
        totals = store.stats()
        seen.clear()
        for data, index, snapshot in zip(
            revisions(pattern, size), indexes, snapshots, strict=True
        ):
            start = perf_counter_ns()
            restored = b"".join(store.get(item) for item in store.lookup(index))
            snapshot["read_ns"] = perf_counter_ns() - start
            check(data, restored)
            offset = len(data) // 2
            start = perf_counter_ns()
            page = read_range(store, index, offset, 4096)
            snapshot["range_ns"] = perf_counter_ns() - start
            check(data[offset : offset + 4096], page)
        return totals | {
            "method": method, "target": target, "history": snapshots,
            "source": sum(s["source"] for s in snapshots),
        }


def run():
    result = {
        "environment": metadata() | {"pyfastcdc": version("pyfastcdc")},
        "method": "one owner, raw random revisions, reuse within each history only",
        "cases": {},
    }
    for pattern in ("replace", "insert"):
        result["cases"][pattern] = [
            isolated(trial, pattern, method, target)
            for target in SIZES
            for method in ("fixed", "fastcdc" if target < 8 * MIB else "paired")
        ]
    result["verified"] = True
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--study-reuse", action="store_true", required=True)
    parser.parse_args()
    print(json.dumps(run(), indent=2))
