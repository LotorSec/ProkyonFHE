# Release history

## v0.1.0-alpha.1 · December 20, 2026

This update fixes three issues found by installing the public alpha on clean machines. The Python package version is `0.1.0a1`.

- The CPU dependency builder now supports CMake 4 without requiring a manual policy setting.
- The B300 runner writes its audit report only after validation succeeds. A failed audit leaves no empty report behind.
- The A100 selector treats `VR_CPU_WORKER=0` as a GPU request, accepts `1` for CPU, rejects invalid settings and names the backend in its result.

The [verification guide](docs/VERIFICATION.md) records the CPU and NVIDIA A100, H200 and B300 runs. The release includes [measurement summaries](results/verification/README.md) and ten additional offline tests. The fixes leave the encrypted arithmetic unchanged.

## v0.1.0-alpha · December 20, 2026

First public ProkyonFHE source release. The Python package uses version `0.1.0a0`.

- Choose between encrypted unsigned integers with the packed BGV selector. A single batch handles 4,096 decisions.
- Compute CKKS Softmax and LayerNorm on up to 32,768 four-feature rows. The native worker shares intermediate values and schedules independent calculations concurrently.
- Build the B300 full-complex refresh path from pinned Cheddar source, CUDA patches and graph drivers. The A100 and H200 implementations have their own instructions in [ports](ports/).
- Recalculate results from the supplied measurements and inspect the [circuit derivations](docs/ALGORITHMS.md), [CPU comparisons](docs/CPU-STUDIES.md) and [GPU comparisons](docs/GPU-STUDIES.md).

Install from the source checkout using the [quick start](README.md). The Python package exposes the CPU paths. CUDA builds require the repository and the appropriate NVIDIA hardware. The first release reported the original runs. The follow-up hardware checks are documented above. Use synthetic data only.
