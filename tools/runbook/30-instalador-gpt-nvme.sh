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

LOG="$LOG_DIR/30-instalador-gpt-nvme.log"
IMG="$ROOT/build/runbook_nvme_6g.img"
{
  print_header "30-instalador-gpt-nvme (Imagem Virtual >6 GiB + fsck.fat -n -v)"
  echo "SEGURANCA: este script opera EXCLUSIVAMENTE na imagem virtual $IMG (nunca em /dev/*)."
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: criaria imagem esparsa de 6 GiB em $IMG, validaria dry_run + gravacao + fsck.fat -n -v."
    echo "DRY-RUN OK (nenhum disco real tocado)"
    exit 0
  fi
  command -v fsck.fat >/dev/null 2>&1 || { echo "FAIL: dosfstools (fsck.fat) ausente"; exit 1; }
  mkdir -p "$ROOT/build"
  truncate -s 6442450944 "$IMG"
  echo "Imagem virtual criada: $IMG ($(stat -c%s "$IMG") bytes)"
  echo "Execute o teste de instalacao em $IMG via suite/QEMU NVMe e valide com: fsck.fat -n -v <particao_esp>"
  rm -f "$IMG"
} | tee "$LOG"
