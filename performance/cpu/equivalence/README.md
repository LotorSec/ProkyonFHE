# BGV byte-for-byte test

Run this check on x86-64 Linux from a shell with GCC, binutils and Python 3. Give the script the release's static SEAL + HEXL installation prefix and the candidate wrapper object from the same build as the measured selector.

```sh
bash check.sh /path/to/deps /path/to/parallel.o
```

Both executables use the same test object and stock SEAL 4.1.2 archive. The candidate also links the wrapper object with `-Wl,--wrap=blake2xb`. The verifier checks the linked call from SEAL's refill routine in each executable with `objdump`. A call to the wrapper can still fall back to the stock implementation, so use the wrapper's own path checks to establish which instructions ran.

The test uses synthetic 4,096-slot BGV inputs. Eight distinct deterministic test contexts select the first or second column using zero, one, alternating and mixed packed masks. Each context runs public-key and symmetric encryption separately. The test checks all decrypted slots against the expected selection, then compares the public keys, serialized input ciphertexts, unrelinearized results, decoded values and direct PRNG bytes across executables. Split and single reads are compared at offsets around the 4,096-byte refill boundary.

The fixture cannot load external data or keys. The repeatable factory exists only in the separate test binary and must never be linked into the worker. No private keys are serialized. Generated outputs live in a temporary directory for this check alone. The recorded digest covers the direct stream followed by the eight output groups in the order listed in `verify.py`. This checks implementation compatibility on the stated cases. It provides no independent security assessment or performance measurement.
