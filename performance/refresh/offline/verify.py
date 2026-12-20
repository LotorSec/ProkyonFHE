"""Check the generated launch schedule and link selection without using a GPU."""
from __future__ import annotations
import argparse
from itertools import combinations, product
import json
import os
from pathlib import Path
import re
import subprocess

from prepare import SOURCE, overlay, require


def calls(text):
    pattern = r"(?:this->(?:ntt|elem)_handler_\.|std_mod_switcher\.)(INTTAndMultConst|ModUpToMax|NTT|PMult|CAccum|ModDown)\(([^;]+)\);"
    return [(name, "".join(args.split()).replace("ax_np", "max_level_np"))
            for name, args in re.findall(pattern, text)]


def interleave(left, right):
    for positions in combinations(range(len(left)+len(right)), len(left)):
        a, b = iter(left), iter(right)
        yield tuple(next(a if i in positions else b) for i in range(len(left)+len(right)))


def verify_dataflow():
    # Model group-level read and write sets for the SSE path. Constants and
    # transforms are read-only. The initial Bx and Ax are the aliased input.
    # Each item labels a state, so the dependency check catches a stale read.
    ops = [
        (("b",), ("ib",)), (("ib",), ("ub",)), (("ub",), ("tb",)),
        (("a",), ("ia",)), (("ia",), ("ua",)), (("ua",), ("ta",)),
        (("ta",), ("kb","ka")), (("tb","kb"), ("cb",)),
        (("cb",), ("finalb",)), (("ka",), ("finala",)),
    ]
    def trace(order):
        state = {"a": "a", "b": "b"}
        for i in order:
            reads, writes = ops[i]
            for j, name in enumerate(writes):
                state[name] = (i, j, tuple(state[r] for r in reads))
        return state["finalb"], state["finala"]
    serial = trace(range(10))
    count = 0
    for first, second in product(interleave(range(3), range(3,7)), interleave((7,8),(9,))):
        require(trace(first+second) == serial, "dependency violation")
        count += 1
    require(count == 105, "incomplete schedule coverage")
    print("PASS: 105 group-level interleavings reproduce both symbolic outputs")


def verify(work):
    work = work.resolve()
    subprocess.run(["sha256sum","-c","build.sha256"], cwd=work, check=True)
    source = (work/"cheddar"/SOURCE).read_text()
    original = source.split("// TODO(jongmin.kim): We can remove some redundant NTT")[1].split("  } else {")[0]
    reference = calls(original)
    require([n for n,_ in reference] == ["INTTAndMultConst", "ModUpToMax", "NTT"]*2+
            ["PMult","CAccum","ModDown","ModDown"], "unexpected source sequence")
    preset = json.loads((work/"cheddar/build/unittest/bootparam_35_stc_first.json").read_text())
    require(preset["dense_hamming_weight"] > preset["sparse_hamming_weight"] and
            preset["log_degree"]==16 and len(preset["main_primes"])+len(preset["terminal_primes"])==48 and
            len(preset["auxiliary_primes"])==12, "preset would miss the scheduling guard")
    arms = json.loads((work/"arms.json").read_text())
    for name, arm in arms.items():
        require(arm["env"] == arms["baseline"]["env"], "arm flags differ")
        path = work/arm["lib"]
        if name != "baseline":
            mode = {"lift":1,"down":2,"both":3}[name]
            actual = (path/"BootContext.cpp").read_text()
            require(actual == overlay(source, mode), "emitted source mismatch")
            region = actual.split("// ProkyonFHE B300 schedule.")[1].split("    return;")[0]
            require(calls(region) == reference, "arithmetic calls differ")
            pairs = re.findall(r"gpu::parallel\(\s*\[&\] \{(.*?)\n        \},\s*\[&\] \{(.*?)\n        \}\);", region, re.S)
            expected = []
            if mode & 1:
                expected.append((reference[:3],reference[3:7]))
            if mode & 2:
                expected.append((reference[7:9], reference[9:]))
            require([(calls(a), calls(b)) for a,b in pairs] == expected, "incorrect fork boundaries")
            require(region.index("PMult(") < region.index("res.ModifyNP") < region.index("CAccum("),
                    "result resize outside join")
        driver = work/"cheddar/build/prokyon_refresh"
        env = dict(os.environ, LD_LIBRARY_PATH=str(path)+":"+os.getenv("LD_LIBRARY_PATH",""))
        linked = subprocess.check_output(["ldd","-r",driver], env=env, text=True, stderr=subprocess.STDOUT)
        lib = re.search(r"libcheddar\.so\s+=>\s+(\S+)", linked)
        require(lib and Path(lib[1]).resolve() == (path/"libcheddar.so").resolve()
                and "not found" not in linked and "undefined symbol" not in linked, "bad link")
        listing = subprocess.check_output([driver, "--gtest_list_tests",
                  "--gtest_filter=Cheddar/Testbed32.ProkyonFHE/bootparam_35_stc_first_json"], env=env, text=True)
        require(listing.count("ProkyonFHE/bootparam_35_stc_first_json")==1, "fixture missing")
        print(name, "PASS: schedule, link, fixture")
    verify_dataflow()
    print("CPU checks only. GPU execution and performance remain unverified.")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", type=Path)
    verify(p.parse_args().directory)
