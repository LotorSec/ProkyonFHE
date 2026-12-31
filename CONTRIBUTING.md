# Contributing to Prokyon

## Vault and desktop

You can help without writing code. [Open an issue](https://github.com/LotorSec/Prokyon-Vault/issues) with one thing you tried, what you expected and where you got stuck. Please use made-up filenames and data. For security concerns, follow the [private reporting instructions](SECURITY.md#reporting-concerns).

- **First use and recovery.** Try the [walkthrough](vault/README.md) and [restore checklist](vault/docs/RECOVERY-CARD.md) with a disposable folder. Tell us where an action, message or color left you unsure what was protected.
- **Hardware coverage.** Try the [CPU build](vault/docs/BUILD.md) on an Intel or AMD computer. Include Linux distribution, CPU model, Qt version, build profile, test results and any skipped cases. Omit computer names, serial numbers, paths and personal data.
- **Code changes.** Run `bash bin/test` from `vault/` after building. Include a regression test and list the profiles you exercised. Changes to file formats should include a recovery and backward-compatibility plan. Use the [timing fixtures](vault/docs/TIMINGS.md) for performance comparisons.

## ProkyonFHE research

A small, reproducible example is the fastest way to help. Start with the [selection interface](prokyonfhe/selector/README.md), [activation interface](prokyonfhe/nonlinear/README.md) or [CUDA build](prokyonfhe/refresh/INTEGRATION.md). For a correctness issue, include the revision, platform, command, a synthetic input and the expected and observed outputs.

## Before a pull request

Run these checks from the repository root with Python 3.10 or newer.

```bash
python3 -B tools/verify.py
python3 -B -m unittest discover -s tests -v
git ls-files -z '*.sh' | xargs -0 -n1 bash -n
```

These checks cover the published data, chart, links and shell syntax. Also run the example or native test for any component you change. Say which hardware you used and which paths you could not exercise.

## Performance changes

Keep the earlier implementation available as a control. Match the input domain, number of occupied slots, precision requirement and downstream work. Record warmups, measured calls, fresh keys, device and host models, dependency versions, thread counts and timing boundaries. Report errors alongside medians and tail latency. For refresh, check both complex components and the two subsequent products.

Keep new results in a separate directory. Avoid overwriting earlier measurements. Use synthetic inputs and strip machine identifiers, paths, keys and tokens before sharing any logs. See [security notes](SECURITY.md) for sensitive reports.

## Check the performance archive

Run these checks from the repository root with Python 3.12 and a C++17 compiler. The [offline verifier](performance/verify.sh) checks the stored CPU and GPU evidence, parser tests, host models and dashboard without a GPU.

```bash
python3.12 -m venv .venv/verification
. .venv/verification/bin/activate
python -m pip install numpy==2.3.5
bash performance/verify.sh
```

When reporting a rerun, include the exact revision and distinguish fresh hardware measurements from replaying a log or running a CPU model. Describe any AI assistance and how you checked the results.
