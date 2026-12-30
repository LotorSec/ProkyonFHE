#!/usr/bin/env python3
"""Linux age interoperability test. Only synthetic data in anonymous files."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import secrets
import select
import subprocess
import termios

ISOLATED = dict(cwd="/", env={})


def stage():
    fd = os.memfd_create("age-interop")
    os.fchmod(fd, 0o600)
    return os.fdopen(fd, "w+b", buffering=0)


def helper(path, mode, data, phrase):
    with stage() as source, stage() as target:
        source.write(data)
        source.seek(0)

        def map_descriptors():
            # The first two new fds are in ascending order, both >= 3.
            os.dup2(source.fileno(), 3)
            os.dup2(target.fileno(), 4)

        result = subprocess.run([path, mode], input=phrase, capture_output=True,
                                pass_fds=(3, 4), preexec_fn=map_descriptors,
                                timeout=90, check=True, **ISOLATED)
        target.seek(0)
        output = target.read()
        plain, cipher = (data, output) if mode == "seal" else (output, data)
        expected = f"{hashlib.sha256(plain).hexdigest()} {hashlib.sha256(cipher).hexdigest()}\n"
        if result.stdout != expected.encode("ascii"):
            raise RuntimeError(f"helper {mode} digest line mismatch")
        return output


def reference(cli, flag, data, phrase):
    prompts = [b"Enter passphrase:"] if flag == "-d" else [b"secure one):", b"Confirm passphrase:"]
    master, slave = os.openpty()
    with os.fdopen(master, "r+b", 0) as tty, os.fdopen(slave, "r+b", 0) as terminal, \
            stage() as source, stage() as target:
        settings = termios.tcgetattr(slave)
        settings[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, settings)
        source.write(data)
        source.seek(0)
        # Only the age CLI sees this private controlling terminal via /dev/tty.
        with subprocess.Popen([cli, flag], stdin=source, stdout=target, stderr=terminal,
                              start_new_session=True, preexec_fn=lambda: fcntl.ioctl(2, termios.TIOCSCTTY, 0),
                              **ISOLATED) as proc:
            terminal.close()
            try:
                for prompt in prompts:
                    received = b""
                    while prompt not in received:
                        if not select.select([tty], [], [], 15)[0]:
                            raise TimeoutError("age passphrase prompt timed out")
                        chunk = tty.read(1024)
                        if not chunk:
                            raise RuntimeError("age closed terminal early")
                        received += chunk
                    tty.write(phrase)
                if proc.wait(90) != 0:
                    raise RuntimeError(f"age {flag} failed with status {proc.returncode}")
            finally:
                if proc.poll() is None:
                    proc.kill()
        target.seek(0)
        return target.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("helper", type=Path)
    parser.add_argument("reference", type=Path, help="Local upstream age CLI built from v1.4.0")
    args = parser.parse_args()
    path = args.helper.resolve(strict=True)
    cli = args.reference.resolve(strict=True)
    plain = bytes(range(256)) * 32768 + bytes(range(37))
    phrase = secrets.token_hex(24).encode("ascii") + b"\n"
    print(f"Testing {path.name} with {len(plain):,} synthetic bytes")
    if reference(cli, "-d", helper(path, "seal", plain, phrase), phrase) != plain:
        raise RuntimeError("age decrypted bytes differ")
    print("PASS  helper seal -> age decrypt, exact bytes and both seal digests")
    if helper(path, "open", reference(cli, "-p", plain, phrase), phrase) != plain:
        raise RuntimeError("helper decrypted bytes differ")
    print("PASS  age encrypt -> helper open, exact bytes and both open digests")


if __name__ == "__main__":
    main()
