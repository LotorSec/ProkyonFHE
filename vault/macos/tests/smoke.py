#!/usr/bin/env python3
"""Run python3 macos/tests/smoke.py /path/to/prokyon-vault on Linux or macOS."""

import json
import os
from pathlib import Path
import secrets
import subprocess
import sys
import tempfile


def require(ok, message):
    if not ok:
        raise SystemExit("FAIL " + message)


def exercise(helper, root):
    parent, source, output, rejected = (root / n for n in ("parent", "source", "out", "rejected"))
    for folder in (parent, source, output, rejected):
        folder.mkdir(mode=0o700)
    password = secrets.token_urlsafe(32)
    env = {"PATH": "/usr/bin:/bin", "HOME": str(root), "TMPDIR": str(root),
           "XDG_RUNTIME_DIR": str(root), "LANG": "C.UTF-8", "GOMAXPROCS": "2"}

    def session(*steps, init=False, wrong=False):
        first = dict(op="init" if init else "open", parent=str(parent),
                     password=secrets.token_urlsafe(32) if wrong else password)
        requests = [(not wrong, first), *steps]
        wire = b"".join(json.dumps(r, ensure_ascii=False).encode() + b"\n" for _, r in requests)
        result = subprocess.run([helper], cwd=root, env=env, input=wire, timeout=90,
                                stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
        lines = result.stdout.splitlines(keepends=True)
        require(len(lines) == len(requests), "expected one JSONL reply per request")
        for index, (line, (ok, request)) in enumerate(zip(lines, requests)):
            label = f"{request['op']} reply {index}"
            require(line.endswith(b"\n"), "unterminated " + label)
            reply = json.loads(line.decode("utf-8"))
            require(isinstance(reply, dict) and reply.get("ok") is ok, "unexpected " + label)
            if not ok:
                require(isinstance(reply.get("error"), str) and reply["error"], "missing error in " + label)
        require(result.returncode == 0 or (wrong and result.returncode == 1), "helper exit status")
        return reply

    folder = ["Documents", "旅行"]
    large, empty, note = "blocks.bin", "empty.bin", "東京.txt"
    text = "Résumé — こんにちは\nSecond line\n"
    # Each 4 KiB block is distinct so a byte check also catches reordering.
    payload = b"".join(i.to_bytes(4, "big") + bytes(4092) for i in range(512)) + b"unaligned tail"
    files = {large: payload, empty: b"", note: text.encode()}
    for name in (large, empty):
        (source / name).write_bytes(files[name])

    def file_request(op, name, path):
        return dict(op=op, dir=folder, name=name, path=str(path / name))

    session(init=True)
    session(wrong=True)
    session((True, dict(op="mkdir", dir=[], name=folder[0])),
            (True, dict(op="mkdir", dir=folder[:1], name=folder[1])),
            (True, dict(op="write", dir=folder, name=note, text=text)),
            (True, file_request("import", large, source)),
            (True, file_request("import", empty, source)),
            (False, file_request("import", large, source)),
            (False, dict(op="write", dir=folder, name=note, text="replacement")),
            (False, dict(op="write", dir=folder, name="../invalid.txt", text="invalid")),
            (False, dict(op="list", dir=[".."])))
    listing = session((True, dict(op="list", dir=folder)))["entries"]
    require(len(listing) == len(files) and {item["name"] for item in listing} == files.keys(),
            "unexpected nested listing")
    for item in listing:
        require(item["folder"] is False and item["size"] == len(files[item["name"]]), "file metadata")
    session(*[(True, file_request("export", name, output)) for name in files],
            (False, file_request("export", "missing.bin", rejected)),
            (False, file_request("import", "missing.bin", source)),
            (False, file_request("export", large, output)))
    for name, data in files.items():
        require((output / name).read_bytes() == data, "round trip")
    require(not any(rejected.iterdir()), "missing file left output")

    # Damage the last byte of this fixture's only large ciphertext after closing.
    # Every earlier block must remain unpublished if the final block fails.
    backing = parent / ".prokyon-vault"
    candidates = [p for p in backing.rglob("*") if p.is_file() and p.stat().st_size > len(payload)]
    require(len(candidates) == 1, "expected a single large encrypted fixture")
    with candidates[0].open("r+b") as file:
        file.seek(-1, os.SEEK_END)
        changed = file.read(1)[0] ^ 1
        file.seek(-1, os.SEEK_END)
        file.write(bytes([changed]))
    session((False, file_request("export", large, rejected)))
    require(not any(rejected.iterdir()), "damaged export left output or a staging file")
    require((source / large).read_bytes() == payload, "source changed")


if __name__ == "__main__":
    require(len(sys.argv) == 2, __doc__)
    os.umask(0o077)
    try:
        helper = Path(sys.argv[1]).resolve(strict=True)
        with tempfile.TemporaryDirectory(prefix="prokyon-smoke-") as directory:
            exercise(helper, Path(directory).resolve(strict=True))
    except Exception as error:
        # Never echo a request, helper response, passphrase, path or file content.
        sys.exit("FAIL helper smoke test " + type(error).__name__)
    print("PASS helper protocol, round trips, validation and damaged export")
