"""Run two SEAL services and three vectorized plaintext baselines on shared inputs."""

import csv
import hashlib
import json
import math
import os
from pathlib import Path
import platform
from statistics import median
import subprocess
import sys
import tempfile

import numpy as np

from fixtures import (
    ROWS, check_fixture, coefficients, layernorm_float64, make_fixture, softmax_float64,
)

OUT = Path("results")
ORDERS = (
    ("fine", "candidate", "clear"),
    ("candidate", "clear", "fine"),
    ("clear", "fine", "candidate"),
    ("clear", "candidate", "fine"),
    ("candidate", "fine", "clear"),
    ("fine", "clear", "candidate"),
)
ERRORS = ("sm_err", "ln_err", "sum_err")
CLOCKS = ("soft_ms", "norm_ms", "both_ms", "cycle_ms", "checked_ms")


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def write_json(filename, data):
    (OUT / filename).write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")


def read_rows(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))


def encrypted(tag, seed, flip, verify):
    path = OUT / f"{tag}-{seed}.csv"
    flag = "verify" if verify else "1"
    env = dict(os.environ, VR_RELIN=flag, VR_DYAD=flag, VR_RESCALE=flag)
    if verify:
        env["VR_VERIFY_LN"] = "1"
    pairs = 1 if verify else 4
    with path.open("x") as out, path.with_suffix(".log").open("x") as log:
        command = ["./service_" + tag, str(pairs), str(flip)]
        subprocess.run(command, stdout=out, stderr=log, env=env, check=True)

    rows = read_rows(path)
    assert len(rows) == 2 * (pairs + 1)
    assert len({r["input_crc"] for r in rows}) == len(rows)
    assert "128 exact ciphertext roundtrips and 56 rejected" in path.with_suffix(".log").read_text()
    for i, row in enumerate(rows):
        assert all(math.isfinite(float(value)) for value in row.values())
        assert int(row["seq"]) == i + 1 and int(row["pair"]) == i // 2 - 1
        assert int(row["packed"]) == 2 * ((i % 2) ^ ((i // 2) % 2) ^ flip)
        assert int(row["sm_relin"]) == 40 and int(row["ln_relin"]) == 16
        assert int(row["key_bytes"]) == 9438800
        assert all(0 <= float(row[k]) < 1e-6 for k in ERRORS)
        timer = float(row["both_ms"])
        assert abs(float(row["soft_ms"]) + float(row["norm_ms"]) - timer) < 1e-6
        assert 0 < timer <= float(row["cycle_ms"]) <= float(row["checked_ms"])
    stats = {"max_error": {k: max(float(r[k]) for r in rows) for k in ERRORS}}
    if not verify:
        for name, code in (("compact", "2"), ("raw", "0")):
            selected = [r for r in rows[2:] if r["packed"] == code]
            assert len(selected) == pairs
            stats[name] = {k: median(float(r[k]) for r in selected) for k in CLOCKS}
    return stats


def clear(seed, order, truth):
    with tempfile.TemporaryDirectory() as tmp:
        command = ["avx/bin/bench", "input", tmp, "8", str(order)]
        observed = subprocess.check_output(command, text=True)
        assert list(map(int, observed.split())) == list(range(8))
        path = OUT / f"plain-{seed}.csv"
        path.write_bytes((Path(tmp) / "timing.csv").read_bytes())
        rows = read_rows(path)
        assert len(rows) == 3 * 6 * 32
        result = {}
        for name in ("avx512", "avx2", "bounded"):
            arrays = [np.fromfile(Path(tmp) / f"{name}-{op}", dtype="<f8").reshape(ROWS, 4)
                      for op in ("softmax", "layernorm")]
            actual = np.stack(arrays)
            assert np.isfinite(actual).all()
            error = float(np.max(np.abs(actual - truth)))
            mass_error = float(np.max(np.abs(actual[0].sum(axis=1) - 1)))
            assert max(error, mass_error) <= 1e-12
            blocks = []
            for b in range(6):
                block = [r for r in rows if r["method"] == name and int(r["block"]) == b]
                assert sorted(int(r["rep"]) for r in block) == list(range(32))
                blocks.append(median(int(r["softmax_ns"]) + int(r["layernorm_ns"])
                                     for r in block))
            result[name] = dict(both_us=median(blocks) / 1000, max_error=error)
        return result


def summarize(rows):
    report = {}
    for wire in ("compact", "raw"):
        scores = {}
        for key in CLOCKS:
            old, new = [[r[tag][wire][key] for r in rows] for tag in ("fine", "candidate")]
            scores[key] = dict(
                baseline=median(old), optimized=median(new),
                reduction_pct=100 * (1 - median(new) / median(old)),
                wins=sum(b < a for a, b in zip(old, new)),
            )
        scores["candidate_vs_avx512"] = median(
            r["candidate"][wire]["both_ms"] * 1000 / r["clear"]["avx512"]["both_us"]
            for r in rows
        )
        report[wire] = scores
    return report


def main(mode):
    if not __debug__ or mode not in ("smoke", "paired"):
        raise SystemExit("Run with assertions enabled using run.sh.")
    OUT.mkdir()
    files = [
        "service.cpp", "frames.hpp", "fine.inc", "candidate.inc", "bothntt.hpp",
        "service_fine", "service_candidate", "avx/bin/bench", "benchmark.py",
        "fixtures.py", "algebra.py",
    ]
    metadata = dict(
        mode=mode, numpy=np.__version__, python=platform.python_version(),
        compiler=subprocess.check_output(["g++", "--version"], text=True).splitlines()[0],
        cpu=next(line.split(":", 1)[1].strip() for line in Path("/proc/cpuinfo").read_text().splitlines()
                 if line.startswith("model name")),
        affinity=sorted(os.sched_getaffinity(0)), hashes={p: digest(p) for p in files},
    )
    write_json("environment.json", metadata)
    verify = mode == "smoke"
    rows = []
    for i in range(1 if verify else 24):
        seed = 730019 if verify else (741221 if i < 12 else 852351) + i % 12
        order = ORDERS[i % 6]
        print(f"Input {seed} · {' / '.join(order)}", flush=True)
        x = make_fixture(seed)
        check_fixture(x)
        truth = np.stack([softmax_float64(x), layernorm_float64(x)])
        x.astype("<f8").tofile("input")
        truth.astype("<f8").tofile("truth")
        np.concatenate(coefficients()).astype("<f8").tofile("coefs")
        hashes = {p: digest(p) for p in ("input", "truth", "coefs")}
        row = dict(seed=seed, order=order, hashes=hashes)
        for tag in order:
            if tag == "clear":
                row[tag] = clear(seed, i % 12, truth)
            else:
                row[tag] = encrypted(tag, seed, i % 2, verify)
            assert hashes == {p: digest(p) for p in hashes}
        rows.append(row)
        write_json("inputs.json", rows)

    if verify:
        print("PASS · both encrypted workers and all three FP64 controls matched the reference")
    else:
        report = summarize(rows)
        write_json("summary.json", report)
        print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main(sys.argv[1])
