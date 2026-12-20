# Historical GPU measurements

[gpu-history.csv](gpu-history.csv) records separate benchmark studies with synthetic data on single rented GPUs. A row describes one timing boundary or rate. Compare variants only within a matching input domain, workload, host session and clock. Sample counts include repeated work with shared process state. No GPU was rerun for this ledger.

## Reading the numbers

Each source ID identifies an original file below. Archived samples refer to measurements in the original lab ZIPs. The selector has run-level data or a single endurance summary. Report-only rows transcribe the original tables. The historical archives and reports are separate from this ledger. A digest identifies the exact source bytes and cannot independently attest to a hardware run.

Times use milliseconds. M means one million verified selections and x denotes a ratio. The p95 and p99 columns use the row’s unit. Blank cells mean no percentile was entered. The two H200 groups use linearly interpolated percentiles recomputed from the archived calls. Each refresh time covers one entire ciphertext.

- **A100 SXM4, Phase 3.** Source AZ, summary.json and data/ records, with A as the companion dashboard. SEAL 4.1.2 with CUDA evaluated both functions on 32,768 rows of four real values in [−1, 1] with population variance at least 0.25. The resident comparison used 16 inputs and 36 timings per encrypted path per input. The 788.10× figure takes the median of matched ratios against synchronized GPU FP64. The pinned-buffer local round trip starts at encoding and ends after decoding. All 55 final accuracy batches passed the 10⁻⁶ gate. Neither A100 workload bootstrapped.
- **A100 selector.** Each request covered 4,096 decisions with 28 requests in flight, including encryption, a separate worker, local replay, decryption and verification. The endurance run verified 469,762,048 decisions in 29.60 s. The five-run throughput comparison used fresh inputs and a CPU plaintext service. Its 87.64× ratio is a throughput comparison, separate from nonlinear overhead.
- **H200, Phase 4.** Source HZ, results/compare.json, arm 1 in a1 through a3, with H as the companion report. OpenFHE 1.6.1 with FIDESlib used two digits, a 56/55-bit configuration and a 16-slot in-place refresh. The synchronized clock includes the first call of each process. Computed inputs preceded direct inputs. The 19.012 ms computed median missed the 0.100 ms target.
- **H200, Phase 5.** Source P5Z, results/observations.csv, groups paired and truecx, with P5 as the companion report. The full variant can process either domain. The real-only variant discards the imaginary data path and requires known-real inputs. The archived confirmation groups exclude a mislabeled pilot. Stock Cheddar GPU and both modifications share the accelerated host test decoder.
- **B300, Phases 6 and 6B.** The P6 report gives a held-out comparison across three processes per build. The P6B report describes an exploratory screen on different input indices from its control. Only eight candidate calls per input type were timed. The planned confirmation was unverified. No candidate call reached 5.895 ms. The selected graph reserved 7 GiB extra and excluded 4.131 ms of median reusable setup. The two B300 reports are the sole sources used here.

The Cheddar-derived runs used the 35-bit StC-first preset with 32,768 slots. Computed inputs used z² − 0.32 before refresh. Direct inputs bypassed this step. The CUDA Graph clock includes the stable device output copy and synchronization. It excludes capture, key setup, client work and subsequent checks. Refresh returned level 19 from 3. Two additional encrypted squares were checked, without testing the remaining depth. The strict H200 run also checked two subsequent squares. These synthetic measurements establish neither security assurance nor production service latency.

## Source fingerprints

Historical filenames preserve their original project label for identification.

| ID | Original file | SHA-256 |
|---|---|---|
| A | Veilrun-A100-Results.html | `3f490efad6614db27ec1daf8b1e2ca424f7b106cbce652124f2e425096ec68a8` |
| AZ | Veilrun-CUDA-Lab.zip | `d526b4d0a79c34daf12db4cea1a3e96e86b1881a9e7ba8a73a2895cbf59cfa6b` |
| H | Veilrun-H200-Results.md | `3f2d9dba566fbb48514cdfb04685c9c6707c9f46e054df216f59a8edd2756399` |
| HZ | Veilrun-H200-Bootstrap-Lab.zip | `fa69c80475f818d19cd3c40335e55126e6554fde6972cc3f76b44969f0787cc0` |
| P5 | Veilrun-Phase-5-Results.md | `794ec89213b012b79ddaef060d91a02e52b3dfb3bd406944877729b5a9ba6516` |
| P5Z | Veilrun-Phase-5-Lab.zip | `a56983cbb97124cd62449a60deab3f6d0145e222c0d72ad70c1f8b11fc441f0d` |
| P6 | Veilrun-Phase-6-Results.md | `2bcf409dad5dbbd4f131ff5a4729ee25aea5e88550781497b97d59d77b8d942c` |
| P6B | Veilrun-Phase-6B-Results.md | `5345c9088dd40d9e149856005459af133eff81bf5f62f355a97ae0c8ab3b3634` |
