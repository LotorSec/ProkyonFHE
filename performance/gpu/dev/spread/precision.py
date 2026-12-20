"""Measure the original ProkyonFHE four-feature CKKS circuit across bounded input groups."""

import argparse
import hashlib
import itertools
import json
import math
import os
import resource
from importlib.metadata import version
from pathlib import Path
from time import perf_counter
from statistics import median

import numpy as np


ROWS = 1024
EPSILON = 1e-5
TOLERANCE = 1e-6
SEED = 20261220
NAMES = ("unrestricted_order", "variance_near_floor", "high_contrast", "permuted_examples")


def make_fixture(seed=SEED, rows=ROWS):
    """Give every group equal weight. Each row holds four logits in [-1, 1]."""
    rng = np.random.default_rng(seed)
    if rows < len(NAMES) or rows % len(NAMES):
        raise ValueError("Each input group must have equal size")
    size = rows // len(NAMES)
    uniform = []
    while len(uniform) < size:
        block = rng.uniform(-1, 1, (size, 4))
        uniform.extend(block[block.var(axis=1) >= 0.25])
    uniform = np.asarray(uniform[:size])
    signs = np.array([-1.0, -1.0, 1.0, 1.0])
    center = rng.uniform(-0.4, 0.4, (size, 1))
    amplitude = rng.uniform(0.5001, 0.51, (size, 1))
    floor = rng.permuted(center + signs * amplitude, axis=1)
    floor[0] = 0.5 * signs
    high = rng.permuted(signs * rng.uniform(0.85, 1.0, (size, 4)), axis=1)
    high[0] = signs
    # Include rank ties and single extreme features in all feature positions.
    motifs = ((-1, 1, 0, 0), (-1, 1, 1, 1), (-1, -1, -1, 1), (-1, -0.5, 0.25, 0.75))
    examples = [p for motif in motifs for p in sorted(set(itertools.permutations(motif)))]
    fixed = np.array([examples[i % len(examples)] for i in range(size)])
    return np.vstack((uniform, floor, high, fixed))


def validate_domain(x):
    if x.ndim != 2 or x.shape[1] != 4 or not np.isfinite(x).all():
        raise ValueError("Expected finite rows of four logits")
    if np.any(np.abs(x) > 1):
        raise ValueError("A logit is outside the exponential approximation interval")
    var = x.var(axis=1)
    if np.any(var < 0.25) or np.any(var + EPSILON > 1.01):
        raise ValueError("A row is outside the tested LayerNorm variance interval")


def metrics(actual, expected):
    error = actual - expected
    if not np.isfinite(error).all():
        raise ValueError("An output is nonfinite")
    return {
        "max_abs": float(np.max(np.abs(error))),
        "mean_abs": float(np.mean(np.abs(error))),
        "rmse": float(np.sqrt(np.mean(np.square(error)))),
    }


def check_fixture(x):
    validate_domain(x)
    if x.shape[0] not in (ROWS, 4096, 32768):
        raise ValueError("Unexpected fixture shape")
    for excluded in (np.zeros((1, 4)), np.array([[0.2, 0.2, 0.21, 0.21]])):
        try:
            validate_domain(excluded)
        except ValueError:
            continue
        raise ValueError("Low-variance row was admitted")


def softmax_float64(x):
    exp = np.exp(x - x.max(axis=1, keepdims=True))
    return exp / exp.sum(axis=1, keepdims=True)


def layernorm_float64(x):
    centered = x - x.mean(axis=1, keepdims=True)
    return centered / np.sqrt((centered * centered).mean(axis=1, keepdims=True) + EPSILON)


def measure_float64(x, func, expected):
    # Per-call median of 11 timed blocks. All arrays are computed eagerly in NumPy.
    times = []
    for _ in range(11):
        start = perf_counter()
        for _ in range(13):
            result = func(x)
        times.append((perf_counter() - start) / 13)
        np.testing.assert_allclose(result, expected, atol=1e-13, rtol=1e-13)
    return {"calls_per_block": 13, "seconds_per_call_by_block": times, "median_s": median(times)}


def run(x, compare_cost=False):
    import openfhe as f

    # Same profile, polynomials, polynomial degrees and evaluation order as nonlinear.py.
    check_fixture(x)
    start = perf_counter()
    p = f.CCParamsCKKSRNS()
    p.SetSecurityLevel(f.SecurityLevel.HEStd_128_classic)
    p.SetMultiplicativeDepth(15)
    p.SetFirstModSize(60)
    p.SetScalingModSize(50)
    p.SetScalingTechnique(f.ScalingTechnique.FLEXIBLEAUTO)
    row_count = len(x)
    p.SetBatchSize(row_count)
    context = f.GenCryptoContext(p)
    for module in ("PKE", "KEYSWITCH", "LEVELEDSHE", "ADVANCEDSHE"):
        context.Enable(getattr(f.PKESchemeFeature, module))
    pair = context.KeyGen()
    context.EvalMultKeyGen(pair.secretKey)
    setup_end = perf_counter()
    cols = [context.Encrypt(pair.publicKey, context.MakeCKKSPackedPlaintext(col.tolist()))
            for col in x.T]
    encrypted = perf_counter()

    def add_four(v):
        return context.EvalAdd(context.EvalAdd(v[0], v[1]), context.EvalAdd(v[2], v[3]))

    exp = [context.EvalChebyshevFunction(math.exp, y, -1.0, 1.0, 9) for y in cols]
    recip = context.EvalChebyshevFunction(lambda u: 1.0 / u, add_four(exp), 1.45, 10.9, 23)
    soft = [context.EvalMult(e, recip) for e in exp]
    soft_end = perf_counter()
    avg = context.EvalMult(add_four(cols), 0.25)
    dev = [context.EvalSub(y, avg) for y in cols]
    var = context.EvalAdd(context.EvalMult(add_four([context.EvalSquare(y) for y in dev]), 0.25), EPSILON)
    inv = context.EvalChebyshevFunction(lambda u: 1.0 / math.sqrt(u), var, 0.25, 1.01, 16)
    norm = [context.EvalMult(d, inv) for d in dev]
    norm_end = perf_counter()

    def decrypt(columns):
        result = []
        for col in columns:
            plain = context.Decrypt(pair.secretKey, col)
            plain.SetLength(row_count)
            result.append(plain.GetRealPackedValue())
        out = np.array(result).T
        if out.shape != x.shape:
            raise ValueError("Decoded dimensions differ")
        return out

    soft_out = decrypt(soft)
    soft_decoded = perf_counter()
    norm_out = decrypt(norm)
    decoded = perf_counter()
    reference_exp = np.exp(x - x.max(axis=1, keepdims=True))
    soft_ref = reference_exp / reference_exp.sum(axis=1, keepdims=True)
    norm_ref = (x - x.mean(axis=1, keepdims=True)) / np.sqrt(x.var(axis=1, keepdims=True) + EPSILON)
    groups = {}
    for name, rows in zip(NAMES, np.split(np.arange(row_count), len(NAMES))):
        v = x[rows].var(axis=1)
        groups[name] = {"rows": len(rows), "unique_rows": len(np.unique(x[rows], axis=0)),
                        "variance_min": float(v.min()), "variance_max": float(v.max()),
                        "softmax": metrics(soft_out[rows], soft_ref[rows]),
                        "layernorm": metrics(norm_out[rows], norm_ref[rows])}
    report = {
        "profile": "OpenFHE CKKS HEStd_128_classic, FLEXIBLEAUTO, depth 15, first 60 bits, scaling 50 bits",
        "openfhe_version": version("openfhe"),
        "numpy_version": np.__version__, "omp_num_threads": os.environ.get("OMP_NUM_THREADS"),
        "ring": context.GetRingDimension(), "batch_rows": row_count, "features_per_row": 4,
        "epsilon": EPSILON, "affine_layernorm": False, "fixture_seed": SEED,
        "fixture_sha256": hashlib.sha256(x.astype("<f8").tobytes()).hexdigest(),
        "rows_outside_prior_first_two_column_bands": int(
            np.count_nonzero(~((x[:, 0] <= -0.75) & (x[:, 1] >= 0.75)))),
        "unique_rows": len(np.unique(x, axis=0)),
        "domain": "Each logit in [-1, 1], four features, population variance >= 0.25. Two synthetic low-variance rows rejected before encryption.",
        "softmax": metrics(soft_out, soft_ref), "layernorm": metrics(norm_out, norm_ref),
        "max_softmax_sum_error": float(np.max(np.abs(soft_out.sum(axis=1) - 1))),
        "groups": groups, "setup_s": setup_end - start, "encrypt_s": encrypted - setup_end,
        "softmax_s": soft_end - encrypted, "layernorm_s": norm_end - soft_end,
        "decode_s": decoded - norm_end, "softmax_decode_s": soft_decoded - norm_end,
        "layernorm_decode_s": decoded - soft_decoded,
        "paired_workload_e2e_s": decoded - start,
        "paired_workload_e2e_scope": "Wall-clock from fresh context and key generation through encryption, both encrypted operations and both decryptions. Plaintext oracle comparison follows.",
        "peak_process_rss_kib": resource.getrusage(resource.RUSAGE_SELF).ru_maxrss,
        "test_absolute_tolerance": TOLERANCE,
    }
    report["passed"] = max(report["softmax"]["max_abs"], report["layernorm"]["max_abs"],
                           report["max_softmax_sum_error"]) <= TOLERANCE
    if compare_cost:
        costs = {
            "scope": "Compute only, four input columns and four result columns; excludes setup, encryption and decryption.",
            "float64_softmax": measure_float64(x, softmax_float64, soft_ref),
            "float64_layernorm": measure_float64(x, layernorm_float64, norm_ref),
        }
        affine_expected = x * 0.5 - 0.125
        affine_times = []
        max_affine_error = 0.0
        for iteration in range(6):
            start_affine = perf_counter()
            aff = [context.EvalAdd(context.EvalMult(col, 0.5), -0.125) for col in cols]
            elapsed = perf_counter() - start_affine
            max_affine_error = max(max_affine_error, metrics(decrypt(aff), affine_expected)["max_abs"])
            del aff
            if iteration:
                affine_times.append(elapsed)
        costs["encrypted_affine"] = {"formula": "0.5*x - 0.125 per encrypted input feature",
                                     "eval_s_after_warmup": affine_times,
                                     "median_s": median(affine_times), "max_abs_error": max_affine_error}
        for name in ("softmax", "layernorm"):
            elapsed = report[name + "_s"]
            costs[name + "_over_matching_float64"] = elapsed / costs["float64_" + name]["median_s"]
            costs[name + "_over_encrypted_affine"] = elapsed / costs["encrypted_affine"]["median_s"]
        report["matched_compute_costs"] = costs
        report["passed"] = report["passed"] and max_affine_error <= TOLERANCE
        report["peak_process_rss_kib"] = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("result", type=Path)
    parser.add_argument("--rows", choices=(1024, 4096, 32768), default=ROWS, type=int)
    parser.add_argument("--compare-cost", action="store_true")
    args = parser.parse_args()
    x = make_fixture(rows=args.rows)
    result = run(x, compare_cost=args.compare_cost)
    with args.result.open("x") as output:
        json.dump(result, output, indent=2, allow_nan=False)
        output.write("\n")
    print(json.dumps({k: result[k] for k in ("passed", "softmax", "layernorm")}, indent=2))
    raise SystemExit(0 if result["passed"] else 1)
