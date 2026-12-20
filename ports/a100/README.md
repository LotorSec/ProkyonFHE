# ProkyonFHE on the NVIDIA A100

For fused activation kernels, see the [opt-in A100 build](../../performance/gpu/README.md). This directory remains the comparison baseline.

This port contains the Phase 3 CUDA source for two synthetic workloads. It uses fresh test keys. It contains no GPU bootstrapping code.

| Workload | Entry points | What runs |
|---|---|---|
| Packed BGV selection | `active.cpp`, `pg7.cu` | Each request selects between two encrypted columns at 4,096 positions. A separate worker processes ready requests. The owner checks every output coefficient against SEAL and verifies decoded slots. |
| CKKS Softmax and LayerNorm | `engine.hpp`, `kernels.cu`, `spread/act.cpp` | Both functions take the same 32,768 rows of four real values in [−1, 1]. Population variance must be at least 0.25. The client and evaluator share a process. |

Use only synthetic data. The code assumes trusted local inputs. The owner checks and shared-memory transport are for measurement. They provide no production service boundary.

## Build in a fresh copy

Run the commands from this folder on Linux x86-64 with Bash, GCC and G++ with OpenMP, GNU coreutils, CMake, Ninja, tar, curl, Python 3.11 or newer and NumPy. The first command below accommodates recent CMake versions. The dependency build creates a new `build/` directory and checks SHA-256 digests before unpacking sources.

~~~bash
export CMAKE_POLICY_VERSION_MINIMUM=3.5
bash build.sh
bash check-cpu.sh
~~~

The external dependencies are [Microsoft SEAL 4.1.2](https://github.com/microsoft/SEAL/tree/v4.1.2), [Intel HEXL 1.2.4](https://github.com/intel/hexl/tree/v1.2.4) and [Google cpu_features](https://github.com/google/cpu_features/tree/32b49eb5e7809052a28422cfde2f2745fbb0eb76). Their authors retain their respective licenses. For an offline build, set `PROKYON_TARBALLS` to an absolute directory containing the pinned archives named `SEAL.tgz`, `hx.tgz` and `cpu.tgz`. If you have a compatible installation, skip the dependency build and pass the absolute installation prefix to either wrapper as its first argument.

The CPU check compiles in a temporary directory. It tests the selector arithmetic, two-lane encrypted and plaintext services, and three nonlinear fixtures against SEAL and NumPy. It cannot test CUDA graph execution or the shared-memory GPU transforms. The CPU-only selector service requires `VR_CPU_WORKER=1`. Unset it or set it to `0` for the GPU. The active selector prints `backend` in its JSON result. Other switch values are rejected.

## Capture new GPU measurements

Use an A100 with the NVIDIA driver, CUDA toolkit, `nvcc`, CUDA headers and the driver library. Set `CUDA_HOME` if the toolkit is installed outside its default location. The original run used an A100 SXM4 80 GB, CUDA 13.3.73 and GCC 13.3. The service sweep reaches 30 simultaneous requests and has timeouts. Provide ample host CPU capacity. Start from a fresh copy for each run.

~~~bash
ARCH=80 bash capture.sh
python3 -B analyze.py .
~~~

The wrapper records source hashes, builds the CUDA kernels and runs the concurrency sweep, matched service comparisons, 43 primary nonlinear fixtures, 12 additional cases and the longer verification runs. It writes `summary.json` alongside the new records. The second command recalculates that summary. The standard fixture checks use NumPy. The optional archived binary reference is omitted. The optional coefficient-fitting script in `spread/` requires SciPy and may overwrite its output, so run it separately. The build uses the supplied coefficients.

## Where the results came from

The [GPU history](../../results/history/README.md) identifies source archive AZ. This directory retains the final source path, updates project labels and adds the two wrappers and a CPU-only build guard. Generated code, compiled kernels, historical logs and superseded failing variants are omitted. The original input records reproduced the numerical summary in a separate offline check. The [fresh A100 run](../../docs/VERIFICATION.md) passed all 55 activation batches and 84 scaling and comparison trials. The patched selector also passed direct CPU and GPU mode checks.

The resident CKKS clock excludes client preparation and transfer. Its synchronized plaintext control is GPU FP64. The BGV service clock includes encryption, local replay, decryption and verification. The high throughput reported for the A100 required 28 requests in flight. Neither clock predicts the latency of a networked application.
