#!/usr/bin/env bash
# Build untouched Cheddar with pinned external dependencies in this directory.
# RMM 22.12 is header-only. Use CUDA's bundled Thrust and the RMM headers
# directly instead of the retired nested RAPIDS-CMake package downloader.
set -euo pipefail
export CMAKE_POLICY_VERSION_MINIMUM=3.5
arch=${ARCH:-90}
deps=$PWD/deps
mkdir -p "$deps"
clone_at() {
  local path=$1 repo=$2 rev=$3
  if ! test -e "$path/.git"; then git init -q "$path"; fi
  if ! git -C "$path" cat-file -e "$rev^{commit}" 2>/dev/null; then
    git -C "$path" fetch --depth=1 -q "https://github.com/$repo.git" "$rev"
    git -C "$path" checkout --detach -q "$rev"
  fi
  test "$(git -C "$path" rev-parse HEAD)" = "$rev"
  echo "$repo $rev"
}
clone_at cheddar scale-snu/cheddar-fhe ddca3f3ce0032158dc9067d5a7f5ebb4f73adf4a
clone_at deps/rmm rapidsai/rmm be379e5fb4c9fc2bdd82d4cae5a0216e6f5c3458
clone_at deps/spdlog gabime/spdlog ad0e89cbfb4d0c1ce4d097e134eb7be67baebb36
clone_at deps/json nlohmann/json 9cca280a4d0ccf0c08f47a99aa71d1b0e52f8d03
clone_at deps/gtest google/googletest 58d77fa8070e8cec2dc1ed015d66b454c8d78850
mkdir -p deps/rmm_cmake
cat > deps/rmm_cmake/CMakeLists.txt <<'CM'
add_library(rmm INTERFACE)
target_include_directories(rmm SYSTEM INTERFACE
  "${CMAKE_CURRENT_SOURCE_DIR}/../rmm/include"
  "${CMAKE_CURRENT_SOURCE_DIR}/../spdlog/include")
target_link_libraries(rmm INTERFACE CUDA::cudart ${CMAKE_DL_LIBS})
CM
flags=()
if [[ -d /usr/local/cuda/include/cccl ]]; then
  flags+=("-DCMAKE_CXX_FLAGS=-isystem /usr/local/cuda/include/cccl")
  if [[ ! -e /usr/local/cuda/include/cccl/thrust/optional.h ]]; then
    for p in $(grep -rl 'thrust/optional.h' deps/rmm/include); do sed -i 's|<thrust/optional.h>|<optional>|g;s/thrust::optional/std::optional/g;s/thrust::nullopt/std::nullopt/g' "$p"; done
  fi
fi
cmake "${flags[@]}" -S cheddar -B cheddar/build -G Ninja -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_CUDA_ARCHITECTURES="$arch" \
  -DCMAKE_BUILD_TYPE=Release -DUSE_GMP=ON -DBUILD_UNITTEST=ON -DENABLE_EXTENSION=ON \
  -DFETCHCONTENT_SOURCE_DIR_RMM="$deps/rmm_cmake" \
  -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST="$deps/gtest" \
  -DFETCHCONTENT_SOURCE_DIR_JSONCPP="$deps/json"
cmake --build cheddar/build --target boot_test -j "${JOBS:-10}"
git -C cheddar diff --stat
