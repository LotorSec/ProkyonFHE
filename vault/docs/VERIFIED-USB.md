# Verified USB keys and a spare on Linux

**Experimental. Use a disposable file first.** The [post-quantum file lock](PORTABLE.md) can require verification on a USB security key, such as a fingerprint check. Enroll two separate keys when creating the archive. Either key then works with the file key and its passphrase. Store the spare separately.

| To open the same `.pqk` | What to bring |
| --- | --- |
| Normal use | The matching `.pqkey`, its file passphrase and **one** enrolled security key with working built-in verification |
| Offline recovery | The matching `.recovery.pqkey` and its different recovery passphrase. Both security keys can be disconnected. |

**Anyone with the recovery file and its passphrase can read the archive.** Move the recovery file offline and store its passphrase separately. The [vault recovery card](RECOVERY-CARD.md) describes the additional steps to restore an enclosing vault. Restoring a vault backup alone cannot replace a lost file credential.

## Enroll and test both keys

1. Set up verification on two trusted USB FIDO2 devices using their own tools. Each needs configured built-in user verification and WebAuthn PRF via CTAP2 `hmac-secret`. Prokyon accepts no device PIN. A key that requires typing a PIN on the computer cannot complete this flow. Keep the device's security settings enabled.
2. Connect only the main key. Start a manual post-quantum lock for one test document. Choose verified USB protection with a spare and explicitly confirm enrollment. Choose a file passphrase and a different recovery passphrase. Keep both safe.
3. Verify on the main key when prompted for registration and protection. At the swap prompt unplug it, wait a moment with both disconnected, then insert the spare. Verify on the spare for registration, protection and readback. Leave it connected until the next swap prompt.
4. Disconnect the spare, wait a moment, reconnect the main key and verify again. Each swap allows 45 seconds. The helper opens the complete staged archive separately with the spare, main and recovery credentials and compares each result with the original. A cancelled prompt, incompatible device or failed comparison stops publication. Keep the original.
5. Restart Prokyon. Restore the test document once with each security key by itself, then with both disconnected using the recovery file and its passphrase. Use separate empty destinations and compare all three restored copies with the original. Ordinary restores leave readable files behind. Repeat from a backup on a different offline computer before relying on recovery.

If a device is lost, use the surviving key or offline recovery. Create a new archive with fresh credentials and verify all three routes. Previously distributed copies retain their original credentials. There is no remote revocation or in-place replacement.

## Compatibility and implementation

The [streaming archive](PORTABLE.md#streaming-layout-version-2) and recovery credential remain version 2. Only the file key uses version 4. A version 2 reader can still use the recovery route. Existing version 3 keys retain their experimental presence-only policy and reject verified assertions. The helper chooses the key version once and never switches policies on failure.

- The [credential writer](../pq/prokyon/portable.py) uses the existing Argon2id and AES-256-GCM passphrase layer. Its authenticated prefix is ASCII `Prokyon-Key`, bytes `00 04`, a 16-byte salt and a 12-byte nonce. This layer authenticates before a restore can contact hardware. The encrypted payload is a canonical CBOR array of two entries, main then spare. Each entry contains its public credential record, fresh 32-byte PRF input, fresh 12-byte nonce and AES-256-GCM ciphertext with tag. The 32-byte PRF result for that credential protects the same owner receipt. Each inner encryption authenticates the prefix followed by ASCII `main` or `spare`. The complete key file must fit in 4,096 bytes.
- The [local provider](../pq/prokyon/touch.py) uses the [python-fido2 client](https://developers.yubico.com/python-fido2/API_Documentation/autoapi/fido2/client/index.html) and [server checks](https://developers.yubico.com/python-fido2/API_Documentation/autoapi/fido2/server/index.html) in the same helper. The relying party is `prokyon.invalid`. No web service participates. Registration requires user verification. A fresh signed assertion must match the challenge, exact origin, relying party and credential public key, and report both presence and verification. The provider rejects [backup-eligible or backed-up credentials](https://www.w3.org/TR/webauthn-3/#sctn-credential-backup). During ordinary restore the [WebAuthn PRF extension](https://www.w3.org/TR/webauthn-3/#prf-extension) selects the input for the matching credential. During enrollment each readback permits only its own credential.
- The helper observes a disconnect between devices, excludes the main credential when registering the spare, and requires different credential IDs and public keys. These checks rely on compliant hardware. They cannot independently prove physical device identity, who verified, or the exact verification method. There is no manufacturer attestation policy. A trusted computer and trusted security keys are required.
- A recovery rehearsal accepts only a version 2 credential with an authenticated recovery role. It rejects an owner key even with a correct file passphrase. Version 1 compatibility remains available through ordinary restore.

## What has been tested

The [provider tests](../pq/tests/test_touch.py) exercise the real Python FIDO2 client, server and PRF adapter with simulated authenticators and transport. The [streaming tests](../pq/tests/test_streaming.py) exercise the recovery role through the desktop helper protocol with anonymous memory output. From `vault/pq` run the following command.

```sh
.venv/bin/python -B -m pytest -q tests/test_touch.py tests/test_streaming.py tests/test_portable.py
```

Physical device compatibility and independent implementation review remain outstanding. A hardware trial should include two separate devices, a PIN-only key, refusal of the same key as its own spare, cancellation at each swap, restart, previous credential versions and offline recovery with both keys absent. Use disposable data and keep independent backups.
