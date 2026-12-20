# Optional B300 real and imaginary split

**Unmeasured prototype.** The published timings use the prior path. This directory stays outside the normal build. The patch leaves the conjugation, CKKS parameters, EvalMod branches and validation checks intact.

Immediately after `HConj`, the new CUDA kernel loads the main and conjugate coefficients once. It computes their sum and multiplies the conjugate-minus-main difference by the same imaginary unit as Cheddar. It writes the latter back to the conjugate buffer. This replaces three elementwise launches with one on the existing stream. The branch requires two-component ciphertexts with matching scales and slot counts and no auxiliary primes. Other layouts use the previous path.

## Run in a disposable refresh checkout

Use the pinned B300 toolchain and synthetic inputs only. From the refresh root, complete the primary `bash execute.sh` run once. Keep the build directory, Ninja files, source tree, dependencies and original libraries in place. Choose a fresh output directory each time.

```bash
python3 -B next/check_split.py
python3 -B next/paired.py ../split-run
```

Append `--build-only` to stop after compilation, linking and library checks. No GPU trial runs in that mode. The runner copies the two changed sources, reuses the original compilation commands and links the replacement objects into `candidate/libcheddar.so` in the output directory. The original `parallel/libcheddar.so` remains the v7 control. The output directory links to the original checkout and control. Keep those available for a rerun.

Both arms use the v7 settings in `choices.json`, the original executable, and copies of the unchanged `scoreB.py` loader and `audit6.py` validator. The runner enables `PROKYON_FUSE_SPLIT=1` in its subprocesses. Only the candidate contains this option. The loader checks the selected library path and the runner verifies both SHA-256 digests and requires the fused branch's graph capture marker exclusively in candidate logs.

1. **Preflight** uses a separate pair of processes and `PROKYON_SPLIT_PREFLIGHT=1`. During the candidate’s initial uncaptured bootstrap, the original sequence and fused kernel receive identical ciphertext inputs. The check compares every word in both components of both output ciphertexts before capture. A mismatch or missing success marker stops the trial. Discard all `splitcheck` timings.
2. **Paired trial** removes the preflight flag, alternates process order across four rounds and uses fresh keys and the same deterministic plaintexts per pair. Each arm gets 64 inputs from each of two domains per round, or 512 measured 32,768-slot full-complex graph runs. Both downstream squares remain required. The checks and capture markers run outside graph replay.
3. Accept results only with `splitpair.ok`. Review `splitpair.audit`, `splitpair-tables/`, the raw logs, `arms.json`, `libraries.json` and `candidate/commands.json`. Report the domains separately. Retain the v7 control if the candidate fails validation or delivers no consistent improvement.

## Evidence and limits

Both edited translation units compiled for SM 103 and the shared library linked. The driver listed its test cases. The C++17 host model checked 262,144 coefficient pairs for each of 32-bit and 64-bit words. It executes the generated kernel body with simulated thread indices and host arithmetic against direct modular formulas.

GPU preflight, graph capture, numerical checks and performance remain unverified. Host tests alone cannot establish GPU memory ordering or timing.
