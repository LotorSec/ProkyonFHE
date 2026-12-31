# Prokyon recovery card

Print this page, or use **Protection → Recovery guide → Save printable PDF** for the app's shorter guide. Keep it with your offline recovery materials. **Do not add passphrases, keys, document names or folder locations.**

## Gather

- A Linux computer with Prokyon or [the recovery command](RECOVERY-CLI.md) and a drive that keeps private file permissions. The command restores encrypted storage. Bring a Linux desktop build with [post-quantum file support](BUILD.md#add-post-quantum-files) to open `.pqk` documents.
- The complete version folder, named `v1-…`. On a backup drive, look in `Prokyon Recovery`. Do not rename or edit its files.
- The original vault passphrase. It cannot be reset.
- For each `.pqk`, bring its `.recovery.pqkey` and separate recovery passphrase. Ordinary restore also accepts the file key and file passphrase, plus the [touch-only USB key](PORTABLE.md#require-a-usb-security-key) or either [verified USB device](VERIFIED-USB.md) if enabled. A Ninefold recovery file cannot open an individual archive.
- For an `.age` file inside the vault, its separate file passphrase.

| Format | Key file needed | Note |
| --- | --- | --- |
| Standard | `Verify-….prokyon-key` (public) | For **Import version** or **Test recovery**. **Restore** of a listed version on the original computer needs no key file. |
| Ninefold | `Recovery-….prokyon-key` (private, **not encrypted**) | Keep it apart from the backup. Five of nine pieces must be intact. |

## Recover

1. Open **Protection** and choose **Import version**. If this computer already lists the version, you can choose **Restore** instead.
2. For import, choose the version folder, then the matching key file. Then, for either route, choose a private folder outside the backup.
3. Choose **Open restored vault** and unlock it with the original passphrase.
4. In Workspace, select a `.pqk` or passphrase-protected `.age` and choose [**Unlock file… → Export readable copy…**](PORTABLE.md#restore). Choose a private local destination. For `.pqk`, select the matching key. Enter the file or recovery passphrase and touch or verify on a USB key if prompted. Check the document, then lock the restored vault. The exported document stays readable.
5. If anything fails, or pieces are reported missing, unreadable or the wrong size, keep the backup unchanged. Try another version or copy if the restore failed. If it succeeded, make a new independent backup.

[**Test recovery**](RECOVERY-READINESS.md) on a listed version requires the saved key and a private destination. It creates a real restored folder using an empty temporary profile on this computer. Unlock that restored vault, leave it unchanged and choose **Unlock file… → Check recovery** on a streaming version 2 `.pqk` of up to 64 MiB of readable content. Use its `.recovery.pqkey` and recovery passphrase. This checks one document without exporting. For version 1 or larger documents use ordinary restore. The restored folder remains on disk.

## Drill record

Date: ________  Prokyon version: ________  Format: Standard / Ninefold

Computer: this one / another one  Documents opened and matched: yes / no

---

# Reopening files from a previous release

Run this once a year and before relying on a new release. Use made-up documents only. No such test set ships with the repository yet, so create one with each release you keep.

## While the previous release is installed

- [ ] Note its version and keep its source or installer offline.
- [ ] In a disposable vault, add three made-up documents: a text file, a PDF or image, and one `.age` file made with **Double lock**.
- [ ] Record `sha256sum` of the three documents in their readable form.
- [ ] If the release supports `.pqk`, archive a test document in the vault too. Back up its two `.pqkey` files separately and keep both passphrases.
- [ ] Take one **Standard** version and save its verification key.
- [ ] Set up **Ninefold**, keep its recovery file separately and take one Ninefold version.
- [ ] Copy both version folders, the key files and the checksum list to offline media. Keep the test passphrases separately.

## With the current release

- [ ] Use a clean Linux account or another computer. Disconnect the network. Do not copy `~/.prokyon-recovery` or any app settings.
- [ ] Work from a copy of the test set. Record checksums of its version folders first.
- [ ] Import the **Standard** version into a new folder, unlock it and open all three documents, including the `.age` file.
- [ ] Repeat with the **Ninefold** version.
- [ ] For each restored `.pqk`, test the file key and recovery key in different output folders. If you enrolled a spare, try each device on its own. Disconnect all USB security keys for the recovery route. Compare every readable copy with the original.
- [ ] Compare every document with the recorded `sha256sum`. All bytes must match.
- [ ] In a further copy of the Ninefold version, remove four of the nine pieces and restore. It must match. Remove a fifth and confirm that restore fails without producing a vault.
- [ ] Try the wrong key file and a wrong passphrase. Neither may open anything.
- [ ] Interrupt one restore. Then restore again to a new folder.
- [ ] Recheck the version folder checksums. The originals must be unchanged.
- [ ] Lock and remove the disposable restored vaults.

Record **passed** only if every box is checked. A skipped or interrupted step means the drill is incomplete.
