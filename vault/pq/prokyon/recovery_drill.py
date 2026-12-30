"""Run the complete local recovery rehearsal on disposable synthetic data only."""

import argparse
import ctypes
import json
import os
import resource
import shutil
import signal
import statistics
import sys
from contextlib import ExitStack
from hashlib import sha384
from pathlib import Path
from secrets import token_bytes
from tempfile import TemporaryDirectory
from time import perf_counter_ns

from cryptography.hazmat.primitives.asymmetric import mldsa

from .ceremony import ceremony
from .custody import RecoveryCustodian
from .owner_pin import guarded
from .providers import ZERO, Device, Refused, require
from .receipt_media import require_independent
from .receipts import confirmed, owner_code, receipted
from .recovery import RecoveryVault, restore_current
from .transactions import Store
from .vault import Anchor, clock, inspect, seal


def _session(
    directory, key, anchor, receipts, *, initialize=False, old=False, old_pin=False
):
    service = directory / ("earlier-service" if old else "service")
    owner = directory / ("earlier-pin" if old_pin else "pin")
    if receipts is None:
        return guarded(service, owner, anchor, key, initialize=initialize)
    if initialize:
        service.mkdir(mode=0o700)
        owner.mkdir(mode=0o700)
    return receipted(
        service, owner, anchor, key, receipts=receipts, initialize=initialize
    )


def _publish(directory, roots, key, wrap, report, receipts):
    start = perf_counter_ns()
    vid, fid = token_bytes(16), token_bytes(16)
    signer = mldsa.MLDSA87PrivateKey.generate()
    with ceremony(vid, fid) as root:
        anchor = Anchor(vid, fid, root.public)
        if wrap is None:
            backup = RecoveryCustodian.enroll_tpm(directory / "custody", anchor)
            blob = (backup.directory / "recovery.pqt").read_bytes()
            report["credential_profile_id"] = blob[:16].hex()
            report["credential_bytes"] = len(blob)
            report["tpm_sealed_at_rest"] = True
            report["unsealed_in_worker_memory"] = True
            report["hardware_attestation"] = False
        else:
            backup = RecoveryCustodian.enroll(directory / "custody", anchor, wrap)
        devices = (Device.generate(b"owner"), backup)
        policy = root.authorize(signer, devices)
    report["enrollment_ns"] = perf_counter_ns() - start
    store = Store(directory / "primary", initialize=True)
    with _session(directory, key, anchor, receipts, initialize=True) as witness:
        vault = RecoveryVault(anchor, store, witness, roots, same_host_drill=True)
        placement = vault.placement(backup)
        require(not placement.eligible)
        report["distinct_filesystems"] = placement.distinct_filesystems
        report["strict_refusal"] = list(placement.reasons)
        payload = token_bytes(1 << 20)
        expected = sha384(payload).digest()
        old = seal(anchor, policy, signer, b"prior synthetic version")
        vault.commit(old, ZERO, devices, review_by=clock() + 3600)
        older = directory / "earlier-service"
        older.mkdir(mode=0o700)
        shutil.copyfile(witness.path, older / witness.path.name)
        (older / witness.path.name).chmod(0o600)
        shutil.copytree(directory / "pin", directory / "earlier-pin")
        proposal = seal(
            anchor,
            policy,
            signer,
            payload,
            previous=inspect(anchor, old.metadata, clock()),
        )
        start = perf_counter_ns()
        head = vault.commit(proposal, old.head, devices, review_by=clock() + 3600)
        report["publish_ns"] = perf_counter_ns() - start
        require(vault.read(devices[0]) == payload and head == proposal.head)
        code = owner_code(
            anchor, key.public_key().public_bytes_raw(), witness.checkpoint()
        )
        report["offline_positions_reserved"] = sum(
            row[2] == "offline" for row in store.inventory(head)
        )
        report["current_media_bytes"] = sum(
            (root / (head.hex() + ".pqm")).stat().st_size for root in roots
        )
    # Move only this run's disposable primary directory out of service.
    store.path.parent.rename(directory / "unavailable")
    return anchor, backup.record, expected, head, code


def _refused(operation):
    try:
        operation()
    except Refused:
        return True
    raise Refused("a required refusal was missing")


def run(directory, *, measure=False, tpm=False, receipts=None):
    roots = tuple(directory / f"medium-{i}" for i in range(9))
    for path in roots:
        path.mkdir(mode=0o700)
    report = {
        "mode": "synthetic same-host recovery drill",
        "external_receipt_volume": receipts is not None,
        "offline_code_retention": "volatile test harness",
        "input_bytes": 1 << 20,
        "cpu_affinity": sorted(os.sched_getaffinity(0)),
        "physical_independence": False,
        "tpm_sealed_at_rest": False,
    }
    key = mldsa.MLDSA87PrivateKey.generate()
    wrap = None if tpm else token_bytes(32)
    anchor, record, expected, head, code = _publish(
        directory, roots, key, wrap, report, receipts
    )

    # Now only the independent recovery handle and witness administration are needed.
    def older_service():
        with _session(directory, key, anchor, receipts, old=True):
            pass

    report["stale_service_refused"] = _refused(older_service)

    def both_rolled_back():
        session = _session(directory, key, anchor, receipts, old=True, old_pin=True)
        with confirmed(session, code=code):
            pass

    report["stale_service_and_pin_refused"] = _refused(both_rolled_back)
    with confirmed(_session(directory, key, anchor, receipts), code=code) as witness:
        if tpm:
            backup = RecoveryCustodian.open_tpm(directory / "custody", anchor, record)
            damaged = directory / "damaged"
            damaged.mkdir(mode=0o700)
            sealed = (backup.directory / "recovery.pqt").read_bytes()
            changed = damaged / "recovery.pqt"
            changed.write_bytes(sealed[:-1] + bytes([sealed[-1] ^ 1]))
            changed.chmod(0o600)
            report["damaged_credential_refused"] = _refused(
                lambda: RecoveryCustodian.open_tpm(damaged, anchor, record)
            )
        else:
            backup = RecoveryCustodian(directory / "custody", anchor, wrap, record)
        report["missing_confirmation_refused"] = _refused(
            lambda: restore_current(witness, backup, roots)
        )
        report["four_refused"] = _refused(
            lambda: restore_current(witness, backup, roots[:4], approved_head=head)
        )
        samples = []
        warmups, trials = (3, 30) if measure else (0, 1)
        for i in range(warmups + trials):
            start = perf_counter_ns()
            data = restore_current(witness, backup, roots[4:], approved_head=head)
            elapsed = perf_counter_ns() - start
            require(sha384(data).digest() == expected)
            if i >= warmups:
                samples.append(elapsed)
        report.update(
            warmups=warmups,
            verified_restores=trials,
            restore_ns=samples,
            median_ns=statistics.median(samples),
        )
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--measure",
        action="store_true",
        help="Record 30 timed five-piece reads after 3 warmups",
    )
    parser.add_argument(
        "--tpm",
        action="store_true",
        help="Require a disposable TPM2 credential. systemd may initialize its host secret.",
    )
    parser.add_argument(
        "--receipt-parent",
        type=Path,
        help="Existing independent ext4 volume for disposable receipts",
    )
    args = parser.parse_args()
    # Scope these settings to the lab CLI, never a caller importing this module.
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    require(ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) == 0)  # Linux PR_SET_DUMPABLE

    try:
        with ExitStack() as stack:
            # /tmp may be tmpfs. Use a temporary peer in the project when
            # testing placement against real receipt media.
            parent = None if args.receipt_parent is None else Path.cwd()
            tmp = Path(stack.enter_context(TemporaryDirectory(dir=parent)))
            receipts = None
            if args.receipt_parent is not None:
                receipts = Path(
                    stack.enter_context(TemporaryDirectory(dir=args.receipt_parent))
                )
                require_independent(receipts, (tmp,))
            report = run(tmp, measure=args.measure, tpm=args.tpm, receipts=receipts)
    except (OSError, Refused) as exc:
        raise SystemExit(
            f"Recovery drill refused ({exc}). No fallback attempted."
        ) from None
    if args.measure or args.tpm or args.receipt_parent is not None:
        print(json.dumps(report, indent=2))
    else:
        print("Synthetic rehearsal on one host. No production keys or documents.")
        print(
            "Separate storage requirement refused. All nine holders share one filesystem."
        )
        print(
            "Published two versions. Verified all nine encrypted records before each advance."
        )
        print(
            "An older witness and matching old owner record failed the offline receipt check."
        )
        print("Missing owner confirmation and four pieces were refused.")
        print(
            "With the primary store offline, five pieces restored the latest 1 MiB exactly."
        )


if __name__ == "__main__":
    # Let an ordinary termination request unwind the temporary directories.
    signal.signal(signal.SIGTERM, lambda signum, _frame: sys.exit(128 + signum))
    main()
