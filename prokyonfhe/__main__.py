"""Command-line tools for local ProkyonFHE workloads."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys
from . import evaluate, select_rows, __version__


def main():
    parser = argparse.ArgumentParser(prog="prokyonfhe", description=__doc__)
    parser.add_argument("--version", action="version", version=__version__)
    modes = parser.add_subparsers(dest="mode", required=True)
    build = modes.add_parser("build-selector", help="compile and test the BGV worker")
    build.add_argument("output", type=Path, help="new directory for the build")
    for mode, hint in [("evaluate", "run encrypted Softmax and LayerNorm on JSON rows"),
                       ("select", "make encrypted selections on CSV rows")]:
        cmd = modes.add_parser(mode, help=hint)
        cmd.add_argument("file", help="input path or - for standard input")
        if mode == "select":
            cmd.add_argument("--build", type=Path, required=True, help="built selector directory")
    args = parser.parse_args()
    try:
        if args.mode == "build-selector":
            runner = Path(__file__).resolve().parent / "selector" / "run.sh"
            subprocess.run(["bash", str(runner), "smoke", str(args.output.resolve())], check=True)
            return
        with open(args.file, encoding="utf-8-sig") if args.file != "-" else _stdin() as stream:
            if args.mode == "evaluate":
                result = evaluate(json.load(stream))
                print(json.dumps(result, allow_nan=False, indent=2))
            else:
                from .selector.selector import _csv_rows
                result = select_rows(_csv_rows(stream), build=args.build)
                print("selected")
                for value in result:
                    print(value)
    except (OSError, ValueError, RuntimeError, TypeError, OverflowError, csv.Error, subprocess.SubprocessError) as error:
        parser.exit(1, f"ProkyonFHE: {error}\n")


def _stdin():
    from contextlib import nullcontext
    return nullcontext(sys.stdin)


if __name__ == "__main__":
    main()
