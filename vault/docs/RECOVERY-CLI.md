# Recover from a terminal

`prokyon-recover` restores one backup version when the desktop app is unavailable. It works without a display, a session bus or a running Prokyon window. The result is a new vault that is **still encrypted**.

It never asks for a passphrase. Do not type one on its command line. You need the original vault passphrase later, to unlock the restored vault in Prokyon. Inner [`.pqk` archives](PORTABLE.md#restore) need a matching `.pqkey` and its own passphrase. If you enabled [USB protection](PORTABLE.md#require-a-usb-security-key), the file key also requires a touch. The recovery key works without the device. Back up those external keys separately. The recovery command restores the archives as encrypted files.

## Before you start

| Item | What to use |
| --- | --- |
| Version folder | The complete folder named `v1-…`. On a backup drive, look in `Prokyon Recovery`. Local versions are in `~/.prokyon-recovery`. Keep its name. |
| Key file, Standard | Your saved `Verify-….prokyon-key`. A `Recovery-….prokyon-key` from the same Prokyon profile also works. |
| Key file, Ninefold | The matching private `Recovery-….prokyon-key`. It is **not encrypted**, so keep it offline. |
| Destination | An existing folder that you own, on a local Linux drive, outside the backup. |

Use a key file that you kept apart from the backup. The key shows that a version was signed by your Prokyon profile. A key supplied with the backup cannot show that. The command refuses a key inside the version folder and warns about one stored beside it.

## Restore

```sh
prokyon-recover \
  --package "/run/media/you/Backup/Prokyon Recovery/v1-…" \
  --key "/run/media/you/Offline/Verify-….prokyon-key" \
  --to "$HOME/Recovered"
```

All three options are required. Replace the example paths with your own and create the destination first, for example with `mkdir -m 700 "$HOME/Recovered"`.

The command creates a new folder named `Prokyon restored …` and prints its path. It never replaces a file or folder. Running it again creates another copy. It only reads the backup.

Then:

1. In Prokyon, open **Drive** and select the restored folder.
2. Unlock it with the original passphrase.
3. Open the documents you need and check them, then lock the vault.

## If it fails

Messages go to standard error. Standard output contains only the restored path.

| Exit status | Meaning | What to do |
| --- | --- | --- |
| 0 | Restored and verified | Read any warning, then check your documents |
| 1 | Read, write or drive problem | Check both drives and try again |
| 2 | Arguments or a location were refused | Follow the message |
| 3 | The key file cannot be used | Check its type and permissions |
| 4 | The version could not be verified | Try the matching key, or another version or copy. Keep the backup unchanged |
| 5 | Not enough free space | Free space, or choose another destination |

**Permissions.** The key file and version folder must belong to you and be closed to other users. FAT and exFAT drives cannot store these permissions. Copy the key to a private folder on a Linux drive and run `chmod 600` on it. For a copied version folder, keep its exact name and run `chmod 700` on it.

**Links.** Paths containing symbolic links are refused. Use the real path, which `realpath` can show.

**Damaged Ninefold pieces.** Five of the nine pieces must be intact. The command lists pieces that are missing, unreadable or the wrong size. If it succeeds with a reduced redundancy warning, make a new independent backup.

**Interrupted or failed restores.** A hidden `.pending-…` folder can remain in the destination. It is incomplete and still encrypted. The command does not delete it. Remove it yourself once no restore is running.

## Limits

- Success means the encrypted vault matches its signed record. It does not check your passphrase or open any document.
- A valid signature does not show that a version is the newest one.
- A forgotten passphrase cannot be reset, and this command cannot bypass it.
- Network shares, FUSE mounts and open vaults are refused as destinations. A folder in memory, such as `/tmp` on many systems, is allowed with a warning because it is lost on restart.
- Only signed `v1-…` versions are supported. Copies made with **Back up desktop** and separate `.age` files use other workflows.
- The command runs without the desktop app, but it still needs the Qt, libzip, OpenSSL and libsodium libraries it was built with. Test it on your recovery computer in advance.

See the [recovery card](RECOVERY-CARD.md) and [Protection and recovery](PROTECTION.md).
