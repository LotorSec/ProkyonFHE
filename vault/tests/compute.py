"""Owner/worker checks. Synthetic local data only."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

owner = Path(sys.argv[1]).resolve()
worker = owner.with_name("prokyon-worker")
root = Path(__file__).resolve().parents[1]
sample = root / "examples/linear.prokyon"
device = ["--gpu"] if "--gpu" in sys.argv else []

def run(path, *flags, binary=owner, ok=True):
    p = subprocess.run([binary, *device, *flags, "--", path], capture_output=True, timeout=30)
    report = json.loads(p.stdout)
    if ok:
        assert p.returncode == 0 and report["verified"] and report["gpu"] == bool(device), p.stdout
        assert report["maxError"] < 1e-6
    else:
        assert p.returncode != 0 and list(report) == ["error"]
    return report

class ComputeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.folder = Path(directory.name)
        self.job = self.folder / "α private model ' 7.prokyon"

    def check_values(self, report, expected):
        self.assertEqual(len(report["values"]), len(expected))
        for actual, reference in zip(report["values"], expected):
            self.assertAlmostEqual(actual, reference, delta=1e-6)

    def test_example(self):
        report = run(sample)
        self.assertEqual(report["features"], 2)
        self.assertFalse(report["remote"])
        self.check_values(report, [33,17,33,117])

    def test_signed_fractions(self):
        data = json.dumps(dict(weights=[-1.5, 2.25], bias=-3, inputs=[[2,4],[-0.5,0],[100,-100]]))
        self.job.write_text(data)
        self.check_values(run(self.job), [3, -2.25, -378])
        self.assertEqual(self.job.read_text(), data)

    def test_zeros(self):
        self.job.write_text(json.dumps(dict(weights=[0], bias=0, inputs=[[0]])))
        self.check_values(run(self.job), [0])

    def test_maximum_size(self):
        self.job.write_text(json.dumps(dict(weights=[1]*8, bias=2, inputs=[list(range(8))]*8192)))
        self.check_values(run(self.job), [30]*8192)

    def test_bad_inputs(self):
        valid = dict(weights=[1], bias=2, inputs=[[3]])
        for changes in [dict(weights=[]), dict(inputs=[]), dict(inputs=[[]]), dict(extra=1),
                        dict(bias=101), dict(weights=[-101]), dict(inputs=[[101]]),
                        dict(bias=True), dict(inputs=[[None]]), dict(weights=["1"]),
                        dict(inputs=[[1]]*8193), dict(weights=[0]*9, inputs=[[0]*9]),
                        dict(inputs=[[float("nan")]])]:
            self.job.write_text(json.dumps(valid | changes))
            self.assertEqual(run(self.job, ok=False)["error"], "job")
        for data in (b"", b"{", b"[]", b" " * (2*1024*1024) + sample.read_bytes()):
            self.job.write_bytes(data)
            self.assertEqual(run(self.job, ok=False)["error"], "job")
        wrong = self.folder / "wrong.json"
        wrong.write_bytes(sample.read_bytes())
        self.assertEqual(run(wrong, ok=False)["error"], "job")
        link = self.folder / "link.prokyon"
        link.symlink_to(sample)
        self.assertEqual(run(link, ok=False)["error"], "job")
        self.assertEqual(run(sample, "--ssh", "-V", ok=False)["error"], "options")

    def test_owner_option_contract(self):
        # No input file exists for the CLI checks. Even if parsing regresses,
        # a job cannot be prepared and no SSH process can be started.
        config = self.folder / "local settings"
        config.write_text("")
        config.chmod(0o600)
        for flags in [("--ssh", "first", "--ssh", "second"),
                      ("--ssh-config", config, "--ssh-config", config, "--ssh", "first"),
                      ("--ssh-config", self.folder, "--ssh", "first")]:
            self.assertEqual(run(self.job, *flags, ok=False), {"error": "options"})
        config.chmod(0o660)
        self.assertEqual(run(self.job, "--ssh-config", config, "--ssh", "first", ok=False),
                         {"error": "options"})

    def test_bounded_local_request(self):
        request = json.dumps({"path": str(sample), "host": "", "gpu": False}).encode()
        for size in (32768, 32769):
            result = subprocess.run([owner, "--pipe"], input=request.ljust(size), timeout=20,
                                    capture_output=True)
            reply = json.loads(result.stdout)
            if size == 32768:
                self.assertEqual(result.returncode, 0)
                self.assertEqual(result.stderr.splitlines(), [b"read", b"encrypt", b"local", b"verify"])
                self.assertEqual(set(reply), {"verified", "values", "features", "gpu", "remote",
                                              "requestBytes", "maxError"})
                self.assertTrue(reply["verified"])
                self.check_values(reply, [33, 17, 33, 117])
            else:
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(result.stderr, b"")
                self.assertEqual(reply, {"error": "options"})

    def test_fresh_fixed_frames_and_mismatch(self):
        # Observe the actual application-to-evaluator frame with a local fixture.
        binary = self.folder / owner.name
        shutil.copy2(owner, binary)
        wrapper = binary.with_name(worker.name)
        wrapper.write_text("""#!/usr/bin/python3
from pathlib import Path
import sys, subprocess
d = Path(__file__).parent
payload = sys.stdin.buffer.read()
(d / "request").write_bytes(payload)
result = subprocess.run([""" + repr(str(worker)) + """ , *sys.argv[1:]], input=payload, capture_output=True, check=True)
out = bytearray(result.stdout)
if (d / "change").exists(): out[0] ^= 1
sys.stdout.buffer.write(out)
""")
        wrapper.chmod(0o700)
        self.job.write_text(json.dumps(dict(weights=[1, 2], bias=7, inputs=[[0.1234567,10],[1,2]])))
        def frame():
            run(self.job, binary=binary)
            request = (self.folder / "request").read_bytes()
            self.assertEqual(request[:8], b"PKY\x02M\x06\x00\x00")
            self.assertEqual(len(request), 8 + 6 * 2097152)
            markers = [b'"weights"', b"0.1234567", bytes(self.job)]
            markers.extend(struct.pack("<d", x) for x in (0.1234567, 10, 1, 2, 7))
            self.assertFalse(any(marker in request for marker in markers),
                             "A synthetic job marker appeared in the worker request")
            return request
        self.assertTrue(frame() != frame())
        (self.folder / "change").touch()
        self.assertEqual(run(self.job, binary=binary, ok=False), {"error": "worker"})

    def test_worker_rejects_invalid_input(self):
        for payload in (b"", b"CKKS", b"PKY\x02M\x09\x00\x00", b"PKY\x02M\x04\x00\x00short"):
            p = subprocess.run([worker, *device], input=payload, capture_output=True, timeout=5)
            self.assertNotEqual(p.returncode, 0)
            self.assertEqual(p.stdout, b"")

if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1], verbosity=2)
