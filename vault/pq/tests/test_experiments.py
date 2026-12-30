"""CPU component controls. Never open personal files or a persistent vault."""

import math
import random
from itertools import combinations

import pytest
from cryptography.exceptions import InvalidTag

from experiments import baseline, codecs, history, layouts, parity
from prokyon.providers import Refused
from prokyon.storage import Ninefold


def test_minimum_sets_and_below_threshold():
    parts = Ninefold.split(b"z" * 321)
    for selection in combinations(parts, 5):
        assert Ninefold.join(selection, 321) == b"z" * 321
    for selection in combinations(parts, 4):
        with pytest.raises(Refused):
            Ninefold.join(selection, 321)


def test_encrypted_maps_and_partial_read():
    with baseline.streams() as store:
        entries = [store.put(b"first"), store.put(b"second")]
        index = store.index(entries)
        assert store.lookup(index) == entries
        assert history.read_range(store, index, 3, 6) == b"stseco"
        assert history.read_range(store, index, 0, 5) == b"first"
        assert store.stats()["nonces_and_tags"] == 3 * 28
        # Correct key and ciphertext must match each independent record.
        store.keys[entries[1].ordinal] = store.keys[entries[0].ordinal]
        with pytest.raises(InvalidTag):
            store.get(entries[1])


@pytest.mark.parametrize("name", codecs.LEVELS)
def test_fresh_frames(name):
    if name in ("brotli", "lz4"):
        pytest.importorskip(name)
    raw = b"repeat" * 1000
    for level in codecs.LEVELS[name]:
        blob = codecs.compress(name, level, raw)
        assert codecs.expand(name, blob, len(raw)) == raw
        with pytest.raises(ValueError):
            codecs.expand(name, blob, len(raw) + 1)
        with pytest.raises(ValueError):
            codecs.expand(name, blob, len(raw) - 1)


@pytest.mark.parametrize("size", [0, 1, 4095, 4096, 4097, 98305])
def test_sparse_tails(size):
    data = bytearray(size)
    if size:
        data[-1] = 42
    blob = layouts.omit_zeros(data)
    assert layouts.restore_zeros(blob, size) == data
    with pytest.raises(ValueError):
        layouts.restore_zeros(blob + b"x", size)


def test_telemetry_and_tiny_dictionary():
    rng = random.Random(400)
    raw = rng.randbytes(4096)
    assert layouts.merge_bytes(layouts.split_bytes(raw)) == raw
    with pytest.raises(ValueError):
        layouts.split_bytes(b"short")
    assert layouts.tiny(64)["objects_incl_indexes"] == 5
    assert layouts.tiny(64, dictionary=True)["objects_incl_indexes"] == 6


def test_chunk_round_trip():
    pytest.importorskip("pyfastcdc")
    data = random.Random(6).randbytes(9 * baseline.MIB)
    for target in history.SIZES:
        for method in ("fixed", "paired" if target == 8 * baseline.MIB else "fastcdc"):
            assert b"".join(history.chunks(data, target, method)) == data


def test_revisions_and_insertion_shift():
    size = 512 * 1024
    fixed = history.trial("insert", "fixed", 65536, size)
    assert len(fixed["history"]) == baseline.HISTORY
    assert fixed["source"] > size * baseline.HISTORY
    assert fixed["history"][0]["reused"] == 0


@pytest.mark.parametrize("threshold", [5, 6, 7, 8])
def test_alternate_threshold_has_reduced_tolerance(threshold):
    sizes = parity.profile(threshold, bytes(8193))
    assert sizes["lost_tolerance"] == 9 - threshold
    assert sizes["subsets_verified"] == math.comb(9, threshold)
    assert sizes["logical"] == 9 * math.ceil(8193 / threshold)


def test_stream_offsets_and_short_final_stripe():
    from experiments.streaming import spans, stream

    assert list(spans(88, 32)) == [(0, 32, 0), (32, 32, 7), (64, 24, 14)]
    with pytest.raises(ValueError):
        list(spans(33, 32))
    trial = stream(bytes(32768), 8192, 2)
    assert trial["logical"] == 9 * (4 * math.ceil(8192 / 5) + math.ceil(28 / 5))
