#!/usr/bin/env python3
"""Linux interop drill. Usage: python3 interop.py HELPER GOCRYPTFS

Both executables must run on Linux. This exercises the shared Go helper,
not the macOS GUI. Exit 77 means the Linux FUSE comparison was unavailable.
"""

import argparse
import filecmp
from contextlib import contextmanager
import json
import os
from pathlib import Path
import secrets
import shutil
import signal
import subprocess
import sys
import tempfile
import time


class Failure(Exception):
    """Only fixed, non-sensitive diagnostics belong in this exception."""


def check(condition, message):
    if not condition:
        raise Failure(message)


def mounts(root):
    # All mount points we create have fixed ASCII components below /tmp.
    # Read the kernel table rather than relying on directory existence.
    lines = Path("/proc/self/mountinfo").read_bytes().splitlines()
    check(lines, "mount state unavailable")
    base = os.fsencode(root)
    result = []
    for line in lines:
        fields = line.split()
        if fields[4] == base or fields[4].startswith(base + b"/"):
            split = fields.index(b"-", 6)
            result.append((fields[4], fields[split + 1], fields[split + 2]))
    return result


@contextmanager
def fixture():
    root = Path(tempfile.mkdtemp(prefix="prokyon-interop-", dir="/tmp"))
    try:
        yield root
    finally:
        check(not mounts(root), "fixture still mounted, cleanup refused")
        # Never recurse into the mount point, even after a failed startup.
        view = root / "view"
        if view.exists():
            view.rmdir()
        shutil.rmtree(root)


def start(args, root, *, replies=False):
    env = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "HOME": str(root),
           "TMPDIR": str(root), "XDG_RUNTIME_DIR": str(root)}
    return subprocess.Popen(args, cwd=root, env=env, stdin=subprocess.PIPE,
                            stdout=subprocess.PIPE if replies else subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL)


def stop(proc):
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)


@contextmanager
def session(helper, parent, password, *, initialize=False):
    check(not mounts(parent.parent), "helper requested while mounted")
    with start([helper], parent.parent, replies=True) as proc:
        def call(op, *, expected=True, **values):
            request = json.dumps({"op": op, **values}, ensure_ascii=False).encode("utf-8")
            signal.alarm(60)
            try:
                proc.stdin.write(request + b"\n")
                proc.stdin.flush()
                reply = json.loads(proc.stdout.readline(1 << 20))
            finally:
                signal.alarm(0)
            check(isinstance(reply, dict) and reply.get("ok") is expected,
                  "unexpected helper result for " + op)
            return reply

        try:
            call("init" if initialize else "open", parent=str(parent), password=password)
            if initialize:
                check(proc.wait(timeout=10) == 0, "init did not exit locked")
            yield call
            proc.stdin.close()
            check(proc.wait(timeout=10) == 0, "helper did not close cleanly")
        finally:
            stop(proc)


@contextmanager
def mounted(engine, parent, password):
    root = parent.parent
    view = root / "view"
    check(not mounts(root), "unexpected fixture mount")
    view.mkdir(mode=0o700)
    tag = "ProkyonInterop-" + secrets.token_hex(8)
    expected = [(os.fsencode(view), b"fuse.gocryptfs", tag.encode())]
    args = [engine, "-fg", "-quiet", "-nosyslog", "-noexec", "-nosuid", "-nodev",
            "-fsname", tag, "--", parent / ".prokyon-vault", view]
    with start(args, root) as proc:
        try:
            proc.stdin.write(password.encode() + b"\n")
            proc.stdin.close()
            deadline = time.monotonic() + 60
            while not mounts(root):
                check(proc.poll() is None, "gocryptfs mount failed")
                check(time.monotonic() < deadline, "gocryptfs mount timed out")
                time.sleep(0.05)
            # Pin the FUSE root. A disappearing mount must never redirect a
            # plaintext write into the directory underneath it.
            fd = os.open(view, os.O_DIRECTORY | os.O_NOFOLLOW)
            try:
                check(mounts(root) == expected and os.fstat(fd).st_dev != root.stat().st_dev,
                      "unexpected mount identity")
                yield Path("/proc/self/fd") / str(fd)
                check(mounts(root) == expected, "mount changed during verification")
            finally:
                os.close(fd)
        finally:
            try:
                if mounts(root) == expected:
                    status = subprocess.run(["/usr/bin/fusermount3", "-u", "--", view],
                                            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                            stderr=subprocess.DEVNULL, timeout=15)
                    check(status.returncode == 0, "unmount failed")
                    check(proc.wait(timeout=15) == 0, "gocryptfs did not exit cleanly")
            finally:
                stop(proc)
    check(not mounts(root), "unmount not confirmed")
    view.rmdir()


TEXT = "Résumé — 東京\nSecond line\n"
FILES = {"empty.bin": b"", "blocks.bin": bytes(range(256)) * 8192 + b"tail",
         "café-東京.txt": TEXT.encode("utf-8")}
LINUX_FILES = {**FILES, "blocks.bin": b"Linux" + FILES["blocks.bin"],
               "café-東京.txt": ("Linux\n" + TEXT).encode("utf-8")}
NESTED = "旅行"


def local_write(path, data):
    with path.open("xb") as stream:
        check(stream.write(data) == len(data), "short fixture write")
        stream.flush()
        os.fsync(stream.fileno())


def helper_write(call, scratch):
    folder = ["Documents", NESTED]
    call("mkdir", dir=[], name=folder[0])
    call("mkdir", dir=folder[:1], name=folder[1])
    for name, data in FILES.items():
        if name.endswith(".txt"):
            call("write", dir=folder, name=name, text=TEXT)
            call("write", dir=folder, name=name, text="replacement", expected=False)
        else:
            source = scratch / name
            local_write(source, data)
            call("import", dir=folder, name=name, path=str(source))
            call("import", dir=folder, name=name, path=str(source), expected=False)
            check(source.read_bytes() == data, "import modified source")


def helper_read(call, scratch, top, files):
    def listing(parts):
        entries = call("list", dir=parts).get("entries")
        check(isinstance(entries, list), "missing directory listing")
        by_name = {entry["name"]: entry for entry in entries}
        check(len(by_name) == len(entries), "duplicate listing entry")
        return by_name

    check(listing([])[top]["folder"] is True, "missing top-level folder")
    check(listing([top])[NESTED]["folder"] is True, "missing nested folder")
    folder = [top, NESTED]
    entries = listing(folder)
    check(entries.keys() == files.keys(), "unexpected file set")
    scratch.mkdir()
    occupied = scratch / "occupied"
    occupied.mkdir()
    for name, data in files.items():
        check(entries[name]["folder"] is False and entries[name]["size"] == len(data),
              "incorrect file type or plaintext length")
        if name.endswith(".txt"):
            note = call("read", dir=folder, name=name)
            check(note.get("text") == data.decode("utf-8"), "private note byte mismatch")
        target = scratch / name
        call("export", dir=folder, name=name, path=str(target))
        check(target.read_bytes() == data, "export byte mismatch")
        existing = occupied / name
        local_write(existing, b"keep existing")
        call("export", dir=folder, name=name, path=str(existing), expected=False)
        check(existing.read_bytes() == b"keep existing", "existing export changed")


def exercise(helper, engine, linux_first, xchacha=False):
    with fixture() as root:
        parent = root / "parent"
        parent.mkdir()
        password = secrets.token_urlsafe(32)
        cipher = parent / ".prokyon-vault"
        if linux_first:
            cipher.mkdir()
            profile = ["-xchacha"] if xchacha else []
            with start([engine, "-quiet", "-nosyslog", "-scryptn=17", *profile, "-init", "--", cipher], root) as proc:
                try:
                    proc.communicate(input=password.encode() + b"\n", timeout=60)
                    check(proc.returncode == 0, "Linux initialization failed")
                finally:
                    stop(proc)
        else:
            with session(helper, parent, password, initialize=True):
                pass
        check((cipher / "gocryptfs.conf").is_file() and (cipher / "gocryptfs.diriv").is_file(),
              "missing vault metadata")
        original = (cipher / "gocryptfs.conf").read_bytes()
        flags = json.loads(original)["FeatureFlags"]
        check(("XChaCha20Poly1305" in flags) == xchacha and ("GCMIV128" in flags) != xchacha,
              "wrong vault profile")
        with session(helper, parent, password) as call:
            helper_write(call, root)
            helper_read(call, root / "first-export", "Documents", FILES)
        with mounted(engine, parent, password) as view:
            created = view / "Documents" / NESTED
            check({p.name for p in created.iterdir()} == FILES.keys(), "Linux listing mismatch")
            other = view / "Archive" / NESTED
            other.mkdir(parents=True)
            for name, data in FILES.items():
                check((created / name).read_bytes() == data, "Linux read byte mismatch")
                local_write(other / name, LINUX_FILES[name])
        with session(helper, parent, password) as call:
            helper_read(call, root / "linux-export", "Archive", LINUX_FILES)
            helper_read(call, root / "second-export", "Documents", FILES)
        check((cipher / "gocryptfs.conf").read_bytes() == original, "vault profile changed")


def stream_limits(helper, engine):
    """Keep the 1 MiB text limit independent from the streaming file path."""
    with fixture() as root:
        parent = root / "parent"
        parent.mkdir()
        password = secrets.token_urlsafe(32)
        source, result = root / "source", root / "export"
        with source.open("xb") as out:
            for index in range(66):
                out.write(bytes([index]) * (1 << 20))
            out.write(b"x")
        with session(helper, parent, password, initialize=True):
            pass
        with session(helper, parent, password) as call:
            call("write", dir=[], name="limit.md", text="\t" * (1 << 20))
            call("write", dir=[], name="oversize.md", text="x" * ((1 << 20) + 1), expected=False)
            call("import", dir=[], name="large.bin", path=str(source))
            call("export", dir=[], name="large.bin", path=str(result))
        check(filecmp.cmp(source, result, shallow=False), "large export differs")
        with mounted(engine, parent, password) as view:
            check(filecmp.cmp(source, view / "large.bin", shallow=False), "large Linux read differs")
            check((view / "limit.md").read_bytes() == b"\t" * (1 << 20), "note boundary differs")
            check(not (view / "oversize.md").exists(), "oversize note created")


def timeout(_signum, _frame):
    raise Failure("helper protocol timed out")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("helper", type=Path)
    parser.add_argument("gocryptfs", type=Path)
    parser.add_argument("--large", action="store_true", help="also test a 66 MiB + 1 file and note bounds")
    args = parser.parse_args()
    os.umask(0o077)
    helper = args.helper.resolve()
    engine = args.gocryptfs.resolve()
    check(helper.is_file() and os.access(helper, os.X_OK), "helper unavailable")
    if (sys.platform != "linux" or not engine.is_file() or not os.access(engine, os.X_OK)
            or not os.access("/usr/bin/fusermount3", os.X_OK)
            or not os.access("/dev/fuse", os.R_OK | os.W_OK)):
        print("SKIP Linux interop requires gocryptfs, fusermount3 and accessible /dev/fuse")
        return 77
    signal.signal(signal.SIGALRM, timeout)
    for linux_first, xchacha in ((True, False), (False, False), (True, True)):
        exercise(helper, engine, linux_first, xchacha)
        print("PASS", "Linux-created" if linux_first else "helper-created",
              "XChaCha20-Poly1305" if xchacha else "AES-256-GCM",
              "vault, bidirectional FUSE and helper round trip")
    if args.large:
        stream_limits(helper, engine)
        print("PASS 66 MiB + 1 file and note boundaries")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except Failure as error:
        sys.exit("FAIL " + str(error))
    except Exception as error:
        # Never print child output, JSON, file names, passphrases or payloads.
        sys.exit("FAIL interop " + type(error).__name__)
