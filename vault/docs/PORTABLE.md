# Post-quantum file copies on Linux

**Post-quantum** is the default for new file locks in the [Linux build](BUILD.md#add-post-quantum-files). Each document gets a separate `.pqk` archive and two encrypted `.pqkey` files. Each key has its own passphrase. A file key with USB protection also requires the enrolled device. Keep a separate backup and rehearse both ways to restore before relying on this experimental format.

| Linux action | Where the archive goes |
|---|---|
| Workspace → **Send to…** → **Post-quantum** | The selected folder inside the open vault |
| **Drive → Encrypt a copy** or [`prokyon copy`](TERMINAL.md#try-a-complete-workflow) | The root of the open vault, after desktop confirmation |
| **Lock in current folder…** or **Lock file…** → **Post-quantum copy here (.pqk)** | Beside the original in the selected local or vault folder |
| **Files → Lock file** or [`prokyon lock-file`](TERMINAL.md#lock-a-single-file) | Beside the local original |
| **Files → Preview folder** or **Browse vault** → **Lock** on a Post-quantum row | Beside the original in that folder |
| [Auto-protect](EXPERIENCE.md#auto-protect) | In the open vault, for new eligible files from the watched folder |
| Workspace → **New file** | In the vault, directly from the new document. No ordinary file is created alongside it. |
| [Resilient](RESILIENT.md) | Beside the local original and in the open vault, followed by a whole-vault Ninefold backup |

**Existing originals stay in place.** An ordinary file inside the vault is readable whenever the vault opens, even if you create a separate archive beside it. Local archive names and external key names can reveal the original filename. A vault hides its own filenames while locked.

If the required tools are unavailable, Prokyon stops the post-quantum action. Choose a [classic lock or vault-only copy](../README.md#choose-a-lock-level) explicitly when needed. Existing files, direct writes through the mounted folder, whole-folder imports and macOS saves keep their existing behavior. The macOS preview cannot create or open `.pqk` archives.

## First use

1. Close a disposable document such as `Notes.pdf`. Select it in Workspace and choose the destination from the table. Use a regular file you own. Large files stream automatically. The maximum original filename is 240 UTF-8 bytes. Shorten it first if needed.
2. Pick a **separate private folder outside the vault** for the keys, different from the source folder. For Auto-protect, keep it outside the watched folder too. Local output and key folders need write access and support for unnamed temporary files. Avoid syncing the keys with the archive.
3. Enter a strong, unique file passphrase twice. On the second screen enter a different strong recovery passphrase twice. Each must be at least 15 characters and at most 255 UTF-8 bytes. Save them separately in a safe place.
4. Select **Encrypt and verify**. Wait for confirmation. Prokyon restores the staged data with each key and compares the complete bytes before saving.
5. Back up the archive and both keys separately. Move the recovery key to an independent offline location. Test restoration from your backup with each key separately. A backup of the vault omits the external keys.

| File | Where it starts | What it does |
|---|---|---|
| `Notes.pdf` | Original folder | Readable original, unchanged |
| `Notes.pdf.pqk` | Selected vault folder or original folder | Encrypted content and signed records |
| `Notes.pdf.pqkey` | Key folder | File key and trusted receipt protected by the file passphrase and optional USB key |
| `Notes.pdf.recovery.pqkey` | Key folder | Independent key and receipt encrypted with the recovery passphrase |

## Require a USB security key

During the first file passphrase step of a manual post-quantum lock, turn on **Require a FIDO2 USB key**. This is an experimental, opt-in choice for this selection. It does not change old archives, the vault passphrase or Auto-protect.

1. Connect one compatible USB key. It needs WebAuthn PRF through CTAP2 `hmac-secret` and must support touch without a PIN prompt. The desktop never collects a device PIN. Keys with `alwaysUv` or a verification requirement for registration are unsupported. Keep your device's security settings. If your key's policy changes later, use the independent recovery route.
2. Enter the two distinct passphrases. Touch when prompted to register, protect and independently verify the file key. Each selected file gets its own credential. Cancellation or a failed touch stops publication for the current file. In a batch, earlier verified copies remain.
3. To restore with the file key, supply the matching `.pqkey`, its passphrase and a fresh touch. To restore without the device, choose `.recovery.pqkey` and its different passphrase. **Move the recovery key offline** and test it separately. Someone who obtains both recovery factors can restore the file.
4. Keep a compatible Linux reader. Earlier readers cannot use a USB-bound owner key. They can still use the standard streaming recovery key if they support version 2.

The [local provider](../pq/prokyon/touch.py) uses [Yubico’s Python FIDO2 library](https://developers.yubico.com/python-fido2/API_Documentation/autoapi/fido2/ctap2/extensions/index.html) and the [WebAuthn PRF extension](https://www.w3.org/TR/webauthn-3/#prf-extension). The RP ID `prokyon.invalid` is local. No web service is contacted. The provider checks a fresh signed assertion, challenge, exact origin and user presence. Touch confirms presence, without proving who touched the device. There is no manufacturer attestation policy. Use trusted hardware and a trusted endpoint. Software tests use a test authenticator. Physical key compatibility requires a separate check.

## Several files at once

Select up to 500 ordinary files in one Workspace pane. **Ctrl+A** selects eligible files in the focused list or grid. Use **Send to…** on the left to put the archives in the vault. Use the **Post-quantum** button with the selection count in either pane to keep the archives beside the originals. Exclude existing `.age`, `.pqk` and key files. Use distinct names for the archives and keys.

The selection shares a file passphrase and a different recovery passphrase. Every document gets fresh keys. Keep the keys for every archive you retain. Check the verified count after an interruption. Completed files stay in place. Inspect both the destination and key folder before retrying with unused names.

## While a job runs

The desktop shows the current step, percentage and a time estimate once enough work has completed. Encryption includes reopening the entire staged archive with the file key and then the recovery key. The last part of the progress bar covers independent desktop checks and saving. Percentages reflect progress through these steps. The estimate can change with compression, drive speed and verification.

When available, use **Pause** or **Ctrl+P**, then **Resume** or **Ctrl+P** in the same session. A pause requested during key setup waits for that step. A paused job retains private data and credentials in memory. Keep Prokyon open, keep both drives connected, and leave the source unchanged. Locking the desktop or Prokyon requests cancellation, including for paused work. Cancellation before the final save discards the current document’s staged outputs. A save already in progress can finish. Check the result before starting again.

Allow about 1.85 times the original size plus 256 KiB of free space for an incompressible file, and room for two small keys per archive. **For a vault destination, the key folder also needs temporary space for the largest encrypted archive.** Restoring needs space for the entire readable copy. Space checks cannot reserve capacity or predict quota changes. If space runs out, keep the source, free space and inspect both folders before retrying.

## Restore

1. Open the vault if the archive is inside it. Select the `.pqk` in Workspace and choose **Unlock file…**, or use **Unlock** on its row in **Files**.
2. For a vault archive, choose a private local folder for the readable copy when prompted. For a standalone archive, the destination is the archive’s folder.
3. Select a matching `.pqkey` and enter its passphrase. Touch the USB key when prompted. Check `Restored Notes.pdf` before relying on it. Existing names are never replaced. Use a fresh destination or move the restored copy before testing the second key.

**Export .pqk…** copies a vault archive unchanged and leaves it encrypted. **Unlock file…** creates a readable document that remains accessible after locking the vault or closing Prokyon. Edits need a new encrypted copy. File permissions, timestamps and extended attributes are not restored.

A different computer needs a compatible Prokyon build, the archive, one matching key file, its passphrase and the enrolled USB key if using a hardware-protected file key. Neither the original computer nor a TPM is required. There is no reset. Losing the archive or both working credential pairs means losing access to the encrypted copy. The current reader supports both the original 0.3.4 format and the streaming format introduced in 0.3.5. Version 0.3.4 cannot open streaming archives. Keep a compatible build before rolling back.

## Format and trust boundary

- The [desktop adapter](../src/individualfile.cpp) pins the input and output folders. For a new document it uses a sealed in-memory file as input. The [helper](../pq/prokyon/portable.py) receives input and output on descriptors 3 and 4, the selected or new owner key on 5, and a second key on 6 only during creation. Passphrases arrive via a private pipe. The GUI checks SHA-256 receipts for the complete plaintext and ciphertext. These receipts never enter the archive.
- Each lock creates a fresh, immutable [PC1](#streaming-layout-version-2) generation using the current profile. New files use independent 4 MiB chunks, adaptive lossless compression, AES-256-GCM, both ML-KEM-1024 delivery routes, ML-DSA-87 manifest and head signatures, and SLH-DSA-SHA2-256s policy authorization. The local process generates the root and signer for this one issuance. It retains neither private signing key. There is no external signing authority or authenticated publisher identity.
- The signed policy starts at creation. Its deadline is Unix second 253402300799, a long-lived sentinel for a single generation. The normal clock and signature checks still apply. The desktop never renews a disposable policy or treats a different generation as the same document. Keep a trusted record of the desired copy if several are retained. Substituting an entire matching older archive and credential pair cannot be detected without such an independent record.
- Version 1 from 0.3.4 used a single `Prokyon-PC1` marker with bytes `00 01`, then nine equal-width positions containing a 256 KiB-chunked SQLite export. Only that compatibility reader has the earlier whole-file limits of 64 MiB plaintext and 128 MiB archive. It never opens the untrusted input as a database. The key version selects the reader. Readers reject mismatched credentials and never fall back to another format on an authentication failure.
- Credentials start with ASCII `Prokyon-Key` followed by `00 03` for a USB-bound streaming owner, `00 02` for a standard streaming key or `00 01` for legacy, a fresh 16-byte salt and a fresh 12-byte nonce. This prefix is the authenticated data. Argon2id uses the [second RFC 9106 profile](https://www.rfc-editor.org/rfc/rfc9106.html#section-7.4) with 64 MiB, three passes, four lanes and 32 output bytes. AES-256-GCM with that derived key seals a canonical CBOR array containing vault ID, file ID, root public DER, signed head ID, role, 64-byte device seed, position width and nine digests. For v2 these describe the nine footer positions. The credential fixes the only accepted head independently of the archive.
- Version 3 wraps the same owner receipt in a second AES-256-GCM layer using the 32-byte WebAuthn PRF output and a fresh 12-byte nonce. The passphrase layer encrypts a canonical CBOR array containing the public credential record, fresh 32-byte PRF salt, inner nonce and inner ciphertext with tag. Both layers authenticate the credential prefix. The passphrase layer must authenticate before the helper asks for a device. Version 3 fixes the assertion profile to user presence without user verification. The archive itself and the recovery credential stay at version 2.
- The helper reads back the unnamed staged archive and both encrypted credentials, opens both routes independently and compares the complete original bytes. For vault output the desktop copies the verified ciphertext from an unnamed file in the key folder to a private staging file in the mounted vault. It reads that copy back and checks the digest. It publishes and syncs the keys before publishing the archive. Multiple folders cannot be committed atomically. A crash or write failure can leave a subset of the outputs or a hidden staging file. Keep the source and inspect both folders. Never infer success from a suffix.

## Streaming layout, version 2

The [streaming helper](../pq/prokyon/streaming.py) reads one regular file and emits zero or more frames followed by a footer. Each frame contains up to 4 MiB of original data. All except the last are full. Every position starts on a 4,096-byte boundary. The version marker is the ASCII string `Prokyon-PC1` and bytes `00 02`. It appears in all nine positions of each frame and the footer. There is no essential single header at offset zero.

1. Use [PC1 chunk encoding](../pq/prokyon/archive.py) for each extent. Select raw data or a smaller Zstandard representation. Generate a fresh random AES-256 key and 96-bit nonce for this extent. Authenticate the descriptor with vault and file IDs, then erasure-code the ciphertext and full authentication tag into nine positions, any five sufficient. The descriptor, independent key and fragment catalogue form one canonical CBOR record.
2. Prefix the record with its two-byte big-endian length and zero-pad to 768 bytes. Encrypt it with AES-256-GCM under a fresh per-attempt metadata key. Its 96-bit big-endian frame number starts at zero and never repeats for that key. Associated data is canonical CBOR of the version marker, vault ID, file ID, total plaintext size and frame number as one array. Starting over always generates new keys. See the [GCM nonce requirements in NIST SP 800-38D](https://csrc.nist.gov/pubs/sp/800/38/d/final).
3. Encode the 784 encrypted metadata bytes into nine 157-byte shards. Write nine 4,096-byte slots in position order, each with the marker, a metadata shard, and the first 3,926 bytes of that position’s payload shard, zero-padded if short. Write any remaining payload tails in the same order, each padded to a multiple of 4,096. Authenticated metadata determines the lengths. A reader tries at most 126 candidate five-shard metadata sets before refusing a frame. It authenticates the payload shards against the reconstructed catalogue, checks the GCM tag and enforces strict decompression bounds.
4. Seal a canonical CBOR summary through the existing signed PQL1 package. It binds the marker, chunk size, original length, frame count, footer offset, metadata key, SHA-384 of the original and SHA-384 of the ordered encrypted metadata records. Each footer slot contains the marker, a four-byte big-endian length and a canonical CBOR array of metadata length, metadata shard and encrypted summary shard, then zero padding to a 4,096-byte boundary. Both credential receipts cover all nine complete footer slots. The reader authenticates at least five before parsing and checks the signature, policy and expected head before processing frames.
5. Demand the exact frame count, lengths, footer position, both digests and complete output checks before publishing. Creation verifies all nine positions and both credentials. Ordinary recovery can use different surviving sets in different frames. A bounded queue of up to three CPU workers preserves frame order. The format limits a generation to 2³²−1 frames. Actual test sizes are much smaller. Filesystem limits and free space apply.

## Limits

All nine positions are in **one file**. Recovery needs at least five valid pieces for each record and an intact layout. The aligned slots help with localized byte damage. Physical sectors, filesystem mapping and hardware failures can differ. An unreadable range, truncation, a lost file or a failed disk can prevent recovery. Keep a backup elsewhere. The encrypted file can take roughly 1.8 times the uncompressed size plus signed metadata when compression does not help. Allow additional temporary disk and RAM during processing.

The weakest working credential can determine confidentiality. Desktop retry limits are local. Anyone with a copy of a credential can try passphrases offline. Protect both keys and both passphrases. This file format has no online revocation, password change or automatic migration. Re-encrypt to issue fresh keys. Old copies and keys retain their original access.

Protection assumes a trusted local account, operating system, application and runtime. Qt and Python cannot guarantee erasure of all secret copies from memory. The filename, size and file layout can disclose information. This format has no independent cryptographic audit or FIPS validation. See the [cryptographic profile](ENCRYPTION.md#post-quantum-file-archives) for the experimental key delivery scheme.

## Reproduce the file checks

From `vault/`, after the [PQ build](BUILD.md#add-post-quantum-files), run the desktop suite and the three portable format test modules.

```bash
bash bin/test
(cd pq && .venv/bin/python -m pytest -q tests/test_portable.py tests/test_streaming.py tests/test_touch.py)
```

The [legacy tests](../pq/tests/test_portable.py) and [streaming tests](../pq/tests/test_streaming.py) exercise version dispatch, both credentials, recovery subsets, damage, file boundaries and short I/O. The [USB key tests](../pq/tests/test_touch.py) use the actual WebAuthn client and server with a test CTAP2 device and test transport. They check presence, device policy and offline recovery. The [desktop tests](../tests/filelevels_tests.cpp) cover cancellation, recovery pacing, publication, failure and restored copies. The [window tests](../tests/prokyon-personal_tests.cpp) cover the file choices and passphrase transition. See [timings](TIMINGS.md) for measurements and test conditions.
