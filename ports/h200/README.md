# H200 refresh implementation

Use this port to build the Hopper version of ProkyonFHE on top of [Cheddar](https://github.com/scale-snu/cheddar-fhe/tree/ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a). It targets CUDA `sm_90` and provides separate full-complex and real-only paths. The B300 implementation uses a different build, schedule and host conversion path. Keep their libraries and measurements separate.

## Start with the full-complex library

From this directory, choose a new scratch path without spaces. Use an H200 on Linux with the NVIDIA driver, CUDA 13.2, a compatible GCC/G++ toolchain, CMake, Ninja, GMP development headers, Git, Bash, GNU utilities and Python 3.10 or later. The build fetches the pinned sources from GitHub. It runs a short, instrumented check using synthetic inputs on the GPU.

```bash
work="$HOME/prokyon-h200"
bash build.sh "$work"
cd "$work"
export CHEDDAR_DECODE=fast CHEDDAR_THREADS=8 COMPLEX5=1
python3 -B cycle_trials.py example cheddar_arms.json \
  --select swide --reference swide --count 8 --rounds 1 --offset 700
```

Look for `example.json` and `example_00_swide.log`. Use a different tag for every new run. Each launch checks the upstream commit, parameter file and loaded shared library. The first run uses both complex components, including nonzero imaginary values. The full client driver requires both its domain marker and wall-clock records.

## Use the code in an existing Cheddar client

- The patched headers are in `$work/cheddar/include`. The candidate shared library for complex data is `$work/scratch/libcheddar.so`. [cycle_link.py](cycle_link.py) shows how to reuse the upstream test's compilation and link settings. The separate library under `sreal/` is restricted to known-real inputs.
- [cheddar_arms.json](cheddar_arms.json) defines each runtime configuration. The `swide` configuration sets `VR5_SCRATCH=2`, `VR5_TILE=2`, `VR5_GS=3` and `VR5_HOIST=128`. Apply the settings before initializing the library. The launcher sets the shared library search path separately for each child process and verifies the selected file. Use separate processes for separate configurations.
- In [cycle_driver.cpp](cycle_driver.cpp), follow `Testbed32` to initialize the boot context, prepare evaluation and rotation keys, populate the input, and call `cc->Boot`. The example captures the refresh and copy into `gpu::Graph`, then reuses fixed input and output addresses. Capture a fresh graph when the context, keys or storage change.
- The main preset is `35_stc_first`. It has a nominal 2³⁵ scale and 32,768 complex slots. A directly encrypted input enters at level 3. The computed path encrypts at level 4, squares once and subtracts 0.32. Both paths refresh to level 19, then square twice to reach levels 18 and 17. The full client checks the complex error across all three outputs against a strict 0.001 limit.
- For custom synthetic fixtures edit [vectors.inc](vectors.inc) before building. The driver tiles sixteen-value fixtures over the full ciphertext. [cycle5.py](cycle5.py) regenerates the cycle driver and its launcher. Change the generator or [cheddar_driver.cpp](cheddar_driver.cpp) for lasting edits to the example.

**Known-real specialization.** The `srwide` configuration selects `sreal/libcheddar.so` and explicitly declares `VR5_REAL_ONLY=1`. Use it only when every imaginary component is known to be zero and the application only consumes the real output. The evaluator cannot infer that condition from an encrypted message. Use `swide` when in doubt.

## Validate the port

For a CPU-only check, start from this source directory and run in a separate copy. This exercises the arithmetic and scheduling tests, driver generation, timing parser and native GMP conversion using the pinned fixtures.

```bash
tmp=$(mktemp -d)
cp -R . "$tmp/h200"
(cd "$tmp/h200" && bash run_host.sh)
```

To rerun the longer optimized sequence, invoke `bash reproduce.sh` in another clean copy on an H200. It builds its own control and performs both known-real and complex trials. The historical computed complex median was 12.650 ms for `swide` versus 13.764 ms for `stockfast` on the same GPU. The 9.665 ms computed result belongs exclusively to the real-only path. These clocks measure one graph refresh, output copy and synchronization. The `W5` rows from the cycle driver record the longer client timings.

The release updates the cycle linker and generator to emit the `cycle5` executable expected by the complex launcher. Offline tests and the CPU decoder ran during packaging. The [fresh H200 run](../../docs/VERIFICATION.md) passed 60 refreshes, including full-complex and known-real inputs. This single-host example uses synthetic data and local test keys. It provides no remote key boundary or independent security assessment.

See the [kernel notes](CUDA_VARIANTS.md) and [Cheddar MIT notice](CHEDDAR-LICENSE.txt). The upstream code and fixtures in `offline/` are retained for reproducibility.
