"""Fresh-process paired CKKS test. See README.md for the exact timing boundary."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

ARMS = ("base", "candidate")
ROWS, WORDS, LIMIT = 32768, 4718592, 1e-6


def require(ok, message):
    if not ok:
        raise ValueError(message)


def stats(values):
    a = np.asarray(values, dtype=float)
    require(a.size and np.all(np.isfinite(a) & (a > 0)), "Invalid timing")
    return dict(n=a.size, median=float(np.median(a)), p95=float(np.quantile(a, .95)),
                min=float(a.min()), max=float(a.max()))


def fixtures(mode, study, holdout):
    for kind, seed, x, n in study.fixtures():
        if mode == "confirm" or (kind == "performance" and seed in (62120, 62121)):
            yield kind, seed, x, n
        elif kind == "floor":
            yield kind, seed, x, n
            return
    if mode == "confirm":
        for kind, seed, x in holdout.inputs():
            yield kind, seed, x, len(x)


def execute(paths, m, x, coeffs, gold, timed):
    bench, cubin = paths
    cycles = 2 if timed else 1
    env = os.environ.copy()
    for k in ("VR_MATCHED", "VR_STAGED", "VR_SEPARATE", "VR_PIN_END", "VR_FRESH", "VR_NORM_FIRST"):
        env.pop(k, None)
    if timed:
        env["VR_MATCHED"] = "1"
    with tempfile.TemporaryDirectory() as folder:
        w = Path(folder)
        x.tofile(w / "input")
        coeffs.tofile(w / "coefs")
        raw = json.loads(subprocess.check_output(
            [bench, str(ROWS), w, cubin, str(cycles)], cwd=bench.parent, env=env))
        require(raw["arch"] > 0, "CPU fallback cannot measure GPU performance")
        require(raw["switches"] == 60 and raw["words_per_pair"] == WORDS, "Unexpected workload")
        # Initial, warm, separately timed, matched, transfer, pinned and CPU checks.
        require(raw["words_compared"] >= WORDS * (29 if timed else 7), "Missing SEAL comparisons")
        if timed:
            tm = np.asarray(raw["matched_ms"])
            require(tm.shape == (36, 3), "Expected 36 staged, two-pass, gathered triplets")
            stats(tm)
        values = [np.fromfile(w / op, "<f8").reshape(ROWS, 4) for op in m.OPS]
        error = {op: m.p.metrics(y, ref)["max_abs"] for op, y, ref in zip(m.OPS, values, gold)}
        error["sum"] = float(np.max(abs(values[0].sum(axis=1) - 1)))
        require(max(error.values()) <= LIMIT, f"Accuracy failure in {bench}: {error}")
        return dict(max_abs=error, benchmark=raw)


def fp64(plain, x, gold):
    out = subprocess.check_output([plain], input=x.T.tobytes(), cwd=plain.parent)
    data = np.frombuffer(out[-gold.nbytes:], "<f8").reshape(2, 4, ROWS).transpose(0, 2, 1)
    require(np.max(abs(data - gold)) < 3e-14, "FP64 reference mismatch")
    samples = np.fromstring(out[:-gold.nbytes].decode(), sep=" ").reshape(11, 3)
    stats(samples)
    return (samples[:, 2] / 1000.).tolist()


def summarize(rows, mode):
    timed = [r for r in rows if r["kind"] == "performance"]
    require((len(rows), len(timed)) == ((3, 2) if mode == "smoke" else (55, 16)), "Incomplete set")
    require(len({r["input_sha256"] for r in timed}) == len(timed), "Repeated timing input")
    report = dict(cases=len(rows), timed_inputs=len(timed), max_abs={}, resident_ms={})
    med = {}
    for arm in ARMS:
        tm = np.array([r[arm]["benchmark"]["matched_ms"] for r in timed])[:, :, 2]
        report["resident_ms"][arm] = stats(tm)
        med[arm] = np.median(tm, axis=1)
        report["max_abs"][arm] = {op: max(r[arm]["max_abs"][op] for r in rows)
                                  for op in rows[0][arm]["max_abs"]}
    ratios = med["base"] / med["candidate"]
    report["paired_speedup"] = stats(ratios)
    report["faster_inputs"] = int((ratios > 1).sum())
    report["median_time_saved_pct"] = 100 * (1 - report["resident_ms"]["candidate"]["median"]
                                             / report["resident_ms"]["base"]["median"])
    if "plain_ms" in timed[0]:
        p = np.median([r["plain_ms"] for r in timed], axis=1)
        report["plaintext_ms"] = stats(p)
        report["slowdown"] = {a: stats(med[a] / p) for a in ARMS}
    return report


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    for a in ARMS:
        ap.add_argument(a, type=Path)
        ap.add_argument(f"--{a}-bench", default="bench")
        ap.add_argument(f"--{a}-cubin", default="gpu.cubin")
    ap.add_argument("--mode", choices=("smoke", "confirm"), default="smoke")
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    stream = Path(str(args.out) + ".ndjson")
    require(not args.out.exists() and not stream.exists(), "Choose a new --out path")
    paths = {a: [(getattr(args, a) / getattr(args, a + "_" + name)).resolve(strict=True)
                 for name in ("bench", "cubin")] for a in ARMS}
    sys.path.insert(0, str(args.base.resolve()))
    here = Path.cwd()
    import measure as m
    import study
    import holdout
    os.chdir(here)  # study.py sets the working directory on import
    hashes = {a: [m.sha(path) for path in paths[a]] for a in ARMS}
    require(hashes["base"] != hashes["candidate"], "Identical executable and CUDA module")
    plain = (args.base / "plain").resolve()
    coeffs = np.concatenate(m.run.coefficients()).astype("<f8")
    meta = dict(mode=args.mode, numpy=np.__version__, rows=ROWS, max_abs_limit=LIMIT,
                bench_cubin_sha256=hashes, plain_sha256=m.sha(plain) if plain.is_file() else None,
                harness_sha256=m.sha(Path(__file__)), fresh_keys_per_launch=True)
    rows, profile = [], None
    with stream.open("x") as log:
        for i, (kind, seed, x, count) in enumerate(fixtures(args.mode, study, holdout)):
            x = x.astype("<f8")
            require(x.shape == (ROWS, 4), "Wrong batch shape")
            m.p.check_fixture(x)
            gold = np.stack([m.p.softmax_float64(x), m.p.layernorm_float64(x)])
            timed = kind == "performance"
            order = ARMS[::-1] if i % 2 else ARMS
            row = dict(kind=kind, seed=seed, nonpadding_rows=count, order=order,
                       input_sha256=digest(x), coefs_sha256=digest(coeffs))
            for arm in order:
                row[arm] = execute(paths[arm], m, x, coeffs, gold, timed)
                raw = row[arm]["benchmark"]
                device = {k: raw[k] for k in ("device", "arch", "threads")}
                if profile is None:
                    profile = device
                require(profile == device, "Hardware or thread count changed")
            if timed and meta["plain_sha256"]:
                row["plain_ms"] = fp64(plain, x, gold)
            rows.append(row)
            print(json.dumps(row, allow_nan=False), file=log, flush=True)
            times = {a: round(float(np.median(np.asarray(row[a]["benchmark"]["matched_ms"])[:, 2])), 4)
                     for a in ARMS} if timed else {}
            print(i + 1, kind, seed, times, row["candidate"]["max_abs"], flush=True)
    for arm in ARMS:
        require(hashes[arm] == [m.sha(p) for p in paths[arm]], "Build changed during run")
    report = summarize(rows, args.mode)
    meta.update(hardware=profile, records_sha256=m.sha(stream))
    with args.out.open("x") as f:
        json.dump(dict(meta=meta, summary=report), f, allow_nan=False, indent=2)
    print(json.dumps(report, allow_nan=False))


def digest(arr):
    import hashlib
    return hashlib.sha256(arr.tobytes()).hexdigest()


if __name__ == "__main__":
    os.environ.update(OMP_NUM_THREADS="8", OMP_PROC_BIND="close", OPENBLAS_NUM_THREADS="1")
    main()
