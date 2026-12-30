"""Synthetic binary layouts and same-owner small-record comparisons."""

import json
from compression import zstd
from time import perf_counter_ns

import cbor2

from .baseline import check, fixtures, measure, metadata, small
from .codecs import compress, expand, timed

BLOCK = 4096
STRIDE = 8


def split_bytes(data):
    if len(data) % STRIDE:
        raise ValueError("incomplete telemetry record")
    return b"".join(data[i::STRIDE] for i in range(STRIDE))


def merge_bytes(data):
    if len(data) % STRIDE:
        raise ValueError("incomplete telemetry column")
    rows = len(data) // STRIDE
    output = bytearray(len(data))
    for i in range(STRIDE):
        output[i::STRIDE] = data[i * rows : (i + 1) * rows]
    return bytes(output)


def omit_zeros(data):
    """A one-bit-per-page header followed by nonzero pages in order."""
    bits = bytearray((len(data) + 8 * BLOCK - 1) // (8 * BLOCK))
    body = bytearray()
    for i, offset in enumerate(range(0, len(data), BLOCK)):
        page = data[offset : offset + BLOCK]
        if page != bytes(len(page)):
            bits[i // 8] |= 1 << (i % 8)
            body.extend(page)
    return bytes(bits + body)


def restore_zeros(data, size):
    pos = (size + 8 * BLOCK - 1) // (8 * BLOCK)
    if len(data) < pos:
        raise ValueError("incomplete page map")
    plain = bytearray(size)
    for i, offset in enumerate(range(0, size, BLOCK)):
        if data[i // 8] & (1 << (i % 8)):
            count = min(BLOCK, size - offset)
            page = data[pos : pos + count]
            check(count, len(page))
            plain[offset : offset + count] = page
            pos += count
    check(pos, len(data))
    return bytes(plain)


def layout(source, transform, inverse, method, level):
    def write():
        value = transform(source)
        payload = compress(method, level, value) if method else value
        return payload, len(value)

    (packed, size), encoding = timed(write)
    stats, (blob,) = measure([packed])
    data, decoding = timed(
        lambda: inverse(expand(method, blob, size) if method else blob)
    )
    check(source, data)
    return stats | {
        "source": len(source), "codec": method, "level": level, "intermediate": size,
        "encode_ns": encoding, "decode_ns": decoding,
    }


def tiny(group, *, dictionary=False):
    """A packed group represents a single owner and authorization boundary."""
    records = [small(i) for i in range(256)]
    groups = [
        cbor2.dumps(records[start : start + group]) if group > 1 else records[start]
        for start in range(0, len(records), group)
    ]
    training_ns = 0
    blobs = []
    prepared = None
    if dictionary:
        train = [small(i) for i in range(1000, 2500)]
        start = perf_counter_ns()
        prepared = zstd.train_dict(train, dict_size=4096)
        training_ns = perf_counter_ns() - start
        blobs.append(prepared.dict_content)
    start = perf_counter_ns()
    blobs.extend(zstd.compress(g, level=3, zstd_dict=prepared) for g in groups)
    encode_ns = perf_counter_ns() - start
    size, recovered = measure(blobs)
    start = perf_counter_ns()
    restored_dict = zstd.ZstdDict(recovered.pop(0)) if dictionary else None
    values = []
    for blob, original in zip(recovered, groups, strict=True):
        group_data = expand("zstd", blob, len(original), restored_dict)
        values.extend(cbor2.loads(group_data) if group > 1 else [group_data])
    decode_ns = perf_counter_ns() - start
    check(records, values)
    return size | {
        "group": group, "source": sum(map(len, records)),
        "dictionary_bytes": len(blobs[0]) if dictionary else 0,
        "training_ns": training_ns, "encode_ns": encode_ns, "decode_ns": decode_ns,
    }


def run():
    data = fixtures()
    sparse = data["sparse"]
    result = {
        "environment": metadata(),
        "telemetry": [
            layout(data["telemetry"], split_bytes, merge_bytes, method, level)
            for method, level in (("zstd", 3), ("lzma", 6), ("brotli", 5))
        ],
        "sparse": [
            layout(sparse, omit_zeros, lambda b: restore_zeros(b, len(sparse)), method, level)
            for method, level in ((None, None), ("zstd", 3))
        ],
        "tiny": [
            tiny(group, dictionary=dictionary)
            for group in (1, 16, 64, 256) for dictionary in (False, True)
        ],
    }
    result["verified"] = True
    return result


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
