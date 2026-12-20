"""Verify stock conversions, client-side replay and the independent oracle."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

from bench import fixture

if not __debug__:
    raise RuntimeError("Keep Python assertions enabled for the selector checks.")


def settings():
    env = {k: v for k, v in os.environ.items() if not k.startswith("PROKYON_")}
    env.update(PROKYON_SHM="1", PROKYON_DIRECT="1", PROKYON_PIN_LANES="1",
               PROKYON_INLINE_REPLAY="1")
    return env


def smoke(worker_names):
    warm = 20
    with tempfile.TemporaryDirectory() as temp:
        root = Path(temp)
        fixture(root, warm, 1, 202608)
        for name in worker_names:
            run = subprocess.run(
                ["bin/" + name, "wide", str(warm), "1", root / "packed", root / "reply"],
                env=settings(), stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                text=True, timeout=60,
            )
            if run.returncode:
                print(run.stderr, file=sys.stderr)
                run.check_returncode()
            assert "mismatched_reply=rejected_before_decryption" in run.stderr
            assert (root / "reply").read_bytes() == (root / "oracle").read_bytes()
            if name == "packed_test":
                total = warm + 4 + 1
                assert run.stderr.count("six_folds_checked=73728") == total, run.stderr
                assert "owner_conversion_checked=4096" in run.stderr
                print("Stock conversion comparison passed", total * 73728,
                      "coefficients and", total * 4096, "decoded words.")
            print(name, "PASS", warm, "warm, 1 cold, oracle and mismatch checks")
            (root / "reply").unlink()


if __name__ == "__main__":
    smoke(["packed_test", "packed_decode_reads", "packed_fold", *sys.argv[1:]])
