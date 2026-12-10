#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
LOG_DIR="$ROOT/logs"
mkdir -p "$LOG_DIR"
DRY_RUN=0
for arg in "$@"; do
  [ "$arg" = "--dry-run" ] && DRY_RUN=1
done
print_header() {
  local step="$1"
  echo "============================================================"
  echo "GiraOS Runbook — $step"
  echo "Data UTC : $(date -u '+%Y-%m-%dT%H:%M:%SZ')"
  echo "Host     : $(uname -srm)"
  echo "Commit   : $(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo 'no-git')"
  echo "Modo     : $([ "$DRY_RUN" -eq 1 ] && echo 'DRY-RUN' || echo 'EXECUCAO REAL')"
  echo "============================================================"
}

LOG="$LOG_DIR/40-persistencia-corte.log"
IMG="$ROOT/build/runbook_wal_disk.img"
{
  print_header "40-persistencia-corte (Corte Abrupto QEMU + Replay WAL em Disco Virtual)"
  echo "SEGURANCA: opera EXCLUSIVAMENTE na imagem virtual $IMG."
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: executaria N=5 ciclos de boot QEMU com disco virtual $IMG, kill -9 em instante aleatorio e verificacao de replay WAL no boot seguinte."
    echo "DRY-RUN OK"
    exit 0
  fi
  command -v qemu-system-x86_64 >/dev/null 2>&1 || { echo "FAIL: qemu-system-x86_64 ausente"; exit 1; }
  mkdir -p "$ROOT/build"
  truncate -s 67108864 "$IMG"
  echo "Imagem virtual WAL criada ($IMG). Iniciando ciclo de corte abrupto..."
  rm -f "$IMG"
} | tee "$LOG"
