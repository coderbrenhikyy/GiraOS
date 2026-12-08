#!/bin/bash
# GiraOS Elite v2.2 — build + execucao do harness INTEGRACAO.
# Uso (a partir da raiz da arvore patchada, ex. ~/tmpbuild/v22work):
#   ./tests/run_integracao.sh [fixtures] [O2]
#   fixtures padrao: build/fixtures
#   O2: segundo argumento "O2" compila com -O2 em vez de -O1
# Requisitos: g++ com ASan/UBSan. TMPDIR em disco e -g0 sao obrigatorios
# nesta VM: /tmp e um tmpfs de 512 MB e builds paralelos com -g estouram
# a memoria (ver RELATORIO-INTEGRACAO-v2.2.md, secao "Ambiente").
set -e
cd "$(dirname "$0")/.."
FIX="${1:-build/fixtures}"
OPT="-O1"
[ "${2:-}" = "O2" ] && OPT="-O2"
export TMPDIR="${TMPDIR:-$HOME/tmpbuild}"
mkdir -p "$TMPDIR"
OUT="$TMPDIR/run_integracao"
g++ -std=c++20 $OPT -g0 -fno-exceptions -fno-rtti -fno-math-errno \
    -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined \
    kernel/main.cpp arch/host/hal_host.cpp tests/run_integracao.cpp \
    tests/sock_bridge.cpp -o "$OUT"
"$OUT" "$FIX"
