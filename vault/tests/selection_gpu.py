"""Exercise the real selector on a compatible NVIDIA GPU and with it hidden."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


OWNER = Path(sys.argv.pop(1)).resolve()
HIDDEN = dict(os.environ, CUDA_VISIBLE_DEVICES="")


class GpuSelection(unittest.TestCase):
    def test_device(self):
        data = json.loads(subprocess.check_output([OWNER, "--probe"], timeout=15))
        self.assertIn("CUDA", data["device"])
        self.assertRegex(data["profile"], r"^[a-f0-9]{64}$")
        probe = subprocess.run([OWNER, "--probe"], env=HIDDEN, capture_output=True, timeout=15)
        self.assertNotEqual(probe.returncode, 0)
        self.assertEqual(json.loads(probe.stdout), {"error": "selection"})

    def execute(self, n, option, backend, *, hidden=False, protected=True):
        rows = [[i, 65535-i, i % 2] for i in range(n)]
        with tempfile.TemporaryDirectory() as directory:
            job = Path(directory) / "example.prokyon"
            job.write_text(json.dumps({"selections": rows}))
            payload = json.dumps({"path": str(job), "ninefold": protected}).encode()
            run = subprocess.run([OWNER, "--pipe"] + ([option] if option else []),
                                 input=payload, capture_output=True, timeout=30,
                                 env=HIDDEN if hidden else None)
        data = json.loads(run.stdout)
        phases = run.stderr.splitlines()
        if not backend:
            self.assertNotEqual(run.returncode, 0)
            self.assertEqual(data, {"error": "selection"})
            self.assertNotIn(b"local", phases)
            return
        self.assertEqual(run.returncode, 0)
        self.assertIs(data["verified"], True)
        self.assertIs(data["ninefold"], True)
        self.assertEqual(data["backend"], backend)
        self.assertEqual(data["stores"], 9)
        self.assertEqual(data["batches"], (n+4095)//4096)
        self.assertEqual(data["values"], [a if flag else b for a, b, flag in rows])
        step = b"cuda-select" if backend == "bgv-cuda" else b"local"
        self.assertLess(phases.index(b"restored"), phases.index(step))
        self.assertLess(phases.index(step), phases.index(b"verify"))

    def test_modes(self):
        for n in (1, 4, 4095, 4096, 4097, 32768):
            with self.subTest(rows=n):
                self.execute(n, "", "bgv-cpu")
                self.execute(n, "--gpu", "bgv-cuda")
                self.execute(n, "--auto-gpu", "bgv-cuda" if n == 4096 else "bgv-cpu")

    def test_unavailable(self):
        for option in ("--gpu", "--auto-gpu"):
            self.execute(4096, option, None, hidden=True)
            self.execute(4096, option, None, protected=False)
            self.execute(4096, "", "bgv-cpu", hidden=True)


if __name__ == "__main__":
    unittest.main(verbosity=2)
