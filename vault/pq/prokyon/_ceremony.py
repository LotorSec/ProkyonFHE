"""Ephemeral initial policy signer. No durable enrollment or arbitrary messages."""

import ctypes
import os
import resource
import socket
import sys
from pathlib import Path
from types import SimpleNamespace

from cryptography.hazmat.primitives.asymmetric import mldsa

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon.ceremony import _LIFETIME, _POLICY_LIMIT, _REQUEST_LIMIT, _records
from prokyon.providers import OfflineRoot, array, decode, encode, fixed, require
from prokyon.vault import Anchor, authorize, clock


def main(channel):
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    require(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)  # Linux PR_SET_DUMPABLE
    channel.settimeout(60)
    root = OfflineRoot()
    require(channel.send(root.public) == len(root.public))
    raw = channel.recv(_REQUEST_LIMIT + 1)
    vault, file, public, rows = array(decode(raw, _REQUEST_LIMIT), 4)
    anchor = Anchor(fixed(vault, 16), fixed(file, 16), root.public)
    signer = mldsa.MLDSA87PublicKey.from_public_bytes(fixed(public, 2592))
    devices = [SimpleNamespace(record=row) for row in _records(rows)]
    start = clock()
    policy = authorize(
        anchor,
        root,
        SimpleNamespace(public_key=lambda: signer),
        devices,
        1,
        start=start,
        deadline=start + _LIFETIME,
    )
    reply = encode(policy)
    require(len(reply) <= _POLICY_LIMIT and channel.send(reply) == len(reply))


if __name__ == "__main__":
    try:
        with socket.socket(fileno=int(sys.argv[1])) as channel:
            main(channel)
    except Exception:  # noqa: BLE001 - one failure outcome at the IPC boundary.
        # One failure status. No child tracebacks, provider output or retry.
        sys.exit(1)
