"""Local owner demonstration. No file/path/recipient arguments or remote I/O."""

import argparse
import signal
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from cryptography.hazmat.primitives.asymmetric import mldsa

from .consent import OPERATION, Recipient, Release, synthetic_cases
from .providers import ZERO, require
from .transactions import Store, Vault, Witness
from .vault import change, clock, pack, seal, synthetic


def run(directory, review=False):
    if review:
        require(
            sys.stdin.isatty() and sys.stdout.isatty(),
            "Review needs an interactive terminal",
        )
    anchor, _, writer, devices, policy = synthetic()
    store = Store(directory / "storage", initialize=True)
    witness = Witness(directory / "witness", anchor, initialize=True)
    vault = Vault(anchor, store, witness)
    rows, cutoff, reference = next(synthetic_cases())
    payload = pack(b"example", b"invoices/v1", rows)
    first = seal(anchor, policy, writer, payload)
    head = vault.commit(first, ZERO, devices, review_by=clock() + 86400)
    require(vault.read(devices[1]) == payload)
    print("Verified a synthetic file with the separate recovery credential.")
    second = change(anchor, first, head, devices[0], policy, writer, "rekey")
    vault.commit(second, head, devices, review_by=clock() + 86400)
    require(vault.read(devices[1]) == payload and first.fragments != second.fragments)
    print("Verified a new generation and retained the earlier encrypted copy.")
    recipient = Recipient(directory / "receiver")
    service = Release(
        directory / "private",
        lambda handle: vault.invoices(devices[0], handle),
        recipient,
        signer=mldsa.MLDSA87PrivateKey.generate(),
    )
    job = service.assistant.request(
        anchor.file, OPERATION, cutoff, recipient.fingerprint
    )
    preview = service.preview(job)
    require(preview.count == reference)
    if review:
        print(preview.render())
        print("Only the synthetic count goes to the local simulated recipient.")
        if (
            input("Type SEND to approve one delivery, or press Enter to deny. ")
            == "SEND"
        ):
            service.approve(preview)
            require(service.deliver(job) and not service.deliver(job))
            require(recipient.inbox == {job: reference})
            print("One delivery verified. Retry did not send another answer.")
            return
    service.deny(job)
    require(not recipient.inbox)
    print("No approval. Nothing delivered.")


if __name__ == "__main__":
    # Let an ordinary termination request unwind the temporary directories.
    signal.signal(signal.SIGTERM, lambda signum, _frame: sys.exit(128 + signum))
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--review", action="store_true", help="Preview and decide interactively"
    )
    args = parser.parse_args()
    print("Synthetic, single-writer lab. All devices are simulated on this computer.")
    with TemporaryDirectory() as tmp:
        run(Path(tmp), args.review)
