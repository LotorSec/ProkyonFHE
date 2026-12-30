# Local BGV selection and Ninefold

[Run the example](../docs/NINEFOLD.md) · [Build on Linux](../docs/BUILD.md) · [Timings](../docs/TIMINGS.md) · [Recover files](../docs/PROTECTION.md)

**Compute → Selection** evaluates an encrypted choice for each row. The **Ninefold recovery** preference adds a local check of each encrypted request before dispatch. The linear CKKS worker, SSH transport and vault backup settings are separate.

## Origin and scope

- Ninefold codec, tables and bridge © 2026 LotorSec, [MIT](../LICENSE). The [bridge](ninefold/ninefold_bridge.hpp) handles independent pages in parallel, authenticates each fragment and reports the minimum valid fragment count across stripes.
- The [packed owner](packed/owner.hpp), frame36, fold and width code derive from [ProkyonFHE](../../README.md#prokyonfhe) under its [MIT license](../licenses/ProkyonFHE.txt) and retain the [Ninefold Compute contributors’ MIT notice](../licenses/selector-MIT.txt). The desktop fixes the wide profile, local transport and public-key mode at build time.
- See the [Microsoft SEAL license](../licenses/SEAL-MIT.txt) and [notices](../licenses/SEAL-NOTICE.txt). The [optional CUDA evaluator](cuda/README.md) embeds the public evaluation kernel from the ProkyonFHE A100 port.

## Request and verification

The [owner](owner.cpp) runs once per job with a 120-second deadline. It forks the local evaluator before reading the job or generating keys. The child closes standard input and output. Its public context setup overlaps owner preparation. With Ninefold enabled, each of four diagnostic batches and every data batch follows these steps.

1. The owner uses Microsoft SEAL 4.1.2 to encrypt three columns of up to 4,096 choices. Three 73,792-byte frames form a 221,376-byte request. Plaintext, the secret key and Ninefold state stay with the owner.
2. The owner creates a fresh in-memory snapshot. OpenSSL supplies randomness, key derivation, AES-256-GCM and fragment authentication. The bridge accepts 1–299,008 bytes. One request occupies 12 pages and 192 stripes. The nine 49,152-byte buffers use **442,368 bytes** in total. Three packing lanes work on disjoint page ranges with separate OpenSSL contexts.
3. The owner checks available fragments, requires five valid pieces per stripe, verifies redundancy, authenticates each page and compares every restored byte with the encrypted input. Only then does it send the restored frames to the evaluator.
4. The owner repeats the encrypted calculation and compares the entire reply before decrypting its own product. It checks the decoded values including padding and requires a successful worker exit. The first diagnostic also checks that an altered reply is rejected before decryption.

Run this standalone CPU example from `vault/` after building. It prints the results in plaintext. Use generated inputs only.

```bash
python3 -c 'import json,sys; print(json.dumps(dict(path=sys.argv[1],ninefold=True)))' \
  "$PWD/examples/selection.prokyon" | build/cpu/prokyon-select --pipe
```

Look for `"verified":true`, `"backend":"bgv-cpu"`, `"stores":9` and `"values":[7,99,65535,0]`. The `timingNs` fields include overlapping work. Use `owner` for the total measured inside the owner process. Startup outside that timer, output serialization and desktop rendering add to elapsed time.

## Reproduce desktop timings

The optional [desktop benchmark](../bin/benchmark-selection) uses isolated temporary homes and the Qt Quick offscreen software renderer. From `vault/` after the default CPU build, run the following commands.

```bash
cmake --build build/cpu --target selection-bench
out=$(mktemp -d)
python3 bin/benchmark-selection "$PWD/build/cpu" "$out/cpu"
printf 'Summary in %s/cpu/summary.json\n' "$out"
```

The default benchmark rotates the order of three paths for the same 4,096 choices.

| Path | What it measures |
|---|---|
| `direct` | BGV selection without the extra memory recovery step |
| `serial` | BGV selection with serial Ninefold protection |
| `lanes` | BGV selection with parallel Ninefold protection |

For a like-for-like optimization comparison, use `serial` and `lanes`. Each trial has five warmups and 102 retained jobs per path. The benchmark runs three trials. Each job starts a fresh owner and evaluator. The test checks the selected backend, every answer, the verification flag and the visible result panel. Raw JSONL includes warmups with negative pair indices.

`verified_ui` includes owner startup, file input, four diagnostics, optional recovery, evaluation, replay, process exit, JSON response and desktop acceptance. `end_to_end` adds the next offscreen frame. Application launch, hardware detection, file selection and physical display scanout are outside both measurements. The output directory includes local paths and system details. Review it before sharing.

An older trusted owner can be compared using `--owner-control /absolute/path/to/prokyon-select`. For linear CPU comparisons use `--linear-control /path/to/previous/bin` with the previous compute owner and worker together. The test fixtures, serial control and benchmark program are excluded from installation.

## Experimental CUDA calibration

The default CPU build requires no NVIDIA driver or toolkit. A CUDA build additionally supports `--probe`, `--pipe --gpu` and `--pipe --auto-gpu`. The last option is a desktop routing hint for exactly one full 4,096-row batch. The desktop checks calibration before sending that hint. The standalone helper does not read calibration files. Explicit acceleration requires Ninefold. A failure or timeout ends the job.

On a separate CUDA build with a compatible device, the benchmark’s `--gpu` option compares protected CPU and CUDA jobs. [Auto selection](../src/calibration.h) requires a matching selector binary, CPU profile, packing lanes, device description and CUDA driver profile. The median and p95 must each improve by more than 5% for both desktop timings in all three trials, with at least 101 retained samples per trial. Missing or incomplete evidence leaves Auto on CPU.

A calibration receipt belongs at `share/prokyon-personal/selection-profile.json` under the installation prefix. It must be a regular file of at most 16 KiB, owned by your account, with one hard link, permissions 0600 or 0400 and no symlinks in the path. A changed selector requires new calibration. The receipt guides performance only. It never disables verification or tracks background load.

## Validation limits

The [selection tests](../tests/selection.py) cover boundary sizes through 32,768 rows, restricted CPU sets, damage, loss of four or five stores and changed replies. [Cancellation tests](../tests/selection_cancel.py) exercise interruption and retry. Fault injection exists only in the test executable. This assumes a trusted owner and installation. The nine buffers are temporary and share one machine. These tests provide no evidence of persistent recovery after device loss or independent cryptographic validation.
