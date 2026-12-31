"""End-to-end CPU timings on generated inputs with full verification."""
import argparse
import json
import os
import random
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CPU = ROOT / "build/cpu"
sys.path.insert(0, str(ROOT / "tests"))
from age_interop import helper


def timed(action, *params):
    start = time.perf_counter_ns()
    result = action(*params)
    return time.perf_counter_ns() - start, result


def execute(args, payload=b""):
    raw = subprocess.run(args, input=payload, capture_output=True, check=True, timeout=180)
    return json.loads(raw.stdout)


def storage():
    vault = execute([CPU / "vault-timing"])
    phrase = os.urandom(24).hex().encode() + b"\n"
    data = random.Random(498).randbytes(16 << 20)
    seal, locked = timed(helper, AGE, "seal", data, phrase)
    restore, plain = timed(helper, AGE, "open", locked, phrase)
    assert data == plain
    pq = execute([sys.executable, "-B", ROOT / "pq/tools/bench_streaming.py", "16", "--workers", "3"])
    assert pq["matched"] and pq["input_bytes"] == len(data)
    return {"vault_ns": vault, "age_ns": {"seal": seal, "open": restore}, "pq": pq}


def calculation(reverse):
    results = {}
    with tempfile.TemporaryDirectory() as temp:
        path = Path(temp) / "test.prokyon"
        path.write_text(json.dumps({"selections": [[7, 42, 1], [10, 99, 0]] * 2048}))
        for protect in (reverse, not reverse):
            job = json.dumps({"path": str(path), "ninefold": protect}).encode()
            wall, response = timed(execute, [CPU / "prokyon-select", "--pipe"], job)
            assert response["verified"] and response["backend"] == "bgv-cpu"
            assert response["ninefold"] is protect and response["values"] == [7, 99] * 2048
            results["selection_ninefold" if protect else "selection"] = {
                "wall_ns": wall, "ns": response["timingNs"]}
    linear = {"weights": [3, 5], "bias": 7, "inputs": [[2, 4]] * 4096}
    wall, r = timed(execute, [CPU / "prokyon-compute", "--pipe-inline"], json.dumps(linear).encode())
    assert r["verified"] and not r["gpu"] and not r["remote"] and len(r["values"]) == 4096
    assert all(abs(x - 33) < 1e-6 for x in r["values"])
    results["ckks"] = {"wall_ns": wall, "max_error": r["maxError"]}
    count = ROOT / "pq/fhe/build/count"
    wall, r = timed(execute, [count, "--sum-u16"], struct.pack("<4096H", *range(4096)))
    assert r["sum"] == sum(range(4096))
    results["sum"] = {"wall_ns": wall, **r}
    return results


if __name__ == "__main__":
    if not __debug__:
        raise SystemExit("Use Python with assertions enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--build-dir", type=Path, default=CPU, help="Trusted CMake CPU build directory")
    args = parser.parse_args()
    CPU = args.build_dir.resolve()
    if args.runs < 1:
        parser.error("At least one measured run is required")
    os.umask(0o077)
    os.environ["CUDA_VISIBLE_DEVICES"] = ""
    cache = (CPU / "CMakeCache.txt").read_text().splitlines()
    age = next((v.split("=", 1)[1] for v in cache if v.startswith("FILE_HELPER:FILEPATH=")), "")
    if not age or not Path(age).is_file():
        raise SystemExit("Configure this build with FILE_HELPER")
    AGE = Path(age)
    if "PROKYON_CUDA:BOOL=OFF" not in cache:
        raise SystemExit("Build the CPU profile with bash bin/build --with-pq")
    for i in range(args.runs + 1):
        record = {"run": i, "warmup": i == 0, "logical_cpus": len(os.sched_getaffinity(0)),
                  **storage(), **calculation(bool(i % 2))}
        print(json.dumps(record, sort_keys=True), flush=True)
