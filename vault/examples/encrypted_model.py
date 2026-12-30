#!/usr/bin/env python3
"""A whole two-feature linear model with encrypted coefficients and inputs.

The installed ProkyonFHE owner encrypts all five columns independently before
the evaluator receives them. Only the public operation graph is unencrypted.
This is a synthetic local experiment with a fixed linear architecture.
"""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys

def main():
    engine = Path.home() / ".local/lib/prokyon-personal/circuits"
    if len(sys.argv) == 2:
        engine = Path(sys.argv[1]).resolve()
    if hashlib.sha256(engine.read_bytes()).hexdigest() != "bbc5498fd2d19e4e63d7fa192f66b6af370fe595b12f5bec2205cc2de7c11ef9":
        raise SystemExit("Expected the verified circuits binary from this desktop build.")
    # Two features, two learned coefficients, one intercept. Fit the exact
    # affine function to three synthetic calibration points, locally.
    at_origin, along_first, along_second = 7, 10, 12
    weights = (along_first - at_origin, along_second - at_origin)
    bias = at_origin
    features = [(2, 4), (0, 2), (7, 1), (20, 10)]
    expected = [33, 17, 33, 117]
    # i selects an encrypted input. There are no public weight/bias constants
    # in this circuit. Evaluate a dot product and add the encrypted intercept.
    plan = b"PFC1 bgv 4 5 9 1\ni 0 0\ni 1 0\ni 2 0\ni 3 0\ni 4 0\n* 0 2\n* 1 3\n+ 5 6\n+ 7 4\n8"
    request = struct.pack("<I", len(plan)) + plan
    for row in features:
        request += struct.pack("<5d", *row, *weights, bias)
    response = subprocess.run([engine], input=request, capture_output=True, check=True, timeout=30)
    actual = list(struct.unpack("<4d", response.stdout))
    if actual != expected:
        raise SystemExit("Encrypted inference did not match the expected predictions.")
    print(json.dumps({"model": "two-feature affine", "encrypted_parameters": 3,
                      "predictions": actual, "all_match": True}))

if __name__ == "__main__":
    main()
