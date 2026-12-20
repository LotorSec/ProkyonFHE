"""Opt-in B300 split trial. Run from a disposable refresh tree after execute.sh."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

from split import patch


def require(ok, why):
    if not ok:
        raise ValueError(why)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(root, dest):
    wd = root / "build"
    sources = ["src/core/ElementWise.cu", "src/extension/BootContext.cpp"]
    for name in sources:
        (dest / name).parent.mkdir(parents=True)
        shutil.copy2(root / name, dest / name)
    patch(dest)

    db = json.loads((wd / "compile_commands.json").read_text())
    require("--generate-code=arch=compute_103" in str(db), "expected SM 103 build")
    cmds = subprocess.check_output(["ninja", "-t", "commands", "cheddar"], cwd=wd, text=True)
    link = shlex.split(cmds.strip().splitlines()[-1])
    if link[:2] == [":", "&&"]:
        link = link[2:]
    if link[-2:] == ["&&", ":"]:
        link = link[:-2]
    require("-shared" in link and "&&" not in link and
            link[link.index("-o")+1] == "libcheddar.so", "unexpected Ninja link command")
    commands = []
    for name in sources:
        row, = [r for r in db if r["file"].endswith("/"+name)]
        origin = Path(row["file"]).parents[2]
        cmd = shlex.split(row["command"].replace(str(origin), str(root)))
        cmd[cmd.index(str(root / name))] = str(dest / name)
        idx = cmd.index("-o")+1
        obj = cmd[idx]
        require(link.count(obj) == 1 and "-MF" not in cmd, "unexpected object or dependency")
        cmd[idx] = str(dest / Path(obj).name)
        link[link.index(obj)] = cmd[idx]
        commands.append(cmd)
    link[link.index("-o")+1] = str(dest / "libcheddar.so")
    for i, flag in enumerate(link):
        if flag.startswith("-Wl,--dependency-file="):
            link[i] = "-Wl,--dependency-file=" + str(dest / "link.d")
    commands.append(link)
    (dest / "commands.json").write_text(json.dumps(commands, indent=2))
    for cmd in commands:
        subprocess.run(cmd, cwd=wd, check=True)


def inspect(out, tag, hashes, rounds):
    data = json.loads((out / (tag+".json")).read_text())
    require(data["lib_hashes"] == hashes, "unexpected shared object")
    require(len(data["jobs"]) == rounds*2, "missing jobs")
    for j in data["jobs"]:
        log = out / f"{tag}_{j['round']:02}_{j['arm']}.log"
        lines = log.read_text().splitlines()
        active = j["arm"] == "fused"
        require(j["ok"] and ("PROKYON_SPLIT captured" in lines) == active
                and ("PROKYON_SPLIT exact" in lines) == (active and tag == "splitcheck"),
                f"split verification failed in {log}")


def run(out, hashes, tag, count, offset, rounds):
    env = dict(os.environ, LC_ALL="C", CHEDDAR_HOST7="1", CHEDDAR_THREADS="8",
               CHEDDAR_DECODE="fast", PROKYON_FUSE_SPLIT="1")
    env.pop("PYTHONOPTIMIZE", None)
    env.pop("PROKYON_SPLIT_PREFLIGHT", None)
    if tag == "splitcheck":
        env["PROKYON_SPLIT_PREFLIGHT"] = "1"
    subprocess.run([sys.executable, "-Bu", "scoreB.py", tag, "arms.json", "--reference", "v7",
                    "--count", str(count), "--offset", str(offset), "--rounds", str(rounds)],
                   env=env, cwd=out, check=True)
    inspect(out, tag, hashes, rounds)
    with (out / (tag+".audit")).open("x") as stream:
        subprocess.run([sys.executable, "-B", "audit6.py", ".", "--tag", tag,
                        "--csv", tag+"-tables"], cwd=out, env=env, stdout=stream, check=True)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("new_directory", type=Path)
    p.add_argument("--build-only", action="store_true")
    args = p.parse_args()
    work, out = Path.cwd(), args.new_directory.resolve()
    root = work / "cheddar"
    control = work / "parallel/libcheddar.so"
    original = root / "build/libcheddar.so"
    checksum = digest(control)
    require(checksum == digest(original), "parallel library differs from v7 build")
    base = json.loads((work / "choices.json").read_text())["v7"]
    require(base["lib"] == "parallel" and base["env"]["VR7_SURGE"] == 7, "expected v7")
    require(" " not in str(out)+str(work), "use paths without spaces")
    require(root not in out.parents and control.parent not in out.parents, "use a separate output")
    out.mkdir(mode=0o700)
    for name in ("parallel", "cheddar"):
        (out / name).symlink_to(work / name, target_is_directory=True)
    for name in ("scoreB.py", "audit6.py", "cheddar_records.py"):
        shutil.copy2(work / name, out / name)
    arms = {"v7": base, "fused": dict(base, lib="candidate")}
    (out / "arms.json").write_text(json.dumps(arms, indent=2))
    build(root, out / "candidate")
    candidate = out / "candidate/libcheddar.so"
    marker = b"PROKYON_SPLIT captured"
    require(checksum == digest(control) == digest(original) and marker not in control.read_bytes()
            and marker in candidate.read_bytes(), "unexpected library contents")
    hashes = {"v7": checksum, "fused": digest(candidate)}
    (out / "libraries.json").write_text(json.dumps(hashes, indent=2))
    if not args.build_only:
        run(out, hashes, "splitcheck", 2, 76000, 1)
        run(out, hashes, "splitpair", 64, 77000, 4)
        (out / "splitpair.ok").touch()


if __name__ == "__main__":
    main()
