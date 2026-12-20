"""Offline driver tests with synthetic timings. No hardware measurements."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import numpy as np
import pair_gpu as driver

HERE = Path(__file__).resolve().parent
SOURCE = Path(os.getenv("A100_SOURCE", HERE if (HERE/"measure.py").exists() else
                        HERE.parent.parent/"ProkyonFHE/ports/a100")).resolve()
sys.path.insert(0, str(SOURCE))
import measure as m


def mock_launch(cmd, *, cwd, env=None, input=None):
    if len(cmd) == 1:
        x = np.frombuffer(input, "<f8").reshape(4, -1).T
        gold = np.stack([m.p.softmax_float64(x), m.p.layernorm_float64(x)])
        return b"10 20 30\n" * 11 + gold.transpose(0, 2, 1).tobytes()
    exe, n, tmp, cubin, cycles = cmd
    x = np.fromfile(tmp/"input", "<f8").reshape(int(n), 4)
    y = m.p.softmax_float64(x)
    if exe.name == "bad":
        y[0, 0] += 1e-4
    y.tofile(tmp/"softmax")
    m.p.layernorm_float64(x).tofile(tmp/"layernorm")
    timed = bool(env.get("VR_MATCHED"))
    raw = dict(arch=80, device="MOCK ONLY", switches=60, threads=8,
               words_per_pair=driver.WORDS, words_compared=driver.WORDS*(29 if timed else 7))
    if timed:
        raw["matched_ms"] = [[12., 9., 8. if cubin.name == "base.cubin" else 6.]] * 36
    return json.dumps(raw).encode()


class Checks(unittest.TestCase):
    def run_pair(self, root, mode, candidate="next", cubin="next.cubin"):
        for name in ("base", "next", "bad", "base.cubin", "next.cubin", "plain"):
            (root/name).write_text(name)
        for name in ("study.py", "holdout.py", "measure.py", "spread"):
            (root/name).symlink_to(SOURCE/name)
        argv = ["pair_gpu.py", str(root), str(root), "--base-bench", "base",
                "--candidate-bench", candidate, "--base-cubin", "base.cubin",
                "--candidate-cubin", cubin, "--mode", mode, "--out", str(root/"summary")]
        with patch.object(sys, "argv", argv), patch.object(driver.subprocess, "check_output",
                    mock_launch), contextlib.redirect_stdout(io.StringIO()):
            driver.main()

    def test_modes(self):
        for mode, n, seeds in (("smoke", 3, 2), ("confirm", 55, 16)):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as d:
                w = Path(d)
                self.run_pair(w, mode)
                summary = json.loads((w/"summary").read_text())["summary"]
                self.assertEqual(summary["resident_ms"]["candidate"]["p95"], 6.)
                self.assertEqual(summary["resident_ms"]["base"]["n"], 36*seeds)
                self.assertEqual(summary["faster_inputs"], seeds)
                self.assertEqual(summary["cases"], n)
                self.assertEqual(summary["median_time_saved_pct"], 25.)
                self.assertEqual(summary["slowdown"]["candidate"]["median"], 200.)
                rows = [json.loads(v) for v in (w/"summary.ndjson").read_text().splitlines()]
                self.assertEqual([v["order"][0] for v in rows], ["base", "candidate"]*(n//2)+["base"])

    def test_refuse_wrong_result(self):
        with tempfile.TemporaryDirectory() as d, self.assertRaisesRegex(ValueError, "Accuracy"):
            self.run_pair(Path(d), "smoke", "bad")

    def test_refuse_duplicate(self):
        with tempfile.TemporaryDirectory() as d, self.assertRaisesRegex(ValueError, "Identical"):
            self.run_pair(Path(d), "smoke", "base", "base.cubin")


if __name__ == "__main__":
    unittest.main()
