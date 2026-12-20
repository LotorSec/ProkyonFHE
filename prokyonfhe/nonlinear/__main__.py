"""Read JSON rows from a file or stdin and print the decoded vectors as JSON."""
import argparse
import json
from pathlib import Path
import sys

from . import evaluate


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", help="Path to a JSON array of rows, or - for stdin")
    args = parser.parse_args()
    try:
        raw = sys.stdin.read() if args.input == "-" else Path(args.input).read_text()
        result = evaluate(json.loads(raw))
    except (OSError, TypeError, ValueError, RuntimeError, OverflowError) as exc:
        parser.exit(1, f"Cannot evaluate input. {exc}\n")
    json.dump(result, sys.stdout, allow_nan=False)
    print()


if __name__ == "__main__":
    main()
