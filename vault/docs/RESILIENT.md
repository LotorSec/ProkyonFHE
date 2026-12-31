# Resilient file protection

LotorSec · Prokyon · experimental

**Resilient** combines three existing steps for one local file: a post-quantum `.pqk` copy with two keys, a second copy of that `.pqk` inside an open vault, and a Ninefold backup of the whole vault. It adds no new cryptography. Start with a disposable file and vault.

## Before you start

- Use a build with the post-quantum file tools. See [Post-quantum file copies](PORTABLE.md).
- Set up Ninefold for the vault in **Protection** and keep its recovery file offline. Finish any pending backup first.
- Unlock the vault and open the destination folder. Choose a regular local file outside the vault.
- Close documents stored in that vault. They can stop it from locking.

If a requirement is missing, Prokyon stops and says why. It never substitutes a weaker level.

## What happens

1. Choose a private folder for the keys, different from the folder holding the file. Enter a file passphrase, then a different recovery passphrase. Each needs at least 15 characters. You can also [require a USB security key](PORTABLE.md#require-a-usb-security-key) for the file key.
2. Prokyon encrypts the file and opens the result with each key. It saves the `.pqk` beside the original and writes both passphrase-protected keys to the separate folder you chose.
3. It copies that exact `.pqk` into the selected vault folder, reads it back and compares it with the local one.
4. It records a fingerprint of the encrypted vault, locks the vault and takes a Ninefold snapshot of **everything in it**. The snapshot must match the fingerprint.

| Item | Where it ends up |
|---|---|
| Readable original | Unchanged in its folder |
| `Notes.pdf.pqk` | Beside the original, and in the vault folder |
| `Notes.pdf.pqkey` and `Notes.pdf.recovery.pqkey` | Key folder only |
| Ninefold snapshot | Local version history on the vault's drive, plus an approved backup drive if one is set up |

**The keys are not in the vault or its backup.** Move the recovery key to separate offline storage, and back up the file key too. Without a working key and its passphrase, neither the `.pqk` copies nor the Ninefold backup can open the file.

## If it stops

Names already in use are never replaced. The readable original is always kept.

| When | What is saved |
|---|---|
| Cancelled or locked before the local save | No `.pqk` and no keys |
| Cancelled or locked after the local save starts | The local `.pqk` and both keys. The message says whether the vault copy was verified. No Ninefold backup is made |
| Failed during the local save | Possibly some of the new files. Check both folders |
| Vault copy or check failed | The local `.pqk` and both keys. Check the vault folder. No Ninefold backup is made |
| Vault could not lock, or the backup failed | Both `.pqk` copies and both keys. **Protection** shows a pending backup |

For a pending backup, close open documents, lock the vault and choose **Finish backup** in **Protection**. If the vault changed since, check the copy and take a manual snapshot instead. Do not encrypt the file again.

You can pause until the final local save starts. Copying to the vault cannot be paused.

## Opening it again

If you enabled USB protection, touch the enrolled device when opening either copy with the file key. To restore without the device, select the `.recovery.pqkey` and enter its own passphrase.

- For the **local copy**, choose **Unlock** beside the `.pqk`, select either key and enter its passphrase.
- For the **vault copy**, unlock the vault, select the `.pqk` and choose **Unlock file…**. Choose a private folder outside the vault for the readable copy, then select either matching key and enter its passphrase. **Export .pqk…** copies the archive unchanged.
- For a **Ninefold backup**, restore the vault with the Ninefold recovery file, unlock it with the vault passphrase, then follow the vault copy step.

## Limits

- The original stays readable, so this does not hide it from anyone using your account.
- The local `.pqk`, the vault copy and the local snapshot can share one drive. Losing that drive can lose all three. Keep an independent backup on another device.
- A local Ninefold snapshot stores all nine pieces in one folder. Any five valid pieces recover it, but it does not survive loss of the whole folder.
- An incompressible file needs about 1.85 times its size for each `.pqk`. The snapshot needs further space for the entire vault. The low-space warning covers the two `.pqk` copies only and is an estimate.
- The post-quantum format is experimental and has no independent audit. The vault and its passphrase add a separate layer, not a post-quantum guarantee for the vault itself.
- Later edits to the original are not included. Run Resilient again under a new filename.
