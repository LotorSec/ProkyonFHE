# ProkyonFHE • A100 activation kernels

This is an opt-in build for 32,768 four-value rows. It includes the release control, candidate, setup scripts and results recorded on one NVIDIA A100 SXM4 80 GB. Use synthetic data on a trusted host. The package makes no claim of independent security validation.

Read [what changed](CHANGELOG-GPU.md) for code paths, scope and GPU-only results. The 4.410 ms measurement covers both encrypted outputs with inputs already on the GPU. It excludes setup, encoding and transfers. A full request has a different clock. The two operations share the input and have no data dependency on each other.

## Warm request latency

All times are milliseconds. Both versions use the same CPU allocation for each row below. Each measured request encodes the same plaintext batch again, makes 16 fresh public-key encryptions, stages inputs, transfers the encrypted data to the A100, evaluates both functions, transfers replies back, decrypts, decodes and reconstructs every output row. No request overlaps another. Setup and reference replay are excluded.

| CPU threads and requests per launch | Inputs | Release median | Candidate median | Saved | Candidate p95 | Candidate p99 | Calls under 50 ms | Median with output scan |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 8 threads · 8 calls | 8 | 71.645 | 56.585 | 21.0% | 86.545 | 87.163 | 0/64 | 57.025 |
| 16 threads · 8 calls | 8 | 60.687 | 45.845 | 24.5% | 56.608 | 56.764 | 48/64 | 46.288 |
| 16 threads · 12 calls | 12 | 60.486 | 39.074 | 35.4% | 56.479 | 56.879 | 119/144 | 39.517 |
| 16 threads · 64 calls | 4 | 59.854 | 34.951 | 41.6% | 46.796 | 56.391 | 245/256 | 35.391 |

The matched baseline on this host was already faster than the earlier 96.72 ms result. Use the paired rows to estimate the effect of the changes. The candidate won every matched input by median latency across all four rows. The 50 ms median milestone required 16 CPU threads here. The 50 ms p99 milestone remains open. Each table entry uses the pooled samples of its own series. Saved time uses the ratio of medians. Quantiles use linear interpolation. All timed samples are retained.

Each process used fresh keys, two untimed warmups, then the listed count of fresh encryptions. The input varied by seed, with identical input bytes across paired processes. A separate scan compared each output with precomputed NumPy FP64 results and checked Softmax row sums. Its incremental cost is included in the last column. The maximum absolute error over the candidate series was 7.364 × 10⁻⁷ or less. The threshold was 10⁻⁶. Stock SEAL replay checked all encrypted coefficients for the first and last measured cycles of each process, outside the request clock. The second measured call followed a CPU replay. Its median was 56.58 ms in the eight-call candidate run at 16 threads, compared with 34.66 ms for the eighth. The samples support reporting short and sustained runs separately. They do not isolate the cause of that pattern.

## Implementation

The owner reuses private staging buffers, packs freshly encrypted columns while they are hot and assigns disjoint columns to threads. CUDA events keep both evaluation graphs behind input upload. Each graph transfers its outputs as soon as it finishes. The host joins both before decoding. Threads unpack and decode both replies into reusable buffers and then write contiguous output rows. Ciphertext uploads total 32 MiB and downloads 36 MiB per request.

The release charges both staging copies to its transfer field. The candidate charges them to preparation and decoding. Compare total time or checked time across versions. The intermediate transfer field by itself cannot measure the GPU speedup. The full local clock excludes network transport, process creation, key generation, graph capture, reference generation, out-of-band replay and teardown.

## Reproduce

Run from this directory. To check the existing records independently without a GPU, use Python 3.11 or later. The unit tests also need NumPy.

~~~bash
python3 -B verify_results.py
python3 -B verify_cycles.py
A100_SOURCE="$PWD/base" python3 -B harness/test_pair_gpu.py
tail -n 4 evidence/cycle-host.txt | sha256sum -c -
~~~

For a fresh run, use an A100 and follow the dependencies and build instructions in [the change notes](CHANGELOG-GPU.md). Those commands rebuild the release and the two-stream candidate, run the matched timing comparison and recompute its metrics. Then run these commands once from the same root. Use a set of 16 physical CPU cores near the GPU in place of 96-111 when necessary. The recorded machine used an AMD EPYC 7V12, CUDA 13.3.73, GCC 13.3.0 and NumPy 2.5.5. Each script refuses to overwrite an existing timing file.

~~~bash
bash full/build_cycle.sh
export OPENBLAS_NUM_THREADS=1
taskset -c 96-111 python3 -B full/cycle.py cycles.ndjson 144010 8 8 base-8 dev-8 base-16 dev-16
taskset -c 96-111 python3 -B full/cycle.py follow.ndjson 146010 12 12 base-16 dev-16
taskset -c 96-111 python3 -B full/cycle.py extended.ndjson 148010 4 64 base-16 dev-16
python3 -B verify_cycles.py .
~~~

The wrapper sets passive OpenMP waiting for both builds. The two-arm test rotates and reverses order in groups of two. The four-arm test does the same in groups of four. The separate residency screen and confirmation use different harnesses. The archived smoke run used the serial candidate. The confirmation used the two-stream candidate. See the executable digests in the evidence directory. The CPU coroutine check in check_radix4.py is a separate arithmetic test. CPU simulation cannot establish hardware performance.
