# Prokyon Vault

**Encrypted folders for everyday work. A second lock for sensitive files. A recovery plan you can test.**

Linux desktop preview **0.3.8** · In active development · [MIT](LICENSE) · [LotorSec](https://github.com/LotorSec)

[Build on Linux](docs/BUILD.md) · [How encryption works](docs/ENCRYPTION.md) · [Recovery guide](docs/PROTECTION.md) · [Terminal commands](docs/TERMINAL.md) · [Changes and test results](docs/CHANGES.md)

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="docs/locked-dark.png">
  <img src="docs/locked-light.png" alt="Prokyon Personal with the desktop vault locked, no readable view open and Compute turned off" width="100%">
</picture>

The app appears in your launcher as **Prokyon Personal**. The screenshot shows the installed preview running with a disposable profile.

## Why we’re building it

A folder of invoices might contain customer names, account numbers and the one figure you want an assistant to calculate. Giving the assistant every invoice just to get a total exposes far more than the task requires.

Prokyon takes two approaches. **Keep files closed until you need them.** Files you double lock stay encrypted even while the rest of the vault is open. **Make it possible to approve a calculation separately from releasing its answer.** The [Compute preview](docs/ENCRYPTION.md#giving-an-assistant-one-answer) demonstrates that second idea on generated records. It has no general document reader or live AI connection.

> [!IMPORTANT]
> The goal is to reduce what a mistaken or manipulated agent can access. An agent running with your account’s permissions may still read an unlocked folder or an exported document. Keep untrusted tools outside that account and keep secrets out of prompts. This preview has no independent security audit. Use disposable files and keep verified offline backups.

## Try it in five minutes after building

1. **Create.** In **Drive**, select **This computer** or **Choose vault folder**. Create an empty vault and save a long, unique passphrase somewhere separate. There is no reset.
2. **Unlock.** Choose **Unlock vault**. Use **Open in file manager** to work with the readable folder. Saving there encrypts the stored data automatically. Never paste files directly into the hidden `.prokyon-vault` storage directory.
3. **Copy.** Choose **Encrypt a copy** with a test file. Wait until Prokyon confirms a byte-for-byte match. Check where the original still exists.
4. **Lock.** Close open documents and press **Ctrl+L**. Wait for the green **Locked** indicator. A red **Unlocked** or busy state means the readable view may still be open.
5. **Verify.** Unlock again, read your test file, then [make a backup and practice restoring it](docs/RECOVERY-CARD.md).

For an external disk, [pair the mounted drive](docs/DRIVE_PAIRING.md) to recognize it later. Pairing and encryption are separate actions. Only content saved through the unlocked vault view is encrypted by that vault.

## Choose a lock level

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
