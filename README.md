# Prokyon Vault

**Encrypted folders, recoverable backups and private computation for Linux.**

[Build the desktop app](vault/docs/BUILD.md) · [Encryption explained](vault/docs/ENCRYPTION.md) · [Ninefold recovery](vault/docs/PROTECTION.md) · [Measured timings](vault/docs/TIMINGS.md) · [What changed](vault/docs/CHANGES.md) · [ProkyonFHE research](#prokyonfhe)

Prokyon Vault is built to protect personal files as the threats to them change. A stolen drive is one risk. Malware, a compromised account or an AI agent with broad file access can also expose documents while you’re using your computer.

Prokyon encrypts folders on your computer or external drive. You can keep sensitive files locked behind a second passphrase while you work in the rest of the folder. Signed **Ninefold** backups give you a way to recover an encrypted vault even if four of the nine backup pieces are lost.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="vault/docs/locked-dark.png">
  <img src="vault/docs/locked-light.png" alt="Prokyon Personal on Linux showing a locked local vault and the steps to unlock, encrypt and lock again" width="100%">
</picture>

**Desktop preview 0.3.8 · In active development.** The launcher calls the app **Prokyon Personal**. The default source build targets Intel and AMD x86-64 Linux computers and works without a dedicated GPU. [See hardware requirements and test coverage](vault/docs/BUILD.md).

### What stays protected

While a vault is locked, its stored file contents and names are encrypted. Once you unlock it, software with your account’s permissions can read ordinary files through the open vault. **Double lock** keeps selected files encrypted until you enter their separate passphrase.

Malware that controls your computer may capture a passphrase or copy an open document. Anyone with write access may still delete encrypted files. Keep independent offline backups and practice restoring them. This preview has no independent security audit. Test it with disposable files.

| What you want to protect | Where to start |
|---|---|
| Working documents on your desktop or a USB drive | [Create a vault](vault/README.md#try-it-in-five-minutes-after-building) with encrypted contents and filenames |
| A file that needs its own passphrase | [Choose a lock level](vault/README.md#choose-a-lock-level) and verify the new copy |
| A backup that can survive missing pieces | [Understand the five-of-nine rule](vault/docs/ENCRYPTION.md#ninefold-recovery) and [practice a restore](vault/docs/RECOVERY-CARD.md) |
| A portable archive with two independent recovery routes | [Explore experimental post-quantum files](vault/docs/PORTABLE.md) |

### Private computation

**Homomorphic encryption** lets a worker do arithmetic on encrypted numbers. Your computer prepares the numbers, keeps the secret key and checks the worker’s answer. The [worked examples](vault/docs/ENCRYPTION.md#how-homomorphic-computation-fits-in) show which parts see plaintext.

The experimental [owner approval flow](vault/docs/ENCRYPTION.md#giving-an-assistant-one-answer) explores how an assistant could request a calculation without gaining access to the underlying files. You approve the calculation, inspect the result and decide whether to share it. The preview uses 4,096 generated records and runs locally without a live AI connection.

### What we measured

On one AMD Ryzen 9 5900X, using CPU execution and a memory-backed Linux filesystem, the desktop helpers produced these medians over seven measured runs.

| Task | Median | What was checked |
|---|---:|---|
| Import 16 MiB into an open vault | 42 ms | Read back the staged copy and compare every byte through the vault view |
| Save a Ninefold snapshot | 445 ms | Package the locked vault and verify its signed records |
| Restore that snapshot | 158 ms | Verify the signed record and reconstructed vault. A separate unlock and byte comparison also passed. |
| Protect a 16 MiB file with the post-quantum format | 851 ms | Reopen through both independent credential routes |
| Select between 4,096 pairs of encrypted integers | 29 ms | Launch local processes, run diagnostics and verify every answer |

[Read the timing breakdown and reproduce it](vault/docs/TIMINGS.md) · [Inspect the raw data](vault/bench/ryzen-5900x.jsonl)

Recovery tests tried **every combination** at the threshold. All 126 five-piece sets recovered and all 126 four-piece sets were refused. Each snapshot stores all nine pieces on one device. Keep another copy elsewhere, the private recovery file separate and the original vault passphrase safe. The [test record](vault/docs/CHANGES.md) explains what still needs real hardware testing.

### Help shape the preview

We welcome [suggestions, bug reports and usability feedback](https://github.com/LotorSec/ProkyonFHE/issues), especially from people trying their first restore or building on different Linux hardware. Use invented examples and leave private information out of public issues.

[Vault source and user guide](vault/README.md) · [Terminal guide](vault/docs/TERMINAL.md) · [Contribute](CONTRIBUTING.md) · [Report a security concern privately](SECURITY.md#reporting-concerns)

---

## ProkyonFHE

**Fully homomorphic encryption (FHE) for CPUs and NVIDIA GPUs.**

Select between encrypted integers, compute Softmax and LayerNorm, or refresh a CKKS ciphertext and keep computing. ProkyonFHE provides C++ kernels, Python APIs for the CPU operations and CUDA builds for three GPU generations.

[Quick start](#run-your-first-encrypted-calculation) · [How it works](docs/ALGORITHMS.md) · [Faster builds](performance/README.md) · [Hardware tests](docs/VERIFICATION.md) · [Cite](#citation-and-authorship) · [Release notes](CHANGELOG.md)

| Operation | What it does | Code |
|---|---|---|
| BGV selection | Makes 4,096 encrypted choices per batch with one ciphertext product | [CPU](prokyonfhe/selector/README.md) · [A100](ports/a100/README.md) |
| CKKS Softmax and LayerNorm | Evaluates both functions on up to 32,768 four-value rows | [CPU](prokyonfhe/nonlinear/README.md) · [A100](ports/a100/README.md) |
| CKKS bootstrapping | Refreshes 32,768 complex slots and checks two subsequent encrypted squares | [H200](ports/h200/README.md) · [B300](prokyonfhe/refresh/INTEGRATION.md) |

> **v0.1.0-alpha.2** Use synthetic data on a trusted machine. The examples return decrypted, checked outputs. See [security and intended use](SECURITY.md).

## Run your first encrypted calculation

On Linux x86-64, install Git, Python 3.10 or newer with venv, GCC with OpenMP, curl, tar, util-linux and zstd development headers. The first run downloads and verifies pinned dependencies before compiling the native worker.

```bash
git clone https://github.com/LotorSec/ProkyonFHE.git
cd ProkyonFHE
python3 -m venv .venv
source .venv/bin/activate
python -m pip install cmake ninja .
```

### Softmax and LayerNorm

This example needs AVX-512 IFMA. On Linux, run `grep -m1 -ow avx512ifma /proc/cpuinfo`. If the command prints nothing, try [encrypted selection](#encrypted-selection) instead.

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

The [opt-in builds](performance/README.md) accelerate three paths. On an A100, computing encrypted Softmax and LayerNorm together took **4.410 ms** with the batch on the GPU. A sustained local request, including encryption, transfers, decryption and decoding, took **34.951 ms** with 16 CPU threads.

Each row compares medians from the same machine with matched inputs. The controls use the alpha.1 implementations. The default Python installation still uses those controls.

| Hardware | Operation | Control | Opt-in | Time saved |
|---|---|---:|---:|---:|
| NVIDIA A100 SXM4 80 GB | [Softmax and LayerNorm](performance/gpu/CHANGELOG-GPU.md) · 32,768 four-value rows on device | 10.550 ms | **4.410 ms** | 58.2% |
| NVIDIA A100 SXM4 80 GB | [Sustained full request](performance/gpu/README.md) · 16 CPU threads | 59.854 ms | **34.951 ms** | 41.6% |
| AMD EPYC 9V74 | [Verified selection](performance/cpu/README.md) · 4,096 choices per request | 966.81 µs | **647.40 µs** | 33.0% |
| NVIDIA B300 SXM6 AC | [Full-complex CKKS refresh](performance/refresh/README.md) · 32,768 computed slots | 6.2884 ms | **6.1695 ms** | 1.89% |

**A100.** Fusing transform stages and pointwise operations reduced the two graphs from 452 to 332 nodes. The two independent functions run on separate streams. All 576 confirmation calls finished below 5 ms with inputs on the GPU. Against GPU FP64, the median overhead fell from 807.68× to 337.43×. In the sustained full-request test, 245 of 256 calls finished below 50 ms and p99 was 56.391 ms.

**CPU.** Reusing packing buffers and processing independent output blocks in parallel raised median throughput from 10.77 to **15.77 million selections per second** across three clients. Both versions verified 412,876,800 timed choices. The optimized path reached 37.04× the lower-quartile plaintext time. The [compatibility checks](performance/cpu/equivalence/README.md) cover synthetic cases. Independent security review remains open.

**B300.** Scheduling independent component reductions concurrently and avoiding a device copy saved about 119 µs per ciphertext. The candidate won all 192 matched refreshes. The full client time barely changed. All 560 measured calls passed the error checks after refresh and two subsequent encrypted squares. None cleared 5.895 ms. The [stage profiler](performance/refresh/profile/README.md) and [one-pass split](performance/refresh/next/README.md) are separate prototypes awaiting GPU validation.

[Download the interactive dashboard](https://raw.githubusercontent.com/LotorSec/ProkyonFHE/main/performance/ProkyonFHE-Results.html) · [Raw data and build instructions](performance/README.md) · [Earlier CPU, A100, H200 and B300 results](docs/VERIFICATION.md)

## Try the faster builds

In a fresh checkout, choose the path for your hardware. The scripts build locally and use synthetic test data. Follow the linked guides for prerequisites.

| Path | Run from the repository root |
|---|---|
| [CPU selection](performance/cpu/README.md) | `bash performance/cpu/build.sh` |
| [A100 activations](performance/gpu/README.md) | `bash performance/gpu/run.sh build` |
| [B300 refresh](performance/refresh/README.md) | `bash performance/refresh/execute.sh` |

## Check the results

The original alpha records and the new comparisons have separate verification commands. For all checks, use Linux x86-64, Python 3.12 with NumPy 2.3.5, Bash, GNU coreutils and a C++17 compiler. No GPU or cloud account is needed.

To keep the verification dependencies separate from your quick-start environment, run these commands from the repository root in a fresh shell.

```bash
python3.12 -m venv .venv/verification
source .venv/verification/bin/activate
python -m pip install numpy==2.3.5
python3 -B tools/verify.py
python3 -B -m unittest discover -s tests -v
bash performance/verify.sh
```

The performance verifier checks the file digests, regenerates the selection fixtures and rebuilds the GPU timing tables from saved records. For fresh hardware measurements, see the [performance guide](performance/README.md).

## Citation and authorship

[LotorSec](https://github.com/LotorSec) created and maintains ProkyonFHE. To cite this version, use [CITATION.cff](CITATION.cff) or the following reference.

> LotorSec (2026). *ProkyonFHE* (v0.1.0-alpha.2) [Computer software]. https://github.com/LotorSec/ProkyonFHE/tree/v0.1.0-alpha.2

Please also credit the [upstream libraries and papers](THIRD_PARTY.md#research-references) used in your work. In particular, cite [Choi, Kim and Ahn’s Cheddar paper](https://doi.org/10.1145/3760250.3762223) when using the refresh implementation or its parameters.

**Development and validation.** LotorSec directed the project and set the performance goals. OpenAI ChatGPT and Codex assisted with implementation, testing, analysis and documentation. The [December 26 CPU reruns](docs/replication/README.md) used fresh builds. The GPU checks in that review recomputed archived measurements. No external laboratory or upstream project has certified these results.

## License and contributions

ProkyonFHE builds on [Microsoft SEAL](https://github.com/microsoft/SEAL), [Intel HEXL](https://github.com/intel/hexl) and [Cheddar](https://github.com/scale-snu/cheddar-fhe).

[MIT license](LICENSE) · [Upstream credits](THIRD_PARTY.md) · [Contributing](CONTRIBUTING.md)
