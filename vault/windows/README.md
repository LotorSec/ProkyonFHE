# Prokyon for Windows x64

This unsigned preview opens the **outer Prokyon vault** in a native desktop window. Start with disposable files and keep a verified backup. The app and installer are cross-compiled on Linux. Installation, removal and the desktop controls still need a Windows test.

## Install or remove

1. Use a standard account on Windows 10 or 11 x64. Obtain `Prokyon-Windows-x64-Setup.exe` from a trusted source. Check `Get-FileHash .\Prokyon-Windows-x64-Setup.exe -Algorithm SHA256` against a separately trusted digest. Windows may warn about the unsigned publisher.
2. Run setup, confirm installation and open **Prokyon** from Start. Setup verifies the embedded MSI in memory and on disk, then uses the system Windows Installer. That check detects corruption. It cannot establish who published the EXE. Installation needs no network, administrator account, filesystem driver or separate runtime.
3. To remove the preview, lock the vault, close Prokyon and use **Settings → Apps → Prokyon → Uninstall**. Remove an earlier preview before installing a new build.

Windows Installer registers this app for the current user. It installs `Prokyon.exe`, this guide, the license and third-party notices under `%LOCALAPPDATA%\Programs\Prokyon`. It also creates a Start Menu shortcut and a current-user installation marker. Setup refuses an existing app directory or shortcut. Uninstall removes the registered files, shortcut and marker, and removes the app directory only if empty. Keep vaults, keys and exports in separate folders. If an unrelated file remains in the install directory, move it somewhere safe before reinstalling.

## Try a vault

1. Choose **Create vault** and select a private local parent folder. Prokyon creates `.prokyon-vault` inside it and opens the new vault. Files already in the parent remain readable. Choose a unique passphrase of at least 15 characters and at most 255 UTF-8 bytes. Record it separately. There is no reset.
2. For **Open vault**, select the folder **containing** `.prokyon-vault`. Use the outer vault passphrase.
3. **New folder** creates a folder inside the vault. Open one with a double-click, Enter or **Open**. **Up** returns to its parent. Use **Refresh** to reload the list. If Windows cannot represent some entries, the app shows the number skipped. Export supported items individually or use Linux to inspect the complete folder. A folder export stops if any listing would skip an item.
4. **Import file** and **Import folder** make vault-encrypted copies and leave the readable originals in place. They add no separate file lock. **Export** writes the selected file or folder under its original name in a local destination you choose. Existing destinations are never merged or replaced.
5. **Lock** or **Ctrl+L** in the main window hides the listing. Wait for **Locked** before leaving. After 15 minutes of inactivity, Prokyon hides the names and lets a running copy finish before locking. Time spent in a picker counts toward the limit. Finishing a selection or confirmation before expiry resets the timer. To interrupt a folder copy, use **Lock**, **Stop**, **Ctrl+L** or **Esc** in the main window. Quitting, suspending and Windows session-lock or disconnect notifications also request a stop. A file already being copied can finish first.
6. Reopen the vault, export to a fresh folder and compare your test bytes. **Locking leaves originals and readable exports accessible.** A crash during export can leave readable data in a `.prokyon-stage-*` item at the destination.

## Choose a local folder

Use a private folder on a local NTFS volume, such as a folder under `%USERPROFILE%`. Choose a folder **below** the drive root for the vault parent and export destination. To import a single file from the drive root, first copy it into a folder. Avoid OneDrive, including redirected Desktop or Documents folders, network drives and other synced locations. Links, junctions and cloud placeholders can block a copy even when they look like ordinary folders. Use a separate local copy outside the sync folder.

New vault objects and exports request protected Windows access control lists (ACLs) for the current account and SYSTEM. Existing folders keep their permissions. Use **Copy** when placing files in a private NTFS folder. A move within the same volume can retain the old permissions. Check access under **Properties → Security**. FAT and exFAT lack NTFS access controls.

Each new name must be visible, Windows-compatible and at most 175 UTF-8 bytes. Imports reject dot-prefixed names, hidden attributes, reserved names and key files. The app checks for case conflicts such as `Report.txt` and `report.txt`. Resolve those on a case-sensitive system before copying. Paths can include up to 64 vault folder levels. A listing supports 20,000 backing entries, including metadata. Each folder transfer accepts up to 10,000 items including the selected folder.

Before writing, Prokyon checks the source tree. If a check fails, look in the status bar for the blocking item or folder. Leave the source unchanged until copying finishes. Copies preserve file bytes and folder structure. They omit alternate streams, timestamps and source permissions. Interruptions, disk errors and verification failures during copying can leave completed items in place. Check both locations before retrying with a fresh destination.

## Copy a vault between platforms

Lock the source first. Copy the entire `.prokyon-vault` directory, including every hidden item, exact filename, configuration file and directory IV. Use one device at a time. Avoid live synchronization and never merge backing directories. Keep an independent backup. Windows volumes can collapse backing names that differ only by case. Stop if the copy tool reports a conflict. Never rename encrypted backing files.

Supported vaults use the Prokyon gocryptfs v2 layout. A separate `.pqk` or `.age` file remains encrypted when exported. Use a compatible Linux build with its separate keys and passphrases to unlock it. This preview has no Linux file-level encryption, Shield, drive mounting, recovery tools, sharing or compute features.

The preview cannot export files with all-zero sparse holes in the encrypted data. These blocks have no authentication tag. Their presence can trigger a verification failure during export, after the initial folder checks. Use a compatible Linux client to inspect such files.

The app keeps no vault history or saved passphrases. Windows dialogs and system caches may retain paths, and Go cannot guarantee erasure of every in-memory copy. The vault format does not establish that a complete tree or every file is current. This preview has no independent security audit. See the source tree's `windows/engine/README.md` for format details and limitations.

## Build from the repository

On Linux use Bash, Go 1.27.5, LLVM with clang and llvm-windres, ImageMagick 7, msitools 0.106 with wixl, Python 3 and GNU coreutils. Run from the repository's `vault` directory.

```sh
bash windows/build.sh
cd build/windows
sha256sum -c Prokyon-Windows-x64-Setup.exe.sha256
```

An optional first argument chooses the output directory. The script detects the repository's unpacked Go cache and optional `build/windows/toolchain/usr` prefix. To use a different unpacked msitools prefix, set `MSITOOLS_ROOT` to its directory containing `bin` and `lib`. The first build may need the pinned Go dependencies. With them cached, use `GOPROXY=off`. Each MSI has its own package ID and timestamps, so generated setup digests can differ between builds.

The script runs synthetic Linux tests, verifies modules, builds the GUI and installer with `GOOS=windows GOARCH=amd64 CGO_ENABLED=0`, runs Go vet and inspects the actual MSI. Checks cover password rules, idle expiry, nested folder round trips, collisions, interrupted transfers, altered payloads, x64 GUI headers, per-user scope, Start Menu target, removal rules and the bytes of all installed files. For the full engine interoperability suite, run `go test -count=1 ./...` from `windows/engine` on Linux. To test both ciphers against a real Linux FUSE mount, run `python3 -IB linux_mount.py /absolute/path/to/gocryptfs` there. This exercises the Windows engine with Linux filesystem calls.

## Windows acceptance checks still pending

Use a disposable standard-user account and synthetic files. Confirm setup needs no elevation and the shortcut opens the app. Test creation, wrong passphrases and reopening. Check NTFS permissions, drive-root messages, long paths over 260 characters, hidden attributes, junctions and OneDrive placeholders. Confirm nested invalid names, skipped items and case conflicts block a folder copy before any destination appears. Compare restored bytes and verify that the original files remain.

Leave a long copy idle for 15 minutes. Confirm names disappear, copying finishes and the vault locks. Test expiry in a picker, selection just before expiry and explicit lock, quit, suspend and session lock during a folder transfer. Place an unrelated marker in the app directory, uninstall through Settings and check that the marker, vault and exports survive while the app files, shortcut and registration disappear.
