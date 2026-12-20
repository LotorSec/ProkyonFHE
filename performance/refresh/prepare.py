#!/usr/bin/env python3
"""Build a scheduling-only B300 variant from an existing final Cheddar build."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import shutil
import subprocess

EXPECTED = "371bd5e7828126d7efe2851119b59bc1d5d102a23b0f4c052bcddf18014e9487"
SOURCE = Path("src/extension/BootContext.cpp")


def require(ok, msg):
    if not ok:
        raise ValueError(msg)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def overlay(source, schedule=3):
    """Keep the original statements. Wrap independent spans in fork/join pairs."""
    require(hashlib.sha256(source.encode()).hexdigest() == EXPECTED,
            "Unexpected BootContext.cpp revision. Apply after the final B300 patches.")
    require(schedule in (1, 2, 3), "Set either or both schedule bits")
    start = source.index("  // TODO(jongmin.kim): We can remove some redundant NTT")
    left = source.index("  this->ntt_handler_.INTTAndMultConst(res_bx_view", start)
    cut = source.index("  // ModUpToMax(ax)", left)
    right = source.index("  this->ntt_handler_.INTTAndMultConst(res_ax_view", cut)
    end = source.index("  if (sse) {", right)
    mult = source.index("    this->elem_handler_.PMult(tmp_std_view", end)
    add = source.index("    // PseudoModUp: tmp_std", mult)
    resize = source.index("    // ModDown", add)
    down = source.index("    std_mod_switcher.ModDown(final_bx_view", resize)
    mid = source.index("    std_mod_switcher.ModDown(final_ax_view", down)
    stop = source.index("  } else {", mid)
    # No shared mutable NP descriptor. Bx holds Q, Ax and the key product hold QP.
    bx = source[left:cut]
    ax = (source[right:end] + source[mult:add]).replace("max_level_np", "ax_np")
    bump = source[add:resize].replace("    max_level_np.num_aux_ = 0;\n", "")
    init = source[source.index("    const auto &std_key", end):mult].replace("max_level_np", "ax_np")

    def pair(first, second, bit):
        from textwrap import dedent, indent
        if schedule & bit:
            return ("    gpu::parallel(\n        [&] {\n" +
                    indent(dedent(first).strip(), "          ") +
                    "\n        },\n        [&] {\n" +
                    indent(dedent(second).strip(), "          ") + "\n        });\n")
        return indent(dedent(first).strip(), "    ") + "\n" + indent(dedent(second).strip(), "    ") + "\n"

    body = """  // ProkyonFHE B300 schedule. All destinations belong to the parent.
  // The children write separate component buffers. The key product only needs Ax.
  if (sse && sizeof(word)==4 && degree==65536 && L==48 && alpha==12) {
    NPInfo max_level_np = this->param_.LevelToNP(this->param_.max_level_);
    NPInfo ax_np = max_level_np;
    ax_np.num_aux_ = tmp_ax_num_aux;
""" + init + pair(bx, ax, 1) + """
    // Both input views are done. Resize before the second fork. Only the
    // Bx consumer depends on CAccum. Ax can start ModDown immediately.
""" + source[resize:down] + pair(bump + source[down:mid], source[mid:stop], 2) + """
    // gpu::parallel joins all child work before the parent recycles scratch.
    return;
  }

"""
    return source[:start] + body + source[start:]


def build(work, out, schedules):
    work, out = work.resolve(), out.resolve()
    root = work / "cheddar"
    base = root / "build"
    original = root / SOURCE
    require(sha256(original) == EXPECTED, "Wrong source tree")
    require(not out.exists(), "Choose a new output directory")
    require(" " not in str(work)+str(out), "Choose paths without spaces")
    ninja = subprocess.check_output(["ninja", "-t", "commands", "cheddar"], cwd=base, text=True)
    link = shlex.split(ninja.strip().splitlines()[-1])
    if link[:2] == [":", "&&"]: link = link[2:]
    if link[-2:] == ["&&", ":"]: link = link[:-2]
    require("&&" not in link and "-shared" in link and "libcheddar.so" in link, "Unexpected link command")
    db = json.loads((base / "compile_commands.json").read_text())
    row, = [item for item in db if Path(item['file']).resolve() == original]
    compile_cmd = shlex.split(row["command"])
    obj = compile_cmd[compile_cmd.index("-o")+1]
    require(link.count(obj)==1 and "-o" in link, "Unexpected object layout")
    require("--generate-code=arch=compute_103" in str(db), "Expected sm_103 objects")
    require(sha256(base/"libcheddar.so") == sha256(work/"g11client/libcheddar.so"),
            "Rebuild the final candidate before creating a variant")
    flags = json.loads((work/"arms.json").read_text())["combined"]["env"]
    require(flags["VR5_STREAMS"] > 1, "This test needs at least two streams")
    out.mkdir(parents=True)
    (out/"cheddar").symlink_to(root, target_is_directory=True)
    (out/"baseline").symlink_to(work/"g11client", target_is_directory=True)
    for f in ("scoreB.py", "audit6.py", "cheddar_records.py"):
        shutil.copy2(work/f, out/f)
    arms = {"baseline": {"lib": "baseline", "env": flags}}
    for schedule in schedules:
        name = {1:"lift",2:"down",3:"both"}[schedule]
        dest = out / name
        dest.mkdir()
        src, target = dest / "BootContext.cpp", dest / "BootContext.cpp.o"
        src.write_text(overlay(original.read_text(), schedule))
        cmd = compile_cmd.copy()
        cmd[cmd.index(str(original))] = str(src)
        cmd[cmd.index("-o")+1] = str(target)
        subprocess.run(cmd, cwd=base, check=True)
        cmd = link.copy()
        cmd[cmd.index(obj)] = str(target)
        cmd[cmd.index("-o")+1] = str(dest/"libcheddar.so")
        for i, flag in enumerate(cmd):
            if flag.startswith("-Wl,--dependency-file="):
                cmd[i] = "-Wl,--dependency-file=" + str(dest/"link.d")
        subprocess.run(cmd, cwd=base, check=True)
        arms[name] = {"lib": name, "env": flags}
        print(name, sha256(dest/"libcheddar.so"), flush=True)
    (out/"arms.json").write_text(json.dumps(arms, indent=2)+"\n")
    files = ["arms.json", "scoreB.py", "audit6.py", "cheddar_records.py", "cheddar/build/prokyon_refresh"]
    files += [a+"/libcheddar.so" for a in arms]
    (out/"build.sha256").write_text("".join(f"{sha256(out/path)}  {path}\n" for path in files))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("work", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--ablate", action="store_true", help="Also compile lift-only and down-only controls")
    args=p.parse_args()
    build(args.work, args.out, [3, 1, 2] if args.ablate else [3])
