# Test recovery on Linux

Use **Protection → Version history → Test recovery** to find out how far you can get with a particular signed backup and the credentials you saved separately. Start with a disposable vault and a small, known document. The test creates a **real encrypted vault** in a new folder. Keep the original and the backup intact.

## Run the three checks

1. **Restore the signed backup.** Lock the vault and choose the version and drive you intend to test. For Standard, supply its trusted public `Verify-….prokyon-key`. For Ninefold, supply its private `Recovery-….prokyon-key`. Choose a private parent folder outside the backup. Prokyon uses an empty temporary profile on this PC, verifies the signed version and checks the restored encrypted contents. A Ninefold warning about missing or damaged pieces means you should make a fresh independent backup.
2. **Unlock this restored vault.** Choose **Open restored vault**, check the folder in Drive, then choose **Unlock vault** and enter the original vault passphrase. Selecting a folder or using [Open in Prokyon](PRIVATE-VIEW.md) leaves this step unconfirmed. Wait for the encrypted contents to be checked. Keep this copy unchanged during the test. If asked about a moved vault, keep the copy’s settings separate.
3. **Check one document.** In the restored vault’s Workspace pane, select a [streaming version 2 `.pqk`](PORTABLE.md#streaming-layout-version-2) with at most 64 MiB of readable content. Choose **Unlock file… → Check recovery**. Supply that document’s version 2 `.recovery.pqkey` and matching recovery passphrase. The helper verifies the recovery role and the entire document in memory. It saves no readable file. The usual file key, even if renamed, cannot complete this check. No USB key is needed, including for files with [verified USB protection](VERIFIED-USB.md).

Review **Protection** or **Security center** for the version and results. Lock the restored vault when finished. The temporary profile goes away automatically. The encrypted restored folder stays where you chose it.

## Interpret the results

- A restored backup still needs the original vault passphrase. A successful unlock still leaves inner file locks in place. Neither backup credential can replace a document key.
- A missing key, wrong passphrase, cancelled selection or unsupported document leaves document recovery unconfirmed. Version 1 `.pqk` archives and documents over 64 MiB cannot complete **Check recovery**. Use **Unlock file… → Export readable copy…** for an [ordinary restore](PORTABLE.md#restore) and compare the bytes separately. The export stays readable after locking. An export or private preview does not count as a recovery check. Check ordinary documents and `.age` files separately.
- The document result covers **one check**. Starting another document check in the vault clears it. No document name, readable contents, passphrase or key is recorded in the recovery status. Losing a credential after a successful check cannot be detected until you try again.
- Results stay in memory for this session. They follow the tested copy when you open it. Selecting another vault, starting another restore or test, or quitting clears them. A newer snapshot does not inherit an earlier result. Verification reads the encrypted tree in the background, so large backups can take time. If the copy changes or cannot be verified, repeat the test with a fresh restore.
- The test uses this computer. It does not establish whether a replacement computer can read your backup, whether every document is recoverable, or whether a backup drive will remain available. Also rehearse a recovery on a separate trusted machine with your offline materials.

Keep the unencrypted Ninefold recovery file offline and separate from the backup. Keep each document’s recovery key and its passphrase separately available. See the [recovery card](RECOVERY-CARD.md) and [backup instructions](PROTECTION.md).
