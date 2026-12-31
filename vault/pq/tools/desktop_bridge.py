"""Ephemeral owner session for the existing desktop. No filenames or secrets in RPC."""

import argparse
from contextlib import closing
from hashlib import sha256
import json
import os
import signal
import stat
import sys
import tempfile
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon.archive import Archive
from prokyon.broker import Broker, Source, fixture
from prokyon.compute import _NATIVE
from prokyon.consent import LIFETIME, MAX_JSON, MAX_ROWS
from prokyon.providers import require
from prokyon.transactions import Witness
from prokyon.vault import synthetic


REQUESTS = {
    "preview": b"sum",
    "preview-count": b"count",
    "preview-weighted": b"weighted",
    "preview-average": b"average",
}


def read_selection(fd):
    """Consume the single O_PATH descriptor supplied by the owner picker."""
    try:
        before = os.fstat(fd)
        require(stat.S_ISREG(before.st_mode) and 0 < before.st_size <= MAX_JSON)
        with open(f"/proc/self/fd/{fd}", "rb") as source:
            data = source.read(before.st_size + 1)
            after = os.fstat(source.fileno())
        require(os.path.samestat(before, after) and len(data) == before.st_size == after.st_size)
        require(before.st_mtime_ns == after.st_mtime_ns and before.st_ctime_ns == after.st_ctime_ns)
        return data
    finally:
        os.close(fd)


def integers(data):
    require(type(data) is bytes and 0 < len(data) <= MAX_JSON)
    values = json.loads(data.decode("utf-8"))
    require(type(values) is list and 8 <= len(values) <= MAX_ROWS)
    require(all(type(value) is int and 0 <= value <= 65535 for value in values))
    return values


def check_owner(owner, digest):
    """Execute through the checked descriptor, even if its path is replaced."""
    fd = owner.fileno()
    info = os.fstat(fd)
    require(os.path.samestat(info, _NATIVE.stat(follow_symlinks=False)))
    require(stat.S_ISREG(info.st_mode) and info.st_uid in (0, os.geteuid()))
    require(not info.st_mode & 0o022 and os.access(_NATIVE, os.X_OK))
    require(0 < info.st_size <= 32 << 20)
    require(sha256(os.pread(fd, info.st_size + 1, 0)).hexdigest() == digest)
    return Path(f"/proc/{os.getpid()}/fd/{fd}")


class Session:
    def __init__(self, base, binaries, *, owner_digest=None):
        self.base, self.binaries = base, binaries
        self.owner_digest = owner_digest
        self.owner = None
        self.phase = "empty"
        self.preview = ""
        self.released = False
        self.broker = None

    def close(self):
        if self.owner is not None:
            self.owner.close()

    def create(self, data):
        anchor, _, signer, self.devices, policy = synthetic()
        witness = Witness(self.base / "receipt", anchor, initialize=True)
        self.archive = Archive(self.base / "records", witness, initialize=True)
        self.archive.write(
            data,
            policy,
            signer,
            self.devices,
            name=b"numbers.json",
            media=b"application/json",
        )
        restored = self.archive.read(self.devices[0])
        require(restored.data == data)
        self.head = restored.view.head
        self.metrics = dict(
            generation=restored.view.generation.hex()[:12],
            bytes=len(data),
            stored=self.archive.store.path.stat().st_size + witness.path.stat().st_size,
            codec="Zstandard" if any(restored.codecs) else "Raw",
            pieces=9,
        )
        self.phase = "ready"

    def current(self):
        snapshot = self.archive.read(self.devices[0])
        v, a = snapshot.view, self.archive.anchor
        require(v.head == self.head and snapshot.media == b"application/json")
        rows = snapshot.data
        if self.owner_digest is not None:
            # Only the value column can be queried. The broker's other two
            # schema fields are unused by its fixed integer sum.
            rows = json.dumps(
                [dict(value=v, other=0, flag=0) for v in integers(rows)],
                separators=(",", ":"),
            ).encode()
        return Source(a.vault, a.file, v.generation, v.revision, v.epoch, rows)

    def step(self, action, *, selection=None):
        result = ""
        count_program = None
        if self.owner_digest is not None:
            if action == "import" and self.phase == "empty":
                fd = os.open(_NATIVE, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_NOCTTY)
                self.owner = os.fdopen(fd, "rb")
                count_program = check_owner(self.owner, self.owner_digest)
                data = read_selection(selection)
                count = len(integers(data))
                self.create(data)
                self.metrics["rows"] = count
                action = "preview"
            else:
                require(action in ("approve", "release", "revoke"))
        if action == "create" and self.phase == "empty":
            self.create(fixture(4096))
            note = (
                "Encrypted and verified locally. Closing the example discards its keys."
            )
        elif action == "verify" and self.phase == "ready":
            require(self.current().rows == fixture(4096))
            note = "The signed version and recovered document match the example."
        elif action == "recover" and self.phase == "ready":
            snap = self.archive.read(self.devices[1], (0, 2, 5, 7, 8))
            require(snap.view.head == self.head and snap.data == fixture(4096))
            note = "Recovered every byte with five pieces and the independent recovery key."
        elif action in REQUESTS and self.phase == "ready" and not self.released:
            if self.broker is None:
                self.broker = Broker(
                    self.base / "owner", self.current, bin_dir=self.binaries, count=count_program
                )
            self.handle = self.broker.request_assistant(REQUESTS[action])
            self.preview = self.broker.preview(self.handle)
            self.phase = "pending"
            note = "Review this one request before approving the calculation."
        elif action == "approve" and self.phase == "pending":
            if self.owner_digest is not None:
                check_owner(self.owner, self.owner_digest)
            self.broker.approve(self.handle)
            self.broker.evaluate(self.handle)
            self.phase = "approved"
            note = (
                "Encrypted calculation verified locally. The answer is still withheld."
            )
        elif action == "release" and self.phase == "approved":
            result = str(self.broker.release(self.handle, confirmed=True))
            self.released = True
            self.phase = "released"
            note = "Released once to this local session."
        elif action == "revoke" and self.phase in ("pending", "approved", "released"):
            if not self.released:
                self.broker.revoke(self.handle)
            self.preview = ""
            self.phase = "ready"
            note = "Answer cleared." if self.released else "Request revoked."
        else:
            raise ValueError("out of order")
        return dict(
            ok=True,
            state=self.phase,
            note=note,
            preview=self.preview,
            result=result,
            **self.metrics,
        )


def stop(*_):
    # Unwind the temporary directory on cancellation or an idle deadline.
    raise SystemExit


def main():
    os.umask(0o077)
    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGALRM, stop)
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin-dir", type=Path, required=True)
    parser.add_argument("--file-total-sha256")
    args = parser.parse_args()
    with (
        tempfile.TemporaryDirectory(prefix="pc1-") as tmp,
        closing(Session(Path(tmp), args.bin_dir, owner_digest=args.file_total_sha256)) as session,
    ):
        while line := sys.stdin.buffer.readline(256):
            try:
                require(line.endswith(b"\n"))
                action = json.loads(line)["action"]
                require(
                    type(action) is str
                    and line == b'{"action":"' + action.encode("ascii") + b'"}\n'
                )
                response = session.step(action, selection=3 if action == "import" else None)
                if session.phase == "pending":
                    signal.alarm(LIFETIME)
                elif session.phase == "ready":
                    signal.alarm(0)
            except Exception:
                print(
                    json.dumps(
                        dict(
                            ok=False,
                            note=(
                                "Check the integer file and the local CPU helper. No answer released."
                                if args.file_total_sha256 is not None
                                else "The operation could not be verified. The example was closed."
                            ),
                        )
                    ),
                    flush=True,
                )
                return
            print(json.dumps(response), flush=True)


if __name__ == "__main__":
    main()
