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
    echo "  - estagios: SERIAL_OK (log existe e nao vazio) / BANNER_OK (banner + Nucleo:) / MARCADOR_OK / EXIT_OK / FATAL_OK"
    echo "  - marcador obrigatorio: 'GiraOS Ring3 OK'"
    echo "  - codigo de saida 0 do primeiro processo de usuario (linha exata ancorada: '[GiraOS] primeiro processo saiu: exit=0')"
    echo "  - ausencia de falhas fatais: '#GP', '#PF', 'PANIC', '[FAIL]' (exceto a linha benigna 'AVISO: MSR inexistente (#GP recuperado)')"
    echo "  - na falha: ESTAGIO=<arch>:<estagio> + tail -n 50 do serial no log do job"
    echo ""
    echo "[ARM64 QEMU/AAVMF]"
    echo "montar ESP FAT real com tools/make_iso.py montar_esp (sem vvfat do QEMU)"
    echo "timeout 120 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 512M -no-reboot -nographic \\"
    echo "  -bios \"$AAVMF_DEFAULT\" \\"
    echo "  -drive format=raw,file=\"\$ESP_IMG_ARM64\" \\"
    echo "  -serial \"file:$SERIAL_ARM64\" -monitor none"
    echo "DRY-RUN [ARM64]: verificaria no log serial ($SERIAL_ARM64):"
    echo "  - estagios: SERIAL_OK / BANNER_OK / MARCADOR_OK / EXIT_OK / FATAL_OK (mesmos do x86_64)"
    echo "  - marcador obrigatorio: 'GiraOS EL0 OK'"
    echo "  - codigo de saida 0 do primeiro processo de usuario (linha exata ancorada: '[GiraOS] primeiro processo saiu: exit=0')"
    echo "  - ausencia de falhas fatais: 'PANIC', '[FAIL]', 'Falha isolada', 'Data Abort', 'SError', 'BRK'"
    echo "  - na falha: ESTAGIO=<arch>:<estagio> + tail -n 50 do serial no log do job"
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
    -device virtio-rng-pci \
    -drive format=raw,file="$ESP_IMG_X86" \
    -serial "file:$SERIAL_X86" -monitor none || true

  echo "=== [2/2] Executando QEMU ARM64 (AAVMF: $QEMU_EFI) ==="
  # [N2-ARM64] ramfb + virtio-keyboard/tablet: sem virtio-input o
  # carregador escolhe o modo firmware (boot/uefi_boot.cpp:choose_mode,
  # motivo 6) e nao ha nucleo preemptivo nem thread lancadora ("thread_create
  # falhou"). Mesmos dispositivos de tools/qemu_run.py para ARM64.
  timeout 120 qemu-system-aarch64 -M virt -cpu cortex-a57 -m 512M -no-reboot -nographic \
    -bios "$QEMU_EFI" \
    -device ramfb -device virtio-keyboard-pci -device virtio-tablet-pci \
    -device virtio-rng-pci \
    -drive format=raw,file="$ESP_IMG_ARM64" \
    -serial "file:$SERIAL_ARM64" -monitor none || true

  FAIL=0

  # --- verificacao por estagios (P-RING3-1 Passo 5) ---
  # ESTAGIO=<arch>:<estagio> separa a causa da falha sem baixar o artefato:
  #   SERIAL_VAZIA  = QEMU/firmware falhou antes do kernel (log ausente/vazio)
  #   BANNER_FALTA  = kernel nao chegou ao threads_start (sem banner/Nucleo:)
  #   MARCADOR_FALTA = P-RING3-1 (sem lancador / sem espelho serial)
  #   EXIT_FALTA    = processo imprimiu mas nao terminou com exit 0
  #   FATAL         = panico/falta no log serial
  #   OK            = todos os estagios passaram
  # Na falha, tail -n 50 do serial e impresso no log do job.
  verificar_serial() {
    local arch="$1" serial="$2" marcador="$3" modo="$4"
    local estagio="OK"
    echo "=== Verificacao de marcadores $arch em $serial ==="
    if [ ! -s "$serial" ]; then
      echo "[FAIL] $arch SERIAL_VAZIA: log serial ausente ou vazio"
      if [ -f "$serial" ]; then
        echo "[qemu_ring3_smoke] $arch serial existe mas tem 0 bytes"
      else
        echo "[qemu_ring3_smoke] $arch serial nao existe: QEMU/OVMF falhou antes do kernel"
      fi
      echo "ESTAGIO=$arch:SERIAL_VAZIA"
      FAIL=1
      return 0
    fi
    echo "[PASS] $arch SERIAL_OK (log com $(wc -c < "$serial") bytes)"
    if grep -q "Arquitetura:" "$serial" && grep -q "Nucleo:" "$serial"; then
      echo "[PASS] $arch BANNER_OK (banner + Nucleo: presentes)"
    else
      echo "[FAIL] $arch BANNER_FALTA: banner ou Nucleo: ausentes (kernel nao chegou ao threads_start)"
      if [ "$estagio" = "OK" ]; then estagio="BANNER_FALTA"; else estagio="$estagio+BANNER_FALTA"; fi
      FAIL=1
    fi
    if grep -q "$marcador" "$serial"; then
      # [P2-7 seg] O marcador tem que aparecer EXATAMENTE uma vez: duas
      # ou mais ocorrencias denunciam o loop de SVC do P0-2 (o processo
      # imprimindo o marcador sem nunca chegar ao EXIT).
      if [ "$(grep -c "$marcador" "$serial")" = "1" ]; then
        echo "[PASS] $arch MARCADOR_OK ($marcador, 1 ocorrencia)"
      else
        echo "[FAIL] $arch MARCADOR_FALTA: $marcador aparece $(grep -c "$marcador" "$serial") vezes (esperado: 1 — loop de SVC?)"
        if [ "$estagio" = "OK" ]; then estagio="MARCADOR_REPETIDO"; else estagio="$estagio+MARCADOR_REPETIDO"; fi
        FAIL=1
      fi
    else
      echo "[FAIL] $arch MARCADOR_FALTA: $marcador ausente"
      if [ "$estagio" = "OK" ]; then estagio="MARCADOR_FALTA"; else estagio="$estagio+MARCADOR_FALTA"; fi
      FAIL=1
    fi
    # [P2-7 seg] Regex ancorado na linha exata do lancador: o regex antigo
    # casava "exit=0x10" (o `x` satisfazia `([^0-9]|$)`) e "exit_code: 0".
    # So a linha "[GiraOS] primeiro processo saiu: exit=0" prova exit 0.
    # [N2-CRLF] A serial do QEMU/UEFI termina as linhas em \r\n: sem tirar
    # o \r o `exit=0$` nunca casava, mesmo com a linha certa no log.
    if tr -d '\r' < "$serial" | grep -Eq '^\[GiraOS\] primeiro processo saiu: exit=0$'; then
      echo "[PASS] $arch EXIT_OK (primeiro processo retornou exit 0)"
    else
      echo "[FAIL] $arch EXIT_FALTA: codigo de saida 0 nao confirmado"
      if [ "$estagio" = "OK" ]; then estagio="EXIT_FALTA"; else estagio="$estagio+EXIT_FALTA"; fi
      FAIL=1
    fi
    # A linha "[desempenho] AVISO: MSR inexistente (#GP recuperado) xN"
    # (arch/x86_64/kernel_x86.cpp) e um aviso benigno do boot — #GP
    # recuperado em RDMSR/WRMSR seguro — e NAO e falha fatal. Filtra-la
    # antes do grep, senao o smoke reprova um boot saudavel. O filtro e
    # ancorado na frase completa com "AVISO:" (P2-7 seg): o filtro antigo,
    # por substring, removeria qualquer linha que a embutisse.
    if [ "$modo" = "x86" ]; then
      if grep -v 'AVISO: MSR inexistente (#GP recuperado)' "$serial" | grep -Eq '#GP|#PF|PANIC|\[FAIL\]'; then
        echo "[FAIL] $arch FATAL: falha fatal no log serial (#GP/#PF/PANIC/[FAIL])"
        if [ "$estagio" = "OK" ]; then estagio="FATAL"; else estagio="$estagio+FATAL"; fi
        FAIL=1
      else
        echo "[PASS] $arch FATAL_OK (sem #GP/#PF/PANIC/[FAIL])"
      fi
    else
      # [P2-7 seg] O FATAL do ARM64 tambem ve falta isolada / Data Abort /
      # BRK / SError: antes so PANIC/[FAIL] eram vistos e uma linha
      # "Falha isolada: thread 'Ring3Primeiro'..." passava como FATAL_OK.
      if grep -Eq 'PANIC|\[FAIL\]|Falha isolada|Data Abort|SError|BRK' "$serial"; then
        echo "[FAIL] $arch FATAL: falha fatal no log serial (PANIC/[FAIL]/Falha isolada/Data Abort/BRK/SError)"
        if [ "$estagio" = "OK" ]; then estagio="FATAL"; else estagio="$estagio+FATAL"; fi
        FAIL=1
      else
        echo "[PASS] $arch FATAL_OK (sem PANIC/[FAIL]/Falha isolada/Data Abort/BRK/SError)"
      fi
    fi
    echo "ESTAGIO=$arch:$estagio"
  }

  verificar_serial "x86_64" "$SERIAL_X86" "GiraOS Ring3 OK" "x86"
  verificar_serial "ARM64" "$SERIAL_ARM64" "GiraOS EL0 OK" "arm64"

  if [ "$FAIL" != 0 ]; then
    echo "=== Diagnostico: tail -n 50 dos seriais ==="
    echo "--- x86_64 ($SERIAL_X86) ---"
    tail -n 50 "$SERIAL_X86" 2>/dev/null || echo "(log ausente)"
    echo "--- ARM64 ($SERIAL_ARM64) ---"
    tail -n 50 "$SERIAL_ARM64" 2>/dev/null || echo "(log ausente)"
  fi

  exit "$FAIL"
} | tee "$LOG"
