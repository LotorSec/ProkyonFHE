# Prokyon for Apple silicon

[Local verification record](VERIFICATION.md)

This is a local macOS preview of the Prokyon vault workspace. Use a disposable folder first. Keep a separate verified backup before opening a vault from another device. There is no automatic sync between devices.

## The workspace in build 40

- **Edit** opens a small UTF-8 text or Markdown note inside the vault. Save checks the revision and replaces the encrypted note on success. Keep separate backups for older contents. Linux saves a new revision as a separate file.
- **Auto-protect** monitors new files until lock. Choose a dedicated source and a vault destination. Allow the first scan to finish. The app skips empty files and incomplete downloads, waits at least six quiet seconds and leaves the readable originals in place. Review later changes manually. Use up to 500 items and 2,000 tracked names per session.
- **⇧⌘L** requests panic lock while Prokyon has focus, stops watching and clears unsaved work. Wait for the locked state.
- The app displays **Prokyon**. The bundle retains its earlier name and identifier for upgrades.

**My vaults** keeps your vaults visible after locking or relaunching. Select a name to unlock it. The **•••** menu lets you pin, rename or remove the shortcut. Those actions leave the underlying folder and its contents alone. Lock the current vault before removing its shortcut. **⌘B** shows or hides the sidebar. **⌘,** opens settings.

### If you created a vault in build 38

Build 38 did not keep a vault list. On first launch, the update checks whether the last macOS folder picker location for this app points directly to a vault. If so, choose **Unlock** on the suggestion. Otherwise use **Find vaults** to check a location you choose, or **Open existing** if you already know the parent folder. A successful unlock adds the shortcut. There is no need to create another vault.

Find vaults checks directory metadata and the presence of the configuration and directory IV. Only an unlock verifies your passphrase. Discovery skips packages, hidden subfolders, links and other volumes. The search stops at 12 levels, 4,096 folders, 65,536 directory entries or 128 results. Try a more specific location if the search is incomplete.

### Create and organize

1. Choose **New vault** and pick a private folder you own. Give it a short name. Prokyon creates a hidden `.prokyon-vault` inside the chosen folder. **Existing files in the parent stay readable.** Use a unique passphrase of at least 15 Unicode scalar values and at most 255 UTF-8 bytes. There is no password reset.
2. Choose any folders you want, or leave everything unchecked to start empty. Type a custom name and use **+** to add more. The last typed name is included even without pressing **+**. Use **Open after creation** if you want to start working immediately. Otherwise the newly created vault appears selected and locked.
3. In the vault, **New folder** or **⇧⌘N** adds a folder at your current location. **New → Choose folders** adds suggested or custom folders at the vault root. Existing items stay in place. **New → New note** creates a text or Markdown file. Save drafts before locking.
4. Pick files under **This Mac** and open the destination in the vault. Use **Send & verify** to review and confirm the copy. Each pane has independent name filtering and name or size sorting. Filtered-out items drop out of the selection.
5. Lock with **⌘L**. To verify your setup, unlock again and export a test copy to an empty folder. Compare it to the original. Select another vault in the sidebar to switch. If one is open, confirm the lock before continuing.

### What the Mac remembers

**Remember name and location on this Mac** stores the vault label, parent path, shortcut ID, pin and selection in local account preferences. These records are outside the vault. A locked workspace can display shortcut details. Turn off the checkbox for a session-only shortcut. **Settings** sets the default for new shortcuts. macOS can maintain its own folder picker history. Activity shows up to 25 actions in memory without filenames or paths. The library contains no passphrases, vault listings or drafts.

**Sending makes a copy.** It leaves the original in place. Exporting makes a readable file outside the vault. Locking does not affect either outside copy. A failed batch can leave earlier successful files at the destination. Verify before retrying.

## Moving a vault between Linux and macOS

Lock the vault on the source device first. Preserve the **entire** hidden `.prokyon-vault` directory, its full tree, exact names, configuration and every directory IV. Finder toggles hidden files with **⌘⇧.**. Use a private local destination that preserves the names and permissions. Choose the folder **containing** the hidden directory in Prokyon. Do not merge backing directories, synchronize a live vault, or edit the same copy from more than one device.

The two platforms share the stock forward-mode gocryptfs v2 format used by the Linux vault. This does not transfer Linux settings, drive enrollment, separate recovery keys or file-level passphrases. Only the outer vault layer opens here.

Linux now defaults to [post-quantum archives](../docs/PORTABLE.md) for individual files sent to a vault. A `.pqk` stays encrypted when the Mac opens the vault. Keep a compatible Linux build, the matching external key files and their passphrases for recovery. To work with an ordinary document on both platforms, choose **Vault only** when sending it from Linux. Anyone with access to the unlocked vault can read that document.

## Scope and limits

- Browsing and transfers run inside the app. No Finder mount, filesystem driver, privileged service or GPU is required. File content can be read outside the vault by explicitly exporting it.
- This build does not implement Linux Shield, recipient sharing, the Linux drive manager, automatic backups, standalone file locking, post-quantum file profiles, Ninefold recovery, private computation or Mail.
- Use private local folders with ordinary ownership, permissions, file locking and exclusive rename support. The helper rejects symlinks in paths, multi-link files, special files, vault internals and group- or world-writable vault and export folders. Prefer a case-sensitive volume for cross-device transfers. A case-insensitive filesystem cannot hold two names differing only by case.
- Use visible names up to 175 UTF-8 bytes for new entries. New notes support `.txt` or `.md` up to 1 MiB. File imports stream in blocks. Folders with more than 20,000 backing entries or paths deeper than 64 vault folders exceed this preview's bounds. File copies preserve content, without copying resource forks, tags, ACLs or extended attributes.
- Lock discards unsaved drafts. The app requests lock after 1, 5, 10 or 15 minutes without app input (default 15 minutes) and on sleep or screen-lock notification. Use **⌘L** and wait for the locked state before stepping away. The in-memory retry delay applies only in this session.
- The signing identity is local and ad hoc. This is a development build without Apple notarization or independent security validation.

## How it works

The SwiftUI/AppKit workspace starts the bundled helper for creation or unlocking. Requests and replies use private standard streams. The initialization helper exits locked. When you request initial folders or an immediate unlock, the app starts a separate authenticated session. It ends that session after setup unless you chose to keep the vault open. An open session belongs to one helper process. The helper does not listen on a socket. Avoid logging its input or output.

The helper imports pinned gocryptfs v2.7.0 code for configuration, key unwrapping, encrypted names and authenticated blocks. It uses the upstream file API on local descriptors without mounting a filesystem. The private Go module path allows access to the pinned internal packages. Treat each upstream update as an integration change and rerun the interoperability drills. The module is maintained by LotorSec.

New Mac vaults use AES-256-GCM and scrypt with N = 131072, r = 8, p = 1. The helper reads and writes both [Linux content profiles](../docs/CIPHERS.md), AES-256-GCM and XChaCha20-Poly1305. Reading also accepts N = 65536. The helper checks the profile, scrypt parameters, HKDF, encrypted filenames and directory IVs before key derivation. Older builds may reject XChaCha20-Poly1305.

Imported files are read back through the upstream decryption code and compared with the source. Exports check the authenticated stream against a reread of the staged copy. Publication uses exclusive rename. Normal failures remove the staged file. If the process or machine stops abruptly, a hidden `.prokyon-stage-*` file in the export destination can contain readable data. A failed folder creation can leave a private staging directory.

Protection has limits. An outside observer can see sizes, timestamps and the shape of the directory tree. This format does not establish that an entire directory is current or complete. A compromised unlocked account, OS caches, swap, backup tools and previous exports are outside the vault's protection. The app clears its workspace and ends the helper on lock. Swift and Go can retain memory copies until reclamation.

## Local build

Use an Apple silicon Mac with macOS 14 or later, the Apple command line developer tools and the Go version in [engine/go.mod](engine/go.mod). Use an empty output location. The first build retrieves pinned public Go dependencies. Run from the repository's `vault` directory.

```sh
out="$(mktemp -d)/build"
bash macos/build.sh "$out"
app="$out/Prokyon Personal.app"
codesign --verify --deep --strict "$app"
python3 macos/tests/smoke.py "$app/Contents/Helpers/prokyon-vault"
xcrun --sdk macosx swiftc -parse-as-library -swift-version 5 -target arm64-apple-macosx14.0 \
  macos/app/VaultTypes.swift macos/app/HelperSession.swift macos/app/SelectedFolder.swift \
  macos/app/Workspace.swift macos/app/VaultLibrary.swift macos/app/VaultFinder.swift \
  macos/tests/WorkspaceSmoke.swift -o "$out/WorkspaceSmoke"
"$out/WorkspaceSmoke" "$app/Contents/Helpers/prokyon-vault"
open "$app"
```

The app bundles its helper, icon, license and third-party notices. To keep the verified build, move the app to your own Applications folder. Keep the previous version if one is already installed.

### Engine verification

Run from `vault` on Linux or macOS. The final comparison requires Linux FUSE, fusermount3 and the installed Linux Prokyon engine. Exit 77 marks a skipped Linux comparison.

```sh
out="$(mktemp -d)"
(
  cd macos/engine
  export CGO_ENABLED=0 GOWORK=off
  go mod verify
  go vet -tags without_openssl ./...
  go test -mod=readonly -tags without_openssl -count=1 ./...
  go build -tags without_openssl -mod=readonly -buildvcs=false -trimpath -o "$out/prokyon-vault" .
)
python3 macos/tests/smoke.py "$out/prokyon-vault"
python3 macos/tests/interop.py "$out/prokyon-vault" "$HOME/.local/lib/prokyon-personal/gocryptfs" --large
```

For an actual two-device test, use [cross_device.py](tests/cross_device.py) in three steps. Run `prepare` with Linux gocryptfs and a new disposable folder, transfer only that folder including hidden files to the Mac, run `respond` with the installed Mac helper, then transfer the result back to a separate folder and run `verify` with Linux gocryptfs. The arguments each time are the mode, executable path and fixture folder. Repeat with a new folder and `--xchacha` on the `prepare` command to test the optional Linux profile. The fixture uses a public test passphrase. Never use it for real data.
