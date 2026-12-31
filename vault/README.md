# Prokyon desktop guide

Prokyon is an encrypted file vault for Linux and macOS, with an [unsigned Windows x64 preview](windows/README.md) for the outer vault. The Windows app and installer were cross-compiled on Linux and still need native testing. Keep the vault locked while an AI agent works elsewhere on your computer. On Linux, a separate file lock can protect selected documents even while the vault is open. [What an AI agent can still read](docs/ENCRYPTION.md#what-an-ai-agent-can-still-do).

**Post-quantum is the Linux default** for sending individual files to the vault, locking files in their current folder, Auto-protect and new notes. Each [experimental archive](docs/PORTABLE.md) uses AES-256-GCM for file contents, ML-KEM-1024 for key establishment and ML-DSA-87 and SLH-DSA for signatures. Choose a separate key folder outside the vault. If the required tools are missing, the action stops. Prokyon never silently switches to a classic lock or a vault-only copy.

Linux desktop preview **0.4.0-preview.1** · In active development · [MIT](LICENSE) · [LotorSec](https://github.com/LotorSec)

[Build on Linux](docs/BUILD.md) · [Apple silicon preview](macos/README.md) · [How encryption works](docs/ENCRYPTION.md) · [Recovery guide](docs/PROTECTION.md) · [Terminal commands](docs/TERMINAL.md) · [Preview scope and checks](docs/EXPERIENCE.md)

![Prokyon Workspace showing files on this computer and in the open vault](docs/workspace-preview.png)

The launcher shows **Prokyon**. **Workspace** puts your computer on the left and your vault on the right. The [Security overview](docs/security-center.png) shows what was checked, which copies remain accessible and whether a recovery test has finished. The screenshots show the Linux app with disposable example files.

## Everyday controls

- **Protect with Prokyon** opens a review from Dolphin or Thunar. For an ordinary file, choose a `.pqk` copy here or in the open vault. Folder requests use the whole-folder import. The file manager cannot approve the transfer.
- **Auto-protect** watches a dedicated folder for new files while your vault is open. With the default protection, it holds two passphrases in locked RAM for the watch session. Stop watching or lock the vault to end it. [What gets copied](docs/EXPERIENCE.md#auto-protect).
- **[Open in Prokyon](docs/PRIVATE-VIEW.md)** asks for the vault passphrase and lets you read ordinary notes for up to five minutes without mounting the vault. Use **[Edit](docs/EDITOR.md)** in the unlocked workspace to save an ordinary note as a new revision.
- **[Shield](docs/SHIELD.md)** lets one compatible local command-line tool read one file for a limited time in an isolated Linux process. It cannot restrict an assistant you already have running.
- **[Encrypted sharing](docs/SHARING.md)** creates an offline package for one recipient. Verify their public key before sending.
- **Ctrl+Shift+L** requests a lock and ends temporary access in this app. Check the result. If a document holds the vault open, close it and retry.
- **Ctrl+Shift+S** opens Security. Go to **Recovery assistant** to check backups or use [the separate recovery command](docs/RECOVERY-CLI.md).

## What the vault protects

Prokyon protects files on a lost or stolen drive and helps limit what software running under your account can read. A locked vault encrypts the contents and names of files stored inside it. Opening the vault reveals its filenames. An inner `.pqk` archive still requires a matching key and passphrase. The names of external key files can also reveal the original filenames.

Existing vaults keep their [file cipher](docs/CIPHERS.md). New Linux vaults default to AES-256-GCM and can use XChaCha20-Poly1305. Direct writes through the Linux mount and whole-folder imports use vault encryption alone. The [macOS](macos/README.md#moving-a-vault-between-linux-and-macos) and [Windows](windows/README.md#copy-a-vault-between-platforms) previews work with this outer layer. Use a compatible Linux build to unlock an inner `.pqk` or `.age`.

The experimental [Compute preview](docs/ENCRYPTION.md#giving-an-assistant-one-answer) explores a narrower way to share information with AI tools. You can approve one calculation and decide separately whether to release its answer. On Linux you can [total a local JSON file](docs/COMPUTE.md#total-a-local-json-file) using encrypted integer arithmetic or practice with generated records. No AI service receives the answer automatically.

### When an agent is running

- **Protect the file itself.** A manual Linux archive can require [one USB key with touch](docs/PORTABLE.md#require-a-usb-security-key) or [verification on either of two enrolled keys](docs/VERIFIED-USB.md) in addition to the file key and passphrase. Keep the independent recovery key offline. Keep readable originals and exports away from the agent.
- **Limit a tool to one file.** [Shield](docs/SHIELD.md) launches supported local tools in a sandbox. Every run needs a new decision. Other programs you start separately keep their normal account access.
- **Stop access quickly.** Press **Ctrl+Shift+L** for [emergency lockdown](docs/TERMINAL.md#emergency-lockdown-on-linux). Check the reported mount state. If a program holds the vault open, close its files and retry. Resuming leaves the vault locked. This control applies to the current app session.

> [!IMPORTANT]
> The goal is to reduce what a mistaken or manipulated agent can access. An agent running with your account’s permissions may still read an unlocked folder or an exported document. Keep untrusted tools outside that account and keep secrets out of prompts. This preview has no independent security audit. Use disposable files and keep verified offline backups.

## Try it in five minutes after building

1. Choose **Create vault** on the right. For a second vault, lock the first one and choose **New vault** in the sidebar. Pick a separate parent folder. The vault leaves existing files in that folder alone.
2. Give the vault a local name and choose starter folders. Keep the recommended [AES-256-GCM](docs/CIPHERS.md) for older readers. Choose or [generate a unique passphrase](docs/PASSPHRASES.md) and save it separately. There is no reset. Unlock during the same session to create the starter folders or add them later with **Manage folders**.
3. Select a disposable document such as `Notes.pdf` under **This computer**. Open the destination folder on the right. Choose **Send to…**, check the proposed `Notes.pdf.pqk` and leave **Post-quantum** selected. Choose **Send and verify**.
4. Pick a private, writable key folder separate from the source and outside the vault. Set a file passphrase and a different recovery passphrase, each at least 15 characters. Keep them separate from the vault passphrase. Wait for verification with both keys. The key folder should contain `Notes.pdf.pqkey` and `Notes.pdf.recovery.pqkey`.
5. Press **Ctrl+L** and wait for **Locked**. Close any documents holding the vault open and retry if necessary. Unlock the vault, select `Notes.pdf.pqk` in Workspace and choose **Unlock file… → Export readable copy…**. Choose a private local destination, select `Notes.pdf.pqkey` and enter its file passphrase. Touch or verify on the USB key if prompted. Compare `Restored Notes.pdf` with the original. Test the recovery key separately in another folder, move it offline and [practice restoring a backup](docs/RECOVERY-CARD.md).

**Sending keeps the originals.** Locking the vault leaves outside originals and readable exports accessible. **Export .pqk…** copies the encrypted archive unchanged. **Compare folders** checks same-name ordinary files. It cannot validate an archive against the original.

### Open a locked file without exporting it

In either Workspace pane, select a `.pqk` or passphrase-protected `.age` file and choose **Unlock file…**. The sheet offers these actions before asking for credentials.

- **Read privately in Prokyon** displays UTF-8 text up to 1 MiB for five minutes. For an ordinary note in a closed vault, use [Open in Prokyon](docs/PRIVATE-VIEW.md) instead.
- **[Open once in Shield…](docs/SHIELD.md#use-a-locked-file-without-exporting-it)** offers up to 64 MiB to a supported tool after your approval, when Shield is available.
- **[Check recovery](docs/RECOVERY-READINESS.md)** verifies a streaming version 2 `.pqk` document up to 64 MiB using the independent recovery key and its passphrase. Legacy version 1 files need an [ordinary restore](docs/PORTABLE.md#restore).

These actions save no readable file. **Export readable copy…** writes one to disk.

### Protect a batch

Select up to 500 ordinary files in one pane. **Ctrl+A** selects eligible listed files in the focused pane. **Send to…** puts the archives in the vault. The **Post-quantum** button with the selection count puts them beside their originals. The selection shares two passphrases, and every file gets its own pair of keys. Back up every pair. Existing names are never overwritten.

**Check the verified count.** A failed or interrupted batch can leave earlier successful copies and some new files in the key folder. Check both locations before retrying. A locked vault alone does not confirm the transfer finished.

### Create files inside an open vault

Use **New file** for a text file, Markdown note, blank OpenDocument text document or spreadsheet. **Ctrl+N** starts a text file and **Ctrl+Shift+N** creates a folder. Choose **Save .pqk in vault** or press **Ctrl+S**. The default save creates an archive such as `Journal.md.pqk` in the vault and two key files outside it. The draft supplies the contents directly, so there is no separate `Journal.md` left beside the archive. Complete the key prompts and check the result.

Choose **Vault only** to work with an ordinary file from the unlocked folder. The built-in editor accepts up to 1 MiB of UTF-8 text. Locking discards unsaved drafts, including when the vault closes after 15 minutes of inactivity. Typing alone does not count as vault access. **Ctrl+O** opens the displayed vault folder in your file manager. External editors can keep recent-file lists, backups or temporary copies.

The two panes show up to 500 entries per directory and omit hidden names. Use **Ctrl+R** to refresh. Transfers operate on individual files. For a whole folder, use **Drive → Add folder**. Export requires a local folder you own on a filesystem supporting unnamed temporary files.

For an external disk, [pair the mounted drive](docs/DRIVE_PAIRING.md) to recognize it later. Pairing and encryption are separate actions. Only content saved through the unlocked vault view is encrypted by that vault.

## Choose a lock level

In Workspace, **Protection for this transfer** starts at **Post-quantum**. Choose **Vault only** for an ordinary copy or to transfer an existing archive unchanged. Choose **Double lock** for a classic `.age` copy. In those two modes, you can adjust individual rows. All Double lock rows share one additional passphrase. Use a separate transfer for post-quantum files.

**Drive → Encrypt a copy** and [`prokyon copy`](docs/TERMINAL.md#try-a-complete-workflow) request a post-quantum archive in the vault root. Confirm the key setup on the desktop and wait for verification. **Vault-only copy** and `prokyon copy --vault-only` keep the original filename and use vault encryption alone.

In **Files**, choose **Preview folder** or **Browse vault**, review the file’s **Lock level** and choose **Lock**. The **Protection** badge describes the current location. Files inside the vault offer Post-quantum or Double lock.

| Choose | What you get | What to keep |
|---|---|---|
| **Post-quantum** (default) | An experimental `.pqk` beside the original, or inside the vault for **Send to…**. | The archive, both encrypted `.pqkey` files and their distinct passphrases. Optional USB protection applies only to the file key. |
| **Classic (.age)** | A portable `.age` copy beside the local original. Its filename stays visible. | A file passphrase |
| **Double lock** | An `.age` copy inside the vault. Opening the vault reveals an encrypted file. | Separate vault and file passphrases |
| **With recovery** | Double lock, then close the vault and make a Ninefold snapshot of the **entire vault**. | Both passphrases, the snapshot and its separate recovery file |

**[Resilient](docs/RESILIENT.md)** in Workspace saves a local `.pqk`, copies it into the open vault, locks the vault and saves a Ninefold recovery version. It requires an existing Ninefold setup. Allow space for both archives and the whole-vault backup.

<details>
<summary>See the file controls and location badges</summary>

![Files view with an outside-vault location badge and a lock level per row](docs/lock-levels.png)

The screenshot shows an earlier Qt test with generated documents. Current lock levels default to Post-quantum. A suffix alone cannot verify the contents.

</details>

### Lock one file in its current folder

Select **Lock in current folder…** for a local file or **Lock file…** for an ordinary file inside the vault, then **Post-quantum copy here (.pqk)**. For a local file you can also use **Files → Lock file** or [`prokyon lock-file`](docs/TERMINAL.md#lock-a-single-file). Follow the [key and verification steps](docs/PORTABLE.md#first-use).

**Post-quantum** and **With recovery** keep the readable original. An original inside the vault is still readable whenever the vault opens. The single-file **Classic** and **Double lock** workflows ask before removing a readable original after verification. Removing a file cannot guarantee erasure of previous copies, snapshots or application caches.

## Recovery you can rehearse

**Standard** takes an encrypted copy and signs the version record. **Ninefold** adds redundancy. Any five complete, valid pieces from a version can rebuild its encrypted vault with the signed record and matching recovery file. Four pieces are insufficient. The vault passphrase is still required.

**Keep a separate backup of your `.pqkey` files.** Restoring a vault brings back its `.pqk` archives. The external keys and their passphrases remain your responsibility.

Use **Protection → Version history → Test recovery** to [check the signed backup, unlock the restored vault and verify one archived document](docs/RECOVERY-READINESS.md). The restored vault remains on disk. Only checks made on that restored copy count toward the session’s result.

One version stores all nine pieces together. If that disk fails, all nine can go with it. Use [automatic snapshots and a second drive](docs/PROTECTION.md), keep independent offline copies, and put your private Ninefold recovery file somewhere separate. **That recovery file contains an unencrypted private key.**

### Original manual desktop backup

With the desktop vault locked, select an external drive and choose **Back up desktop**. Reconnect the drive and verify the copy. **Restore desktop** is available when the desktop vault is absent. Try it in a fresh account. Never remove a working vault to test a backup.

## Where to go next

- [Build and compatibility](docs/BUILD.md) covers Intel and AMD x86-64 targets, software rendering and optional dependencies.
- [Encryption, Ninefold and owner approval](docs/ENCRYPTION.md) traces a document from first save to restore and links each step to code.
- [Measured timings](docs/TIMINGS.md) breaks down file protection, recovery and encrypted computations on a Ryzen CPU.
- [Contribute](../CONTRIBUTING.md#vault-and-desktop) with feedback, compatibility reports and reproducible examples.
- [Post-quantum file specification](docs/PORTABLE.md) covers the two recovery routes, format overhead and compatibility.
- [Desktop and terminal](docs/TERMINAL.md) explains approval, locking and what happens when a file is busy.
- [ProkyonFHE](../README.md#prokyonfhe) contains the underlying encrypted computation research.

Original Prokyon and Ninefold code is released under the [MIT license](LICENSE). See [third-party notices](docs/BUILD.md#licenses-and-attribution) for dependencies and adapted code. The Prokyon artwork belongs to its owner.
