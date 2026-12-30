from dataclasses import replace
from itertools import combinations

import pytest

from prokyon.providers import (
    HQC_DISABLED,
    LEGACY,
    MAX,
    Policy,
    Refused,
    decode,
    encode,
)
from prokyon.storage import Fragment
from prokyon.vault import (
    Device,
    authorize,
    change,
    clock,
    inspect,
    pack,
    seal,
    synthetic,
    unpack,
    verify_copy,
)


@pytest.fixture(scope="module")
def provision():
    return synthetic()


@pytest.mark.parametrize("length", [0, 1, 4, 5, 6, 4096, 1048576])
def test_every_subset(provision, length):
    anchor, _, signer, devices, policy = provision
    data = b"X" * length
    item = seal(anchor, policy, signer, data)
    head = item.head
    assert len(item.fragments[0].data) == (length + 20) // 5
    for parts in combinations(item.fragments, 5):
        assert (
            verify_copy(anchor, replace(item, fragments=parts), devices[1], head)
            == data
        )
    for parts in combinations(item.fragments, 4):
        with pytest.raises(Refused, match="insufficient"):
            verify_copy(anchor, replace(item, fragments=parts), devices[1], head)


def test_limit(provision):
    anchor, _, signer, devices, policy = provision
    data = bytes(MAX)
    item = seal(anchor, policy, signer, data)
    assert len(item.fragments[0].data) == 13421776
    assert verify_copy(anchor, item, devices[0], item.head) == data
    with pytest.raises(Refused):
        seal(anchor, policy, signer, data + b"X")


def test_mixed(provision):
    anchor, _, signer, devices, policy = provision
    data = pack(b"title", b"text", b"SYNTHETIC-DATA")
    item = seal(anchor, policy, signer, data)
    other = seal(anchor, policy, signer, data)
    assert item.head != other.head
    assert all(b"SYNTHETIC-DATA" not in f.data for f in item.fragments)
    assert b"title" not in item.metadata
    assert (
        unpack(verify_copy(anchor, item, devices[0], item.head))[2] == b"SYNTHETIC-DATA"
    )
    pieces = item.fragments
    for i, part in enumerate(pieces):
        valid = pieces[:i] + pieces[i + 1 :]
        for bad in (
            None,
            valid[0],
            other.fragments[i],
            Fragment(i, b""),
            Fragment(i, bytes(len(part.data))),
            Fragment(15, part.data),
            Fragment(i, valid[1].data),
        ):
            candidates = (bad,) + valid[:4]
            with pytest.raises(Refused):
                verify_copy(
                    anchor, replace(item, fragments=candidates), devices[1], item.head
                )
            assert (
                verify_copy(
                    anchor,
                    replace(item, fragments=candidates + (part,)),
                    devices[1],
                    item.head,
                )
                == data
            )
    with pytest.raises(Refused):
        verify_copy(anchor, item, Device.generate(b"recovery"), item.head)
    with pytest.raises(Refused):
        verify_copy(anchor, item, provision[1], item.head)
    for pin in (b"", b"unrelated"):
        with pytest.raises(Refused):
            verify_copy(replace(anchor, root=pin), item, devices[1], item.head)
    with pytest.raises(Refused):
        verify_copy(anchor, item, devices[1], other.head)


def test_canonical_and_authentication(provision):
    a, root, signer, devices, p = provision
    item = seal(a, p, signer, b"synthetic")
    for data in (
        b"\x18\x01",
        b"\x9f\x01\xff",
        b"\x80\x00",
        b"\xa2\x01\x01\x01\x02",
        b"\xf4",
        b"\x61X",
        b"\x20",
        bytes((0x81,)) * 13 + b"\x00",
    ):
        with pytest.raises(Refused):
            decode(data)
    for i in range(5):
        outer = decode(item.metadata)
        outer[i] = [1, 2] if i > 1 else 7
        with pytest.raises(Refused):
            inspect(a, encode(outer), clock())
    for i in (2, 3, 4):
        outer = decode(item.metadata)
        outer[i][1] = bytes(len(outer[i][1]))
        with pytest.raises(Refused):
            inspect(a, encode(outer), clock())
    with pytest.raises(Refused):
        authorize(a, devices[1], signer, devices, 2)
    with pytest.raises(Refused):
        inspect(a, item.metadata, p[0][4])


def test_compiled_profiles():
    for suite in (0, 1, HQC_DISABLED, -1, True):
        with pytest.raises(Refused):
            Policy.resolve(suite, "open", 1, 10, 1)
    for mode in ("issue", "open"):
        with pytest.raises(Refused):
            Policy.resolve(LEGACY, mode, 1, 10, 1)
    with pytest.raises(Refused):
        Policy.resolve(LEGACY, "migrate", 2, 10, 1)


def test_upgrade():
    a, root, signer, devices, old = synthetic(LEGACY)
    pkg = seal(a, old, signer, b"test", lab=True)
    with pytest.raises(Refused):
        verify_copy(a, pkg, devices[0], pkg.head)
    new_devices = tuple(Device.generate(d.role) for d in devices)
    policy = authorize(a, root, signer, new_devices, 2)
    new = change(a, pkg, pkg.head, devices[0], policy, signer, "upgrade")
    assert new.fragments is pkg.fragments
    assert verify_copy(a, new, new_devices[1], new.head) == b"test"
    assert verify_copy(a, pkg, devices[0], pkg.head, lab=True) == b"test"
    with pytest.raises(Refused):
        change(a, new, new.head, new_devices[0], old, signer, "rotate")
    with pytest.raises(Refused):
        change(a, new, new.head, new_devices[1], policy, signer, "rekey")
    replacement = (Device.generate(b"owner"), new_devices[1])
    policy3 = authorize(a, root, signer, replacement, 3)
    with pytest.raises(Refused):
        change(a, new, new.head, new_devices[0], policy3, signer, "rotate")
    update = change(a, new, new.head, new_devices[0], policy3, signer, "exposure")
    assert update.fragments != new.fragments
    assert verify_copy(a, update, replacement[1], update.head) == b"test"
    with pytest.raises(Refused):
        verify_copy(a, update, new_devices[0], update.head)


def test_incorrect_tag_releases_nothing(provision):
    from prokyon.vault import _plain, _unwrap, reconstruct

    a, _, signer, d, p = provision
    item = seal(a, p, signer, b"test")
    v = inspect(a, item.metadata, clock())
    data = reconstruct(v, item.fragments)
    with pytest.raises(Refused, match="authentication failed"):
        _plain(v, data[:-1] + bytes([data[-1] ^ 1]), _unwrap(v, d[0], clock()))
