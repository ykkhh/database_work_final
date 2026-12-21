#!/usr/bin/env bash
set -euo pipefail

if [[ "$EUID" -ne 0 ]]; then
  echo "停止常驻服务需要 systemd 权限，请运行：sudo bash scripts/stop-stack.sh" >&2
  exit 1
fi

systemctl stop database-work-studio.service database-work-observer.service
echo "MiniOB Studio 和 MiniOB 已停止"
