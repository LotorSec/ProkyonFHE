"""Compiled synthetic provider registry. No code or provider paths from data."""

from __future__ import annotations

import os
import subprocess
from contextlib import contextmanager
from dataclasses import dataclass
from functools import lru_cache
from hashlib import sha384
from types import MappingProxyType
from typing import Protocol

import cbor2
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hpke
from cryptography.hazmat.primitives.asymmetric import mldsa, mlkem
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

MAGIC = b"PQL1"
MAX = 64 << 20
ZERO = bytes(48)
LEGACY, CURRENT, HQC_DISABLED = 768, 1024, 9001
AES, MLDSA, SLH, HKDF512, RS = 1, 2, 3, 4, 5


class Refused(ValueError):
    """A closed failure. Never include private input in messages."""


def require(test, reason="invalid record"):
    if not test:
        raise Refused(reason)


def fixed(data, n):
    require(type(data) is bytes and len(data) == n)
    return data


def integer(value, low=0, high=2**63 - 1):
    require(type(value) is int and low <= value <= high)
    return value


def array(value, n):
    require(type(value) is list and len(value) == n)
    return value


def encode(obj):
    return cbor2.dumps(obj, canonical=True)


def decode(raw, bound=128 << 10):
    require(type(raw) is bytes and 0 < len(raw) <= bound)
    try:
        obj = cbor2.loads(
            raw, max_depth=12, allow_indefinite=False, allow_duplicate_keys=False
        )

        def check(item):
            if type(item) is list:
                require(len(item) <= 32)
                for sub in item:
                    check(sub)
            elif type(item) is not bytes:
                integer(item)

        check(obj)
        require(encode(obj) == raw)
        return obj
    except Exception:
        raise Refused("non-canonical record") from None


def message(domain, *items):
    return encode([MAGIC, domain, *items])


def digest(domain, *items):
    return sha384(message(domain, *items)).digest()


class Encryption(Protocol):
    def encrypt(self, nonce: bytes, data: bytes, aad: bytes) -> bytes: ...
    def decrypt(self, nonce: bytes, data: bytes, aad: bytes) -> bytes: ...


class Delivery(Protocol):
    def encrypt(self, key, recipient, *, info: bytes) -> bytes: ...
    def decrypt(self, envelope, device, *, info: bytes) -> bytes: ...


class Derivation(Protocol):
    def select(self, identifier: int) -> hpke.KDF: ...


class Signature(Protocol):
    def sign(self, data: bytes) -> bytes: ...


class Recovery(Protocol):
    def split(self, data: bytes) -> tuple: ...
    def join(self, shards, size: int) -> bytes: ...


class KeyStorage(Protocol):
    """Owner-only recovery provider. Never obtain the raw private key."""

    @property
    def record(self) -> list: ...
    def verify(self, anchor, package, expected) -> None: ...
    def restore(self, anchor, package, expected) -> bytes: ...


class Storage(Protocol):
    def stage(self, prepared, expected, txid, *, view, review_by): ...
    def load(self, head): ...


class Authorization(Protocol):
    def approve(self, preview): ...
    def deliver(self, job: bytes) -> bool: ...


class Computation(Protocol):
    def __call__(self, bits, *, enabled: bool = False) -> int: ...


class SuiteKDF:
    """HKDF is invoked only inside the maintained HPKE implementation."""

    @staticmethod
    def select(identifier):
        require(integer(identifier) == HKDF512)
        return hpke.KDF.HKDF_SHA512


class Policy:
    profiles = MappingProxyType(
        {
            LEGACY: (
                hpke.KEM.MLKEM768,
                mlkem.MLKEM768PrivateKey,
                mlkem.MLKEM768PublicKey,
                1184,
                1136,
            ),
            CURRENT: (
                hpke.KEM.MLKEM1024,
                mlkem.MLKEM1024PrivateKey,
                mlkem.MLKEM1024PublicKey,
                1568,
                1616,
            ),
        }
    )

    @classmethod
    def resolve(cls, profile, purpose, epoch, deadline, now, *, drill=False):
        require(integer(profile) in cls.profiles and integer(epoch, 1) >= 1)
        require(integer(now) < integer(deadline, 1), "policy expired")
        require(purpose in ("issue", "open", "migrate"))
        require(
            profile == CURRENT or (epoch == 1 and (purpose == "migrate" or drill)),
            "legacy profile unavailable",
        )
        return hpke.Suite(
            cls.profiles[profile][0], SuiteKDF.select(HKDF512), hpke.AEAD.AES_256_GCM
        )

    @staticmethod
    def cipher(identifier, key):
        require(integer(identifier) == AES)
        return AESGCM(fixed(key, 32))


@dataclass(frozen=True, repr=False)
class Device:
    role: bytes
    profile: int
    private: object

    @classmethod
    def generate(cls, role, profile=CURRENT):
        require(role in (b"owner", b"recovery") and profile in Policy.profiles)
        return cls(role, profile, Policy.profiles[profile][1].generate())

    @property
    def record(self):
        raw = self.private.public_key().public_bytes_raw()
        return [digest(b"device", self.profile, raw), self.role, self.profile, raw]


def verify_daily(public, signature, data):
    try:
        mldsa.MLDSA87PublicKey.from_public_bytes(fixed(public, 2592)).verify(
            fixed(signature, 4627), data
        )
    except (ValueError, InvalidSignature):
        raise Refused("owner signature") from None


@contextmanager
def memory_file(data):
    fd = os.memfd_create("pql-test", os.MFD_CLOEXEC)
    try:
        require(os.write(fd, data) == len(data))
        os.lseek(fd, 0, 0)
        yield fd
    finally:
        os.close(fd)


def openssl(*args, data=None, fds=()):
    proc = subprocess.run(
        ["/usr/bin/openssl", *args],
        input=data,
        capture_output=True,
        pass_fds=fds,
        timeout=40,
        env={"LC_ALL": "C"},
    )
    require(proc.returncode == 0, "policy signature provider")
    return proc.stdout


def fd_path(fd):
    return f"/proc/self/fd/{fd}"


class OfflineRoot:
    """In-memory simulation only. The normal vault reader receives public DER."""

    def __init__(self):
        self._der = openssl(
            "genpkey", "-algorithm", "SLH-DSA-SHA2-256s", "-outform", "DER"
        )
        self.public = openssl(
            "pkey", "-inform", "DER", "-pubout", "-outform", "DER", data=self._der
        )

    def sign(self, data):
        with memory_file(self._der) as key, memory_file(data) as src:
            return fixed(
                openssl(
                    "pkeyutl",
                    "-sign",
                    "-rawin",
                    "-inkey",
                    fd_path(key),
                    "-in",
                    fd_path(src),
                    fds=(key, src),
                ),
                29792,
            )


@lru_cache(maxsize=16)
def verify_root(public, signature, data):
    # Only successful exact triples are cached. Epoch and deadline checks run every time.
    fixed(signature, 29792)
    require(
        len(public) < 256
        and b"SLH-DSA-SHA2-256s"
        in openssl(
            "pkey", "-pubin", "-inform", "DER", "-text_pub", "-noout", data=public
        )
    )
    with (
        memory_file(public) as key,
        memory_file(signature) as sig,
        memory_file(data) as src,
    ):
        openssl(
            "pkeyutl",
            "-verify",
            "-pubin",
            "-rawin",
            "-inkey",
            fd_path(key),
            "-sigfile",
            fd_path(sig),
            "-in",
            fd_path(src),
            fds=(key, sig, src),
        )
    return True
