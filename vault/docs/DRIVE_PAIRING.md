# Recognize an external drive

**Prokyon drive** means your account recognizes this mounted volume. Check the separate vault status to see whether a vault exists and whether it is locked. Pairing does not format the drive, encrypt files, unlock a vault or enroll a backup destination.

## Pair once

1. Open the external drive in your Linux file manager so it is mounted. If Linux asks to unlock the disk, do that first.
2. Lock any open Prokyon vault and wait for active jobs to finish. Select the external drive under **Locations**. Use **Refresh drives** if needed.
3. In **Drive**, select **Pair drive**. Check the displayed name and path. Confirm only if you recognize the device.
4. Wait for **Prokyon drive**. On later connections Prokyon checks the ID automatically once Linux mounts the volume. Each mounted partition is identified separately.

Create or unlock a vault on the drive. **Drive → Encrypt a copy** creates a [post-quantum archive](PORTABLE.md) in the vault root by default. Choose **Vault-only copy** for an ordinary copy. Files saved directly through **Open in file manager** receive vault encryption alone and become readable whenever the vault opens. Use [Auto-protect](EXPERIENCE.md#auto-protect) for automatic archiving of new files from a dedicated folder. Close open files, lock the vault, then eject the drive in Linux before unplugging it.

To stop recognizing a connected drive, lock the vault, select the drive and confirm **Forget drive**. This removes only the local pairing record. The ID, vault and files remain on the drive. Pair it again to restore recognition.

## Drive status

An approved shell can read these `driveStatus` values with [`prokyon vaults --json`](TERMINAL.md#check-a-drive).

| Value | Meaning and next step |
|---|---|
| `paired` | **Prokyon drive**. Its fingerprint matches a record on this PC. |
| `unpaired` | **Not paired**. No ID was found. Creating one requires write access to the volume root. |
| `unfamiliar` | **Not paired here**. A valid ID exists. Pairing remembers it locally without rewriting the drive. |
| `checking` | Wait for the scan to finish. |
| `offline` | Reconnect the selected drive, mount it and select it again. |
| `inaccessible` | Prokyon cannot use the volume root for pairing. Verify access and refresh. Raw vault storage and reserved recovery paths are excluded. |
| `permissions` | The portable filesystem's mount permissions prevent pairing. Check that the volume belongs to your account and other users cannot write to its root. |
| `unsupported` | Prokyon cannot obtain a supported, stable filesystem ID. |
| `invalid` | The drive ID could not be validated. Check the drive and refresh. Prokyon will not overwrite the marker. |
| `unavailable` | The local pairing records could not be read. Check the account's configuration directory. |
| `full` | This account has 256 saved pairings. Connect a previously paired drive and forget it to free a slot. |

## What is stored

A first pairing creates a hidden file named `.prokyon-drive` at the volume root. It contains the header `Prokyon Drive v1`, a newline and 32 random bytes from Linux. The ID is public and carries no passphrase or decryption key. Discovery reads existing markers without creating one.

Prokyon saves a SHA-256 fingerprint in `$XDG_CONFIG_HOME/prokyon-personal/drives.json`, normally `~/.config/prokyon-personal/drives.json`. The fingerprint includes the marker, filesystem type and filesystem identity. On filesystems with stable inode numbers it also includes the root and marker inodes. A new mount path or drive label alone does not change the fingerprint. Reformatting, replacing the marker or copying the files to another volume can change recognition. A full clone can match. Verify the physical device before trusting it with data.

Recognition depends on the mounted filesystem and the IDs available to Linux. exFAT needs a readable system udev record. FAT, exFAT and NTFS also depend on mount ownership and permissions. A read-only volume can be recognized if its ID is already present and readable. After an interrupted pairing, refresh and check the displayed status before retrying. A staging file or a valid ID without a matching local record may remain.
