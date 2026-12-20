# Packed selection with BGV

The [opt-in CPU selector](../../performance/cpu/README.md) provides a separate, faster build for synthetic tests and a stock SEAL comparison.

Imagine two columns of unsigned 16-bit values and a column of flags. Each flag chooses the corresponding value from the left column when it is 1 and the right column when it is 0. The owner encrypts all three columns. A local worker evaluates the choices in batches of 4,096. **One selection is one output value.** A request contains 4,096 selections.

The owner also replays the computation locally, compares the entire worker reply with that replay, and decrypts its own verified ciphertext. A separate plaintext reference checks every result. The replay has a cost, and we include it in the request latency.

## Make your first selection

From the repository root, build and test the native worker once. Choose a new directory for the build. You can use it again for any number of inputs.

~~~bash
bash prokyonfhe/selector/run.sh smoke /tmp/selector-smoke
python3 prokyonfhe/selector/selector.py --build /tmp/selector-smoke prokyonfhe/selector/example.csv
~~~

The [four sample rows](example.csv) illustrate both choices and the full unsigned integer range.

| Left | Right | Flag | Decrypted selection |
|---:|---:|---:|---:|
| 7 | 42 | 1 | 7 |
| 10 | 99 | 0 | 99 |
| 65535 | 0 | 1 | 65535 |
| 15 | 0 | 0 | 0 |

For your own input, save a UTF-8 CSV with the exact header `left,right,flag`. Supply decimal integers between 0 and 65535 in the first two columns and 0 or 1 in the third. Use a file path or a single dash to read standard input. The CLI writes one CSV column named `selected`, in input order. Redirect the output only when you want to save the decrypted values.

~~~bash
printf 'left,right,flag\n20,75,1\n20,75,0\n' | python3 /tmp/selector-smoke/selector.py -
~~~

If you are calling from Python, the same native worker accepts any iterable of triples. The import below assumes the package is installed or you are running from the repository root.

~~~python
from prokyonfhe import select_rows

rows = [(7, 42, 1), (10, 99, 0)]
answers = select_rows(rows, build="/tmp/selector-smoke")
assert answers == [7, 99]
~~~

The API rejects invalid triples with `ValueError`, including noninteger values and out-of-range flags. An empty iterable returns an empty list. A missing binary, a failed computation or an incorrect result raises an exception. There is no plaintext fallback. For troubleshooting, check that the `build` argument names the output directory containing `bin/packed_owner` and that you have three accessible logical CPUs.

### Where your data goes

The Python adapter packs rows into batches of 4,096 and zero-pads the final batch. Each session accepts up to 64 batches. Larger inputs start another session automatically. The native owner runs four diagnostic batches, encrypts the supplied rows, sends ciphertexts to the local worker, verifies its reply, and decrypts the replay. Python reads the decrypted output, checks it independently and discards the padding.

The clear input and output travel between Python and the native owner through local pipes. The worker closes its copies of those descriptors before processing queries. The adapter writes no payload or key files. The CSV you supply and any output you redirect remain plaintext. Run these examples locally and use nonsensitive data. This example demonstrates how to use the software with your own rows. It does not provide remote isolation or a production service.

## Build requirements and checks

The test compares generated coefficient and stream output with Microsoft SEAL, checks the conversion path against the original and runs four executables. Each processes four warmups, 20 measured requests with the same session key and one request with a new key. A deliberately altered reply must be rejected before decryption. The [API test](check_selector.py) also checks CSV input, invalid data and an 8,193-row input that spans three encrypted batches.

Use Linux on little-endian x86-64, with three available logical CPUs for the smoke test. The benchmark host used GCC 14, Python 3.12, NumPy 2.3.5 and an AMD EPYC 9V74 with AVX-512. Install Bash, GNU coreutils, a C++17 compiler, CMake, Ninja, curl, tar, gzip, util-linux, zstd development headers and Python with NumPy. Compilation uses the local machine's instruction set.

The [shared dependency builder](../nonlinear/deps.sh) checks pinned source archives and builds Microsoft SEAL 4.1.2, Intel HEXL 1.2.4 and Google cpu_features. It uses network access unless PROKYON_TARBALLS points to a directory with the three matching archives. To reuse the build from the smoke run for the paired measurement, run the following command on an otherwise idle host with CPU IDs 0 through 8 available.

~~~bash
PREFIX=/tmp/selector-smoke/build/deps \
  bash prokyonfhe/selector/run.sh paired /tmp/selector-paired
~~~

An existing static dependency installation can also be supplied through PREFIX. By default the script expects the unpacked SEAL-4.1.2 source directory beside the prefix. Set SEAL_SOURCE to its absolute path for a different layout. The build checks the upstream sources by hash, then applies the benchmark changes to temporary copies. Installed sources and libraries stay untouched.

## Read the measurements

The paired command uses synthetic input only. It repeats the smoke checks and compares the previous worker, `packed_decode_reads`, with `packed_owner`. The latter combines a profile-specific conversion, grouped bit counts, and comparison directly against the shared reply.

- Each of 12 pairs alternates the order of the two implementations. Three clients use adjacent groups of logical CPUs (0–2, 3–5 and 6–8). Each client has its own keys and inputs. The same input streams feed both implementations within a pair.
- Each client sends 2,800 timed requests after four warmups. One implementation returns 34,406,400 timed values per round and 412,876,800 across all 12. The synthetic data seeds make the inputs repeatable. Keys and ciphertexts are generated afresh.
- The primary rate, `warm_wall`, starts just before the common release signal and ends after all client processes exit. It includes request gaps, file I/O and plaintext checks. It excludes key setup, warmups, fixture generation and the post-run digest check.
- The `launch_wall` clock adds process startup, key setup and warmups. Both clocks count only timed selections. The narrower `first_to_last` window runs from the earliest timed preparation to the last verified decode.
- Request latency covers input preparation through verified decode and excludes the independent plaintext comparison. The script pools client latencies within each round, then reports medians across rounds.

Look in `results.json` for the paired medians, minimum synchronized rate, win count and individual rounds. The `trials/` directory contains per-request CSV records, logs and digests. Each synchronization rate is in selections per second. Request latencies are in microseconds.

The recorded synchronized median was **11.234 million selections/s**, up from 10.136 million on the previous worker. The slowest optimized round reached 10.683 million. Those measurements belong to the original host and build. This release renames runtime options and stream helper types, so executable fingerprints can differ.

## Scope and credit

This study uses synthetic data, a fixed BGV configuration, public-key encryption, one request in flight per client, shared memory and a local process boundary. The degree is 4,096 and the plaintext modulus is 65,537. The code selects the stock SEAL tc128 profile. There is no network or bootstrapping step. The measurements establish functional checks on the tested inputs only. This research code includes specialized variable-time routines and has no independent security review.

The original selector's [MIT notice](LICENSE) and [Microsoft SEAL notice](SEAL-LICENSE.txt) are preserved. The generators in this directory work with [Microsoft SEAL](https://github.com/microsoft/SEAL/tree/v4.1.2). Both implementations link against [Intel HEXL](https://github.com/intel/hexl/tree/v1.2.4) and [Google cpu_features](https://github.com/google/cpu_features).
