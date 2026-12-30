"""Offline, positive ACVP replay. Public NIST test data only. See vault/docs/BUILD.md."""

import hashlib
import json
import platform
import subprocess
from pathlib import Path
from tempfile import TemporaryDirectory

import cryptography
from cryptography.hazmat.backends.openssl import backend
from cryptography.hazmat.primitives.asymmetric import mldsa, mlkem

CACHE = Path(__file__).resolve().parents[1] / ".local" / "acvp"
REV = "3adf0837732eab0f801b387692b2db2166687208"
BASE = f"https://raw.githubusercontent.com/usnistgov/ACVP-Server/{REV}/gen-val/json-files"
PINS = {
    "ML-KEM-keyGen-FIPS203": "1708c2d54d17a53577cd56694c002ef7a6687baaf05d567a077fee770a56d713",
    "ML-KEM-encapDecap-FIPS203": "42d4cf0816c9998fd43259ffd28773944be096a94dff2140346fa3f6de75f055",
    "ML-DSA-keyGen-FIPS204": "d4f2771fcb883f8cb77503b6e10416b0e2d4f7c20f5cd4998fa387a3b8ac9c8c",
    "ML-DSA-sigGen-FIPS204": "ba88872cab864233a00a440bd8702fc6592ab28c46f556d608c82e36a6b0d3b6",
    "SLH-DSA-keyGen-FIPS205": "37e3005b8c9592ea602157e46eb7d9cd17d95455b9c5fc0c1a1a4726609c8592",
    "SLH-DSA-sigGen-FIPS205": "88ebee9d9aa95a38cd4ecf6c0bb63668782c3af9a931acbcd6364f86e6693347",
}

KEM = "ML-KEM-1024"
ML = "ML-DSA-87"
SLH = "SLH-DSA-SHA2-256s"

# Fixed PKCS#8 (expanded keys) and SPKI prefixes for the three raw ACVP key sizes.
# Each wrapper is checked byte for byte against OpenSSL's keyGen output.
PKCS8 = {
    KEM: "30820c78020100300b060960864801650304040304820c6404820c60",
    ML: "30821338020100300b06096086480165030403130482132404821320",
    SLH: "308193020100300b0609608648016503040318048180",
}
SPKI = {
    KEM: "30820632300b06096086480165030404030382062100",
    ML: "30820a32300b060960864801650304031303820a2100",
    SLH: "3050300b0609608648016503040318034100",
}
SEEDS = {KEM: ("d", "z"), ML: ("seed",), SLH: ("skSeed", "skPrf", "pkSeed")}
KEY_ARGS = ("-inkey", "/dev/stdin", "-keyform", "DER")


def load_vectors(name, cache):
    raw = (cache / f"{name}.json").read_bytes()
    if hashlib.sha256(raw).hexdigest() != PINS[name]:
        raise ValueError(f"Unrecognized ACVP input {name}")
    data = json.loads(raw)
    if "-".join((data["algorithm"], data["mode"], data["revision"])) != name:
        raise ValueError(f"Wrong ACVP profile {name}")
    return data


def openssl(*args, key=b""):
    return subprocess.run(
        ["/usr/bin/openssl", *args], input=key, capture_output=True, check=True, timeout=30
    ).stdout


def match(actual, expected, field):
    if actual != expected:
        raise ValueError(f"Mismatch in {field}")


def check_keys(profile, test, private, public, work):
    seed = "".join(test[field] for field in SEEDS[profile])
    opts = () if profile == SLH else ("-encopt", "output_formats:priv-only")
    key = openssl("genpkey", "-algorithm", profile, "-pkeyopt", f"hexseed:{seed}",
                  "-outform", "DER", *opts)
    match(key, private, "expanded key")
    match(openssl("pkey", "-pubout", "-outform", "DER", key=key), public, "public key")

    # Additional randomized operations use the generated keys and fresh provider entropy.
    message = b"synthetic ACVP round trip"
    if profile == KEM:
        sk = mlkem.MLKEM1024PrivateKey.from_seed_bytes(bytes.fromhex(seed))
        match(sk.public_key().public_bytes_raw(), bytes.fromhex(test["ek"]), "PyCA KEM key")
        pk = mlkem.MLKEM1024PublicKey.from_public_bytes(bytes.fromhex(test["ek"]))
        secret, ciphertext = pk.encapsulate()
        match(sk.decapsulate(ciphertext), secret, "PyCA shared secret")
    elif profile == ML:
        sk = mldsa.MLDSA87PrivateKey.from_seed_bytes(bytes.fromhex(seed))
        match(sk.public_key().public_bytes_raw(), bytes.fromhex(test["pk"]), "PyCA DSA key")
        pk = mldsa.MLDSA87PublicKey.from_public_bytes(bytes.fromhex(test["pk"]))
        pk.verify(sk.sign(message), message)
    else:
        sign_and_verify(key, public, message, work)


def check_kem(test, private, public, work):
    ct = bytes.fromhex(test["c"])
    secret = bytes.fromhex(test["k"])
    if "m" in test:
        output = work / "shared"
        actual = openssl("pkeyutl", "-encap", "-pubin", *KEY_ARGS, "-secret", output,
                         "-pkeyopt", "hexikme:" + test["m"], key=public)
        match(actual, ct, "ciphertext")
        match(output.read_bytes(), secret, "encapsulated secret")
        output.unlink()
    src = work / "ciphertext"
    src.write_bytes(ct)
    match(openssl("pkeyutl", "-decap", *KEY_ARGS, "-in", src, key=private),
          secret, "decapsulated secret")


def sign_and_verify(private, public, message, work, *, context="", entropy=None, expected=None):
    src, sig = work / "message", work / "signature"
    src.write_bytes(message)
    args = (*KEY_ARGS, "-rawin", "-in", src)
    if context:
        args += ("-pkeyopt", "hexcontext-string:" + context)
    opts = ()
    if expected is not None:
        opts = ("-pkeyopt", "deterministic:1" if entropy is None else "hextest-entropy:" + entropy)
    signature = openssl("pkeyutl", "-sign", *args, *opts, key=private)
    if expected is not None:
        match(signature, expected, "signature")
    sig.write_bytes(signature)
    openssl("pkeyutl", "-verify", "-pubin", *args, "-sigfile", sig, key=public)


def check_case(mode, group, case, work):
    profile = group["parameterSet"]
    private = bytes.fromhex(PKCS8[profile] + case["dk" if profile == KEM else "sk"])
    public = bytes.fromhex(SPKI[profile] + case["ek" if profile == KEM else "pk"])
    if mode == "keyGen":
        check_keys(profile, case, private, public, work)
    elif mode == "encapDecap":
        check_kem(case, private, public, work)
    elif mode == "sigGen":
        entropy = None
        if not group["deterministic"]:
            entropy = case["rnd" if profile == ML else "additionalRandomness"]
        message = bytes.fromhex(case["message"])
        signature = bytes.fromhex(case["signature"])
        sign_and_verify(private, public, message, work, context=case["context"],
                        entropy=entropy, expected=signature)
        if profile == ML:
            pk = mldsa.MLDSA87PublicKey.from_public_bytes(bytes.fromhex(case["pk"]))
            pk.verify(signature, message, bytes.fromhex(case["context"]))
    else:
        raise ValueError("Unrecognized mode")


def selected_groups(data):
    for group in data["testGroups"]:
        if group["parameterSet"] not in SEEDS:
            continue
        if data["mode"] == "encapDecap" and group["function"] not in ("encapsulation", "decapsulation"):
            continue
        if data["mode"] == "sigGen" and (group["signatureInterface"], group["preHash"]) != ("external", "pure"):
            continue
        yield group


def replay(cache=CACHE):
    sources, groups, round_trips = {}, [], {}
    with TemporaryDirectory(dir=cache) as tmp:
        for name, digest in PINS.items():
            data = load_vectors(name, cache)
            sources[name] = {"url": f"{BASE}/{name}/internalProjection.json", "sha256": digest}
            for group in selected_groups(data):
                passed = []
                for test in group["tests"]:
                    if group.get("function") == "decapsulation" and test["testPassed"] is not True:
                        continue
                    try:
                        check_case(data["mode"], group, test, Path(tmp))
                    except Exception as exc:
                        raise RuntimeError(f"{name} tgId={group['tgId']} tcId={test['tcId']} failed") from exc
                    passed.append(test["tcId"])
                profile = group["parameterSet"]
                if data["mode"] == "keyGen":
                    round_trips[profile] = len(passed)
                groups.append({
                    "source": name, "profile": profile, "tgId": group["tgId"],
                    "operation": group.get("function", data["mode"]),
                    "passed_tcIds": passed,
                })
    count = sum(len(g["passed_tcIds"]) for g in groups)
    match(count, 134, "ACVP selection count")
    return {
        "scope": "Local positive known-answer tests only",
        "python": platform.python_version(), "cryptography": cryptography.__version__,
        "backend": backend.openssl_version_text(), "openssl_cli": openssl("version").decode().strip(),
        "acvp_commit": REV, "sources": sources, "groups": groups,
        "passed_acvp_cases": count, "additional_randomized_round_trips": round_trips,
    }


if __name__ == "__main__":
    print(json.dumps(replay(), indent=2))
