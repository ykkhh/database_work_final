#!/usr/bin/env bash
set -euo pipefail

if [[ "$EUID" -ne 0 ]]; then
  echo "启动常驻服务需要 systemd 权限，请运行：sudo bash scripts/start-stack.sh" >&2
  exit 1
fi

systemctl start database-work-observer.service database-work-studio.service

for _ in $(seq 1 30); do
  if curl -fsS "http://127.0.0.1:5173/api/catalog?database=sys" >/dev/null; then
    echo "启动成功：http://127.0.0.1:5173"
    echo "MiniOB：127.0.0.1:6789"
    exit 0
  fi
  sleep 1
done

echo "服务未在规定时间内就绪，请检查：" >&2
echo "  systemctl status database-work-observer.service" >&2
echo "  systemctl status database-work-studio.service" >&2
exit 1
