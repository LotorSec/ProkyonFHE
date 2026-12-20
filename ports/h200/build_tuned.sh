#!/usr/bin/env bash
set -euo pipefail
mkdir -p stock tuned real
git -C cheddar diff --exit-code HEAD
cp -nL cheddar/build/libcheddar.so stock/
python3 -B patch5.py dpx tune tiles ntt32
python3 -B pair5.py
python3 -B wide5.py
cmake --build cheddar/build --target cheddar -j 10
cp -L cheddar/build/libcheddar.so tuned/
python3 -B real5.py
cmake --build cheddar/build --target cheddar -j 8
cp -L cheddar/build/libcheddar.so real/
python3 -B real5.py --restore
