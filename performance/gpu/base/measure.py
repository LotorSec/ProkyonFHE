"""Validate all 4-feature outputs and time repeated encrypted evaluations.

The first two fixtures count toward the medians. The third stresses accuracy
and is deliberately excluded from aggregate timings, as in Phase 2.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import numpy as np

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT / "spread"))
import precision as p
import run
import stress

ROWS = 32768
SEEDS = (20261220, 20261221, 800031)
LIMIT = 1e-6
OPS = ("softmax", "layernorm")


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def medians(values):
    x = np.asarray(values, dtype=float)
    if x.size == 0:
        return None
    if x.ndim != 2 or x.shape[1] != 2 or not np.all(np.isfinite(x) & (x > 0)):
        raise ValueError("Expected positive finite timing pairs")
    return dict(softmax=float(np.median(x[:, 0])), layernorm=float(np.median(x[:, 1])),
                pair=float(np.median(x.sum(axis=1))), pairs=len(x))


def brief(metrics):
    return " ".join(f"{name} {m['pair']:.3f}ms" for name, m in metrics.items() if m)


def one(args, seed):
    edge = seed == SEEDS[-1]
    x = (stress.edge_rows if edge else run.batch)(seed, ROWS)
    p.check_fixture(x)
    ref = np.stack((p.softmax_float64(x), p.layernorm_float64(x)))
    record = dict(seed=seed, stress_only=edge, rows=ROWS)
    with tempfile.TemporaryDirectory() as tmp:
        w = Path(tmp)
        x.astype("<f8").tofile(w / "input")
        np.concatenate(run.coefficients()).astype("<f8").tofile(w / "coefs")
        record.update(input_sha256=sha(w / "input"), coefs_sha256=sha(w / "coefs"))
        if seed == SEEDS[0]:
            if record["input_sha256"] != "d6e21ae6162d0d3efb5e3ac46c9fd566171753f66477df3a1508d8c892014034":
                raise ValueError("Primary input differs from Phase 2")
            archive = ROOT / "reference.f64"
            if archive.is_file():
                if sha(archive) != "99be00010ab55c63067bb886f26493c1dfa415dbfed858b616b81c39c452846b":
                    raise ValueError("Phase 2 reference checksum mismatch")
                saved = np.fromfile(archive, dtype="<f8").reshape(2, 4, ROWS).transpose(0, 2, 1)
                np.testing.assert_allclose(ref, saved, atol=3e-14, rtol=0)
                record["archive_verified"] = True
        output = subprocess.check_output([str(args.exe.resolve()), str(ROWS), tmp,
                                          str(args.cubin), str(args.runs)], text=True)
        raw = record["benchmark"] = json.loads(output)
        record["median_ms"] = {k: medians(raw[k + "_ms"]) for k in ("cpu", "gpu")}
        for name, expected in zip(OPS, ref):
            path = w / name
            if path.stat().st_size != expected.nbytes:
                raise ValueError(f"Incorrect byte count for {name}")
            y = np.fromfile(path, dtype="<f8").reshape(ROWS, 4)
            record[name] = dict(**p.metrics(y, expected), sha256=sha(path))
            if name == "softmax":
                record["row_sum_max"] = float(np.max(np.abs(y.sum(axis=1) - 1)))
    errors = [record[k]["max_abs"] for k in OPS] + [record["row_sum_max"]]
    record["passed"] = max(errors) <= LIMIT
    print(seed, brief(record["median_ms"]), "max_errors", *(f"{v:.4g}" for v in errors),
          "PASS" if record["passed"] else "FAIL", flush=True)
    return record


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("exe", type=Path)
    ap.add_argument("cubin", type=Path)
    ap.add_argument("--runs", type=int, default=7)
    ap.add_argument("--cases", choices=(1, 2, 3), type=int, default=3)
    ap.add_argument("--out", default=Path("results.json"), type=Path)
    args = ap.parse_args()
    if args.runs < 1:
        ap.error("--runs must be positive")
    if args.out.exists():
        ap.error("Choose a new --out filename")
    results = dict(numpy=np.__version__, exe_sha256=sha(args.exe),
                   cubin_sha256=sha(args.cubin) if args.cubin.is_file() else None,
                   threads=os.getenv("OMP_NUM_THREADS"), max_abs_limit=LIMIT,
                   timing_columns=OPS, requested_pairs=args.runs)
    cases = results["cases"] = [one(args, seed) for seed in SEEDS[:args.cases]]
    summary = results["median_ms"] = {}
    for k in ("cpu", "gpu"):
        pairs = [row for c in cases if not c["stress_only"] for row in c["benchmark"][k + "_ms"]]
        summary[k] = medians(pairs)
    results["passed"] = all(c["passed"] for c in cases)
    if summary["cpu"] and summary["gpu"]:
        results["cpu_over_gpu"] = summary["cpu"]["pair"] / summary["gpu"]["pair"]
    with args.out.open("x") as sink:
        json.dump(results, sink, indent=2, allow_nan=False)
    print("Median", brief(summary), "CPU/GPU", round(results.get("cpu_over_gpu", 0), 3)
          if "cpu_over_gpu" in results else "n/a", "accuracy", results["passed"])
    if not results["passed"]:
        raise SystemExit("Accuracy limit exceeded")


if __name__ == "__main__":
    main()
