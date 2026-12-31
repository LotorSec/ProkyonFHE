# Prokyon terminal guide

If you are running from a [source build](BUILD.md), replace `prokyon` in each command with the absolute path to `vault/build/cpu/prokyon`.

Run `prokyon --help` or open **Settings → Terminal commands**. Both show the same command list. The older `prokyon-personal` executable name remains available to existing scripts. Run commands as the desktop user in the same Linux login session. No root access is needed.

Run `prokyon connect` in a foreground terminal. If the desktop is closed, this opens it. Match the number shown in the terminal with the one in Prokyon, then click **Allow this terminal**. Deny unexpected prompts. Approval applies to the current terminal and shell only. Commands use the selected drive or folder and update the same desktop controls, activity and results.

**Opening the window.** `prokyon` or `prokyon open` brings a running window forward and exits without printing JSON. If the desktop is closed, the app runs in that terminal, which stays occupied until you quit. `prokyon open --json` starts a closed desktop separately, returns a JSON reply and frees the terminal. Opening the window does not approve the terminal.

Use `prokyon disconnect`, the terminal icon in the top bar, or **Settings → Disconnect terminal** to revoke access. A vault lock request, shell exit, five minutes without a new protected command, or 30 minutes total also end the grant. A running vault-only copy, backup or restore can finish after access expires. In that case the terminal receives only the verification outcome and pairing state, with a generic message if verification failed. Reconnect before the next protected command.

Commands launched by a different shell, a background process or with redirected standard input cannot use the approval. Do not run untrusted programs in an approved shell. There is no always-on service. **Lock** and **quit** require a running window. **Status** and **check** can also run independently when the app is closed. Without approval, a running desktop accepts basic status, opening the window, file review requests, connection requests and lock requests. It withholds drive names, folder paths, file lists and job details. If you upgraded an open copy, lock it and reopen the app before using the CLI.

**Worker diagnostic.** Use `prokyon check --json` to check the local ProkyonFHE worker. With the desktop running, lock any open vault first, then pair the shell again before running the command. With the desktop closed, the check runs independently. Look for `"ok": true` and `"fheSelfCheckPassed": true`. The diagnostic reads no vault files and verifies no backups. To run your own file, use [Compute](#run-encrypted-jobs).

## Review a file or folder

```bash
prokyon protect "$HOME/Documents/Notes.txt"
prokyon protect "$HOME/Documents"
```

Use one absolute local path. The desktop opens the same review as the Dolphin and Thunar actions. This works without pairing. It never grants the terminal access, unlocks a vault or starts a copy. Wait for the owner to review the item. Only one review can be pending. The path may appear in shell history.

The separate [recovery utility](RECOVERY-CLI.md) works without a running desktop. It restores an encrypted vault into a fresh location. Keep your recovery file and the vault passphrase separate.

```bash
prokyon-recover --package "$VERSION_FOLDER" --key "$KEY_FILE" --to "$DESTINATION"
```

## Check a drive

In an approved shell, run `prokyon refresh`, then `prokyon vaults --json`. Wait for `scanning` to be `false`. Each external drive row has a [`driveStatus`](DRIVE_PAIRING.md#drive-status) for recognition and a separate `status` for the vault. For the selected external drive, `prokyon status --json` also reports `driveStatus`.

A value of `"driveStatus": "paired"` means the volume is recognized on this PC. The separate `paired` flag in a status reply refers to terminal approval. Use **Pair drive** or **Forget drive** in the desktop app to change drive recognition. Neither action unlocks the vault or authorizes a shell.

## Try a complete workflow

Use a test file first. Check the selected location in the output before creating or unlocking. Create an empty vault once per location. Skip the create command for an existing vault.

```bash
prokyon connect
prokyon vaults
prokyon select home
prokyon create
prokyon label "Home archive" Personal --pin
prokyon unlock
prokyon copy "./example.txt"
```

**Create** asks for a new passphrase twice. Use at least 15 characters, at most 255 UTF-8 bytes, on one line. **Unlock** asks once. Both require a foreground terminal with echo disabled during entry. Cancel with Ctrl+C. Keep your passphrase somewhere safe. Never pass it as a command argument, file, environment variable or pipe. There is no reset feature.

**Copy** requests desktop review for an experimental [post-quantum archive](PORTABLE.md) at the root of the unlocked vault. A `"reviewRequested": true` reply means the desktop received the request. Choose a separate local key folder, set distinct file and recovery passphrases, and wait for verification. The vault holds `example.txt.pqk`. The readable original stays outside it. Back up the two encrypted keys separately. To restore, unlock the vault and open the archive in Files with a matching key and passphrase. If you enabled [USB protection](PORTABLE.md#require-a-usb-security-key), touch the enrolled device for the file key or use the independent recovery key without it.

For vault encryption alone, run `prokyon copy --vault-only "./example.txt"`. It starts immediately, keeps the original filename and returns `"verified": true` after checking the copy. Use this option to store an existing `.age` or `.pqk` archive. If post-quantum support is unavailable, plain `copy FILE` fails. Neither copy mode accepts a `.pqkey`, `.identity` or `.prokyon-key` credential.

After verification, check the vault listing and lock the vault.

```bash
prokyon files vault
prokyon lock
prokyon status --json
```

**Lock** can fail if a file or folder is in use. Close open documents and file manager windows, retry and check for `"openViews": 0` and `"mountKnown": true` before leaving. Eject removable media separately in your file manager.

**Retry a busy lock.** `prokyon lock retry` locks once. If the vault is still in use, the running desktop then tries the same unforced lock every 5 seconds for up to 10 minutes. The command does not wait for those retries. Its reply reports the first attempt as failed (nonzero exit), with `"lockState": "busy"` and `"retrying": true`. Close whatever is using the vault. Retrying stops once the desktop sees the vault is no longer mounted, when the time runs out, or when you cancel. A timeout leaves the vault open, so check the state before leaving.

The lock request ends terminal approval even if the vault stays open. To stop retrying, run `prokyon connect` again, then `prokyon lock cancel`. If `connect` reports an operation in progress, try it again. Cancel does not lock the vault. It is unavailable while terminal control is suspended.

Check `lockState` in the lock or status reply before leaving the computer.

| Value | Meaning |
| --- | --- |
| `locked` | No vault view is mounted |
| `open` | A vault view is mounted |
| `locking` | A requested lock is still in progress |
| `busy` | A lock attempt failed and the view remains mounted |
| `unknown` | The mount state could not be verified. Do not assume it is locked |

With the desktop closed, `status` reports only `locked`, `open` or `unknown`. Paired status also includes `lockRetry`, which is `true` while retries are scheduled.

## Emergency lockdown on Linux

Press **Ctrl+Shift+L** in Prokyon or choose **Emergency lockdown** in the workspace menu or Security Center. This immediately revokes terminal approval, rejects pending pairing and review requests, and interrupts terminal passphrase prompts. It stops Shield and folder watching, clears Compute and unsaved edits, and requests a normal vault lock. **Ctrl+L**, automatic locks and `prokyon lock` still perform an ordinary lock.

**Check the mount before leaving.** An unlock already in progress may finish before Prokyon can close the vault. File operations that have begun publishing and configured lock-time backups can finish. A busy vault remains open to other programs. Close the files and terminals using it, then choose **Retry lock now** or **Retry lock for 10 minutes**. An unknown mount state also needs a retry. Lockdown cannot recall exported files or data already sent.

During lockdown, `prokyon status --json` reports `"lockdown": true` and `"paired": false`. Only basic status, opening the window, `lock` and `lock retry` remain available. A command interrupted by lockdown may have saved a copy before it stopped. Check the destination before repeating it.

Once work finishes and the desktop confirms no open vault, choose **Resume access** there. The vault stays locked. Run `prokyon connect` for fresh approval. Existing failed-attempt limits still apply. Lockdown covers the running app session and ends when the app exits. Anyone controlling your desktop can resume it, so use your system screen lock when stepping away.

## When terminal control is suspended

- **Per vault**, the desktop and terminal share a five-attempt limit. After attempts 3, 4 and 5 the waits are 5 seconds, 30 seconds and 15 minutes. Success or 15 minutes without another attempt resets this count. It lives in the private login runtime directory and survives reopening Prokyon during that login. Paired status reports `unlockAttemptsRemaining` and any `unlockWaitSeconds`.
- **Across approved terminals**, five unsuccessful terminal unlocks suspend protected commands and new pairing, even across vault changes and app restarts. Before the threshold, a successful unlock resets the streak. At the threshold, wait out any delay, select the vault from the last terminal attempt in **Drive** and unlock it in the desktop app. Reconnect a removed drive first if necessary. Unlocking a different vault cannot clear suspension. Run `prokyon connect` again to approve a new session. Basic status, window activation and emergency locking stay available.
- Attempts are recorded before the helper starts, so interrupted unlocks and helper errors can count. A canceled prompt, a denied connection or a command from an unapproved shell is not an unlock attempt. The private settings file `prokyon-personal/terminal-guard.json` stores a count and a vault identifier. No password, vault name or path is stored in that record. Malformed state or unsafe permissions disable terminal control. A missing drive does not prevent opening other vaults in the desktop app.

These controls protect the app’s normal workflow. They cannot enforce an offline limit on a copy of the encrypted directory or protect against an actor controlling your login. Keep an offline backup and a unique, high-entropy passphrase.

## Lock a single file

From an approved shell, run `prokyon lock-file "./notes.txt"`. The default is an experimental [post-quantum copy](PORTABLE.md) named `notes.txt.pqk`. The older `--post-quantum` flag requests the same format. If the [PQ runtime](BUILD.md#add-post-quantum-files) is unavailable, the request fails. Prokyon never switches to `.age` automatically.

**A successful command only means the desktop received the request.** On the desktop, confirm the path, choose a separate key folder and set different file and recovery passphrases. Select **Encrypt and verify** and wait for verification with both keys. The readable original stays. Move the recovery key offline and keep a backup. Use **Ctrl+P** in the desktop dialog to pause or resume. Closing the application or locking cancels unfinished work.

For a legacy file with one passphrase, use `prokyon lock-file --age "./notes.txt"`. Confirm the path, enter the passphrase on the desktop and choose **Encrypt and verify**. Wait for **Encrypted copy verified** before deciding what to do with the original. Closing the prompt keeps both files. Only the desktop offers removal, which skips Trash.

To restore, choose the command matching the encrypted file. Both leave the encrypted file in place and refuse to overwrite an existing name.

- `prokyon unlock-file "./notes.txt.pqk"` requests `Restored notes.txt` in the same folder. Choose either matching `.pqkey` and enter its passphrase on the desktop. Touch the USB device if prompted.
- `prokyon unlock-file "./notes.txt.age"` requests `notes.txt` in the same folder. Move or rename an existing `notes.txt` first.

For protection that also uses a vault, choose the level in [Files](../README.md#choose-a-lock-level) and confirm on the desktop. Neither file command accepts a passphrase, removal flag or export destination. A vault lock cancels an outstanding prompt and revokes pairing. It cannot hide a readable copy you have already created. Paths can appear in shell history.

An ordinary shell reading the encrypted file sees its visible name, size and encrypted bytes. Direct filesystem reads, copies or deletions do not go through Prokyon. They cannot trigger a pairing alert or enforce an attempt counter. Linux permissions still apply. See the [file workflow](../README.md#lock-one-file-in-its-current-folder).

## Protect a folder

**Files → Preview folder** and `prokyon files folder PATH` only show what is there. To protect a copy of an existing folder, choose where the encrypted vault will live, unlock it, and explicitly copy the folder. For example, with the vault locked, use this sequence for a new vault inside an existing `My files` folder.

```bash
prokyon connect
prokyon select folder "./My files"
prokyon create
prokyon unlock
prokyon copy-folder --vault-only "./My files"
prokyon files vault
prokyon lock
```

**Check the full path at the passphrase prompt.** Select a local directory directly. Symbolic links in any part of its path are refused. Creating the vault adds a hidden `.prokyon-vault` directory. Existing files stay outside it. Skip `create` if the selected location already has a vault. To use a different destination, select and unlock that vault first, then run `copy-folder` with the source path.

`copy-folder PATH` asks for desktop review. A `reviewRequested` response confirms only that the desktop received the request. For post-quantum copies, select individual files in Workspace.

**`copy-folder --vault-only PATH` starts immediately and uses vault encryption alone.** It creates a folder named `My files` at the root of the unlocked view. Hidden files are included, even though Files hides them. Prokyon skips the source root's `.prokyon-vault` directory. It refuses the entire import if it finds a `.pqkey`, `.identity` or `.prokyon-key` credential, nested vault, symbolic link, file with multiple hard links, special file or nested mount. The command refuses to overwrite a matching name. Leave the source unchanged while copying and wait for `"verified": true`. Lock and reopen to check the result. **Originals remain in place and unprotected by this vault.** Locking closes only the vault view.

After you create or select a folder vault, use `prokyon vaults` to find its `folder-` ID. While locked, use `prokyon select FOLDER_ID` to reopen that location or `prokyon forget-folder FOLDER_ID` to remove its saved path. Replace `FOLDER_ID` with the complete ID. Forgetting preserves the vault, its label and the originals. Select the folder by path again to remember it. Saved paths are plaintext in the current user's private `prokyon-personal/folders.json` under the configuration directory. Folder names and paths can also appear in shell history and terminal output.

## Command reference

Prefix each line with `prokyon`. Square brackets mark optional arguments. A vertical bar separates choices. Quote paths, labels and backup names containing spaces. Most commands print JSON. Append `--json` for compact output. A nonzero exit means the command failed. Inspect the resulting state before retrying after a timeout or disconnect.

| Command | Effect |
| --- | --- |
| `help`, `--help`, `-h` | List commands with examples |
| `--version` | Print the app version |
| `open` | Open the window or bring it forward. See [opening behavior](#prokyon-terminal-guide) |
| `protect /absolute/path` | Ask the desktop to review a file or folder. No `--json` option |
| `connect`, `disconnect` | Request or revoke access for the current terminal and shell |
| `status` | Report engine and mount state. A paired session includes the selected drive, view, settings and job state |
| `refresh` | Refresh drives and request an updated backup inventory |
| `vaults` | List home, mounted drives and pairing status, folder paths and IDs, saved offline labels and available backup information |
| `select home`, `select MOUNT_ID` or `select FOLDER_ID` | Choose a listed location while locked. A location change clears Compute |
| `select folder PATH` | Choose an existing folder to hold a new vault or select its existing vault while locked |
| `forget-folder FOLDER_ID` | Remove a saved folder path while locked. Keep all files |
| `create`, `unlock`, `lock` | Create an empty vault, open the selected vault, or request a lock and clear private views |
| `lock retry`, `lock cancel` | Lock and retry if busy, or stop retrying. Cancel requires approval |
| `label NAME [GROUP] [--pin]` | Replace the selected vault's name, optional group and pin on this computer |
| `unlabel` | Forget that display information. All vault files stay in place |
| `copy FILE` | Request desktop review for a post-quantum `.pqk` copy at the unlocked vault's root |
| `copy --vault-only FILE` | Immediately copy and verify one file using vault encryption alone |
| `lock-file PATH`, `lock-file --post-quantum PATH` | Request desktop review for a `.pqk` copy beside the original and two encrypted keys in a separate folder |
| `lock-file --age PATH` | Request desktop review for a legacy `.age` copy with one passphrase |
| `unlock-file PATH` | Request desktop review for a readable copy beside an `.age` or `.pqk` file |
| `copy-folder PATH` | Request desktop review of a folder copy |
| `copy-folder --vault-only PATH` | Immediately copy and verify a folder using vault encryption alone. Includes hidden files. Keeps originals |
| `browse` | Open the unlocked view in the system file manager |
| `files` or `files vault` | List the displayed folder, or open the current vault's root |
| `files folder PATH` | Preview a local folder in Files. This does not select a vault or encrypt files |
| `files enter INDEX` or `files up` | Enter a directory by its zero-based row position or return to its parent within the chosen root |
| `files refresh` or `files clear` | Rescan or discard the current listing |
| `backup MOUNT_ID` | Copy the locked desktop vault to a new, verified backup on the selected external drive |
| `restore MOUNT_ID "BACKUP_NAME"` | Restore the latest recognized backup to an empty desktop location. Use the exact name from `vaults` |
| `snapshot` | Create and verify a local version of the selected locked vault. Also check any approved drive |
| `history` | List signed versions with their IDs, times, vault identifiers, formats and destinations |
| `recover VERSION_ID` | Open the desktop recovery flow for the exact ID returned by history. Choose the key if requested and a new destination on the desktop |
| `show workspace`, `show drive`, `show vaults`, `show files`, `show protection`, `show compute`, `show activity`, `show settings` | Open a page. Opening Compute enables it for this session |
| `theme light`, `theme dark` | Save the light or dark appearance for this app, independently of the desktop |
| `motion reduced`, `motion normal` | Reduce animations or restore normal motion, subject to desktop accessibility preferences |
| `sidebar expand`, `sidebar collapse` | Slide the sidebar and resize the workspace |
| `activity`, `activity show`, `activity hide`, `activity clear` | Read the session log, expand or collapse the tray, or clear the log |
| `check` | Run the local ProkyonFHE worker diagnostic and report `fheSelfCheckPassed` |
| `compute on`, `compute off`, `compute cancel` | Enable Compute, clear and turn off, or stop a running job |
| `ninefold on`, `ninefold off` | Switch to Selection and enable or disable local recovery |
| `run linear JOB [MODE]`, `run selection JOB [MODE]` | Enable Compute first. Supply a path to a regular `.prokyon` file for every run. Choose `auto`, `cpu` or `gpu` |
| `quit` | Exit the live app after the vault is locked |

After pairing, `prokyon status --json` distinguishes the displayed activity panel (`activityVisible`) from its saved preference (`activityPreference`). A short window can start with the panel collapsed. A false `appearanceSaved` or `computePreferenceSaved` means a write failed. Check the Settings or Compute message before quitting. Wait for `linearProbing` to be false and check `linearGpu` before requesting local GPU execution. Use the row indices in the terminal's own listing for `files enter`. The desktop filter and sort order only affect the desktop.

Use `prokyon connect` again after locking. With the vault selected, run `prokyon show protection`, `prokyon snapshot` and `prokyon history --json`. Pass a full version ID to `prokyon recover VERSION_ID`. A `reviewRequested` reply means the app requested a desktop choice. Wait for the completed restore message and open the separate copy to verify it. The recovery command receives no private key. Select the matching recovery file on the desktop for Ninefold. It contains an **unencrypted private key**. Keep it offline and separate from your backups. You still need the original passphrase to open the restored vault.

Only the desktop can approve destinations, configure the guard or select a snapshot format. The `ninefold on|off` command controls in-memory recovery for encrypted selection jobs. It leaves snapshot settings unchanged.

Paired `prokyon status --json` includes `deletionGuard` (last confirmed for this lock), `autoSnapshots`, `ninefoldSnapshots` and `externalBackups` (drive enrolled). Enrollment alone cannot confirm a recent copy. Check **Protection → Version history** with the drive attached. See the [restore guide](PROTECTION.md).

Wait for `scanning` to become `false` in `prokyon vaults` before relying on backup information. Use the current mount ID from `vaults` each time you connect a drive. Double-check the physical drive name. A pin or a familiar label is a convenience, never proof of a device's identity. After selecting a drive, let the asynchronous inventory finish and check `canBackup`, `canRestore` and `backupName` before transferring anything. Keep a separate working backup. Test restoration with disposable data first.

## Run encrypted jobs

Prepare a [linear job](COMPUTE.md#prepare-a-linear-job) or a [selection job](NINEFOLD.md#prepare-a-selection-job) first. Every `prokyon run` command needs a file path, even if a file is already selected in the desktop. The following sequence assumes both files are in your current directory. Skip the operations you do not need. Use only non-sensitive inputs in this preview. The job files contain plaintext.

```bash
prokyon connect
prokyon compute on
prokyon run linear "./linear.prokyon" cpu
prokyon ninefold on
prokyon run selection "./selection.prokyon" auto
prokyon compute off
```

Check for `"ok": true` and `"verified": true` inside the job reply. Results appear in plaintext in the terminal. Automatic selection follows the local calibration policy. GPU selection requires an experimental CUDA build. In that build, enable Ninefold and let detection finish before choosing the GPU. Use `prokyon ninefold off` before running a standard selection on CPU. Prokyon remembers that switch. A linear job uses CPU by default.

The synchronized terminal commands here run jobs locally. Use the desktop's **Remote** control for a reviewed SSH destination with live GUI feedback. The [standalone program](COMPUTE.md#a-second-linux-computer) can send a job over SSH independently of the desktop.

## Compatibility for scripts

`copy FILE` and `lock-file PATH` now request post-quantum review. Scripts expecting immediate vault copies should use `copy --vault-only FILE`. For the older single-passphrase file workflow, use `lock-file --age PATH`.

The former `example` shortcut for `run` has been retired. Pass the path to your job file. The diagnostic field formerly named `syntheticFhePassed` is now `fheSelfCheckPassed` in both standalone and paired replies. The desktop has no diagnostic keyboard shortcut.

## Privacy and scope

The CLI and GUI communicate over a local user socket in the private runtime directory. Both ends check the operating system user and executable. Passphrases travel separately from the JSON request. OS and Qt buffers may retain copies. The desktop user and host must be trusted. Access checks cannot protect a compromised operating system or an attacker who controls your approved shell. Terminal scrollback can contain file names, drive labels and computation results. Keep those outputs private.

The file listing is a snapshot of up to 500 visible entries. It skips hidden paths and avoids following symbolic links or crossing nested mounts. The location labels only describe this Prokyon view. A file inside the vault is readable while unlocked. A file outside may have other protection. Unverified items have no location guarantee.
