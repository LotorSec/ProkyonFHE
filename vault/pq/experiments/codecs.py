"""Head-to-head CPU codecs on freshly generated, owner-only data."""

from __future__ import annotations

import json
import lzma
import os
import resource
import zlib
from compression import zstd
from importlib.metadata import version
from statistics import median
from time import perf_counter_ns, process_time_ns

from .baseline import MIB, check, fixtures, measure, metadata

LEVELS = {"zstd": (1, 3, 9), "lz4": (0, 9), "brotli": (1, 5),
          "lzma": (0, 6), "deflate": (1, 6)}
RUNS = 3


def compress(name, level, source):
    if name == "zstd":
        return zstd.compress(source, level=level)
    if name == "lz4":
        import lz4.frame
        return lz4.frame.compress(source, compression_level=level)
    if name == "brotli":
        import brotli
        return brotli.compress(source, quality=level)
    if name == "lzma":
        return lzma.compress(source, preset=level)
    if name == "deflate":
        return zlib.compress(source, level)
    raise ValueError(name)


def expand(name, data, size, dictionary=None):
    """Require complete frames and exact known size. No external input is accepted."""
    if not 0 <= size <= 16 * MIB:
        raise ValueError("unexpected plaintext size")
    if name == "zstd":
        codec = zstd.ZstdDecompressor(
            zstd_dict=dictionary, options={zstd.DecompressionParameter.window_log_max: 24}
        )
    elif name == "lz4":
        import lz4.frame
        codec = lz4.frame.LZ4FrameDecompressor()
    elif name == "brotli":
        import brotli
        decoder = brotli.Decompressor()
        plain = decoder.process(data, output_buffer_limit=size + 1)
        check(True, decoder.is_finished())
        check(size, len(plain))
        return plain
    elif name == "lzma":
        codec = lzma.LZMADecompressor(memlimit=32 * MIB)
    elif name == "deflate":
        codec = zlib.decompressobj()
    else:
        raise ValueError(name)
    plain = codec.decompress(data, max_length=size + 1)
    check(True, codec.eof)
    if codec.unused_data:
        raise ValueError("unexpected trailing data")
    check(size, len(plain))
    return plain


def timed(function):
    start = perf_counter_ns()
    cpu_start = process_time_ns()
    result = function()
    return result, [perf_counter_ns() - start, process_time_ns() - cpu_start]


def isolated(function, *args):
    """Measure process high-water RSS in a fresh child for each CPU job."""
    reader, writer = os.pipe()
    pid = os.fork()
    if pid == 0:
        os.close(reader)
        try:
            result = function(*args)
            result["peak_rss_kib"] = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
            with os.fdopen(writer, "w") as out:
                json.dump(result, out)
        except BaseException:
            import traceback
            traceback.print_exc()
            os._exit(1)
        os._exit(0)
    os.close(writer)
    with os.fdopen(reader) as stream:
        raw = stream.read()
    if os.waitpid(pid, 0)[1]:
        raise RuntimeError("CPU trial failed")
    return json.loads(raw)


def compare(name, level, source, chunk_size):
    chunks = [source[i:i + chunk_size] for i in range(0, len(source), chunk_size)]
    enc, dec = [], []
    for i in range(RUNS + 1):
        packed, write = timed(lambda: [compress(name, level, value) for value in chunks])
        restored, read = timed(lambda: [
            expand(name, data, len(original))
            for data, original in zip(packed, chunks, strict=True)
        ])
        check(chunks, restored)
        if i:
            enc.append(write)
            dec.append(read)
    sizes, restored = measure(packed)
    check(packed, restored)
    return sizes | {
        "codec": name, "level": level, "chunk_size": chunk_size,
        "source": len(source), "encode_ns": enc, "decode_ns": dec,
        "encode_median_ns": median(pair[0] for pair in enc),
        "decode_median_ns": median(pair[0] for pair in dec),
        "saves_payload": sizes["payload"] < len(source),
    }


def run():
    result = {
        "environment": metadata() | {
            "zlib": zlib.ZLIB_RUNTIME_VERSION,
            "lz4": version("lz4"), "brotli": version("brotli"),
        },
        "method": "1 warmup then 3 runs, [wall_ns, cpu_ns] per operation. Forced codecs, no raw fallback.",
        "fixtures": {},
    }
    for label, source in fixtures().items():
        result["fixtures"][label] = [
            isolated(compare, name, level, source, MIB)
            for name, levels in LEVELS.items()
            for level in levels
        ]
    rows = fixtures()["records"] * 8
    result["chunks"] = [
        isolated(compare, name, level, rows, size)
        for name, level in (("zstd", 3), ("lz4", 0), ("brotli", 5))
        for size in (65536, 262144, MIB, 4 * MIB, 8 * MIB)
    ]
    result["verified"] = True
    return result


if __name__ == "__main__":
    print(json.dumps(run(), indent=2))
