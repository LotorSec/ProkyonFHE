"""Trusted local owner broker for fixed computations on authenticated numeric rows.

Only request_assistant's *wire protocol* is for an untrusted caller. Never expose
the Broker object, native owners, authenticated reader or ledger to that caller.
"""

from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass
from datetime import UTC, datetime
from hashlib import sha384
import json
import math
import os
from pathlib import Path
from secrets import token_hex
import struct
import subprocess
from threading import Lock
import time

import cbor2
from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.mldsa import MLDSA87PrivateKey

from .compute import _NATIVE
from .consent import LIFETIME, MAX_JSON, MAX_ROWS, Refused, _opaque, _private_file, _require, _transaction

_CPU_DIR = Path(__file__).resolve().parents[2] / "build" / "cpu"
_CONTEXT = b"prokyon-owner-numeric-grant-v1"
_MIN_RELEASE = 8
_MAX_PENDING = 16
_TOLERANCE = 1e-6


@dataclass(frozen=True, slots=True, repr=False)
class Source:
    """The caller must enforce storage authentication and current-version policy."""

    vault: bytes
    file: bytes
    generation: bytes
    revision: int
    epoch: int
    rows: bytes


@dataclass(frozen=True, slots=True)
class _Spec:
    fields: tuple[str, ...]
    formula: str
    output: str
    budget: str | None = None
    weights: tuple[float, ...] = ()
    bias: float = 0.0

    def coefficients(self, n: int) -> tuple[float, ...]:
        return (1.0 / n,) if self.output == "mean" else self.weights


# A sum and an average disclose related information. They share one budget
# with weighted sums, even if access has been rewrapped under a newer key.
_OPS = {
    "count": _Spec(("flag",), "sum(flag)", "integer", "flags"),
    "sum": _Spec(("value",), "sum(value)", "integer", "values"),
    "select": _Spec(("value", "other", "flag"), "value if flag else other", "integer vector"),
    "average": _Spec(("value",), "mean(value)", "mean", "values"),
    "weighted": _Spec(("value", "other"), "sum(0.75 × value + 0.25 × other)",
                      "quarter units", "values", (0.75, 0.25)),
    "affine": _Spec(("value",), "0.5 × value + 1", "numeric vector", None, (0.5,), 1.0),
}


def fixture(n: int = 32) -> bytes:
    """Deterministic, bounded records suitable for both exact and CKKS jobs."""
    _require(type(n) is int and 0 < n <= MAX_ROWS)
    return json.dumps([
        {"value": (17*i + 7) % 101, "other": (37*i + 3) % 101, "flag": int(i % 3 == 0)}
        for i in range(n)
    ], separators=(",", ":")).encode()


def _object(pairs):
    result = dict(pairs)
    _require(len(result) == len(pairs))
    return result


def _rows(raw: bytes, spec: _Spec) -> list[dict[str, int]]:
    _require(type(raw) is bytes and len(raw) <= MAX_JSON)
    try:
        rows = json.loads(raw.decode("utf-8"), object_pairs_hook=_object)
    except (ValueError, RecursionError):
        raise Refused("invalid numeric records") from None
    _require(type(rows) is list and 0 < len(rows) <= MAX_ROWS)
    for row in rows:
        _require(type(row) is dict and row.keys() == {"value", "other", "flag"})
        for field, value in row.items():
            _require(type(value) is int and 0 <= value <= (1 if field == "flag" else 65535))
        if spec.coefficients(len(rows)):
            _require(all(row[field] <= 100 for field in spec.fields))
    return rows


def _run(program: Path, payload: bytes, *args: str) -> dict:
    """No inherited credentials, plaintext paths, caller switches or plaintext fallback."""
    try:
        done = subprocess.run(
            [program, *args], input=payload, capture_output=True, check=True,
            env={"OMP_NUM_THREADS": "1", "CUDA_VISIBLE_DEVICES": ""}, timeout=30,
        )
        _require(len(done.stdout) <= MAX_JSON)
        report = json.loads(done.stdout, object_pairs_hook=_object)
        _require(type(report) is dict)
        return report
    except (OSError, subprocess.SubprocessError, ValueError, RecursionError):
        raise Refused("local encrypted computation failed") from None


class _Cpu:
    """Run a local native owner. Its worker gets ciphertext and public material."""

    def __init__(self, bin_dir: Path, count: Path):
        self.bin_dir, self.count = bin_dir.absolute(), count.absolute()

    def checked(self, op: str, rows: list[dict[str, int]]):
        spec = _OPS[op]
        inputs = [[row[field] for field in spec.fields] for row in rows]
        if op in ("sum", "count"):
            values = [item[0] for item in inputs]
            if op == "sum":
                report = _run(self.count, struct.pack(f"<{len(values)}H", *values), "--sum-u16")
            else:
                report = _run(self.count, bytes(values))
            _require(type(report.get(op)) is int and report[op] == sum(values))
            return report[op], report

        selection = op == "select"
        job = ({"selections": inputs} if selection else
               {"inputs": inputs, "weights": spec.coefficients(len(rows)), "bias": spec.bias})
        program = self.bin_dir / ("prokyon-select" if selection else "prokyon-compute")
        report = _run(program, json.dumps(job, separators=(",", ":")).encode(), "--pipe-inline")
        values = report.get("values")
        _require(report.get("verified") is True and type(values) is list and len(values) == len(rows))
        if selection:
            _require(report.get("backend") == "bgv-cpu" and report.get("ninefold") is False)
            _require(all(type(x) is int and x == (r["value"] if r["flag"] else r["other"])
                         for x, r in zip(values, rows, strict=True)))
            return values, report

        _require(report.get("gpu") is False and report.get("remote") is False)
        # Each mean term is scaled under encryption. The owner checks each
        # slot and the final local sum, then removes approximation noise.
        _require(all(type(x) in (float, int) and -101 <= x <= 101 and
                     math.isfinite(x) for x in values))
        if op == "average":
            n = len(rows)
            _require(all(abs(x - r["value"] / n) < _TOLERANCE
                         for x, r in zip(values, rows, strict=True)))
            total = math.fsum(values)
            expected = sum(r["value"] for r in rows)
            _require(abs(total - expected / n) < _TOLERANCE and round(total * n) == expected)
            return round(total * n) / n, report
        # The remaining fixed transforms lie on an exact quarter-unit lattice.
        if op == "affine":
            quarters = [2*r["value"] + 4 for r in rows]
        else:
            quarters = [3*r["value"] + r["other"] for r in rows]
        _require(all(abs(x - q / 4) < _TOLERANCE
                     for x, q in zip(values, quarters, strict=True)))
        checked = [round(x * 4) / 4 for x in values]
        if op == "affine":
            return checked, report
        return math.fsum(checked), report


@dataclass(slots=True, repr=False)
class _Request:
    op: str
    issued: int
    start: float
    phase: str = "pending"
    scope: bytes = b""
    fingerprint: bytes = b""
    size: int = 0
    signature: bytes = b""
    answer: int | float | None = None


class Broker:
    """One trusted owner session. Pending approvals die with this object."""

    def __init__(
        self, private_dir: Path, read: Callable[[], Source], *,
        bin_dir: Path | None = None, count: Path | None = None,
        clock: Callable[[], float] = time.time,
    ):
        self._read, self._clock = read, clock
        self._cpu = _Cpu(bin_dir or _CPU_DIR, count or _NATIVE)
        self._lock = Lock()
        self._requests: dict[str, _Request] = {}
        self._signer = MLDSA87PrivateKey.generate()
        self._public = self._signer.public_key()
        self._recipient = f"local owner · UID {os.getuid()}"
        self._db = _private_file(private_dir, "numeric-consent.sqlite")
        with _transaction(self._db) as db:
            db.execute("""CREATE TABLE IF NOT EXISTS approvals(
                id TEXT PRIMARY KEY, scope BLOB NOT NULL, signature BLOB NOT NULL,
                session_key BLOB NOT NULL, state TEXT NOT NULL) STRICT""")
            db.execute("""CREATE TABLE IF NOT EXISTS releases(
                vault BLOB, file BLOB, generation BLOB, budget TEXT,
                job TEXT UNIQUE REFERENCES approvals(id), released INTEGER,
                PRIMARY KEY(vault, file, generation, budget)) STRICT""")

    def _now(self) -> int:
        now = self._clock()
        _require(type(now) in (int, float) and 0 <= now < 253402300799 - LIFETIME)
        return int(now)

    def _valid(self, req: _Request) -> bool:
        return (req.issued <= self._now() < req.issued + LIFETIME
                and time.monotonic() - req.start < LIFETIME)

    def _lookup(self, q: str, phase: str) -> _Request:
        _require(type(q) is str and len(q) == 32)
        req = self._requests.get(q)
        _require(req is not None and req.phase == phase and self._valid(req))
        return req

    def request_assistant(self, message: bytes) -> str:
        """Untrusted input is exactly one ASCII operation name. Returns an opaque handle."""
        _require(type(message) is bytes and len(message) <= 8 and message in
                 tuple(k.encode("ascii") for k, op in _OPS.items() if op.budget))
        return self.request(message.decode("ascii"))

    def request(self, op: str) -> str:
        """Trusted owner may also request local-only vectors. No storage read here."""
        _require(type(op) is str and op in _OPS)
        with self._lock:
            for q, req in tuple(self._requests.items()):
                if not self._valid(req):
                    self._close(q, req, "expired")
            _require(len(self._requests) < _MAX_PENDING)
            q = token_hex(16)
            self._requests[q] = _Request(op, self._now(), time.monotonic())
            return q

    def _current(self, q: str, req: _Request) -> Source:
        try:
            s = self._read()
        except Exception:
            raise Refused("current file unavailable") from None
        _require(type(s) is Source and _opaque(s.vault) and _opaque(s.file) and _opaque(s.generation))
        _require(all(type(i) is int and 0 < i < 2**63 for i in (s.revision, s.epoch)))
        spec = _OPS[req.op]
        _require(type(s.rows) is bytes and len(s.rows) <= MAX_JSON)
        # Always reauthenticate the current version and compare its bytes.
        # The full projection only needs parsing at preview and evaluation.
        digest = sha384(s.rows).digest()
        if req.phase == "pending":
            req.size = len(_rows(s.rows, spec))
        scope = cbor2.dumps([
            _CONTEXT, q, s.vault, s.file, s.generation, s.revision, s.epoch, req.op,
            spec.fields, spec.formula, spec.coefficients(req.size), spec.bias, spec.output, spec.budget,
            self._recipient, req.issued, req.issued + LIFETIME,
            int(spec.budget is not None and req.size >= _MIN_RELEASE),
        ], canonical=True)
        _require(self._valid(req))
        if req.phase == "pending":
            req.scope, req.fingerprint = scope, digest
        else:
            _require(scope == req.scope and digest == req.fingerprint)
        return s

    def preview(self, q: str) -> str:
        with self._lock:
            req = self._lookup(q, "pending")
            s = self._current(q, req)
            spec = _OPS[req.op]
            permitted = spec.budget and req.size >= _MIN_RELEASE
            limit = (f"One {spec.output} release to {self._recipient} after confirmation"
                     if permitted else "Owner preview only · release disabled")
            end = datetime.fromtimestamp(req.issued + LIFETIME, UTC).strftime("%H:%M:%S UTC")
            req.phase = "previewed"
            return (
                f"{spec.formula} · {req.size} rows · {', '.join(spec.fields)}\n"
                f"Vault {s.vault.hex()} · File {s.file.hex()}\n"
                f"Generation {s.generation.hex()} · Revision {s.revision} · Policy {s.epoch}\n"
                f"{limit} · Expires {end}"
            )

    def approve(self, q: str) -> None:
        with self._lock:
            req = self._lookup(q, "previewed")
            self._current(q, req)
            signature = self._signer.sign(req.scope, context=_CONTEXT)
            with _transaction(self._db) as db:
                _require(self._valid(req))
                db.execute("INSERT INTO approvals VALUES (?, ?, ?, ?, 'approved')",
                           (q, req.scope, signature, self._public.public_bytes_raw()))
            req.signature, req.phase = signature, "approved"

    def _transition(self, db, q: str, req: _Request, phase: str) -> None:
        try:
            self._public.verify(req.signature, req.scope, context=_CONTEXT)
        except InvalidSignature:
            raise Refused("invalid approval") from None
        changed = db.execute(
            """UPDATE approvals SET state=? WHERE id=? AND scope=? AND signature=?
               AND session_key=? AND state=?""",
            (phase, q, req.scope, req.signature, self._public.public_bytes_raw(), req.phase),
        )
        _require(changed.rowcount == 1 and (phase in ("revoked", "expired") or self._valid(req)))

    def evaluate(self, q: str) -> int | float | list:
        """Return a verified result to the trusted owner preview only."""
        with self._lock:
            req = self._lookup(q, "approved")
            rows = _rows(self._current(q, req).rows, _OPS[req.op])
            with _transaction(self._db) as db:
                self._transition(db, q, req, "running")
            req.phase = "running"
        # Leave the lock free so a concurrent revocation takes effect.
        try:
            result, _ = self._cpu.checked(req.op, rows)
            with self._lock:
                req = self._lookup(q, "running")
                self._current(q, req)
                with _transaction(self._db) as db:
                    self._transition(db, q, req, "checked")
                req.phase = "checked"
                if type(result) in (int, float):
                    req.answer = result
                return result
        except Exception:
            with self._lock:
                if q in self._requests:
                    self._close(q, req, "revoked")
            raise

    def _close(self, q: str, req: _Request, phase: str) -> None:
        del self._requests[q]
        if req.signature:
            with _transaction(self._db) as db:
                self._transition(db, q, req, phase)

    def revoke(self, q: str) -> None:
        with self._lock:
            _require(type(q) is str and q in self._requests)
            self._close(q, self._requests[q], "revoked")

    def release(self, q: str, *, confirmed: bool = False) -> int | float:
        """One separate owner decision. A committed release can never be replayed."""
        _require(confirmed is True)
        with self._lock:
            req = self._lookup(q, "checked")
            budget = _OPS[req.op].budget
            _require(budget is not None and req.answer is not None)
            with _transaction(self._db) as db:
                s = self._current(q, req)
                _require(req.size >= _MIN_RELEASE)
                receipt = db.execute(
                    "INSERT INTO releases VALUES (?, ?, ?, ?, ?, ?) ON CONFLICT DO NOTHING",
                    (s.vault, s.file, s.generation, budget, q, self._now()),
                )
                if receipt.rowcount != 1:
                    raise Refused("disclosure limit reached")
                self._transition(db, q, req, "released")
            del self._requests[q]
            _require(self._valid(req))
            return req.answer
