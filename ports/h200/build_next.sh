#!/usr/bin/env bash
set -euo pipefail
mkdir -p scratch sreal
python3 -B client5.py
python3 -B scratch5.py
cmake --build cheddar/build --target cheddar -j 8
cp -L cheddar/build/libcheddar.so scratch/
python3 -B real5.py
cmake --build cheddar/build --target cheddar -j 8
cp -L cheddar/build/libcheddar.so sreal/
python3 -B real5.py --restore
