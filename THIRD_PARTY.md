# Credits and licenses

The [Vault desktop](vault/README.md) includes LotorSec’s original Ninefold recovery code under the [MIT license](vault/LICENSE). The earlier Ninefold Compute selector attribution is preserved separately. See [desktop dependencies and notices](vault/docs/BUILD.md#licenses-and-attribution) for gocryptfs, age, zfec and other components. The [Linux private viewer](vault/licenses/private-view.txt) and [Windows vault engine](vault/windows/engine/THIRD_PARTY.txt) include separate dependency notices.

ProkyonFHE's original code is available under the [MIT license](LICENSE). The project combines existing homomorphic encryption libraries with its own circuit implementations, worker scheduling, GPU integration, host conversion routines and validation tools.

| Component | Role | Upstream terms |
|---|---|---|
| Ninefold Compute contributors | Earlier packed selection implementation | [MIT](licenses/selector-MIT.txt) |
| [Microsoft SEAL](https://github.com/microsoft/SEAL) | CPU BGV and CKKS operations | [MIT](licenses/SEAL-MIT.txt) · [Notice](licenses/SEAL-NOTICE.txt) |
| [Intel HEXL](https://github.com/intel/hexl) | Vectorized CPU arithmetic | [License](licenses/HEXL.txt) |
| [Google cpu_features](https://github.com/google/cpu_features) | Processor feature detection | [License](licenses/cpu_features.txt) |
| [Cheddar](https://github.com/scale-snu/cheddar-fhe/tree/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a), Scalable Computer Architecture Laboratory, Seoul National University | Upstream GPU implementation and the base for CUDA patches | [MIT](licenses/Cheddar-MIT.txt) |

The CUDA build instructions identify the upstream source and the order in which to apply the patches. Keep the applicable copyright, license and notice files with redistributed code. Other tools installed separately, including the CUDA toolchain, retain their own terms.

The [GPU comparison](docs/GPU-STUDIES.md) identifies published figures separately from runs conducted for this project. Citing a performance result does not imply collaboration or endorsement.

## Research references

Please cite the upstream work relevant to the operations you use, alongside the [ProkyonFHE software citation](CITATION.cff).

- **Cheddar and its parameters.** Wonseok Choi, Jongmin Kim and Jung Ho Ahn. [Cheddar: A Swift Fully Homomorphic Encryption Library Designed for GPU Architectures](https://doi.org/10.1145/3760250.3762223). Proceedings of the 31st ACM International Conference on Architectural Support for Programming Languages and Operating Systems (ASPLOS ’26). The [upstream citation](https://github.com/scale-snu/cheddar-fhe/blob/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a/README.md) uses publication year 2025. ProkyonFHE applies CUDA and host changes to that pinned source.
- **Microsoft SEAL.** Microsoft Research, Redmond, WA. [Microsoft SEAL, release 4.1](https://github.com/microsoft/SEAL/blob/v4.1.2/README.md#citing-microsoft-seal), January 2023. The CPU builds use 4.1.2.
- **Intel HEXL.** Fabian Boemer, Sejun Kim, Gelila Seifu, Fillipe DM de Souza, Vinodh Gopal et al. [Intel HEXL, release 1.2](https://github.com/IntelLabs/hexl/blob/v1.2.4/README.md#citing-intel-he-acceleration-library), September 2021. The CPU builds use 1.2.4.
- **Performance comparison.** Siddharth Jayashankar et al. [Celeritas: Architecture-Aware FHE Kernel Generation Across Diverse GPUs](https://arxiv.org/abs/2612.06132), December 2026, Table 2 and §7.1. The [GPU study](docs/GPU-STUDIES.md) explains why these published timings cannot establish a head-to-head ranking.

## Additional implementation credits

The opt-in CPU build uses BLAKE2 reference code by Jean-Philippe Aumasson and Samuel Neves supplied with SEAL under the [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) option. See the [performance credits](performance/THIRD_PARTY.md) for the generator and its attribution.

The [Cheddar build script](prokyonfhe/refresh/cheddar_build.sh) separately fetches RAPIDS RMM, spdlog, nlohmann/json and GoogleTest at pinned revisions. The build also uses system dependencies including GMP and the NVIDIA CUDA Toolkit.
