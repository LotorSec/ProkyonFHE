#!/usr/bin/env bash
set -euo pipefail
python3 -B -m unittest discover
python3 -B cheddar_output_times.py --test
cd offline
PYTHONPATH=.. python3 -B generate_host_test.py
g++ -O3 -std=c++17 -DUSE_GMP -pthread local.cpp -lgmp -o host_compare
./host_compare
