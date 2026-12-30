#!/usr/bin/env bash
# ProkyonFHE contributors, MIT. See ../licenses/ProkyonFHE.txt.
# Build the dependencies in a fresh directory.
set -euo pipefail
# Pinned cpu_features uses a pre-3.5 policy range. CMake 4 needs a policy floor.
export CMAKE_POLICY_VERSION_MINIMUM="${CMAKE_POLICY_VERSION_MINIMUM:-3.5}"
cd "$(dirname "$0")"
directory="${1:-build}"
mkdir -m 700 "$directory"
cd "$directory"
prefix="$PWD/deps"
export CMAKE_PREFIX_PATH="$prefix"
fetch(){
  if [[ -n "${PROKYON_TARBALLS:-}" ]]; then
    cp "$PROKYON_TARBALLS/$1" "$1"
  else
    curl --fail --location --proto '=https' --retry 2 --max-time 120 "$2" -o "$1"
  fi
  printf '%s  %s\n' "$3" "$1" | sha256sum -c -
  tar -xzf "$1"
}
build(){
  cmake -G Ninja -S "$1" -B "$2" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_POSITION_INDEPENDENT_CODE=ON "${@:3}"
  cmake --build "$2" --parallel "${JOBS:-4}"
  cmake --install "$2"
}
fetch SEAL.tgz https://codeload.github.com/microsoft/SEAL/tar.gz/refs/tags/v4.1.2 acc2a1a127a85d1e1ffcca3ffd148f736e665df6d6b072df0e42fff64795a13c
# Cross-vendor default. Native HEXL builds stay on the machine that built them.
hexl=OFF
seal_flags=("-DCMAKE_CXX_FLAGS=-march=x86-64 -mtune=generic")
case "${PROKYON_CPU:-portable}" in
  portable) ;;
  native)
    fetch cpu.tgz https://codeload.github.com/google/cpu_features/tar.gz/32b49eb5e7809052a28422cfde2f2745fbb0eb76 5d63ef8131956a1ed4ec7ef932b54d95bb8d5c03f7723ac8f63d372d16b8804f
    fetch hx.tgz https://codeload.github.com/intel/hexl/tar.gz/refs/tags/v1.2.4 f91dd158e3faa8795035f618286cdef7dacbf488fd0ba4f44409880997b4549f
    build cpu_features-32b49eb5e7809052a28422cfde2f2745fbb0eb76 host_features -DBUILD_TESTING=OFF -DBUILD_PIC=ON
    build hexl-1.2.4 vector_math -DHEXL_BENCHMARK=OFF -DHEXL_TESTING=OFF -DHEXL_SHARED_LIB=OFF
    hexl=ON
    seal_flags=(-DCMAKE_CXX_FLAGS=-march=native)
    ;;
  *) echo 'PROKYON_CPU must be portable or native' >&2; exit 2 ;;
esac
if [[ ${2:-} == thread ]]; then
  # ThreadSanitizer must see the locks in SEAL's shared memory pool.
  seal_flags+=("-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG -g -fno-omit-frame-pointer -fsanitize=thread")
fi
build SEAL-4.1.2 library -DSEAL_BUILD_DEPS=OFF -DSEAL_USE_INTEL_HEXL="$hexl" -DSEAL_USE_MSGSL=OFF -DSEAL_USE_ZSTD=OFF -DSEAL_USE_ZLIB=OFF "${seal_flags[@]}"
