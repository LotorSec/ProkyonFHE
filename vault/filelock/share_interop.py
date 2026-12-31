#!/usr/bin/env python3
"""Check recipient sharing against the local upstream age CLI, using synthetic files only."""
import argparse
import fcntl
import hashlib
import os
from pathlib import Path
import secrets
import select
import subprocess
import tempfile
import termios


def stage(data=b""):
    fd = os.memfd_create("share-interop")
    os.fchmod(fd, 0o600)
    file = os.fdopen(fd, "w+b", buffering=0)
    file.write(data)
    file.seek(0)
    return file


def helper(binary, action, line, data=b"", key=b""):
    with stage(data) as source, stage() as dest, stage(key) as private:
        # Keep only the selected inbound descriptors, pre-mapped for the helper.
        def prepare():
            os.dup2(source.fileno(), 3)
            os.dup2(dest.fileno(), 4)
            if action == "receive":
                os.dup2(private.fileno(), 5)

        result = subprocess.run([binary, action], input=line, capture_output=True, cwd="/", env={},
                                pass_fds=(3, 4, 5) if action == "receive" else (3, 4),
                                preexec_fn=prepare, timeout=60, check=True)
        source.seek(0)
        dest.seek(0)
        first, second = source.read(), dest.read()
        if action == "receive":
            first, second = second, first
        verification = f"{hashlib.sha256(first).hexdigest()} {hashlib.sha256(second).hexdigest()}\n"
        if result.stdout != verification.encode("ascii") or result.stderr:
            raise RuntimeError("invalid helper response")
        return first, second


def decrypt_cli(binary, identity_path, ciphertext, phrase):
    master, slave = os.openpty()
    with os.fdopen(master, "r+b", 0) as tty, os.fdopen(slave, "r+b", 0) as terminal, \
            stage(ciphertext) as source, stage() as dest:
        settings = termios.tcgetattr(slave)
        settings[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, settings)
        with subprocess.Popen([binary, "-d", "-i", identity_path], cwd="/", env={},
                              stdin=source, stdout=dest, stderr=terminal, start_new_session=True,
                              preexec_fn=lambda: fcntl.ioctl(2, termios.TIOCSCTTY, 0)) as proc:
            terminal.close()
            try:
                received = b""
                while b"Enter passphrase for identity file" not in received:
                    if not select.select([tty], [], [], 15)[0]:
                        raise TimeoutError("age prompt timed out")
                    block = tty.read(1024)
                    if not block:
                        raise RuntimeError("age closed terminal early")
                    received += block
                tty.write(phrase)
                if proc.wait(60) != 0:
                    raise RuntimeError("age rejected encrypted identity or package")
            finally:
                if proc.poll() is None:
                    proc.kill()
        dest.seek(0)
        return dest.read()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("helper", type=Path)
    parser.add_argument("reference", type=Path)
    args = parser.parse_args()
    binary = args.helper.resolve(strict=True)
    cli = args.reference.resolve(strict=True)
    data = bytes(range(256)) * 4097
    phrase = secrets.token_hex(24).encode("ascii") + b"\n"
    public, identity = helper(binary, "identity", phrase)
    with tempfile.TemporaryDirectory() as root:
        private_path = Path(root) / "Prokyon-private.identity"
        public_path = Path(root) / "Prokyon-public.txt"
        private_path.write_bytes(identity)
        private_path.chmod(0o600)
        public_path.write_bytes(public)
        _, package = helper(binary, "share", public, data)
        if decrypt_cli(cli, private_path, package, phrase) != data:
            raise RuntimeError("upstream age decryption mismatch")
        print(f"PASS  Prokyon → age with encrypted identity, {len(data)} exact bytes")
        encrypted = subprocess.run([cli, "-R", public_path], input=data, capture_output=True,
                                   cwd="/", env={}, check=True, timeout=60).stdout
        if helper(binary, "receive", phrase, encrypted, identity)[0] != data:
            raise RuntimeError("Prokyon decryption mismatch")
        print(f"PASS  age → Prokyon with public key file, {len(data)} exact bytes")


if __name__ == "__main__":
    main()
