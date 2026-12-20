# Credits and licenses

ProkyonFHE's original code is available under the [MIT license](LICENSE). The project combines existing homomorphic encryption libraries with its own circuit implementations, worker scheduling, GPU integration, host conversion routines and validation tools.

| Component | Role | Upstream terms |
|---|---|---|
| Ninefold Compute contributors | Earlier packed selection implementation | [MIT](licenses/selector-MIT.txt) |
| [Microsoft SEAL](https://github.com/microsoft/SEAL) | CPU BGV and CKKS operations | [MIT](licenses/SEAL-MIT.txt) · [Notice](licenses/SEAL-NOTICE.txt) |
| [Intel HEXL](https://github.com/intel/hexl) | Vectorized CPU arithmetic | [License](licenses/HEXL.txt) |
| [Google cpu_features](https://github.com/google/cpu_features) | Processor feature detection | [License](licenses/cpu_features.txt) |
| [Cheddar](https://github.com/scale-snu/cheddar-fhe/tree/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a), Scalable Computer Architecture Laboratory, Seoul National University | Upstream GPU implementation and the base for CUDA patches | [MIT](licenses/Cheddar-MIT.txt) |

The CPU build uses the BLAKE2 reference code supplied with Microsoft SEAL. Its source headers credit Jean-Philippe Aumasson and Samuel Neves. The generator retains the reference attribution and licensing options. This build uses that reference material under [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/).

Third-party tools installed separately, including CUDA, retain their respective terms. No external author or project reviewed or endorsed these measurements.
