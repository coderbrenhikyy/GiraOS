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

LOG="$LOG_DIR/10-build.log"
{
  print_header "10-build (Build Reprodutivel + SHA-256 + Windows Setup)"
  SDE="$(git -C "$ROOT" log -1 --format=%ct 2>/dev/null || echo 1765152000)"
  echo "SOURCE_DATE_EPOCH=$SDE"
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: verificaria clang++, ld.lld, x86_64-w64-mingw32-g++; executaria ./build.sh 2x com SOURCE_DATE_EPOCH=$SDE e compararia SHA-256 de BOOTX64.EFI/BOOTAA64.EFI/BOOTARM.EFI e GiraOS-Setup.exe."
    echo "DRY-RUN OK (nenhum binario ou disco tocado)"
    exit 0
  fi
  for req in clang++ ld.lld; do
    command -v "$req" >/dev/null 2>&1 || { echo "FAIL: falta $req"; exit 1; }
  done
  export SOURCE_DATE_EPOCH="$SDE"
  cd "$ROOT"
  ./build.sh
  sha256sum build/x86_64/EFI/BOOT/BOOTX64.EFI build/arm64/EFI/BOOT/BOOTAA64.EFI build/armv7/EFI/BOOT/BOOTARM.EFI > "$LOG_DIR/10-build-sha256-run1.txt"
  [ -f build/windows/GiraOS-Setup.exe ] && sha256sum build/windows/GiraOS-Setup.exe >> "$LOG_DIR/10-build-sha256-run1.txt"
  rm -rf build/x86_64 build/arm64 build/armv7 build/windows
  ./build.sh
  sha256sum build/x86_64/EFI/BOOT/BOOTX64.EFI build/arm64/EFI/BOOT/BOOTAA64.EFI build/armv7/EFI/BOOT/BOOTARM.EFI > "$LOG_DIR/10-build-sha256-run2.txt"
  [ -f build/windows/GiraOS-Setup.exe ] && sha256sum build/windows/GiraOS-Setup.exe >> "$LOG_DIR/10-build-sha256-run2.txt"
  if diff -u "$LOG_DIR/10-build-sha256-run1.txt" "$LOG_DIR/10-build-sha256-run2.txt"; then
    echo "PASS: build reprodutivel bit-a-bit confirmado!"
  else
    echo "FAIL: hashes divergiram entre run1 e run2"
    exit 1
  fi
} | tee "$LOG"
