# Compute with encrypted numbers

[Build on Linux](BUILD.md) · [Selection and Ninefold](NINEFOLD.md) · [Timings](TIMINGS.md) · [Terminal guide](TERMINAL.md#run-encrypted-jobs)

**Compute** lets a worker calculate an answer from encrypted numbers. The desktop reads a small job file, encrypts the numbers with fresh keys and checks the worker’s answer before showing it. A vault can stay locked throughout the example.

| Choose | Example | Arithmetic |
|---|---|---|
| **Linear model** | Multiply each quantity by its weight, add the products and add a fixed amount | CKKS, approximate |
| **[Selection](NINEFOLD.md)** | Use a private flag to pick one of two values in each row | BGV, exact integers |

The `.prokyon` job is **plain JSON**. Anyone who can open it can read the inputs. The desktop and standalone programs show plaintext answers. Use the sample files or other non-sensitive numbers. Keep private documents out of this preview.

For a different workflow, the optional [Compute preview](ENCRYPTION.md#giving-an-assistant-one-answer) demonstrates separate calculation and release approvals using generated records. An ordinary Compute job displays its verified result directly.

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
