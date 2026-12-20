"""Functional checks for the built selector CLI and its Python API."""

import csv
import io
from pathlib import Path
import subprocess
import sys

from selector import LANES, select_rows


def check():
    if not __debug__:
        raise RuntimeError("Keep assertions enabled when running selector checks.")
    assert select_rows([]) == []
    examples = [(7, 42, 1), (10, 99, 0), (65535, 0, 1), (15, 0, 0)]
    assert select_rows(examples) == [7, 99, 65535, 0]

    # Uneven final packet and flags at byte, word and ciphertext boundaries.
    data = [(i % 65536, 65535 - i % 65536, i % 3 == 0) for i in range(2 * LANES + 1)]
    assert select_rows(iter(data)) == [a if f else b for a, b, f in data]
    for bad in [(-1, 0, 0), (0, 65536, 0), (0, 1, -1), (0, 1, 2),
                (3, 1, 0.5), (1.0, 2, 0), (1, 2), (1, 2, 0, 3)]:
        try:
            select_rows([*examples, bad])
        except ValueError:
            continue
        raise AssertionError("Invalid triple was accepted")

    cli = [sys.executable, "-B", str(Path(__file__).with_name("selector.py")), "-"]
    source = "left,right,flag\n0,1234,0\n65535,0,1\n"
    result = subprocess.run(cli, input=source, text=True, capture_output=True, check=True)
    assert list(csv.reader(io.StringIO(result.stdout))) == [["selected"], ["1234"], ["65535"]]
    for text in ["bad,header\n", "left,right,flag\n11,3,1.0\n", source + "11,45,4\n"]:
        result = subprocess.run(cli, input=text, text=True, capture_output=True)
        assert result.returncode != 0 and result.stdout == ""
    print("Selector API and CSV checks passed, including 8,193 rows across three batches.")


if __name__ == "__main__":
    check()
