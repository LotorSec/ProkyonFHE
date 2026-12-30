"""Print the desktop timing tables from an existing JSONL run. No dependencies."""
import json
import statistics
import sys
from pathlib import Path


def measure(sample, field):
    value = sample
    for key in field.split("."):
        value = value[key]
    return value * (1000 if field.endswith("_s") else 1e-6)


def table(title, rows, data):
    print(f"\n## {title}\n")
    print("| Operation | Median (ms) | Minimum (ms) | Maximum (ms) |")
    print("|---|---:|---:|---:|")
    for label, field in rows:
        samples = [measure(row, field) for row in data]
        cells = (statistics.median(samples), min(samples), max(samples))
        print("| " + label + " | " + " | ".join(f"{v:,.3f}" for v in cells) + " |")


def main(path):
    records = [json.loads(line) for line in path.read_text().splitlines()]
    if len(records) < 2 or any(r["run"] != n or r["warmup"] != (n == 0)
                               for n, r in enumerate(records)):
        raise ValueError("Expected one warmup followed by consecutive measured runs")
    data = records[1:]
    print(f"Measured runs: {len(data)}. Excluded one warmup.")
    table("A 16 MiB file", [
        ("Create a vault", "vault_ns.create"),
        ("Unlock and mount", "vault_ns.unlock"),
        ("Import and verify the file", "vault_ns.verified_import"),
        ("Lock and unmount", "vault_ns.lock"),
        ("Save a Standard snapshot", "vault_ns.standard_save"),
        ("Restore a Standard snapshot", "vault_ns.standard_restore"),
        ("Save a Ninefold snapshot", "vault_ns.ninefold_save"),
        ("Restore a Ninefold snapshot", "vault_ns.ninefold_restore"),
        ("File lock with verification (age)", "age_ns.seal"),
        ("Open the age file", "age_ns.open"),
        ("Create a PQ archive and check both credentials", "pq.seal_both_checks_s"),
        ("Restore the PQ archive with the recovery key", "pq.recovery_restore_s"),
    ], data)
    table("Complete 4,096-row computation jobs", [
        ("Exact selection (BGV)", "selection.wall_ns"),
        ("Exact selection with in-memory Ninefold (BGV)", "selection_ninefold.wall_ns"),
        ("Exact sum (BGV)", "sum.wall_ns"),
        ("Two-feature linear model (CKKS)", "ckks.wall_ns"),
    ], data)
    table("Inside a verified job", [
        ("Selection · owner setup", "selection.ns.setup"),
        ("Selection · four diagnostic batches", "selection.ns.diagnostics"),
        ("Selection · pack and encrypt", "selection.ns.pack"),
        ("Selection · worker arithmetic", "selection.ns.arithmetic"),
        ("Selection · owner replay", "selection.ns.replay"),
        ("Selection · decode and check", "selection.ns.decode"),
        ("Selection · complete checked data batch", "selection.ns.checked"),
        ("Protected selection · Ninefold on the data batch", "selection_ninefold.ns.storage"),
        ("Protected selection · complete checked data batch", "selection_ninefold.ns.checked"),
        ("Sum · key generation", "sum.ns.keygen"),
        ("Sum · pack and encrypt", "sum.ns.pack_encrypt"),
        ("Sum · worker evaluation", "sum.ns.worker_eval"),
        ("Sum · owner replay and comparison", "sum.ns.owner_replay_compare"),
        ("Sum · decrypt, decode and check", "sum.ns.decrypt_decode_check"),
    ], data)
    print(f"\nMaximum absolute CKKS error across measured rows: "
          f"{max(r['ckks']['max_error'] for r in data):.4g}.")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
