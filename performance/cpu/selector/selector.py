"""Checked local BGV selection for batches of (left, right, flag) triples."""

import argparse
import csv
import operator
import os
from pathlib import Path
import struct
import subprocess
import sys
from typing import Iterable, Optional, Tuple, Union


LANES = 4096
BLOCK_BYTES = 4 * LANES + LANES // 8
RESULT_BYTES = 2 * LANES
# Bound each native invocation's buffers, including its four diagnostic requests.
BLOCKS_PER_SESSION = 64
HERE = Path(__file__).resolve().parent


def _packetize(rows):
    """Pack two unsigned 16-bit columns and one bit per lane, padding with zeros."""
    payload = bytearray(BLOCK_BYTES)
    expected = []
    for number, row in enumerate(rows, 1):
        try:
            left, right, flag = row
            if isinstance(left, bool) or isinstance(right, bool):
                raise TypeError
            left, right, flag = map(operator.index, (left, right, flag))
        except (TypeError, ValueError) as error:
            raise ValueError(f"Row {number} must contain three integers.") from error
        if not (0 <= left <= 65535 and 0 <= right <= 65535):
            raise ValueError(f"Row {number} requires both operands to be in [0, 65535].")
        if flag not in (0, 1):
            raise ValueError(f"Row {number} requires a flag of 0 or 1.")
        lane = len(expected)
        struct.pack_into("<H", payload, 2 * lane, left)
        struct.pack_into("<H", payload, 2 * (LANES + lane), right)
        payload[4 * LANES + lane // 8] |= flag << (lane % 8)
        expected.append(left if flag else right)
        if len(expected) == LANES:
            yield payload, expected
            payload = bytearray(BLOCK_BYTES)
            expected = []
    if expected:
        yield payload, expected


def _execute(binary, packets):
    """Send clear input only to the local owner and read its verified decryption."""
    if sys.platform != "linux" or len(os.sched_getaffinity(0)) < 3:
        raise RuntimeError("This build requires Linux with three available logical CPUs.")
    if not binary.is_file() or not os.access(binary, os.X_OK):
        raise FileNotFoundError(
            f"Missing selector binary at {binary}. Run the selector build and pass its output directory."
        )
    env = {k: v for k, v in os.environ.items() if not k.startswith("PROKYON_")}
    env.update(PROKYON_SHM="1", PROKYON_DIRECT="1", PROKYON_PIN_LANES="1",
               PROKYON_INLINE_REPLAY="1", PROKYON_OWNER_STREAM="1")
    # The stock driver checks a deliberately wrong reply during the first warmup.
    data = bytes(4 * BLOCK_BYTES) + b"".join(block for block, _ in packets)
    process = subprocess.run(
        [str(binary), "wide", str(len(packets)), "0", "/dev/stdin", "/dev/stdout"],
        input=data, capture_output=True, env=env, timeout=120,
    )
    if process.returncode or b"mismatched_reply=rejected_before_decryption" not in process.stderr:
        raise RuntimeError("The encrypted selector failed its owner or worker checks.")
    if len(process.stdout) != len(packets) * RESULT_BYTES:
        raise RuntimeError("The owner returned an invalid number of decrypted values.")
    result = []
    for index, (_, expected) in enumerate(packets):
        words = struct.unpack_from(f"<{LANES}H", process.stdout, index * RESULT_BYTES)
        decoded = list(words[:len(expected)])
        if decoded != expected or any(words[len(expected):]):
            raise RuntimeError("The verified decryption differs from the selection reference.")
        result.extend(decoded)
    return result


def select_rows(rows: Iterable[Tuple[int, int, int]], *, build: Optional[Union[str, os.PathLike]] = None) -> list:
    """Return decrypted uint16 selections, choosing left for 1 and right for 0.

    Pass the selector build directory as 'build' or keep this module beside its
    bin/ directory. Each invocation runs a local owner and ciphertext worker.
    Empty input returns an empty list. Invalid data raises ValueError.
    """
    binary = (HERE if build is None else Path(build).expanduser().resolve()) / "bin/packed_owner"
    results = []
    pending = []
    for packet in _packetize(rows):
        pending.append(packet)
        if len(pending) == BLOCKS_PER_SESSION:
            results.extend(_execute(binary, pending))
            pending.clear()
    if pending:
        results.extend(_execute(binary, pending))
    return results


def _csv_rows(source):
    reader = csv.reader(source, strict=True)
    header = next(reader, None)
    if header != ["left", "right", "flag"]:
        raise ValueError("Expected the CSV header left,right,flag.")
    for row in reader:
        fields = [cell.strip() for cell in row]
        if len(row) != 3 or not all(cell.isascii() and cell.isdecimal() for cell in fields):
            raise ValueError(f"CSV line {reader.line_num} requires three unsigned decimal integers.")
        yield tuple(int(cell) for cell in fields)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv_file", help="CSV with left,right,flag columns or - for standard input")
    parser.add_argument("--build", type=Path, help="Output directory from the selector build")
    args = parser.parse_args()
    try:
        if args.csv_file == "-":
            result = select_rows(_csv_rows(sys.stdin), build=args.build)
        else:
            with open(args.csv_file, encoding="utf-8-sig", newline="") as source:
                result = select_rows(_csv_rows(source), build=args.build)
    except (OSError, csv.Error, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
        parser.error(str(error))
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["selected"])
    writer.writerows((x,) for x in result)


if __name__ == "__main__":
    main()
