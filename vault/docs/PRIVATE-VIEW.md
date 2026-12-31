# Read a vault note in Prokyon on Linux

1. In Workspace, select an existing vault and lock it if it is open.
2. Choose **Open in Prokyon** in the vault pane. Check the vault name and enter its passphrase.
3. Choose **View files**. Open a folder, then select a note. **Back** or Backspace returns to the list or the parent folder.
4. Choose **Close private view** or press Escape when finished. Ctrl+L locks and clears the session. Ctrl+Shift+L starts emergency lockdown.

Private view lasts up to five minutes, including the passphrase prompt. Opening it revokes the current terminal pairing. If the drive disappears, the vault changes, or the helper stops, select the vault again and start a new session.

## What opens

Private view displays one UTF-8 note at a time, up to 1 MiB. Supported names end in `.txt`, `.md` or `.markdown`, ignoring case. Markdown, links and HTML appear as plain text. Nothing in a note is executed or fetched. The viewer has no edit, copy, export or external application action.

The list includes folders and file names. **No preview** marks unsupported rows, including other formats, hidden notes, notes with names over 175 UTF-8 bytes and oversized files. A folder with unsupported names, links or special files may be unavailable. The engine limits traversal to 64 levels and directories to 20,000 on-disk entries, including metadata.

## Access and limits

The desktop requires its normal readiness checks and a confirmed closed vault. This includes the usual Linux installation and session prerequisites. Private view does not start a FUSE mount. It uses a separate, short-lived process running the same Go vault engine as the Mac app. The Linux desktop verifies the helper against its build-time SHA-256 digest and communicates over private pipes. The only requests it sends are `open`, `list` and `read`.

The selected vault and its identity are checked before opening and before accepting replies. The desktop reserves attempts through the same per-vault counter as ordinary unlock. A verified unlock clears that counter. Cancelling an outstanding attempt leaves the reservation in place. Each request has a 20-second deadline and an 8 MiB reply limit.

Folder names, file names, the passphrase and note contents are processed in memory. The viewer does not create plaintext files or send those details to the activity log or terminal. Locking, closing the viewer or suspending the session discards the displayed data and terminates its helper. This does not guarantee erasure of every memory copy or protect against screenshots, swap, accessibility tools or software already controlling the desktop.
