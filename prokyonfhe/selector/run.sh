#!/usr/bin/env bash
# Create all generated files in a separate, new directory.
set -euo pipefail
if [[ $# != 2 || ( $1 != smoke && $1 != paired ) ]]; then
  echo 'Usage: bash run.sh {smoke|paired} /new/output/directory' >&2
  exit 2
fi
export OPENBLAS_NUM_THREADS=1 OMP_NUM_THREADS=1 MKL_NUM_THREADS=1
unset PYTHONOPTIMIZE
mode=$1
src=$(cd "$(dirname "$0")" && pwd)
python3 -B - "$mode" <<'PY'
import os, sys
import numpy
allowed = sorted(os.sched_getaffinity(0))
if len(allowed) < 3:
    sys.exit("The selector needs three available logical CPUs.")
if sys.argv[1] == "paired" and allowed[:9] != list(range(9)):
    sys.exit("Paired trials require CPU IDs 0 through 8. Use smoke for a smaller run.")
PY
mkdir -m 700 -- "$2"
out=$(realpath "$2")
if [[ -z "${PREFIX:-}" ]]; then
  bash "$src/../nonlinear/deps.sh" "$out/build"
  PREFIX="$out/build/deps"
fi
prefix=$(realpath "$PREFIX")
upstream=${SEAL_SOURCE:-"$(dirname "$prefix")/SEAL-4.1.2"}
seal=$(realpath "$upstream/native/src/seal/util")
if [[ ! -f "$prefix/lib/libseal-4.1.a" || ! -f "$seal/rns.cpp" || ! -f "$seal/rlwe.cpp" ]]; then
  echo 'Expected static SEAL 4.1.2 in PREFIX and unpacked SEAL sources under SEAL_SOURCE.' >&2
  exit 1
fi
cp "$src"/*.{py,cpp,hpp} "$src"/{LICENSE,SEAL-LICENSE.txt} "$out/"
cd "$out"
mkdir bin
opt=(-std=c++17 -O3 -march=native -DNDEBUG -pthread -Wall -Wextra
     -isystem "$prefix/include/SEAL-4.1" -isystem "$prefix/include" -isystem "$prefix/include/cpu_features")
libs=(-L"$prefix/lib" -lseal-4.1 -lhexl -lcpu_features -lzstd)
python3 -B buffered.py "$seal/rlwe.cpp"
python3 -B decode.py "$seal/rns.cpp"
python3 -B fold.py
python3 -B width.py
python3 -B owner.py
for test in compare.cpp bin/compare_width.cpp; do
  c++ "${opt[@]}" -iquote bin "$test" "${libs[@]}" -o bin/compare_stream
  bin/compare_stream
done
for unit in early.cpp bin/{buffered,decode,fold,width,owner}.cpp; do
  name=$(basename "$unit" .cpp)
  extra=()
  if [[ $name == decode || $name == fold ]]; then extra+=(-ffp-contract=off); fi
  c++ "${opt[@]}" -I. "${extra[@]}" -c "$unit" -o "bin/$name.o"
done
c++ "${opt[@]}" -ffp-contract=off -DVR_CROSSCHECK -c bin/fold.cpp -o bin/test.o
link() {
  c++ "${opt[@]}" "bin/$2.o" "bin/$3.o" "bin/$4.o" "${libs[@]}" -o "bin/packed_$1"
}
link test early test buffered
link decode_reads early decode buffered
link fold early fold buffered
link owner owner fold width
sha256sum bin/packed_{decode_reads,owner} > executables.sha256
python3 -B smoke.py packed_owner
python3 -B check_selector.py
if [[ $mode == paired ]]; then
  python3 -B paired.py
fi
printf 'Selector %s passed. Files in %s\n' "$mode" "$out"
