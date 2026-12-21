#!/usr/bin/env bash
set -euo pipefail

DATABASE_WORK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MINIOB_ROOT="$DATABASE_WORK_ROOT/miniob"
MINIOB_DEPS_PREFIX="$MINIOB_ROOT/deps/3rd/usr/local"

mkdir -p "$MINIOB_DEPS_PREFIX"

build_dependency() {
  local source_dir="$1"
  local build_dir="$2"
  shift 2

  cmake -S "$source_dir" -B "$build_dir" \
    -DCMAKE_INSTALL_PREFIX="$MINIOB_DEPS_PREFIX" \
    "$@"
  cmake --build "$build_dir" -j"$(nproc)"
  cmake --install "$build_dir"
}

echo "构建项目级 libevent..."
build_dependency \
  "$MINIOB_ROOT/deps/3rd/libevent" \
  "$MINIOB_ROOT/deps/3rd/libevent/build" \
  -DEVENT__DISABLE_OPENSSL=ON \
  -DEVENT__LIBRARY_TYPE=BOTH

echo "构建项目级 jsoncpp..."
build_dependency \
  "$MINIOB_ROOT/deps/3rd/jsoncpp" \
  "$MINIOB_ROOT/deps/3rd/jsoncpp/build" \
  -DJSONCPP_WITH_TESTS=OFF \
  -DJSONCPP_WITH_POST_BUILD_UNITTEST=OFF

echo "构建项目级 replxx..."
build_dependency \
  "$MINIOB_ROOT/deps/3rd/replxx" \
  "$MINIOB_ROOT/deps/3rd/replxx/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DREPLXX_BUILD_EXAMPLES=OFF \
  -DREPLXX_BUILD_PACKAGE=OFF

echo "构建 MiniOB..."
MINIOB_COMPILER_ARGS=()
if command -v gcc-12 >/dev/null && command -v g++-12 >/dev/null; then
  export CC=gcc-12
  export CXX=g++-12
  MINIOB_COMPILER_ARGS+=(
    -DCMAKE_C_COMPILER=/usr/bin/gcc-12
    -DCMAKE_CXX_COMPILER=/usr/bin/g++-12
    "-DCMAKE_COMMON_FLAGS=-Wno-error=restrict -Wno-error=maybe-uninitialized"
  )
fi

cmake \
  -S "$MINIOB_ROOT" \
  -B "$MINIOB_ROOT/build_release" \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DWITH_UNIT_TESTS=OFF \
  -DCMAKE_BUILD_TYPE=Release \
  "${MINIOB_COMPILER_ARGS[@]}"
cmake --build "$MINIOB_ROOT/build_release" -j"$(nproc)"

echo "MiniOB 构建完成：$MINIOB_ROOT/build/bin/observer"
