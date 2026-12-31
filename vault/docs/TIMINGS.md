# What the protection costs

[Desktop guide](../README.md) · [Encryption explained](ENCRYPTION.md) · [Test record](CHANGES.md) · [Preview measurements](../bench/preview-040-cpu.jsonl)

## 0.4.0 preview

The [Linux preview](EXPERIENCE.md#cpu-measurements) ran on an AMD Ryzen CPU with 20 logical CPUs available and a memory-backed filesystem. The table excludes one warmup and covers seven measured runs. Some tests ran at the same time. The small sample and overlapping workloads limit comparisons with earlier runs.

| Operation | Median (ms) | Minimum (ms) | Maximum (ms) |
|---|---:|---:|---:|
| Import and verify 16 MiB (vault only) | 42.684 | 39.604 | 45.697 |
| Save a Ninefold snapshot | 445.061 | 441.400 | 450.194 |
| Restore a Ninefold snapshot | 158.547 | 157.405 | 159.997 |
| Create a PQ archive and check both credentials | 852.740 | 843.740 | 858.720 |
| Exact selection of 4,096 values, complete job | 27.332 | 26.017 | 31.443 |
| Exact sum of 4,096 values, complete job | 53.438 | 53.140 | 54.319 |

The vault import and standalone archive measurements are separate. Neither measures the complete post-quantum transfer into a vault, batch processing or Auto-protect. The restore timer ends before the separate unlock and byte comparison. Both checks passed. The computation jobs include launching the processes and checking the results. From the repository root, run `python3 -B vault/bench/summary.py vault/bench/preview-040-cpu.jsonl` to regenerate all stage timings.

## 0.3.8 reference measurements

The detailed tables below retain the [original data](../bench/ryzen-cpu.jsonl). On an AMD Ryzen CPU, importing a 16 MiB file into an open vault and verifying it took **42.2 ms** at the median. Restoring a Ninefold snapshot of that vault took **158.1 ms**. The owner still needs the vault passphrase to open the restored files.

The most useful distinction for private computation is the time between starting a job and receiving a checked answer. For 4,096 private choices, the worker spent **0.135 ms** on the arithmetic. Launching the processes, preparing fresh keys, running diagnostics, computing and checking the answer took **29.2 ms** in total. This is why the desktop timings differ from [research measurements](../../docs/VERIFICATION.md) made with other timing boundaries.

**How to read the tables.** Values are milliseconds, with one complete warmup excluded and seven measured passes. Each row reports its own distribution. Some steps overlap or are included in larger steps. Adding the medians would count work twice. Seven passes show the observed spread on this computer and are too few to estimate p95 or p99 reliably.

A [second seven-pass run](../bench/ryzen-cpu-repeat.jsonl) after the portability and packaging fixes measured 41.4 ms for verified import, 443.3 ms for Ninefold save, 158.2 ms for restore and 27.5 ms for the complete selection job. The tables below retain the first run. Differences between these short runs should not be interpreted as speedups.

## A 16 MiB file

| Operation | Median (ms) | Minimum (ms) | Maximum (ms) |
|---|---:|---:|---:|
| Create a vault | 304.639 | 302.609 | 306.403 |
| Unlock and mount | 301.606 | 298.463 | 307.636 |
| Import and verify the file | 42.246 | 37.822 | 43.344 |
| Lock and unmount | 4.721 | 4.303 | 5.298 |
| Save a Standard snapshot | 45.214 | 43.916 | 48.985 |
| Restore a Standard snapshot | 21.773 | 20.251 | 23.765 |
| Save a Ninefold snapshot | 445.420 | 443.355 | 447.698 |
| Restore a Ninefold snapshot | 158.131 | 156.399 | 158.967 |
| File lock with verification (age) | 1,128.834 | 1,120.474 | 1,145.548 |
| Open the age file | 640.635 | 632.608 | 645.531 |
| Create a PQ archive and check both credentials | 851.400 | 843.060 | 861.540 |
| Restore the PQ archive with the recovery key | 144.420 | 133.550 | 147.770 |

- **Vault and backups.** The [fixture](../bench/vault.cpp) uses a new gocryptfs vault on Linux FUSE and a generated binary file. It measures creation and unlock separately. Import includes the read-back comparison. Lock unmounts the readable view. Save starts with a locked, guarded vault, an existing signing identity and an already prepared credential. Standard runs first. Ninefold uses all nine pieces. Restore uses another profile, the exported credential and the expected version and signer. The harness then unlocks the restored vault, checks every byte and locks it again outside the restore timer.
- **Separate file lock.** The [age helper](../tests/age_interop.py) timings include process startup, copying through anonymous memory files, passphrase processing and checking both reported digests. Sealing includes a full decryption check. The harness compares the reopened bytes with the input. These are standalone file operations. Saving a double-locked file into a vault adds filesystem work.
- **Portable archives.** The [streaming timer](../pq/tools/bench_streaming.py) runs inside Python with three workers. It measures sealing and reopening through both credentials, then a separate restore using the recovery credential. It excludes interpreter startup, preparing the source and the harness’s final byte comparison. The 16,777,216-byte high-entropy input produced a 30,339,072-byte archive plus 1,507 bytes for the two keys. These are file lengths. Allocation on a physical disk can differ.

## Complete 4,096-row computation jobs

| Operation | Median (ms) | Minimum (ms) | Maximum (ms) |
|---|---:|---:|---:|
| Exact selection (BGV) | 29.167 | 25.786 | 36.523 |
| Exact selection with in-memory Ninefold (BGV) | 32.627 | 30.915 | 38.132 |
| Exact sum (BGV) | 53.901 | 52.726 | 58.220 |
| Two-feature linear model (CKKS) | 227.370 | 225.518 | 233.722 |

The [runner](../bench/run.py) starts a new local owner for each job, sends the prepared request, waits for the process to exit and parses the response. No GUI or remote network time is included. All outputs were checked. The selection jobs alternate which configuration goes first.

- **Selection** checks 2,048 repetitions of two rows whose exact answers are 7 and 99. The Ninefold option protects and reconstructs the encrypted request in memory, including the four diagnostic batches. Both configurations verify the worker’s reply. The difference between the two full-job medians was 3.46 ms on this run.
- **Sum** checks that 0 through 4,095 add up to **8,386,560**. The owner generates fresh evaluation keys and independently repeats the encrypted reduction. The full job took 53.9 ms at the median.
- **Linear model** evaluates `2 × 3 + 4 × 5 + 7` on every row. The allowed absolute error is below `0.000001` for each result. This repeated row checks the timing path. Other inputs are covered by the [test suites](CHANGES.md).

## Inside a verified job

| Operation | Median (ms) | Minimum (ms) | Maximum (ms) |
|---|---:|---:|---:|
| Selection · owner setup | 9.384 | 9.038 | 9.836 |
| Selection · four diagnostic batches | 9.443 | 7.850 | 10.969 |
| Selection · pack and encrypt | 1.393 | 1.342 | 4.356 |
| Selection · worker arithmetic | 0.135 | 0.135 | 0.136 |
| Selection · owner replay | 0.151 | 0.145 | 0.153 |
| Selection · decode and check | 0.307 | 0.304 | 0.311 |
| Selection · complete checked data batch | 1.855 | 1.807 | 4.817 |
| Protected selection · Ninefold on the data batch | 0.830 | 0.815 | 1.269 |
| Protected selection · complete checked data batch | 2.520 | 2.486 | 3.581 |
| Sum · key generation | 17.560 | 17.547 | 17.878 |
| Sum · pack and encrypt | 5.463 | 5.397 | 5.699 |
| Sum · worker evaluation | 9.660 | 9.467 | 10.906 |
| Sum · owner replay and comparison | 10.314 | 10.042 | 13.153 |
| Sum · decrypt, decode and check | 0.823 | 0.812 | 1.169 |

Maximum absolute CKKS error across measured rows: 2.771e-09.

A checked data batch starts after setup and diagnostics. It includes packing, optional recovery, worker computation, owner verification, decoding and output checks. In selection the owner can repeat the operation while the worker is still computing. The sum worker can also overlap owner work. See [selection instrumentation](../selection/owner.cpp) and [sum instrumentation](../pq/fhe/sum.cpp) for the exact boundaries.

## Reproduce locally

The reference run used the portable x86-64 Release build on an AMD Ryzen CPU with 20 logical CPUs available to the process, Arch Linux and [these software versions](CHANGES.md#what-passed). The test directory was on tmpfs. These numbers include local CPU and filesystem processing in memory. They omit external-drive latency, power loss, display rendering and GPU performance.

From `vault/`, follow the [post-quantum build](BUILD.md#add-post-quantum-files), run `bash bin/test`, then run the following as a normal user. Use a temporary filesystem with room for several complete copies. Do not supply personal files or passphrases.

```bash
cmake --build build/cpu --target vault-timing
out=$(mktemp "$PWD/build/cpu-timings.XXXXXXXX")
TMPDIR=/tmp pq/.venv/bin/python -B bench/run.py --runs 7 > "$out" &&
  python3 -B bench/summary.py "$out"
```

The runner accepts no user file inputs. It creates temporary data and credentials and stops on a failed check. Run 0 is the warmup. Raw counters use nanoseconds except the two explicitly labeled PQ durations in seconds. Input generation is repeatable. Keys, ciphertexts and observed timings vary. [Summarize the published run](../bench/summary.py) with `python3 -B bench/summary.py bench/ryzen-cpu.jsonl`.
