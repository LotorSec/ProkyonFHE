# Security and intended use

## Vault desktop preview

The [Linux](vault/README.md), [Apple silicon](vault/macos/README.md) and [Windows x64](vault/windows/README.md) previews are in development. The Windows preview is unsigned and awaits native testing. Keep independent offline backups and practice a restore with disposable data. Review the [trust boundaries](vault/docs/ENCRYPTION.md#what-an-ai-agent-can-still-do) before using automation around a vault. On Linux, a tool running as you can read ordinary files through an unlocked mount. [Shield](vault/docs/SHIELD.md) limits only the process it starts. On all three platforms, readable originals and exports remain accessible after locking. Neither a locked folder nor a signed snapshot can prevent someone with write access from deleting data.

There has been no independent professional security audit of this preview. Please keep reports private and identify the affected feature, build profile and revision. Do not attach real documents, recovery files or credentials.

## ProkyonFHE research

The [performance builds](performance/README.md) are opt-in. The CPU variant changes how independent random generator output blocks are computed and scheduled. Byte comparisons on fixed fixtures cover compatibility only. The B300 diagnostic and fused split have yet to run on hardware. Keep sensitive inputs out of all three test paths.

This alpha is intended for local development with synthetic inputs. It has not undergone an independent security review. The included accuracy checks measure numerical correctness on the inputs tested. They do not establish confidentiality, authenticity or resistance to side channels.

## Trust boundaries

- The Python caller and the owner process handle plaintext. The examples return decrypted, checked results. Input files, redirected output and process logs can contain clear data.
- The selector worker operates on encrypted choices. Local process separation demonstrates a division of work on one trusted host. This release does not provide an authenticated remote service, a sandbox for untrusted code or a key management service.
- The GPU drivers perform setup, evaluation and validation on the benchmark machine. Use a trusted host. Keep private data and keys out of benchmark submissions.

## Reporting concerns

Use GitHub's private vulnerability reporting option if available. Otherwise, ask the maintainer for a private contact channel without disclosing sensitive details in a public issue. Include the affected revision and component. Never send real keys, credentials or private inputs.
