#!/usr/bin/env bash
set -euo pipefail

DATABASE_WORK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DATA_DIR="$DATABASE_WORK_ROOT/.runtime/miniob-data"

mkdir -p "$DATA_DIR"
cd "$DATA_DIR"

export LD_LIBRARY_PATH="$DATABASE_WORK_ROOT/miniob/deps/3rd/usr/local/lib:$DATABASE_WORK_ROOT/miniob/deps/3rd/usr/local/lib64"

exec "$DATABASE_WORK_ROOT/miniob/build/bin/observer" \
  -f "$DATABASE_WORK_ROOT/miniob/etc/observer.ini" \
  -P mysql \
  -p 6789 \
  -t mvcc \
  -d
