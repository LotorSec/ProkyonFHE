# B300 scheduling proposal for the full-complex refresh

The final B300 implementation submits the lift of Bx, then the lift of Ax, then the sparse-to-dense key product. The product only needs Ax. Later, the Bx accumulation delays both output conversions even though Ax is already ready.

This proposal uses the existing CUDA stream pool. The first fork places the Bx transform chain on one stream and the Ax chain plus key product on another. After the join, the parent resizes the result exactly once. The second fork runs accumulation and ModDown on Bx alongside ModDown on Ax. All shared buffers stay owned by the parent through both joins. This avoids reusing the in-place input buffers while a stream still needs them.

The ten high-level operation calls become two groups of parallel chains with lengths 3 and 4, then 2 and 1. The longest chain spans six operation groups. Those groups have different costs, and concurrent kernels can compete for memory bandwidth or increase scratch use. This count does not predict the time saved. The two forks together were later tested as v0 in the [B300 screening run](../README.md). The separate one-fork variants here have only been checked offline.

## Build the overlay

First run the ProkyonFHE B300 build through the final candidate in a dedicated working directory. Keep that directory intact. Use the same CUDA, GCC, Ninja and Python environment for this overlay. Use absolute paths without spaces. The overlay reads the compiler database and Ninja linkage commands of the trusted build, compiles a replacement BootContext object, then relinks the matching shared library under a new path. It does not modify the original build. Each run directory refers back to that build.

~~~bash
work="$HOME/prokyon-refresh-example"
run="$HOME/prokyon-lift-trial"
python3 -B prepare.py "$work" "$run" --ablate
python3 -B verify.py "$run"
~~~

The baseline points to the frozen g11client implementation, using its combined settings. The both variant enables both forks. The optional lift and down variants isolate the two forks. Omit --ablate to build just the combined variant. The overlay is restricted to 32-bit words, degree 65,536, 48 Q primes at maximum level, 12 auxiliary primes and sparse secret encapsulation. All other configurations retain the original path.

## Verify on one B300

~~~bash
bash paired.sh "$run" smoke
bash paired.sh "$run" screen
bash paired.sh "$run" full
cat "$run/lift_full-tables/summary.csv"
~~~

Smoke enables the original host checks for every variant. Screen rotates the order of the available variants across four blocks with eight measured input indices each. Full compares the baseline with the combined schedule under the original four-block, 64-index protocol. Each index includes computed and direct input. Full provides 256 synchronized refresh measurements per domain per variant. Use the full run for the primary comparison and report both p95 values as well as the medians. Require all 32,768 complex slots to stay within 0.001 after refresh and both downstream products. The graph output copy, checks, timers, source of inputs, CUDA kernels and evaluation parameters are unchanged.

## Offline validation scope

All three variants compiled and linked using the existing CUDA 13.2.86 sm_103 objects, GCC 14.2.0 and the final patched Cheddar checkout. The offline verifier checked each selected library with ldd, enumerated the precise GoogleTest fixture, compared operation arguments and fork boundaries, and evaluated all 105 legal interleavings in a symbolic model of the ten operation groups. It cannot detect device-level races, insufficient graph scratch memory or runtime regressions. Only a hardware run can establish numerical correctness and performance.
