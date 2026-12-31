# Release history

## Prokyon Vault · 0.4.0 development preview

- **[Windows x64 preview](vault/windows/README.md)** adds a native outer-vault app and a per-user installer. The unsigned preview was cross-compiled on Linux. Native Windows testing is pending.
- **[Linux private view](vault/docs/PRIVATE-VIEW.md)** opens text notes without mounting the vault. Linux also adds a [cipher choice for new vaults](vault/docs/CIPHERS.md), generated passphrases, an experimental [spare security key](vault/docs/VERIFIED-USB.md) and a [document recovery check](vault/docs/RECOVERY-READINESS.md).
- **[Latest Linux changes](vault/docs/CHANGES.md)** include post-quantum file locks by default, optional USB touch for manual locks, one-time Shield approvals, emergency lockdown and encrypted sums of local JSON files. Keep the recovery key offline so you can still restore without the USB device.
- **Workspace** puts local files and an open vault side by side. Keep multiple vaults in the sidebar, choose starter folders, copy new files with Auto-protect and edit private notes.
- **Linux 0.4.0-preview.1** adds the Security center, file manager shortcuts, temporary access through Shield, encrypted recipient sharing, a Resilient protection preset and a [standalone recovery command](vault/docs/RECOVERY-CLI.md).
- **Apple silicon build 40** brings the workspace to macOS 14 and later. The Mac app reads the same vault format without mounting it in Finder. [Compare platform features](vault/docs/EXPERIENCE.md#choose-the-right-action) before moving a vault.
- **Verification** covers [Linux tests and CPU timings](vault/docs/EXPERIENCE.md#local-verification-record) and [native Mac staging checks](vault/macos/VERIFICATION.md). These are development sources. Keep independent backups and test with disposable files.

## Prokyon Vault · Personal 0.3.8 preview

The Linux desktop now lives in [vault/](vault/README.md). This source preview adds encrypted folders, file locks, signed versions, Ninefold recovery and an experimental post-quantum archive format. The portable build targets x86-64 CPUs and includes a local encrypted computation worker. The existing ProkyonFHE Python package and research benchmarks keep their own version history.

See [desktop changes and verification](vault/docs/CHANGES.md) and the [encryption walkthrough](vault/docs/ENCRYPTION.md).

## v0.1.0-alpha.2 · December 26, 2026

[Build and verification instructions](performance/README.md) · [Interactive results](performance/ProkyonFHE-Results.html)

- **A100** — Fused transforms and independent CUDA streams reduced the median for the two resident activation kernels from 10.550 to 4.410 ms. The sustained full-request median dropped from 59.854 to 34.951 ms with 16 CPU threads.
- **CPU** — Reusable packing buffers, vectorized parallel refills and grouped coefficient handling reduced verified BGV selection latency from 966.81 to 647.40 µs. The package includes a byte-for-byte comparison against stock SEAL on synthetic fixtures.
- **B300** — The new schedule reduced full-complex refresh latency from 6.2884 to 6.1695 ms on computed inputs and from 6.2887 to 6.1699 ms on direct inputs. The 5.895 ms target remains open.
- **Reproduction** — Added controls, build scripts, raw records, an offline dashboard and validation tests. A separate B300 profiler and one-pass component split have compiled offline and still need hardware testing.
- **CPU reruns** — [Two additional trials](docs/replication/README.md) reached 15.03 and 12.46 million verified selections per second. The optimized build won both latency and throughput in all 18 rounds. GPU evidence was checked offline.
- **Attribution** — Added software citation metadata, research references and a description of AI assistance.

The Python package is 0.1.0a2. The faster builds remain opt-in. No production security review has been completed.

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
