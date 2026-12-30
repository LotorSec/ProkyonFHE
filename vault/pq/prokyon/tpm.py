"""User-scoped systemd credentials with a mandatory TPM2 and pinned SRK.

Only the recovery worker invokes these functions. A non-root CLI may delegate
key selection to the broker. Check the actual authenticated format, not argv.
"""

import base64
import binascii
import subprocess

from .providers import Refused, array, decode, encode, fixed, require

# v262 creds-util.h, HOST_AND_TPM2_HMAC_[WITH_PK_]SCOPED_PINNED_SRK.
_PROFILES = (
    bytes.fromhex("2a1f877a4275431ab3f9ed1f5d8f6601"),
    bytes.fromhex("16e492949f94400286758f94b7c52bc7"),
)
LIMIT = 16 << 10
_FORMAT = b"PQT1"


def checked(blob):
    """Pre-filter only. The credential service must still authenticate the blob."""
    require(
        type(blob) is bytes and 16 < len(blob) <= LIMIT and blob[:16] in _PROFILES,
        "user-scoped TPM2 credential required",
    )
    return blob


def _run(context, command, data):
    name = "prokyon-recovery-" + fixed(context, 48).hex()
    options = ["--with-key=host+tpm2"] if command == "encrypt" else ["--refuse-null"]
    try:
        result = subprocess.run(
            [
                "/usr/bin/systemd-creds",
                "--user",
                "--no-ask-password",
                "--newline=no",
                "--name=" + name,
                *options,
                command,
                "-",
                "-",
            ],
            cwd="/",
            env={"LC_ALL": "C"},
            input=data,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            check=False,
            close_fds=True,
            timeout=15,
        )
    except (OSError, subprocess.SubprocessError):
        raise Refused("TPM2 credential service unavailable") from None
    require(result.returncode == 0, "TPM2 credential operation refused")
    return result.stdout


def seal(context, seed):
    payload = encode([_FORMAT, fixed(context, 48), fixed(seed, 64)])
    raw = _run(context, "encrypt", payload)
    require(0 < len(raw) <= 2 * LIMIT)
    try:
        return checked(base64.b64decode(b"".join(raw.split()), validate=True))
    except binascii.Error:
        raise Refused("invalid TPM2 credential") from None


def unseal(context, blob):
    data = _run(context, "decrypt", base64.b64encode(checked(blob)))
    version, identity, seed = array(decode(data, 256), 3)
    require(version == _FORMAT and identity == context)
    return fixed(seed, 64)
