# How Prokyon protects a document

[Vault](../README.md) · [Recovery checklist](RECOVERY-CARD.md) · [Portable format](PORTABLE.md) · [Source](../src)

Imagine a file called `Invoices.pdf`. You work on it most days, want a backup if your drive is damaged and occasionally need to share a total. Those are three different decisions. Prokyon separates who can open the document, what can be recovered and which answers can leave your computer.

| Question | Mechanism | What that means |
|---|---|---|
| Can someone read the stored file? | Encryption | Opening it requires the right key. A second file lock can remain closed during a vault session. |
| Have these bytes changed? | Authentication tags and signed version records | Prokyon checks integrity before accepting a restored version. An older, intact copy may still verify. |
| Can I recover missing data? | Ninefold erasure coding | Five valid pieces can reconstruct encrypted data. You still need the recovery material and passphrases. |
| Can a worker do arithmetic without seeing the inputs? | Homomorphic encryption | A supported calculation runs on ciphertext with fresh job keys. The owner decides what to release. |

## One document, two locks

On Linux, select `Invoices.pdf` in Workspace and choose **Send to…**. The default **Post-quantum** transfer creates `Invoices.pdf.pqk` inside the open vault. The filesystem encrypts the archive again when writing it to storage. The file and recovery keys go to a separate private folder outside the vault. Each key has its own [passphrase](PASSPHRASES.md).

```mermaid
flowchart TD
    A["Invoices.pdf • readable original"] --> B["Create archive and verify both keys"]
    B --> C["Invoices.pdf.pqk • inside the vault"]
    B --> K["Two encrypted key files • outside the vault"]
    C --> D["Locked vault • encrypted names and contents"]
    D --> E["Unlock the vault"]
    E --> F["Invoices.pdf.pqk • still locked"]
    F --> G["Unlock file…"]
    K --> H["File key + passphrase + any required USB verification, or recovery key + recovery passphrase"]
    G --> X["Export readable copy…"]
    H --> X
    X --> I["Restored Invoices.pdf • private local destination"]
```

**The original and export matter.** If a readable `Invoices.pdf` remains in Downloads, locking the copy in the vault cannot protect that original. Check for copies in sync folders, editors, thumbnails, backups and Trash. An exported file stays readable after the vault closes.

In Workspace, **Unlock file…** opens a choice of actions. **Export readable copy…** writes the document outside the vault. **Read privately in Prokyon** displays up to 1 MiB of UTF-8 text for five minutes. **[Open once in Shield…](SHIELD.md#use-a-locked-file-without-exporting-it)** offers a supported tool up to 64 MiB after approval. **[Check recovery](RECOVERY-READINESS.md)** verifies a streaming version 2 `.pqk` of up to 64 MiB of readable content with its independent recovery key and passphrase. These last three actions save no readable file. **Export .pqk…** in the vault pane copies the encrypted archive unchanged.

**Where the default applies.** Linux file transfers in Workspace, **Drive → Encrypt a copy**, [Auto-protect](EXPERIENCE.md#auto-protect) and new notes default to the [archive layer](#post-quantum-file-archives). Locking an individual file in its current folder creates a separate `.pqk` beside it, inside or outside a vault. Standalone archives have no outer vault layer. Missing tools stop the post-quantum action. Classic locks and vault-only saves require a deliberate choice.

### The outer layer — the vault

[Drive](../src/storage.cpp) uses [gocryptfs forward mode](https://nuetzlich.net/gocryptfs/forward_mode_crypto/) through Linux FUSE. The entry in your file manager is a temporary readable view of encrypted storage. Unlocking creates that view. Locking unmounts it. File data is encrypted on writes through the view, so closing a vault does not require encrypting the entire directory again.

For an ordinary vault note, [Open in Prokyon](PRIVATE-VIEW.md) starts a separate five-minute viewer while the vault is closed. It reads notes through a private helper without creating a filesystem mount. The desktop still sees the selected note and its name.

1. **Passphrase.** A fresh vault has a random master key. The passphrase and a 32-byte salt feed scrypt with `N = 131072`, `r = 8`, `p = 1`. The derived key protects the master key in `gocryptfs.conf`. The reader also accepts earlier `N = 65536` configurations. A long, unique passphrase matters because someone who copies the encrypted storage can try guesses offline.
2. **Key separation.** HKDF-SHA-256 derives separate working keys for file content and filenames. The vault passphrase stays on the owner’s computer and reaches the filesystem helper over a pipe.
3. **File contents.** The default [AES-256-GCM](https://csrc.nist.gov/pubs/sp/800/38/d/final) profile uses a fresh random 128-bit IV per encrypted 4 KiB block. New Linux vaults can also use [XChaCha20-Poly1305](CIPHERS.md) with a 192-bit nonce. Both authenticate the block number and file identifier alongside the ciphertext with a 128-bit tag.
4. **Names.** AES-EME transforms names with a per-directory IV. File counts, approximate sizes, directory shape and change times can remain observable. Local labels and saved folder paths can remain readable while locked.

Authentication of an individual block cannot establish the freshness of a whole filesystem. Maintain signed backups and a trusted independent record of which version you expect. See the [upstream threat model](https://nuetzlich.net/gocryptfs/threat_model/).

Existing vaults keep this format. **Vault only**, direct writes through the mount and whole-folder imports use this outer layer. An ordinary document stored this way becomes readable on unlock. Existing files gain no additional protection automatically. The [macOS](../macos/README.md) and [Windows x64](../windows/README.md) previews open the outer vault only. The Windows app and installer were cross-compiled on Linux and still need native testing.

### Classic passphrase locks

Choose **Classic (.age)** for a local copy or **Double lock** for a copy such as `Invoices.pdf.age` in the vault. The [file helper](../filelock/main.go) uses the [binary age format](https://age-encryption.org/v1) with a fresh file key. The passphrase recipient uses scrypt with work factor 18. The format separates the header authentication key from the payload key with HKDF-SHA-256. HMAC-SHA-256 protects the header and ChaCha20-Poly1305 authenticates data in chunks of up to 64 KiB.

The helper decrypts the staged output, checks it against the entire input and verifies the end of both streams. The [desktop](../src/individualfile.cpp) checks file identity, length and digests before publishing. A standalone `.age` copy exposes its outer filename and size. With Double lock, the vault also protects that name while closed. Choose independent passphrases. Reusing one removes much of the benefit.

## Ninefold recovery

Ninefold adds **four pieces of redundancy** to five pieces of encoded data. It helps if part of a backup goes missing. It neither splits the vault password into shares nor requires nine computers.

Suppose a snapshot has nine complete stores and stores 2, 4, 6 and 8 disappear.

| Store 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 |
|:---:|:---:|:---:|:---:|:---:|:---:|:---:|:---:|:---:|
| **Valid** | Lost | **Valid** | Lost | **Valid** | Lost | **Valid** | Lost | **Valid** |

With the matching signed record and private recovery file, stores **1, 3, 5, 7 and 9** can restore the encrypted vault. Lose one more complete store and four remain, too few to rebuild it. The restored vault still asks for its passphrase. Each inner `.pqk` requires one matching `.pqkey` and its passphrase. A classic `.age` lock still needs its file passphrase. Back up the external keys independently.

### What gets checked

1. **Snapshot.** Start with the locked vault’s encrypted tree. A Standard snapshot preserves that tree and signs a record with the local Ed25519 signing key. Ninefold additionally packages the encrypted bytes into [chunks](../src/ninearchive.cpp).
2. **Seal.** Each chunk gets fresh random material. [The storage bridge](../selection/ninefold/ninefold_bridge.hpp) derives separate keys with HKDF-SHA-256, encrypts pages with AES-256-GCM and uses a distinct page nonce under each chunk key. [Libsodium sealed boxes](https://doc.libsodium.org/public-key_cryptography/sealed_boxes) protect the metadata needed to reopen the chunk for its recovery recipient.
3. **Encode.** The [erasure codec](../selection/ninefold/erasure.hpp) turns each stripe into five data and four parity fragments. Each carries a 16-byte truncated HMAC-SHA-256 tag bound to its coordinates. Five verified fragments per stripe are required. Redundancy alone provides no confidentiality guarantee.
4. **Sign and restore.** The [recovery store](../src/recoverystore.cpp) binds the version, encrypted tree fingerprint and recovery records to the signature. Restore verifies the expected signer, reconstructs valid stripes, authenticates the pages and checks the final encrypted tree before accepting the new vault.

**Storage cost.** Nine parts for every five is 1.8× for the coding step. A snapshot also needs authentication tags, padding, names, records and metadata. Physical disk usage can be higher. All nine stores for one desktop version live together on one device. Make an independent offline copy to cover loss of that device.

**Key custody.** The Ninefold `Recovery-….prokyon-key` contains an **unencrypted private recovery key**. Keep it separate from the snapshot on protected offline media. A Standard `Verify-….prokyon-key` contains only a public verification key. Never discard older keys until you have tested every version you intend to retain. [Practice the full restore](RECOVERY-CARD.md).

## Post-quantum file archives

Every new `.pqk` is a streaming archive with two independent access routes. Both routes require the matching key file and its own passphrase. A file key can additionally require [a FIDO2 touch](PORTABLE.md#require-a-usb-security-key) or [verification on either of two enrolled devices](VERIFIED-USB.md). The separate recovery route works without a security key. The weaker credential can determine the practical protection of the whole archive. A batch or Auto-protect session shares two passphrases, but each archive receives fresh keys. During a protected watch, the desktop holds those passphrases in locked memory until you stop watching or lock the vault. The watch cannot start if that memory cannot be locked.

| Component | Role in a new v2 copy |
|---|---|
| Zstandard and AES-256-GCM | Process up to 4 MiB at a time. Use compression only when smaller. Encrypt each extent under a fresh key and nonce and authenticate its description. |
| Five-of-nine encoding | Encode ciphertext and authentication data with redundancy inside **one file**. Losing that file loses every position. |
| [ML-KEM-1024](https://csrc.nist.gov/pubs/fips/203/final) | Establish a separate encapsulated secret for each recipient route. The pinned HPKE implementation combines the KEM with HKDF-SHA-512 and AES-256-GCM. |
| [ML-DSA-87](https://csrc.nist.gov/pubs/fips/204/final) | Sign the generation records so the reader can check the manifest and expected head. |
| [SLH-DSA-SHA2-256s](https://csrc.nist.gov/pubs/fips/205/final) | Sign the issuance policy with a distinct hash-based signing key. The local issuance process controls both signing keys. |
| [Argon2id](https://www.rfc-editor.org/rfc/rfc9106.html#section-7.4) and AES-256-GCM | Protect each `.pqkey` separately using 64 MiB, three passes, four lanes and a fresh 16-byte salt. Each credential binds the archive identity and expected version. |

The writer reopens the staged archive through each credential and checks the complete original bytes. For a vault destination, the [desktop](../src/individualfile.cpp) also reads back the staged encrypted copy through the mount and checks its digest. It saves both keys before publishing the archive. A failure between saves can leave a partial set of files. Check both locations before retrying.

The reader checks the signed footer, frame order and lengths, authentication tags, decompression limits and complete digests. These signatures do not certify a publisher. An entire older archive with its matching credentials can still be valid. Keep a separate record of the latest expected version.

This container and its precise post-quantum delivery profile are experimental. Standardized primitives do not make a file format independently audited, interoperable or FIPS validated. [Streaming format and restore procedure](PORTABLE.md) · [Provider code](../pq/prokyon/providers.py) · [Reader and writer](../pq/prokyon/streaming.py)

## How homomorphic computation fits in

Saving a spreadsheet in the vault encrypts its bytes. A worker cannot add the amounts in those bytes directly. For a supported calculation, the trusted owner must first have access to the numbers. It encrypts them again in a form that supports arithmetic, with fresh keys for that job. This design keeps file keys out of the calculation.

| Example | How the worker calculates | What the owner checks |
|---|---|---|
| [BGV integer selection](NINEFOLD.md) | Compute `right + flag × (left − right)` using encrypted values and an encrypted flag. | For `[7,42,1]` the answer must be exactly `7`. Changing the flag to zero selects `42`. |
| [BGV sum](../pq/fhe/sum.cpp) | Add packed numbers using encrypted rotations and additions. Split each 16-bit value into four digits to keep sums in range. | The integers from 0 through 4,095 must total exactly 8,386,560. |
| [CKKS linear model](COMPUTE.md) | Multiply encrypted quantities by encrypted weights, add the products and include an encrypted bias. | For `2 × 3 + 4 × 5 + 7` the answer must be within 0.000001 of 33. |

The owner repeats the encrypted calculation locally, compares the worker’s response, decrypts its own result and checks the numbers against a plaintext reference. That verification deliberately repeats work. [Measured timings](TIMINGS.md) separate arithmetic, startup and checking. The examples demonstrate specific circuits on a trusted machine. They do not run a language model over arbitrary encrypted files.

## Giving an assistant one answer

The design goal is **least disclosure**. A tool asking for a count should be able to receive an approved count without being able to fetch a file, export a key or authorize another request.

In **Compute preview → Private Compute**, the owner can [total a chosen JSON array](COMPUTE.md#total-a-local-json-file) of 8–4,096 unsigned 16-bit integers or work with 4,096 generated records. File mode authorizes a sum only. A trusted local process reads the selected plaintext. The arithmetic worker receives encrypted inputs. There is no live AI connection.

1. The [assistant interface](../pq/prokyon/broker.py) accepts one of four operation names — count, sum, weighted sum or average. The trusted owner supplies and authenticates the data. An untrusted caller gets a request ID.
2. The owner previews the fields, formula, generation, revision and policy epoch. A request expires after five minutes. Approval binds the request to that input and operation.
3. The trusted side prepares fresh computation keys. [BGV](../pq/fhe/sum.cpp) handles exact counts and sums. [CKKS](../compute/owner.cpp) handles approximate numerical operations. The evaluator gets encrypted inputs. The trusted owner checks the result before displaying a release control.
4. A second, explicit decision releases a scalar to the local session. The broker requires at least eight rows, tracks consumed releases and groups related value queries under one budget. The [desktop example](../pq/tools/desktop_bridge.py) allows one release per session. Selecting a file again starts a new session with new approvals. You can revoke before release. Clearing the screen cannot retract an answer someone has already seen.

Ordinary [Compute jobs](COMPUTE.md) are separate. Their local inputs and results may be plaintext. Their verification includes local computation and assumes a trusted owner machine. Compute does not change file encryption.

### Temporary access for a local program

[Shield](SHIELD.md) runs a supported command-line tool in a Linux sandbox. The program gets a read-only plaintext snapshot of one approved file. It can print sensitive output. Shield requires a new owner decision for each launch. It neither uses FHE nor restricts other applications that already have access to your account.

[Recipient packages](SHARING.md) encrypt a file for one public key. Verify the fingerprint separately. An exported or received plaintext file remains readable after locking. [Resilient](RESILIENT.md) serves a different purpose. It keeps a post-quantum archive inside a backed-up vault and retains a local encrypted copy. A recovery snapshot cannot substitute for the file credentials.

### What an AI agent can still do

| If the agent can… | What to expect |
|---|---|
| Read the encrypted storage directory | It sees encrypted files and some metadata. Write access may allow deletion or replacement. Keep offline versions. |
| Read your open vault | It can read ordinary files and see archive names. A `.pqk` still needs the matching credentials, including any required USB touch or device verification for a hardware-protected file key. A double-locked file still requires its own passphrase. |
| Control your account, editor or keyboard | It may obtain plaintext, approve actions or capture secrets. Use a separate restricted account or sandbox. |
| See the result of a query | It can retain or combine that answer with other information. Review the disclosure itself before approving. |

There is no AI-proof guarantee. The most effective everyday practice is to keep the vault locked during unattended automation and grant tools access only to the specific data they need.
