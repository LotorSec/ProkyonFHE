"""Measure both encrypted workers with alternating order and matched inputs."""

import json
from pathlib import Path
from statistics import median

from multi import audit, launch, sha


BASE = "packed_decode_reads"
NEW = "packed_owner"
CLOCKS = ("warm_wall", "launch_wall", "first_to_last")


def pairs(folder, *, rounds=12, requests=2800):
    if not __debug__:
        raise RuntimeError("Keep validation enabled when running this benchmark.")
    folder.mkdir()
    seen = set()
    rows = []
    for index in range(rounds):
        pair = {}
        expected = None
        for name in ((NEW, BASE) if index % 2 else (BASE, NEW)):
            case = folder / f"{index}_{name}"
            print(f"Pair {index + 1} of {rounds}, {name}", flush=True)
            launch(case, requests, 1, name, clients=3)
            trial = audit(case)
            details = json.loads((case / "checks.json").read_text())
            assert sha(Path("bin", name)) == details["binary"]
            assert trial["outputs"] == 3 * 4096 * requests
            if expected is None:
                expected = details["cfg"]
                for client in expected:
                    assert client["raw"] not in seen
                    seen.add(client["raw"])
            else:
                assert details["cfg"] == expected
            pair[name] = dict(
                **trial["rates"][0],
                latency_us=trial["latency_us"],
                p95_us=trial["p95_us"],
                p99_us=trial["p99_us"],
                outputs=trial["outputs"],
            )
        rows.append(pair)
    summary = {}
    for name in (BASE, NEW):
        col = [r[name] for r in rows]
        summary[name] = {
            "median": {k: median(r[k] for r in col)
                       for k in (*CLOCKS, "latency_us", "p95_us", "p99_us")},
            "min_warm_wall": min(r["warm_wall"] for r in col),
            "above_10M": sum(r["warm_wall"] > 10_000_000 for r in col),
            "outputs": sum(r["outputs"] for r in col),
        }
    summary["synchronized_wins"] = sum(
        row[NEW]["warm_wall"] > row[BASE]["warm_wall"] for row in rows
    )
    return {"summary": summary, "rounds": rows}


if __name__ == "__main__":
    result = pairs(Path("trials"))
    Path("results.json").write_text(json.dumps(result, indent=2, allow_nan=False) + "\n")
    print(json.dumps(result["summary"], indent=2))
