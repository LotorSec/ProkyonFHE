# ProkyonFHE

**Fully homomorphic encryption (FHE) for CPUs and NVIDIA GPUs.**

Select between encrypted integers, compute Softmax and LayerNorm, or refresh a CKKS ciphertext and keep computing. ProkyonFHE provides C++ kernels, Python APIs for the CPU operations and CUDA builds for three GPU generations.

[Quick start](#run-your-first-encrypted-calculation) · [How it works](docs/ALGORITHMS.md) · [Hardware tests](docs/VERIFICATION.md) · [Release notes](CHANGELOG.md)

| Operation | What it does | Code |
|---|---|---|
| BGV selection | Makes 4,096 encrypted choices per batch with one ciphertext product | [CPU](prokyonfhe/selector/README.md) · [A100](ports/a100/README.md) |
| CKKS Softmax and LayerNorm | Evaluates both functions on up to 32,768 four-value rows | [CPU](prokyonfhe/nonlinear/README.md) · [A100](ports/a100/README.md) |
| CKKS bootstrapping | Refreshes 32,768 complex slots and checks two subsequent encrypted squares | [H200](ports/h200/README.md) · [B300](prokyonfhe/refresh/INTEGRATION.md) |

> **v0.1.0-alpha.1** Use synthetic data on a trusted machine. The examples return decrypted, checked outputs. See [security and intended use](SECURITY.md).

## Run your first encrypted calculation

On Linux x86-64, install Python 3.10 or newer with venv, GCC with OpenMP, curl, tar, util-linux and zstd development headers. The first run downloads and verifies pinned dependencies before compiling the native worker.

```bash
git clone https://github.com/LotorSec/ProkyonFHE.git
cd ProkyonFHE
python3 -m venv .venv
source .venv/bin/activate
python -m pip install cmake ninja .
```

### Softmax and LayerNorm

This example needs AVX-512 IFMA. For a machine without it, try [encrypted selection](#encrypted-selection).

```bash
python -m examples.activations
```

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

## How it works

The selector evaluates `R + b(L − R)`. A single encrypted multiplication chooses the left or right value. For LayerNorm, a centered row of four numbers has just three independent components. Three squared contrasts give the variance, saving one encrypted square per packed batch. Softmax shares polynomial terms across the row and reconstructs the last probability from the other three.

On the B300, the real and imaginary parts of the refresh run concurrently. Fused transforms reduce temporary writes, and the CPU decoder reuses its lookup tables. [Follow the derivations and implementation](docs/ALGORITHMS.md).

## Performance

These runs started with fresh checkouts of the public alpha. Times are medians. Each row has its own workload and timing boundary.

| Hardware | Workload | Earlier result | Fresh run |
|---|---|---:|---:|
| AMD EPYC 9V74 | Packed selections, three clients | 11.234 million/s | **10.814 million/s** |
| AMD EPYC 9V74 | Encrypted Softmax and LayerNorm | 73.054 ms | **76.817 ms** |
| NVIDIA A100 SXM4 | Packed selection endurance | 15.87 million/s | **15.94 million/s** |
| NVIDIA A100 SXM4 | GPU-resident Softmax and LayerNorm | 10.635 ms | **10.549 ms** |
| NVIDIA H200 | Full-complex bootstrap, computed input | 12.650 ms | **12.452 ms** |
| NVIDIA B300 SXM6 AC | Full-complex bootstrap, computed input | 6.291 ms | **6.305 ms** |
| NVIDIA B300 SXM6 AC | Encoding through all three output checks | 30.87 ms | **35.73 ms** |

**What improved on the same hardware?** On the A100, fusing the activation kernels reduced the median from 16.785 to 10.549 ms. On the B300, the largest gain came from the client. Time through all three checks fell from 112.11 to 35.73 ms against our tuned reference. The bootstrap itself took 6.336 ms on that reference.

An earlier B300 run reduced full-complex refresh time by **35.8%** against a local Cheddar control, from 11.595 to 7.444 ms. That comparison used a different baseline. The new run checked the two tuned versions. The 5.895 ms target remains open.

[Verification and fixes](docs/VERIFICATION.md) · [CPU measurements](docs/CPU-STUDIES.md) · [GPU comparisons](docs/GPU-STUDIES.md)

## Check the results

```bash
python3 -B tools/verify.py
python3 -B -m unittest discover -s tests -v
```

These commands check the [saved measurements](results/) and reporting code with the Python standard library. For live native tests, use the hardware guides above. The [verification guide](docs/VERIFICATION.md) explains which tests ran on real GPUs and which fixes they covered.

## License and contributions

ProkyonFHE builds on [Microsoft SEAL](https://github.com/microsoft/SEAL), [Intel HEXL](https://github.com/intel/hexl) and [Cheddar](https://github.com/scale-snu/cheddar-fhe).

[MIT license](LICENSE) · [Upstream credits](THIRD_PARTY.md) · [Contributing](CONTRIBUTING.md)
