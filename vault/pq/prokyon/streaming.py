"""PC1 portable v2. Only the desktop may publish a completed anonymous stage.

There is no on-disk plaintext index or resume token. Independent extents are
processed concurrently, committed in order, and covered by one signed footer.
"""
import errno
import fcntl
import itertools
import os
import resource
import stat
import time
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256, sha384
from pathlib import Path
from secrets import token_bytes

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.asymmetric import mldsa
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from . import touch
from .archive import META_LIMIT, POSITIONS, encode_chunk, open_fragments
from .portable import (
    DEADLINE, MAX_KEY, ROLES, _check_output, _check_passwords, _credential,
    _read, _stage, _unlock,
)
from .providers import (
    CURRENT, Device, OfflineRoot, Refused, array, decode, encode, fixed, integer, require,
)
from .storage import Fragment, Ninefold as FEC
from .vault import Anchor, Package, authorize, clock, inspect, policy_at, seal, verify_copy

FILE_MAGIC = b"Prokyon-PC1\x00\x02"
KEY_MAGIC = b"Prokyon-Key\x00\x02"
BLOCK = 4 << 20
MAX_PLAIN = BLOCK * (2**32 - 1)
PADDED = 768
META_WIDTH = (PADDED + 16 + 4) // 5
# Keep the nine metadata shards in separate 4 KiB logical sectors. The
# unused bytes in each slot hold the beginning of that position's payload.
SECTOR = 4096
PREFIX = len(FILE_MAGIC) + META_WIDTH
INLINE = SECTOR - PREFIX
WORKERS = min(3, os.process_cpu_count() or 1)
# The parent reserves the last fifth for independent descriptor checks.
PHASES = {2: (0, 300000), 3: (300000, 550000), 4: (550000, 800000), 5: (0, 800000)}


class Progress:
    def __init__(self):
        self.phase = 0
        self.next_update = 0

    def __call__(self, phase, done):
        now = time.monotonic()
        if phase != self.phase or now >= self.next_update or done == 800000:
            print("P", phase, done, 1000000, flush=True)
            self.phase = phase
            self.next_update = now + 0.1


def _size(fd):
    info = os.fstat(fd)
    require(stat.S_ISREG(info.st_mode))
    return integer(info.st_size)


def _take(fd, offset, length):
    # No caller passes a file-sized allocation or an unauthenticated frame size.
    integer(length, 1, 9 * (BLOCK // 5 + SECTOR))
    data = os.pread(fd, length, offset)
    if len(data) == length:
        return data
    result = bytearray(data)
    while len(result) < length:
        part = os.pread(fd, length - len(result), offset + len(result))
        require(part)
        result.extend(part)
    return bytes(result)


def _put(fd, offset, data):
    view = memoryview(data)
    while view:
        written = os.pwrite(fd, view, offset)
        require(written > 0)
        offset += written
        view = view[written:]
    return offset


def _split(data, width):
    require(len(data) == 9 * width)
    return tuple(Fragment(i, data[i * width:(i + 1) * width]) for i in POSITIONS)


def _aligned(size):
    return ((size + SECTOR - 1) // SECTOR) * SECTOR


def _space(fd, required):
    fs = os.fstatvfs(fd)
    if not fs.f_blocks:
        # Linux memfd reports zero total and available blocks. The desktop
        # supplies an anonymous sealable file and limits private read size.
        try:
            seals = fcntl.fcntl(fd, fcntl.F_GET_SEALS)
        except OSError:
            pass
        else:
            if not seals & (fcntl.F_SEAL_SEAL | fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW):
                limit = resource.getrlimit(resource.RLIMIT_FSIZE)[0]
                if limit != resource.RLIM_INFINITY and required > limit:
                    raise OSError(errno.EFBIG, "private read too large")
                return
    if fs.f_bavail * fs.f_frsize < required:
        raise OSError(errno.ENOSPC, "not enough space")


def _slots(meta, parts):
    # A single damaged 4 KiB range can affect only one position in an
    # aligned band. No shared, essential superblock precedes the first frame.
    for shard, data in zip(meta, parts, strict=True):
        yield (FILE_MAGIC + shard + data[:INLINE]).ljust(SECTOR, b"\0")
    if len(parts[0]) > INLINE:
        for data in parts:
            yield data[INLINE:].ljust(_aligned(len(data) - INLINE), b"\0")


def _context(anchor, size, number):
    return encode([FILE_MAGIC, anchor.vault, anchor.file, size, number])


def _encode_frame(anchor, size, index_key, number, clear):
    record, parts = encode_chunk(anchor, clear, True, False)
    raw = encode(record)
    require(len(raw) <= PADDED - 2)
    padded = (len(raw).to_bytes(2) + raw).ljust(PADDED, b"\0")
    # This key is unique to a single write attempt. Each ordinal is used once.
    meta = AESGCM(index_key).encrypt(number.to_bytes(12), padded, _context(anchor, size, number))
    return meta, tuple(part.data for part in FEC.split(meta)), tuple(p[2] for p in parts)


def _decode_frame(anchor, size, index_key, number, raw, complete):
    parts = tuple(Fragment(p.index, p.data[len(FILE_MAGIC):PREFIX])
                  for p in _split(raw, SECTOR) if p.data.startswith(FILE_MAGIC))
    require(len(parts) >= (9 if complete else 5))
    cipher = AESGCM(index_key)
    aad = _context(anchor, size, number)
    # Until the descriptor is authenticated, even its shard digests are unknown.
    # At most 126 small candidates. Never probe payload lengths speculatively.
    for group in itertools.combinations(parts, 5):
        try:
            meta = FEC.join(group, PADDED + 16)
            padded = cipher.decrypt(number.to_bytes(12), meta, aad)
        except (InvalidTag, Refused):
            continue
        if complete:
            require(FEC.split(meta) == parts)
        length = integer(int.from_bytes(padded[:2]), 1, PADDED - 2)
        require(not any(padded[2 + length:]))
        record = array(decode(padded[2:2 + length], PADDED), 3)
        desc = array(record[0], 5)
        expected = min(BLOCK, size - number * BLOCK)
        require(integer(desc[3]) == expected)
        width = (integer(desc[4], 17, expected + 16) + 4) // 5
        return meta, record, width
    raise Refused("insufficient authenticated metadata")


def _payload(slots, tails, width, complete):
    stride = _aligned(max(0, width - INLINE))
    parts = []
    for slot in _split(slots, SECTOR):
        i = slot.index
        data = slot.data[PREFIX:] + tails[i * stride:(i + 1) * stride]
        if complete:
            require(not any(data[width:]))
        parts.append(Fragment(i, data[:width]))
    return tuple(parts)


def _footer(package):
    def slot(meta, fragment):
        data = encode([len(package.metadata), meta.data, fragment.data])
        value = FILE_MAGIC + len(data).to_bytes(4) + data
        return value.ljust(_aligned(len(value)), b"\0")

    return tuple(slot(m, f) for m, f in zip(FEC.split(package.metadata),
                                            package.fragments, strict=True))


def _read_footer(fd, credential, password, complete, *, slot=None, recovery_only=False):
    version = credential[:len(KEY_MAGIC)]
    require(version in (KEY_MAGIC, touch.MAGIC, touch.VERIFIED_MAGIC))
    # A recovery rehearsal must never prompt for a device or accept an owner
    # credential. Check the format first, then the authenticated role.
    require(not recovery_only or version == KEY_MAGIC)
    require(slot is None or version == touch.VERIFIED_MAGIC)
    receipt, device, width, hashes = _unlock(password, credential, Path("."), magic=version,
                                            slot=slot)
    require(not recovery_only or device.role == b"recovery")
    integer(width, SECTOR, META_LIMIT)
    require(width % SECTOR == 0)
    end = _size(fd) - 9 * width
    require(end >= 0 and end % SECTOR == 0)
    raw = _take(fd, end, 9 * width)
    meta, index = [], []
    length = None
    for part in _split(raw, width):
        if sha384(part.data).digest() != fixed(hashes[part.index], 48):
            continue
        require(part.data.startswith(FILE_MAGIC))
        pos = len(FILE_MAGIC) + 4
        count = integer(int.from_bytes(part.data[pos - 4:pos]), 1, width - pos)
        require(not any(part.data[pos + count:]))
        n, data, piece = array(decode(part.data[pos:pos + count], META_LIMIT), 3)
        integer(n, 16, META_LIMIT)
        require(length is None or length == n)
        length = n
        meta.append(Fragment(part.index, data))
        index.append(Fragment(part.index, piece))
    require(len(meta) >= (9 if complete else 5))
    package = Package(FEC.join(meta[:5], length), tuple(index))
    anchor = receipt.anchor
    summary = verify_copy(anchor, package, device, receipt.head)
    view = inspect(anchor, package.metadata, clock())
    require(view.revision == view.epoch == 1 and view.policy[0][4] == DEADLINE)
    require(len(view.envelopes) == 2 and all(row[2] == CURRENT for row in view.envelopes))
    if complete:
        require(FEC.split(package.metadata) == tuple(meta))
        require(FEC.split(FEC.join(index[:5], view.header[7] + 16)) == tuple(index))
    magic, block, size, count, offset, index_key, plain, ordered = array(decode(summary), 8)
    require(magic == FILE_MAGIC and block == BLOCK and offset == end)
    integer(size, 0, MAX_PLAIN)
    require(count == (size + BLOCK - 1) // BLOCK)
    require(end >= count * 9 * SECTOR)
    return (anchor, size, count, end, raw, fixed(index_key, 32), fixed(plain, 48),
            fixed(ordered, 48))


def _ordered(jobs):
    # Pull the next input only when an earlier job has left the bounded queue.
    with ThreadPoolExecutor(max_workers=WORKERS) as pool:
        pending = []
        for function, args, kwargs in jobs:
            pending.append(pool.submit(function, *args, **kwargs))
            if len(pending) == WORKERS:
                yield pending.pop(0).result()
        for job in pending:
            yield job.result()


def _restore(fd, credential, password, progress, phase, *, source=None, target=None,
             slot=None, recovery_only=False):
    require((source is None) != (target is None))
    complete = source is not None
    anchor, size, count, end, footer, index_key, plain, ordered = _read_footer(
        fd, credential, password, complete, slot=slot, recovery_only=recovery_only
    )
    start, stop = PHASES[phase]
    if slot is not None:
        # The spare is still connected after enrollment. Verify it first.
        middle = (start + stop) // 2
        start, stop = (start, middle) if slot == 1 else (middle, stop)
    progress(phase, start)
    if not complete:
        _space(target, size)
    plain_hash, original, catalogue = sha256(), sha384(), sha384()
    blob_hash = sha256()

    def jobs():
        offset = 0
        for number in range(count):
            require(offset + 9 * SECTOR <= end)
            raw = _take(fd, offset, 9 * SECTOR)
            offset += len(raw)
            meta, record, width = _decode_frame(anchor, size, index_key, number, raw, complete)
            tail_size = 9 * _aligned(max(0, width - INLINE))
            require(offset + tail_size <= end)
            coded = _take(fd, offset, tail_size) if tail_size else b""
            offset += tail_size
            blob_hash.update(raw)
            blob_hash.update(coded)
            catalogue.update(meta)
            parts = _payload(raw, coded, width, complete)
            yield open_fragments, (anchor, record, parts), {"complete": complete}
        require(offset == end)

    offset = 0
    for clear in _ordered(jobs()):
        if complete:
            require(_take(source, offset, len(clear)) == clear)
        else:
            _put(target, offset, clear)
        original.update(clear)
        plain_hash.update(clear)
        offset += len(clear)
        if offset < size:
            progress(phase, start + (stop - start) * offset // size)
    require(offset == size and original.digest() == plain and catalogue.digest() == ordered)
    require(_size(fd) == end + len(footer) and clock() < DEADLINE)
    blob_hash.update(footer)
    if complete:
        require(_size(source) == size)
    else:
        os.fsync(target)
        require(_size(target) == size)
    progress(phase, stop)
    return plain_hash.hexdigest(), blob_hash.hexdigest()


def open_file(fd, target, key, password, progress, *, recovery_only=False):
    _check_output(target)
    return _restore(fd, _read(key, MAX_KEY), password, progress, 5, target=target,
                    recovery_only=recovery_only)


def seal_file(source, target, keys, passwords, progress, *, hardware=False, verified=False):
    """Write one generation, then read back every byte with each separate credential."""
    _check_passwords(passwords)
    require(not (hardware and verified))
    require(len(keys) == 2 and len({target, *keys}) == 3)
    for fd in (target, *keys):
        _check_output(fd)
    size = integer(_size(source), 0, MAX_PLAIN)
    count = (size + BLOCK - 1) // BLOCK
    # Only reject a seal that cannot fit even maximally compressed frames.
    _space(target, (count + 1) * 9 * SECTOR)
    for key in keys:
        _space(key, MAX_KEY)
    root = OfflineRoot()
    anchor = Anchor(token_bytes(16), token_bytes(16), root.public)
    signer = mldsa.MLDSA87PrivateKey.generate()
    devices = tuple(Device.generate(role) for role in ROLES)
    policy = authorize(anchor, root, signer, devices, 1, deadline=DEADLINE)
    del root
    # Complete the external OpenSSL policy check before allowing pause.
    policy_at(anchor, policy, clock(), "issue", False)
    index_key = AESGCM.generate_key(bit_length=256)
    plain_hash, original, catalogue = sha256(), sha384(), sha384()
    blob_hash = sha256()
    offset = 0
    start, stop = PHASES[2]
    progress(2, start)

    def jobs():
        for number in range(count):
            pos = number * BLOCK
            clear = _take(source, pos, min(BLOCK, size - pos))
            plain_hash.update(clear)
            original.update(clear)
            yield _encode_frame, (anchor, size, index_key, number, clear), {}

    for n, (meta, desc, parts) in enumerate(_ordered(jobs()), 1):
        catalogue.update(meta)
        for piece in _slots(desc, parts):
            offset = _put(target, offset, piece)
            blob_hash.update(piece)
        progress(2, stop * n // count)
    require(_size(source) == size)
    summary = encode([FILE_MAGIC, BLOCK, size, count, offset, index_key,
                      original.digest(), catalogue.digest()])
    package = seal(anchor, policy, signer, summary)
    del signer
    footer = _footer(package)
    width = integer(len(footer[0]), 1, META_LIMIT)
    hashes = []
    for piece in footer:
        require(len(piece) == width)
        hashes.append(sha384(piece).digest())
        blob_hash.update(piece)
        offset = _put(target, offset, piece)
    os.fsync(target)
    require(_size(target) == offset)
    expected = plain_hash.hexdigest(), blob_hash.hexdigest()
    for phase, (fd, password, device) in enumerate(zip(keys, passwords, devices, strict=True), 3):
        version = KEY_MAGIC
        if device.role == b"owner" and (hardware or verified):
            version = touch.VERIFIED_MAGIC if verified else touch.MAGIC
        credential = _credential(password, anchor, package.head, device, width, hashes, magic=version)
        stored = _stage(fd, credential)
        if version == touch.VERIFIED_MAGIC:
            require(_restore(target, stored, password, progress, phase, source=source,
                             slot=1) == expected)
            touch.wait_swap(back=True)
            require(_restore(target, stored, password, progress, phase, source=source,
                             slot=0) == expected)
        else:
            require(_restore(target, stored, password, progress, phase, source=source) == expected)
    return expected
