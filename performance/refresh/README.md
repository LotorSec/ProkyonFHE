# Full-complex CKKS bootstrapping on one B300

The new schedule saved about **119 µs per ciphertext** on both input types. It won every one of the 192 matched comparisons across three pairs of processes. The median is still about **275 µs above 5.895 ms**. Even the fastest observed call, 6.146 ms, missed the target. The test compares two versions of ProkyonFHE built on Cheddar. No competing library ran in this comparison.

## Confirmation results

Times below are in milliseconds. A call refreshes one ciphertext with 32,768 complex slots. The driver waits for the CUDA graph to finish, including its output copy. It never divides by the number of slots. Each row pools 96 timed inputs across three process launches, each with its own key setup.

| Input | Version | Median | p95 | p99 | Worst | Median through all checks |
|---|---|---:|---:|---:|---:|---:|
| Computed | Release | 6.2884 | 6.304 | 6.344 | 6.348 | 30.628 |
| Computed | v7 | **6.1695** | 6.177 | 6.222 | 6.222 | 30.686 |
| Unit circle | Release | 6.2887 | 6.305 | 6.309 | 6.310 | 29.260 |
| Unit circle | v7 | **6.1699** | 6.182 | 6.195 | 6.224 | 29.200 |

The 1.89% reduction applies to the refresh clock. Client latency barely changed. The client clock starts at encoding and includes encryption, input computation when needed, refresh, two subsequent encrypted squares, decryption, decoding and comparison of all three outputs. Both clocks exclude key generation, graph capture, fixture generation and networking. Ten-launch replays use repeated inputs. They are listed separately and excluded from every primary latency above.

We used an [NVIDIA B300 SXM6 AC with a Xeon 6767P](evidence/machine.log), CUDA 13.2.86 and GCC 13.3. The test driver used eight host decoder workers. Release means the combined ProkyonFHE configuration in [arms.json](arms.json). Both libraries use Cheddar commit `ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a`, the same driver and the original `35_stc_first` parameters. The graph uses 1,022 nodes in v7, down from 1,025. Recorded temporary allocation fell from 711 to 691 MiB. This number covers scratch buffers only.

## How the schedule changed

In the original graph, the lift of the second ciphertext component waited for the first. The key product needs only one of those components. [prepare.py](prepare.py) schedules the two chains independently and joins them before resizing the result. A second pair of streams overlaps the two output reductions. We call this combination v0. [queue_options.py](queue_options.py) adds three independent switches.

| Switch | What the evaluator does |
|---|---|
| 1 | Reduces the two components of the key product in parallel |
| 2 | Rescales independent components in separate stream tasks |
| 4 | Creates the first polynomial basis value in its destination and moves ownership, avoiding a device copy |

We tried six schedules on eight inputs per domain. [pick.py](pick.py) selected the schedule whose slower domain had the lowest median. The release was kept as the control. Switch values add together, so v7 includes all three changes on top of v0.

| Initial screen | Computed median (ms) | Unit circle median (ms) |
|---|---:|---:|
| Release | 6.290 | 6.295 |
| v0 | 6.253 | 6.256 |
| v1 | 6.206 | 6.208 |
| v2 | 6.230 | 6.224 |
| v4 | 6.243 | 6.243 |
| v3 | 6.182 | 6.185 |
| v7 | **6.170** | **6.169** |

Confirmation used new indices and alternated which implementation ran first. Three subsequent changes were slower than v7 in a separate eight-input screen. Sharing a key load in one thread block took 6.276 and 6.279 ms, interleaving component blocks took 6.232 and 6.236 ms, and using three nested streams took 6.206 and 6.205 ms. The corresponding v7 medians were 6.169 and 6.172 ms. The paired key variants used only 1,011 graph nodes. Counting launches alone would have selected the wrong implementation.

## Correctness and sample counts

The first input starts with bounded complex numbers and computes an encrypted square minus 0.32. The other directly encrypts points on the complex unit circle. Each enters the refresh at level 3, emerges at level 19 and supports two further encrypted squares at levels 18 and 17. The [driver](driver6.cpp) checks the complex absolute error for every slot after each stage. The threshold is 0.001. The largest recorded error across all three groups was 0.00004002.

| Group | Processes | Synchronized calls |
|---|---:|---:|
| Screen | 7 | 112 |
| Confirmation | 6 | 384 |
| Follow-up | 4 | 64 |
| Total | 17 | 560 |

Each process performed five warmups and reused its keys within that process. Across the 560 calls the driver checked 55,050,240 output slots, counting each of the three checks separately. Inputs repeat across versions. The raw logs retain maxima and timings. The offline checks can verify those records and their hashes, but cannot reproduce the original decryptions or independently establish machine identity.

## Inspect the stored run

Run these commands inside this folder with Python 3.12. No GPU is required.

~~~bash
python3 -B report.py
python3 -B test_report.py
~~~

The verifier regenerates the [summary](tables/summary.csv), [per-call records](tables/observations.csv), [replay records](tables/replays.csv) and [replay summary](tables/replay_summary.csv) from the [original logs](evidence/). The CSV files use microseconds. Percentiles use linear interpolation. [breakdown.json](breakdown.json) contains per-process medians and the full calculation.

## Run on a B300

Use a fresh copy of this directory on Linux x86-64 with one visible B300, AVX-512F/DQ, Bash, GNU tools, Python 3.12, Git, CMake, Ninja, GCC and G++, GMP headers, the CUDA toolkit and a compatible NVIDIA driver. Use a path without spaces. The build fetches pinned dependencies from GitHub. Run on synthetic inputs only. No command provisions or stops a cloud machine.

~~~bash
JOBS=18 bash execute.sh
bash optional.sh
python3 -B audit6.py . --tag screen --tag repeat --tag optionsrun --csv fresh-tables > fresh.audit
~~~

The scripts keep new logs in this folder, separate from the archived evidence. Start clean for each campaign. The script picks the best observed schedule on the current host. To force a separate release-versus-v7 comparison after that build, run the following commands once.

~~~bash
export CHEDDAR_HOST7=1 CHEDDAR_THREADS=8 CHEDDAR_DECODE=fast
python3 -Bu scoreB.py frozen choices.json --select control,v7 --reference control --offset 48100 --count 32 --rounds 3
python3 -B audit6.py . --tag frozen --csv frozen-tables > frozen.audit
~~~

The [offline scheduling checks](offline/README.md) exercise the order of the two forks, including the isolated one-fork variants. Their symbolic model cannot validate CUDA behavior. The unmodified upstream test client is intended for local synthetic tests. This candidate has not undergone independent security validation.
