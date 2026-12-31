# Prokyon Shield on Linux

Shield starts one local command-line tool with a read-only copy of one file. A self-contained local AI tool can use the same workflow. **Shield denies access until you select Allow once.** That decision covers a single run inside Shield. Applications started elsewhere retain their existing access, including access to an unlocked vault.

## Try it

1. In the workspace, select one file in either pane and click the shield icon. You can also open **Shield** from the sidebar and use **Choose file**. Start with an ordinary text file up to 64 MiB.
2. Keep **Word count** for the first run. Review the file, executable and time limit. You have 60 seconds from opening the first picker or selecting a workspace file to click **Allow once**. Changing tools keeps the original deadline. **Clear** cancels the selection immediately.
3. Read the number of lines, words and bytes. The name `/input/document` is the copy inside Shield. The tool sees the contents in plaintext. Output and displayed paths clear after 60 seconds or when you select **Clear**.
4. Select **Stop** during a run to revoke access. Closing Shield or locking Prokyon with **Ctrl+L** cancels pending requests, stops the tool and clears the view. Emergency lockdown also prevents new requests until you leave lockdown. To run again, choose a file and approve again, even if the last run failed.

A custom tool must be a native Linux x86-64 command-line executable owned by you or the system. It receives one argument, `/input/document`, and no interactive input. Use a trusted, self-contained tool that works without a network, shell, model directory or helper programs. Desktop applications, scripts and cloud assistants are unsupported. A tool can print the contents of the file. Only use it if that disclosure on your screen is acceptable.

## Use a locked file without exporting it

Choose the Shield action for one locked `.pqk` or passphrase-protected `.age` file and complete the unlock prompts. Prokyon authenticates the contents before offering Shield a sealed memory file of up to 64 MiB. The encrypted original stays in place. This workflow saves no readable copy to a host folder. **Choose file** in the regular Shield panel reads the selected bytes as they are, including ciphertext if you select an encrypted file there.

Review the label under **Unlocked · Read-only**. You have 60 seconds from the handoff to choose a tool or keep **Word count** and select **Allow once**. Unlocking alone gives the tool no access. Changing tools keeps the same snapshot and deadline. The file picker is hidden for this request. Use **Clear** to discard it before choosing a different file.

Closing the panel, locking Prokyon, entering lockdown or letting the request expire releases the pending snapshot. Even if a run fails or you cancel it, the next run requires a fresh unlock and approval. The approved tool sees the plaintext, which may also appear in its output.

## What the grant covers

- **Selection.** The app checks the executable, including the default word counter, at selection and again at approval. For ordinary file selections it also checks the input's identity, size and modification timestamps twice. Symlinks, multiply linked input files, hidden input paths and recognized recovery key names are excluded from the ordinary picker. The owner decides whether the selected contents are appropriate. There is no classification of arbitrary secrets.
- **Single version.** For an ordinary file, the app copies it to a bounded, sealed Linux memory file and rechecks the source. For a locked file, Shield checks the size and seals on the supplied memory file and holds its own read-only descriptor. The displayed label is never opened as a path. Approval consumes either selection before launch. The child gets one read-only snapshot. Subsequent edits stay outside the grant. The app never hands the child an open vault directory or vault credentials.
- **Isolated launch.** [Bubblewrap](https://github.com/containers/bubblewrap) creates a separate mount tree with private namespaces and a new session. The program receives its executable, the single input, read-only system runtimes under `/usr/lib` and `/usr/lib64` where present, and a private 16 MiB temporary filesystem. The real home directory, device tree, desktop session bus, clipboard, host process list and inherited application descriptors are excluded. System runtime directories must be trusted and free of private data.
- **Process restrictions.** A [libseccomp](https://github.com/seccomp/libseccomp) filter blocks socket creation, asynchronous io_uring operations, process creation outside the thread group, and a set of process-inspection and kernel-management calls. Threads are allowed. The address-space limit is at most 1 GiB. Preparation and execution share one desktop timer of 30 seconds, 2 minutes or 5 minutes. There is no free-form command line, reusable grant or automatic network fallback.
- **Output.** Access ends when the tool exits. The separate 60-second display timer grants no further access. Prokyon displays at most 8 KiB of UTF-8 standard output from a successful run as plain text. It discards standard error, failed output and oversized results. The tool can supply misleading or sensitive text. A successful exit does not verify the calculation.

## Scope and limits

Shield is a local desktop preview. It relies on the host kernel, the installed runtime, the owner session and the selected tool. It does not encrypt computation, protect against a compromised desktop, attest a tool, or provide an independent security audit. It cannot take back information already displayed. Operating-system swap, desktop portal history, screen capture and copies held by the graphical toolkit remain outside the guarantee. No configuration here changes a browser, VPN, or other application's access.

## Build and check

Follow the [Linux build guide](BUILD.md) with libseccomp development files (2.5 or newer). Use a regular account with unprivileged user namespaces, seccomp, sealed memory files, `openat2`, `close_range` with close-on-exec support and a root-owned, non-setuid `/usr/bin/bwrap` supporting `--ro-bind-fd`, `--ro-bind-data`, `--disable-userns` and `--seccomp`. The reference run used Bubblewrap 0.13.1 and libseccomp 2.6.2. The default example uses `/usr/bin/wc`.

Without libseccomp at build time, Shield stays disabled. If sandbox setup or a tool fails, Prokyon reports failure without retrying outside the sandbox. Do not relax machine-wide isolation settings to enable this preview.

From the vault source directory, after building, run

```sh
QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software LIBGL_ALWAYS_SOFTWARE=1 \
  ctest --test-dir build/cpu --verbose -R '^shield_tests$'
```

Check the QtTest totals for skipped cases. The integration checks use disposable files, a mounted gocryptfs test vault and a real child. They cover the approved read, read-only input, neighboring files, environment and descriptor isolation, denied socket creation, bounded output, changed files and tools, repeat attempts, cancellation, lockdown, expiry and the desktop approval path. Synthetic memory files exercise the handoff, seal and size checks, independent file positions and release on cancellation. These tests verify behavior on the tested host only.
