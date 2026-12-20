"""Exercise only the B300 report wrapper using synthetic parser fixtures.

No device code is run. No timing or precision values here are measurements.
"""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1] / "prokyonfhe" / "refresh"


@unittest.skipUnless(shutil.which("bash") and shutil.which("sha256sum"), "requires Linux shell tools")
class TestRefreshWrapper(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name)
        shutil.copy(SOURCE / "audit6.py", self.work)
        # Supply an already-completed trial. Bypass the device launcher only.
        (self.work / "scoreB.py").write_text("# offline test stub\n")
        digest = hashlib.sha256((self.work / "scoreB.py").read_bytes()).hexdigest()
        (self.work / "build.sha256").write_text(f"{digest}  scoreB.py\n")

    def run_wrapper(self):
        return subprocess.run(["bash", str(SOURCE / "run.sh"), str(self.work), "smoke"],
                              capture_output=True, text=True)

    def test_successful_report(self):
        lines = [
            "C5 bootparam_35_stc_first.json 32768 3 3 19 1 0 5 1",
            "DOMAIN5 complex", "PROFILE6 full_complex computed_box direct_unit_circle",
            "VR8_ENC 1", "VR8_RANGE 0 8",
        ]
        lines += ["ICRT5 verified slots=32768 primes=24 byte_equal=1"] * 30
        lines += ["EXACT11 SpecialFFT 32768"] * 30 + ["EXACT11 SpecialIFFT 32768"] * 8
        rows = []
        for kind in (0, 1):
            lines.extend([f"P6 0 {kind} 0.0001 0.00001", f"W5 0 {kind} 1 2 50 100 0.0001"])
            lines.extend(f"D5 0 {kind} 1 {o} 1 1 1 4" for o in range(3))
            row = [0, kind, 1, 10, 3, 19, 18, 17, 0.0001, 0.0001, 0.0001, 0]
            lines.append("R5 " + " ".join(map(str, row)))
            rows.append(row)
        lines.extend(f"G6 {i} 1 0.0001 0.00001" for i in range(3))
        lines.extend(["END5", "[ PASSED ] 1 test."])
        raw = "\n".join(lines).encode()
        (self.work / "smoke_00_combined.log").write_bytes(raw)
        record = dict(preset="bootparam_35_stc_first.json", slots=32768, level_in=3, level_min=3,
                      level_out=19, n=1, offset=0, warm=5, mode=1, rows=rows)
        config = dict(tag="smoke", preset="35_stc_first", slots=32768, warm=5, mode=1, complex=1,
                      arms={"combined": {}}, reference="combined", count=1, rounds=1, offset=0, input=-1)
        job = dict(round=0, arm="combined", rc=0, ok=True, record=record,
                   sha256=hashlib.sha256(raw).hexdigest())
        fixture = dict(commit="ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a", config=config, jobs=[job],
                       driver_hash="1"*64, preset_hash="2"*64, lib_hashes={"combined": "3"*64})
        (self.work / "smoke.json").write_text(json.dumps(fixture))
        result = self.run_wrapper()
        self.assertEqual(result.returncode, 0, result.stderr)
        audit = json.loads((self.work / "smoke-audit.json").read_text())
        self.assertEqual(audit["primary_refreshes"], 2)
        self.assertTrue((self.work / "smoke-tables" / "summary.csv").exists())
        self.assertTrue((self.work / "smoke.passed").exists())

    def test_failed_report_does_not_leave_invalid_json(self):
        (self.work / "smoke.json").write_text("{}")
        result = self.run_wrapper()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no trial groups", result.stderr)
        self.assertFalse((self.work / "smoke-audit.json").exists())
        self.assertFalse((self.work / "smoke.passed").exists())
