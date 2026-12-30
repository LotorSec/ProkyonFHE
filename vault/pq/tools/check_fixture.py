"""Check the frozen PQL1 genesis fixture, using only public material.

This reader deliberately accepts just the two-device ML-KEM-1024 fixture.
The root fingerprint and head digest below were recorded at creation. There
is no dependency on the writer, cbor2, PyCA, a witness or a private key.
"""

from dataclasses import dataclass
from hashlib import sha384
from itertools import combinations
import json
import os
from pathlib import Path
import subprocess

import cbor
import zfec

FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"
VAULT = bytes(range(16))
FILE = bytes(range(16, 32))
AS_OF = 1_800_000_000  # Frozen verification time, never a live freshness decision.
SLH_SPKI = bytes.fromhex("3050300b0609608648016503040318034100")
ML_SPKI = bytes.fromhex("30820a32300b060960864801650304031303820a2100")
ROOT_PIN = bytes.fromhex("bf350b534e82a684706e0374e48570742dac418d5b56fcf52703c4394b800f2336eded9c9a0c74ee094af94226d39f1d")
HEAD_PIN = bytes.fromhex("00591288044c6c18b1371cb95085b1294f263f4844c7b0504cbaf036ea982c8a38a43c8d80f0d2a84edd332aeb21e681")


class Rejected(ValueError):
    """Generic rejection, with no data from the record."""


def _check(condition):
    if not condition:
        raise Rejected("public fixture rejected")


def _items(value, count):
    _check(type(value) is list and len(value) == count)
    return value


def _octets(value, size):
    _check(type(value) is bytes and len(value) == size)
    return value


def canonical(raw):
    """Bound structures before cbor's general-purpose decoder sees them."""
    _check(type(raw) is bytes and 0 < len(raw) <= 128 * 1024)
    cursor = 0

    def scan(depth):
        nonlocal cursor
        _check(depth <= 12 and cursor < len(raw))
        kind, n = divmod(raw[cursor], 32)
        cursor += 1
        _check(kind in (0, 2, 4) and n <= 27)
        if n >= 24:
            width = 1 << (n - 24)
            _check(cursor + width <= len(raw))
            n = int.from_bytes(raw[cursor:cursor + width], "big")
            cursor += width
        if kind == 0:
            _check(n < 1 << 63)
        elif kind == 2:
            _check(n <= len(raw) - cursor)
            cursor += n
        else:
            _check(n <= 32)
            for _ in range(n):
                scan(depth + 1)

    scan(1)
    _check(cursor == len(raw))
    value = cbor.loads(raw)
    _check(cbor.dumps(value) == raw)
    return value


def _frame(label, *values):
    return cbor.dumps([b"PQL1", label, *values])


def _id(label, *values):
    return sha384(_frame(label, *values)).digest()


def _signed(pair, domain, key, signature_size):
    """Verify SLH-DSA or ML-DSA public DER via the OpenSSL CLI."""
    body, proof = _items(pair, 2)
    _octets(proof, signature_size)
    with (
        os.fdopen(os.memfd_create("fixture-proof"), "w+b") as sig,
        os.fdopen(os.memfd_create("fixture-message"), "w+b") as msg,
    ):
        sig.write(proof)
        msg.write(_frame(domain, body))
        sig.seek(0)
        msg.seek(0)
        status = subprocess.run(
            ["/usr/bin/openssl", "pkeyutl", "-verify", "-rawin", "-pubin",
             "-keyform", "DER", "-inkey", "/dev/stdin",
             "-sigfile", f"/proc/self/fd/{sig.fileno()}",
             "-in", f"/proc/self/fd/{msg.fileno()}"],
            input=key, pass_fds=(sig.fileno(), msg.fileno()), env={"LC_ALL": "C"},
            capture_output=True, timeout=30,
        )
        _check(status.returncode == 0)
    return body


@dataclass(frozen=True, repr=False)
class Checked:
    head: bytes
    content_id: bytes
    ciphertext: bytes
    subsets: int


def _recover(shards, catalogue, header, content_id):
    size = header[7] + 16
    width = (size + 4) // 5
    blocks = []
    for index, entry in enumerate(_items(shards, 9)):
        number, data = _items(entry, 2)
        _check(number == index)
        blocks.append(_octets(data, width))
    expected = [[i, _id(b"part", content_id, i, block)] for i, block in enumerate(blocks)]
    _check(catalogue == expected)
    systematic = b"".join(blocks[:5])
    _check(systematic[size:] == bytes(5 * width - size))
    ciphertext = systematic[:size]
    _check(_id(b"content", header, ciphertext) == content_id)
    decoder = zfec.Decoder(5, 9)
    checked = 0
    for indexes in combinations(range(9), 5):
        restored = decoder.decode([blocks[i] for i in indexes], list(indexes))
        _check(b"".join(restored) == systematic)
        checked += 1
    _check(checked == 126)
    return ciphertext, checked


def check(root, metadata, shard_bundle):
    """Authenticate the complete frozen record. Never unwrap or decrypt."""
    _check(_octets(root, 82).startswith(SLH_SPKI) and _id(b"root", root) == ROOT_PIN)
    magic, flags, policy, manifest, head = _items(canonical(metadata), 5)
    _check(magic == b"PQL1" and flags == 0)
    cert = _items(_signed(policy, b"policy", root, 29792), 8)
    vault, file, epoch, start, end, algorithms, public, devices = cert
    _check((vault, file, epoch) == (VAULT, FILE, 1))
    _check(type(start) is int and type(end) is int and start <= AS_OF < end)
    _check(algorithms == [1, 4, 2, 3, 5])
    daily = ML_SPKI + _octets(public, 2592)
    for row in _items(devices, 2):
        pin, role, profile, raw = _items(row, 4)
        _check(profile == 1024 and role in (b"owner", b"recovery"))
        _check(pin == _id(b"device", profile, _octets(raw, 1568)))
    _check(devices[0][0] < devices[1][0] and devices[0][1] != devices[1][1])

    record = _items(_signed(manifest, b"manifest", daily, 4627), 11)
    header, content, codec, size, catalogue, wraps, revision, version, pid, sid, prior = record
    _check((codec, revision, version, prior) == (5, 1, epoch, bytes(48)))
    _check(pid == _id(b"policy-id", policy) and sid == _id(b"signer", public))
    _check(_items(header, 8)[:4] == [b"PQL1", VAULT, FILE, 0])
    generation = _octets(header[4], 16)
    _check(header[5] == 1)
    _octets(header[6], 12)
    _check(type(header[7]) is int and header[7] <= 64 << 20 and size == header[7] + 16)
    _octets(content, 48)
    for recipient, envelope in zip(devices, _items(wraps, 2), strict=True):
        _check(_items(envelope, 4)[:3] == recipient[:3])
        _octets(envelope[3], 1616)

    state = _signed(head, b"head", daily, 4627)
    objects = [[FILE, revision, generation, _id(b"manifest-id", manifest)]]
    _check(state == [VAULT, epoch, pid, _id(b"devices", devices), objects, sid, bytes(48)])
    head_id = _id(b"head-id", head)
    _check(head_id == HEAD_PIN)
    ciphertext, count = _recover(canonical(shard_bundle), catalogue, header, content)
    return Checked(head_id, content, ciphertext, count)


def read_fixture():
    with (
        (FIXTURES / "root.der").open("rb") as root,
        (FIXTURES / "wire.cbor").open("rb") as wire,
        (FIXTURES / "shards.cbor").open("rb") as shards,
    ):
        return check(root.read(83), wire.read(131073), shards.read(131073))


if __name__ == "__main__":
    try:
        checked = read_fixture()
    except (OSError, ValueError, subprocess.SubprocessError):
        raise SystemExit("public fixture check failed") from None
    print(json.dumps({
        "codec": f"cbor {cbor.__version__}", "verified_signatures": 3,
        "verified_five_shard_sets": checked.subsets, "decryption": False,
    }))
