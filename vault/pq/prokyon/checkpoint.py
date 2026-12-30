"""Opt-in signed, challenge-bound checkpoint service for the PQL1 laboratory.

A trusted launcher supplies the witness credential and an independent restart
receipt. Only public metadata and queries cross the vault client interface.
The dedicated socket has one trusted writer. There is no network listener.
"""

import os
import socket
import subprocess
import sys
from contextlib import contextmanager
from pathlib import Path
from secrets import token_bytes
from threading import Lock

from .providers import (
    ZERO,
    Refused,
    array,
    decode,
    digest,
    encode,
    fixed,
    integer,
    message,
    require,
    verify_daily,
)
from .transactions import private, transaction_id

BOUND = 192 << 10
GENESIS = [0, ZERO, ZERO, 0, ZERO, ZERO, ZERO]
CURRENT, TRANSACTION, HISTORY, PUBLISH = 0, 1, 2, 3


def binding(anchor, public):
    return digest(
        b"witness-enrollment/v1",
        fixed(anchor.vault, 16),
        fixed(anchor.file, 16),
        anchor.fingerprint,
        fixed(public, 2592),
    )


def receipt_fields(raw, enrollment, public):
    """Verify a receipt against a separately provisioned identity, without freshness."""
    body, signature = array(decode(raw, 8192), 2)
    enrolled, fields, prior = array(body, 3)
    require(enrolled == enrollment)
    verify_daily(public, signature, message(b"witness-receipt/v1", body))
    revision, head, manifest, epoch, policy, previous, tx = array(fields, 7)
    integer(revision)
    integer(epoch)
    for value in (head, manifest, policy, previous, tx, prior):
        fixed(value, 48)
    if revision == 0:
        require(fields == GENESIS and prior == ZERO)
    else:
        require(1 <= epoch <= revision and head != ZERO and prior != ZERO)
        require(tx == transaction_id(previous, head))
    return fields, prior


def send_frame(channel, value):
    data = encode(value)
    require(len(data) <= BOUND)
    channel.sendall(len(data).to_bytes(4, "big") + data)


def _read(channel, length):
    data = bytearray()
    while len(data) < length:
        part = channel.recv(length - len(data))
        require(part, "witness disconnected")
        data.extend(part)
    return bytes(data)


def receive_frame(channel):
    length = int.from_bytes(_read(channel, 4), "big")
    return decode(_read(channel, integer(length, 1, BOUND)), BOUND)


def answer_message(enrollment, nonce, request, receipt, result):
    return message(
        b"witness-answer/v1",
        enrollment,
        fixed(nonce, 32),
        digest(b"witness-query/v1", request),
        receipt,
        result,
    )


class SignedWitness:
    """An authenticated session. No administrative credential is kept on the client."""

    def __init__(self, path, anchor, public, channel):
        self.path, self.anchor = path, anchor
        self._public, self._channel = public, channel
        self._enrollment = binding(anchor, public)
        self._lock = Lock()
        self._last = None
        self._owner_pin = None
        self._frozen_receipt = None

    def _accept(self, nonce, query, response):
        raw, result, signature = array(response, 3)
        verify_daily(
            self._public,
            signature,
            answer_message(self._enrollment, nonce, query, raw, result),
        )
        fields, _ = receipt_fields(raw, self._enrollment, self._public)
        if self._frozen_receipt is not None:
            require(raw == self._frozen_receipt, "offline receipt changed")
        if self._last:
            revision, prior = self._last
            require(
                fields[0] > revision or (fields[0] == revision and raw == prior),
                "checkpoint regressed or changed",
            )
        if self._owner_pin is not None:
            self._owner_pin.observe(raw)
        self._last = (fields[0], raw)
        return raw, fields, result

    def _ask(self, query):
        with self._lock:
            nonce = token_bytes(32)
            try:
                send_frame(self._channel, [nonce, query])
                reply = receive_frame(self._channel)
                require(reply != [], "witness refused request")
                return self._accept(nonce, query, reply)
            except OSError:
                self._channel.close()
                raise Refused("witness unavailable") from None

    def checkpoint(self):
        """The administrator must retain the latest receipt outside the rollback domain."""
        return self._ask([CURRENT])[0]

    def current(self):
        return self._ask([CURRENT])[1][1]

    def committed(self, tx):
        found = self._ask([TRANSACTION, fixed(tx, 48)])[2]
        return (fixed(found, 48),) if found != b"" else None

    def has_head(self, head):
        return integer(self._ask([HISTORY, fixed(head, 48)])[2], 0, 1) == 1

    def _check_receipt_media(self, *peers):
        if self._owner_pin is not None:
            return self._owner_pin.check_placement(*peers)

    def _commit(self, expected, view, tx, *, metadata):
        require(self._frozen_receipt is None, "read-only receipt session")
        if self._owner_pin is not None:
            self._owner_pin.reserve(expected, view.head)
        _, fields, _ = self._ask([PUBLISH, expected, tx, metadata])
        require(fields[1] == view.head and fields[6] == tx)


@contextmanager
def serve(
    directory, anchor, signer, *, initialize=False, checkpoint=None, pending=None
):
    """Trusted local launcher. Reopening always needs the exact independent receipt.

    After loss of an acknowledgment, 'pending' is the previously authorized
    successor head held by the owner, never a value discovered in a backup.
    """
    require(type(initialize) is bool and initialize == (checkpoint is None))
    if pending is not None:
        require(not initialize and fixed(pending, 48) != ZERO)
    public = signer.public_key().public_bytes_raw()
    enrollment = binding(anchor, public)
    if not initialize:
        receipt_fields(checkpoint, enrollment, public)
    directory = Path(directory)
    require(initialize or directory.is_dir(), "witness missing")
    path = private(directory).resolve() / "authority.sqlite"
    require(not path.is_symlink() and (initialize or path.is_file()), "witness missing")
    client, server = socket.socketpair()
    with client, server:
        client.settimeout(20)
        with subprocess.Popen(
            [
                sys.executable,
                "-I",
                "-B",
                str(Path(__file__).with_name("_authority.py")),
                str(server.fileno()),
            ],
            pass_fds=(server.fileno(),),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            env={"LC_ALL": "C"},
        ) as worker:
            server.close()
            try:
                session = SignedWitness(path, anchor, public, client)
                try:
                    send_frame(
                        client,
                        [
                            os.fsencode(path),
                            [anchor.vault, anchor.file, anchor.root],
                            fixed(signer.private_bytes_raw(), 32),
                            checkpoint or b"",
                            pending or b"",
                        ],
                    )
                except OSError:
                    raise Refused("witness startup failed") from None
                session.current()
                yield session
            finally:
                client.close()
                try:
                    worker.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    worker.kill()
                    worker.wait()
