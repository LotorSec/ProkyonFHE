# Prokyon 0.4.0 preview

**Private files. Controlled access.** The left pane can still contain readable originals after you lock. Compare the two folders and make a separate backup before deciding what to do with an original.

[Desktop guide](../README.md) · [Build](BUILD.md) · [Mac](../macos/README.md) · [Windows](../windows/README.md) · [Encryption](ENCRYPTION.md) · [Packaging](PACKAGING.md)

![Security center in the Linux workspace](security-center.png)

## Choose the right action

The unsigned [Windows x64 preview](../windows/README.md) covers the outer vault only. Its app and installer were cross-compiled on Linux and await native Windows testing. Use Linux to unlock individual `.pqk` and `.age` files or test a signed backup.

| Task | Linux | Apple silicon preview |
|---|---|---|
| Keep a folder private | Send selected files as `.pqk` archives by default. Whole-folder imports and writes through the mount use only vault encryption. | Same outer vault format, no Finder mount |
| Choose the cipher for a new vault | [AES-256-GCM by default, XChaCha20-Poly1305 as an option](CIPHERS.md) | Creates AES-256-GCM vaults |
| Read an ordinary note without mounting | [Open in Prokyon](PRIVATE-VIEW.md) from the closed vault, for up to five minutes | Open the vault in the app |
| Protect from a file manager | Dolphin service menu or Thunar Send To opens a review. Choose the current folder or the vault for a file archive. | Use the workspace |
| Copy new files automatically | Auto-protect creates a verified `.pqk` per eligible file by default | Vault encryption for one open session |
| Create a note | **Save .pqk in vault** by default, or explicitly choose **Vault only** for a directly editable note | Vault encryption |
| Edit an ordinary note | [Save a revision](EDITOR.md) as a new file | Replace the note after a revision check |
| End temporary access | **Ctrl+Shift+L** for [emergency lockdown](TERMINAL.md#emergency-lockdown-on-linux) | **⇧⌘L** |
| Require USB hardware for the file key | [One touch-only key](PORTABLE.md#require-a-usb-security-key) or [two keys with built-in verification](VERIFIED-USB.md) for a single document | Unavailable |
| Approve an encrypted sum | [Compute preview → Private Compute](COMPUTE.md#total-a-local-json-file) | Unavailable |
| Give a local tool one file | [Shield](SHIELD.md) | Unavailable |
| Send an encrypted copy | [Recipient sharing](SHARING.md) | Unavailable |
| Lock a file separately | [Post-quantum](PORTABLE.md) by default, classic `.age` by choice, or [Resilient](RESILIENT.md) with a Ninefold backup | Opens the outer vault layer only |
| Check backups, drives and readable copies | **Security** or **Ctrl+Shift+S** | Use separate backups and check a restored test copy manually |
| Recover without the desktop | [prokyon-recover](RECOVERY-CLI.md) restores an encrypted vault | Transfer a complete restored vault |

Linux and macOS remember several vaults. One vault is active at a time. The lock shortcut works within the application. It discards unsaved edits, stops the watch and ends temporary grants. If an external document keeps the Linux mount open, close it and choose **Retry lock for 10 minutes**. Wait for a confirmed lock. Exports and copies already received remain outside Prokyon's control.

## Choose what to do with a locked file on Linux

In either Workspace pane, select a `.pqk` or passphrase-protected `.age` and choose **Unlock file…**. If the file is inside the vault, unlock the vault first. Each choice still requires the file credentials.

| Action | Result |
|---|---|
| **Read privately in Prokyon** | Displays [UTF-8 text](EDITOR.md) up to 1 MiB for five minutes. |
| **Open once in Shield…** | Offers up to 64 MiB to [Shield](SHIELD.md#use-a-locked-file-without-exporting-it) when available. You still approve a tool before it runs. |
| **Check recovery** | Verifies one streaming version 2 `.pqk` document up to 64 MiB with the independent recovery key and passphrase. Version 1 needs an ordinary restore. |
| **Export readable copy…** | [Saves a readable file](PORTABLE.md#restore) that stays accessible after locking. |

The first three actions save no readable document. **Export .pqk…** in the vault pane copies the encrypted archive unchanged. To view an ordinary vault note without a mount, close the vault and use [Open in Prokyon](PRIVATE-VIEW.md).

## Auto-protect

1. On Linux, unlock a vault. Open a dedicated local folder on the left and the destination folder on the right. Choose **Auto-protect** and check both paths.
2. Leave **Vault only, without post-quantum file locks** unchecked for the default. Choose **Start watching**, pick a private key folder outside the vault and the watched folder, and set [different file and recovery passphrases](PASSPHRASES.md). Confirm and wait for the initial listing to finish.
3. Put a new, nonempty test document in the inbox. For long downloads, finish writing elsewhere and move it in once ready. The original stays readable.
4. Check the verified count and any warnings. Each successful copy produces one `.pqk` in the vault and two encrypted `.pqkey` files in the key folder. Prokyon verifies each archive with both keys. Choose **Stop watching** or lock the vault to end the session.
5. Back up each pair of keys separately and move the recovery keys offline. Reopen the vault and [test a restore](PORTABLE.md#restore). The vault backup excludes the external keys.

**Keep the key folder available.** The session shares two passphrases across new files, with fresh keys for each file. The desktop keeps the session passphrases in locked RAM while watching, including during a temporary pause. Stopping or locking ends the session. Starting another watch requires entering passphrases again. If the post-quantum tools or locked memory are unavailable, the protected watch cannot start. It never switches protection modes automatically.

For a vault-only watch, explicitly check **Vault only, without post-quantum file locks** before starting. Ordinary documents copied this way become readable when the vault is open. The [Mac preview](../macos/README.md#the-workspace-in-build-40) also uses vault encryption alone.

Navigating elsewhere keeps the original folders selected for the watch. It skips existing names, subfolders, hidden entries, links, recognized key files, temporary suffixes, zero-byte placeholders and downloads with a matching `.part` or `.crdownload` file. The post-quantum watch also skips `.age` and `.pqk` files. It polls about every two seconds and waits at least six seconds without an observed change. A stalled writer can still look finished. When a copy fails and the source changes, Linux waits for the new version to settle. Changes observed after a successful copy require manual review. Existing destinations are never replaced.

Use up to 500 items and 2,000 tracked names per session. On Linux choose a source you own, outside the vault and separate from your home root. Copying pauses for dialogs and pending reviews. Locking clears the list of issues and ends the watch. A verification count describes a past read-back. Future edits need another check.

## What to check before relying on it

- **Tools.** Shield grants one compatible process a readable snapshot of up to 64 MiB for 30 seconds, two minutes or five minutes. It requires kernel support, Bubblewrap and libseccomp. Processes already running under your account, online assistants and applications opened normally have no Shield policy applied to them. An isolated tool can display its input.
- **Recovery.** [Test recovery](RECOVERY-READINESS.md) tracks the signed backup restore, unlock of the restored vault and verification of one document separately. Keep that copy unchanged through the test. Five valid Ninefold pieces still require the signed record and independent recovery file. Keeping every piece on one disk leaves a common point of failure. Keep offline versions beyond the reach of a compromised account.
- **Status.** Pairing recognizes a drive. It does not encrypt a disk. Dashboard counts apply to two listed folders and exclude hidden and nested files. A recent restore test belongs to this session and version.
- **Trust.** Professional security review, a trusted release signing identity, Apple notarization, full feature parity and native Windows testing remain outstanding. The preview makes no guarantee against physical loss of all copies or an attacker controlling an unlocked account.

## Reproduce the checks

Follow [the build guide](BUILD.md). Use a test profile with FUSE available. The optional computation checks need a working PQ build and its CPU workers.

```bash
export QT_QUICK_BACKEND=software QSG_RHI_BACKEND=software QT_QPA_PLATFORM=offscreen
export LIBGL_ALWAYS_SOFTWARE=1 CUDA_VISIBLE_DEVICES=''
PROKYON_TEST_UNIFIED_BRIDGE=1 ctest --test-dir build/cpu -j3 --output-on-failure
python3 -IB pq/linux/test_install.py
(cd filelock && go mod verify && go test -count=1 ./... && go vet ./...)
```

The tests exercise real encrypted folders in temporary homes. They cover a busy lock and retry, interrupted copies, a file that changes during copying, empty placeholders, cold and warm review requests, editing, offline sharing and isolation. A separate watch test starts gocryptfs with an **eight-second test timeout**. The desktop still requests 15 minutes. It checks whether a watch pointing at a subfolder allows the real filesystem to unmount while idle. It does not measure the full production timeout.

See [the Mac guide](../macos/README.md#local-build) for native checks and [the interoperability drill](../macos/tests/interop.py) for cross-reading the same vault format. The shared helper passed a Linux interoperability run including a 66 MiB + 1 byte file. Check removable hardware, menu placement and translated layouts on your desktop.

## CPU measurements

The [preview run](../bench/preview-040-cpu.jsonl) used an AMD Ryzen CPU, 20 available logical CPUs, temporary files on tmpfs and the CPU build. The median of seven trials after one warmup was 42.7 ms to import and verify 16 MiB with vault encryption alone and 158.5 ms to restore its Ninefold snapshot. The recovery check separately unlocked the restored vault and compared the bytes. A 4,096-choice exact selection took 27.3 ms including process setup and verification. The short run overlapped some automated tests. It establishes observed timings only. It cannot establish a speedup or characterize external drives, GPU performance or tail latencies.

Follow [the measurement instructions](TIMINGS.md#reproduce-locally). For a different CPU build directory pass `--build-dir PATH` to the runner. It reads the exact file helper path from CMake. To see all stages run `python3 -B bench/summary.py bench/preview-040-cpu.jsonl`.

## Local verification record

### Private view, recovery and Windows preview

On December 31, 2026, all 41 Linux desktop test suites passed with software rendering. The Python run passed 600 tests and 40 subtests. The file list and workspace tests emitted two intermittent Qt warnings during teardown and resizing. Both passed again without warnings when run individually. The packaged app passed a clean installation, upgrade, repeat installation and rollback in temporary profiles.

The [Windows engine](../windows/engine/README.md) exchanged test files in both directions with a real Linux vault mount using AES-256-GCM and XChaCha20-Poly1305. This test used Linux filesystem calls. The Windows x64 installer passed checks for its contents, per-user scope, Start Menu shortcut and removal rules. [Native Windows checks](../windows/README.md#windows-acceptance-checks-still-pending) and tests with [physical USB keys](VERIFIED-USB.md) remain open.

### Linux access controls and recovery

These results predate the new [cipher choice](CIPHERS.md), private view, verified USB pair and three-step recovery check.

On December 31, 2026, all 40 configured desktop test suites passed on Linux x86-64 using software rendering. The Python run passed 588 tests and 40 subtests. One Qt file sorting test reported an item still being created during teardown. The packaged desktop passed the local JSON sum and file credential checks. The installed CPU self-check passed, and five pieces restored a 1 MiB test file byte for byte.

The [USB tests](../pq/tests/test_touch.py) used a software authenticator. Compatibility with physical USB keys remains unverified. This run did not test CUDA or macOS.

### Earlier workspace preview

Linux x86-64, December 31, 2026. This record predates the change to post-quantum defaults. Qt 6.12.1 rendered in software. CUDA, native-only CPU optimizations and SSH integration tests were disabled. All test data came from disposable fixtures.

- All 39 configured CTest suites passed. The final log contained no Qt test skips or QML warnings. The CPU bridge exercised sum, count, weighted sum and average.
- The file helper passed Go module verification, tests and vet. A separate rebuild gave the same helper digest. The Mac helper passed its Go tests, vet, protocol smoke test and bidirectional Linux FUSE interchange.
- The installer passed 33 Python tests. The preview package passed a clean install with 278 entries, upgrade from the previous local workspace, repeat installation, dry runs and rollback. The installed CPU diagnostic passed. Packaging twice from the same inputs gave identical archive bytes. This checks packaging determinism only.
- A disposable signing key verified the test archive. Verification rejected a truncated copy. The local preview is unsigned. No production key or publisher identity was used.
- English, Arabic and Danish catalogs had 1,091 matching keys in this run. Security center rendered in all three languages. The entire application has not had independent linguistic or accessibility review.
- Claude reviewed integration code. Follow-up changes covered partial downloads, interrupted saves, idle lock, recovery navigation, file-manager requests and lock retry. This was an engineering review. No professional audit or security certification is implied.
- The Linux desktop upgrade from 0.3.8+workspace.1 updated 12 entries and verified all 278. The launcher and installed CPU self-check passed. Direct Thunar and Dolphin menu interaction and a physical removable-drive restore remain unverified.
- The [Apple silicon staging build](../macos/VERIFICATION.md) passed its native checks, including the updated watcher, download handling, changed-file detection and the 500-item limit. The tests did not install the Mac update or launch its graphical interface.
