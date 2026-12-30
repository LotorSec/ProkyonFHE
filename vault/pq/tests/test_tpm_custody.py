"""Adapter and worker integration with a disposable in-memory credential double."""

from dataclasses import replace
from secrets import token_bytes

import pytest

from prokyon import _custodian, custody, tpm
from prokyon.custody import RecoveryCustodian
from prokyon.providers import Device, Refused, require
from prokyon.vault import authorize, seal, synthetic


@pytest.fixture
def adapter(tmp_path, monkeypatch):
    anchor, root, signer, devices, _ = synthetic()
    records = {}
    actions = []
    profile = bytes.fromhex("2a1f877a4275431ab3f9ed1f5d8f6601")

    def wrap(context, seed):
        blob = profile + token_bytes(946)
        records[blob] = (context, seed)
        return blob

    def unwrap(context, blob):
        require(blob in records and records[blob][0] == context)
        return records[blob][1]

    def invoke(action, anchor, key, *args):
        actions.append(action)
        require(key == custody._TPM)
        return _custodian._dispatch(action, anchor, key, list(args))

    monkeypatch.setattr(custody, "_run", invoke)
    monkeypatch.setattr(tpm, "seal", wrap)
    monkeypatch.setattr(tpm, "unseal", unwrap)
    handle = RecoveryCustodian.enroll_tpm(tmp_path, anchor)
    policy = authorize(anchor, root, signer, (devices[0], handle), 1)
    return anchor, handle, actions, records, seal(anchor, policy, signer, b"example")


def test_broker_required_on_every_operation(adapter, tmp_path):
    a, handle, actions, records, package = adapter
    target = tmp_path / "recovery.pqt"
    assert [target] == list(tmp_path.iterdir())
    blob = target.read_bytes()
    assert len(blob) == 962 and blob in records and records[blob][1] not in blob
    assert actions == [b"enroll", b"check"]
    again = RecoveryCustodian.open_tpm(tmp_path, a, handle.record)
    assert again.verify(a, package, package.head) is None
    assert again.restore(a, package, package.head) == b"example"
    assert actions[-3:] == [b"check", b"verify", b"restore"]
    assert again._key == custody._TPM
    with pytest.raises(Refused):
        RecoveryCustodian.enroll_tpm(tmp_path, a)
    assert target.read_bytes() == blob
    records.clear()
    for operation in (again.restore, again.verify):
        with pytest.raises(Refused):
            operation(a, package, package.head)
    with pytest.raises(Refused):
        RecoveryCustodian.open_tpm(tmp_path, a, handle.record)


def test_tpm_device_pin_identity_and_no_fallback(adapter, tmp_path):
    a, handle, actions, _, _ = adapter
    for mismatch in (
        replace(a, file=token_bytes(16)),
        replace(a, vault=token_bytes(16)),
        replace(a, root=token_bytes(len(a.root))),
    ):
        with pytest.raises(Refused):
            RecoveryCustodian.open_tpm(tmp_path, mismatch, handle.record)
    with pytest.raises(Refused):
        RecoveryCustodian.open_tpm(tmp_path, a, Device.generate(b"recovery").record)
    target = tmp_path / "recovery.pqt"
    target.rename(tmp_path / "other")
    custody._publish(tmp_path, b"PQK1" + bytes(92))
    count = len(actions)
    with pytest.raises(Refused):
        RecoveryCustodian.open_tpm(tmp_path, a, handle.record)
    target.symlink_to(tmp_path / "other")
    with pytest.raises(Refused):
        RecoveryCustodian.open_tpm(tmp_path, a, handle.record)
    with pytest.raises(Refused):
        RecoveryCustodian(tmp_path, a, custody._TPM, handle.record)
    assert len(actions) == count


def test_enrollment_rejects_short_write(tmp_path, monkeypatch):
    blob = bytes.fromhex("2a1f877a4275431ab3f9ed1f5d8f6601") + bytes(946)
    monkeypatch.setattr(custody.os, "write", lambda fd, data: 96)
    with pytest.raises(Refused, match="short credential write"):
        custody._publish(tmp_path, blob, hardware=True)
    assert not list(tmp_path.iterdir())
