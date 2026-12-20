# Full-complex CKKS refresh on an NVIDIA B300

The [newer B300 schedule](../../performance/refresh/README.md) uses the combined implementation below as the control. It runs separately from this build.

The B300 implementation refreshes both components of a complex ciphertext. The client checks the refreshed value and two further encrypted squares.

This directory rebuilds two frozen configurations of [Cheddar](https://github.com/scale-snu/cheddar-fhe/tree/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a). The **reference** already has the earlier kernel and host optimizations. The **candidate** changes the graph schedule, reduces scratch reservations, speeds up host conversion and reuses lookup tables during vectorized transforms. Both configurations process one ciphertext containing 32,768 complex slots per call. Use only the generated synthetic fixtures.

## Recorded observations

The table shows pooled times in milliseconds. Each row compares 256 calls per configuration on one B300 SXM6 AC and an Intel Xeon 6767P with eight host decoder workers.

| Input | Measurement | Reference median | Candidate median | Candidate p95 |
|---|---|---:|---:|---:|
| Computed | Refresh | 6.311 | 6.291 | 6.307 |
| Unit circle | Refresh | 6.313 | 6.295 | 6.313 |
| Computed | Encode through all three checks | 145.22 | 30.87 | 31.57 |
| Unit circle | Encode through all three checks | 140.60 | 29.46 | 30.24 |

For the unit circle, the refresh median improved by about 18 µs. The time through validation fell by 111 ms. Quoting the latter as a GPU bootstrap speedup would misrepresent the result. The 5.895 ms refresh goal remains open. This comparison isolates changes between two revisions of the same implementation. It cannot establish a ranking against other libraries.

## Run on your own hardware

Use a dedicated Linux x86-64 machine with an NVIDIA B300 (compute capability 10.3), an AVX-512F/DQ CPU and ample GPU and host memory. The recorded machine reported 275,040 MiB of GPU memory. We have not measured a minimum. The original environment used driver 595.58.03, CUDA 13.2.86, GCC 13.3 and Python 3.12.16. Install Bash, Git, Python 3.12, CMake, Ninja, a CUDA-compatible C++ compiler, the CUDA toolkit, GMP development headers and GNU core utilities. Make sure GitHub is reachable for the pinned source downloads. No script provisions or stops a machine.

From this directory, choose a new scratch path without spaces. The build creates it. Keep the same path for each command.

~~~bash
work="$HOME/prokyon-refresh-run"
JOBS=8 bash build.sh "$work"
bash run.sh "$work" smoke
bash run.sh "$work" full
cat "$work/g12final-tables/summary.csv"
~~~

The smoke test enables byte comparisons for the optimized host path. Its timings are diagnostic. The full test requires that check to pass. The optional stress run uses one decoder worker and different inputs, so report it separately.

~~~bash
bash run.sh "$work" stress
~~~

Each run preserves its logs. Repeating a mode in the same directory will fail to avoid overwriting a previous measurement. For repeated studies use a new directory. For an offline recheck of a completed full run, use this command.

~~~bash
python3 -B audit6.py "$work" --tag g12final
~~~

The parser verifies the raw process logs against the stored hashes, matching trial order, slot count, levels, timing relationships and error limits. It can recheck the archived data without a GPU. It cannot independently verify the identity of the machine that produced a log.

## How the test works

- **Two input domains.** The first starts with bounded complex values and computes an encrypted square minus 0.32. The second encrypts points on the complex unit circle directly. Both enter the refresh at level 3.
- **Correctness.** The stock `bootparam_35_stc_first.json` preset returns level 19. The driver squares the output twice, requiring levels 18 and 17. It checks every slot after the refresh and after each square against a plaintext reference. The largest complex absolute error must stay below 0.001. No slots are discarded.
- **Paired process order.** Four rounds alternate which configuration runs first. Each process generates fresh test keys, performs five warmups, then handles 64 matched input indices from each domain. The 1,024 measured refreshes share keys within each process. They represent eight process launches. The optional stress test adds 768 candidate calls across three launches.
- **Clock boundaries.** The refresh timer covers submission, graph execution, output copy and synchronization. The client timer begins at encoding and includes encryption, any input computation, the refresh, both encrypted squares and validation. The fourth-power answer is checked first. The two intermediate checks finish the client timer. Setup, key generation, test-data generation and network traffic are excluded. Ten-launch graph replay averages appear in separate CSVs and are excluded from single-call latency.

## Implementation and provenance

[build.sh](build.sh) applies the patch modules in dependency order. [cheddar_build.sh](cheddar_build.sh) pins Cheddar, RMM, spdlog, GoogleTest and nlohmann/json to full commit IDs. [arms.json](arms.json) preserves the measured settings. The names `combo` and `combined` correspond to reference and candidate. The candidate changes `VR7_ROW` from 11 to 15 and `VR7_JOIN` from 1 to 2. The combined scratch reservations fall from 13 to 6 GiB across two allocations. These figures exclude the rest of GPU memory.

The driver in [driver6.cpp](driver6.cpp) uses Cheddar's GoogleTest client on the same machine as the GPU. It supplies a local benchmark, with no remote key isolation. The host conversion routines have data-dependent fallbacks. This research implementation has no independent security or constant-time review.

The original measurements used a retained Cheddar build. This compact wrapper skips tuning sweeps and builds the fixed comparison in a fresh checkout. It verifies the stock parameter digest, intermediate source trees and the three host source stages. A [fresh B300 build](../../docs/VERIFICATION.md) reached 6.305 ms for the computed-input median. The patched report wrapper passed smoke, full and stress runs. Use a new scratch directory if the first alpha left an empty audit file behind. The source patches build on work by the Scalable Computer Architecture Laboratory, Seoul National University. See [Cheddar's MIT notice](CHEDDAR-LICENSE.txt).
