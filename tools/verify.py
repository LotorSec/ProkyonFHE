"""Recompute the alpha results from saved observations. Python 3.10+, no download."""
import argparse
import csv
import hashlib
import json
import math
from collections import Counter, defaultdict
from pathlib import Path
from statistics import median, quantiles

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "results"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def load(file):
    with (DATA / file).open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream))


def keyed(rows, *fields):
    groups = defaultdict(list)
    for row in rows:
        groups[tuple(row[f] for f in fields)].append(row)
    return groups


def check_errors(rows):
    for r in rows:
        for f in ("sm_err", "ln_err", "sum_err"):
            require(0 <= float(r[f]) < 1e-6, "activation error outside contract")


def refresh(rows, stress=False):
    kinds = ("computed_box", "direct_unit_circle")
    arms = ("combined",) if stress else ("combo", "combined")
    blocks, count = (3, 128) if stress else (4, 64)
    groups = keyed(rows, "arm", "kind", "block")
    require(len(groups) == blocks * len(arms) * 2, "unexpected GPU groups")
    seen = set()
    for b in range(blocks):
        expected = None
        for arm in arms:
            for domain in kinds:
                batch = groups[arm, domain, str(b)]
                indices = {row["index"] for row in batch}
                require(len(batch) == len(indices) == count, "missing or duplicate GPU calls")
                if expected is None:
                    expected = indices
                require(expected == indices, "unmatched input indices")
                for row in batch:
                    require(0 <= float(row["all3_max_error"]) < 0.001, "GPU error gate")
                    times = [float(row[k]) for k in ("refresh_us", "final_us", "all3_us")]
                    require(0 < times[0] <= times[1] <= times[2] < math.inf, "GPU clock order")
        require(seen.isdisjoint(expected), "reused indices across process blocks")
        seen.update(expected)
    result = {}
    for (arm, domain), block in sorted(keyed(rows, "arm", "kind").items()):
        elapsed = [float(r["refresh_us"]) for r in block]
        result[arm + "/" + domain] = dict(
            calls=len(block), refresh_ms=median(elapsed) / 1000,
            p95_ms=quantiles(elapsed, n=100, method="inclusive")[94] / 1000,
            maximum_ms=max(elapsed) / 1000,
            checked_ms=median(float(r["all3_us"]) for r in block) / 1000,
            peak_error=max(float(r["all3_max_error"]) for r in block))
    return result


def selector(rows):
    arms = ("packed_decode_reads", "packed_owner", "clear_timed")
    groups = keyed(rows, "pair", "version")
    require(len(groups) == len(rows) == 36, "selector round count")
    rates, latency = {}, {}
    for arm in arms:
        series = [groups[str(i), arm][0] for i in range(12)]
        require(all(int(r["outputs"]) == 3 * 2800 * 4096 for r in series), "selection count")
        rates[arm] = [float(r["warm_wall"]) / 1e6 for r in series]
        latency[arm] = [float(r["latency_us"]) for r in series]
        require(all(0 < v < math.inf for v in rates[arm] + latency[arm]), "selector timing")
    before, after, plain = arms
    # Match the archived selector protocol, which used the nearest rank.
    q25 = sorted(latency[plain])[math.ceil(0.25 * len(latency[plain])) - 1]
    return dict(previous_m_per_s=median(rates[before]), current_m_per_s=median(rates[after]),
                min_m_per_s=min(rates[after]), faster_pairs=sum(a < b for a, b in zip(rates[before], rates[after])),
                checked_outputs=12 * 3 * 2800 * 4096,
                conservative_slowdown=median(latency[after]) / q25)


def plaintext(rows):
    groups = keyed(rows, "seed", "block")
    by_seed = defaultdict(list)
    for (seed, block), samples in groups.items():
        require(0 <= int(block) < 6 and len(samples) == 32 and
                {int(r["rep"]) for r in samples} == set(range(32)), "plaintext sample set")
        ns = [int(r["softmax_ns"]) + int(r["layernorm_ns"]) for r in samples]
        require(min(ns) > 0, "nonpositive plaintext timing")
        by_seed[seed].append(median(ns) / 1000)
    require(len(by_seed) == 36 and all(len(x) == 6 for x in by_seed.values()), "plaintext groups")
    return {s: median(v) for s, v in by_seed.items()}


def nonlinear(rows, clear):
    check_errors(rows)
    order = {"initial": 741221, "holdout": 852351, "replica": 970403}
    groups = keyed(rows, "study", "seed", "version")
    require(len(rows) == 576 and len(groups) == 72, "nonlinear inputs")
    pairs = defaultdict(list)
    for group, first in order.items():
        for seed in map(str, range(first, first + 12)):
            times = []
            for arm in ("fine", "candidate"):
                samples = groups[group, seed, arm]
                require(len(samples) == 8 and {int(r["seq"]) for r in samples} == set(range(3,11)),
                        "nonlinear warmup or missing request")
                require(Counter(r["packed"] for r in samples) == {"0": 4, "2": 4}, "wire format")
                for r in samples:
                    sm, ln, both, cycle, checked = map(float, (r["soft_ms"], r["norm_ms"],
                                                           r["both_ms"], r["cycle_ms"], r["checked_ms"]))
                    require(min(sm, ln) > 0 and math.isclose(sm + ln, both, abs_tol=1e-6)
                            and both <= cycle <= checked < math.inf, "nonlinear clocks")
                times.append(median(float(r["both_ms"]) for r in samples if r["packed"] == "2"))
            pairs["replica" if group == "replica" else "primary"].append((*times, clear[seed]))
    out = {}
    for name, measurements in pairs.items():
        x, y, p = zip(*measurements)
        out[name] = dict(seeds=len(p), original_ms=median(x), optimized_ms=median(y),
                         reduction_pct=100*(1-median(y)/median(x)), plaintext_us=median(p),
                         slowdown=median(1000*a/b for a,b in zip(y,p)),
                         wins=sum(a > b for a,b in zip(x,y)))
    return out


def validation(rows):
    check_errors(rows)
    groups = keyed(rows, "study", "launch")
    require(len(groups) == 135, "unexpected activation checks")
    for study, launches, size in (("fixtures", 55, 4), ("fresh_keys", 64, 4), ("boundary", 16, 6)):
        for i in range(launches):
            r = groups[study, str(i)]
            require(len(r) == size and {int(v["seq"]) for v in r} == set(range(1, size + 1)), "validation set")
    return dict(calls=len(rows), scalar_comparisons=len(rows)*32768*4*2,
                max_error=max(float(r[k]) for r in rows for k in ("sm_err", "ln_err", "sum_err")))


def calculate():
    return dict(refresh=refresh(load("refresh-final.csv")), stress=refresh(load("refresh-stress.csv"), True),
                selector=selector(load("selector.csv")), validation=validation(load("validation.csv")),
                nonlinear=nonlinear(load("nonlinear.csv"), plaintext(load("plaintext.csv"))))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--json", action="store_true", help="print recomputed values for inspection")
    args = cli.parse_args()
    if args.json:
        print(json.dumps(calculate(), indent=2, sort_keys=True))
        return
    for line in (DATA/"SHA256SUMS").read_text().splitlines():
        checksum, filename = line.split("  ", 1)
        file = (DATA / filename).resolve()
        require(file.is_relative_to(DATA) and hashlib.sha256(file.read_bytes()).hexdigest() == checksum,
                "evidence changed: " + filename)
    report = calculate()
    expected = json.loads((DATA / "summary.json").read_text())
    def compare(x, y, path):
        if isinstance(y, dict):
            require(x.keys() == y.keys(), "summary fields: " + path)
            for k in y:
                compare(x[k], y[k], path + "/" + k)
        else:
            require(math.isclose(x, y, rel_tol=1e-12, abs_tol=1e-15), "result mismatch: " + path)
    compare(report, expected, "results")
    for k, r in report["refresh"].items():
        print(f"{k:30} {r['refresh_ms']:.3f} ms refresh   {r['checked_ms']:.2f} ms checked")
    print(f"Selection: {report['selector']['current_m_per_s']:.3f} million outputs/s")
    for k, r in report["nonlinear"].items():
        print(f"Nonlinear {k}: {r['original_ms']:.3f} -> {r['optimized_ms']:.3f} ms, {r['wins']}/{r['seeds']} wins")
    print("PASS. Saved observations match the report. No new hardware timings were collected.")


if __name__ == "__main__":
    main()
