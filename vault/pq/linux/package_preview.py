#!/usr/bin/python3 -I
"""Stage a CPU preview with a trusted, already assembled local PQ runtime.

This command never installs to the active profile. It runs the local CMake
install rules and both installers under disposable paths. Use trusted inputs.
"""
import argparse
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
INSTALL = runpy.run_path(HERE / "install.py")
CHECK = runpy.run_path(HERE / "rehearse_upgrade.py")


def write_json(path, data):
    path.write_text(json.dumps(data, sort_keys=True, indent=2) + "\n", encoding="utf-8")


def assemble(build, base, folder, work):
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    for option in ("UNIFIED_PACKAGED:BOOL=ON", "PROKYON_CUDA:BOOL=OFF", "PROKYON_NATIVE_CPU:BOOL=OFF"):
        CHECK["verify"](option in cache, "Expected CPU build with " + option)
    old = json.loads((base / "manifest.json").read_bytes())
    CHECK["verify"](INSTALL["inventory"](base / "prefix") == old, "Prior inventory differs")
    folder.mkdir(mode=0o700)
    subprocess.run(["cmake", "--install", build, "--prefix", "/__PROKYON_PREFIX__"],
                   check=True, env=dict(os.environ, DESTDIR=str(work)))
    prefix = folder / "prefix"
    (work / "__PROKYON_PREFIX__").rename(prefix)
    # Reuse only the pinned companion tree. Build the vault, recovery program,
    # desktop integration, helper and worker binaries from the current build.
    release = INSTALL["RELEASE"]
    shutil.copytree(base / "prefix" / release, prefix / release, symlinks=True)
    shutil.copyfile(HERE / "prokyon-pq", prefix / INSTALL["LAB_SCRIPT"])
    (prefix / INSTALL["LAB_SCRIPT"]).chmod(0o700)
    (prefix / "bin/prokyon-pq").symlink_to(Path("..") / INSTALL["LAB_SCRIPT"])
    shutil.copyfile(HERE / "prokyon-pq.desktop", prefix / INSTALL["LAB_DESKTOP"])
    shutil.copyfile(HERE / "prokyon-pq.svg", prefix / "share/icons/hicolor/scalable/apps/prokyon-pq.svg")
    shutil.copyfile(HERE / "install.py", folder / "install.py")
    known = json.loads((base / "known.json").read_bytes())
    templates = json.loads((base / "known-launchers.json").read_bytes())
    known["previous-workspace"] = old
    for name in INSTALL["LAUNCHERS"]:
        if name in old:
            templates[old[name]] = (base / "prefix" / name).read_text()
    write_json(folder / "known.json", known)
    write_json(folder / "known-launchers.json", templates)
    write_json(folder / "manifest.json", INSTALL["inventory"](prefix))
    # Verify a fresh install as well as an upgrade, no-op reinstall and rollback.
    clean = work / "clean"
    clean.mkdir()
    CHECK["run"](folder, clean)
    CHECK["check_installed"](folder, clean / ".local")
    with (clean / ".local/bin/prokyon").open("rb") as exe:
        CHECK["verify"](exe.read(4) == b"\x7fELF", "Missing desktop program")
    CHECK["rehearse"](base, folder, work / "upgrade")
    print("Verified clean install, upgrade, repeat install, dry runs and rollback.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Completed CMake build directory")
    parser.add_argument("base", type=Path, help="Trusted local 0.3.8 workspace bundle directory")
    parser.add_argument("output", type=Path, help="New directory under an existing parent")
    parser.add_argument("--signer", help="Explicit GnuPG signing key fingerprint for a detached signature")
    args = parser.parse_args()
    if args.signer and not re.fullmatch(r"(?:[0-9A-Fa-f]{40}|[0-9A-Fa-f]{64})", args.signer):
        parser.error("Use a full signing fingerprint")
    INSTALL["check_host"]()
    out = args.output.absolute()
    out.mkdir(mode=0o700)
    name = "Prokyon-Linux-x86_64-" + INSTALL["VERSION"]
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        assemble(args.build.resolve(), args.base.resolve(), work / name, work)
        archive = out / (name + ".tar.gz")
        # Fix tar and gzip metadata for repeat packaging of the same input bytes.
        subprocess.run(["tar", "--sort=name", "--format=gnu", "--mtime=@0", "--numeric-owner",
                        "--owner=0", "--group=0", "--use-compress-program=gzip -n",
                        "-cf", archive, "-C", work, name], check=True)
    if args.signer:
        subprocess.run(["gpg", "--no-options", "--no-auto-key-retrieve", "--local-user", args.signer,
                        "--armor", "--detach-sign", "--output", str(archive) + ".asc", archive], check=True)
    else:
        print("Unsigned local preview. No publisher identity verified.")
    print(CHECK["digest"](archive), archive)


if __name__ == "__main__":
    main()
