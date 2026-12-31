# Apple silicon installation record

## Prokyon 0.4.0, build 40, staging verification

The optimized arm64 build targeting macOS 14 passed in a temporary directory. All 31 files matched the supplied source archive with SHA-256 `5bdf03c0f2f7f39a9cb8e9977ed05821b0d0b157748337d38efaaa0a1af70605`. Go 1.27.5 module verification, vet and all five Go tests passed. The merged Swift workspace tests, Python helper smoke test and supplemental checks for labels and temporary files also passed. Strict ad hoc signature verification passed for the app and helper. This run left the installed application and real vaults untouched.

The follow-up build applied five updated Swift files unchanged. The update archive matched SHA-256 `1d8fad7e7ce2c5f4f36bd3532da0eede7a7d704539c5c8629320075f31cff0cd`. The optimized arm64 app and workspace tests compiled successfully. The full workspace test passed in 24.96 seconds. It checked both six-second quiet intervals, empty placeholders, partial downloads, completed downloads and changes to an original after copying. Separate tests verified the 500-item limit and the response to 501 items.

Go tests, the helper smoke test and strict ad hoc signature checks for the rebuilt app and helper passed. This run used disposable fixtures. It did not launch the graphical interface, install the app or access live vaults. Build 40 has no Apple notarization or independent security certification.

## Workspace update, build 39

Version 0.3.9 introduces the vault sidebar and selectable folders. The Swift model tests use an isolated preferences suite, disposable credentials and temporary vaults. No existing vault is needed for these checks.

| Check | Observed result |
|---|---|
| Library | Creating a vault immediately selected it while locked. A fresh workspace restored the name, location, pin and selection. A failed unlock did not add a shortcut. Removing a shortcut preserved the configuration bytes and the vault reopened. |
| Previous version | A test macOS folder bookmark led to an unlock suggestion without saving or opening the vault. Discovery found two temporary vaults and skipped a symbolic link and a folder with linked metadata. |
| Folders | Default setup added no folders. One suggestion plus one custom name produced exactly those two folders. Custom-only creation produced two folders and ended locked. Duplicate custom names were rejected. |
| Switching | Cancel left the open vault intact. Confirmation closed it, removed the listing and requested a password for the next vault. |
| Settings | The shortened one-minute idle deadline closed the session when the test clock advanced. The chosen interval persisted. Session-only shortcuts disappeared on relaunch. |
| Window | The isolated UI test passed at two window sizes. All six suggested folders could be toggled independently. |
| Packaging | The arm64 release compiled without diagnostics. The signature verified and the helper and Swift integration tests passed. The helper, icon and licenses matched build 38 byte for byte. |
| Installation | Build 38 was backed up while inactive. Build 39 launched with its main window visible and no unlock helper running. Accessibility access was unavailable to inspect the live sidebar or the previous-location suggestion. |

Reproduction commands are in the [Mac guide](README.md). The tests exercise app logic and file transfers. The folder hint is best effort on a real upgrade. No automated test can guarantee that an older picker bookmark exists or points to the correct folder.

## First Mac preview, build 38

Local preview 0.3.8, build 38. Tested December 30, 2026 on an Apple silicon Mac running macOS 26.6.2 with Apple Swift 6.3.3 in Swift 5 language mode, macOS SDK 26.5, Go 1.27.5 and gocryptfs 2.7.0. Deployment target 14.0. Only the actual host OS version was exercised. This is a functional test record. No independent security assessment or Apple notarization is implied.

## Results

| Check | Observed result |
|---|---|
| Apple silicon build | Swift app and helper were both native arm64 executables. Strict signature verification passed on the build and installed copy. |
| Launch | The installed app opened with the workspace locked and neither pane showing personal files. |
| Mac helper | Creation, wrong-password rejection, nested Unicode names, empty files, multiple blocks and a partial final block passed. Duplicate writes and damaged exports were refused. No staged copy remained following the damaged export test. |
| Swift workspace | The test exercised the real helper, creation, unlock, folder navigation, a 1 MiB note, import review, partial export, preservation of originals, cancellation, retry delay, lock and reopen. The inactivity deadline was advanced by the test. |
| Linux helper | Module verification and vet passed. Four Go test groups passed. Linux FUSE tested vaults initialized by each implementation. A 69,206,017-byte transfer and a note at the size limit matched on readback. An oversized note was rejected. |
| Two devices | Linux gocryptfs created a disposable vault. The Mac helper read the Linux message and added its own note. Linux gocryptfs then read both messages byte for byte. The Mac release helper matched the one used in the exchange. |

The first Swift workspace test used a temporary directory through the system's `/var` symlink and was refused. Resolving the **test directory** to its physical path fixed the fixture. Both production readers still reject paths containing symbolic links.

Physical sleep and screen-lock events, long-term daily use, network filesystems, power interruption, other macOS releases and Intel Macs remain untested. No personal vaults were opened or transferred. The two-device check tested a manual handoff of a locked fixture, without concurrent edits or synchronization.

## Hand-off checksums

These SHA-256 values identify the exact transport archives from this run. Fresh builds and fixtures will have different archive digests.

| Archive | SHA-256 |
|---|---|
| Engine, smoke test and packaging sent to Mac | `a0d7a75f65d2986fed3e0ac6cc7b46a87a3db9d3ba7eafdbd44ce094b638e46f` |
| Swift frontend and workspace test received from Mac | `421140679998a9ad7ee20638db9d4c119bf13514d8a2f82655fdaae7bdf96851` |
| Returned test vault | `5d641d810b9e7b705f22f600114dda10da88114f542bd3c0057640f07dba86d2` |

See [build and test instructions](README.md) for the repeatable checks.
