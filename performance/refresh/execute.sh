#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
export LC_ALL=C ARCH=103 JOBS=${JOBS:-14} CMAKE_POLICY_VERSION_MINIMUM=3.5
export CHEDDAR_HOST7=1 CHEDDAR_THREADS=8 CHEDDAR_DECODE=fast
unset PYTHONOPTIMIZE
ulimit -c 0
if [[ ! -f g11client/libcheddar.so ]];then
  { date -u; nvidia-smi --query-gpu=name,compute_cap,driver_version --format=csv;nvcc --version;grep -m1 'model name' /proc/cpuinfo; g++ --version | head -1; } > machine.log
  grep -q 'B300.*10.3' machine.log
  grep -qw avx512dq /proc/cpuinfo
  # Use the release's pinned sources and identical transformations. Compile
  # after the last patch group so there is just one CUDA build.
  sed '/^cmake --build /d' cheddar_build.sh >configure.sh
  bash configure.sh
  sed -n '/^function check_sources()/,/^python3 -B patches\/finish.py/p' build.sh |sed -e '/^cmake --build /d' -e '/^python3 -B link6.py/d' -e '/^mkdir broad/d' -e '/^cp -L /d' >patches.sh
  bash -eu -o pipefail patches.sh
  cmake --build cheddar/build --target boot_test -j "$JOBS"
  echo '1445bc851163c2635242b2ccd4d3022dd388d3a6dbb7d0b6368602f68ae1581d  cheddar/build/unittest/bootparam_35_stc_first.json' |sha256sum -c -
  python3 -B link6.py
  mkdir g11client
  cp -L cheddar/build/libcheddar.so g11client/
fi
if [[ ! -e choices.json ]];then python3 -B variant.py;fi
sha256sum driver6.cpp cheddar/build/prokyon_refresh choices.json {g11client,parallel}/libcheddar.so >hashes.txt
echo "Testing the release and parallel scheduling options"
if [[ ! -f screen.json ]];then
  python3 -Bu scoreB.py screen choices.json --reference control --offset 48000 --count 8 --rounds 1
fi
python3 -B audit6.py . --tag screen >screen.audit
python3 -B pick.py
tag=repeat
name=$(cat pick.txt)
if [[ ! -f repeat.json ]];then
  python3 -Bu scoreB.py "$tag" choices.json --select control,"$name" --reference control --offset 48100 --count 32 --rounds 3
fi
python3 -B audit6.py . --tag repeat >repeat.audit
touch verified.ok
