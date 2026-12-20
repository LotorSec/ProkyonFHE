# A100 CKKS activation changes

This bundle compares `base/` and `dev/` on one NVIDIA A100 SXM4 80 GB with CUDA 13.3.73. Each request computes Softmax and LayerNorm independently on the same 32,768 encrypted rows of four values. The input range is [-1, 1] with population variance of at least 0.25. The circuit, polynomial coefficients, CKKS parameters and 60 key switches per pair stayed fixed.

## What changed

- **Transforms.** In `dev/kernels.cu`, each thread handles four residues and combines two butterfly stages in registers. The block still handles 1,024 residues. The two passes now use 256 threads per block and five block barriers in total, down from 512 threads and 16 barriers.
- **Key switching and rescaling.** `dev/switch_pair.inc` reads the diagonal from the original transform and accumulates both output components together. The last forward pass also applies the correction and writes the result directly. The accumulator assumes at most eight products of residues below 60 bits.
- **Pointwise operations.** `dev/point_ops.py` generates fused paths for centering, affine combinations, products and output reconstruction. The combined schedule reduces Softmax launches from 315 to 240 and LayerNorm launches from 137 to 92.
- **Concurrency.** The two graphs read the same inputs and use separate scratch regions. The matched timer submits them on separate streams and waits for both. This requires independent operations. A LayerNorm that consumes the Softmax output would need a different schedule.

## Measurements

The matched clock covers graph submission, GPU evaluation and synchronization with ciphertexts already on the GPU. It excludes setup, graph capture, encoding, encryption, host transfers, decryption and validation.

| Matched comparison | Median | p95 | p99 | Median slowdown vs GPU FP64 |
|---|---:|---:|---:|---:|
| Base | 10.550 ms | 10.564 ms | 10.583 ms | 807.68× |
| Combined, two streams | 4.410 ms | 4.427 ms | 4.433 ms | 337.43× |

The candidate won all 16 timed inputs. All 576 candidate timings fell below 5 ms in the confirmation run. Across 55 correctness cases the largest candidate absolute error was 7.066 × 10⁻⁷ or less. Each process compared encrypted outputs against Microsoft SEAL and decoded results against FP64 references.

A separate same-key screen measured 4.784 ms on one stream and 4.410 ms on two. One of 144 two-stream timings reached 5.391 ms. A 5 ms deadline therefore remains unproven. The original 2× plaintext target remains open. All tests used synthetic data on a trusted host.

## Reproduce or integrate

From a clean bundle root, install the prerequisites in [the A100 guide](base/README.md). Run the bundle wrapper to build matching host and CUDA binaries.

```bash
ARCH=80 bash run.sh build
bash run.sh screen 4
bash run.sh smoke 1
bash run.sh confirm 1
python3 -B verify_results.py .
```

Use `python3 -B verify_results.py evidence` to check the saved records without a GPU. The verifier expects four or more screen runs and the full confirmation records.

Keep the `dev/` host, generator and kernels together. The wrapper builds the candidate with `-DVR_RADIX4=1`, enables `VR_POINT=1` and uses the trailing `1` to set `VR_CONCURRENT=1` for matched timings. Use `bash run.sh confirm 0 serial` for a separate single-stream comparison. The default compile script alone omits the radix-4 flag. Retain `base/` for rollback. Recheck any new GPU or input profile before relying on these timings.
