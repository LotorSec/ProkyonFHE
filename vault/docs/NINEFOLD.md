# Selection with Ninefold recovery

**Looking for a file backup?** Open [Protection and recovery](PROTECTION.md#when-to-choose-ninefold). The switch on the **Compute** page protects one calculation in memory. It creates no backup on disk.

## Prepare a selection job

Use [selection.prokyon](../examples/selection.prokyon) or save these four rows as a plain JSON file with the `.prokyon` extension.

```json
{"selections":[[7,42,1],[10,99,0],[65535,0,1],[15,0,0]]}
```

Each row is `[left, right, flag]`. Use integers from 0 to 65,535 for the first two entries. A flag of `1` chooses the left value and `0` chooses the right. Use 1–32,768 rows and keep the whole file within 2 MiB. Choose a regular file with no symbolic links in its path, outside the hidden ciphertext directory. The input file and the displayed answers are readable. Use non-sensitive examples.

1. Open **Compute → Selection**. Select **Choose job** and choose the example.
2. Turn **Ninefold recovery** on. Choose **Local** to run on the CPU.
3. Select **Run encrypted job**. Check **Verified on this computer** and the four answers `[7, 99, 65535, 0]`. The result panel also reports how many in-memory stores were available.
4. Select **Clear and turn off** to clear the results. The desktop normally remembers the Ninefold preference. You can turn it off for future selection jobs.

The [paired terminal](TERMINAL.md#run-encrypted-jobs) can run the same job. The `prokyon ninefold on` switch controls only this selection path. It does not change snapshot settings or the [post-quantum file format](PORTABLE.md).

## What happens to a row

The owner encrypts both candidate values and the flag. A local worker uses BGV homomorphic encryption to calculate `right + flag × (left − right)` on ciphertext. For `[7,42,1]` that selects `7`. The owner checks the encrypted reply against its own calculation, decrypts the locally verified product and checks every answer against the expected integer.

With Ninefold enabled, the owner first protects each encrypted batch using nine local memory buffers. It authenticates the pieces, reconstructs the batch and compares it with the original encrypted bytes before giving it to the worker. Every stripe needs at least five valid pieces. The job stops if recovery or verification fails.

All nine buffers live on the same computer. A crash or power loss can still end the job. Retain the example file to run it again. For a file you need to recover after losing a device, [back up the vault to separate storage](PROTECTION.md#set-it-up).

## Choosing a device

**Local** uses the CPU. **Auto** also uses the CPU in the [default build](BUILD.md). Experimental CUDA builds can select a compatible GPU automatically for exactly 4,096 rows when local calibration shows a consistent benefit. **Accelerated** requires a compatible CUDA build and device. A failed accelerated run requires a separate retry on **Local**.

[Implementation and verification](../selection/README.md) · [Measured timings](TIMINGS.md) · [Linear model example](COMPUTE.md)
