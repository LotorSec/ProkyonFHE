![ProkyonFHE — C++ kernels, Python APIs and CUDA acceleration](docs/prokyon.svg)

# ProkyonFHE · Compute on encrypted data

[How the math works](docs/ALGORITHMS.md) · [GPU performance](docs/GPU-STUDIES.md) · [CPU performance](docs/CPU-STUDIES.md) · [Contributing](CONTRIBUTING.md) · [Release notes](CHANGELOG.md)

ProkyonFHE is a CPU and CUDA toolkit for **selecting encrypted values, evaluating neural network functions and refreshing complex ciphertexts**. It includes native C++ implementations, Python interfaces for the two CPU workloads, and the CUDA source changes and build scripts for NVIDIA A100, H200 and B300 hardware.

The idea behind ProkyonFHE is to change the shape of the computation before trying to make every instruction faster. For encrypted selection, rewriting the decision as `R + b(L − R)` lets one multiplication choose between two encrypted values. For LayerNorm, four centered values carry only three independent pieces of information. We use three squared contrasts to compute the variance. For Softmax, we share polynomial terms across the row and reconstruct the fourth output. On the GPU, we let the real and imaginary branches of a refresh run concurrently.

**What changed in practice?** The CPU worker used **22.0% less time** than its previous version for encrypted Softmax and LayerNorm. On one B300, our first full-complex comparison reduced refresh time **35.8% against the local Cheddar GPU control**. Later work brought the median to **6.291 ms** on computed inputs in a separate session.

> **v0.1.0-alpha** · This is research software for local, non-sensitive inputs. The APIs return decrypted values after checking them against a reference. The implementation has no independent security review.

## Choose an operation

| Use case | Implementation | What you get |
|---|---|---|
| Choose between two integers without exposing the flag to the worker | [Packed BGV selector](prokyonfhe/selector/README.md) | Python and CSV interfaces, 4,096 decisions per batch |
| Compute Softmax and LayerNorm on the same encrypted rows | [CKKS activations](prokyonfhe/nonlinear/README.md) | Python and JSON interfaces, up to 32,768 four-value rows |
| Continue computing after a ciphertext refresh | [B300 integration guide](prokyonfhe/refresh/INTEGRATION.md) | Cheddar source patches, a CUDA Graph driver and two follow-on encrypted multiplications |
| Work with earlier GPU targets | [A100 code](ports/a100/README.md) · [H200 code](ports/h200/README.md) | Separate hardware-specific build and validation paths |

## Run your first encrypted calculation

Use Linux x86-64, Python 3.10 or newer, GCC with OpenMP, CMake, Ninja, curl, tar, util-linux and zstd development headers. The activation path needs AVX-512 IFMA. The first native build downloads and checks pinned dependencies. Use a trusted machine and synthetic data.

```bash
git clone https://github.com/LotorSec/ProkyonFHE.git
cd ProkyonFHE
python3 -m venv .venv
source .venv/bin/activate
python -m pip install .
python -m examples.activations
```

### Softmax and LayerNorm

```python
from prokyonfhe import evaluate

out = evaluate([[-1, 0, 0, 1]])
print([round(x, 5) for x in out["softmax"][0]])
# [0.07233, 0.19661, 0.19661, 0.53445]
print(out["layernorm"][0])  # approximately [-1.4142, 0, 0, 1.4142]
```

Supply four real numbers per row, each in [−1, 1], with population variance of at least 0.25. The owner pads small inputs to the fixed batch size. A single sample therefore costs much more per row than a full batch. The code rejects unsupported rows.

### Encrypted selection

Build the selector once into a new directory. The smoke check needs three available logical CPUs.

```bash
prokyonfhe build-selector "$HOME/prokyon-selector"
prokyonfhe select --build "$HOME/prokyon-selector" prokyonfhe/selector/example.csv
```

```python
from pathlib import Path
from prokyonfhe import select_rows

rows = [(7, 42, 1), (10, 99, 0)]  # left, right, encrypted choice
print(select_rows(rows, build=Path.home() / "prokyon-selector"))
# [7, 99]
```

The flag selects the left operand for 1 and the right operand for 0. Both operands must be unsigned 16-bit integers. Python receives the clear inputs locally. The owner encrypts them before the worker evaluates the choices.

## How the GPU implementation progressed

![One B300, two comparison sessions. Refresh medians fell from 11.595 to 7.444 ms in the first, and from 6.311 to 6.291 ms in the second.](docs/refresh.svg)

A refresh lets an encrypted calculation continue. In these runs one ciphertext held 32,768 complex values. After refreshing it, we squared the encrypted result twice and checked every slot at all three stages. No imaginary component was dropped.

| Hardware | Workload | Control | ProkyonFHE |
|---|---|---:|---:|
| A100 SXM4 80 GB | Encrypted Softmax and LayerNorm, GPU-resident | 16.952 ms | **10.635 ms** |
| H200 | Full-complex refresh against Cheddar | 13.764 ms | **12.650 ms** |
| B300 SXM6 AC | Full-complex refresh against Cheddar | 11.595 ms | **7.444 ms** |
| B300 SXM6 AC | Later refresh comparison against our tuned baseline | 6.311 ms | **6.291 ms** |
| B300 with Xeon 6767P | Same later run, encoding through three checks | 145.22 ms | **30.87 ms** |
| EPYC 9V74 | Encrypted Softmax and LayerNorm | 93.694 ms | **73.054 ms** |
| EPYC 9V74 | Packed decisions across three clients | 10.136 million/s | **11.234 million/s** |

These are medians from separate comparisons. Read across each row. The A100 run covered different operations. The biggest improvement in the final B300 run came from decoding on the host. The client saved 114 ms while refresh itself saved about 20 µs.

## Check the numbers

```bash
python3 tools/verify.py
python3 -m unittest discover -s tests -v
```

These offline checks need only the Python standard library. They recalculate the headline results from the [saved measurements](results/), with no GPU rental. For new measurements, follow the instructions in each module. The reorganized GPU builds still need fresh hardware runs.

## Where performance still falls short

The final B300 refresh stayed above our 5.895 ms goal. The optimized CPU activation kernels still took about 1,674 times as long as the matched vectorized FP64 calculation. The [CPU results](docs/CPU-STUDIES.md) explain how the reference was timed. Read the [security notes](SECURITY.md) before adapting either interface.

## Built on open source

ProkyonFHE builds on [Microsoft SEAL](https://github.com/microsoft/SEAL), [Intel HEXL](https://github.com/intel/hexl) and [Cheddar](https://github.com/scale-snu/cheddar-fhe). The new work is in circuit implementation, parallel scheduling, conversion and verification. See the [MIT license](LICENSE) and [upstream credits and notices](THIRD_PARTY.md).
