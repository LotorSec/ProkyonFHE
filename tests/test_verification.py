"""Offline checks on the public alpha installation records, without hardware access."""
import hashlib
import json
import math
from pathlib import Path
from statistics import median
import unittest

DATA = Path(__file__).resolve().parents[1] / "results" / "verification"


def load(name):
    return json.loads((DATA / (name + ".json")).read_text(encoding="utf-8"))


class VerificationTests(unittest.TestCase):
    def test_saved_files(self):
        manifest = (DATA / "SHA256SUMS").read_text(encoding="ascii").splitlines()
        actual = {hashlib.sha256(f.read_bytes()).hexdigest() + "  " + f.name
                  for f in DATA.glob("*.json")}
        self.assertEqual(len(manifest), 8)
        self.assertEqual(set(manifest), actual)

    def test_cpu_activations(self):
        rows = load("cpu-inputs")
        self.assertEqual(len(rows), 24)
        self.assertEqual(len({r["seed"] for r in rows}), 24)
        for r in rows:
            for tag in ("fine", "candidate"):
                for field in ("sm_err", "ln_err", "sum_err"):
                    self.assertTrue(0 <= r[tag]["max_error"][field] < 1e-6)
        for wire, scores in load("activations").items():
            for field in ("soft_ms", "norm_ms", "both_ms", "cycle_ms", "checked_ms"):
                old = [r["fine"][wire][field] for r in rows]
                new = [r["candidate"][wire][field] for r in rows]
                self.assertTrue(all(math.isfinite(t) and t > 0 for t in old + new))
                self.assertEqual(scores[field]["baseline"], median(old))
                self.assertEqual(scores[field]["optimized"], median(new))
                self.assertEqual(scores[field]["wins"], sum(b < a for a, b in zip(old, new)))
                self.assertAlmostEqual(scores[field]["reduction_pct"], 100 * (1 - median(new) / median(old)))
            ratios = [r["candidate"][wire]["both_ms"] * 1000 / r["clear"]["avx512"]["both_us"]
                      for r in rows]
            self.assertAlmostEqual(scores["candidate_vs_avx512"], median(ratios))

    def test_cpu_boundaries(self):
        samples = load("cpu-boundaries")
        cases = {"grid", "exact_floor", "near_floor", "uniform", "corners", "outlier"}
        self.assertEqual(len(samples), 24)
        self.assertEqual({(s["trial"], s["case"]) for s in samples},
                         {(trial, case) for trial in range(4) for case in cases})
        for s in samples:
            self.assertEqual(s["rows"], 32768)
            for field in ("softmax", "layernorm", "probability_sum"):
                self.assertTrue(0 <= s[field] < 1e-6)

    def test_selector_rates(self):
        for name in ("selector-isolated", "selector-during-compilation"):
            data = load(name)
            pairs = data["rounds"]
            self.assertEqual(len(pairs), 12)
            for arm in ("packed_owner", "packed_decode_reads"):
                rates = [p[arm]["warm_wall"] for p in pairs]
                summary = data["summary"][arm]
                self.assertTrue(all(p[arm]["outputs"] == 3 * 2800 * 4096 for p in pairs))
                self.assertEqual(summary["outputs"], 412876800)
                self.assertEqual(summary["median"]["warm_wall"], median(rates))
                self.assertEqual(summary["above_10M"], sum(v > 10_000_000 for v in rates))
            wins = sum(p["packed_owner"]["warm_wall"] > p["packed_decode_reads"]["warm_wall"]
                       for p in pairs)
            self.assertEqual(data["summary"]["synchronized_wins"], wins)

    def test_gpu_activations(self):
        for device in ("A100", "H200"):
            data = load(device)
            for key, n in (("study", 43), ("holdout", 12)):
                group = data[key]
                self.assertEqual((group["count"], group["passed"]), (n, n))
                self.assertTrue(0 <= group["worst"] < 1e-6)
            self.assertEqual(data["study"]["rows"] + data["holdout"]["rows"], 1770626)
        latency = load("A100")["latency_ms"]
        for key, ms in (("staged", 16.785), ("gathered", 10.549)):
            self.assertEqual(latency[key]["n"], 576)
            self.assertEqual(latency[key]["median"], ms)
        self.assertEqual(latency["fusions_won"], 575)

    def test_a100_service(self):
        data = load("A100")
        self.assertEqual(data["patched_modes"], ["gpu", "gpu", "cpu"])
        for key, n in (("scale", 54), ("compare", 30)):
            self.assertEqual((data[key]["count"], data[key]["passed"]), (n, n))
        self.assertEqual(len(data["compare"]["gpu_28"]), 5)
        self.assertEqual(round(median(data["compare"]["gpu_28"]) / 1e6, 3), 15.833)
        for key in ("endurance", "cpu_long"):
            trial = data[key]
            self.assertIs(trial["passed"], True)
            self.assertEqual(trial["selections"], 469762048)
            self.assertAlmostEqual(trial["slots_per_second"], trial["selections"] / trial["seconds"],
                                   delta=0.001)

    def test_h200_refresh(self):
        records = load("H200")
        for label, count, expected_ms in (
            ("smoke_00_swide", 4, 12.512), ("serialtest_00_swide", 32, 12.452),
            ("example_00_swide", 16, 28.141), ("checkreal_00_srwide", 8, 9.513)
        ):
            rec = records[label + ".log"]
            self.assertIs(rec["passed"], True)
            self.assertTrue(0 <= rec["worst"] < 0.001)
            self.assertEqual((rec["count"], len(rec["timings"])), (count, count))
            for domain in (0, 1):
                times = [us for kind, us in rec["timings"] if kind == domain]
                self.assertEqual(len(times), count // 2)
                self.assertTrue(all(0 < t and math.isfinite(t) for t in times))
                if domain == 0:
                    self.assertEqual(round(median(times) / 1000, 3), expected_ms)

    def test_b300_refresh(self):
        data = load("B300")
        for key, blocks, calls in (("original", 1, 2), ("smoke", 1, 2),
                                   ("full", 4, 64), ("stress", 3, 128)):
            run = data[key]
            arms = ["combo", "combined"] if key == "full" else ["combined"]
            count = len(arms) * blocks * calls * 2
            self.assertEqual(run["logs"], len(arms) * blocks)
            self.assertIs(run["passed"], True)
            self.assertEqual(run["count"], count)
            self.assertEqual(run["slots"], 3 * 32768 * count)
            groups = run["clocks_us"]
            self.assertCountEqual([(g["arm"], g["kind"]) for g in groups],
                                  [(arm, k) for arm in arms for k in ("computed_box", "direct_unit_circle")])
            self.assertEqual(run["worst"], max(g["all3_max_error"] for g in groups))
            for g in groups:
                self.assertTrue(0 <= g["all3_max_error"] < 0.001)
                self.assertEqual(g["n"], blocks * calls)
                self.assertEqual(len(g["block_medians_us"]), blocks)
                for clock in (g["refresh_us"], g["all3_us"]):
                    self.assertTrue(0 < clock["min_us"] <= clock["median_us"] <= clock["p95_us"]
                                    <= clock["p99_us"] <= clock["max_us"] < math.inf)
                self.assertLess(g["refresh_us"]["median_us"], g["all3_us"]["median_us"])
                if key == "full" and g["arm"] == "combined" and g["kind"] == "computed_box":
                    self.assertEqual(round(g["refresh_us"]["median_us"] / 1000, 3), 6.305)
