# ProkyonFHE CUDA variants for Cheddar 1.1.0

Use a disposable checkout of [Cheddar](https://github.com/scale-snu/cheddar-fhe/tree/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a) at commit `ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a`. Put the scripts one directory above `cheddar/`. Save the unmodified shared library before rebuilding. Run the same test executable against each library, with the same input distribution, preset, graph mode, hardware, and warmup count.

## Reproduce a combined tuned build

Run in an environment with CUDA 13.2 and an sm_90 GPU after preparing a Release build of Cheddar.

```sh
python3 -B test_patch5.py
nvcc -O3 -arch=sm_90 check_dpx5.cu -o check_dpx5
./check_dpx5
mkdir -p stock tuned
git -C cheddar diff --exit-code HEAD && cp -nL cheddar/build/libcheddar.so stock/
python3 -B patch5.py dpx ntt32 tune tiles
python3 -B wide5.py
python3 -B pair5.py
cmake --build cheddar/build --target boot_test -j 8
cp -L cheddar/build/libcheddar.so tuned/
git -C cheddar diff --check
```

Select the library with `LD_LIBRARY_PATH` in each process. Confirm the loaded path with `ldd` before using timings. Restart the process for each setting. The default runtime settings retain upstream scheduling except for the compile-time DPX and NTT changes.

| Feature | Control | Scope |
| --- | --- | --- |
| dpx | compile time | Exact 32-bit modular correction using unsigned add-min on sm_90 and later for primes below 2³¹ |
| ntt32 | compile time | Batch 32 independent columns instead of 16 during the slow-stride phase at degree 65,536 |
| tune | `VR5_ELEM`, `VR5_HOIST` | Threads per block, 64, 128, or 256 each. Both default to 256 |
| tune | `VR5_STREAMS` | Maximum streams per parallel section, 1–4, default 4 |
| tiles | `VR5_TILE` | Base-conversion matrix multiply tile, 0–7, default 0 |
| wide5.py | `VR5_GS` | 0 upstream. 1, 2, 3 enable a 32-lane direct producer for up to 2, 4, 8 giant steps respectively |
| pair5.py | `VR5_PAIR` | 0 upstream. 1 schedules the real and imaginary EvalMod components in parallel where the code path exists |

Base-conversion tiles use four thread rows. Choices 0–5 use (columns, limbs per thread) of (64, 3), (32, 3), (32, 2), (64, 2), (32, 4), and (64, 4), respectively. Choices 6 and 7 use 32 and 64 columns respectively, with two limbs for at most eight outputs, three up to twelve outputs, and four above that.

For individual feature measurements restore optional overlays first, then select a subset of features with `patch5.py` and rebuild. To return to stock source use the following sequence.

```sh
python3 -B wide5.py --restore
python3 -B pair5.py --restore
python3 -B patch5.py stock
git -C cheddar diff --stat
```

## Interpretation

The Python tests check arithmetic and indexing. The standalone CUDA test exercises 134,217,728 input cases for both add-min operations. Neither test measures encrypted refresh. Check every timed refresh against its input after decryption and verify both post-refresh multiplication steps. Reject failed runs and disclose the failure count. Use fresh paired trials for confirmation after choosing a configuration. Report the library as a Cheddar derivative and separate the score for each preset and graph mode. These comparisons do not independently validate security or establish absolute performance.
