#!/usr/bin/env bash
# Rebuild just the two frozen B300 implementations in a fresh private tree.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
work=${1:?Pass a new scratch directory}
export LC_ALL=C ARCH=103 JOBS=${JOBS:-8} CMAKE_POLICY_VERSION_MINIMUM=3.5
unset PYTHONOPTIMIZE
for tool in python3 cmake git g++ ninja nvidia-smi nvcc sha256sum; do command -v "$tool" >/dev/null; done
nvidia-smi --query-gpu=name,compute_cap --format=csv | grep -q 'B300.*10.3'
for feature in avx512f avx512dq; do grep -qw "$feature" /proc/cpuinfo; done
mkdir -m 700 -- "$work"
cp -R "$src/patches" "$src"/*.{py,cpp,inc,json} "$work/"
cd "$work"
{
  date -u
  nvidia-smi --query-gpu=name,compute_cap,memory.total,driver_version --format=csv
  nvcc --version
  grep -m1 'model name' /proc/cpuinfo
  g++ --version
  python3 --version
} > machine.log
bash "$src/cheddar_build.sh"
printf '%s  %s\n' 1445bc851163c2635242b2ccd4d3022dd388d3a6dbb7d0b6368602f68ae1581d cheddar/build/unittest/bootparam_35_stc_first.json | sha256sum -c -

# Recreate the reference library. Patch ordering matters. Stop on source drift.
function check_sources() {
  local digest
  digest=$(cd cheddar; find src include -type f -print0 | sort -z | xargs -0 sha256sum | sha256sum)
  echo "$digest" | tee "$1.sha256"
  test "$digest" = "$2  -"
}
function patch_group() {
  local name
  for name in "$@";do python3 -B "patches/$name.py";done
}
patch_group client5
python3 -B patches/patch5.py dpx ntt32 tune tiles
patch_group wide5 pair5 scratch5 graph6
python3 -B patches/ntt6.py splittable
patch_group relin6 matrix6
python3 -B patches/v8ntt6.py all v8
patch_group mirror6 rotate6 post6 vector6 panel6 flat6 pack6 poly6 plan6
python3 -B patches/cache6.py keep
patch_group reduce6 digit6
check_sources control 3e172b2dab430559a43aac9d035d1a550b9f34fad1a012d896ca4fd11ef6ccfa
cmake --build cheddar/build --target cheddar -j "$JOBS"
python3 -B link6.py
patch_group fastrot join7 joinlong7 nest7 split7 fastntt fold7 dispatch7 twin7 layout7 row7 high7
check_sources reference 28a8206c295b205ed0bbcfba0f41796cab857bca6865c0098b2db390c9222fa6
cmake --build cheddar/build --target cheddar -j "$JOBS"
mkdir broad g11client
cp -L cheddar/build/libcheddar.so broad/

# Keep the reference library intact and rebuild the candidate only.
python3 -B patches/finish.py
cmake --build cheddar/build --target cheddar -j "$JOBS"
cp -L cheddar/build/libcheddar.so g11client/
sha256sum broad/libcheddar.so g11client/libcheddar.so cheddar/build/prokyon_refresh arms.json > build.sha256
