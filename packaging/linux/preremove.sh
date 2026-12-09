#!/bin/sh
set -eu

case "${1:-}" in
  upgrade|failed-upgrade|abort-upgrade)
    exit 0
    ;;
  *[!0-9]*|"")
    ;;
  *)
    if [ "$1" -gt 0 ]; then
      exit 0
    fi
    ;;
esac

if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
  systemctl disable --now mimed.service >/dev/null 2>&1 || true
fi
