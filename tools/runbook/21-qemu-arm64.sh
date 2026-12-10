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

LOG="$LOG_DIR/21-qemu-arm64.log"
SERIAL="$LOG_DIR/21-qemu-arm64-serial.txt"
{
  print_header "21-qemu-arm64 (Boot AAVMF ARM64 + A64_PXN)"
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: executaria qemu-system-aarch64 -M virt -cpu cortex-a57 com AAVMF, -no-reboot, timeout 45s, serial em $SERIAL."
    echo "DRY-RUN OK (nenhum dispositivo real acessado)"
    exit 0
  fi
  command -v qemu-system-aarch64 >/dev/null 2>&1 || { echo "FAIL: qemu-system-aarch64 ausente"; exit 1; }
  AAVMF="$(ls /usr/share/AAVMF/AAVMF_CODE.fd /usr/share/qemu-efi-aarch64/QEMU_EFI.fd 2>/dev/null | head -n 1 || true)"
  [ -n "$AAVMF" ] || { echo "FAIL: AAVMF/QEMU_EFI.fd ausente"; exit 1; }
  [ -f "$ROOT/build/arm64/EFI/BOOT/BOOTAA64.EFI" ] || { echo "FAIL: rode 10-build.sh primeiro"; exit 1; }
  timeout 45 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 512M -no-reboot -nographic     -bios "$AAVMF" -drive format=raw,file="fat:rw:$ROOT/build/arm64"     -serial "file:$SERIAL" -monitor none || true
  grep -q "GiraOS" "$SERIAL" && echo "[PASS] boot ARM64 detectado" || { echo "[FAIL] sem saida serial ARM64"; exit 1; }
} | tee "$LOG"
