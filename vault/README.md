# Prokyon desktop guide

Prokyon is an encrypted file vault for Linux and macOS. Keep the vault locked while an AI agent works elsewhere on your computer. On Linux, a separate file lock can protect selected documents even while the vault is open. [What an AI agent can still read](docs/ENCRYPTION.md#what-an-ai-agent-can-still-do).

For long-term copies, the [optional Linux archive format](docs/PORTABLE.md) uses AES-256-GCM for file contents, ML-KEM-1024 for key establishment and two post-quantum signatures, ML-DSA-87 and SLH-DSA. This experimental format applies to files you explicitly protect with it.

Linux desktop preview **0.4.0-preview.1** · In active development · [MIT](LICENSE) · [LotorSec](https://github.com/LotorSec)

[Build on Linux](docs/BUILD.md) · [Apple silicon preview](macos/README.md) · [How encryption works](docs/ENCRYPTION.md) · [Recovery guide](docs/PROTECTION.md) · [Terminal commands](docs/TERMINAL.md) · [Preview scope and checks](docs/EXPERIENCE.md)

![Prokyon Workspace showing files on this computer and in the open vault](docs/workspace-preview.png)

The launcher shows **Prokyon**. **Workspace** puts your computer on the left and your vault on the right. The [Security overview](docs/security-center.png) shows what was checked, which copies remain accessible and whether a recovery test has finished. The screenshots show the Linux app with disposable example files.

## Everyday controls

- **Protect with Prokyon** opens a review from Dolphin or Thunar. Choose where the copy goes. The file manager cannot approve the transfer.
- **Auto-protect** watches a dedicated folder for new files while your vault is open. It keeps readable originals. [What gets copied](docs/EXPERIENCE.md#auto-protect).
- **[Edit](docs/EDITOR.md)** opens text and Markdown directly from the vault. On Linux, save a revision alongside the original.
- **[Shield](docs/SHIELD.md)** lets one compatible local command-line tool read one file for a limited time in an isolated Linux process. It cannot restrict an assistant you already have running.
- **[Encrypted sharing](docs/SHARING.md)** creates an offline package for one recipient. Verify their public key before sending.
- **Ctrl+Shift+L** requests a lock and ends temporary access in this app. Check the result. If a document holds the vault open, close it and retry.
- **Ctrl+Shift+S** opens Security. Go to **Recovery assistant** to check backups or use [the separate recovery command](docs/RECOVERY-CLI.md).

## What the vault protects

Prokyon protects files on a lost or stolen drive and helps limit what software running under your account can read. A locked vault encrypts the contents and names of files stored inside it. A separate file passphrase lets you open the vault while keeping selected documents locked.

The experimental [Compute preview](docs/ENCRYPTION.md#giving-an-assistant-one-answer) explores a narrower way to share information with AI tools. You can approve one calculation and decide separately whether to release its answer. The preview uses generated records and has no general document reader or live AI connection.

> [!IMPORTANT]
> The goal is to reduce what a mistaken or manipulated agent can access. An agent running with your account’s permissions may still read an unlocked folder or an exported document. Keep untrusted tools outside that account and keep secrets out of prompts. This preview has no independent security audit. Use disposable files and keep verified offline backups.

## Try it in five minutes after building

1. Choose **Create vault** on the right. For a second vault, lock the first one and choose **New vault** in the sidebar. Pick a separate parent folder. The vault leaves existing files in that folder alone.
2. Give the vault a local name, choose starter folders and set a unique passphrase. Save it somewhere separate. There is no reset. Unlock during the same session to create the starter folders. You can also add them later with **Manage folders**.
3. Select test files under **This computer** on the left. Open the destination folder on the right, then choose **Send to…**. Review the names, sizes, destination and protection before confirming. **Vault** stores a regular copy in the encrypted folder. **Double lock** adds a separate passphrase to each selected file. The copies in one batch share that additional passphrase.
4. Check the result. **Compare folders** compares the contents of same-name regular files in the two displayed folders. A separately locked file has a different name and different bytes. To test that copy, use **Unlock file** with its additional passphrase.
5. Close open documents and press **Ctrl+L**. Wait for **Locked**. A red **Unlocked** or busy state means the readable view may still be open. Unlock again, read your test file, then [make a backup and practice restoring it](docs/RECOVERY-CARD.md).

**Sending keeps the originals.** Locking the vault leaves outside copies readable. Exports require confirmation and create additional readable files. A batch stops on an error and keeps earlier successful copies. Existing names are never overwritten.

**Check the verified count.** If a lock interrupts a transfer, Workspace reports how many copies verified before it stopped. A locked vault alone does not confirm the transfer finished. Keep the originals and check the destination before retrying. Activity records the interruption without listing filenames. These notices last only for the current session.

### Create files inside an open vault

Use **New file** for a text file, Markdown note, blank OpenDocument text document or spreadsheet. Use **Ctrl+N** for plain text, **Ctrl+Shift+N** for a folder and **Ctrl+S** to save a new note. The built-in editor accepts up to 1 MiB of UTF-8 text. Save often. Escape keeps a nonempty draft open. Locking discards unsaved drafts, including when the vault closes after 15 minutes of inactivity. Typing alone does not count as vault access. **Ctrl+O** opens the displayed vault folder in your file manager. External editors may keep their own recent-file lists, backups or temporary copies.

The two panes show up to 500 entries per directory and omit hidden names. Use **Ctrl+R** to refresh. Transfers operate on individual files. For a whole folder, use the folder copy workflow in **Drives**. Export requires a local folder you own on a filesystem supporting unnamed temporary files. The Resilient preset combines a post-quantum file lock and a whole-vault Ninefold backup. You can still use the existing **Files**, **Drive** and **Compute** views from the menu.

For an external disk, [pair the mounted drive](docs/DRIVE_PAIRING.md) to recognize it later. Pairing and encryption are separate actions. Only content saved through the unlocked vault view is encrypted by that vault.

## Choose a lock level

In Workspace, select one local file and choose **Protect**. **Standard** creates a passphrase-protected `.age` copy. **Advanced** creates an experimental `.pqk` copy with separate file and recovery credentials. **[Resilient](docs/RESILIENT.md)** also puts that archive in the open vault, locks the vault and saves a Ninefold recovery version. It needs the optional PQ tools, an open vault, a separate key folder and an existing Ninefold setup. Allow space for two archives and the full backup. Ninefold adds recovery options. It does not increase the cipher’s key size.

In **Files**, choose **Preview folder**, select a level on the file’s row and click **Lock**. Confirm the destination and wait for verification. The **Protection** column describes the current location. The **Lock level** column describes your next action.

| Choose | What you get | What to keep |
|---|---|---|
| **File lock** | A portable `.age` copy beside the original. Its filename stays visible. | A file passphrase |
| **Double lock** | An `.age` copy inside the vault. Opening the vault reveals an encrypted file. | Separate vault and file passphrases |
| **With recovery** | Double lock, then close the vault and make a Ninefold snapshot of the **entire vault**. | Both passphrases, the snapshot and its separate recovery file |
| **Post-quantum** | An experimental standalone `.pqk` archive beside the original. Available in the [PQ build](docs/BUILD.md#add-post-quantum-files). | The archive and either matching `.pqkey` with its own passphrase |

<details>
<summary>See the file controls and location badges</summary>

![Files view with an outside-vault location badge and a lock level per row](docs/lock-levels.png)

The file controls above are from a Qt test using generated sample documents. A suffix alone cannot verify the contents.

</details>

### Lock one file in its current folder

**File lock** and **Double lock** ask before removing a readable original after verification. **With recovery** and **Post-quantum** leave it in place. A readable export stays readable after you lock the vault. Removing a file cannot guarantee erasure of previous copies, snapshots or application caches.

## Recovery you can rehearse

**Standard** takes an encrypted copy and signs the version record. **Ninefold** adds redundancy. Any five complete, valid pieces from a version can rebuild its encrypted vault with the signed record and matching recovery file. Four pieces are insufficient. The vault passphrase is still required.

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
