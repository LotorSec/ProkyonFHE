#!/usr/bin/env bash
set -euo pipefail
mkdir -p layout layoutreal
python3 -B layout5.py
cmake --build cheddar/build --target cheddar -j 8
cp -L cheddar/build/libcheddar.so layout/
python3 -B real5.py
cmake --build cheddar/build --target cheddar -j 8
cp -L cheddar/build/libcheddar.so layoutreal/
python3 -B real5.py --restore
