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

LOG="$LOG_DIR/70_qemu_ring3_smoke.log"
SERIAL_X86="$LOG_DIR/70_qemu_ring3_x86_serial.txt"
SERIAL_ARM64="$LOG_DIR/70_qemu_ring3_arm64_serial.txt"

OVMF_DEFAULT="/usr/share/OVMF/OVMF_CODE.fd"
AAVMF_DEFAULT="/usr/share/qemu-efi-aarch64/QEMU_EFI.fd"

{
  print_header "70_qemu_ring3_smoke (Smoke Test Ring 3 x86_64 OVMF + EL0 ARM64 AAVMF)"

  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: comandos exatos que seriam executados em ambiente com QEMU/OVMF/AAVMF:"
    echo ""
    echo "[x86_64 QEMU/OVMF]"
    echo "montar ESP FAT real com tools/make_iso.py montar_esp (sem vvfat do QEMU)"
    echo "timeout 120 qemu-system-x86_64 -machine q35 -m 512M -no-reboot -nographic \\"
    echo "  -drive if=pflash,format=raw,readonly=on,file=\"$OVMF_DEFAULT\" \\"
    echo "  -drive format=raw,file=\"\$ESP_IMG_X86\" \\"
    echo "  -serial \"file:$SERIAL_X86\" -monitor none"
    echo "DRY-RUN [x86_64]: verificaria no log serial ($SERIAL_X86):"
    echo "  - marcador obrigatorio: 'GiraOS Ring3 OK'"
    echo "  - codigo de saida 0 do primeiro processo de usuario (ex.: exit=0 / exit_code=0 / SYS_EXIT(0))"
    echo "  - ausencia de falhas fatais: '#GP', '#PF', 'PANIC', '[FAIL]' (exceto a linha benigna 'MSR inexistente (#GP recuperado)')"
    echo ""
    echo "[ARM64 QEMU/AAVMF]"
    echo "montar ESP FAT real com tools/make_iso.py montar_esp (sem vvfat do QEMU)"
    echo "timeout 120 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 512M -no-reboot -nographic \\"
    echo "  -bios \"$AAVMF_DEFAULT\" \\"
    echo "  -drive format=raw,file=\"\$ESP_IMG_ARM64\" \\"
    echo "  -serial \"file:$SERIAL_ARM64\" -monitor none"
    echo "DRY-RUN [ARM64]: verificaria no log serial ($SERIAL_ARM64):"
    echo "  - marcador obrigatorio: 'GiraOS EL0 OK'"
    echo "  - codigo de saida 0 do primeiro processo de usuario (ex.: exit=0 / exit_code=0 / SYS_EXIT(0))"
    echo "  - ausencia de falhas fatais: 'PANIC', '[FAIL]'"
    echo ""
    echo "DRY-RUN OK (nenhum dispositivo real acessado; execucao real permanece PENDENTE HARDWARE/QEMU)"
    exit 0
  fi

  MISSING=()
  command -v qemu-system-x86_64 >/dev/null 2>&1 || MISSING+=("qemu-system-x86_64")

  OVMF="$(ls /usr/share/OVMF/OVMF_CODE.fd /usr/share/OVMF/OVMF_CODE*.fd /usr/share/edk2/ovmf/OVMF_CODE*.fd 2>/dev/null | head -n 1 || true)"
  [ -n "$OVMF" ] || MISSING+=("OVMF_CODE.fd")

  command -v qemu-system-aarch64 >/dev/null 2>&1 || MISSING+=("qemu-system-aarch64")

  QEMU_EFI="$(ls /usr/share/qemu-efi-aarch64/QEMU_EFI.fd /usr/share/AAVMF/AAVMF_CODE.fd 2>/dev/null | head -n 1 || true)"
  [ -n "$QEMU_EFI" ] || MISSING+=("QEMU_EFI.fd")

  command -v python3 >/dev/null 2>&1 || MISSING+=("python3")
  command -v mformat >/dev/null 2>&1 || MISSING+=("mformat")
  command -v mcopy >/dev/null 2>&1 || MISSING+=("mcopy")
  [ -f "$ROOT/tools/make_iso.py" ] || MISSING+=("tools/make_iso.py")

  if [ "${#MISSING[@]}" -gt 0 ]; then
    echo "PENDENTE HARDWARE/QEMU: dependencia(s) ausente(s): ${MISSING[*]}"
    echo "Instale QEMU/OVMF/AAVMF no host de validacao (ver tools/runbook/00-ambiente.sh) antes de rodar este smoke test."
    exit 2
  fi

  IMG_X86="$ROOT/build/x86_64/EFI/BOOT/BOOTX64.EFI"
  IMG_ARM64="$ROOT/build/arm64/EFI/BOOT/BOOTAA64.EFI"
  if [ ! -f "$IMG_X86" ] || [ ! -f "$IMG_ARM64" ]; then
    echo "PENDENTE HARDWARE/QEMU: imagem EFI ausente ($IMG_X86 ou $IMG_ARM64); rode tools/runbook/10-build.sh primeiro."
    exit 2
  fi

  # ESP em imagem FAT real (mtools, via tools/make_iso.py — o mesmo caminho
  # de tools/qemu_run.py): o vvfat do QEMU 8.2 (fat:rw:) estoura a pilha de
  # uma corrotina dele ao ler de volta o que o convidado gravou (SIGSEGV no
  # proprio QEMU). O GiraOS grava no volume de boot (WAL/persistencia), entao
  # o vvfat podia matar o QEMU no meio do boot e truncar o log serial.
  ESP_DIR_X86="$LOG_DIR/70_qemu_ring3_x86_esp"
  ESP_DIR_ARM64="$LOG_DIR/70_qemu_ring3_arm64_esp"
  ESP_IMG_X86="$LOG_DIR/70_qemu_ring3_x86_esp.img"
  ESP_IMG_ARM64="$LOG_DIR/70_qemu_ring3_arm64_esp.img"
  rm -rf "$ESP_DIR_X86" "$ESP_DIR_ARM64" "$ESP_IMG_X86" "$ESP_IMG_ARM64"
  mkdir -p "$ESP_DIR_X86/EFI/BOOT" "$ESP_DIR_ARM64/EFI/BOOT"
  cp "$IMG_X86" "$ESP_DIR_X86/EFI/BOOT/BOOTX64.EFI"
  cp "$IMG_ARM64" "$ESP_DIR_ARM64/EFI/BOOT/BOOTAA64.EFI"
  python3 -c "import sys; sys.path.insert(0, '$ROOT/tools'); import make_iso; make_iso.montar_esp('$ESP_DIR_X86', '$ESP_IMG_X86', folga=32 << 20)"
  python3 -c "import sys; sys.path.insert(0, '$ROOT/tools'); import make_iso; make_iso.montar_esp('$ESP_DIR_ARM64', '$ESP_IMG_ARM64', folga=32 << 20)"

  rm -f "$SERIAL_X86" "$SERIAL_ARM64"

  echo "=== [1/2] Executando QEMU x86_64 (OVMF: $OVMF) ==="
  timeout 120 qemu-system-x86_64 -machine q35 -m 512M -no-reboot -nographic \
    -drive if=pflash,format=raw,readonly=on,file="$OVMF" \
    -drive format=raw,file="$ESP_IMG_X86" \
    -serial "file:$SERIAL_X86" -monitor none || true

  echo "=== [2/2] Executando QEMU ARM64 (AAVMF: $QEMU_EFI) ==="
  timeout 120 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 512M -no-reboot -nographic \
    -bios "$QEMU_EFI" \
    -drive format=raw,file="$ESP_IMG_ARM64" \
    -serial "file:$SERIAL_ARM64" -monitor none || true

  FAIL=0

  echo "=== Verificacao de marcadores x86_64 em $SERIAL_X86 ==="
  if grep -q "GiraOS Ring3 OK" "$SERIAL_X86" 2>/dev/null; then
    echo "[PASS] x86_64 marcador: GiraOS Ring3 OK"
  else
    echo "[FAIL] x86_64 marcador ausente: GiraOS Ring3 OK"
    FAIL=1
  fi
  if grep -Eq 'exit(_code)?[=:]?[[:space:]]*0([^0-9]|$)|SYS_EXIT\(0\)' "$SERIAL_X86" 2>/dev/null; then
    echo "[PASS] x86_64 primeiro processo de usuario retornou exit 0"
  else
    echo "[FAIL] x86_64 codigo de saida 0 do processo de usuario nao confirmado"
    FAIL=1
  fi
  # A linha "[desempenho] AVISO: MSR inexistente (#GP recuperado) xN"
  # (arch/x86_64/kernel_x86.cpp:1148) e um aviso benigno do boot — #GP
  # recuperado em RDMSR/WRMSR seguro — e NAO e falha fatal. Filtra-la antes
  # do grep, senao o smoke reprova um boot saudavel.
  if grep -v 'MSR inexistente (#GP recuperado)' "$SERIAL_X86" 2>/dev/null | grep -Eq '#GP|#PF|PANIC|\[FAIL\]'; then
    echo "[FAIL] x86_64 falha fatal detectada no log serial (#GP/#PF/PANIC/[FAIL])"
    FAIL=1
  fi

  echo "=== Verificacao de marcadores ARM64 em $SERIAL_ARM64 ==="
  if grep -q "GiraOS EL0 OK" "$SERIAL_ARM64" 2>/dev/null; then
    echo "[PASS] ARM64 marcador: GiraOS EL0 OK"
  else
    echo "[FAIL] ARM64 marcador ausente: GiraOS EL0 OK"
    FAIL=1
  fi
  if grep -Eq 'exit(_code)?[=:]?[[:space:]]*0([^0-9]|$)|SYS_EXIT\(0\)' "$SERIAL_ARM64" 2>/dev/null; then
    echo "[PASS] ARM64 primeiro processo de usuario retornou exit 0"
  else
    echo "[FAIL] ARM64 codigo de saida 0 do processo de usuario nao confirmado"
    FAIL=1
  fi
  if grep -Eq 'PANIC|\[FAIL\]' "$SERIAL_ARM64" 2>/dev/null; then
    echo "[FAIL] ARM64 falha fatal detectada no log serial (PANIC/[FAIL])"
    FAIL=1
  fi

  exit "$FAIL"
} | tee "$LOG"
