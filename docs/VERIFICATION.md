# Installing ProkyonFHE from GitHub

This page covers the public alpha installation. The [newer opt-in builds](../performance/README.md) include separate matched hardware comparisons and reproduction scripts.

**December 20, 2026** · [Hardware records](../results/verification/README.md) · [Changes in this release](../CHANGELOG.md)

We downloaded the [first public alpha](https://github.com/LotorSec/Prokyon-Vault/releases/tag/v0.1.0-alpha) as a ZIP and cloned the tag. Both copies contained the same 217 files. We built from empty caches and checked the installed Python interfaces from outside the source tree. Three separate GPU hosts cloned the same revision, `bda3345`. We then tested the fixes in `v0.1.0-alpha.1` against those builds.

## What broke on a fresh machine

| Problem | Change in alpha.1 | How we checked it |
|---|---|---|
| The Python wheel installed, but the first CPU calculation failed under CMake 4.5.1. A pinned dependency requested an unsupported policy version. | The [dependency builder](../prokyonfhe/nonlinear/deps.sh) supplies a default policy floor of 3.5. | Built both native CPU paths with CMake 4.5.1 and no manual override. The original release also passed with CMake 3.31.10. |
| The B300 wrapper opened an empty report file before the auditor scanned the same directory. | The [wrapper](../prokyonfhe/refresh/run.sh) now writes a temporary file, then renames it after successful validation. | Both [regression tests](../tests/test_refresh_wrapper.py) failed before the fix and passed afterward. The same GPU binaries completed smoke, full and stress runs. |
| The A100 selector treated even `VR_CPU_WORKER=0` as a request for the CPU. | The [selector](../ports/a100/active.cpp) checks the value and includes the chosen backend in its JSON. | On the A100, unset and `0` selected the GPU, `1` selected the CPU, and an invalid value failed. The normal capture script already unset this flag. |

For an older B300 build with a failed report, keep the old directory for comparison and start a fresh build. The auditor scans all JSON files in the run directory. Existing trial names are protected from reuse.

## CPU

The EPYC 9V74 ran Linux x86-64 with GCC 14.2. Both CPU APIs passed with Python 3.12.16 and 3.13.5. We checked the selector across session boundaries up to 262,145 rows and tested both sides of the 8,192-row boundary for activations. The command line rejected 14 malformed or unsupported inputs.

| Measurement | Control | Optimized |
|---|---:|---:|
| Isolated selection, 12 paired rounds | 10.010 million/s | 10.814 million/s |
| Selection while other builds ran | 4.295 million/s | 4.090 million/s |
| Combined Softmax and LayerNorm, 24 matched inputs | 94.677 ms | 76.817 ms |
| Same activation run through all checks | 141.157 ms | 123.002 ms |

Each selector arm verified 412,876,800 decisions per run. The new worker won all 12 isolated pairs and exceeded 10 million/s in 11. Other work ran on the activation host. The optimized combined kernel won all 24 compact-format comparisons and took 18.86% less median time. It remained about 1,727× slower than the matched vectorized FP64 calculation.

Twenty-four additional batches covered 786,432 rows, including repeats at and near the variance floor. The largest observed error was 7.515 × 10⁻⁷ against a limit of 10⁻⁶.

## NVIDIA A100 SXM4 80 GB

CUDA 13.3.73, driver 610.57.04. All 43 primary activation batches, 12 holdouts, 54 scaling trials and 30 follow-up comparisons passed. The maximum activation error was below 7.13 × 10⁻⁷.

The fused implementation won 575 of 576 comparisons. Median GPU-resident time fell from 16.785 to 10.549 ms. The median for the full local cycle was 96.72 ms. The matched GPU FP64 slowdown was 818×.

The five runs at 28 concurrent requests delivered a median of 15.833 million selections/s. The long run verified 469,762,048 selections in 29.47 seconds, or 15.939 million/s. These measurements cover the [A100 selection and activation code](../ports/a100/README.md).

## NVIDIA H200

CUDA 13.4.92, driver 620.70.10. All 60 refresh calls passed. Across the four runs the peak error was below 0.000016. Rebuilding the A100 kernels for Hopper separately passed all 55 activation batches.

| Refresh workload | Calls | Computed median | Direct median |
|---|---:|---:|---:|
| Full-complex smoke | 4 | 12.512 ms | 12.449 ms |
| Full-complex example during other GPU work | 16 | 28.141 ms | 28.095 ms |
| Full-complex example in isolation | 32 | 12.452 ms | 12.439 ms |
| Known-real path | 8 | 9.513 ms | 9.520 ms |

The [H200 implementation](../ports/h200/README.md) includes a faster specialization that omits the imaginary branch. Use the isolated full-complex figure for workloads that carry both components.

## NVIDIA B300 SXM6 AC

Xeon 6776P host, CUDA 13.0.88, driver 580.196.07. Each call refreshed one ciphertext containing 32,768 complex slots. We checked the result at level 19 and two subsequent encrypted squares at levels 18 and 17.

| Computed inputs | Calls | Refresh median | p95 | p99 | Through three checks, median |
|---|---:|---:|---:|---:|---:|
| Tuned reference | 256 | 6.336 ms | 6.356 ms | 6.367 ms | 112.11 ms |
| Candidate | 256 | 6.305 ms | 6.323 ms | 6.328 ms | 35.73 ms |
| Candidate stress run | 384 | 6.305 ms | 6.323 ms | 6.329 ms | 35.04 ms |

We also tested the same number of direct inputs. The full comparison used eight decoder workers and the stress run used one with different inputs. The [saved summary](../results/verification/B300.json) separates both domains.

The original four smoke calls passed numerical validation when we moved the empty report aside and reran the unmodified auditor. The fixed wrapper completed four more smoke calls, 1,024 comparison calls and 768 stress calls. All 1,800 calls together covered **176,947,200 checked slot outputs**, including control calls and repeated inputs. Peak absolute error was below 0.000057 against the 0.001 limit.

The refresh clock includes graph submission, execution, output copy and synchronization. Client time starts at encoding and includes both post-refresh products and all checks. Neither clock includes key setup or network latency. These tests used the tuned reference. See the [original Cheddar comparison](GPU-STUDIES.md) for the earlier baseline.

## Repeat the checks

Run the offline checks from the repository root with Python 3.10 or later.

```bash
python3 -B tools/verify.py
python3 -B -m unittest discover -s tests -v
```

For live checks, install from the [quick start](../README.md#run-your-first-encrypted-calculation). The [CPU activation guide](../prokyonfhe/nonlinear/README.md), [selector guide](../prokyonfhe/selector/README.md) and individual GPU guides include native build commands. For the [B300](../prokyonfhe/refresh/README.md), run smoke before full or stress. Use the same directory for the three modes. For a second run of any mode, start a new build and repeat smoke first.

The repository includes saved observations and summaries. The raw GPU logs stayed on temporary machines and are unavailable. Offline checks can verify counts, thresholds and selected statistics. New hardware runs are needed to obtain new timings. These tests used synthetic inputs and do not constitute a security assessment.
