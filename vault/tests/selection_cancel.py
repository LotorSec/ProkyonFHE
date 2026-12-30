"""Cancel real local selections on phase notifications from the desktop pipe."""

import ctypes
import json
import os
import select
import signal
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path


def wait_phase(stream, target):
    """Use the owner's actual progress signal instead of a timing guess."""
    deadline = time.monotonic() + 10
    received = bytearray(b"\n")
    marker = b"\n" + target + b"\n"
    while marker not in received:
        timeout = deadline - time.monotonic()
        if timeout <= 0 or not select.select([stream], [], [], timeout)[0]:
            raise TimeoutError(f"Missing phase {target!r}")
        chunk = os.read(stream.fileno(), 256)
        if not chunk or len(received) > 4096:
            raise AssertionError(f"Unexpected progress before {target!r}")
        received.extend(chunk)


class CancelSelection(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Linux reparents the evaluator to this test process when the owner
        # dies. This lets us wait for that exact child even under a slow init.
        pr_set_child_subreaper = 36
        if ctypes.CDLL(None, use_errno=True).prctl(pr_set_child_subreaper, 1, 0, 0, 0):
            raise OSError(ctypes.get_errno(), "Cannot adopt evaluator")

    def interrupt(self, request, phase):
        with subprocess.Popen(COMMAND, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, bufsize=0) as owner:
            descriptor = None
            try:
                # The evaluator is forked before the owner asks for the job.
                wait_phase(owner.stderr, b"read")
                children = Path(f"/proc/{owner.pid}/task/{owner.pid}/children")
                (worker,) = map(int, children.read_text().split())
                descriptor = os.pidfd_open(worker)
                if phase != b"read":
                    self.assertEqual(owner.stdin.write(request), len(request))
                    owner.stdin.close()
                    wait_phase(owner.stderr, phase)
            finally:
                owner.kill()  # QProcess::kill() on Linux
                owner.wait(timeout=5)
                if descriptor is not None:
                    try:
                        if not select.select([descriptor], [], [], 5)[0]:
                            signal.pidfd_send_signal(descriptor, signal.SIGKILL)
                            os.waitpid(worker, 0)
                            self.fail("Evaluator survived cancellation")
                        self.assertEqual(os.waitpid(worker, 0)[0], worker)
                    finally:
                        os.close(descriptor)
            self.assertEqual(owner.returncode, -signal.SIGKILL)
            self.assertEqual(owner.stdout.read(), b"")

    def test_cancel_and_retry(self):
        with tempfile.TemporaryDirectory() as directory:
            job = Path(directory) / "synthetic.prokyon"
            rows = [[7, 42, 1], [10, 99, 0], [65535, 0, 1], [15, 0, 0]] * 8192
            job.write_text(json.dumps({"selections": rows}))
            request = json.dumps({"path": str(job), "ninefold": True}).encode()
            for phase in (b"read", b"protect", b"local"):
                with self.subTest(phase=phase):
                    self.interrupt(request, phase)
                    retry = subprocess.run(COMMAND, input=request, capture_output=True,
                                           check=True, timeout=15)
                    result = json.loads(retry.stdout)
                    self.assertIs(result["verified"], True)
                    self.assertIs(result["ninefold"], True)
                    self.assertEqual(result["backend"], "bgv-cpu")
                    self.assertEqual(result["batches"], 8)
                    self.assertEqual(result["stores"], 9)
                    self.assertEqual(result["values"], [7, 99, 65535, 0] * 8192)


if __name__ == "__main__":
    COMMAND = [Path(sys.argv.pop(1)).resolve(), "--pipe"]
    unittest.main(verbosity=2)
