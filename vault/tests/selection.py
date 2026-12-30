"""Local synthetic selector checks. Never pass fault controls to the installed app."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

OWNER, FIXTURE = map(Path, sys.argv[1:])
del sys.argv[1:]
SMALL = [[7, 42, 1], [10, 99, 0], [65535, 0, 1], [15, 0, 0]]


class Selection(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.file = Path(folder.name) / "synthetic-private.prokyon"

    def execute(self, rows, protect=True, *, binary=OWNER, option=None, ok=True, extra=None):
        self.file.write_text(json.dumps({"selections": rows}))
        request = {"path": str(self.file), "ninefold": protect, **(extra or {})}
        command = [binary, "--pipe"] + ([option] if option else [])
        process = subprocess.run(command, input=json.dumps(request).encode(), capture_output=True,
                                 timeout=30, env=dict(os.environ, NINEFOLD_SIM_OFFLINE="5",
                                                     PROKYON_OWNER_ONLY="1"))
        self.assertNotIn(str(self.file).encode(), process.stderr + process.stdout)
        self.assertNotIn(b"65535", process.stderr)
        result = json.loads(process.stdout)
        if not ok:
            self.assertNotEqual(process.returncode, 0)
            self.assertEqual(set(result), {"error"})
            return result["error"], process.stderr.splitlines()
        self.assertEqual(process.returncode, 0, result.get("error"))
        self.assertIs(result["verified"], True)
        self.assertEqual(result["backend"], "bgv-cpu")
        self.assertIs(result["ninefold"], protect)
        self.assertEqual(result["requestBytes"], 221376)
        self.assertEqual(result["batches"], (len(rows) + 4095) // 4096)
        self.assertEqual(result["values"], [a if f else b for a, b, f in rows])
        self.assertEqual(b"restored" in process.stderr.splitlines(), protect)
        self.assertEqual(result["timingNs"]["storage"] > 0, protect)
        return result

    def test_restricted_cpu_sets(self):
        original = os.sched_getaffinity(0)
        try:
            for n in range(1, min(2, len(original)) + 1):
                with self.subTest(available=n):
                    os.sched_setaffinity(0, sorted(original)[:n])
                    self.execute(SMALL)
                    self.execute(SMALL, protect=False)
        finally:
            os.sched_setaffinity(0, original)

    def test_modes_and_boundary(self):
        for protect in (False, True, True, False):
            for n in (1, 4096, 4097, 32768):
                result = self.execute((SMALL * 8192)[:n], protect)
                self.assertEqual(result["stores"], 9 if protect else 0)

    def test_bounded_local_request(self):
        sample = Path(__file__).resolve().parents[1] / "examples/selection.prokyon"
        self.file.write_bytes(sample.read_bytes())
        request = json.dumps({"path": str(self.file), "ninefold": True}).encode()
        for size in (16384, 16385):
            result = subprocess.run([OWNER, "--pipe"], input=request.ljust(size),
                                    capture_output=True, timeout=30)
            reply = json.loads(result.stdout)
            if size == 16384:
                self.assertEqual(result.returncode, 0)
                self.assertEqual(result.stderr.splitlines(), [b"read", b"encrypt-select", b"protect",
                                                              b"restored", b"local", b"verify"])
                self.assertEqual(set(reply), {"verified", "backend", "ninefold", "stores", "batches",
                                              "requestBytes", "values", "timingNs"})
                self.assertIs(reply["verified"], True)
                self.assertEqual(reply["values"], [7, 99, 65535, 0])
            else:
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stderr.splitlines(), [b"read"])
                self.assertEqual(reply, {"error": "selection-input"})

    def test_no_partial_or_fallback(self):
        rows = SMALL * 1024 + [[511, 32768, 0]]
        for count in range(5):
            result = self.execute(rows, binary=FIXTURE, option=str(count))
            self.assertEqual(result["stores"], 9-count)
        self.assertEqual(self.execute(rows, binary=FIXTURE, option="scattered")["stores"], 5)
        error, phases = self.execute(rows, binary=FIXTURE, option="5", ok=False)
        self.assertEqual(error, "recovery")
        self.assertNotIn(b"local", phases)
        self.assertNotIn(b"restored", phases)
        for fault in ("late", "damage", "reply"):
            error, phases = self.execute(rows, binary=FIXTURE, option=fault, ok=False)
            self.assertEqual(error, "selection" if fault == "reply" else "recovery")
            self.assertIn(b"verify", phases)
            self.execute(SMALL)
        self.execute(SMALL, option="4", ok=False)
        self.execute(SMALL, extra={"missing": 2}, ok=False)
        self.execute(SMALL, extra={"gpu": True}, ok=False)
        self.execute(SMALL, extra={"host": "invalid"}, ok=False)

    def test_invalid_job(self):
        for rows in ([], [[1, 2]], [[True, 0, 1]], [[0, -1, 1]], [[0, 65536, 1]],
                     [[0, 1, 2]], [[0, 1, 0.5]], [[0, 1, "1"]], SMALL*8192 + [[0, 0, 1]]):
            error, phases = self.execute(rows, ok=False)
            self.assertEqual(error, "selection-input")
            self.assertNotIn(b"local", phases)
        self.execute(SMALL, protect=0, ok=False)
        self.execute(SMALL, protect=False)


if __name__ == "__main__":
    unittest.main(verbosity=2)
