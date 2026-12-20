#!/usr/bin/env bash
set -euo pipefail
# Isolate the unmodified GPU backend plus the identical optional host decoder.
test ! -e baseline
mkdir baseline
git clone -q --local --no-hardlinks cheddar baseline/cheddar
for dep in rmm spdlog json gtest; do
  mkdir -p baseline/deps
  ln -s "$PWD/deps/$dep" "baseline/deps/$dep"
done
python3 -B client5.py --root baseline/cheddar
(cd baseline && JOBS=10 bash ../cheddar_build.sh)
mkdir -p stockfast
cp -L baseline/cheddar/build/libcheddar.so stockfast/
