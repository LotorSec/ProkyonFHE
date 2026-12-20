# ProkyonFHE performance candidate

**December 20, 2026 · Opt-in prerelease builds**

This directory contains three working implementations for encrypted computation, the corresponding release controls and the measurements behind each comparison. Download [the interactive dashboard](ProkyonFHE-Results.html) to inspect individual timings. The page works offline in a browser with JavaScript enabled.

## What improved

Every comparison below uses a baseline rerun on the same machine as its candidate. Latency is per batch or ciphertext. A warm result excludes one-time initialization.

| Workload | Release | Candidate | Result |
|---|---:|---:|---|
| A100 · Softmax and LayerNorm on resident data | 10.550 ms | **4.410 ms** | 58.2% less time. All 576 confirmation calls under 5 ms |
| A100 · Full request, 16 CPU threads, 12 calls per input | 60.486 ms | **39.074 ms** | 119 of 144 calls under 50 ms |
| A100 · Full request, 16 CPU threads, 64 calls per input | 59.854 ms | **34.951 ms** | 245 of 256 calls under 50 ms |
| EPYC · Packed selection, verified request | 966.81 µs | **647.40 µs** | 33.0% less time across 12 paired rounds |
| EPYC · Selection slowdown relative to fast plaintext rounds | 55.31× | **37.04×** | Below 50× by median |
| B300 · Complex refresh, computed input | 6.2884 ms | **6.1695 ms** | 1.89% less time, still above 5.895 ms |
| B300 · Complex refresh, unit circle | 6.2887 ms | **6.1699 ms** | 1.89% less time, still above 5.895 ms |

Three distinctions matter when using these numbers.

- **The 4.410 ms result is for two independent nonlinear functions.** They process the same 32,768 four-value rows already on the GPU. Their median slowdown against GPU FP64 fell from 807.68× to 337.43×. The original 2× target remains open. The full request includes encoding, encryption, transfers, evaluation, decryption and decoding. Its sustained p99 was 56.391 ms. The eight-thread configuration missed the 50 ms median goal.
- **The CPU result applies to selecting between two encrypted integer columns.** It includes the owner's replay and verification. Against the older, faster 15.673 µs plaintext reference the new slowdown is 41.31×. Throughput reached 15.77 million selections per second by median, with 10 of 12 rounds over 10 million. These are local measurements.
- **The B300 result measures a full-complex refresh.** Each call refreshes one 32,768-slot ciphertext. All three correctness checks passed on every timed input. None of the 560 timed calls across the screen, confirmation and follow-up cleared 5.895 ms. A direct comparison with Celeritas would require a matched run.

## Code and evidence

| Directory | Start here |
|---|---|
| [gpu](gpu/README.md) | A100 release and candidate, fused CUDA transforms, two independent streams, full request harness and checks |
| [cpu](cpu/README.md) | CPU selection, pinned dependencies, build scripts, CLI example, byte equivalence checks and throughput measurements |
| [refresh](refresh/README.md) | B300 Cheddar overlays, baseline, schedules, raw logs and recomputed tables |
| [refresh/profile](refresh/profile/README.md) | Optional seven-stage timing tool, compiled and checked offline |
| [refresh/next](refresh/next/README.md) | Optional one-pass real and imaginary split, tested on a CPU model only |

The final two tools are for the next hardware run. Neither contributed to the performance figures. Keep the uninstrumented release and v7 comparison as the reference for future work. The next target remains a consistent full-complex refresh below 5.895 ms, followed by the stretch target below 5 ms. Changes to key transfer, ciphertext expansion and higher selection throughput are deferred.

## Check a checkout without a GPU

From the repository root, enter the `performance` directory. On Linux x86-64, use Bash, GNU coreutils, a C++17 compiler with 128-bit integer support and Python 3.12 with NumPy 2.3.5. The verification script uses temporary storage. It does not need a network connection or access to cloud accounts.

~~~bash
bash verify.sh
~~~

The script checks the SHA-256 manifest, recomputes the performance figures from saved records, regenerates CPU fixtures, tests the result parsers, exercises the split kernel body in a CPU model and verifies the dashboard data. It cannot rerun the original decryptions, authenticate the machine that produced a log or establish hardware performance on a different host.

For a fresh benchmark, use the README in each implementation directory. First builds fetch pinned upstream dependencies. The controls are frozen with these results so later changes to the top-level package cannot silently change a comparison. The opt-in builds leave the default Python package unchanged. The [public ProkyonFHE project](https://github.com/LotorSec/ProkyonFHE) provides the general Python package and other ports.

## Intended use

Use synthetic inputs on trusted machines. Independent security validation is pending. Keep the optimized CPU refill optional until review. See the [MIT license](LICENSE) for original contributions and [third-party notices](THIRD_PARTY.md) for the upstream code.

The [CPU verifier](cpu/verify_saved.py) unpacks the compressed raw CSV files and logs into a temporary directory, then checks the stored results. The [A100 scripts](gpu/README.md) and [B300 scripts](refresh/README.md) read the original records directly. The main repository test suite checks the published numbers and dashboard using the standard library. The full offline script also needs NumPy and a C++ compiler.
