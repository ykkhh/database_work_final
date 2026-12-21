#!/usr/bin/env bash
set -euo pipefail

DATABASE_WORK_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"

cd "$DATABASE_WORK_ROOT"
source scripts/activate-dev-env.sh
cd miniob-studio

export MINIOB_HOST=127.0.0.1
export MINIOB_PORT=6789
export WEB_PORT=5173

exec node server/index.js
