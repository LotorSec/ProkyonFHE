"""Exercise the Windows engine on Linux against a real gocryptfs mount.

From vault/ run python3 -IB windows/engine/linux_mount.py /absolute/path/to/gocryptfs
with the Go build toolchain available. This does not exercise the Windows GUI or NTFS.
"""

from pathlib import Path
import runpy
import secrets
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
# Use the same synthetic files, pinned mount and guarded teardown as the Mac drill.
interop = runpy.run_path(HERE.parents[1] / "macos/tests/interop.py")
check = interop["check"]


def exercise(helper, engine, xchacha):
    with interop["fixture"]() as root:
        password = secrets.token_urlsafe(32)
        parent = root / "parent"
        parent.mkdir(mode=0o700)
        source, result = root / "source", root / "result"
        source.mkdir(mode=0o700)
        result.mkdir(mode=0o700)
        for name, data in interop["FILES"].items():
            interop["local_write"](source / name, data)

        def run(action):
            check(not interop["mounts"](root), "fixture still mounted")
            subprocess.run([helper, action], input=password.encode(), cwd=root, timeout=60, check=True)

        if xchacha:
            cipher = parent / ".prokyon-vault"
            cipher.mkdir(mode=0o700)
            args = [engine, "-quiet", "-nosyslog", "-scryptn=17", "-xchacha", "-init", "--", cipher]
            with interop["start"](args, root) as process:
                try:
                    process.communicate(input=password.encode() + b"\n", timeout=60)
                    check(process.returncode == 0, "Linux initialization failed")
                finally:
                    interop["stop"](process)
        run("write" if xchacha else "create")
        with interop["mounted"](engine, parent, password) as view:
            for name, data in interop["FILES"].items():
                check((view / "Windows" / name).read_bytes() == data, "Linux read mismatch")
            (view / "Linux").mkdir()
            for name, data in interop["LINUX_FILES"].items():
                interop["local_write"](view / "Linux" / name, data)
        run("read")
        actual = {p.name: p.read_bytes() for p in result.iterdir()}
        check(actual == interop["LINUX_FILES"], "Windows engine read mismatch")
        print("XChaCha20-Poly1305" if xchacha else "AES-256-GCM",
              "Windows engine on Linux and Linux FUSE passed both directions")


if __name__ == "__main__":
    if len(sys.argv) != 2 or not Path(sys.argv[1]).is_absolute():
        raise SystemExit("Supply the absolute path of a trusted Linux gocryptfs executable.")
    with tempfile.TemporaryDirectory() as directory:
        binary = Path(directory) / "fixture"
        subprocess.run(["go", "build", "-mod=readonly", "-buildvcs=false", "-o", binary,
                        "testdata/mount.go"], cwd=HERE, check=True)
        for option in (False, True):
            exercise(binary, Path(sys.argv[1]), option)
