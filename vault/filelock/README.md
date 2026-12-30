# Prokyon single-file helper

This Linux helper handles one explicitly confirmed file at a time. It uses the [age Go library v1.4.0](https://pkg.go.dev/filippo.io/age@v1.4.0) and standard binary, passphrase-protected age files. New files use the library's default scrypt work factor 18. Opening accepts only a single scrypt recipient with a factor of at most 18. Higher factors, ASCII armor and public-key recipients require another compatible age tool.

The [main desktop build](../docs/BUILD.md) includes this helper as `build/age-file`. The steps below build a standalone copy for development and interoperability checks.

## Local build

From the `vault/` directory, place a verified [Go 1.27.5](https://go.dev/dl/) Linux distribution under `build/age-tools/go`. The first run downloads the pinned modules. Keep the resulting binary outside the source directory.

```sh
set -eu
G="$PWD/build/age-tools"
export PATH="$G/go/bin:$PATH" GOTOOLCHAIN=local GOENV=off GOWORK=off CGO_ENABLED=0
export GOCACHE="$G/cache" GOMODCACHE="$G/modules" GOPATH="$G/gopath"
export XDG_CONFIG_HOME="$G/config" XDG_CACHE_HOME="$G/xdg-cache"
cd filelock
go version
go mod download
go mod verify
go vet -mod=readonly ./...
go test -mod=readonly -count=1 ./...
go build -trimpath -buildmode=pie -buildvcs=false -mod=readonly -ldflags="-s -w -buildid=" -o "$G/age-file" .
sha256sum "$G/age-file"
```

Pass the absolute binary path to CMake with `-DFILE_HELPER="$G/age-file"`. The tests use synthetic temporary files. Creating the higher-work-factor test file requires about 512 MiB of scrypt working memory. Use `go test -short` to omit that case on constrained systems.

## Compatibility check

From the `vault/` directory, supply both the helper and a trusted local upstream `age` CLI built from v1.4.0. The test uses anonymous Linux files and a private terminal. It generates a temporary passphrase and checks the full plaintext and both digest records in both directions. It never uses an existing document. The two programs use the same library, so this checks interoperability without providing independent cryptographic validation.

```sh
python3 -I -B tests/age_interop.py build/age-tools/age-file build/age-tools/age-reference
```

## Parent process contract

- Pass only `seal` or `open` on the command line. Send one nonblank UTF-8 passphrase on stdin with a final LF, then close the pipe. No embedded LF, CR or NUL. The limit is 255 bytes before LF. Sealing requires at least 15 Unicode scalar values. Never put a secret or filename in arguments or environment variables.
- Supply a readable regular file on fd 3 and a distinct, new, empty, private regular file on fd 4. The stage must be owned by the process user, opened read/write without append, mode 0600 or stricter, with at most one link. The helper seeks both descriptors to the start. The parent retains path and publication responsibilities.
- Sealing syncs the encrypted stage, reopens the stream by seeking, and decrypts it to compare every byte and both EOFs. Opening streams into the private stage and syncs after authenticated EOF. Partial plaintext can exist in staging on failure. Discard the stage on cancellation, abnormal exit or any verification error. Keep the original unchanged.
- Success returns status 0 and one ASCII line containing lowercase SHA-256 of the plaintext, a space, lowercase SHA-256 of the complete age file and LF. Validate the line and both digests using positional reads or rewound descriptors before publishing without replacement. Keep hashes private. They can identify content. Status 2 means invalid input or decryption failure. Status 1 means a descriptor, I/O or internal verification error.
- The Linux helper disables process dumps and reads back the setting before accepting any secret. It exits on failure. The helper clears its own byte buffers. Go strings, library buffers, OS caches and storage may retain data. There is no guarantee of memory erasure, swap exclusion or secure deletion.

## Licenses

The helper is covered by the project's [MIT license](../LICENSE). Distribute the following BSD license notices with binary copies.

- [age v1.4.0](LICENSE-age)
- [Go 1.27.5](LICENSE-go)
- [filippo.io/hpke v0.4.0](LICENSE-hpke)
- [golang.org/x/crypto v0.55.0](LICENSE-x-crypto)
- [golang.org/x/sys v0.47.0](LICENSE-x-sys)
