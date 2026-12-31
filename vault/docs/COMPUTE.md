# Compute with encrypted numbers

[Build on Linux](BUILD.md) · [Selection and Ninefold](NINEFOLD.md) · [Timings](TIMINGS.md) · [Terminal guide](TERMINAL.md#run-encrypted-jobs)

**Compute** lets a worker calculate an answer from encrypted numbers. The desktop reads a small job file, encrypts the numbers with fresh keys and checks the worker’s answer before showing it. A vault can stay locked throughout the example.

| Choose | Example | Arithmetic |
|---|---|---|
| **Linear model** | Multiply each quantity by its weight, add the products and add a fixed amount | CKKS, approximate |
| **[Selection](NINEFOLD.md)** | Use a private flag to pick one of two values in each row | BGV, exact integers |

The `.prokyon` job is **plain JSON**. Anyone who can open it can read the inputs. The desktop and standalone programs show plaintext answers. Use the sample files or other non-sensitive numbers. Keep private documents out of this preview.

The optional [Compute preview](ENCRYPTION.md#giving-an-assistant-one-answer) offers separate calculation and release approvals for a local integer file or a generated example. An ordinary Compute job displays its verified result directly.

## Total a local JSON file

Use the [Linux CPU build with PQ support](BUILD.md). Save this example as `numbers.json` in a regular file with no symbolic links in its path.

```json
[12, 7, 23, 8, 4, 17, 20, 9]
```

1. Open **Compute preview** and choose **Private Compute** → **Choose file for encrypted sum**. Select the file. The trusted local owner reads the plaintext and encrypts a temporary copy. The original remains unchanged and readable.
2. Review the filename, row count, operation, recipient and expiry. The sum covers every integer in this copy. Changes to the original after import have no effect on the request.
3. Choose **Approve calculation** to run the encrypted sum. The local owner verifies the worker's output and holds the answer. **Revoke request** discards this session.
4. Choose **Release on this device** to display the total once. For this file the result is **100**. **Clear result** closes the file session.

The file must be a single UTF-8 JSON array with 8–4,096 integers, each between 0 and 65,535 inclusive. The maximum file size is 512 KiB. Decimal fractions, exponents, booleans, quoted numbers, objects and nested arrays are rejected. The generated example also supports counts, weighted sums and averages.

The request and answer share a five-minute window. Approval and release do not extend it. Leaving the page, switching to Standard, locking or enabling lockdown clears the file session. Reopening a file creates a new session with fresh approval decisions. Clearing a result cannot retract copies or prevent another person from reading it on screen.

The [owner bridge](../pq/tools/desktop_bridge.py) uses a read-only selection and the [broker](../pq/prokyon/broker.py) rechecks the authenticated copy before release. The [CPU BGV worker](../pq/fhe/sum.cpp) receives ciphertext and evaluation keys. The trusted owner repeats the encrypted calculation, compares the returned bytes, decrypts its own result and checks the total against the inputs. The desktop requires the bridge and native helper pinned by the build. If either check or evaluation fails, it withholds the answer. There is no plaintext fallback, remote worker or AI connection for file totals.

Use non-sensitive test data on a trusted computer. The local owner handles plaintext in memory. The release limit applies to one session and the app cannot guarantee secure erasure of process memory or temporary files.

## Prepare a linear job

Use [linear.prokyon](../examples/linear.prokyon) or save this JSON in a regular file with the same extension.

```json
{
  "weights": [3, 5],
  "bias": 7,
  "inputs": [[2, 4], [0, 2], [7, 1], [20, 10]]
}
```

1. In **Compute** (Ctrl+I from Drive), select **Linear model** and **Choose job**.
2. Choose the file. Leave **Remote** and **GPU** off for local CPU execution.
3. Press **Run encrypted job**. Look for **Verified on this computer** and values close to `[33, 17, 33, 117]`. The first row gives `2 × 3 + 4 × 5 + 7 = 33`.
4. Select **Clear and turn off** when finished. The input file stays on disk.

Use 1–8 weights and 1–8,192 input rows. Each row must have one number per weight. Every number, including the bias, must be finite and between −100 and 100 inclusive. Use the three fields shown above and keep the file within 2 MiB. Avoid symbolic links throughout its path and keep it outside the hidden ciphertext directory.

### Run the same example without the desktop

From `vault/` after building, run the local owner with its matching worker in the same build directory.

```bash
build/cpu/prokyon-compute -- examples/linear.prokyon
```

The JSON reply includes `verified`, `values` and `maxError`. A standalone run does not update the desktop. For synchronized results, use [the paired terminal commands](TERMINAL.md#run-encrypted-jobs).

### What verification means

The [owner](../compute/owner.cpp) encrypts the inputs, weights and bias, then computes its own copy of the encrypted result. It compares the [worker](../compute/worker.cpp) reply byte for byte with that local result. Only a match allows decryption of the owner’s copy. The owner also checks every decoded value against the local plaintext calculation. Each absolute error must be below `0.000001`.

That repeated calculation has a measurable cost. The workflow assumes a trusted owner computer. A successful run establishes agreement for this job. It cannot establish that either machine is safe to use with personal data.

## A second Linux computer

The optional **Remote** control applies to linear jobs only. It expects a trusted Linux host with a matching `.local/bin/prokyon-worker` and an existing SSH setup with a verified host key and noninteractive login. The desktop asks you to review the destination before sending. The standalone equivalent accepts `--ssh USER@HOST` before `--`. It sends the job immediately without a desktop confirmation.

The remote worker receives encrypted columns and a public header. The file path, plaintext and secret key stay with the owner. SSH endpoints, timing, request size and model dimensions can still reveal information. Use only non-sensitive test jobs with a host you control. The [CPU test suite](BUILD.md) does not exercise a live SSH destination.
