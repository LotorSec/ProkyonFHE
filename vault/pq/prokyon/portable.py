"""One immutable PC1 generation with two separately encrypted, portable receipts.

The desktop owns file selection and publication. The helper only receives
pinned descriptors. User input is never opened as a SQLite database.
"""

import ctypes
import errno
import os
import resource
import stat
import sys
from dataclasses import dataclass
from hashlib import sha256, sha384
from pathlib import Path
from secrets import token_bytes
from tempfile import TemporaryDirectory

from cryptography.hazmat.primitives.asymmetric import mldsa, mlkem
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.hazmat.primitives.kdf.argon2 import Argon2id

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon import touch
from prokyon.archive import Archive, CHUNK, POSITIONS
from prokyon.providers import (
    CURRENT, MAX, Device, OfflineRoot, array, decode, encode, fixed, integer, require,
)
from prokyon.transactions import Witness, database
from prokyon.vault import Anchor, authorize

FILE_MAGIC = b"Prokyon-PC1\x00\x01"
KEY_MAGIC = b"Prokyon-Key\x00\x01"
MAX_FILE = 128 << 20
MAX_KEY = 4096
# Single, write-once policy. No signing key survives issuance. The ordinary
# current-time policy checks remain in force, including on recovery.
DEADLINE = 253402300799
ROLES = (b"owner", b"recovery")


@dataclass(frozen=True)
class Receipt:
    anchor: Anchor
    head: bytes
    path: Path  # Logical placement of the separate, in-memory witness.

    def current(self):
        return self.head

    def has_head(self, head):
        return self.head == head


def _cipher(password, salt):
    # RFC 9106, section 7.4, second recommended profile. Parameters are fixed
    # by the credential version and cannot be supplied by a file.
    kdf = Argon2id(salt=salt, length=32, iterations=3, lanes=4, memory_cost=65536)
    return AESGCM(kdf.derive(password))


def _credential(password, anchor, head, device, width, hashes, *, magic=KEY_MAGIC):
    salt, nonce = token_bytes(16), token_bytes(12)
    prefix = magic + salt + nonce
    payload = encode([
        anchor.vault, anchor.file, anchor.root, head, device.role,
        fixed(device.private.private_bytes_raw(), 64), width, hashes,
    ])
    if magic == touch.MAGIC:
        require(device.role == b"owner")
        payload = touch.protect(payload, prefix)
    elif magic == touch.VERIFIED_MAGIC:
        require(device.role == b"owner")
        payload = touch.protect_verified(payload, prefix)
    credential = prefix + _cipher(password, salt).encrypt(nonce, payload, prefix)
    require(len(credential) <= MAX_KEY)
    return credential


def _unlock(password, credential, directory, *, magic=KEY_MAGIC, slot=None):
    n = len(magic)
    require(credential.startswith(magic) and n + 44 <= len(credential) <= MAX_KEY)
    salt, nonce = credential[n:n + 16], credential[n + 16:n + 28]
    payload = _cipher(password, salt).decrypt(nonce, credential[n + 28:], credential[:n + 28])
    if magic == touch.MAGIC:
        payload = touch.recover(payload, credential[:n + 28])
    elif magic == touch.VERIFIED_MAGIC:
        payload = touch.recover_verified(payload, credential[:n + 28], slot=slot)
    vault, file, root, head, role, seed, width, hashes = array(decode(payload, MAX_KEY), 8)
    require(magic not in (touch.MAGIC, touch.VERIFIED_MAGIC) or role == b"owner")
    require(role in ROLES and type(root) is bytes and 0 < len(root) < 256)
    anchor = Anchor(fixed(vault, 16), fixed(file, 16), root)
    receipt = Receipt(anchor, fixed(head, 48), directory / "receipt")
    private = mlkem.MLKEM1024PrivateKey.from_seed_bytes(fixed(seed, 64))
    integer(width, 1, (MAX_FILE - len(FILE_MAGIC)) // 9)
    return receipt, Device(role, CURRENT, private), width, array(hashes, 9)


def _position(db, head, i):
    meta, index = db.execute(
        "SELECT meta,data FROM copies WHERE head=? AND idx=?", (head, i)
    ).fetchone()
    chunks = db.execute("SELECT id,data FROM chunks WHERE idx=? ORDER BY id", (i,)).fetchall()
    pages = [chunks[j:j + 32] for j in range(0, len(chunks), 32)]
    return encode([meta, index, pages])


def _import_position(db, head, i, position):
    # Only decode a position after checking its authenticated receipt hash.
    meta, index, pages = array(decode(position, MAX_FILE // 9), 3)
    require(type(meta) is bytes and type(index) is bytes)
    require(type(pages) is list and len(pages) <= (MAX // CHUNK) // 32)
    db.execute("INSERT INTO copies VALUES(?,?,?,?)", (head, i, meta, index))
    for page in pages:
        require(type(page) is list and page)
        for item in page:
            identifier, data = array(item, 2)
            require(type(data) is bytes and 0 < len(data) <= (CHUNK + 20) // 5)
            db.execute("INSERT INTO chunks VALUES(?,?,?)", (fixed(identifier, 16), i, data))


def _check_passwords(passwords):
    require(len(passwords) == 2 and passwords[0] != passwords[1])
    for password in passwords:
        require(15 <= len(password.decode("utf-8")) and len(password) <= 255 and password.strip())


def protect(data, passwords):
    """Legacy writer, retained only for format compatibility tests."""
    require(type(data) is bytes and len(data) <= MAX)
    _check_passwords(passwords)
    root = OfflineRoot()
    anchor = Anchor(token_bytes(16), token_bytes(16), root.public)
    signer = mldsa.MLDSA87PrivateKey.generate()
    devices = tuple(Device.generate(role) for role in ROLES)
    policy = authorize(anchor, root, signer, devices, 1, deadline=DEADLINE)
    with TemporaryDirectory() as tmp:
        witness = Witness(Path(tmp) / "owner", anchor, initialize=True)
        archive = Archive(Path(tmp) / "store", witness, initialize=True)
        archive.write(data, policy, signer, devices, name=b"document")
        head = witness.current()
        with database(archive.store.path) as db:
            parts = [_position(db, head, i) for i in POSITIONS]
    width = len(parts[0])
    require(all(len(part) == width for part in parts))
    require(len(FILE_MAGIC) + 9 * width <= MAX_FILE)
    hashes = [sha384(part).digest() for part in parts]
    keys = tuple(
        _credential(password, anchor, head, device, width, hashes)
        for password, device in zip(passwords, devices, strict=True)
    )
    return FILE_MAGIC + b"".join(parts), keys


def recover(blob, credential, password, *, complete=False):
    require(blob.startswith(FILE_MAGIC) and len(blob) <= MAX_FILE)
    with TemporaryDirectory() as tmp:
        receipt, device, width, hashes = _unlock(password, credential, Path(tmp))
        require(len(blob) == len(FILE_MAGIC) + 9 * width)
        archive = Archive(Path(tmp) / "store", receipt, initialize=True)
        valid = []
        with database(archive.store.path, write=True) as db:
            for i in POSITIONS:
                start = len(FILE_MAGIC) + i * width
                part = blob[start:start + width]
                if sha384(part).digest() == fixed(hashes[i], 48):
                    _import_position(db, receipt.head, i, part)
                    valid.append(i)
        require(len(valid) >= (9 if complete else 5))
        snapshot = archive.read(device, tuple(valid))
        view = snapshot.view
        require(view.revision == view.epoch == 1 and view.policy[0][4] == DEADLINE)
        require(len(view.envelopes) == 2 and all(row[2] == CURRENT for row in view.envelopes))
        return snapshot.data


def _read(fd, limit):
    info = os.fstat(fd)
    require(stat.S_ISREG(info.st_mode) and 0 <= info.st_size <= limit)
    with os.fdopen(fd, "rb", closefd=False) as stream:
        stream.seek(0)
        data = stream.read(info.st_size + 1)
    require(len(data) == info.st_size)
    return data


def _check_output(fd):
    info = os.fstat(fd)
    require(stat.S_ISREG(info.st_mode) and info.st_uid == os.getuid())
    require(not info.st_nlink and not info.st_size and stat.S_IMODE(info.st_mode) == 0o600)


def _stage(fd, data):
    _check_output(fd)
    with os.fdopen(fd, "wb", closefd=False) as stream:
        require(stream.write(data) == len(data))
        stream.flush()
        os.fsync(fd)
    stored = _read(fd, len(data))
    require(stored == data)
    return stored


def main():
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    require(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)
    require(len(sys.argv) == 2)
    action = sys.argv[1]
    seal = action in ("seal", "seal-touch", "seal-verified")
    require(seal or action in ("open", "check-recovery"))
    raw = sys.stdin.buffer.read(513)
    require(raw.endswith(b"\n") and len(raw) <= 512)
    passwords = raw[:-1].split(b"\n")
    require(len(passwords) == (2 if seal else 1))
    for password in passwords:
        require(0 < len(password) <= 255 and b"\r" not in password and b"\0" not in password)
    from prokyon.streaming import Progress, open_file, seal_file

    progress = Progress()
    progress(1, 0)
    if seal:
        hashes = seal_file(3, 4, (5, 6), passwords, progress, hardware=action == "seal-touch",
                           verified=action == "seal-verified")
    elif action == "open" and os.pread(5, len(KEY_MAGIC), 0) == KEY_MAGIC:
        # Only v1 permits this bounded, whole-file compatibility path.
        blob = _read(3, MAX_FILE)
        plain = recover(blob, _read(5, MAX_KEY), passwords[0])
        progress(5, 700000)
        _stage(4, plain)
        hashes = sha256(plain).hexdigest(), sha256(blob).hexdigest()
        progress(5, 800000)
    else:
        hashes = open_file(3, 4, 5, passwords[0], progress,
                           recovery_only=action == "check-recovery")
    print(*hashes)


if __name__ == "__main__":
    try:
        main()
    except touch.TouchPolicy:
        sys.exit(5)
    except touch.TouchUnavailable:
        sys.exit(4)
    except OSError as exc:
        sys.exit(3 if exc.errno in (errno.ENOSPC, errno.EDQUOT, errno.EFBIG) else 2)
    except Exception:
        # No filenames, data, passphrases or tracebacks on diagnostic channels.
        sys.exit(2)
