"""One-shot synthetic recovery worker. Optional local systemd credential broker."""

import ctypes
import os
import resource
import sys
from pathlib import Path
from secrets import token_bytes

from cryptography.hazmat.primitives.asymmetric import mlkem
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

# Isolated Python omits the calling directory. Select the package containing this
# trusted executable in both the uninstalled source tree and the installed wheel.
if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from prokyon import tpm
from prokyon.custody import _LIMIT, _SIZE, _TPM, _VERSION, _pin
from prokyon.providers import (
    AES,
    CURRENT,
    Device,
    array,
    decode,
    digest,
    encode,
    fixed,
    message,
    require,
)
from prokyon.storage import Fragment
from prokyon.vault import Anchor, Package, verify_copy


def _context(anchor, record):
    _pin(record)
    return message(
        b"recovery-seed",
        _VERSION,
        AES,
        fixed(anchor.vault, 16),
        fixed(anchor.file, 16),
        anchor.fingerprint,
        record,
    )


def _hardware_context(anchor, record):
    _pin(record)
    return digest(
        b"recovery-tpm/v1", anchor.vault, anchor.file, anchor.fingerprint, record
    )


def _dispatch(action, anchor, key, args):
    hardware = key == _TPM
    if not hardware:
        cipher = AESGCM(fixed(key, 32))
    if action == b"enroll":
        array(args, 0)
        device = Device.generate(b"recovery")
        if hardware:
            identity = _hardware_context(anchor, device.record)
            sealed = tpm.seal(identity, device.private.private_bytes_raw())
            return [device.record, sealed]
        nonce = token_bytes(12)
        encrypted = cipher.encrypt(
            nonce,
            fixed(device.private.private_bytes_raw(), 64),
            _context(anchor, device.record),
        )
        return [device.record, _VERSION + nonce + encrypted]

    require(action in (b"check", b"verify", b"restore"))
    record, sealed, *extra = array(args, 2 if action == b"check" else 5)
    if hardware:
        seed = tpm.unseal(_hardware_context(anchor, record), sealed)
    else:
        require(fixed(sealed, _SIZE).startswith(_VERSION))
        seed = cipher.decrypt(sealed[4:16], sealed[16:], _context(anchor, record))
    private = mlkem.MLKEM1024PrivateKey.from_seed_bytes(fixed(seed, 64))
    device = Device(b"recovery", CURRENT, private)
    require(device.record == record)
    if action == b"check":
        return b""

    expected, metadata, parts = extra
    fragments = tuple(Fragment(*array(row, 2)) for row in array(parts, 5))
    payload = verify_copy(
        anchor, Package(metadata, fragments), device, fixed(expected, 48)
    )
    return payload if action == b"restore" else b""


def main():
    os.umask(0o077)
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    # Linux prctl(PR_SET_DUMPABLE, 0). Fail before reading the private pipe.
    require(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)
    request = sys.stdin.buffer.read(_LIMIT + 1)
    action, identity, key, args = array(decode(request, _LIMIT), 4)
    anchor = Anchor(*array(identity, 3))
    result = _dispatch(action, anchor, key, args)
    sys.stdout.buffer.write(encode([action, result]))
    sys.stdout.buffer.flush()


if __name__ == "__main__":
    try:
        main()
    except Exception:  # noqa: BLE001 - One error outcome at the process boundary.
        # Never send an exception, traceback, key material or partial plaintext.
        sys.exit(1)
