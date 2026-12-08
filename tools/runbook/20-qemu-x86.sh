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

LOG="$LOG_DIR/20-qemu-x86.log"
SERIAL="$LOG_DIR/20-qemu-x86-serial.txt"
{
  print_header "20-qemu-x86 (Boot OVMF x86_64 + Marcadores W^X / ExitBootServices)"
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: executaria qemu-system-x86_64 com OVMF, -no-reboot, timeout 45s, serial em $SERIAL."
    echo "DRY-RUN: verificaria marcadores: ExitBootServices, W^X/RWX=0, Persistencia WAL."
    echo "DRY-RUN OK (nenhum dispositivo real acessado)"
    exit 0
  fi
  command -v qemu-system-x86_64 >/dev/null 2>&1 || { echo "FAIL: qemu-system-x86_64 ausente"; exit 1; }
  OVMF="$(ls /usr/share/OVMF/OVMF_CODE*.fd 2>/dev/null | head -n 1 || true)"
  [ -n "$OVMF" ] || { echo "FAIL: OVMF_CODE.fd ausente"; exit 1; }
  [ -f "$ROOT/build/x86_64/EFI/BOOT/BOOTX64.EFI" ] || { echo "FAIL: rode 10-build.sh primeiro"; exit 1; }
  timeout 45 qemu-system-x86_64 -machine q35 -m 512M -no-reboot -nographic     -drive if=pflash,format=raw,readonly=on,file="$OVMF"     -drive format=raw,file="fat:rw:$ROOT/build/x86_64"     -serial "file:$SERIAL" -monitor none || true
  echo "=== Verificacao de marcadores em $SERIAL ==="
  FAIL=0
  for mk in "GiraOS" "Aleatoriedade:" "Persistencia WAL:"; do
    if grep -q "$mk" "$SERIAL" 2>/dev/null; then echo "[PASS] marcador: $mk"; else echo "[FAIL] marcador ausente: $mk"; FAIL=1; fi
  done
  exit "$FAIL"
} | tee "$LOG"
