# CPU reruns · December 26, 2026

OpenAI Codex rebuilt [revision 390144b](https://github.com/LotorSec/Prokyon-Vault/tree/390144bcfa7023cf4df8fce44636e6babb2e5a86) on a shared Linux host using synthetic data. The optimized BGV selector reduced median request latency by 33.4% in the primary run. The SHA-256 digests of all three executables matched the [original manifest](../../performance/cpu/results/manifest.json). GPU checks used saved records only.

## BGV selection

| Run | Rounds | Release µs | Optimized µs | Release M/s | Optimized M/s | Optimized rounds above 10 M/s |
|---|---:|---:|---:|---:|---:|---:|
| Primary | 12 | 995.14 | 662.87 | 10.47 | 15.03 | 12/12 |
| New seeds | 6 | 1,330.43 | 763.83 | 7.04 | 12.46 | 5/6 |

Each row reports the median of [all round results](bgv-rounds.csv). Each round used three concurrent clients, four warmups per client, then 2,800 requests per client with 4,096 choices each. Latency covers preparation through verified decode. Throughput counts millions of verified selections per second from synchronized start through process exit, including file I/O and the extra plaintext check. See the [timing definitions](../../performance/cpu/run/README.md).

The optimized build won both metrics in all 18 rounds. Its slowest round reached 9.66 M/s. The primary run reused the original synthetic seeds. The second ran later, after activation tests and correctness checks. Machine load could also vary, so the difference cannot be attributed to seeds alone. The CSV lists each round’s first seed. The three clients used consecutive seeds. The harness rotated all six launch orders for release, candidate and plaintext.

## Separate CKKS test

On eight logical CPUs, the compact-format Softmax and LayerNorm pair fell from 99.561 to 79.395 ms across 24 matched batches. The candidate won 24/24 comparisons for evaluation and 23/24 through output checks (144.613 to 127.907 ms). Both functions used the same input of 32,768 four-value rows per batch, bounded to [−1, 1] with population variance at least 0.25. These [warm service timings](../../prokyonfhe/nonlinear/README.md) exclude startup.

## Repeat the measurements

Use a fresh checkout of the linked revision with the [CPU build prerequisites](../../performance/cpu/README.md), AVX-512 IFMA and logical CPUs 0–8 available. The host used an AMD EPYC 9V74, Debian 13, GCC 14.2, CMake 3.31.10, Ninja 1.13.2, Python 3.12.16 and NumPy 2.3.5. Run from the repository root.

```bash
set -e
export OPENBLAS_NUM_THREADS=1 JOBS=6
cpu="$PWD/performance/cpu"
(cd "$cpu" && bash build.sh && bash measure.sh)
export PREFIX="$cpu/deps-build/deps" PYTHONPATH="$PWD"
bash prokyonfhe/nonlinear/run.sh paired "$PWD/fresh-activations"
python3 -B -m prokyonfhe.nonlinear.check_api
cd "$cpu"
python3 -B run/paired_cpu.py run holdout control/bin/packed_owner \
  fast/bin/packed_owner run/bin/clear_timed --rounds 6 --requests 2800 --seed 20261226
python3 -B run/paired_cpu.py verify holdout
```

Read the BGV summaries in `performance/cpu/{new-trials,holdout}/results.json` and the CKKS summary in `fresh-activations/results/summary.json`. The CSV contains round summaries, with throughput in selections per second.
