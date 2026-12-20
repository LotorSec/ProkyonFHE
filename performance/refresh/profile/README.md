# Locating GPU time in the v7 refresh

This optional diagnostic measures seven consecutive intervals in a separate CUDA Graph. It reuses the final v7 arithmetic and kernel objects. Only the diagnostic library and client contain event markers. The original executables, logs and benchmark timers stay intact.

**Verification status.** The diagnostic compiled and linked offline with CUDA 13.2.86 and the B300 sm_103 objects. The loader selected the diagnostic library and the full-complex GoogleTest fixture was present. The event path still needs a hardware run. No stage times are claimed here.

## Use after the primary run

Run [execute.sh](../execute.sh) from a fresh copy of the enclosing refresh directory on a B300. Keep the build in place. Use the same environment, compiler, Ninja, CMake build tree and trusted source directory. The script checks the specific v7 source and preset digests and reads build commands from that tree. It uses the v7 settings even if the latest screen picked a different winner.

From the directory containing execute.sh, choose a new output directory without spaces.

~~~bash
out="$HOME/prokyon-stage-profile"
python3 -B profile/build_profile.py "$PWD" "$out"
python3 -B profile/run_profile.py "$out" --check-only
python3 -B profile/run_profile.py "$out" --count 16
cat "$out/stages.csv"
~~~

The build compiles two separate C++ translation units and relinks the existing CUDA objects. The loader check requires no GPU. The last run uses synthetic inputs, five warmups and 16 timed indices per domain, for 32 instrumented graph launches. It also keeps the original validation and replay checks. The raw log is diagnostic.log. Successful validation produces stages.csv with microsecond intervals per input and domain. The parser checks count, order, finite times, nonnegative durations, coverage of the graph span and the original numerical checks. An existing log blocks a repeat. Use a fresh output directory for another run.

| Interval | Work covered |
|---|---|
| slot_to_coeff | Slot-to-coefficient conversion |
| scale_lift_trace | Scale adjustment, modulus lift, sparse and dense conversions and trace |
| coeff_to_slot | Coefficient-to-slot conversion |
| split_components | Conjugation and separation of real and imaginary inputs |
| paired_evalmod | Both parallel evaluation branches through the join, including the imaginary-unit conversion |
| recombine | Component addition and finalization |
| output_copy | The same copy into the persistent result buffer as the primary graph |

Eight timing-enabled CUDA events are captured as external record nodes on the parent stream. Internal stream forks join before the corresponding boundary. Events are read after the normal synchronization and all output checks, before the next graph launch. No synchronization is added between stages. The paired interval measures elapsed time across both branches together. Its duration cannot identify which branch dominated.

The graph span omits host submission and host synchronization overhead. Event nodes can perturb scheduling. Use these numbers to prioritize work and rerun the untouched primary benchmark to assess speed. Do not pool diagnostic and primary observations. A driver or capture configuration that rejects external event records must be treated as an unsuccessful diagnostic.

To test the format and marker placement without CUDA, run `python3 -B profile/test_profile.py` from the parent directory.
