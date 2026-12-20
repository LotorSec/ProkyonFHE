# Release history

## v0.1.0-alpha · December 20, 2026

First public ProkyonFHE source release. The Python package uses version `0.1.0a0`.

- Choose between encrypted unsigned integers with the packed BGV selector. A single batch handles 4,096 decisions.
- Compute CKKS Softmax and LayerNorm on up to 32,768 four-feature rows. The native worker shares intermediate values and schedules independent calculations concurrently.
- Build the B300 full-complex refresh path from pinned Cheddar source, CUDA patches and graph drivers. The A100 and H200 implementations have their own instructions in [ports](ports/).
- Recalculate results from the supplied measurements and inspect the [circuit derivations](docs/ALGORITHMS.md), [CPU comparisons](docs/CPU-STUDIES.md) and [GPU comparisons](docs/GPU-STUDIES.md).

Install from the source checkout using the [quick start](README.md). The Python package exposes the CPU paths. CUDA builds require the repository and the appropriate NVIDIA hardware. The GPU numbers come from the original runs. The reorganized GPU builds still need fresh hardware validation. Use synthetic data only.
