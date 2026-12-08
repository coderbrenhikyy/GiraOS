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

LOG="$LOG_DIR/00-ambiente.log"
{
  print_header "00-ambiente (Verificacao de Toolchain)"
  MISSING=()
  for bin in clang++ ld.lld x86_64-w64-mingw32-g++ x86_64-w64-mingw32-windres qemu-system-x86_64 qemu-system-aarch64 fsck.fat g++ python3 make; do
    if command -v "$bin" >/dev/null 2>&1; then
      ver=$("$bin" --version 2>&1 | head -n 1 || true)
      echo "[OK]      $bin -> $ver"
    else
      echo "[AUSENTE] $bin"
      MISSING+=("$bin")
    fi
  done
  for fw in /usr/share/OVMF/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/AAVMF/AAVMF_CODE.fd /usr/share/qemu-efi-aarch64/QEMU_EFI.fd; do
    [ -f "$fw" ] && echo "[OK]      firmware $fw"
  done
  if [ "${#MISSING[@]}" -gt 0 ]; then
    echo ""
    echo "Ferramentas ausentes: ${MISSING[*]}"
    echo "Como instalar (Debian/Ubuntu/WSL2 — execute manualmente, sem curl|bash):"
    echo "  sudo apt-get update && sudo apt-get install -y clang lld llvm gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 qemu-system-x86 qemu-system-arm ovmf qemu-efi-aarch64 dosfstools"
    [ "$DRY_RUN" -eq 1 ] && echo "DRY-RUN OK: pre-requisitos verificados (exit 0 em modo dry-run)" && exit 0
    exit 1
  fi
  echo "PASS: ambiente completo pronto para etapas 10..50"
} | tee "$LOG"
