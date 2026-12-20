#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
python3 -B run/paired_cpu.py run "${1:-new-trials}" control/bin/packed_owner fast/bin/packed_owner run/bin/clear_timed --rounds 12 --requests 2800 --seed 1503000
python3 -B run/paired_cpu.py verify "${1:-new-trials}"
