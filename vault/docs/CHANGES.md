# Prokyon Vault desktop previews

## Unreleased Linux changes

- New vaults offer a [choice of ciphers](CIPHERS.md). AES-256-GCM stays the default. XChaCha20-Poly1305 requires a compatible reader. You can [generate passphrases](PASSPHRASES.md) for vaults, file locks, file recovery and receiving identities.
- [Open in Prokyon](PRIVATE-VIEW.md) reads ordinary vault notes for up to five minutes without mounting the vault.
- In Workspace, **Unlock file…** opens a sheet for a `.pqk` or passphrase-protected `.age`. Read text privately, [offer one file to Shield](SHIELD.md#use-a-locked-file-without-exporting-it) or choose **Export readable copy…** to save it outside the vault.
- [Test recovery](RECOVERY-READINESS.md) reports the signed restore, restored vault unlock and one document check separately. **Unlock file… → Check recovery** needs a streaming version 2 `.pqk` of up to 64 MiB of readable content, its independent recovery key and recovery passphrase.
- Manual post-quantum locks can require [one touch-only USB key](PORTABLE.md#require-a-usb-security-key) or, for one file at a time, [verification on either of two enrolled keys](VERIFIED-USB.md). The independent recovery key works without a USB device. A cancelled touch after the passphrase check does not count as a new bad passphrase.
- [Shield](SHIELD.md) expires a pending selection and displayed results after 60 seconds each. Every run requires a fresh file and tool approval. It covers tools launched in Shield.
- **Ctrl+Shift+L** starts [emergency lockdown](TERMINAL.md#emergency-lockdown-on-linux). Terminal pairing, Shield and Compute end. Check the mount status and close anything keeping the vault busy. Resume from the desktop once closed.
- [Private Compute](COMPUTE.md#total-a-local-json-file) accepts a local JSON array for an encrypted sum on the CPU. The owner approves calculation and release separately. A request and its result expire together within five minutes.

- Selected files, Drive imports, new documents and Auto-protect default to a [post-quantum archive](PORTABLE.md). Existing originals stay in place. Each archive needs its own key files outside the vault. Keep an offline backup.
- [Terminal](TERMINAL.md) users should check their scripts. `copy`, `copy-folder` and `lock-file` request desktop review. Use `copy --vault-only` or `copy-folder --vault-only` for an immediate vault-only import. Use `lock-file --age` for a classic file lock.
- The [Linux build](BUILD.md) now includes the post-quantum runtime by default. An explicit `--without-pq` build can still open the outer vault and use classic actions.
- Existing files, direct writes to the unlocked mount and recursive folder imports retain their current protection. Use Linux to open inner `.pqk` archives.

## 0.4.0 preview

The [workspace](../README.md) keeps your vaults in a sidebar and shows local and protected files side by side. The [platform guide](EXPERIENCE.md) explains which features are available in each build and what stays readable when you lock.

| Platform | Changes | Verification |
|---|---|---|
| [Linux 0.4.0-preview.1](BUILD.md) | Auto-protect, private notes, Security center, Shield, encrypted sharing, file manager shortcuts, Resilient protection and a recovery CLI | [Desktop, installer and interoperability checks](EXPERIENCE.md#local-verification-record) · [CPU measurements](TIMINGS.md) |
| [Apple silicon build 40](../macos/README.md) | Native workspace, vault library, individual starter folders, private notes and Auto-protect | [Native staging, helper and workspace checks](../macos/VERIFICATION.md) |
| [Windows x64](../windows/README.md) | Outer vault only, with file and folder import and export | Unsigned app and installer cross-compiled on Linux. Native Windows testing is pending. |

Use test files and keep separate backups. All three builds are development previews. Professional security review, Apple notarization and physical removable-drive restore testing remain open.

## Prokyon Personal 0.3.8

**Linux desktop development preview** · [Build and reproduce](BUILD.md) · [How the layers work](ENCRYPTION.md) · [CPU timings](TIMINGS.md)

This is the first desktop source preview in the ProkyonFHE repository. The [desktop guide](../README.md) covers encrypted folders, separate file locks, signed snapshots, Ninefold recovery and the optional post-quantum file format.

### What changed

- **Backup signing.** The [recovery store](../src/recoverystore.cpp) now reads and generates its Ed25519 signing secret directly in a [noncopyable buffer](../src/secretbuffer.h). The buffer requests memory locking and exclusion from dumps, then wipes the mapping before release. Locking is best effort. A malformed signing key stops signing and stays in place for inspection.
- **Settings.** [Appearance and Compute settings](../src/privatepreferences.cpp) reject group- or world-writable preference files and directories, linked files and unsafe configuration roots. When access returns, [appearance settings](../src/theme.cpp) retry only the changes you made. Other saved preferences survive a failed read.
- **Launcher.** The [desktop entry](../cmake/desktop.cmake.in) points to the quoted executable in the final installation directory. The [staging tests](../tests/launcher_install.py) exercise spaces, Unicode, user and system permissions, and refusal of unsupported path characters.
- **CPU compatibility.** The default [build](../bin/build) uses generic x86-64 compiler settings, Go’s `GOAMD64=v1` and stock Microsoft SEAL. The encrypted [selector tests](../tests/selection.py) check results with only one or two logical CPUs available and with Ninefold both enabled and disabled.
- **Build recovery.** The build prepares SEAL in a temporary directory, preserves an incomplete cache from an earlier run and moves the new dependency tree into place after a successful build. A clean build with an intentionally incomplete cache preserved the old contents and passed the desktop suite.

### What passed

The test machine ran Arch Linux on an AMD Ryzen CPU. The builds used GCC 16.2.1, Qt 6.12.1, Go 1.27.5, Python 3.14.10, OpenSSL 4.1.1, libsodium 1.0.22 and SEAL 4.1.2. Tests used disposable data and CPU execution.

| Check | Observed result |
|---|---|
| Clean source checkout, default build | 33 of 33 CTest suites passed. Six post-quantum file cases and four approval bridge cases skipped inside Qt suites because those features were disabled. |
| CPU build with `--with-pq` | 33 of 33 CTest suites passed with no Qt cases skipped. |
| Command-line self-check | Both builds reported a ready vault engine, known mount state and a successful encrypted arithmetic check. |
| [Python archive, broker, computation and installer tests](BUILD.md#reproduce-the-python-checks) | 561 tests and 36 subtests passed, including replay of 134 selected positive [NIST ACVP cases](../pq/tests/test_vectors.py). |
| [Vault backup](../tests/ninearchive_tests.cpp) and [in-memory selection recovery](../tests/ninefold_recovery.cpp) | Each recovered all 126 five-piece combinations and refused all 126 four-piece combinations. |

The first clean run exposed a test setup error. The test placed a vault and its backup on the same mount. The [corrected fixture](../tests/recovery_tests.cpp) uses two mounts and stores the private recovery file away from the backup. The application still refuses the original arrangement.

GCC reported a possible uninitialized value in a SEAL header. Python warned about a `return` in a `finally` block in zfec. Both warnings remain open.

**Limits.** These results cover functional checks on one machine. They do not establish real device-loss recovery, independent security assurance or FIPS validation. Intel hardware, GPU execution and live SSH jobs were outside this run. Before relying on any backup, [practice restoring it](RECOVERY-CARD.md) with a separate copy of your credentials.
