#!/usr/bin/env bash
# Build the bundled source trees on Ubuntu, including WSL1, without git submodules.
set -euo pipefail
root=$(cd "$(dirname "$0")" && pwd)
build=${MINIOB_BUILD_DIR:-"$HOME/.cache/miniob-course/build"}
prefix="$build/deps"
jobs=${MINIOB_JOBS:-4}
mkdir -p "$build"
for tool in cmake ninja bison flex g++; do
  command -v "$tool" >/dev/null || { echo "Missing $tool. Install build-essential cmake ninja-build flex bison." >&2; exit 1; }
done
dependency() {
  local name=$1
  shift
  cmake -S "$root/deps/3rd/$name" -B "$build/$name" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" "$@"
  cmake --build "$build/$name" --parallel "$jobs"
  cmake --install "$build/$name"
}
dependency libevent -DEVENT__DISABLE_OPENSSL=ON -DEVENT__DISABLE_TESTS=ON -DEVENT__DISABLE_SAMPLES=ON -DEVENT__LIBRARY_TYPE=STATIC
dependency jsoncpp -DJSONCPP_WITH_TESTS=OFF -DJSONCPP_WITH_POST_BUILD_UNITTEST=OFF -DBUILD_SHARED_LIBS=OFF
dependency replxx -DREPLXX_BUILD_EXAMPLES=OFF -DREPLXX_BUILD_PACKAGE=OFF
dependency googletest
cmake -S "$root" -B "$build/miniob" -G Ninja -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_BUILD_TYPE=Debug \
  -DENABLE_ASAN=OFF -DWITH_CPPLINGS=OFF -DWITH_UNIT_TESTS=ON -DCONCURRENCY=ON
cmake --build "$build/miniob" --parallel "$jobs"
echo "Observer: $build/miniob/bin/observer"
echo "Kernel tests: ctest --test-dir '$build/miniob' --output-on-failure"
