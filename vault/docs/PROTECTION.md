# Protection and recovery

[Prokyon on Linux](../README.md) · [Test recovery](RECOVERY-READINESS.md) · [Recovery card](RECOVERY-CARD.md) · [Standalone recovery](RECOVERY-CLI.md)

**Start with a disposable vault.** Keep an independent offline backup and the original vault passphrase. The new controls start off for each vault. No existing vault needs conversion.

## Read the summary

Check the vault name and location first. When Prokyon can identify the selected vault and read its settings, **Protection** shows three details.

| Field | Meaning |
| --- | --- |
| File encryption | The selected vault uses [AES-256-GCM or XChaCha20-Poly1305](CIPHERS.md) for file contents. **Unknown** means the app cannot identify the cipher. Opening the vault exposes ordinary documents. Inner `.pqk` and `.age` locks remain in place. |
| New snapshots | Standard or Ninefold applies to future versions. Each older version keeps its original format. Check **Automatic local snapshots** separately to see whether automatic local copies are enabled. |
| Backup drive | **Approved** means you enrolled a drive for this vault. It can be disconnected or have no current copy. **Not set up** means no drive is enrolled. |

Check **Deletion guard** separately. A guard can be enabled but paused while unlocked. Wait for **Active** after locking. If the app cannot confirm guard or vault status, check **Drive** and the warning before relying on protection.

If the original vault is missing, **Recover a vault** lets you use the available history or **Import version**. Choose **Show in Drive** to select a vault for setup.

If drive backups are set up, **External backup** can also show **Last verified this session** with a time. It records the last successful external save or unchanged-copy check for the selected vault. It is cleared when you switch vaults or close the app, and does not show that the drive is connected now.

## A renamed or moved folder vault

**Did you move this vault?** can appear when a previously bookmarked folder with the same vault identity and a saved plan is no longer at its old path, and this location has no settings of its own. Check the old path and plan summary. Nothing transfers until you choose.

- **Move this plan here** only if this is the same vault, renamed or moved. If automatic or drive backups are enabled, a check starts afterwards.
- **Keep this copy separate** if this is a restored copy or the old drive is merely disconnected. The old plan is kept.

While the question is shown, protection settings and new snapshots are disabled.

## Set it up

1. Select the desktop, a folder vault or a supported removable vault in **Drive**. Close documents and press **Ctrl+L**. Wait for **Locked**. An open file can delay the lock.
2. In **Protection**, confirm the vault name and location. Turn on **Deletion guard**. Wait for **Active**. To turn it off later, unlock the vault first, return here and use the same switch.
3. Leave **Standard** selected for ordinary backups. Click **Save verification key**. Keep the resulting `Verify-….prokyon-key` file with your offline recovery materials, separate from the drive being backed up. It is public, but its authenticity matters. Use a copy you trust.
4. Turn on **Automatic local snapshots**. Wait for a verified version in **Version history**. Use **Take snapshot** for a deliberate additional version, including when nothing has changed.
5. Mount a different, trusted writable drive using your Linux file manager. Check its label and path, then choose **Approve drive**. Wait for confirmation and an **External drive** entry. Safely eject the drive, disconnect it, reconnect it and restore a test copy before relying on it.

Prokyon checks on startup, after a successful lock, on drive changes and hourly while open. A mounted vault delays automatic copies. Prokyon checks the selected vault and available saved locations. A closed app does no background work. An approved external destination works independently of local automatic snapshots. **Stop drive backups** stops future writes and keeps prior versions. Existing manual **Back up desktop** and **Restore desktop** copies keep their [original workflow](../README.md#original-manual-desktop-backup).

## Get a file back

1. Lock the active vault. Connect your backup drive, open **Protection → Version history** and choose **Refresh history**. Wait for the scan to finish. The list shows available signed records for the selected vault. With no vault selected, check the vault identifier as well as the date and destination. An empty list can mean a drive is offline. Prokyon verifies the data again during recovery.
2. Choose **Restore** on the required date and destination. On the original computer, with its local signing key, a listed Standard version needs no key file. Ninefold asks for the original private recovery file. Choose a private, writable parent folder outside the backup. Prokyon creates a new `Prokyon restored …` folder. It leaves the live vault and earlier versions in place.
3. Select **Open restored vault** and unlock it with the original vault passphrase. In Workspace, select the `.pqk` and choose **Unlock file… → Export readable copy…**. Choose a private local destination, then select a matching `.pqkey` and enter its passphrase. Touch or verify on the enrolled [USB device](VERIFIED-USB.md) if prompted. The independent recovery key and recovery passphrase work without a USB device. Verify the document and lock the restored vault. The readable export stays accessible. **Export .pqk…** copies the encrypted archive unchanged.
4. On a replacement computer or without the original local signing key, use **Import version**. Select the intact `v1-…` directory, your separate verification or recovery file and the destination. Use a trusted Linux account with ownership of the exported files. Keep their private permissions and exact names.

History keeps whole encrypted vault versions. Restore a version to retrieve a single file. **Vault snapshots omit the external file and recovery keys for [post-quantum archives](PORTABLE.md).** Back up both keys for each archive separately. Standalone files and readable originals elsewhere need their own backup plan. Neither the public verification file nor the private Ninefold key can reset a forgotten passphrase or replace a `.pqkey`.

### Test recovery

**Test recovery** beside a version asks for your saved key file, even on the original computer. Use the verification key for Standard or the private recovery file for Ninefold. Then choose a private parent folder. The check uses a temporary empty Prokyon profile on this computer and creates a real `Prokyon restored …` folder. That folder stays until you remove it.

Check **Recovery test on this PC** for [three separate results](RECOVERY-READINESS.md). First confirm that the signed backup was restored. Choose **Open restored vault**, enter the original vault passphrase and wait for the unlock check. Keep the restored vault unchanged.

In the restored vault’s Workspace pane, select a streaming version 2 `.pqk` and choose **Unlock file… → Check recovery**. Use that document’s `.recovery.pqkey` and recovery passphrase. Prokyon checks up to 64 MiB of readable content in memory and exports nothing. A file key, a version 1 archive or a larger document cannot complete this step. Test those documents separately with an [ordinary restore](PORTABLE.md#restore).

The result covers this session, this backup and the document you checked. A private preview or readable export does not count toward the document check. Also rehearse recovery on a separate computer.

### Damaged or unreadable pieces

A Ninefold restore or test can report **Missing pieces**, **Unreadable pieces** or **Unexpected size**, with piece numbers. After a success it can also report reduced redundancy. Make a new independent backup. After a failure, keep the version unchanged and try another version or copy. Check the drive connection and permissions for unreadable pieces.

## Protect one document and back up the vault

The **With recovery** option in [Files](../README.md#choose-a-lock-level) requires a vault with Ninefold already configured. Open that vault, close any documents using it, and select the original in **Files → Preview folder**. The confirmation authorizes closing the vault and taking a local version of **everything in that vault**, including the new inner `.age` file. The readable original stays in its existing folder.

Before closing, Prokyon rechecks the file and captures the encrypted tree fingerprint. The locked snapshot must match that tree and use the selected recovery recipient. If **Protection** shows **Encrypted copy saved. Backup pending.**, close open documents, lock the vault and choose **Finish backup**. It proceeds only if the encrypted vault still matches the recorded version. If the vault changed, check the inner copy before using **Take snapshot**. **Dismiss reminder only** clears the reminder without making a backup. While it is pending, you cannot switch to Standard or approve a drive. A separately approved external backup may need its drive reconnected.

Before returning to an earlier app version, finish any pending backup. Older versions cannot read the extra reminder field in the protection settings and may pause automatic copies. Dismiss the reminder only if you have verified an independent backup or decided to leave this copy without a backup.

For a restored `.age` file, unlock the restored vault and choose **Unlock file… → Export readable copy…** in Workspace. Choose a private local folder and enter the separate file passphrase. That exported copy stays readable after the vault closes. For a short text document, choose **Read privately in Prokyon** to view up to 1 MiB of UTF-8 text without exporting.

## When to choose Ninefold

Use **Set up Ninefold** if you want to recover from missing or damaged pieces and can manage a separate private key. Select a private folder on separate, preferably encrypted offline media. Setup writes `Recovery-….prokyon-key`, verifies it, and starts a new version. The key file contains an **unencrypted private recovery key** and the public verification key. Keep it offline. Do not store it beside the snapshot or put it into the vault it recovers. Test it before relying on recovery.

Each Ninefold version stores nine pieces in **one folder on one device**. Five complete valid pieces, a valid signed record and the correct recovery file can reconstruct that version. The original passphrase is still required to read documents. A local version and an external version are independent sets. Never mix their pieces. If a drive fails, all nine pieces on it can disappear together. There is no automatic distribution across nine independent machines.

Selecting **Use Standard** affects future versions. You can still use **Save verification key** while Ninefold is selected to recover older Standard versions on another computer. Keep every earlier private recovery file for as long as you keep the corresponding snapshots. Changing [Ninefold recovery in Compute](NINEFOLD.md) has no effect on backups. Both snapshot formats preserve the encrypted gocryptfs vault. Ninefold adds redundancy and authentication at extra cost in time, storage and key management.

## What protection covers

- **Deletion guard.** Linux enforces owner-only read and traversal permissions on the locked ciphertext tree. On a supported system, ordinary writes and deletion of entries inside those directories fail. A successful authenticated unlock restores owner write permissions. Owner execute bits are retained. Original shared permission settings are not restored. The [directory permissions for deletion](https://man7.org/linux/man-pages/man2/unlink.2.html) and the [owner’s ability to change modes](https://man7.org/linux/man-pages/man2/chmod.2.html) limit the guard. A writable parent can allow renaming the entire vault. Already open handles, software controlling the owner account and administrators are outside this protection. There is no privileged helper or immutable backup service.
- **Separate copies.** Local versions live in `~/.prokyon-recovery`. External versions live in `Prokyon Recovery` at the approved mount root. A random enrollment marker, filesystem identity and inode checks bind the target. A different drive mounted at the same path is insufficient. A full clone may match. Use a Linux filesystem with working permissions and synchronization, such as ext4 or Btrfs. XFS and F2FS enrollment additionally requires filesystem UUID support. FAT, exFAT and network shares are unsuitable for automatic backups.
- **Verification.** A local Ed25519 signing key authenticates the version record, including the vault identity, source identifier, encrypted tree fingerprint and format-specific fields. The fingerprint covers names, directory structure, lengths and file bytes. Standard copies use copy-on-write cloning where available and otherwise copy the data. Both paths compare encrypted bytes. Ninefold uses the existing AES-256-GCM bridge and [libsodium sealed boxes](https://doc.libsodium.org/public-key_cryptography/sealed_boxes) for the recovery metadata. The signed record binds the receipt and a digest over the nine stored streams. A damaged stream prevents skipping the next automatic backup. Restore checks the authenticated reconstruction and final fingerprint even when pieces are unavailable.
- **Limitations.** A valid signature on an old version does not establish that it is the newest. Theft of the local signing key affects trust in future signatures. A signed copy can reproduce damage already present in the source. Metadata can reveal times, sizes, recurring vault identities and unchanged content. Read-back may be served from memory. It cannot establish durability through a power cut. Restore tests and independent offline storage still matter.

## If a job stops

Keep the source and previous copies. Check the mount, ownership, free space and key file. The app estimates per-entry overhead and Ninefold expansion and budgets at least 64 MiB of spare space. It keeps old versions until you manage them separately. Filesystem quotas, concurrent writes and device failures can still stop a job. Incomplete writes may leave private hidden staging folders. They are excluded from history. Protection does not follow symlinks, preserve special files, ACLs, timestamps or extended attributes, or allow nested mounts within a copy.

If the guard cannot be verified, check the message before relying on it. If an authenticated view opens with a permission warning, copy the files to safety before editing. Damaged protection preferences suspend automatic copies for that vault. A healthy vault can still be opened with its passphrase.

See [how Ninefold works](ENCRYPTION.md#ninefold-recovery), the [recovery checklist](RECOVERY-CARD.md), [terminal commands](TERMINAL.md) and [test results](CHANGES.md).
