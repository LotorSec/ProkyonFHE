# Faster packed BGV selection on CPU

**Median request latency fell 33.0%, from 966.81 to 647.40 µs.** Each request chooses between two encrypted 16-bit columns at 4,096 positions. The owner still encrypts all three columns, replays the worker calculation and compares the entire reply before decrypting. Most of the gain came from packing and encryption, which fell from 788.23 to 466.03 µs.

## Matched results

| Metric | Release | Candidate |
|---|---:|---:|
| Median request | 966.81 µs | 647.40 µs |
| Median of round p95 values | 1,537.42 µs | 1,026.77 µs |
| Median of round p99 values | 3,760.09 µs | 2,405.64 µs |
| Slowdown against fast plaintext rounds | 55.31× | **37.04×** |
| Slowdown against the historical 15.673 µs reference | 61.69× | **41.31×** |
| Synchronized selections per second | 10.77 million | 15.77 million |

The candidate won all 12 latency comparisons. Each round’s median stayed below 50× its matching plaintext median. The conservative score uses the third-fastest of 12 plaintext medians, 17.4805 µs. Against the faster historical reference, 11 of 12 candidate rounds cleared 50×. Throughput exceeded 10 million/s in 10 rounds and dipped to 6.64 million/s at its lowest.

Three clients shared nine logical CPUs on an AMD EPYC 9V74. Each ran 2,800 timed requests per round, giving **412,876,800 verified selections per implementation**. Request latency runs from preparation through verified decode. Synchronized throughput covers barrier release through process exit, including file I/O and the additional plaintext check. These local synthetic measurements exclude networking. See the [timing definitions](run/README.md) and [round data](results/results.json).

## What changed

Three shorter pilots measured successive changes on distinct inputs. Each percentage compares with the release in that pilot.

| Candidate | Change | Latency reduction |
|---|---|---:|
| [Pilot 1](pilot1/results.json) | Reuse per-column buffers and simplify thread coordination | 4.8% |
| [Pilot 2](pilot2/results.json) | Also process independent BLAKE2Xb output blocks in parallel for SEAL’s 4 KiB refills | 21.7% |
| [Pilot 3](pilot3/results.json) | Also group coefficient writes, vectorize bit counts and use HEXL modular multiply-add | 32.9% |

The main run used the pilot 3 binary with fresh inputs. The [compatibility check](equivalence/bulk.log) matched stock SEAL byte for byte on the recorded fixtures. Deterministic inputs and keys for that check stay in a separate test executable.

## Verify the saved runs offline

From this folder, use Python 3.11 or newer and NumPy 2.3.5. Each folder contains its manifest, summary and compressed raw CSV and log files. The verifier expands the records into a temporary directory, regenerates fixtures and checks the digests, timings and summaries. It leaves your checkout unchanged.

```bash
python3 -B verify_saved.py
```

## Build and run

Start in a clean copy on x86-64 Linux with GCC and G++, GNU binutils, Bash, CMake, Ninja, curl, tar, zstd development headers, taskset and the Python requirements above. The measured build used GCC 14.2 and AVX-512. Build on the target host because the compiler uses native CPU instructions. The full benchmark requires CPU IDs 0 through 8.

```bash
bash build.sh
python3 -B selector/selector.py --build fast selector/example.csv
bash measure.sh
```

The build fetches and checks pinned dependencies, including SEAL 4.1.2 and HEXL 1.2.4. The example returns 7, 99, 65535 and 0. Substitute `--build control` to use the release. The measurement script writes and verifies `new-trials/`. Pass a fresh directory name to repeat it.

## Scope of the CPU changes

The vectorized refill is a separate link-time option for this pinned build. It uses the original BLAKE2Xb root, all reference rounds and the same serialized block order. It handles the 4 KiB output, 8-byte counter and 64-byte seed shape on compatible x86-64 CPUs. Other cases use the stock library. The grouped packing code preserves the sequence of draws. AVX-512 VBMI, BW and VPOPCNTDQ accelerate eight records per iteration on the measured host. The modular multiply-add calls Intel HEXL only for the specific tested BGV profile. There are no benchmark seeds in the application key path.

The clean build in [rebuild.log](rebuild.log) reproduced all three executable SHA-256 digests from the [benchmark manifest](results/manifest.json). The deterministic equivalence checks, smoke tests and recorded benchmarks are functional tests. This variant requires its own review before use with sensitive data. Use the unmodified control for comparison and keep this variant opt-in.
