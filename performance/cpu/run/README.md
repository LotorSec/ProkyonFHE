# Matched CPU selector tests

The harness runs three clients simultaneously. Each client has one outstanding request, 4,096 selection positions and an independent fixture. Each encrypted process makes fresh keys at startup and generates fresh ciphertexts in its request path. The controls use the ProkyonFHE release selector and the natural-size shared-memory plaintext selector. Both encrypted arms must use the same public-key mode, wire sizes and owner-side replay as the release.

## Reproduce

Use Linux x86-64 with CPU IDs 0 through 8 available, Python 3.11 or later, NumPy, GNU taskset, Bash, a C++17 compiler and sufficient temporary storage. NumPy 2.3.5 generated the original fixtures. Build the release and candidate using their respective build scripts. Run the commands from this folder. Replace the two executable paths with those from the builds. Each run requires a fresh output directory.

```bash
bash build_clear.sh
python3 -B paired_cpu.py run ../new-trials \
  /path/to/packed_owner /path/to/packed_lane bin/clear_timed \
  --rounds 12 --requests 2800 --seed 1503000
python3 -B paired_cpu.py verify ../new-trials
```

The verify command needs only Python, NumPy and the saved result directory. It regenerates the fixtures, checks the archived file digests, output digests, affinity, CPU timing boundaries and protocol markers, then recomputes the summary and checks it against results.json. It cannot authenticate the original execution environment or recover deleted ciphertexts. To repeat the measurements, use the seeds, request counts and number of rounds from manifest.json. Use new seeds for any pilot runs.

## What the numbers mean

The three clients use adjacent groups of CPUs (0–2, 3–5 and 6–8). For each round, each arm receives identical bytes and the same expected output digests. The six permutations of release, candidate and plaintext arm order occur twice in twelve rounds, alternating the order of the two encrypted arms. This keeps the historical conservative metric and interleaves the plaintext control with the encrypted trials. The older campaign ran the plaintext block later. The shared control adds only the ready signal and timing markers to the earlier plaintext harness. Its worker reads the natural 16-bit payload and packed flags. The owner independently checks the result before opening it. Each process also checks the output against a separate clear oracle. Mismatched replies must be rejected before decryption or clear decode.

- **latency_us** is the median across rounds of request medians. Each round pools all three clients. The timer covers preparation through verified decode and excludes the extra clear oracle. The p95 and p99 fields summarize the corresponding per-round nearest-rank percentiles. The additional checked_us metric includes the oracle. Stage medians do not necessarily sum to total latency.
- **service_over_clear_q25** divides the median encrypted latency by the nearest-rank 25th percentile of plaintext round medians. With twelve rounds this is the third-fastest plaintext median. **service_over_historical_15_673_us** also reports the same numerator against the prior 15.673 µs reference. A result below 783.65 µs clears 50× against that fixed reference. **paired_ratio** is the median of same-input per-round ratios.
- **warm_wall** is the primary synchronized count of verified selections per second. It runs from the shared release signal after setup and four warmups to process exit, including file reads, writes, separate oracle work and inter-request gaps. **launch_wall** also includes startup, setup and warmups. **first_to_last** runs from the first timed preparation to the last verified decode. These rates use only timed outputs in the numerator. The summary shows medians of individual round rates.
- **verified_outputs** counts all timed selections in that arm. Twelve rounds of 2,800 requests per client yield 412,876,800 selections per arm. All output files must have the expected length and SHA-256 digest before deletion.

The harness follows the release multi-client timing and fixture format. The shared-memory control and timing patch come from the earlier selector confirmation. See LICENSE for notices. Results apply to synthetic, local workloads. Scheduling, machine load and compiler changes can affect both the numerator and denominator.
