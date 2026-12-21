#!/usr/bin/env bash

# Source this file from a Bash shell:
#   source scripts/activate-dev-env.sh
#
# All Node.js, uv, npm and Python runtime data stays under .tools/.

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
  echo "请使用 source 加载此脚本：source scripts/activate-dev-env.sh" >&2
  exit 1
fi

DATABASE_WORK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export DATABASE_WORK_ROOT
export NVM_DIR="$DATABASE_WORK_ROOT/.tools/nvm"
export NPM_CONFIG_CACHE="$DATABASE_WORK_ROOT/.tools/npm-cache"
export UV_CACHE_DIR="$DATABASE_WORK_ROOT/.tools/uv-cache"
export UV_PYTHON_INSTALL_DIR="$DATABASE_WORK_ROOT/.tools/uv-python"

if [[ ! -s "$NVM_DIR/nvm.sh" ]]; then
  echo "项目级 nvm 尚未安装，请先运行：bash scripts/bootstrap-dev-env.sh" >&2
  return 1
fi

# nvm 在加载时会自动读取当前目录的 .nvmrc。切换到一个没有该文件的
# 目录后再加载，避免尚未安装对应版本时 source 直接失败。
DATABASE_WORK_PREVIOUS_PWD="$PWD"
cd /
# shellcheck source=/dev/null
source "$NVM_DIR/nvm.sh"
cd "$DATABASE_WORK_PREVIOUS_PWD"
cd "$DATABASE_WORK_ROOT"
nvm use --silent

if [[ -x "$DATABASE_WORK_ROOT/.tools/uv/uv" ]]; then
  export PATH="$DATABASE_WORK_ROOT/.tools/uv:$PATH"
fi

MINIOB_NATIVE_LIBS="$DATABASE_WORK_ROOT/miniob/deps/3rd/usr/local/lib"
MINIOB_NATIVE_LIBS64="$DATABASE_WORK_ROOT/miniob/deps/3rd/usr/local/lib64"
export LD_LIBRARY_PATH="$MINIOB_NATIVE_LIBS:$MINIOB_NATIVE_LIBS64:${LD_LIBRARY_PATH:-}"

echo "项目环境已启用：$(node --version)，$(npm --version)"
