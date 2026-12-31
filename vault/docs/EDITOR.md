# Editing text inside a vault

## Create a note

In the Linux workspace, **New file** defaults to **Save .pqk in vault**.
For `Journal.md`, the app prepares the draft in memory and saves
`Journal.md.pqk` in the vault. It creates no ordinary `Journal.md` alongside
the archive. Choose a private key folder outside the vault, set distinct
file and recovery passphrases, and wait for verification with both keys.
Keep both encrypted key files, with the recovery key backed up offline.
Blank OpenDocument files use the same default.

To read an archived note, select it and choose **Unlock file…**. Follow the
[restore steps](PORTABLE.md#restore) to make a readable copy outside the vault.
That copy stays readable after you lock. Changes need a new archive.

To edit a note directly while the vault is open, select **Vault only,
without post-quantum file locks** when creating it. If the post-quantum tools
are unavailable, the app leaves that choice to you.

## Edit an ordinary note

On the Linux desktop, unlock the vault and select an ordinary text or Markdown
file in its pane. Open the editor, type your changes and check the proposed filename.
**Save revision** or **Ctrl+S** writes a new file beside the original. For
example, editing `Journal.md` proposes `Journal (2).md`. You can rename the
revision before saving. An occupied name stays untouched.

**Save before locking.** Closing the vault discards unsaved edits. Typing alone
does not reset the vault filesystem’s idle timer. Discard changes closes the
editor without writing. A revision shares the same vault and disk as its
original. Keep a separate verified backup for device loss or damage.

## Format and behavior

- The editor accepts regular, single-link `.txt`, `.md` and `.markdown` files in UTF-8 up to
  1 MiB. Empty notes are supported. It preserves a UTF-8 byte order mark and
  consistent LF or CRLF endings. Mixed line endings and embedded NUL bytes are
  refused.
- Markdown and HTML tags appear as plain text. Opening a note does not start
  another application, render markup or fetch linked media.
- The workspace resolves the selected row against the unlocked vault.
  The reader checks the folder and mount identities, pins the file descriptor
  without following symbolic links and checks the listing again before showing
  text. If the original changes before saving, review the warning before
  explicitly saving a separate copy.
- The same verified writer used for vault-only notes stages data inside the mounted
  vault, syncs and reads it back, and publishes under an unused name. The
  editor makes no plaintext export or separate draft cache. A failed or
  interrupted save can leave a revision or hidden staging file inside the
  vault. Inspect the folder before retrying.
- The editor disables clipboard shortcuts and mouse selection for note text.
  On lock or dismissal, it clears the document, undo history and revision name.
  It ignores read results from dismissed sessions.

## Boundaries

Text is readable in the unlocked desktop session. Qt, the OS, input services
and accessibility tools can hold transient copies. This feature offers no
guarantee of memory erasure, protection from screenshots, or isolation from
other processes with access to the unlocked vault. Existing plaintext outside
the vault remains unchanged. Editing a note does not apply a second encryption
layer or create a remote backup.

## Verification

Build the desktop and its tests following [the build guide](BUILD.md), then
run the editor test in the build directory.

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software QSG_RHI_BACKEND=software \
  LIBGL_ALWAYS_SOFTWARE=1 CUDA_VISIBLE_DEVICES='' \
  ctest --output-on-failure -R '^vaulteditor_tests$'
```

The test uses a disposable home, runtime directory and real gocryptfs mount.
It exercises both save controls, revision naming and collisions, UTF-8
round-trips, non-rendered markup, unsupported inputs, a changed source,
discarded reads, clipboard shortcuts and locking with an unsaved draft.
