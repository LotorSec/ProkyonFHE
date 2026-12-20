# Encrypted Softmax and LayerNorm on CPU

The `evaluate` function takes a matrix with four columns and returns two matrices of the same shape. Each result comes from a separate homomorphic computation on the same encrypted input. The owner decrypts both, checks them against NumPy, then returns the decoded vectors.

## Try a batch

From the repository root, run the [three-row example](example.json) or pipe a JSON array directly into the CLI.

```bash
python3 -m prokyonfhe.nonlinear prokyonfhe/nonlinear/example.json
printf '%s\n' '[[-1, 0, 0, 1]]' | python3 -m prokyonfhe.nonlinear -
```

For the single row, Softmax is approximately `[0.07233, 0.19661, 0.19661, 0.53445]`. LayerNorm is approximately `[-1.41420, 0, 0, 1.41420]`. Small changes in the last digits are expected with fresh encryption.

### Python

```python
from prokyonfhe import evaluate

result = evaluate([
    [-1.0, 0.0, 0.0, 1.0],
    [0.75, -0.5, 0.25, -1.0],
])

print(result["softmax"][0])
print(result["layernorm"][0])
print(result["max_abs_error"])
```

Pass a nested list or a numeric NumPy array with **1 to 32,768 rows of four finite real numbers**. Each value must be in [−1, 1] and each row must have population variance at least 0.25. For instance, four equal logits are outside the supported domain. LayerNorm uses epsilon 0.00001 with unit gain and zero bias. Invalid inputs raise `ValueError`.

Both outputs are lists of rows in input order. `max_abs_error` is the largest absolute difference between a returned value and its FP64 reference. If any decoded value or Softmax row sum misses its reference by 10⁻⁶ or more, the call fails with `RuntimeError`. There is no plaintext fallback.

### What happens in a call

1. The Python process validates rows, pads to a fixed batch with independent filler rows and computes FP64 references. Even a single row incurs a full batch of work.
2. The [native entry point](evaluate.cpp) starts a separate local worker. The owner reads the request through a pipe, creates fresh keys, and encrypts the matrix. The worker receives public evaluation material and ciphertexts through shared memory.
3. The [worker](candidate.inc) runs both functions. The owner decrypts, checks the full batch, and sends the decoded values to Python. Only the requested rows are returned.

Use non-sensitive test data. The caller and local owner see the input and output in plaintext. The API writes no key or row files. The compiled executable and dependencies are cached under `$XDG_CACHE_HOME/prokyonfhe`, defaulting to `~/.cache/prokyonfhe`. The cache stores no live evaluator. Each call starts new processes and pays for initialization. This local demonstration has no remote trust boundary or authenticated network transport.

## Host requirements

- Linux on x86-64. The API uses up to eight available logical CPUs. Only the comparison scripts require logical CPUs 0 through 7.
- AVX2, FMA, SSE4.2 and AVX-512 with F, DQ and IFMA. The worker is compiled for the local machine. Rebuild if you move to a different host.
- GCC with C++17 and OpenMP, glibc with libmvec, binutils, Bash, GNU coreutils, util-linux, CMake, Ninja, tar, curl and zstd development headers.
- Python 3 and NumPy. The recorded host used Python 3.12, NumPy 2.3.5 and GCC 14.2. Keep Python assertions enabled.

[deps.sh](deps.sh) downloads [Microsoft SEAL 4.1.2](https://github.com/microsoft/SEAL/tree/v4.1.2), [Intel HEXL 1.2.4](https://github.com/intel/hexl/tree/v1.2.4) and [Google cpu_features](https://github.com/google/cpu_features/tree/32b49eb5e7809052a28422cfde2f2745fbb0eb76). It checks each SHA-256 digest before extraction. You can point `PROKYON_TARBALLS` at an absolute directory containing the same archives named `SEAL.tgz`, `hx.tgz` and `cpu.tgz`. An existing compatible installation can be selected with `PREFIX`. The [Microsoft license](SEAL-LICENSE.txt) is retained with this benchmark.

The first call downloads and builds the pinned dependencies if needed. Build output goes to stderr so CLI stdout remains JSON. Set `PREFIX` to your installation root to skip dependency downloads. Use a fresh cache directory if you replace the libraries at the same path.

Run the API checks to exercise a single row, the example, a batch crossing the 8,192-slot boundary, a full batch and invalid inputs.

```bash
python3 -m prokyonfhe.nonlinear.check_api -v
```

## Measure performance

The original worker is in [fine.inc](fine.inc). The [optimized worker](candidate.inc) overlaps independent work, reuses buffers, combines pairs of public evaluation-key products, and merges stages of the [forward transform](bothntt.hpp). The [service driver](service.cpp), [transport](frames.hpp), public polynomial coefficients, and acceptance threshold are common to both versions.

### Smoke test

Run from the repository root on an x86-64 Linux machine. Choose a **new directory** for every invocation. The script stops if that directory already exists.

```bash
bash prokyonfhe/nonlinear/run.sh smoke /tmp/prokyon-smoke
```

The smoke test builds the dependencies, both encrypted workers and the plaintext comparator. A successful run prints a PASS line and writes the maximum errors to `/tmp/prokyon-smoke/results/inputs.json`. This mode checks one seed, four requests per encrypted worker, and all three plaintext controls. Extra reference checks are enabled. Use it to catch a broken installation before collecting timings.

### Paired timing

Reuse the local install from the smoke test. If you used your own dependency prefix, substitute it below. If you skip the smoke test, omit the first line and allow the paired run to build its own dependencies.

```bash
PREFIX=/tmp/prokyon-smoke/build/deps \
  bash prokyonfhe/nonlinear/run.sh paired /tmp/prokyon-paired
cat /tmp/prokyon-paired/results/summary.json
```

The two twelve-seed blocks start at 741221 and 852351. Each block runs all six possible launch orders of the baseline, optimized worker and plaintext comparator twice. A worker launch contains two warmups and eight measured requests, four for each transfer format. Across both versions this produces 384 measured encrypted requests. Run on an idle host and retain the full results directory, including any failed cases.

| File in the results directory | What it records |
| --- | --- |
| `environment.json` | Source and executable hashes, CPU model, affinity and tool versions |
| `inputs.json` | Completed seeds, execution order, fixture hashes, errors and timing summaries |
| `fine-*.csv`, `candidate-*.csv` | All encrypted requests, including warmups marked by pair −1 |
| `plain-*.csv` | FP64 measurements in nanoseconds for the three vectorized methods |
| `*.log` | Frame checks and diagnostics for each worker launch |
| `summary.json` | Paired mode only. Per-format medians, reductions, wins and AVX-512 slowdown |

### Interpret the numbers

Each input contains 32,768 rows of four real values. Softmax and LayerNorm operate independently on the same input. Logits are in [−1, 1], population variance is at least 0.25, and variance plus 0.00001 is at most 1.01. The cases include ties, high contrast, and values near the variance floor. The benchmark rejects any decoded coordinate or Softmax row sum with absolute error at least 10⁻⁶. Passing these fixtures gives no error guarantee for other inputs.

The owner retains the secret key. A separate local process evaluates encrypted data using public relinearization keys. The SEAL context uses degree 16,384 and requests its tc128 parameter check. This circuit needs no rotations or bootstrapping. Compact transport sends the first three output coordinates of each group and reconstructs the fourth using the known sum of each operation. Raw transport sends all four. Both check the complete decoded vectors.

- **both_ms** sums the worker times for Softmax and LayerNorm. Those clocks exclude setup, key generation, transport, encryption and decryption.
- **cycle_ms** runs from client encoding through decoding. **checked_ms** additionally includes comparison against the FP64 reference. Communication is via local shared memory.
- **reduction_pct** compares the two medians of per-seed medians. **wins** counts seeds for which the optimized version was faster on that clock.
- **candidate_vs_avx512** takes the median of per-seed ratios of encrypted evaluation time to AVX-512 FP64 time. Each plaintext time is the median of six block medians, each with 32 repetitions. The alternative bounded FP64 and AVX2 methods remain separate controls.

These measurements describe a recurring workload with a warm evaluator. A short-lived worker also pays for precomputed public tables. The synthetic fixture files remain in the chosen working directory. Use only generated data. Local framing includes a checksum for accidental corruption and provides no authenticated network protocol.
