"""Compare the frozen public records with both PQL1 readers."""

from itertools import combinations

import cbor
import pytest

from prokyon import providers, vault
from prokyon.storage import Fragment
from tools import check_fixture as alternate


@pytest.fixture(scope="module")
def public():
    return tuple((alternate.FIXTURES / name).read_bytes()
                 for name in ("root.der", "wire.cbor", "shards.cbor"))


def test_frozen_public_package(public):
    root, wire, shards = public
    other = alternate.read_fixture()
    for encoded in (wire, shards):
        identical = providers.encode(alternate.canonical(encoded)) == encoded
        assert identical
        identical = cbor.dumps(providers.decode(encoded)) == encoded
        assert identical
    anchor = vault.Anchor(alternate.VAULT, alternate.FILE, root)
    assert anchor.fingerprint == alternate.ROOT_PIN
    view = vault.inspect(anchor, wire, alternate.AS_OF)
    assert view.head == other.head == alternate.HEAD_PIN
    assert view.content == other.content_id
    assert view.epoch == view.revision == 1
    parts = [Fragment(*item) for item in providers.decode(shards)]
    assert len(parts) == 9
    checked = 0
    for subset in combinations(parts, 5):
        identical = vault.reconstruct(view, subset) == other.ciphertext
        assert identical
        checked += 1
    assert checked == other.subsets == 126
    for subset in combinations(parts, 4):
        with pytest.raises(providers.Refused):
            vault.reconstruct(view, subset)


@pytest.mark.parametrize("part", [2, 3, 4], ids=["policy", "manifest", "head"])
def test_signature_verification_by_both_readers(public, part):
    root, wire, shards = public
    data = cbor.loads(wire)
    sig = data[part][1]
    data[part][1] = bytes([sig[0] ^ 1]) + sig[1:]
    changed = cbor.dumps(data)
    with pytest.raises(alternate.Rejected):
        alternate.check(root, changed, shards)
    anchor = vault.Anchor(alternate.VAULT, alternate.FILE, root)
    with pytest.raises(providers.Refused):
        vault.inspect(anchor, changed, alternate.AS_OF)


def test_unpinned_root(public):
    root, wire, shards = public
    changed = root[:-1] + bytes([root[-1] ^ 1])
    with pytest.raises(alternate.Rejected):
        alternate.check(changed, wire, shards)


@pytest.mark.parametrize("part, replacement", [(0, b"PQL2"), (1, 1)])
def test_unknown_format_or_critical_flags(public, part, replacement):
    root, wire, shards = public
    data = cbor.loads(wire)
    data[part] = replacement
    changed = cbor.dumps(data)
    with pytest.raises(alternate.Rejected):
        alternate.check(root, changed, shards)
    anchor = vault.Anchor(alternate.VAULT, alternate.FILE, root)
    with pytest.raises(providers.Refused):
        vault.inspect(anchor, changed, alternate.AS_OF)


@pytest.mark.parametrize("failure", ["missing", "duplicate", "swapped", "tampered"])
def test_frozen_set_requires_all_nine_authentic_pieces(public, failure):
    # Recovery can discard damage. A frozen fixture check must find every error.
    root, wire, shards = public
    parts = cbor.loads(shards)
    if failure == "missing":
        parts.pop()
    elif failure == "duplicate":
        parts[-1] = parts[0]
    elif failure == "swapped":
        parts[0], parts[1] = parts[1], parts[0]
    else:
        data = parts[-1][1]
        parts[-1][1] = data[:-1] + bytes([data[-1] ^ 1])
    with pytest.raises(alternate.Rejected):
        alternate.check(root, wire, cbor.dumps(parts))


@pytest.mark.parametrize("malformation", ["indefinite", "trailing", "nonminimal", "truncated"])
def test_both_reject_invalid_wire_encodings(public, malformation):
    _, wire, _ = public
    changed = {
        "indefinite": b"\x9f" + wire[1:] + b"\xff",
        "trailing": wire + b"\x00",
        "nonminimal": b"\x98\x05" + wire[1:],
        "truncated": wire[:-1],
    }[malformation]
    with pytest.raises(alternate.Rejected):
        alternate.canonical(changed)
    with pytest.raises(providers.Refused):
        providers.decode(changed)


def test_bounds_before_secondary_decoder(monkeypatch):
    def unexpected(*args):
        pytest.fail("invalid input reached the general decoder")

    monkeypatch.setattr(cbor, "loads", unexpected)
    for invalid in (
        b"", b"\x00" * 131073, b"\x81" * 13 + b"\x00", b"\x98\x21" + bytes(33),
        b"\xc0\x00", b"\x1b" + b"\xff" * 8, b"\x5b" + b"\xff" * 8,
        b"\xf5", b"\x20", b"\xa0", b"\x60", b"\x1c",
    ):
        with pytest.raises(alternate.Rejected):
            alternate.canonical(invalid)
