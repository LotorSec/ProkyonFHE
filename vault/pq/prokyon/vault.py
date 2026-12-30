"""PQL1 single-writer synthetic vault. No path-based plaintext API."""

from dataclasses import dataclass
from secrets import token_bytes
from time import time

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.asymmetric import mldsa
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from .providers import (
    AES,
    CURRENT,
    HKDF512,
    LEGACY,
    MAGIC,
    MAX,
    MLDSA,
    RS,
    SLH,
    ZERO,
    Device,
    OfflineRoot,
    Policy,
    Refused,
    array,
    decode,
    digest,
    encode,
    fixed,
    integer,
    message,
    require,
    verify_daily,
    verify_root,
)
from .storage import Ninefold


def pack(name, kind, data):
    for field in (name, kind):
        require(type(field) is bytes and 1 <= len(field) <= 255)
    require(type(data) is bytes and len(data) <= MAX)
    result = encode([name, kind, data])
    require(len(result) <= MAX)
    return result


def unpack(data):
    fields = array(decode(data, MAX), 3)
    require(pack(*fields) == data)
    return tuple(fields)


@dataclass(frozen=True)
class Anchor:
    vault: bytes
    file: bytes
    root: bytes  # DER independently provisioned on trusted devices

    @property
    def fingerprint(self):
        return digest(b"root", self.root)


@dataclass(frozen=True)
class Package:
    metadata: bytes
    fragments: tuple

    @property
    def head(self):
        return digest(b"head-id", array(decode(self.metadata), 5)[4])


@dataclass(frozen=True)
class View:
    header: list
    content: bytes
    revision: int
    epoch: int
    policy: list
    envelopes: list
    parts: list
    previous: bytes
    manifest_id: bytes
    previous_manifest: bytes
    head: bytes

    @property
    def generation(self):
        return self.header[4]


def clock():
    return int(time())


def authorize(anchor, root, signer, devices, epoch, *, start=None, deadline=None):
    """Offline enrollment ceremony, simulated. Requires the separate root secret."""
    require(isinstance(root, OfflineRoot) and anchor.root == root.public)
    start = clock() if start is None else start
    deadline = start + 86400 if deadline is None else deadline
    keys = sorted(d.record for d in devices)
    public = signer.public_key().public_bytes_raw()
    body = [
        anchor.vault,
        anchor.file,
        integer(epoch, 1),
        start,
        deadline,
        [AES, HKDF512, MLDSA, SLH, RS],
        public,
        keys,
    ]
    return [body, root.sign(message(b"policy", body))]


def policy_at(anchor, signed, now, mode, lab):
    body, sig = array(signed, 2)
    vid, fid, epoch, start, stop, algorithms, signer, keys = array(body, 8)
    require(fixed(vid, 16) == anchor.vault and fixed(fid, 16) == anchor.file)
    require(algorithms == [AES, HKDF512, MLDSA, SLH, RS])
    require(integer(start) <= integer(now) < integer(stop))
    integer(epoch, 1)
    fixed(signer, 2592)
    verify_root(anchor.root, sig, message(b"policy", body))
    require(type(keys) is list and 2 <= len(keys) <= 8)
    seen = set()
    roles = []
    for row in keys:
        pin, role, suite, raw = array(row, 4)
        Policy.resolve(suite, mode, epoch, stop, now, drill=lab)
        fixed(raw, Policy.profiles[suite][3])
        require(
            role in (b"owner", b"recovery") and pin == digest(b"device", suite, raw)
        )
        require(pin not in seen)
        seen.add(pin)
        roles.append(role)
    require(keys == sorted(keys) and set(roles) == {b"recovery", b"owner"})
    return body


def inspect(anchor, metadata, now, *, mode="open", lab=False):
    magic, flags, policy, manifest, head = array(decode(metadata), 5)
    require(magic == MAGIC and integer(flags) == 0)
    cert = policy_at(anchor, policy, now, mode, lab)
    vid, fid, epoch, _, _, _, pub, keys = cert
    pid = digest(b"policy-id", policy)
    signer_id = digest(b"signer", pub)
    body, signature = array(manifest, 2)
    verify_daily(pub, signature, message(b"manifest", body))
    header, content, codec, size, parts, envelopes, rev, e, policy_id, sid, prior = (
        array(body, 11)
    )
    require(pid == policy_id and e == epoch and sid == signer_id)
    integer(rev, 1)
    require(fixed(prior, 48) != ZERO if rev > 1 else prior == ZERO)
    fmt, vault, file, _, gen, cipher, nonce, length = array(header, 8)
    require(fmt == MAGIC and [vault, file, header[3], cipher] == [vid, fid, 0, AES])
    fixed(gen, 16)
    fixed(nonce, 12)
    fixed(content, 48)
    require(size == integer(length, 0, MAX) + 16 and codec == RS)
    for key, wrap in zip(keys, array(envelopes, len(keys))):
        pin, role, profile, blob = array(wrap, 4)
        require(key[:3] == [pin, role, profile])
        fixed(blob, Policy.profiles[profile][4])
    mid = digest(b"manifest-id", manifest)
    head_body, proof = array(head, 2)
    verify_daily(pub, proof, message(b"head", head_body))
    prev = array(head_body, 7)[-1]
    require(
        head_body
        == [
            vid,
            epoch,
            pid,
            digest(b"devices", keys),
            [[fid, rev, gen, mid]],
            signer_id,
            prev,
        ]
    )
    require(fixed(prev, 48) != ZERO if rev > 1 else prev == ZERO)
    return View(
        header,
        content,
        rev,
        epoch,
        policy,
        envelopes,
        parts,
        prev,
        mid,
        prior,
        digest(b"head-id", head),
    )


def reconstruct(view, shards):
    size = view.header[7] + 16
    pieces = Ninefold.select(view.content, view.parts, size, shards)
    data = Ninefold.join(pieces, size)
    require(digest(b"content", view.header, data) == view.content)
    return data


def context(record, content, rev, epoch):
    pin, role, profile = record[:3]
    return message(b"delivery", profile, HKDF512, AES, content, pin, role, rev, epoch)


def _unwrap(view, device, now, *, mode="open", lab=False):
    require(isinstance(device, Device))
    for wrap in view.envelopes:
        if wrap[:3] == device.record[:3]:
            suite = Policy.resolve(
                device.profile, mode, view.epoch, view.policy[0][4], now, drill=lab
            )
            info = context(wrap, view.content, view.revision, view.epoch)
            try:
                return fixed(suite.decrypt(wrap[3], device.private, info=info), 32)
            except (ValueError, InvalidTag):
                break
    raise Refused("no usable envelope")


def _plain(view, data, key):
    try:
        return Policy.cipher(view.header[5], key).decrypt(
            view.header[6], data, encode(view.header)
        )
    except (InvalidTag, ValueError):
        raise Refused("authentication failed") from None


def verify_copy(anchor, package, device, expected, *, now=None, lab=False):
    """Internal staging check only. Public current reads must consult the witness."""
    now = clock() if now is None else now
    view = inspect(anchor, package.metadata, now, lab=lab)
    require(view.head == expected, "checkpoint mismatch")
    data = reconstruct(view, package.fragments)
    return _plain(view, data, _unwrap(view, device, now, lab=lab))


def _issue(
    anchor, signer, policy, header, key, data, previous, now, lab, fragments=None
):
    cert = policy_at(anchor, policy, now, "issue", lab)
    vid, fid, epoch, _, stop, _, public, devices = cert
    require(signer.public_key().public_bytes_raw() == public, "unauthorized writer")
    rev = 1 if previous is None else integer(previous.revision + 1)
    content = digest(b"content", header, data)
    shards = Ninefold.split(data) if fragments is None else fragments
    parts = Ninefold.catalogue(content, shards)
    envelopes = []
    for record in devices:
        profile = record[2]
        suite = Policy.resolve(profile, "issue", epoch, stop, now, drill=lab)
        recipient = Policy.profiles[profile][2].from_public_bytes(record[3])
        blob = suite.encrypt(key, recipient, info=context(record, content, rev, epoch))
        envelopes.append([*record[:3], blob])
    pid = digest(b"policy-id", policy)
    sid = digest(b"signer", public)
    body = [
        header,
        content,
        RS,
        len(data),
        parts,
        envelopes,
        rev,
        epoch,
        pid,
        sid,
        previous.manifest_id if previous else ZERO,
    ]
    manifest = [body, signer.sign(message(b"manifest", body))]
    objects = [[fid, rev, header[4], digest(b"manifest-id", manifest)]]
    state = [
        vid,
        epoch,
        pid,
        digest(b"devices", devices),
        objects,
        sid,
        previous.head if previous else ZERO,
    ]
    head = [state, signer.sign(message(b"head", state))]
    return Package(encode([MAGIC, 0, policy, manifest, head]), shards)


def seal(anchor, policy, signer, payload, *, previous=None, lab=False, now=None):
    require(type(payload) is bytes and len(payload) <= MAX)
    now = clock() if now is None else now
    key = AESGCM.generate_key(bit_length=256)
    nonce = token_bytes(12)
    header = [
        MAGIC,
        anchor.vault,
        anchor.file,
        0,
        token_bytes(16),
        AES,
        nonce,
        len(payload),
    ]
    data = Policy.cipher(AES, key).encrypt(nonce, payload, encode(header))
    return _issue(anchor, signer, policy, header, key, data, previous, now, lab)


def change(anchor, previous, expected, owner, policy, signer, action, *, now=None):
    """Trusted owner intent. Always stage a successor, never mutate old bytes."""
    require(
        action
        in (
            "upgrade",
            "refresh",
            "enroll",
            "recoding",
            "exposure",
            "revoke",
            "rotate",
            "rekey",
        )
    )
    now = clock() if now is None else now
    view = inspect(anchor, previous.metadata, now, mode="migrate")
    require(view.head == expected and owner.role == b"owner")
    cert = policy_at(anchor, policy, now, "issue", False)
    before = view.policy[0]
    require(
        cert[2] == view.epoch + 1
        or (policy == view.policy and action in ("recoding", "rekey"))
    )
    data = reconstruct(view, previous.fragments)
    key = _unwrap(view, owner, now, mode="migrate")
    old_pins = {d[0] for d in before[7]}
    new_pins = {d[0] for d in cert[7]}
    if action == "revoke":
        require(old_pins - new_pins, "no recipient removed")
    if action in ("exposure", "revoke", "rekey"):
        return seal(
            anchor, policy, signer, _plain(view, data, key), previous=view, now=now
        )
    if action in ("upgrade", "refresh"):
        # Explicitly trusted continuity only. All retained envelopes still work.
        source_profile = LEGACY if action == "upgrade" else CURRENT
        require(all(d[2] == source_profile for d in before[7]))
        require(sorted(d[1] for d in cert[7]) == sorted(d[1] for d in before[7]))
        require(old_pins != new_pins)
    elif action == "enroll":
        require(old_pins < new_pins and all(d in cert[7] for d in before[7]))
    else:
        require(before[7] == cert[7], "recipient change requires reseal")
    pieces = previous.fragments
    if (
        action == "recoding"
        or len(pieces) != 9
        or not all(getattr(s, "index", None) == i for i, s in enumerate(pieces))
        or Ninefold.catalogue(view.content, pieces) != view.parts
    ):
        pieces = None
    return _issue(
        anchor, signer, policy, view.header, key, data, view, now, False, pieces
    )


def synthetic(profile=CURRENT):
    root = OfflineRoot()
    anchor = Anchor(token_bytes(16), token_bytes(16), root.public)
    signer = mldsa.MLDSA87PrivateKey.generate()
    devices = tuple(Device.generate(role, profile) for role in (b"owner", b"recovery"))
    policy = authorize(anchor, root, signer, devices, 1)
    return anchor, root, signer, devices, policy
