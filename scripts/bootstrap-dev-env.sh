#!/usr/bin/env bash
set -euo pipefail

DATABASE_WORK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS_DIR="$DATABASE_WORK_ROOT/.tools"
NVM_DIR="$TOOLS_DIR/nvm"
UV_DIR="$TOOLS_DIR/uv"

mkdir -p "$TOOLS_DIR"

if [[ ! -s "$NVM_DIR/nvm.sh" ]]; then
  echo "安装项目级 nvm..."
  git clone --depth 1 https://github.com/nvm-sh/nvm.git "$NVM_DIR"
fi

export NVM_DIR
export NPM_CONFIG_CACHE="$TOOLS_DIR/npm-cache"
export UV_CACHE_DIR="$TOOLS_DIR/uv-cache"
export UV_PYTHON_INSTALL_DIR="$TOOLS_DIR/uv-python"

# 避免 nvm 加载时尝试使用尚未安装的 .nvmrc 版本。
DATABASE_WORK_PREVIOUS_PWD="$PWD"
cd /
# shellcheck source=/dev/null
source "$NVM_DIR/nvm.sh"
cd "$DATABASE_WORK_PREVIOUS_PWD"

cd "$DATABASE_WORK_ROOT"
echo "安装 .nvmrc 指定的 Node.js 版本..."
nvm install
nvm use --silent

if [[ ! -x "$UV_DIR/uv" ]]; then
  echo "安装项目级 uv..."
  curl -LsSf https://astral.sh/uv/install.sh |
    env UV_INSTALL_DIR="$UV_DIR" UV_NO_MODIFY_PATH=1 sh
fi

echo "项目环境安装完成。"
echo "启用命令：source scripts/activate-dev-env.sh"
echo "Node.js: $(node --version)"
echo "npm: $(npm --version)"
echo "uv: $("$UV_DIR/uv" --version)"
