# Build Prokyon Vault on Linux

[Desktop guide](../README.md) · [Verification results](EXPERIENCE.md#local-verification-record) · [Encryption and recovery](ENCRYPTION.md)

**Prokyon 0.4.0-preview.1 is a development build.** Build as your ordinary desktop user in a fresh checkout. Start with a disposable account and sample documents. A second checkout under the same login can still see your existing application settings and vaults.

## Which computers can run it?

The default build targets **Intel and AMD x86-64 CPUs**. It runs the vault and encrypted calculations on the CPU. A dedicated GPU, CUDA, Intel HEXL and AVX-512 are unnecessary. A computer with Radeon, Intel or NVIDIA graphics can use this same build. Only the AMD Ryzen system in the [test record](EXPERIENCE.md#local-verification-record) has been verified here. This preview has no Radeon or Intel GPU compute backend.

Separate previews support [Apple silicon](../macos/README.md) and [Windows x64](../windows/README.md#build-from-the-repository) for the outer vault. The unsigned Windows app and installer were cross-compiled on Linux. Native Windows testing is pending.

## Prerequisites

Use your distribution’s development packages and a recent Linux desktop session. The reference environment is Arch Linux.

- **Desktop** — Qt 6 development files for Core, Gui, Network, DBus, Concurrent, Qml, Quick, QuickControls2, Test and QuickTest. Include QML runtime modules for Quick Controls Material, Templates, Layouts and Shapes, the SVG image plugin and your desktop’s Qt platform plugin. Qt 6.12.1 was tested.
- **Build tools** — Bash, Git or a source ZIP, curl, tar, gzip, GNU coreutils, CMake 3.21 or newer, Ninja, pkg-config, GCC with C++17 support, Python 3 and Go 1.27.5 or newer on `PATH`. Install the development files for OpenSSL 3 or newer, libsodium, libzip 1.6 or newer and Zstandard.
- **Post-quantum files (default)** — Install `uv`, CPython 3.14 with Zstandard support and an `/usr/bin/openssl` that lists `SLH-DSA-SHA2-256s` under `list -signature-algorithms`. The reference system used OpenSSL 4.1.1. Only the [base build](#add-post-quantum-files) skips these requirements.
- **Optional USB protection** — The PQ requirements include Yubico’s `fido2` 2.3.0 package. A [touch-only lock](PORTABLE.md#require-a-usb-security-key) needs a compatible FIDO2 device accessible to your Linux user. [Verified USB protection](VERIFIED-USB.md) needs two compatible devices with built-in user verification for enrollment. Standard archives and offline recovery need no USB device.
- **Vault** — gocryptfs (tested with 2.7), FUSE 3 with `/usr/bin/fusermount3` and user access to `/dev/fuse`. The app needs a private, absolute `XDG_RUNTIME_DIR`, a D-Bus session and a working file chooser portal. Use a local filesystem with Unix permissions. Linux must support `openat2`. Individual file locks outside the vault require a destination with unnamed temporary file support.
- **[Shield](SHIELD.md)** — install libseccomp development files (2.5 or later) before configuring CMake and Bubblewrap at `/usr/bin/bwrap`. The kernel must allow unprivileged user namespaces. Missing support disables the tool launch. Check the Shield test output for skips.
- **Tests** — `dbus-run-session`, a writable temporary directory and a second writable mount for the recovery fixture. If the checkout and `/tmp` share a mount, the fixture uses `/dev/shm`. Install `desktop-file-validate` and make Python 3.14 available to CMake to include both installer suites.

## Build, check and open

From a directory where you keep source code, run these commands. If you [downloaded the ZIP](https://github.com/LotorSec/Prokyon-Vault/archive/refs/heads/main.zip), extract it, enter its `vault` directory and start with `bash bin/build`.

```bash
git clone --depth 1 https://github.com/LotorSec/Prokyon-Vault.git
cd Prokyon-Vault/vault
bash bin/build
bash bin/test
build/cpu/prokyon open
```

The [build script](../bin/build) downloads [SHA-256-pinned Microsoft SEAL 4.1.2](../compute/deps.sh) and verifies the Go modules for [classic file locks](../filelock/go.mod) and [private view](../macos/engine/go.mod). Both the default and base builds compile `build/private-view` with `CGO_ENABLED=0` and the `without_openssl` tag. [Open in Prokyon](PRIVATE-VIEW.md) reads ordinary notes without a mount. The desktop still needs its normal FUSE prerequisites. It also installs [hash-pinned dependencies](../pq/requirements.lock) into `pq/.venv` and builds the encrypted count and sum helper. Keep the checkout and virtual environment in place. The source build embeds their paths.

If you configure a source build before building `pq/fhe/build/count`, the optional local file total stays unavailable. Rerun CMake after adding the helper to capture its digest. The packaged preview requires that helper.

The app uses a local gocryptfs executable. Creating an [XChaCha20-Poly1305 vault](CIPHERS.md) requires an engine with `-xchacha` support. To select a trusted copy outside `PATH`, set `ENGINE` to its absolute path before building. Rebuild after changing that executable so the app can verify its new digest. Use `JOBS=2 bash bin/build` to reduce build parallelism.

[Tests](../bin/test) use temporary settings, a private session bus, real FUSE mounts and offscreen rendering. Wait for CTest to pass and the final diagnostic to show `"ok":true`. Check `build/cpu/Testing/Temporary/LastTest.log` for skipped cases. If the desktop has rendering issues, try `QT_QUICK_BACKEND=software LIBGL_ALWAYS_SOFTWARE=1 build/cpu/prokyon open`.

### Local CPU exclusions

The default build inherits the caller’s CPU affinity. For installations that already exclude specific logical CPUs, pass `-DPROKYON_EXCLUDED_CPUS=3,10,15,22` to CMake, replacing the example numbers with the local exclusions. The desktop and CLI drop those CPUs from their inherited set before starting any helpers. The setting never changes system-wide affinity. Use an empty value to clear the option on a subsequent build. Run the build and tests under the same affinity constraints.

## Add post-quantum files

`bash bin/build` includes experimental [streaming archives](PORTABLE.md) and the owner approval preview by default. Existing scripts can keep using `bash bin/build --with-pq`. Both commands stop if a required dependency or helper fails.

For a base build, use `bash bin/build --without-pq`. It can still open `.age` files and supports [`lock-file --age`](TERMINAL.md#lock-a-single-file) and [`copy --vault-only`](TERMINAL.md#try-a-complete-workflow). It cannot create or open `.pqk` archives. The default `lock-file` and `copy` requests fail if post-quantum support is unavailable. Keep a tested PQ build available for any archives you already have.

To restore post-quantum support after a base build, install the [prerequisites](#prerequisites) and rebuild the same target from `vault/`.

```bash
bash bin/build
bash bin/test
build/cpu/prokyon open
```

### Reproduce the Python checks

After the PQ build, run the following from `vault/`. The optional [experiment dependencies](../pq/experiments/requirements.txt) enable all storage trials.

```bash
cd pq
uv pip install --python .venv/bin/python --require-hashes -r experiments/requirements.txt
.venv/bin/python -m pytest -q tests fhe/test_compute.py linux/test_install.py --ignore=tests/test_vectors.py
```

For the full run, stay in `vault/pq/`. The following one-time download reads the [six public NIST vector file names and digests](../pq/tools/vectors.py) from the pinned revision, verifies each file before saving it and preserves existing files. The test itself runs offline. OpenSSL must also support the test options used by the replay tool.

```bash
.venv/bin/python - <<'PY'
from hashlib import sha256
from urllib.request import urlopen
from tools.vectors import BASE, CACHE, PINS

CACHE.mkdir(mode=0o700, parents=True, exist_ok=True)
for name, expected in PINS.items():
    path = CACHE / f"{name}.json"
    if path.exists():
        data = path.read_bytes()
    else:
        with urlopen(f"{BASE}/{name}/internalProjection.json", timeout=120) as src:
            data = src.read()
    if sha256(data).hexdigest() != expected:
        raise SystemExit(f"Digest mismatch for {name}")
    if not path.exists():
        with path.open("xb") as dest:
            dest.write(data)
PY
.venv/bin/python -m pytest -q tests fhe/test_compute.py linux/test_install.py
```

## Inspect a staged installation

From `vault/`, install to a new, empty directory inside the build tree. This keeps the preview out of your active launcher and leaves installed copies alone. Close any running copy first so the diagnostic checks the staged app.

```bash
stage=$(mktemp -d "$PWD/build/stage.XXXXXXXX") &&
  cmake --install build/cpu --prefix "$stage" &&
  "$stage/bin/prokyon" check --json
```

The staged tree includes the desktop entry, Dolphin and Thunar actions, icons, helpers, `prokyon-recover` and notices. It still depends on system libraries and, when enabled, the source PQ runtime. For a first trial, use [the desktop walkthrough](../README.md#try-it-in-five-minutes-after-building).

The scripts under [pq/linux](../pq/linux/) test packaging and upgrades for a separate preassembled bundle. They expect a prepared runtime, inventory, manifest and offline guide. Those bundle inputs are outside this source preview. Use the source build above for post-quantum files. Maintainers with a trusted previous local bundle can [rehearse an upgrade and package a preview](PACKAGING.md).

## Licenses and attribution

Original Prokyon and Ninefold code is [MIT-licensed](../LICENSE) by LotorSec. The license credits the Omarchy app templates. See the [ProkyonFHE, gocryptfs, SEAL, HEXL and cpu_features notices](../licenses/), [age and Go dependency notices](../filelock/README.md#licenses) and [private view notices](../licenses/private-view.txt). Dependencies retain their own terms. The Prokyon artwork belongs to its owner.

After building, run `bin/private-view-notices | cmp - licenses/private-view.txt` from `vault/` to compare the shipped notices with your Go version and cached modules. The [generator](../bin/private-view-notices) runs offline.

The packed selector retains the [Ninefold Compute contributors’ notice](../licenses/selector-MIT.txt). The default Python runtime installs [zfec 1.6.0.0](https://pypi.org/project/zfec/1.6.0.0/) for erasure coding. Its distribution offers GPL v2 or later or TGPPL v1.0 or later. Review the terms in that distribution before bundling a runtime. This checkout contains the dependency pins and no bundled wheels.
