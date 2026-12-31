# Local Linux packaging

The source build works without a bundled runtime. This helper is for maintainers with a **trusted local 0.3.8 workspace bundle** including its assembled Python 3.14 companion and upgrade manifests. It runs the previous installer under a temporary home. Use only trusted inputs including the CMake build directory. An inventory detects unexpected changes but cannot establish the publisher of an archive.

Use a completed x86-64 Linux CPU build configured with `UNIFIED_PACKAGED=ON`, `PROKYON_NATIVE_CPU=OFF`, `PROKYON_CUDA=OFF` and the verified file helper. From the vault source directory run the following with a new output directory.

```bash
python3 -IB pq/linux/package_preview.py "$BUILD" "$TRUSTED_PREVIOUS_BUNDLE" "$NEW_OUTPUT"
```

The helper stages a fresh install tree, reuses the checked companion runtime, adds the file manager actions and standalone recovery utility, and checks the rendered per-user paths. It tests a fresh install, dry runs, upgrade, repeat install and rollback using disposable home directories. The resulting tarball is unsigned by default. It depends on system libraries and a compatible platform. Use the [source build](BUILD.md) for another machine.

## Signing and verification

A release maintainer can add `--signer "$SIGNING_FINGERPRINT"` to request an armored detached GnuPG signature. A signing error stops the command. Treat leftover archives as unsigned. Never use a test key for release.

For signed distributions, obtain the publisher's public key independently, verify its fingerprint and put only that authorized key in a dedicated keyring. Before extracting anything, run the following with absolute paths.

```bash
gpgv --keyring "$TRUSTED_KEYRING" "$ARCHIVE.asc" "$ARCHIVE"
```

Stop if verification fails or you cannot identify the signer. The development preview has **no published trust anchor**. A test signature only checks the packaging procedure.

## Inspect a trusted local build

Close any active copy before an upgrade. In the unpacked package directory, `python3 -IB install.py --dry-run` lists proposed changes. Installation writes to the current user's `~/.local`. Use `python3 -IB install.py` to apply the plan and `python3 -IB install.py --rollback --dry-run` to inspect the last rollback before using `python3 -IB install.py --rollback`. Rollback covers application files. Keep independent backups for documents, vault changes and credentials.
