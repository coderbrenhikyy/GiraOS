#!/usr/bin/env bash
# GiraOS Elite v2.2 — Teste maximo completo (frente desempenho/validacao).
#
# Uso:
#   ./run_all_v22.sh [OUTDIR]            # a partir da raiz da arvore integrada, ou
#   ./run_all_v22.sh [OUTDIR]            # da pasta do modulo (modo overlay, ver abaixo)
#
# Modos:
#   REPO (integrado): roda na raiz da arvore src-v2.2 depois que o
#     coordenador integrar os arquivos desta frente (tests/run_perf_v22.cpp
#     presente). Compila e testa direto na arvore.
#   OVERLAY (pre-integracao): roda da pasta do modulo
#     work/v2.2/modules/desempenho/. Monta uma copia por links simbolicos
#     da arvore src-v2.2 (SRC_V22, padrao
#     ~/workspace/giraos-unificado/src-v2.2) num diretorio temporario e
#     sobrepoe os arquivos desta frente — SEM escrever na arvore original.
#
# Correcoes das 3 medicoes quebradas da v2.1 (ver RELATORIO, secao 4):
#   1. Freestanding: o run_all.sh da v2.1 gerava o TU com
#      `printf '...\\n...'` — o bash converte `\\` em `\` literal, e o
#      arquivo saia com `\n` literais numa so linha (evidence/run_all.log
#      da v2.1: "#pragma once in main file"). Aqui o TU e gerado com
#      heredoc (quebras de linha reais) e inclui tambem a variante com
#      cada header incluido DUAS vezes (pragma once).
#   2. Boot-to-desktop: a v2.1 usava `/usr/bin/time`, que NAO existe
#      neste ambiente (exit 127 no run_all.log). Aqui o cenario e
#      cronometrado com `date +%s.%N` (inicio/fim), nunca com /usr/bin/time.
#   3. Editores: a v2.1 chamava `./run_tests.sh` e caia com exit 126
#      (Permission denied — o arquivo nao tem bit +x). Aqui a suite e
#      invocada com `sh ./run_tests.sh`, sem depender do bit. (O arquivo
#      original continua sem +x — a correcao definitiva e `chmod +x`
#      nele, fora desta frente; ver RELATORIO, secao 4.)
#
# Variaveis de ambiente (todos os padroes sao relativos a raiz do repo —
# o diretorio deste script — nunca caminhos absolutos desta maquina):
#   SRC_V22        arvore src-v2.2 (modo overlay). Padrao: a propria
#                  arvore (quando o script esta nela) ou ../../../src-v2.2
#                  (quando roda da pasta do modulo); falha com exit 2 se
#                  nao encontrada.
#   FIX_V21        fixtures (reuso das fixtures v2.1, geradas sem clang — ver RELATORIO).
#                  Padrao: <raiz-do-workspace>/src-v2.1/build/fixtures.
#   MODULOS_V21    modulos v2.1 (passo 5). Padrao:
#                  <raiz-do-workspace>/work/modules; falha com exit 2 se
#                  ausente (ou PULAR_MODULOS=1).
#   CENARIO_RES    resolucoes do cenario, ex.: "640 480 1366 768 1920 1080".
#                  Padrao: "640 480" (rapido); "640 480 1366 768 1920 1080" (completo).
#   PULAR_CENARIO=1  pula o passo 4 (cenario ASan, 2-3 min por resolucao).
#   PULAR_MODULOS=1  pula o passo 5 (suites dos 5 modulos v2.1).
set -uo pipefail
RC=0
# Sem `set -e`: cada passo registra seu exit e a coleta continua; uma
# falha nao pode virar "DONE" com exit 0 (achado A-3). `marca $?` apos
# cada passo acumula RC; no fim o script sai com RC (0 = tudo OK).
marca() { [[ "$1" -ne 0 ]] && RC=1; }
MODULO="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$MODULO/evidence}"
# Caminhos relativos a raiz do repo (diretorio deste script): num clone
# limpo ou no CI os caminhos absolutos desta maquina nao existem.
if [[ -z "${SRC_V22:-}" ]]; then
    if [[ -f "$MODULO/kernel/main.cpp" ]]; then SRC_V22="$MODULO";
    elif [[ -f "$MODULO/../../../src-v2.2/kernel/main.cpp" ]]; then SRC_V22="$(cd "$MODULO/../../../src-v2.2" && pwd)";
    else echo "ERRO: SRC_V22 nao definido e arvore src-v2.2 nao encontrada a partir de $MODULO (defina SRC_V22)" >&2; exit 2; fi
fi
WORK_ROOT="$(cd "$(dirname "$SRC_V22")" && pwd)"
FIX_V21="${FIX_V21:-$WORK_ROOT/src-v2.1/build/fixtures}"
mkdir -p "$OUT"

# --- resolve a arvore a testar (repo integrado ou overlay) -----------------
OVERLAY=""
if [[ -f ./tests/run_perf_v22.cpp && -f ./kernel/main.cpp ]]; then
    REPO="$PWD"
    echo "[run_all_v22] modo REPO: $REPO"
elif [[ -f "$MODULO/tests/run_perf_v22.cpp" && -d "$SRC_V22" ]]; then
    OVERLAY="$(mktemp -d /tmp/giraos-v22-overlay.XXXXXX)"
    echo "[run_all_v22] modo OVERLAY: $OVERLAY (src: $SRC_V22, frente: $MODULO)"
    cp -as "$SRC_V22/." "$OVERLAY/"
    # Sobrepoe os arquivos desta frente (copia real por cima do link).
    for f in .github/workflows/giraos.yml tools/qemu_boot_v22.sh tools/qemu_verify_v22.py \
             docs/CHECKLIST-HARDWARE-FISICO-v2.2.md arch/arm64/cache_el1_boot.hpp \
             kernel/crc32_hw.hpp kernel/perf_overload_v22.hpp \
             tests/perf_v22_tests.hpp tests/run_perf_v22_tests.cpp tests/run_perf_v22.cpp; do
        mkdir -p "$OVERLAY/$(dirname "$f")"
        cp --remove-destination "$MODULO/$f" "$OVERLAY/$f"
    done
    chmod +x "$OVERLAY/tools/qemu_boot_v22.sh" 2>/dev/null || true
    REPO="$OVERLAY"
    trap 'rm -rf "$OVERLAY"' EXIT
else
    echo "[run_all_v22] ERRO: nem arvore integrada nem modulo+SRC_V22 encontrados." >&2
    exit 2
fi
cd "$REPO" || exit 1

CXX="${CXX:-g++}"
# O build do giraos_sim com -g gera .s temporarios de centenas de MiB:
# /tmp e um tmpfs de 512 MiB e o build morre com "No space left on
# device". Os temporarios vao para o disco grande (dentro de OUT).
export TMPDIR="$OUT/build/tmp"
mkdir -p "$TMPDIR"
ASAN="-std=c++20 -O1 -g -fno-exceptions -fno-rtti -fno-math-errno -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined"

echo "== 1. Correcao (ASan+UBSan, unitario v2.2) =="
$CXX $ASAN -I. tests/run_perf_v22_tests.cpp -o /tmp/run_perf_v22_tests \
    > "$OUT/asan-v22-tests.log" 2>&1
ec=$?; echo "compilacao testes-v22 exit=$ec"; marca $ec
ASAN_OPTIONS=detect_leaks=0 /tmp/run_perf_v22_tests > "$OUT/asan-v22.log" 2>&1
ec=$?; echo "asan testes-v22 exit=$ec (ver $OUT/asan-v22.log)"; marca $ec
$CXX $ASAN -pthread -I. tests/run_perf_v22.cpp -o /tmp/run_perf_v22_asan \
    > "$OUT/asan-v22-harness.log" 2>&1
ec=$?; echo "compilacao harness-asan exit=$ec"; marca $ec
ASAN_OPTIONS=detect_leaks=0 /tmp/run_perf_v22_asan --profile host --reps 1 \
    --duracao-ms 500 --out "$OUT" > "$OUT/asan-v22-run.log" 2>&1
ec=$?; echo "asan harness exit=$ec (ver $OUT/asan-v22-run.log)"; marca $ec

echo "== 2. Freestanding (heredoc; inclui variante com include duplo) =="
cat > /tmp/perf_fs_check_v22.cpp <<'EOF'
#include "kernel/perf_profiler.hpp"
#include "kernel/perf_bench.hpp"
#include "kernel/perf_overload.hpp"
#include "kernel/perf_overload_v22.hpp"
#include "kernel/crc32_hw.hpp"
#include "ui/perf_panel.hpp"
int main(){return 0;}
EOF
$CXX -std=c++20 -ffreestanding -nostdlib -Wall -Wextra -Werror -I. \
    -c /tmp/perf_fs_check_v22.cpp -o /tmp/perf_fs_check_v22.o \
    > "$OUT/freestanding.log" 2>&1 && echo FREESTANDING-OK || { echo FREESTANDING-FALHOU; RC=1; cat "$OUT/freestanding.log"; }
cat > /tmp/perf_fs_check_v22_dup.cpp <<'EOF'
#include "kernel/perf_bench.hpp"
#include "kernel/perf_bench.hpp"
#include "kernel/perf_profiler.hpp"
#include "kernel/perf_profiler.hpp"
#include "kernel/perf_overload.hpp"
#include "kernel/perf_overload.hpp"
#include "kernel/perf_overload_v22.hpp"
#include "kernel/perf_overload_v22.hpp"
#include "kernel/crc32_hw.hpp"
#include "kernel/crc32_hw.hpp"
int main(){return 0;}
EOF
$CXX -std=c++20 -ffreestanding -nostdlib -Wall -Wextra -Werror -I. \
    -c /tmp/perf_fs_check_v22_dup.cpp -o /tmp/perf_fs_check_v22_dup.o \
    >> "$OUT/freestanding.log" 2>&1 && echo FREESTANDING-DUPLO-OK || { echo FREESTANDING-DUPLO-FALHOU; RC=1; cat "$OUT/freestanding.log"; }

echo "== 3. Tempos -O2, todos os perfis (MINIMO com taskset -c 0) =="
$CXX -std=c++20 -O2 -Wall -Wextra -Werror -pthread -I. tests/run_perf_v22.cpp -o /tmp/run_perf_v22_o2 \
    || { echo "compilacao -O2 FALHOU" >&2; RC=1; }
taskset -c 0 /tmp/run_perf_v22_o2 --profile minimo --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-minimo.log" 2>&1
ec=$?; echo "minimo exit=$ec"; marca $ec
cp "$OUT/perf-resultados.csv" "$OUT/perf-minimo.csv" || { echo "CSV minimo ausente" >&2; RC=1; }
/tmp/run_perf_v22_o2 --profile medio --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-medio.log" 2>&1
ec=$?; echo "medio exit=$ec"; marca $ec
cp "$OUT/perf-resultados.csv" "$OUT/perf-medio.csv" || { echo "CSV medio ausente" >&2; RC=1; }
/tmp/run_perf_v22_o2 --profile maximo --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-maximo.log" 2>&1
ec=$?; echo "maximo exit=$ec"; marca $ec
cp "$OUT/perf-resultados.csv" "$OUT/perf-maximo.csv" || { echo "CSV maximo ausente" >&2; RC=1; }
/tmp/run_perf_v22_o2 --profile host --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-host.log" 2>&1
ec=$?; echo "host exit=$ec"; marca $ec
cp "$OUT/perf-resultados.csv" "$OUT/perf-host.csv" || { echo "CSV host ausente" >&2; RC=1; }
cat "$OUT/perf-minimo.csv" "$OUT/perf-medio.csv" "$OUT/perf-maximo.csv" "$OUT/perf-host.csv" \
    | grep -v "^bench," | sort > "$OUT/perf-todos.csv"
echo "perf-todos.csv: $(wc -l < "$OUT/perf-todos.csv") linhas (4 perfis)"

echo "== 4. giraos_sim: build ASan + cenario (boot-to-desktop proxy, cronometrado com date) =="
mkdir -p "$OUT/build/host" "$OUT/screens"
$CXX $ASAN -I. kernel/main.cpp arch/host/hal_host.cpp tests/host_sim.cpp tests/sock_bridge.cpp \
    -o "$OUT/build/host/giraos_sim" > "$OUT/build-sim.log" 2>&1
ec=$?; echo "build giraos_sim exit=$ec (ver $OUT/build-sim.log; TMPDIR=$TMPDIR)"; marca $ec
SIM="$OUT/build/host/giraos_sim"
if [[ "${PULAR_CENARIO:-0}" != 1 && -x "$SIM" && -d "$FIX_V21" ]]; then
    RES="${CENARIO_RES:-640 480}"
    set -- $RES
    while [[ $# -ge 2 ]]; do
        w="$1"; h="$2"; shift 2
        mkdir -p "$OUT/screens-${w}x${h}"
        s=$(date +%s.%N)
        "$SIM" scenario "$OUT/screens-$wx$h" "$w" "$h" "$w" 1 "$FIX_V21" > "$OUT/scenario-$wx$h.log" 2>&1
        ec=$?; e=$(date +%s.%N)
        python3 -c "print(f'scenario ${w}x${h} exit=$ec tempo={$e-$s:.2f}s')"; marca $ec
    done
else
    echo "cenario pulado (PULAR_CENARIO=1) ou sim/fixtures ausentes: SIM=$SIM FIX=$FIX_V21"
fi

echo "== 5. Suites dos 5 modulos v2.1 (codigo inalterado na v2.2), cronometradas =="
if [[ "${PULAR_MODULOS:-0}" != 1 ]]; then
    W="${MODULOS_V21:-$WORK_ROOT/work/modules}"
    [[ -d "$W" ]] || { echo "ERRO: modulos v2.1 ausentes: $W (defina MODULOS_V21 ou PULAR_MODULOS=1)" >&2; exit 2; }
    ( cd "$W/goose-instalador" && $CXX -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I . -o /tmp/run_goose_tests_v21 run_goose_tests.cpp && time ASAN_OPTIONS=detect_leaks=0 /tmp/run_goose_tests_v21 ) > "$OUT/mod-goose.log" 2>&1; ec=$?; echo "goose exit=$ec"; marca $ec
    ( cd "$W/cache-cpu" && $CXX -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I . -o /tmp/run_cache_cpu_tests run_cache_cpu_tests.cpp && time /tmp/run_cache_cpu_tests ) > "$OUT/mod-cache.log" 2>&1; ec=$?; echo "cache exit=$ec"; marca $ec
    ( cd "$W/gpu" && $CXX -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined tests/run_gpu_tests.cpp -o /tmp/gpu_tests && time /tmp/gpu_tests ) > "$OUT/mod-gpu.log" 2>&1; ec=$?; echo "gpu exit=$ec"; marca $ec
    # CORRECAO v2.2 (medicao 3): `sh ./run_tests.sh` — o arquivo nao tem bit +x (exit 126 na v2.1).
    s=$(date +%s.%N); ( cd "$W/editores" && sh ./run_tests.sh ) > "$OUT/mod-editores.log" 2>&1; ec=$?; e=$(date +%s.%N)
    python3 -c "print(f'editores exit=$ec tempo={$e-$s:.2f}s')"; marca $ec
    ( cd "$W/drivers" && $CXX -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -I . -o /tmp/run_drivers_tests run_drivers_tests.cpp && time /tmp/run_drivers_tests ) > "$OUT/mod-drivers.log" 2>&1; ec=$?; echo "drivers exit=$ec"; marca $ec
else
    echo "modulos pulados (PULAR_MODULOS=1)"
fi

echo "== 6. Auditoria do instalador (23 cenarios, ASan+UBSan) =="
$CXX $ASAN -I. tests/installer_audit.cpp tests/audit_bridge.cpp arch/host/hal_host.cpp tests/sock_bridge.cpp \
    -o "$OUT/build/host/installer_audit" > "$OUT/build-audit.log" 2>&1
ec=$?; echo "build installer_audit exit=$ec"; marca $ec
mkdir -p "$OUT/audit_out" && ( cd "$OUT" && ./build/host/installer_audit ) > "$OUT/installer-audit.log" 2>&1
ec=$?; echo "installer_audit exit=$ec (ver $OUT/installer-audit.log)"; marca $ec

if [[ $RC -ne 0 ]]; then echo "FALHOU (rc=$RC) -> $OUT" >&2; exit "$RC"; fi
echo "DONE -> $OUT" 
