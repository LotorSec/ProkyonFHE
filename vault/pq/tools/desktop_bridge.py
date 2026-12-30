"""Ephemeral owner session for the existing desktop. No filenames or secrets in RPC."""

import argparse
import json
import os
import sys
import tempfile
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon.archive import Archive
from prokyon.broker import Broker, Source, fixture
from prokyon.providers import require
from prokyon.transactions import Witness
from prokyon.vault import synthetic


REQUESTS = {
    "preview": b"sum",
    "preview-count": b"count",
    "preview-weighted": b"weighted",
    "preview-average": b"average",
}


class Session:
    def __init__(self, base, binaries):
        self.base, self.binaries = base, binaries
        self.phase = "empty"
        self.preview = ""
        self.released = False
        self.broker = None

    def create(self):
        anchor, _, signer, self.devices, policy = synthetic()
        witness = Witness(self.base / "receipt", anchor, initialize=True)
        self.archive = Archive(self.base / "records", witness, initialize=True)
        data = fixture(4096)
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
        return Source(a.vault, a.file, v.generation, v.revision, v.epoch, snapshot.data)

    def step(self, action):
        result = ""
        if action == "create" and self.phase == "empty":
            self.create()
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
                    self.base / "owner", self.current, bin_dir=self.binaries
                )
            self.handle = self.broker.request_assistant(REQUESTS[action])
            self.preview = self.broker.preview(self.handle)
            self.phase = "pending"
            note = "Review this one request before approving the calculation."
        elif action == "approve" and self.phase == "pending":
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


def main():
    os.umask(0o077)
    parser = argparse.ArgumentParser()
    parser.add_argument("--bin-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="pc1-") as tmp:
        session = Session(Path(tmp), args.bin_dir)
        while line := sys.stdin.buffer.readline(256):
            try:
                require(line.endswith(b"\n"))
                action = json.loads(line)["action"]
                require(
                    type(action) is str
                    and line == b'{"action":"' + action.encode("ascii") + b'"}\n'
                )
                response = session.step(action)
            except Exception:
                print(
                    json.dumps(
                        dict(
                            ok=False,
                            note="The operation could not be verified. The example was closed.",
                        )
                    ),
                    flush=True,
                )
                return
            print(json.dumps(response), flush=True)


if __name__ == "__main__":
    main()
