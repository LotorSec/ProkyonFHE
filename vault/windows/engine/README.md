# Windows vault engine

The Go package `prokyon.local/windows/engine` operates on the existing
`.prokyon-vault` directory under a selected parent. It requires no mount,
WSL, FUSE driver, or external helper at runtime.

- `Create(parent, password)` creates an AES-256-GCM vault. New passphrases
  require at least 15 characters. All passphrases are limited to 255 UTF-8
  bytes and must be nonblank and free of newlines and NUL bytes.
- `Open(parent, password)` returns a `*Vault` and holds an exclusive session lock. Call
  `Close()` to release the lock and cipher references. Operations serialize
  on that object. Closing waits for the current operation to finish.
- Use `nil` for the root and append one folder name per level. For browsing,
  `ListWithSkipped(dir)` returns decrypted entries (folders first), a count of
  unsupported items and an error. Show the count so users know the folder
  contains other items. For folder exports, `List(dir)` returns no entries and
  `ErrSkipped` if any item would be omitted.
- `ValidName(name)` checks an existing path component. `ValidNewName(name)`
  checks the stricter rules for a new import or folder. `Mkdir(dir, name)`
  creates a new folder.
- Before copying, `CheckImportSource(path)` opens a local source and checks
  its path, name and file type. `CheckNewItem(dir, name)` checks a proposed
  name against the folder's listing limit and case-insensitive collisions.
  These read-only checks do not reserve the destination.
- `Import(dir, source)` copies a regular local file under its base name.
  `Export(dir, name, destination)` takes a full local destination filename.
  Both keep the source and refuse to replace any existing destination.

## Disk format and limits

The format follows gocryptfs v2.7.0 as pinned by the macOS engine. The
upstream packages rely on Unix system calls and FUSE. This package adapts
the framing and uses Go's AES-GCM, HKDF-SHA256, SHA-256 and random source,
golang.org/x/crypto for scrypt and XChaCha20-Poly1305, and github.com/rfjakob/eme
for filename encryption. See [third-party notices](THIRD_PARTY.txt).

Creation uses scrypt N=131072, r=8, p=1, a random 32-byte salt and a random
32-byte master key. Opening also accepts N=65536. The version 2 profile
requires HKDF, DirIV and EMENames. The engine reads and writes AES-GCM
with 16-byte nonces or XChaCha20-Poly1305 with 24-byte nonces according to
the existing config. XChaCha requires Raw64 and LongNames. AES also accepts
the older padded name encoding and vaults without LongNames. FIDO2, custom
long-name limits, AES-SIV and plaintext names are unsupported.

New entries must have a visible Windows-safe name of at most 175 UTF-8
bytes, matching the macOS creation limit. Existing encrypted long names
up to 255 bytes can be listed, traversed and exported using their validated
sidecars. Maximum depth is 64 folders. Listing reads up to 20,000 backing
entries, including metadata.

Browsing skips entries with Windows-incompatible or reserved names, symbolic
links, reparse points, multiply linked files and unsupported special files.
Each skipped item counts once. The engine checks encrypted name framing,
round-trip encoding and long-name sidecars before applying Windows name
rules. Malformed names, impossible file sizes, I/O failures and changes to
the open vault or directory abort the listing without partial results.
Listing does not authenticate file contents. Export checks each block.

## File handling

Use a private local folder and the original spelling of absolute paths.
Windows traverses one component at a time using parent handles and refuses
reparse points, aliases, device paths, network drives, alternate data streams
and multiply linked files. New objects request a protected access list for
the current user and SYSTEM. Use a filesystem that enforces Windows ACLs
and locking. Existing directory permissions remain unchanged. A selected
drive root returns `ErrDriveRoot`. Choose a folder below it. A detected
symbolic link, junction or cloud reparse point in the selected path returns
`ErrReparse`. Use a local path without these components.

The engine syncs each staged file, rereads it and compares all plaintext
bytes against a fresh authenticated pass over the ciphertext. It rechecks
the selected source and vault and publishes by an exclusive same-directory
rename. Windows holds staging files without sharing and renames by handle.
Linux uses `renameat2(RENAME_NOREPLACE)` in the test build. An interrupted
operation can leave a private `.prokyon-stage-*` item. An export stage may
contain plaintext. Windows has no portable directory sync here, so a sudden
loss of power may lose the latest rename.

As in gocryptfs, the block tags cover the file ID, block index and block
contents. The format does not authenticate the complete file length or
directory tree. Whole-block truncation, rollback and replacement with an
empty file can go undetected. The engine refuses all-zero sparse ciphertext
holes because those blocks carry no tag. Keep independent backups. Closing
drops expanded cipher references, but Go cannot ensure erasure of all key
or passphrase copies.

## Verification

Use Go 1.27.5 from this module directory. Linux tests generate disposable
fixtures, build the unmodified macOS helper and compile an independent
XChaCha fixture tool against its pinned upstream module. Both directions
are checked byte for byte. The short suite omits the two helper builds.

```sh
go mod verify
CGO_ENABLED=0 go test -mod=readonly -count=1 ./...
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go build -mod=readonly ./...
CGO_ENABLED=0 GOOS=windows GOARCH=amd64 go test -mod=readonly -c -o /tmp/engine.test.exe .
```

Run `go test -count=1 ./...` on Windows to exercise native handles, locking,
publication and staging access. The Windows symlink test skips if the user
cannot create a symbolic link. Cross-compiling alone does not run those tests.
