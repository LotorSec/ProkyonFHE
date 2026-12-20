"""Pass the directory produced by python3 -m prokyonfhe build-selector."""
import argparse
from prokyonfhe import select_rows

args = argparse.ArgumentParser()
args.add_argument("build")
values = select_rows([(7, 42, 1), (10, 99, 0), (65535, 0, 1)], build=args.parse_args().build)
if values != [7, 99, 65535]:
    raise RuntimeError("Unexpected selection")
print(values)
