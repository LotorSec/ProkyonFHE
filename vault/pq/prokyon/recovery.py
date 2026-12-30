"""Owner-only, opt-in PQL1 publication and media recovery. No network or live files."""

from pathlib import Path

from .checkpoint import SignedWitness
from .custody import RecoveryCustodian
from .media import export_set, load_set, load_with_sources
from .placement import assess
from .providers import ZERO, Device, Refused, fixed, require
from .transactions import Vault
from .vault import clock, inspect


class RecoveryVault(Vault):
    """Require all nine media records and recovery readback before publication."""

    def __init__(self, anchor, store, witness, roots, *, same_host_drill=False):
        require(type(witness) is SignedWitness and type(same_host_drill) is bool)
        super().__init__(anchor, store, witness)
        require(isinstance(roots, (list, tuple)) and len(roots) == 9)
        self.roots = tuple(Path(p).absolute() for p in roots)
        self._simulation = same_host_drill

    def placement(self, custodian):
        return assess(self.roots, custodian.directory, self.witness.path.parent)

    def _locations(self, custodian):
        # Even the same-disk drill requires distinct, non-nested private locations.
        paths = (
            *self.roots,
            custodian.directory,
            self.store.path.parent.absolute(),
            self.witness.path.parent,
        )
        if self.witness._owner_pin is not None:
            paths += (self.witness._owner_pin.path.parent,)
        try:
            physical = [p.resolve(strict=True) for p in paths]
            ids = tuple((s.st_dev, s.st_ino) for s in (p.stat() for p in paths))
        except OSError:
            raise Refused("recovery locations unavailable") from None
        require(tuple(physical) == paths and len(set(ids)) == len(paths))
        require(not any(q in p.parents for p in paths for q in paths))
        token = self.witness._check_receipt_media(
            self.store.path.parent, *self.roots, custodian.directory
        )
        report = self.placement(custodian)
        if not self._simulation:
            report.require_separate()
            # If present, the owner's restart pin must be separate from both
            # the recovery credential and the service as well as all nine media.
            if self.witness._owner_pin is not None:
                owner = self.witness._owner_pin.path.parent
                for other in (custodian.directory, self.witness.path.parent):
                    assess(self.roots, owner, other).require_separate()
        return ids, token

    def _before_publish(self, staged, devices, review_by):
        custodians = [d for d in devices if type(d) is RecoveryCustodian]
        require(
            len(custodians) == 1
            and all(
                type(d) is RecoveryCustodian
                or (type(d) is Device and d.role == b"owner")
                for d in devices
            ),
            "one independent recovery credential required",
        )
        recovery = custodians[0]
        ids = self._locations(recovery)
        self.store.reserve_media(staged.head, review_by)
        export_set(self.anchor, staged, staged.head, self.roots)
        reread = load_set(self.anchor, staged.head, self.roots)
        require(reread == staged, "all nine media records required for publication")
        recovery.verify(self.anchor, reread, staged.head)
        require(ids == self._locations(recovery), "recovery locations changed")


def restore_current(witness, recovery, roots, *, approved_head=None):
    """Restore to the trusted owner only. The owner confirms this exact current head.

    This operation does not take the normal store, file owner key, daily signing
    key or policy root secret. The caller must keep the trusted receipt separate.
    """
    require(type(witness) is SignedWitness and type(recovery) is RecoveryCustodian)
    head = fixed(approved_head, 48)
    require(
        head != ZERO and witness.current() == head,
        "current owner confirmation required",
    )
    package, sources = load_with_sources(witness.anchor, head, roots)
    token = witness._check_receipt_media(recovery.directory, *sources)
    require(witness.current() == head, "changed before recovery")
    data = recovery.restore(witness.anchor, package, head)
    require(witness.current() == head, "changed during recovery")
    require(
        token == witness._check_receipt_media(recovery.directory, *sources),
        "recovery placement changed",
    )
    inspect(witness.anchor, package.metadata, clock())
    return data
