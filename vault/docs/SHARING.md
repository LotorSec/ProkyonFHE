# Encrypted sharing

Prokyon on Linux can make one encrypted package for one recipient. Sharing is local. You choose how to deliver the package and independently check who holds the key.

## Receive a file for the first time

1. Open **Encrypted sharing → Create keys**. Choose a private folder you own. Use a unique passphrase with at least 15 characters.
2. Back up `Prokyon-private.identity` and its passphrase separately. Losing either can permanently lock you out of past packages.
3. Give the sender **only `Prokyon-public.txt`**. Confirm the entire displayed SHA-256 fingerprint over a separate trusted channel. To see it again, select the public file in Send. The fingerprint covers the canonical public key followed by one LF.
4. In **Receive**, choose the package, your private identity and a private local folder. Enter the identity passphrase. Prokyon saves a readable file ending in `.received`. Check the sender and expected type before renaming or opening it. This copy stays readable when the vault locks.

## Send a file

Select a file on your computer or in an open workspace vault and choose sharing. You can also pick a local file directly in **Send**. Choose the recipient's public text file. Compare the fingerprint, check the profile, and choose the destination. Send only the new `.share.age` file. Tell the recipient the file type separately.

A vault file streams to the helper through a pinned descriptor. Prokyon creates no intermediate readable export. Source files stay in place. Packages have random names and contain the exact file bytes, including any embedded metadata. Size, filesystem timestamps and the delivery channel may reveal information. Decrypted copies and already delivered packages cannot be recalled. Public-key encryption alone does not authenticate a sender.

## Format and recovery without Prokyon

The pinned [age v1.4.0 library](https://pkg.go.dev/filippo.io/age@v1.4.0) generates native hybrid ML-KEM-768 + X25519 identities. Send also supports a single classic X25519 key, labeled separately. The identity file is an encrypted age identity protected by the library's scrypt profile. The public file contains a single native recipient line. No account or key server is involved. The normal passphrase-based file unlock feature handles a different age recipient type.

To recover with the upstream age v1.4.0 command, use a new private directory and enter the identity passphrase at the prompt. Replace the input paths with your copies. Only use the recovered file after a successful exit.

```sh
umask 077
folder=$(mktemp -d) &&
age -d -i /path/Prokyon-private.identity -o "$folder/recovered" /path/package.share.age &&
printf 'Recovered in %s\n' "$folder"
```

The desktop uses unnamed staging files on supported local Linux filesystems and publishes without replacing existing names. It rereads both input and output against the helper's stream digests. Only the recipient can test decryption. Key creation tests opening the encrypted identity before publishing it and then the public file. An interruption between the two publications may leave just the encrypted identity. Keep it, create another pair in a fresh folder and distribute only a complete verified pair's public file. Locking cancels pending work before publication. An operation already committing may finish. Desktop attempt limits cannot prevent offline guesses against a copied identity. Qt, Go and the OS may retain memory copies.

## Verification

Build the current helper as described in [filelock](../filelock/README.md). From the vault directory, run the Qt tests and the optional interoperability check with a trusted upstream age executable.

```sh
ctest --test-dir build/cpu -R '^(sharing|individualfile)_tests$' --output-on-failure
python3 -I -B filelock/share_interop.py build/age-file /path/to/age
```

The tests use temporary fixtures. The CLI and helper use the same age library. This demonstrates functional compatibility and does not constitute independent security validation.
