#!/usr/bin/env python3
"""Exercise a disposable Linux -> native macOS -> Linux round trip.

Only transfer the dedicated fixture directory. Its passphrase is public.
Never point this drill at a real vault. Use interop.py for the single-host test.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

from interop import check, fixture, local_write, mounted, start

# Public interoperability fixture, intentionally identical on both machines.
PUBLIC_LABEL = "Prokyon cross-device fixture v1"
MARKER = PUBLIC_LABEL.encode("ascii")
MESSAGE = "One two three — 東京\n".encode("utf-8")
ANSWER = "Four five six — café\n"


def linux(engine, target, prepare, xchacha=False):
    check(sys.platform == "linux", "Linux required")
    with fixture() as root:
        parent = root / "parent"
        parent.mkdir()
        cipher = parent / ".prokyon-vault"
        if prepare:
            target.mkdir(mode=0o700)
            cipher.mkdir()
            profile = ["-xchacha"] if xchacha else []
            with start([engine, "-quiet", "-nosyslog", "-scryptn=17", *profile, "-init", "--", cipher], root) as proc:
                proc.communicate(input=MARKER + b"\n", timeout=60)
                check(proc.returncode == 0, "fixture init failed")
            flags = json.loads((cipher / "gocryptfs.conf").read_bytes())["FeatureFlags"]
            check(("XChaCha20Poly1305" in flags) == xchacha and ("GCMIV128" in flags) != xchacha,
                  "wrong vault profile")
            with mounted(engine, parent, PUBLIC_LABEL) as view:
                (view / "Documents").mkdir()
                local_write(view / "Documents/linux.txt", MESSAGE)
            shutil.copytree(cipher, target / cipher.name)
            local_write(target / "PUBLIC-TEST-ONLY", MARKER)
        else:
            check((target / "PUBLIC-TEST-ONLY").read_bytes() == MARKER, "fixture marker missing")
            shutil.copytree(target / cipher.name, cipher, symlinks=True)
            with mounted(engine, parent, PUBLIC_LABEL) as view:
                check((view / "Documents/linux.txt").read_bytes() == MESSAGE, "Linux original changed")
                check((view / "Documents/mac.txt").read_bytes() == ANSWER.encode(), "Mac reply mismatch")


def respond(helper, target):
    check((target / "PUBLIC-TEST-ONLY").read_bytes() == MARKER, "fixture marker missing")
    path = target / "linux-export.txt"
    requests = [
        dict(op="open", parent=str(target), password=PUBLIC_LABEL),
        dict(op="export", dir=["Documents"], name="linux.txt", path=str(path)),
        dict(op="write", dir=["Documents"], name="mac.txt", text=ANSWER),
    ]
    stream = b"".join(json.dumps(req).encode() + b"\n" for req in requests)
    result = subprocess.run([helper], input=stream, stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL, timeout=60, check=True)
    lines = result.stdout.splitlines()
    check(len(lines) == 3 and all(json.loads(line)["ok"] is True for line in lines), "helper response")
    check(path.read_bytes() == MESSAGE, "Linux fixture mismatch")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=["prepare", "respond", "verify"])
    parser.add_argument("binary", type=Path, help="gocryptfs for prepare/verify, app helper for respond")
    parser.add_argument("fixture_folder", type=Path)
    parser.add_argument("--xchacha", action="store_true", help="prepare an XChaCha20-Poly1305 vault")
    args = parser.parse_args()
    if args.xchacha and args.mode != "prepare":
        parser.error("--xchacha only applies to prepare")
    os.umask(0o077)
    binary = args.binary.resolve(strict=True)
    target = args.fixture_folder.resolve()
    if args.mode == "respond":
        respond(binary, target)
    else:
        linux(binary, target, args.mode == "prepare", args.xchacha)
    print("PASS public fixture", args.mode)
