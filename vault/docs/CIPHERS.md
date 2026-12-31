# Choosing a vault cipher

**Keep AES-256-GCM for compatibility with earlier Prokyon releases.** On Linux you can also choose **XChaCha20-Poly1305** when creating a new vault. [Upstream gocryptfs](https://github.com/rfjakob/gocryptfs/blob/master/Documentation/MANPAGE.md#-xchacha) offers this option for machines without hardware AES acceleration. Actual speed depends on the computer and workload. Neither choice limits which programs can read a mounted vault.

| File contents | Linux creation | Random nonce per encrypted block | Required content flag in `gocryptfs.conf` |
|---|---|---|---|
| AES-256-GCM | Default | 128 bits | `GCMIV128` |
| XChaCha20-Poly1305 | Optional | [192 bits](https://doc.libsodium.org/secret-key_cryptography/aead/chacha20-poly1305/xchacha20-poly1305_construction) | `XChaCha20Poly1305` |

The selection applies only to file contents in the outer vault. Both profiles use [gocryptfs forward mode](https://nuetzlich.net/gocryptfs/forward_mode_crypto/), a random master key wrapped with AES-256-GCM, HKDF, encrypted names and per-directory IVs. New vaults use scrypt with `N = 131072`, `r = 8`, `p = 1`. Previously supported vaults with `N = 65536` remain readable. [Individual file locks](ENCRYPTION.md) and [Ninefold backups](RECOVERY-CARD.md) keep their own formats and credentials.

## Existing vaults and recovery

- [Linux creation](../src/storage.cpp) checks the requested profile before publishing the new vault. If the engine cannot create that profile, creation stops. The app never retries with a different cipher.
- Opening reads the stored profile. The [shared Go helper](../macos/engine/vault.go) supports reading and writing both profiles. New vaults created on Mac still use AES-256-GCM. Earlier Prokyon readers may reject XChaCha20-Poly1305, including older recovery tools.
- Never edit the cipher flag. Changing the configuration cannot re-encrypt the files. To change profiles, create a separate vault, copy the documents through a supported reader and verify the new copy and its recovery before retiring the original. Keep every separate file key.
- Standard and Ninefold restores preserve the encrypted vault. Restore into a new private folder, unlock with the original vault passphrase and verify a document. An inner archive still requires its own credentials.

## Compatibility checks

Run the [Linux build](BUILD.md) and then run `ctest --test-dir build/cpu --output-on-failure -R '^(storage_tests|recovery_cli_tests|vaultcatalog_tests)$'` from `vault`. The tests create disposable vaults, check the default and optional profiles, reopen legacy AES storage and compare recovered file bytes after standard and five-piece Ninefold restores.

The [helper tests](../macos/README.md#engine-verification) include bidirectional Linux FUSE transfers for both ciphers. Running the shared helper on Linux and cross-compiling for Apple silicon leave native macOS behavior unverified. For a two-device check, repeat the [cross-device drill](../macos/tests/cross_device.py) with a new fixture folder and `--xchacha` on the Linux `prepare` command.
