"""Regression checks for the public, offline ACVP replay tool."""

from pathlib import Path
from tempfile import TemporaryDirectory

import pytest

from tools import vectors


def test_offline_acvp_replay():
    result = vectors.replay()
    assert result["passed_acvp_cases"] == 134
    assert result["additional_randomized_round_trips"] == {
        "ML-KEM-1024": 25,
        "ML-DSA-87": 25,
        "SLH-DSA-SHA2-256s": 10,
    }
    assert len(result["sources"]) == 6
    cases = [(g["source"], g["tgId"], g["passed_tcIds"]) for g in result["groups"]]
    assert cases == [
        ("ML-KEM-keyGen-FIPS203", 3, list(range(51, 76))),
        ("ML-KEM-encapDecap-FIPS203", 3, list(range(51, 76))),
        ("ML-KEM-encapDecap-FIPS203", 6, [96, 98, 99, 101, 104]),
        ("ML-DSA-keyGen-FIPS204", 3, list(range(51, 76))),
        ("ML-DSA-sigGen-FIPS204", 5, list(range(61, 76))),
        ("ML-DSA-sigGen-FIPS204", 17, list(range(241, 256))),
        ("SLH-DSA-keyGen-FIPS205", 9, list(range(81, 91))),
        ("SLH-DSA-sigGen-FIPS205", 23, list(range(195, 202))),
        ("SLH-DSA-sigGen-FIPS205", 59, list(range(507, 514))),
    ]


def test_cache_requires_matching_pins_before_parsing():
    with TemporaryDirectory(dir=vectors.CACHE.parent) as temp:
        cache = Path(temp)
        with pytest.raises(FileNotFoundError):
            vectors.replay(cache)
        (cache / "ML-KEM-keyGen-FIPS203.json").write_bytes(b"unrecognized fixture")
        with pytest.raises(ValueError, match="Unrecognized ACVP input"):
            vectors.replay(cache)


def test_mismatched_provider_output_fails_replay(monkeypatch):
    monkeypatch.setattr(vectors, "openssl", lambda *args, **kwargs: b"")
    with pytest.raises(RuntimeError, match="ML-KEM-keyGen-FIPS203 tgId=3 tcId=51 failed"):
        vectors.replay()
