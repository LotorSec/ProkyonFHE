"""Three-client matched BGV and plaintext benchmark. Linux, Python and NumPy."""
import argparse
import csv
import hashlib
import json
import math
import os
from pathlib import Path
import re
import signal
from statistics import median
import subprocess
import tempfile
import time

for k in ("OMP_NUM_THREADS", "OPENBLAS_NUM_THREADS", "MKL_NUM_THREADS"):
    os.environ[k] = "1"
from bench import fixture, np

if not __debug__:
    raise RuntimeError("Validation requires Python assertions.")
ARMS = ("release", "candidate", "clear")
# Balanced positions over six rounds, with encrypted order alternating.
ORDER = ("012", "210", "201", "102", "021", "120")
FIELDS = ("pack_encrypt_ns", "join_ns", "checked_decode_ns")
HISTORIC_Q25_US = 15.673


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def write(path, data):
    with path.open("x") as f:
        json.dump(data, f, indent=2, allow_nan=False)
        f.write("\n")


def pct(a, q):
    return sorted(a)[math.ceil(len(a) * q) - 1]


def inputs(folder, count, seed):
    cfg = []
    for i in range(3):
        d = folder / str(i)
        d.mkdir()
        fixture(d, count, 0, seed + i)
        cfg.append(dict(seed=seed+i, raw=sha(d/"packed"), oracle=sha(d/"oracle"),
                        cpu=f"{3*i}-{3*i+2}"))
    return cfg


def launch(case, folder, cfg, n, binary, arm):
    case.mkdir()
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("PROKYON_", "NINEFOLD_", "VEILRUN_"))}
    env.update(PROKYON_SHM="1", PROKYON_DIRECT="1", PROKYON_PIN_LANES="1",
               PROKYON_INLINE_REPLAY="1", PROKYON_TEST_BARRIER="1")
    procs = []
    starts = []
    args = [str(n)] if arm == "clear" else ["wide", str(n), "0"]
    def timeout(*_):
        raise TimeoutError("Worker setup or release timed out")
    old = signal.signal(signal.SIGALRM, timeout)
    try:
        signal.alarm(45)
        begin = time.monotonic_ns()
        for i, row in enumerate(cfg):
            d = folder / str(i)
            with (case / f"{i}.csv").open("xb") as out:
                procs.append(subprocess.Popen(
                    ["taskset", "-c", row["cpu"], binary, *args, d/"packed", d/"out"],
                    env=env, stdout=out, stdin=subprocess.PIPE, stderr=subprocess.PIPE,
                    start_new_session=True, bufsize=0))
        for proc in procs:
            lines = []
            while True:
                line = proc.stderr.readline()
                if not line:
                    raise RuntimeError(b"".join(lines).decode(errors="replace"))
                lines.append(line)
                if line == b"ready\n":
                    break
            starts.append(b"".join(lines))
        signal.alarm(120)
        go = time.monotonic_ns()
        for proc in procs:
            if proc.stdin.write(b"G") != 1:
                raise RuntimeError("Release failed")
        for proc in procs:
            if proc.wait(timeout=100):
                raise RuntimeError(proc.stderr.read().decode(errors="replace"))
        finish = time.monotonic_ns()
        signal.alarm(0)
        files = []
        for i, proc in enumerate(procs):
            log = case / f"{i}.log"
            log.write_bytes(starts[i] + proc.stderr.read())
            d = folder / str(i)
            assert (d/"out").stat().st_size == n * 8192
            digest = sha(d/"out")
            assert digest == cfg[i]["oracle"] and sha(d/"packed") == cfg[i]["raw"]
            files.append(dict(digest=digest, csv=sha(case/f"{i}.csv"), log=sha(log)))
            (d/"out").unlink()
        write(case/"checks.json", dict(arm=arm, binary=sha(binary), cfg=cfg, files=files,
                                      begin=begin, go=go, finish=finish))
    finally:
        signal.alarm(0)
        signal.signal(signal.SIGALRM, old)
        for proc in procs:
            if proc.poll() is None:
                os.killpg(proc.pid, signal.SIGTERM)
                proc.wait()
            proc.stdin.close()
            proc.stderr.close()


def audit(case, cfg, n, arm, fingerprint, previous):
    meta = json.loads((case/"checks.json").read_text())
    assert meta["arm"] == arm and meta["binary"] == fingerprint and meta["cfg"] == cfg
    assert len(meta["files"]) == 3
    begin, go, finish = (meta[k] for k in ("begin", "go", "finish"))
    assert previous < begin < go < finish
    first, last, latency, checked = [], [], [], []
    stages = {k: [] for k in FIELDS} if arm != "clear" else {}
    for i, f in enumerate(meta["files"]):
        log, data = case / f"{i}.log", case / f"{i}.csv"
        assert (sha(log), sha(data), cfg[i]["oracle"]) == (f["log"], f["csv"], f["digest"])
        t = log.read_text()
        assert "pin_lanes=" + ",".join(map(str, range(3*i, 3*i+3))) + " " in t
        if arm == "clear":
            assert "transport=direct_natural_shm" in t
            assert "request_bytes=16897 response_bytes=8200 setup_bytes=130" in t
            assert "mismatched_reply=rejected_before_decode\nready\nfirst_ns=" in t
        else:
            assert "encryption_mode=public_key transport=shared_ciphertext direct_request=1" in t
            assert "packing=parallel replay_schedule=inline_after_send" in t
            assert "request_bytes=221377 response_bytes=110664 setup_bytes=130" in t
            assert "mismatched_reply=rejected_before_decryption\nready\nfirst_ns=" in t
        first.append(int(re.search(r"first_ns=(\d+)", t)[1]))
        last.append(int(re.search(r"last_ns=(\d+)", t)[1]))
        assert go <= first[-1] < last[-1] <= finish
        with data.open() as stream:
            rows = list(csv.DictReader(stream))
        assert len(rows) == n
        assert sum(int(r["total_ns"]) for r in rows) <= last[-1] - first[-1]
        for j, row in enumerate(rows):
            duration = int(row["total_ns"])
            assert int(row["sample"]) == j
            assert 0 < int(row["arithmetic_ns"]) <= duration <= int(row["checked_total_ns"])
            if stages:
                assert row["phase"] == "warm" and int(row["setup_ns"]) == 0
                assert duration >= sum(int(row[k]) for k in FIELDS)
                assert int(row["join_ns"]) >= max(int(row["worker_ns"]), int(row["verifier_ns"]))
                for k in FIELDS:
                    assert int(row[k]) > 0
                    stages[k].append(int(row[k]))
            latency.append(duration)
            checked.append(int(row["checked_total_ns"]))
    outputs = n * 3 * 4096
    return dict(first_to_last=outputs*1e9/(max(last)-min(first)), warm_wall=outputs*1e9/(finish-go),
                launch_wall=outputs*1e9/(finish-begin), latency_us=median(latency)/1000,
                p95_us=pct(latency, .95)/1000, p99_us=pct(latency, .99)/1000,
                checked_us=median(checked)/1000,
                **{k[:-2]+"us": median(v)/1000 for k,v in stages.items()}), finish


def summarize(records, n):
    summary = {}
    for arm in ARMS:
        col = [r[arm] for r in records]
        summary[arm] = {k: median(c[k] for c in col) for k in col[0]}
        summary[arm].update(verified_outputs=3*4096*n*len(col),
                            warm_above_10M=sum(c["warm_wall"] > 1e7 for c in col),
                            minimum_warm_wall=min(c["warm_wall"] for c in col))
    clear = pct([r["clear"]["latency_us"] for r in records], .25)
    summary["clear_q25_us"] = clear
    for arm in ARMS[:2]:
        row = summary[arm]
        ratios = [r[arm]["latency_us"]/r["clear"]["latency_us"] for r in records]
        row.update(service_over_clear_q25=row["latency_us"]/clear,
                   service_over_historical_15_673_us=row["latency_us"]/HISTORIC_Q25_US,
                   paired_ratio=median(ratios), paired_under_50=sum(x < 50 for x in ratios))
    summary["service_reduction_pct"] = 100*(1-summary["candidate"]["latency_us"]/summary["release"]["latency_us"])
    summary["service_wins"] = sum(r["candidate"]["latency_us"] < r["release"]["latency_us"] for r in records)
    summary["warm_wall_wins"] = sum(r["candidate"]["warm_wall"] > r["release"]["warm_wall"] for r in records)
    summary["warm_wall_gain_pct"] = 100*(summary["candidate"]["warm_wall"]/summary["release"]["warm_wall"] - 1)
    return {"summary": summary, "rounds": records}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="op", required=True)
    p = sub.add_parser("run")
    p.add_argument("output", type=Path)
    for arm in ARMS:
        p.add_argument(arm, type=Path)
    p.add_argument("--rounds", type=int, default=12)
    p.add_argument("--requests", type=int, default=2800)
    p.add_argument("--seed", type=int, default=1503000)
    sub.add_parser("verify").add_argument("output", type=Path)
    args = ap.parse_args()
    running = args.op == "run"
    root = args.output
    if running:
        assert os.sched_getaffinity(0) >= set(range(9))
        bins = {arm: getattr(args, arm).resolve(strict=True) for arm in ARMS}
        manifest = dict(rounds=args.rounds, requests=args.requests, seed=args.seed,
                        binaries={arm: sha(p) for arm, p in bins.items()},
                        numpy=np.__version__, warmups=4, clients=3,
                        host=os.uname().machine, kernel=os.uname().release)
        root.mkdir(mode=0o700)
        write(root/"manifest.json", manifest)
    else:
        manifest = json.loads((root/"manifest.json").read_text())
    n = manifest["requests"]
    assert 100 <= n <= 100000 and manifest["rounds"] > 0
    assert manifest["clients"] == 3 and manifest["warmups"] == 4
    records, seen, previous = [], set(), 0
    for i in range(manifest["rounds"]):
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            cfg = inputs(folder, n, manifest["seed"]+3*i)
            for lane in cfg:
                assert lane["raw"] not in seen
                seen.add(lane["raw"])
            row = {}
            for a in ORDER[i % len(ORDER)]:
                arm = ARMS[int(a)]
                case = root / f"{i:02d}_{arm}"
                if running:
                    launch(case, folder, cfg, n, bins[arm], arm)
                metrics, previous = audit(case, cfg, n, arm, manifest["binaries"][arm], previous)
                row[arm] = metrics
                if running:
                    print(f"{i+1:2} {arm:9} {metrics['latency_us']:8.3f} us   {metrics['warm_wall']/1e6:7.3f} M/s", flush=True)
            records.append(row)
    results = summarize(records, n)
    if running:
        write(root/"results.json", results)
    else:
        assert results == json.loads((root/"results.json").read_text())
    print(json.dumps(results["summary"], indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
