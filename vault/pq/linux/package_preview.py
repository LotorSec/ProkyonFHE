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


def stage_file_runtime(build, release, work):
    """Refresh the owner package and the hash-locked FIDO2 library offline."""
    site = release / "runtime/lib/python3.14/site-packages"
    CHECK["verify"](site.resolve() == site.absolute(), "Unexpected runtime link")
    project = work / "pq-source"
    project.mkdir()
    shutil.copyfile(HERE.parent / "pyproject.toml", project / "pyproject.toml")
    shutil.copytree(HERE.parent / "prokyon", project / "prokyon",
                    ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))
    # Only replace files in the temporary install tree. Keep valid wheel
    # metadata for the changed Python package, including its new dependency.
    subprocess.run(["uv", "build", "--offline", "--wheel", "--out-dir", work, project],
                   check=True)
    staged = work / "owner"
    install = ["uv", "pip", "install", "--offline", "--target", staged,
               "--link-mode=copy", "--no-deps", "--only-binary=:all:"]
    subprocess.run([*install, "--no-index", "--find-links", work, "prokyon-pq-lab==0.3.0"],
                   check=True)
    lock = (HERE.parent / "requirements.lock").read_text().replace("\\\n", " ")
    requirement, = (line for line in lock.splitlines() if line.startswith("fido2=="))
    subprocess.run([*install, "--require-hashes", "-r", "-"], input=requirement + "\n",
                   text=True, check=True)
    for package in ("prokyon", "prokyon_pq_lab-0.3.0.dist-info", "fido2", "fido2-2.3.0.dist-info"):
        target = site / package
        CHECK["verify"](target.resolve() == target.absolute(), "Unexpected package link")
        if target.exists():
            shutil.rmtree(target)
        (staged / package).rename(target)
    pins = (build / "file-preview.sha256").read_text().splitlines()
    for module, expected in zip(("portable", "streaming", "touch"), pins, strict=True):
        CHECK["verify"](CHECK["digest"](site / "prokyon" / (module + ".py")) == expected,
                        f"Rebuild the CPU preview with the current {module}.py")


def stage_compute(build, release):
    # The previous companion may contain an older bridge and a stripped
    # native helper. Preserve the exact bytes pinned by this desktop build.
    site = release / "runtime/lib/python3.14/site-packages"
    pins = (build / "compute-preview.sha256").read_text().splitlines()
    for relative, expected in zip(("tools/desktop_bridge.py", "fhe/build/count"), pins, strict=True):
        source, target = HERE.parent / relative, site / relative
        CHECK["verify"](not source.is_symlink() and CHECK["digest"](source) == expected,
                        f"Rebuild the CPU preview with the current {relative}")
        CHECK["verify"](target.resolve() == target.absolute(), f"Unexpected runtime link at {relative}")
        shutil.copyfile(source, target)
        target.chmod(0o700 if relative.endswith("/count") else 0o600)
        CHECK["verify"](CHECK["digest"](target) == expected, f"Staged {relative} differs")


def assemble(build, base, folder, work):
    cache = (build / "CMakeCache.txt").read_text().splitlines()
    for option in ("UNIFIED_PACKAGED:BOOL=ON", "PROKYON_CUDA:BOOL=OFF", "PROKYON_NATIVE_CPU:BOOL=OFF"):
        CHECK["verify"](option in cache, "Expected CPU build with " + option)
    CHECK["verify"](any(line.startswith("PRIVATE_ENGINE:FILEPATH=/") for line in cache),
                    "Build the private viewer and configure PRIVATE_ENGINE before packaging")
    private_digest = (build / "private-view.sha256").read_text().strip()
    old = json.loads((base / "manifest.json").read_bytes())
    CHECK["verify"](INSTALL["inventory"](base / "prefix") == old, "Prior inventory differs")
    folder.mkdir(mode=0o700)
    subprocess.run(["cmake", "--install", build, "--prefix", "/__PROKYON_PREFIX__"],
                   check=True, env=dict(os.environ, DESTDIR=str(work)))
    prefix = folder / "prefix"
    (work / "__PROKYON_PREFIX__").rename(prefix)
    viewer = prefix / "lib/prokyon-personal/private-view"
    CHECK["verify"](viewer.is_file() and not viewer.is_symlink() and os.access(viewer, os.X_OK)
                    and CHECK["digest"](viewer) == private_digest,
                    "Staged private viewer missing or mismatched")
    CHECK["verify"]((prefix / "share/licenses/prokyon-personal/private-view.txt").is_file(),
                    "Missing notices for the private viewer")
    # Reuse only the pinned companion tree. Build the vault, recovery program,
    # desktop integration, helper and worker binaries from the current build.
    release = INSTALL["RELEASE"]
    shutil.copytree(base / "prefix" / release, prefix / release, symlinks=True)
    stage_file_runtime(build, prefix / release, work)
    stage_compute(build, prefix / release)
    shutil.copyfile(HERE / "prokyon-pq", prefix / INSTALL["LAB_SCRIPT"])
    (prefix / INSTALL["LAB_SCRIPT"]).chmod(0o700)
    (prefix / "bin/prokyon-pq").symlink_to(Path("..") / INSTALL["LAB_SCRIPT"])
    shutil.copyfile(HERE / "prokyon-pq.desktop", prefix / INSTALL["LAB_DESKTOP"])
    shutil.copyfile(HERE / "prokyon-pq.svg", prefix / "share/icons/hicolor/scalable/apps/prokyon-pq.svg")
    shutil.copyfile(HERE / "install.py", folder / "install.py")
    known = json.loads((base / "known.json").read_bytes())
    templates = json.loads((base / "known-launchers.json").read_bytes())
    # Keep every earlier workspace inventory when chaining preview updates.
    name = "workspace-" + CHECK["digest"](base / "manifest.json")
    CHECK["verify"](known.setdefault(name, old) == old, "Conflicting workspace inventory")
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
    parser.add_argument("base", type=Path, help="Trusted compatible 0.3.8 or 0.4.0 workspace bundle directory")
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
