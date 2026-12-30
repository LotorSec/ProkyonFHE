"""A single, ephemeral SLH-DSA policy enrollment for synthetic PQL1 vaults."""

import socket
import subprocess
import sys
from contextlib import contextmanager
from pathlib import Path
from threading import Lock

from cryptography.hazmat.primitives.asymmetric import mldsa

from .providers import (
    CURRENT,
    Policy,
    Refused,
    array,
    decode,
    digest,
    encode,
    fixed,
    integer,
    openssl,
    require,
)
from .vault import Anchor, clock, policy_at

_LIFETIME = 86400
_POLICY_LIMIT = 40 << 10
_REQUEST_LIMIT = 8 << 10


def _records(rows):
    """Validate and snapshot exactly two public enrollment rows."""
    records = []
    for row in array(rows, 2):
        pin, role, profile, public = array(row, 4)
        require(type(role) is bytes and role in (b"owner", b"recovery"))
        require(integer(profile) == CURRENT)
        _, _, recipient, size, _ = Policy.profiles[CURRENT]
        fixed(public, size)
        require(fixed(pin, 48) == digest(b"device", CURRENT, public))
        try:
            recipient.from_public_bytes(public)
        except ValueError:
            raise Refused("invalid recipient key") from None
        records.append([pin, role, profile, public])
    require(records[0][0] != records[1][0] and records[0][1] != records[1][1])
    return sorted(records)


def _accept(anchor, request, policy, earliest):
    """Verify the SLH-DSA signature and the exact scope requested by the owner."""
    now = clock()
    body = policy_at(anchor, policy, now, "issue", False)
    require(body[2] == 1 and earliest <= body[3] <= now)
    require(body[4] == body[3] + _LIFETIME)
    require(body[:2] + body[6:] == request)
    return policy


class _Enrollment:
    def __init__(self, anchor, channel, worker):
        self._anchor = anchor
        self._channel = channel
        self._worker = worker
        self._used = Lock()

    @property
    def public(self):
        return self._anchor.root

    def authorize(self, signer, devices):
        """Even an unsuccessful attempt consumes this one-use capability."""
        require(self._used.acquire(blocking=False), "ceremony already consumed")
        try:
            require(isinstance(signer, mldsa.MLDSA87PrivateKey))
            require(isinstance(devices, (list, tuple)) and len(devices) == 2)
            rows = _records([d.record for d in devices])
            public = fixed(signer.public_key().public_bytes_raw(), 2592)
            request = [self._anchor.vault, self._anchor.file, public, rows]
            raw = encode(request)
            require(len(raw) <= _REQUEST_LIMIT)
            earliest = clock()
            require(self._channel.send(raw) == len(raw))
            reply = self._channel.recv(_POLICY_LIMIT + 1)
            require(self._worker.wait(timeout=5) == 0 and not self._channel.recv(1))
            return _accept(
                self._anchor, request, decode(reply, _POLICY_LIMIT), earliest
            )
        except (OSError, subprocess.SubprocessError, AttributeError):
            raise Refused("policy enrollment failed") from None
        finally:
            self._channel.close()


@contextmanager
def ceremony(vault_id, file_id):
    """Yield the public root before recovery enrollment, then sign once and exit."""
    fixed(vault_id, 16)
    fixed(file_id, 16)
    try:
        client, server = socket.socketpair(type=socket.SOCK_SEQPACKET)
    except OSError:
        raise Refused("policy worker unavailable") from None
    with client, server:
        client.settimeout(60)
        try:
            worker = subprocess.Popen(
                [
                    sys.executable,
                    "-I",
                    "-B",
                    str(Path(__file__).resolve().with_name("_ceremony.py")),
                    str(server.fileno()),
                ],
                close_fds=True,
                pass_fds=(server.fileno(),),
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                cwd="/",
                env={"LC_ALL": "C"},
            )
        except (OSError, subprocess.SubprocessError):
            raise Refused("policy worker unavailable") from None
        with worker:
            server.close()
            try:
                try:
                    public = client.recv(256)
                    require(0 < len(public) < 256, "policy worker unavailable")
                    args = ("pkey", "-pubin", "-inform", "DER")
                    require(
                        openssl(*args, "-pubout", "-outform", "DER", data=public)
                        == public
                    )
                    require(
                        b"SLH-DSA-SHA2-256s"
                        in openssl(*args, "-text_pub", "-noout", data=public)
                    )
                except (OSError, subprocess.SubprocessError):
                    raise Refused("policy worker unavailable") from None
                yield _Enrollment(Anchor(vault_id, file_id, public), client, worker)
            finally:
                client.close()
                try:
                    worker.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    worker.kill()
                    worker.wait()
