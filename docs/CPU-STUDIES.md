# CPU implementation and measurements

The [opt-in selector](../performance/cpu/README.md) includes more recent matched measurements and byte equivalence tests. The numbers below describe earlier builds.

These are the original measurements. See [fresh installation checks](VERIFICATION.md) for the reruns from GitHub.

Both CPU workloads used an AMD EPYC 9V74, Microsoft SEAL 4.1.2 and Intel HEXL 1.2.4. They answer different questions. The selector counts individual decisions across simultaneous clients. The activation timer measures how long two kernels take on the same batch of rows.

[How the algebra works](ALGORITHMS.md) · [Selection API](../prokyonfhe/selector/README.md) · [Activation API](../prokyonfhe/nonlinear/README.md)

## Packed BGV selection

In each of 12 pairs, three clients processed 2,800 measured requests of 4,096 decisions each. The two builds ran in alternating order with matched inputs and independently generated keys. Each arm verified 412,876,800 timed decisions. The primary timer starts at synchronized release after four warmups and ends at process exit. It includes file work and the separate reference comparison.

| Median across rounds | Earlier | Updated |
|---|---:|---:|
| Synchronized decisions per second | 10.136 million | **11.234 million** |
| Including setup and warmups | 9.981 million | **11.053 million** |
| Request latency | 1,095.68 µs | **969.48 µs** |
| Round p99 request latency | 2,239.16 µs | **2,203.87 µs** |

The updated worker won all 12 paired synchronized rounds. The slowest delivered 10.683 million decisions/s. The matched median request slowdown was 46.08×. Using the faster quartile of the separately measured plaintext times gives **61.86×**, above the conservative 50× goal. That calculation uses the nearest-rank lower quartile of 12 reference medians. Neither rate includes network service.

## Encrypted Softmax and LayerNorm

Each row contains four real values bounded by −1 and 1. Population variance is at least 0.25. The test adds 0.00001 to the variance before normalization. The two kernels take the same input. LayerNorm does not consume the output of Softmax.

| Compact format, 24 input pairs | Earlier | Updated | Time saved | Faster pairs |
|---|---:|---:|---:|---:|
| Softmax | 65.496 ms | 52.770 ms | 19.43% | 24 |
| LayerNorm | 27.351 ms | 20.251 ms | 25.96% | 23 |
| Combined | 93.694 ms | **73.054 ms** | **22.03%** | 23 |
| Encoding through validation | 136.296 ms | 116.758 ms | 14.33% | 23 |
| Combined p95 per call | 113.701 ms | 98.222 ms | 13.61% | — |

Eight threads evaluated batches of 32,768 rows. Each 12-input block used every ordering of the original worker, optimized worker and plaintext comparator twice. After two warmups each encrypted process served four compact and four raw requests. Compact output reconstructs the fourth coordinate. We verified all four. The reduction compares medians across input seeds. The median reduction calculated pair by pair was 19.61%. Medians of the two individual kernel times need not add to the median of their sum.

The direct AVX-512 FP64 implementation took 43.124 µs at the median. It uses vector exponential, division and square root. The median of matched slowdowns went from 2,152.05× to 1,674.41×. This remains well above the 2× goal. The ratio measures encrypted kernel evaluation against the plaintext functions.

A rebuild using the same host and dependency prefix won 12 of 12 additional pairs, falling from 88.520 to 71.414 ms. This is same-host replication. A second machine would add useful evidence.

## Accuracy and cost

Across 55 fixture launches, 64 fresh-key launches on challenging inputs and 16 additional launches on a boundary input, 572 requests checked 149,946,368 scalar outputs including repeated and padded rows. The largest observed error was 8.421 × 10⁻⁷. The acceptance gate was below 10⁻⁶. This is a sampled result. The code still checks each new output.

The Python examples set up local processes and return checked clear results. A single Python invocation includes work outside the warm service clock. The benchmarks time preconfigured workers. Benchmark the interface you actually plan to use.

[Saved selection rounds](../results/selector.csv) · [Activation timings](../results/nonlinear.csv) · [FP64 control](../results/plaintext.csv) · [Validation maxima](../results/validation.csv)
