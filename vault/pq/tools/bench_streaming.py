"""CPU-only portable helper measurement. Run once per process on disposable files."""

import argparse
import hashlib
import json
import os
import random
import resource
import sys
import time
from contextlib import ExitStack
from pathlib import Path
from tempfile import TemporaryFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from prokyon import streaming as stream


def run(mib, workers):
    stream.WORKERS = workers
    size = mib << 20
    inputs = random.Random(498)
    expected = hashlib.sha256()
    passwords = (b"test file key for benchmarks", b"recovery key for benchmarks")
    phases = []

    def observe(phase, done):
        if phases:
            assert phase >= phases[-1][0] and done >= phases[-1][1]
        if not phases or phase != phases[-1][0]:
            phases.append([phase, done])
        phases[-1][1] = done

    with ExitStack() as stack:
        source, blob, owner, backup, out = (
            stack.enter_context(TemporaryFile()).fileno() for _ in range(5)
        )
        for pos in range(0, size, stream.BLOCK):
            block = inputs.randbytes(min(stream.BLOCK, size - pos))
            expected.update(block)
            stream._put(source, pos, block)
        del block
        os.fsync(source)
        start = time.perf_counter()
        pair = stream.seal_file(source, blob, (owner, backup), passwords, observe)
        sealed = time.perf_counter()
        assert pair[0] == expected.hexdigest()
        assert [phase for phase, _ in phases] == [2, 3, 4] and phases[-1][1] == 800000
        phases.clear()
        result = stream.open_file(blob, out, backup, passwords[1], observe)
        restored = time.perf_counter()
        assert result == pair and os.fstat(out).st_size == size
        assert phases == [[5, 800000]]
        for pos in range(0, size, stream.BLOCK):
            assert os.pread(source, stream.BLOCK, pos) == os.pread(out, stream.BLOCK, pos)
        return dict(input_bytes=size, workers=workers, dataset_sha256=pair[0],
                    archive_bytes=os.fstat(blob).st_size, keys_bytes=sum(
                        os.fstat(k).st_size for k in (owner, backup)),
                    seal_both_checks_s=round(sealed-start, 5),
                    recovery_restore_s=round(restored-sealed, 5),
                    maxrss_KiB=resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
                    matched=True)


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Run with assertions enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mib", type=int, choices=[16, 64, 256, 1024])
    parser.add_argument("--workers", type=int, choices=range(1, 4), default=stream.WORKERS)
    args = parser.parse_args()
    print(json.dumps(run(args.mib, args.workers), sort_keys=True))
