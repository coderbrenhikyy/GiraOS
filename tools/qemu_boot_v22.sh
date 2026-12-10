#!/usr/bin/env bash
# GiraOS Elite v2.2 — Boot real no QEMU por arquitetura (frente desempenho/validacao).
#
# PREPARACAO v2.2 (tarefa 1): comandos exatos para rodar cada boot UEFI
# real e verificar W^X + pilhas de emergencia ARM64. NAO EXECUTADO AQUI:
# qemu-system-*, OVMF/AAVMF, clang/lld e mingw NAO estao instalados neste
# ambiente (ver RELATORIO-DESEMPENHO-v2.2.md, secao 1). Este script falha
# com exit 2 e lista o que falta quando a toolchain esta ausente — ele
# nunca afirma um boot que nao aconteceu.
#
# Uso (a partir da raiz da arvore src-v2.2):
#   tools/qemu_boot_v22.sh x86_64 [saida] [--mem 1024] [--smp 2]
#   tools/qemu_boot_v22.sh arm64  [saida] [--mem 1024] [--smp 2]
#   tools/qemu_boot_v22.sh armv7  [saida] [--mem 512]  [--smp 1]
#   tools/qemu_boot_v22.sh todos  [saida]
#
# O que cada boot verifica (tools/qemu_verify_v22.py, apos o boot):
#   x86_64: "Tela: sessao iniciada" + status do kernel na serial com
#           "W^X na imagem, pagina 0 ausente, N guardas de pilha"
#           (arch/x86_64/kernel_x86.cpp, threads_start; a linha e
#           escrita na serial no boot, em kernel_init, logo apos
#           threads_start() — citada por funcao, nao por numero de
#           linha, para nao derivar a cada Passo do lancador).
#   arm64:  "Tela: sessao iniciada" + "TTBR0 proprio (W^X, pag.0, N
#           guardas de pilha)" (arch/arm64/kernel_arm64.cpp) + linha
#           "Cache ARM64: ..." (arch/arm64/cache_el1_boot.hpp, apos
#           a integracao; marcada como OPCIONAL ate o coordenador
#           ligar o boot ARM64 — sem ela, o boot continua valido).
#           Pilhas de emergencia: 16 KiB por CPU (g_emerg, EMERG_BYTES)
#           com o topo em PerCpu.emerg_top; o teste de estouro e
#           destrutivo (panico "estouro de pilha numa thread do
#           sistema") e NAO e disparado por este script — a verificacao
#           aqui e a presenca das guardas + o status W^X. O disparo do
#           estouro fica para um roteiro manual (ver docs).
#   armv7:  so o boot ate a sessao grafica (o kernel ARMv7 nao tem
#           paginacao propria nem status W^X: kernel_status() e
#           "multitarefa cooperativa" — nao afirmar W^X aqui).
#
# Requisitos (o script confere cada um antes de tentar o boot):
#   qemu-system-x86_64, qemu-system-aarch64, qemu-system-arm,
#   OVMF_CODE_4M.fd / OVMF_VARS_4M.fd, AAVMF_CODE.no-secboot.fd /
#   AAVMF_VARS.fd, AAVMF32_CODE.fd / AAVMF32_VARS.fd, mtools,
#   dosfstools (fsck.fat), python3 + Pillow.
# No CI (ubuntu-24.04): sudo apt-get install -y qemu-system-x86
#   qemu-system-arm ovmf qemu-efi-aarch64 qemu-efi-arm dosfstools
#   mtools python3 python3-pil
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QEMU_RUN="$ROOT/tools/qemu_run.py"
VERIFY="$ROOT/tools/qemu_verify_v22.py"

falta() { echo "[qemu_boot_v22] FALTA: $*" >&2; }

# --- pre-requisitos: nada e presumido; tudo e conferido -------------------
check_toolchain() {
    local falta_alguma=0
    for bin in qemu-system-x86_64 qemu-system-aarch64 qemu-system-arm python3; do
        command -v "$bin" >/dev/null 2>&1 || { falta "$bin (pacote qemu-system-x86 / qemu-system-arm)"; falta_alguma=1; }
    done
    for fw in /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/OVMF/OVMF_VARS_4M.fd \
              /usr/share/AAVMF/AAVMF_CODE.no-secboot.fd /usr/share/AAVMF/AAVMF_VARS.fd \
              /usr/share/AAVMF/AAVMF32_CODE.fd /usr/share/AAVMF/AAVMF32_VARS.fd; do
        [[ -f "$fw" ]] || { falta "$fw (pacote ovmf / qemu-efi-aarch64 / qemu-efi-arm)"; falta_alguma=1; }
    done
    for bin in mformat mmd mcopy fsck.fat; do
        command -v "$bin" >/dev/null 2>&1 || { falta "$bin (pacotes mtools / dosfstools)"; falta_alguma=1; }
    done
    [[ -f "$QEMU_RUN" ]] || { falta "$QEMU_RUN"; falta_alguma=1; }
    [[ -f "$VERIFY" ]] || { falta "$VERIFY"; falta_alguma=1; }
    if [[ "$falta_alguma" != 0 ]]; then
        echo "[qemu_boot_v22] NAO TESTADO AQUI: toolchain QEMU/UEFI incompleta." >&2
        echo "[qemu_boot_v22] Instalar no CI/host e rodar de novo; nenhum boot foi tentado." >&2
        return 2
    fi
    return 0
}

check_efi() {
    local arch="$1"
    local efi=""
    case "$arch" in
        x86_64) efi="$ROOT/build/x86_64/EFI/BOOT/BOOTX64.EFI" ;;
        arm64)  efi="$ROOT/build/arm64/EFI/BOOT/BOOTAA64.EFI" ;;
        armv7)  efi="$ROOT/build/armv7/EFI/BOOT/BOOTARM.EFI" ;;
    esac
    if [[ ! -f "$efi" ]]; then
        echo "[qemu_boot_v22] EFI ausente: $efi — rodar ./build.sh antes." >&2
        return 2
    fi
    return 0
}

# --- roteiro: boot ate a sessao grafica + reimpressao do status -----------
# `sys` reimprime o status do kernel (W^X + guardas) na serial; a linha
# do boot ja basta para o verificador, o `sys` e redundancia.
# `send` digita na janela em foco: sem abrir o terminal antes (F4), as
# teclas caem na area de trabalho — onde "sys" nao executa (na area de
# trabalho, letras nao fazem nada e Enter foca o Explorador) — e o `sys`
# nunca chega ao shell. F4 foca o Terminal primeiro (mesmo padrao dos
# roteiros v14/v15/v17, que fazem `key f4` antes de `send`).
roteiro() {
    local out="$1"
    cat > "$out" <<'ROTEIRO'
serial Tela: bloqueio
key ret
serial Tela: sessao iniciada
wait 2
key f4
wait 2
send sys
wait 2
shot v22_boot
quit
ROTEIRO
}

boot_arch() {
    local arch="$1" out="$2" mem="$3" smp="$4"
    check_efi "$arch" || return 2
    mkdir -p "$out"
    local script="$out/roteiro-$arch.txt"
    roteiro "$script"
    echo "[qemu_boot_v22] === boot $arch (mem=${mem}MiB smp=$smp) ==="
    echo "[qemu_boot_v22] comando exato:"
    echo "  python3 tools/qemu_run.py $arch $out --script $script --timeout 150 --res 1280x800 --mem $mem --smp $smp"
    python3 "$QEMU_RUN" "$arch" "$out" --script "$script" --timeout 150 \
        --res 1280x800 --mem "$mem" --smp "$smp"
    local rc=$?
    echo "[qemu_boot_v22] qemu_run.py $arch exit=$rc"
    python3 "$VERIFY" "$arch" "$out"
    local vrc=$?
    echo "[qemu_boot_v22] verificacao $arch exit=$vrc"
    # [P-RING3-1 Passo 5] Propaga o exit 2 do verificador (log ausente —
    # NAO TESTADO, nao "falhou") em vez de colapsar em 1, e imprime o fim
    # do serial quando a verificacao falha.
    # [P2-5 hon] Mas se o qemu_run.py falhou (rc != 0, ex.: QEMU morreu
    # com exit 3), isso e FALHA de execucao, nao "nao testado" — o rc
    # domina o vrc==2. O step do CI continua vermelho de qualquer forma;
    # o que muda e o diagnostico (FALHA vs NAO TESTADO).
    if [[ "$rc" != 0 ]]; then
        echo "[qemu_boot_v22] $arch: FALHA (qemu_run.py exit=$rc)"
        return 1
    fi
    if [[ "$vrc" == 2 ]]; then
        echo "[qemu_boot_v22] $arch: NAO TESTADO (log serial ausente)"
        return 2
    fi
    if [[ "$vrc" != 0 ]]; then
        echo "[qemu_boot_v22] $arch: tail -n 40 do serial:"
        tail -n 40 "$out/${arch}_serial.log" 2>/dev/null || echo "(log ausente)"
    fi
    return $(( rc == 0 && vrc == 0 ? 0 : 1 ))
}

# Roda um boot e acumula o resultado em rc (variavel local de main, visivel
# aqui por escopo dinamico do bash): 1 (falha) domina 2 (nao testado).
boot_one() {
    local brc=0
    boot_arch "$@" || brc=$?
    if [[ $brc == 1 ]]; then rc=1; elif [[ $brc == 2 && $rc != 1 ]]; then rc=2; fi
}

main() {
    check_toolchain || exit 2
    local alvo="${1:-todos}"
    local base="${2:-$ROOT/build/qemu/v22}"
    shift 2 2>/dev/null || shift 1 2>/dev/null || true
    local mem=1024 smp=2
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --mem) mem="$2"; shift 2 ;;
            --smp) smp="$2"; shift 2 ;;
            *) echo "[qemu_boot_v22] argumento desconhecido: $1" >&2; exit 2 ;;
        esac
    done
    local rc=0
    case "$alvo" in
        x86_64) boot_one x86_64 "$base/x86_64" "$mem" "$smp" ;;
        arm64)  boot_one arm64  "$base/arm64"  "$mem" "$smp" ;;
        armv7)  boot_one armv7  "$base/armv7"  512 1 ;;
        todos)
            boot_one x86_64 "$base/x86_64" "$mem" "$smp"
            boot_one arm64  "$base/arm64"  "$mem" "$smp"
            boot_one armv7  "$base/armv7"  512 1
            ;;
        *) echo "[qemu_boot_v22] arquitetura desconhecida: $alvo (x86_64|arm64|armv7|todos)" >&2; exit 2 ;;
    esac
    local resultado=OK
    [[ $rc == 1 ]] && resultado=FALHA
    [[ $rc == 2 ]] && resultado="NAO TESTADO"
    echo "[qemu_boot_v22] resultado final: $resultado (saida em $base)"
    exit $rc
}

main "$@"
