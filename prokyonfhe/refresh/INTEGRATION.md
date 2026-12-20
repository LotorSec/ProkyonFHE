# Integrating a full-complex refresh into an application

Start with one practical question. Can the application prepare a Cheddar ciphertext, refresh it, then use the result for two more encrypted multiplications? [driver6.cpp](driver6.cpp) is a runnable C++ example of that sequence. Its GoogleTest fixture owns both the test keys and the evaluator. Keep the first integration local and use synthetic inputs throughout.

This release provides the patches, driver and validation code for a fixed Cheddar configuration. A standalone service, a wire protocol and a stable ProkyonFHE C++ ABI are outside its scope.

## 1. Build the example first

Run these commands from the directory containing this guide. Pick a new path without spaces. The build downloads the pinned upstream sources, applies the patches and leaves both shared libraries in the scratch directory.

```bash
work="$HOME/prokyon-refresh-example"
JOBS=8 bash build.sh "$work"
bash run.sh "$work" smoke
cat "$work/smoke-tables/summary.csv"
```

Use Linux x86-64, one visible B300 (compute capability 10.3), an AVX-512F/DQ host, a compatible NVIDIA driver, the CUDA toolkit, GCC and G++, GMP development headers, Git, Ninja, CMake, GNU utilities, Bash and Python 3.12. The [benchmark notes](README.md) give the recorded versions. Keep sufficient memory available for key setup, temporary buffers and the captured graph.

A passing smoke run creates `smoke.passed`. It verifies host transformations and conversion paths in addition to checking all slots. To compare the two implementations with instrumentation disabled, run the full measurement in that same directory.

```bash
bash run.sh "$work" full
python3 -B audit6.py "$work" --tag g12final
head -n 3 "$work/g12final-tables/observations.csv"
```

Read the `refresh_us`, `final_us` and `all3_us` columns in microseconds. The first clock ends after the synchronized graph launch, the second after validation of the final fourth power, and the third after two additional diagnostic comparisons. Only the last two include the client operations.

## 2. Match the input contract

| Property | Driver contract |
|---|---|
| Library and type | Pinned Cheddar, `Ciphertext<uint32_t>` with `BootContext<uint32_t>` |
| Preset | `bootparam_35_stc_first.json`, StC first |
| Ring degree and slots | 65,536 coefficients, 32,768 complex values |
| Default scale | `log_default_scale = 35`, or 2³⁵ nominally. Let the pinned encoder and evaluator manage the actual scale at each level. |
| Input | Direct encryption at level 3, or encryption at level 4 followed by an encrypted square and subtraction of 0.32 to reach level 3 |
| Refresh output | Level 19, with 32,768 slots |
| Downstream checks | Square at level 18, fourth power at level 17 |
| Error criterion | Maximum absolute complex difference below 0.001 across every slot at each checked output |

Check the level with `param_->NPToLevel(x.GetNP())`. Keep the ciphertext, evaluation keys, scale, level, slot layout and context consistent. Copying bytes from another CKKS implementation or editing level metadata cannot convert an incompatible ciphertext. There is no SEAL-to-Cheddar import path here.

## 3. Change the synthetic input

Make a disposable copy of this source directory before building. Inside the `refill` lambda in [driver6.cpp](driver6.cpp), find the loop that begins with `for(int j=0;j<slots/16;j++)`. Replace just that loop with the following deterministic waveform. Leave the following `if(kind==1)` block in place so the direct unit-circle control remains unchanged.

```cpp
for (int k = 0; k < slots; ++k) {
    const double phase = 6.2831853071795864769 *
                         double((k + 17 * idx) % slots) / slots;
    expected.emplace_back(0.35 * std::cos(phase), 0.25 * std::sin(phase));
}
```

The existing driver fills the computed path with this vector, evaluates the encrypted expression and updates the plaintext reference to `z * z - 0.32`. Supply the original values only. Applying that expression yourself would change the test. The direct path separately fills its reference with unit complex numbers. For a second test you can replace the unit-circle generator too, provided you keep its input and reference synchronized.

Build the edited copy into a fresh scratch directory and rerun smoke. The build copies the C++ files once, so edits to the repository after compilation will not affect an existing executable. Keep the logs from custom fixtures separate and rename the plotted input categories when the distribution changes. Inputs with different magnitudes require new precision tests. The sample above is an integration example and has not been run on a B300.

## 4. Move the operation into an existing Cheddar client

Use [link6.py](link6.py) to inspect how the example inherits the compiler and linker settings from Cheddar's `boot_test`. Build an application against the same patched headers and library version. The candidate library is `$work/g11client/libcheddar.so`. The earlier reference is `$work/broad/libcheddar.so`. [scoreB.py](scoreB.py) chooses one per process, sets the corresponding environment from [arms.json](arms.json) and verifies the resolved shared library with `ldd`. Use the `combined` environment before initializing the candidate. The full run also sets `CHEDDAR_HOST7=1`, `CHEDDAR_DECODE=fast` and `CHEDDAR_THREADS=8`.

The test fixture supplies `context_`, `interface_`, `param_`, `EncodeAndEncrypt` and `EncodeConstant`. In an application, supply equivalent objects through your existing Cheddar setup. Start with an ordinary synchronous refresh. The following excerpt assumes those fixture objects and the driver's `sync5()` helper are in scope. It accepts a prepared level-3 ciphertext named `in`.

```cpp
using Word = uint32_t;
using CT = Ciphertext<Word>;
constexpr int slots = 32768;
auto cc = std::dynamic_pointer_cast<BootContext<Word>>(context_);
if (!cc || in.GetNumSlots() != slots || param_->NPToLevel(in.GetNP()) != 3)
    throw std::runtime_error("Expected the configured level-3 CKKS input");

cc->PrepareEvalMod();
cc->PrepareEvalSpecialFFT(slots);
EvkRequest request;
cc->AddRequiredRotations(request, slots);
interface_->PrepareRotationKey(request);
const auto& ev = interface_->GetEvkMap();
sync5();

CT refreshed, square, fourth;
cc->Boot(refreshed, in, ev);
sync5();
if (param_->NPToLevel(refreshed.GetNP()) != 19 ||
    refreshed.GetNumSlots() != slots)
    throw std::runtime_error("Unexpected refresh output");

const auto& key = interface_->GetMultiplicationKey();
cc->HMult(square, refreshed, refreshed, key, true);
cc->HMult(fourth, square, square, key, true);
sync5();
```

For repeated requests, keep preparation outside the loop. Use `refreshed` as the next circuit input if the two squares are unnecessary. During validation, keep both squares and check levels 18 and 17. Decrypt only at the owner boundary. In this local test, `interface_->Decrypt(pt, output)` and `context_->encoder_.Decode(decoded, pt)` recover each tensor for comparison. A remote evaluator would need separate key provisioning, authenticated transport, input validation and a reviewed owner/evaluator boundary.

## 5. Capture the repeated operation

After the synchronous path passes, mirror the capture block in [driver6.cpp](driver6.cpp).

1. Allocate long-lived `in` and `recorded` buffers. Warm up `cc->Boot` and copy its result into `recorded`.
2. Use `gpu::Graph::Capture` to record a refresh into a temporary ciphertext and a `cc->Copy(recorded, tmp)` into the output buffer.
3. For each request, use `cc->Copy(in, fresh)` and confirm both `BxView().data()` and `AxView().data()` still point to the captured storage for each buffer.
4. Call `graph.Launch()`, synchronize and consume the output before overwriting it. Use separate buffers for overlapping work. Rebuild the graph if the backing allocations, context, keys or input contract change.

The published latency measures this captured path. The synchronous example is a correctness checkpoint. The [fresh B300 verification](../../docs/VERIFICATION.md) covered the packaged driver and the corrected wrapper on synthetic data. The standalone integration excerpts and custom waveform are illustrative. The host fast paths include data-dependent fallbacks. Keep production secrets and customer data out of this research harness.
