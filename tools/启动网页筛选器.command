#!/bin/sh
set -eu

# Finder 不保证当前目录，且下载目录可能只读。各版本共用用户的任务目录。
cd "$(dirname "$0")"
export SEEDLAB_DATA_DIR="${SEEDLAB_DATA_DIR:-$HOME/Library/Application Support/Civ6SeedLab/seedlab-results}"
mkdir -p "$SEEDLAB_DATA_DIR"
printf '任务目录：%s\n' "$SEEDLAB_DATA_DIR"

# 直接替换启动脚本，关闭终端时不留后台服务。
case "${1:-}" in
    '') exec ./seedlab serve --open ;;
    --no-open) exec ./seedlab serve --port auto ;;
    *) echo '用法：启动网页筛选器.command [--no-open]' >&2; exit 2 ;;
esac
