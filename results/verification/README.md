# Fresh installation checks · December 20, 2026

These synthetic runs started with the public [v0.1.0-alpha revision](https://github.com/LotorSec/ProkyonFHE/commit/bda33455fdf8917caa88e637e15b5ad1ab35a9ed). They also exercised the CMake, backend selection and report fixes before publication. Each JSON file preserves a saved summary or set of observations. The original development measurements are one directory up.

| Records | What the clock covers |
|---|---|
| [CPU inputs](cpu-inputs.json) and [medians](activations.json) | EPYC 9V74, 24 matched seeds. The combined kernel time excludes setup and client work. The checked time includes encoding through verification. Other work ran on the host. |
| [Isolated selector](selector-isolated.json) and [selector during compilation](selector-during-compilation.json) | Three clients, 12 rounds per build in each run. The synchronized rate in `warm_wall` counts decisions per second after warmup through process exit. |
| [Boundary cases](cpu-boundaries.json) | Four launches for each of six synthetic input families. Each records maximum absolute errors over 32,768 rows. |
| [A100 SXM4](A100.json) | The activation comparison starts with GPU-resident ciphertexts. The service throughput includes encryption, replay, decryption and checks. The separate patched selector runs used an unset backend flag, then 0, then 1. |
| [H200](H200.json) | Each refresh timing is a pair of input type and microseconds. Type 0 is computed and 1 is direct. The example overlapped GPU work. Use `serialtest` for the isolated full-complex run. The known-real path drops the imaginary branch. The activation groups use the A100 port recompiled for Hopper. |
| [B300 SXM6 AC](B300.json) | Refresh covers graph submission through output copy and synchronization. The `all3_us` clock includes encoding through verification of the refresh and two later squares. The full comparison used eight decoder workers, stress used one. Both exclude setup and network traffic. |

The B300 `original` group passed numerical checks after the empty report was moved out of the audit directory. The original wrapper itself failed. The corrected wrapper produced the smoke, full and stress reports with the same GPU binaries. In full comparisons, `combo` is the tuned reference and `combined` is the candidate. The slot count includes all three outputs per call.

From the repository root, run `python3 -B -m unittest discover -s tests -p test_verification.py -v` to check the saved files offline. The tests can recompute paired CPU medians and H200 timings. A100 activation and B300 latency percentiles are saved aggregates. The original GPU logs are unavailable here. The checks do not rerun hardware or assess cryptographic security.
