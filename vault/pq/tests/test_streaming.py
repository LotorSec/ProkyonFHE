"""PC1 portable v2, using generated files and anonymous outputs only."""

import os
from contextlib import ExitStack
from hashlib import sha256
from itertools import combinations
from random import Random
from tempfile import TemporaryFile

import pytest
from cryptography.exceptions import InvalidTag

from prokyon import portable, streaming as s
from prokyon.providers import Refused

PASSWORDS = (b"file password for generated data", "recovery password 🔑".encode())


def _fd(stack, value=b""):
    handle = stack.enter_context(TemporaryFile())
    if value:
        handle.write(value)
        handle.flush()
    return handle.fileno()


def _bytes(fd):
    return os.pread(fd, os.fstat(fd).st_size, 0)


def _seal(data):
    with ExitStack() as stack:
        source = _fd(stack, data)
        target, first, second = (_fd(stack) for _ in range(3))
        events = []
        hashes = s.seal_file(source, target, (first, second), PASSWORDS,
                             lambda phase, done: events.append((phase, done)))
        assert sorted(set(p for p, _ in events)) == [2, 3, 4]
        assert [n for _, n in events] == sorted(n for _, n in events)
        assert events[-1] == (4, 800000)
        blob = _bytes(target)
        assert hashes == (sha256(data).hexdigest(), sha256(blob).hexdigest())
        assert blob.startswith(s.FILE_MAGIC)
        keys = _bytes(first), _bytes(second)
        assert keys[0] != keys[1] and all(key.startswith(s.KEY_MAGIC) for key in keys)
        return blob, keys


def _open(blob, key, password):
    with ExitStack() as stack:
        source, target, credential = _fd(stack, blob), _fd(stack), _fd(stack, key)
        events = []
        hashes = s.open_file(source, target, credential, password,
                             lambda phase, done: events.append((phase, done)))
        assert events[0] == (5, 0) and events[-1] == (5, 800000)
        data = _bytes(target)
        assert hashes == (sha256(data).hexdigest(), sha256(blob).hexdigest())
        return data


@pytest.mark.parametrize("size", [0, 1, s.BLOCK - 1, s.BLOCK, s.BLOCK + 1, s.BLOCK * 4 + 53])
def test_boundaries(size):
    data = (b"Z" * min(size, s.BLOCK)) + Random(314).randbytes(max(0, size - s.BLOCK))
    blob, keys = _seal(data)
    for key, password in zip(keys, PASSWORDS, strict=True):
        assert _open(blob, key, password) == data


@pytest.fixture(scope="module")
def small():
    data = b"independent portable recovery test"
    blob, keys = _seal(data)
    return data, blob, keys


def _pieces(data, blob):
    # Short records do not compress and have exactly one frame.
    assert 0 < len(data) < 64
    width = len(blob) // 9 - s.SECTOR
    return ((len(s.FILE_MAGIC), s.SECTOR), (s.PREFIX, s.SECTOR), (9 * s.SECTOR, width))


def _damage(blob, pieces, available):
    result = bytearray(blob)
    for base, width in pieces:
        for i in set(range(9)).difference(available):
            result[base + i * width] ^= 1
    return bytes(result)


def test_every_minimum_and_insufficient_set(small):
    data, blob, keys = small
    pieces = _pieces(data, blob)
    for available in combinations(range(9), 5):
        assert _open(_damage(blob, pieces, available), keys[1], PASSWORDS[1]) == data
    for available in combinations(range(9), 4):
        with pytest.raises(Refused):
            _open(_damage(blob, pieces, available), keys[0], PASSWORDS[0])


def test_degraded_read_and_complete_write_checks(small):
    data, blob, keys = small
    for piece in _pieces(data, blob):
        partial = _damage(blob, [piece], range(5))
        assert _open(partial, keys[0], PASSWORDS[0]) == data
        with ExitStack() as stack, pytest.raises(Refused):
            s._restore(_fd(stack, partial), keys[0], PASSWORDS[0], lambda *_: None,
                       3, source=_fd(stack, data))
        with pytest.raises(Refused):
            _open(_damage(blob, [piece], range(4)), keys[0], PASSWORDS[0])


def test_binding_and_format(small):
    data, blob, keys = small
    second, other = _seal(data)
    assert second != blob
    with pytest.raises(InvalidTag):
        _open(blob, keys[0], PASSWORDS[1])
    with pytest.raises(InvalidTag):
        _open(blob, keys[1][:-1] + bytes([keys[1][-1] ^ 1]), PASSWORDS[1])
    with pytest.raises(Refused):
        _open(blob, other[1], PASSWORDS[1])
    for base, width in _pieces(data, blob):
        mixed = bytearray(blob)
        for i in range(9):
            start = base + width * i
            length = s.META_WIDTH if base == len(s.FILE_MAGIC) else 10 if base == s.PREFIX else width
            mixed[start:start + length] = second[start:start + length]
        with pytest.raises(Refused):
            _open(bytes(mixed), keys[0], PASSWORDS[0])
    for changed in (blob + b".", blob[:-1], blob[:13],
                    blob.replace(s.FILE_MAGIC, portable.FILE_MAGIC)):
        with pytest.raises(Refused):
            _open(changed, keys[0], PASSWORDS[0])
    with pytest.raises(Refused):
        portable.recover(blob, keys[0], PASSWORDS[0])


def test_reordered_and_duplicated_frames():
    # Deterministic raw (uncompressed) record lengths, different content per frame.
    data = Random(100).randbytes(2 * s.BLOCK)
    blob, keys = _seal(data)
    start = 0
    stride = 9 * (s.SECTOR + s._aligned((s.BLOCK + 20) // 5 - s.INLINE))
    a, b = blob[start:start + stride], blob[start + stride:start + 2 * stride]
    for frames in (b + a, a + a, b):
        with pytest.raises(Refused):
            _open(blob[:start] + frames + blob[start + 2 * stride:], keys[0], PASSWORDS[0])


def test_short_io_and_failure(monkeypatch):
    read, write = os.pread, os.pwrite
    with ExitStack() as stack:
        fd = _fd(stack)
        monkeypatch.setattr(os, "pwrite", lambda fd, buf, pos: write(fd, buf[:2], pos))
        assert s._put(fd, 0, b"content") == 7
        monkeypatch.setattr(os, "pread", lambda fd, n, pos: read(fd, min(2, n), pos))
        assert s._take(fd, 0, 7) == b"content"
        with pytest.raises(Refused):
            s._take(fd, 0, 8)
        monkeypatch.setattr(os, "pwrite", lambda *_: 0)
        with pytest.raises(Refused):
            s._put(fd, 0, b"content")


def test_refuse_changed_source_and_named_output(tmp_path):
    with ExitStack() as stack:
        src = _fd(stack, b"original")
        target = _fd(stack)
        keys = _fd(stack), _fd(stack)
        with (tmp_path / "visible").open("xb") as out, pytest.raises(Refused):
            s.seal_file(src, out.fileno(), keys, PASSWORDS, lambda *_: None)
        with pytest.raises(Refused):
            s.seal_file(src, target, keys, PASSWORDS[:1] * 2, lambda *_: None)

        def edit(phase, done):
            if phase == 2 and done > 0:
                os.pwrite(src, b"modified", 0)

        with pytest.raises(Refused):
            s.seal_file(src, target, keys, PASSWORDS, edit)
        assert all(os.fstat(fd).st_nlink == 0 for fd in (target, *keys))


def test_desktop_dispatch_reads_v1_and_writes_v2():
    """Exercise the actual -IB helper over its inherited descriptor protocol."""
    import fcntl
    import subprocess
    import sys

    launch = """
import fcntl, os, sys
fds = [fcntl.fcntl(int(fd), fcntl.F_DUPFD_CLOEXEC, 7) for fd in sys.argv[3:]]
for dst, src in enumerate(fds, 3):
    os.dup2(src, dst, inheritable=True)
os.execv(sys.executable, [sys.executable, '-IB', sys.argv[1], sys.argv[2]])
"""

    def invoke(action, fds, passwords):
        return subprocess.run(
            [sys.executable, "-IB", "-c", launch, portable.__file__, action, *map(str, fds)],
            input=b"\n".join(passwords) + b"\n", capture_output=True, pass_fds=fds, timeout=90,
        )

    data = b"previous format compatibility"
    blob, keys = portable.protect(data, PASSWORDS)
    with ExitStack() as stack:
        src = _fd(stack, blob)
        key = _fd(stack, keys[1])
        out = _fd(stack)
        result = invoke("open", (src, out, key), PASSWORDS[1:])
        assert result.returncode == 0 and _bytes(out) == data
        assert result.stdout.splitlines()[-1] == (
            sha256(data).hexdigest() + " " + sha256(blob).hexdigest()
        ).encode()
        target, first, second = (_fd(stack) for _ in range(3))
        result = invoke("seal", (out, target, first, second), PASSWORDS)
        assert result.returncode == 0 and _bytes(target).startswith(s.FILE_MAGIC)
        assert _bytes(second).startswith(s.KEY_MAGIC)
        assert all(p not in result.stdout + result.stderr for p in PASSWORDS)
        result = invoke("open", (target, _fd(stack), key), PASSWORDS[1:])
        assert result.returncode == 2

        def check(archive, selected, password, success, action="check-recovery"):
            fd = os.memfd_create("pq-test", os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
            stack.callback(os.close, fd)
            os.fchmod(fd, 0o600)
            result = invoke(action, (archive, fd, selected), [password])
            fcntl.fcntl(fd, fcntl.F_ADD_SEALS, fcntl.F_SEAL_WRITE | fcntl.F_SEAL_SHRINK
                        | fcntl.F_SEAL_GROW | fcntl.F_SEAL_SEAL)
            assert result.returncode == (0 if success else 2)
            assert _bytes(fd) == (data if success else b"")
            assert b"T " not in result.stdout and not result.stderr
            if success:
                assert result.stdout.splitlines()[-1] == (
                    sha256(data).hexdigest() + " " + sha256(_bytes(archive)).hexdigest()
                ).encode()

        check(src, key, PASSWORDS[1], False)  # Legacy recovery uses ordinary open only.
        check(target, first, PASSWORDS[0], False)  # An authentic owner is still not recovery.
        check(target, second, PASSWORDS[0], False)
        check(target, second, PASSWORDS[1], True)
        check(target, first, PASSWORDS[0], True, "open")


def test_single_sector_damage_and_alignment(small):
    data, blob, keys = small
    assert len(blob) % s.SECTOR == 0
    for offset in range(0, len(blob), s.SECTOR):
        damaged = blob[:offset] + bytes(s.SECTOR) + blob[offset + s.SECTOR:]
        assert _open(damaged, keys[0], PASSWORDS[0]) == data
    # An uncompressed frame has a second band containing payload tails.
    data = Random(1337).randbytes(s.BLOCK + 1)
    blob, keys = _seal(data)
    stride = s._aligned((s.BLOCK + 20) // 5 - s.INLINE)
    for base, width in ((0, s.SECTOR), (9 * s.SECTOR, stride)):
        damaged = bytearray(blob)
        for i in (1, 3, 5, 7):
            pos = base + width * i
            damaged[pos:pos + s.SECTOR] = bytes(s.SECTOR)
        assert _open(bytes(damaged), keys[1], PASSWORDS[1]) == data
        damaged[base:base + s.SECTOR] = bytes(s.SECTOR)
        with pytest.raises(Refused):
            _open(bytes(damaged), keys[1], PASSWORDS[1])


def test_space_check_before_restore(monkeypatch, small):
    import errno
    from types import SimpleNamespace

    _, blob, keys = small
    monkeypatch.setattr(os, "fstatvfs",
                        lambda _: SimpleNamespace(f_blocks=100, f_bavail=0, f_frsize=4096))
    with pytest.raises(OSError) as exc:
        _open(blob, keys[1], PASSWORDS[1])
    assert exc.value.errno == errno.ENOSPC


def test_private_read_size_checked_before_write(monkeypatch, small):
    import errno

    _, blob, keys = small
    monkeypatch.setattr(s.resource, "getrlimit", lambda _: (4, 4))
    with ExitStack() as stack:
        target = os.memfd_create("pq-test", os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
        stack.callback(os.close, target)
        os.fchmod(target, 0o600)
        with pytest.raises(OSError) as exc:
            s.open_file(_fd(stack, blob), target, _fd(stack, keys[1]), PASSWORDS[1],
                        lambda *_: None, recovery_only=True)
        assert exc.value.errno == errno.EFBIG and os.fstat(target).st_size == 0
