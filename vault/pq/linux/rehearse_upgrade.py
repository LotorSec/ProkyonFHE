#!/usr/bin/python3 -I
"""Rehearse upgrades to 0.4.0 inside temporary HOMEs.

Runs the installers from the given release archives, so pass trusted ones only.
Supply every archive from 0.3.0 to the target and the target's SHA-256.
For a 0.4.0 rehearsal supply an independent trusted 0.3.8 digest as well.
Omit later versions to replay verification of targets from 0.3.3 onwards.
Nothing is built and the real HOME is not used.
"""

import argparse
import hashlib
import json
import os
import shlex
import stat
import subprocess
import tarfile
import tempfile
from pathlib import Path

PINS = {
    "0.3.0": "b038cda9a10b0af59a22e9c0978b7c8df01de3fbbd912b0921aa8f4e1cc7d2f0",
    "0.3.1": "769e9dc2ea8368364b268d5b7d495c3515d778464e9c88e98e6ec8fa1b9a99bc",
    "0.3.2": "45a9f35dbbe9f8facf52561c5426bba3e9ee8637a7cdbe7b3a03120a06703e9a",
    "0.3.3": "dc0df0a5e6aa1196f967c1f494af962a3aedc7ebf18605d7f98e1fe3717b3de8",
    "0.3.4": "7159bb280c297b97faf6938ff8a869de98bbc775c43eb05a448759d9f414eef4",
    "0.3.5": "db9ebe857562e4d47c1e1db03e73f21ec207fb83a12e4f7945d8e7d9a7ea2b22",
    "0.3.6": "da77898e7d4baf856772a221f311660833228f95639f719080f939736268dbf7",
    "0.3.7": "38d3a40373dbc52c99063c8a3f0e221526e3f51b373e69bc8f5888f0532885aa",
}
TARGET = "0.4.0"
# Installer bookkeeping (lock, backups, journal) legitimately outlives rollback.
STATE = "share/prokyon-install"


def verify(ok, message):
    if not ok:
        raise SystemExit("FAIL: " + message)


def digest(path):
    with path.open("rb") as source:
        return hashlib.file_digest(source, "sha256").hexdigest()


def unpack(archive, sha256, version, work):
    verify(digest(archive) == sha256.lower(), f"unexpected digest for {archive}")
    with tarfile.open(archive) as source:
        # "data" would reject the runtime's absolute link to /usr/bin/python3.
        source.extractall(work / version, filter="tar")
    return work / version / f"Prokyon-Linux-x86_64-{version}"


def snapshot(prefix, *, state=False):
    """Fingerprint every file and link; mode is included to catch chmod drift."""
    found = {}
    for path in prefix.rglob("*"):
        name = path.relative_to(prefix).as_posix()
        if not state and (name == STATE or name.startswith(STATE + "/")):
            continue
        if path.is_symlink():
            found[name] = "link:" + os.readlink(path)
        elif path.is_file():
            found[name] = f"{path.stat().st_mode & 0o777:o}:{digest(path)}"
    return found


def run(package, home, *flags):
    done = subprocess.run(
        ["/usr/bin/python3", "-I", "-B", str(package / "install.py"), *flags],
        cwd=home,
        env={"HOME": str(home), "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8"},
        capture_output=True,
        text=True,
    )
    verify(
        done.returncode == 0,
        f"{package.name} {' '.join(flags)}\n{done.stdout}{done.stderr}",
    )


def check_installed(package, prefix):
    manifest = json.loads((package / "manifest.json").read_text())
    launchers = {
        "share/applications/prokyon-personal.desktop": ("prokyon-personal", []),
        "share/applications/prokyon-pq.desktop": ("prokyon-pq", ["desktop"]),
        "share/Thunar/sendto/prokyon-protect.desktop": ("prokyon-personal", ["protect", "%f"]),
        "share/kio/servicemenus/prokyon-dolphin.desktop": ("prokyon-personal", ["protect", "%f"]),
    }
    for name, wanted in manifest.items():
        path = prefix / name
        if name in launchers:
            # Old archives contain literal entries. New ones bind the path at install.
            dolphin = path.name == "prokyon-dolphin.desktop"
            kind = "exec:" if dolphin else "file:"
            template = (package / "prefix" / name).read_bytes()
            verify(
                wanted == kind + hashlib.sha256(template).hexdigest(),
                f"unexpected template for {name}",
            )
            expected = template.replace(b"/__PROKYON_PREFIX__", str(prefix).encode())
            wanted = kind + hashlib.sha256(expected).hexdigest()
            if b"/__PROKYON_PREFIX__" in template:
                tool, arguments = launchers[name]
                lab = tool == "prokyon-pq"
                args = [str(prefix / "bin" / tool), *arguments]
                lines = path.read_text().splitlines()
                commands = [shlex.split(line[5:]) for line in lines if line.startswith("Exec=")]
                verify(commands == [args], f"unexpected installed command for {name}")
                verify(("NoDisplay=true" in lines) == lab, f"wrong visibility for {name}")
                terminal = [] if dolphin else ["Terminal=true" if lab else "Terminal=false"]
                verify([s for s in lines if s.startswith("Terminal=")] == terminal,
                       f"wrong terminal mode for {name}")
                mode = 0o700 if dolphin else 0o600
                verify(stat.S_IMODE(path.lstat().st_mode) == mode, f"wrong mode for {name}")
        if wanted.startswith("link:"):
            ok = path.is_symlink() and "link:" + os.readlink(path) == wanted
        else:
            kind = "exec:" if os.access(path, os.X_OK) else "file:"
            ok = not path.is_symlink() and path.is_file()
            ok = ok and kind + digest(path) == wanted
        verify(ok, f"{package.name}: installed {name} does not match manifest")


def rehearse(old, new, home):
    home.mkdir(mode=0o700)
    prefix = home / ".local"
    run(old, home)
    check_installed(old, prefix)
    before = snapshot(prefix)

    untouched = snapshot(prefix, state=True)
    run(new, home, "--dry-run")
    verify(snapshot(prefix, state=True) == untouched, "upgrade dry-run wrote")

    run(new, home)
    check_installed(new, prefix)
    after = snapshot(prefix, state=True)

    run(new, home)
    verify(snapshot(prefix, state=True) == after, "repeat install wrote")

    run(new, home, "--rollback", "--dry-run")
    verify(snapshot(prefix, state=True) == after, "rollback dry-run wrote")

    run(new, home, "--rollback")
    restored = snapshot(prefix)
    differs = sorted(
        n for n in before.keys() | restored.keys() if before.get(n) != restored.get(n)
    )
    verify(not differs, f"rollback differs from prior install: {differs[:10]}")

    run(new, home, "--rollback")  # Nothing left to undo.
    verify(snapshot(prefix) == before, "second rollback changed files")
    return len(before)


def parse_archives(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    versions = (*PINS, "0.3.8", TARGET)
    first = versions.index("0.3.3")
    flags = {version: "v" + version.replace(".", "") for version in versions}
    for index, (version, flag) in enumerate(flags.items()):
        parser.add_argument(
            "--" + flag,
            required=index <= first,
            type=Path,
            metavar="ARCHIVE",
            help=f"{version} release .tar.gz",
        )
        if index >= first:
            parser.add_argument(
                f"--{flag}-sha256", help=f"trusted digest for the {version} target"
            )
    args = vars(parser.parse_args(argv))
    previous = []
    for index, (version, flag) in enumerate(flags.items()):
        archive, checksum = args[flag], args.get(flag + "_sha256")
        if archive is None:
            if checksum is not None:
                parser.error(f"--{flag}-sha256 requires --{flag}")
            continue
        if len(previous) != index:
            parser.error(f"--{flag} requires all earlier archives")
        if version in PINS and checksum is not None and checksum.lower() != PINS[version]:
            parser.error(f"{version} digest must match the pinned archive")
        previous.append((version, archive))
    target, candidate = previous.pop()
    flag = flags[target]
    checksum = args[flag + "_sha256"]
    if not checksum:
        parser.error(f"--{flag} requires --{flag}-sha256")
    if target == TARGET:
        # 0.3.8 was a local build. Require its own trusted digest rather
        # than deriving a pin from the input archive.
        prior = args["v038_sha256"]
        if not prior or len(prior) != 64 or any(c not in "0123456789abcdef" for c in prior.lower()):
            parser.error("--v040 requires a trusted --v038-sha256")
        previous[-1] = (*previous[-1], prior)
    return target, candidate, checksum, previous


def main():
    target, candidate, checksum, previous = parse_archives()
    os.umask(0o077)
    with tempfile.TemporaryDirectory(prefix="prokyon-rehearsal-") as temporary:
        work = Path(temporary)
        new = unpack(candidate, checksum, target, work)
        for version, archive, *provided in previous:
            old = unpack(archive, provided[0] if provided else PINS[version], version, work)
            count = rehearse(old, new, work / f"home-{version}")
            print(f"PASS {version} -> {target}: {count} entries restored by rollback")


if __name__ == "__main__":
    main()
