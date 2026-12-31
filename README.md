# <img src="vault/share/prokyon-personal.svg" width="34" height="34" align="middle" alt=""> Prokyon Vault

Prokyon is an **encrypted file vault** designed to reduce the risk of file theft in AI-assisted attacks. Keep sensitive folders locked while an AI agent works on other files.

The outer vault defaults to AES-256-GCM. New Linux vaults can also use [XChaCha20-Poly1305](vault/docs/CIPHERS.md). **On Linux, sending files to the vault and locking individual files default to [post-quantum archives](#post-quantum-file-protection).** Each experimental `.pqk` archive stays encrypted when the vault opens. Manual locks can also require a [USB security key](vault/docs/PORTABLE.md#require-a-usb-security-key) to use the file key.

[Build on Linux](vault/docs/BUILD.md) · [Build on macOS](vault/macos/README.md#local-build) · [Windows x64 preview](vault/windows/README.md) · [AI access controls](#limiting-what-ai-agents-can-read) · [How encryption works](vault/docs/ENCRYPTION.md) · [FHE research](#prokyonfhe)

![Linux workspace with local files on the left, the open vault on the right and a vault list in the sidebar](vault/docs/workspace-preview.png)

*Linux workspace, [0.4.0 development preview](CHANGELOG.md).* [Compare platforms](vault/docs/EXPERIENCE.md) · [Terminal guide](vault/docs/TERMINAL.md)

## Start with one folder

Create a vault on your computer or an external drive. Pick the folders you want, select test files on the left and review where they’ll go on the right. On Linux, prepare a private folder outside the vault for your keys. Prokyon remembers your vaults in the sidebar.

| Platform | Getting started | What’s included |
|---|---|---|
| **Linux** · Intel and AMD x86-64 | [Create your first vault](vault/README.md#try-it-in-five-minutes-after-building) | Workspace, post-quantum file protection by default, sharing, Shield, Ninefold recovery and private computation |
| **macOS 14+** · Apple silicon | [Set up the workspace](vault/macos/README.md#create-and-organize) | The same vault format, multiple vaults, private notes and Auto-protect inside the app |
| **Windows 10/11** · x64 preview | [Build and install](vault/windows/README.md) | Outer vault, file and folder transfers, automatic lock. Cross-compiled on Linux. Unsigned, awaiting native Windows tests. |

These previews work without an account or a dedicated GPU. Before moving a vault, follow the transfer instructions for [macOS](vault/macos/README.md#moving-a-vault-between-linux-and-macos) or [Windows](vault/windows/README.md#copy-a-vault-between-platforms).

> [!IMPORTANT]
> **Sending a file keeps the original.** [Auto-protect](vault/docs/EXPERIENCE.md#auto-protect) also copies new files while your vault is open. Locking protects the vault copy. Files left outside are still readable.

<details>
<summary><strong>See how the Linux Security center checks for readable copies</strong></summary>

Compare the two displayed folders to see which files match. Hidden files, subfolders and other locations are outside this check. You can also review backup status and start a recovery test here.

![Security center showing one matching file outside the vault and the recovery controls](vault/docs/security-center.png)

</details>

## Limiting what AI agents can read

An AI assistant might follow a malicious instruction hidden in a document and try to collect other files. **Keep the vault locked during unattended work.** An agent that can only read the locked storage sees encrypted file contents and names. It may still see file sizes and timestamps.

On Linux, an unlocked vault appears as a regular folder. An agent running with your permissions can read ordinary files there, including files written directly through the mount. A separate file lock limits what opening the vault reveals. Keep the keys and readable originals out of the agent’s reach.

| Linux feature | What you control |
|---|---|
| [Private view](vault/docs/PRIVATE-VIEW.md) | Read a text note without mounting the vault. Check an inner document separately using its own credentials. |
| [File locks](vault/README.md#choose-a-lock-level) | Use the default post-quantum archive or explicitly choose a classic passphrase lock for a document. |
| [Shield](vault/docs/SHIELD.md) | Approve one file and one tool per run. You have 60 seconds to approve. Only the tool launched through Shield is restricted. |
| [Encrypted sharing](vault/docs/SHARING.md) | Verify a recipient’s key and make an encrypted package to deliver yourself. |
| [Private Compute](vault/docs/COMPUTE.md#total-a-local-json-file) | Total a local JSON array of integers. Approve the encrypted calculation and decide separately whether to display the verified answer. The request and answer share a five-minute window. There is no live AI connection. |
| [Emergency lockdown](vault/docs/TERMINAL.md#emergency-lockdown-on-linux) | Press **Ctrl+Shift+L** in Prokyon to revoke terminal access, stop Shield, clear Compute and request a vault lock. Unsaved edits are discarded. If the vault is busy, close the files using it and retry. Wait for **Locked**. |

[What an agent can still access](vault/docs/ENCRYPTION.md#what-an-ai-agent-can-still-do) depends on its permissions. Prokyon cannot stop a program that controls your account from capturing a passphrase or copying a document you have already opened.

[Homomorphic encryption](vault/docs/ENCRYPTION.md#how-homomorphic-computation-fits-in) lets a worker calculate with encrypted numbers. Your computer prepares the numbers, keeps the secret key and checks the answer. File storage and recovery work independently of this research feature.

## Post-quantum file protection

In the [default Linux build](vault/docs/BUILD.md#add-post-quantum-files), **Send to…** creates one `.pqk` per selected file inside the vault. **Lock in current folder…** creates an archive beside the original. [Auto-protect](vault/docs/EXPERIENCE.md#auto-protect) and [new notes](vault/README.md#create-files-inside-an-open-vault) also default to this format. AES-256-GCM encrypts the file data. Three post-quantum algorithms protect the keys and signed records.

| Algorithm | Role in the archive |
|---|---|
| [ML-KEM-1024](https://csrc.nist.gov/pubs/fips/203/final) | Establishes separate secrets for opening the archive with the file key or the recovery key. |
| [ML-DSA-87](https://csrc.nist.gov/pubs/fips/204/final) | Signs the manifest and version records that Prokyon checks when opening a copy. |
| [SLH-DSA-SHA2-256s](https://csrc.nist.gov/pubs/fips/205/final) | Uses a separate signing key to authenticate the policy that authorizes the archive signer. |

Prokyon creates two encrypted key files per archive and verifies the entire document with each one before saving.

- **File key** — Use the matching `.pqkey` and its passphrase. If you enabled USB protection, touch the enrolled FIDO2 key or verify your identity on either device in a [main and spare pair](vault/docs/VERIFIED-USB.md). Both options are experimental and await physical hardware testing.
- **Recovery key** — Use `.recovery.pqkey` and its own passphrase, even if the USB key is lost. **Move the recovery key offline.** A vault backup omits both external keys.

If the required tools are missing, the post-quantum action stops. **Vault only** and classic `.age` locks are explicit choices. The shared vault format stays the same. Existing files, whole-folder imports, direct writes to the Linux mount and files added on macOS or Windows do not automatically gain a file lock. The macOS and Windows previews open the outer vault only.

[Archive format and recovery steps](vault/docs/PORTABLE.md) · [How the layers fit together](vault/docs/ENCRYPTION.md#post-quantum-file-archives)

[Generate independent passphrases](vault/docs/PASSPHRASES.md) and [test a restored document](vault/docs/RECOVERY-READINESS.md) before relying on your backup.

## Recover a backup with five of nine pieces

[Ninefold](vault/docs/ENCRYPTION.md#ninefold-recovery) splits an encrypted backup into nine pieces. With the signed record and private recovery file, any five valid pieces can rebuild the encrypted vault. You still need its original passphrase to open it.

**All 126 five-piece combinations recovered. All 126 four-piece combinations were refused.** The [test record](vault/docs/CHANGES.md#what-passed) covers the recovery threshold. A drive holding all nine pieces can still fail. Keep a separate offline backup and store the recovery file away from it.

[Practice a restore](vault/docs/RECOVERY-CARD.md) · [Recover without the desktop](vault/docs/RECOVERY-CLI.md) · [Combine a file lock and backup](vault/docs/RESILIENT.md)

> [!WARNING]
> This development preview has no independent professional security audit. Use disposable files first. A compromised computer can capture a passphrase or copy an open document. Anyone with write access may still delete encrypted files. [Read the security limits](SECURITY.md).

## Measured on a Linux desktop

These are 0.4.0 preview medians from seven measured runs after one warmup on an AMD Ryzen CPU using a memory-backed Linux filesystem. Some tests ran concurrently. External drives and other computers will have different timings.

| Task | Median | What was checked |
|---|---:|---|
| Import 16 MiB into an open vault (vault only) | 42.7 ms | Read back the staged copy and compare every byte through the vault view |
| Save a Ninefold snapshot | 445.1 ms | Package the locked vault and verify its signed records |
| Restore that snapshot | 158.5 ms | Verify the signed record and reconstructed vault. A separate unlock and byte comparison also passed. |
| Protect a 16 MiB file with the post-quantum format | 852.7 ms | Reopen through both independent credential routes |
| Select between 4,096 pairs of encrypted integers | 27.3 ms | Launch local processes, run diagnostics and verify every answer |

[Read the timing breakdown and reproduce it](vault/docs/TIMINGS.md) · [Inspect the raw data](vault/bench/preview-040-cpu.jsonl)

[Linux test results](vault/docs/EXPERIENCE.md#local-verification-record) · [Apple silicon checks](vault/macos/VERIFICATION.md)

## Help shape the preview

We welcome [suggestions, bug reports and usability feedback](https://github.com/LotorSec/Prokyon-Vault/issues), especially from people trying their first restore, building on different Linux hardware or moving a test vault between Linux and macOS. Use invented examples and leave private information out of public issues.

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
git clone https://github.com/LotorSec/Prokyon-Vault.git
cd Prokyon-Vault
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

[Download the interactive dashboard](https://raw.githubusercontent.com/LotorSec/Prokyon-Vault/main/performance/ProkyonFHE-Results.html) · [Raw data and build instructions](performance/README.md) · [Earlier CPU, A100, H200 and B300 results](docs/VERIFICATION.md)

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

> LotorSec (2026). *ProkyonFHE* (v0.1.0-alpha.2) [Computer software]. https://github.com/LotorSec/Prokyon-Vault/tree/v0.1.0-alpha.2

Please also credit the [upstream libraries and papers](THIRD_PARTY.md#research-references) used in your work. In particular, cite [Choi, Kim and Ahn’s Cheddar paper](https://doi.org/10.1145/3760250.3762223) when using the refresh implementation or its parameters.

**Development and validation.** LotorSec directed the project and set the performance goals. OpenAI ChatGPT and Codex assisted with implementation, testing, analysis and documentation. The [December 26 CPU reruns](docs/replication/README.md) used fresh builds. The GPU checks in that review recomputed archived measurements. No external laboratory or upstream project has certified these results.

## License and contributions

ProkyonFHE builds on [Microsoft SEAL](https://github.com/microsoft/SEAL), [Intel HEXL](https://github.com/intel/hexl) and [Cheddar](https://github.com/scale-snu/cheddar-fhe).

[MIT license](LICENSE) · [Upstream credits](THIRD_PARTY.md) · [Contributing](CONTRIBUTING.md)
