#!/usr/bin/env bash
# GiraOS Elite v2.2 — Reexecucao cronometrada dos grupos do giraos_sim.
# Uso: ./run_timed_groups_v22.sh [SIM] [FIX] [SAIDA.CSV]
#   SIM   binario giraos_sim (padrao: ./evidence/build/host/giraos_sim, ou
#         o da arvore src-v2.1 quando ele existir)
#   FIX   fixtures (padrao: src-v2.1/build/fixtures — reuso v2.1, ver RELATORIO)
#   SAIDA caminho do CSV (padrao: ./evidence/grupos-tempo.csv)
# Cada grupo roda num processo separado, cronometrado com `date`
# (nunca /usr/bin/time — nao existe neste ambiente). Um crash num grupo
# nao contamina os demais. O grupo `ide` quebra o simulador (acesso a
# ponteiro nulo, host_sim.cpp:1169 — achado P-01 da v2.1, ainda presente
# na v2.2; ver RELATORIO, secao 4.3).
set -u
MODULO="$(cd "$(dirname "$0")" && pwd)"
SIM="${1:-$MODULO/evidence/build/host/giraos_sim}"
# Fixtures: padrao relativo a raiz do repo (diretorio deste script),
# com fallback para build/fixtures dentro da propria arvore.
FIX="${2:-$MODULO/../src-v2.1/build/fixtures}"
[[ -d "$FIX" ]] || FIX="$MODULO/build/fixtures"
OUT="${3:-$MODULO/evidence/grupos-tempo.csv}"
mkdir -p "$(dirname "$OUT")" "$MODULO/evidence/timed-groups"
[[ -x "$SIM" ]] || { echo "SIM ausente ou sem execucao: $SIM (rodar run_all_v22.sh antes)" >&2; exit 2; }
[[ -d "$FIX" ]] || { echo "FIX ausente: $FIX" >&2; exit 2; }
# O grupo forge grava ELFs em build/forge/ relativo ao CWD (write_host
# nao cria o diretorio); sem ele, 2 falhas espurias. O grupo tls precisa
# do servidor TLS de teste (tests/tls_server.py); sem ele, 20 falhas
# espurias. Ambos sao infra do harness, nao codigo — o script os prepara.
mkdir -p build/forge
TLS_DIR="$FIX/tls"
rm -f "$TLS_DIR/portas.txt"
TLS_SERVER="${TLS_SERVER:-$MODULO/tests/tls_server.py}"
[[ -f "$TLS_SERVER" ]] || TLS_SERVER="$MODULO/../src-v2.1/tests/tls_server.py"
python3 "$TLS_SERVER" "$TLS_DIR" > "$MODULO/evidence/tls-server.log" 2>&1 &
TLS_PID=$!
trap 'kill $TLS_PID 2>/dev/null || true' EXIT
for _ in $(seq 100); do [[ -f "$TLS_DIR/portas.txt" ]] && break; sleep 0.1; done
[[ -f "$TLS_DIR/portas.txt" ]] || echo "AVISO: servidor TLS nao subiu; o grupo tls vai falhar (ver evidence/tls-server.log)" >&2
echo "grupo,exit,aprovadas,falhas,tempo_s" > "$OUT"
for g in heap strings clock serial_decoder keyboard hid xhci nvme soc vfs sched kthread parallel entrada mm_exclusions simd compositor_primitives compositor_blt rotation fat archive audio compat forge markdown ide shell_apps net tls lume jpeg_decode gif apps_unit media fuzz v14 v15 v16 v17 v18 v19 v20 perf cache_cpu drivers_extra editores goose_glue gpu v111 v112 v113 cache cpu_gpu drivers goose video photo; do
  s=$(date +%s.%N)
  timeout 300 "$SIM" unit "$FIX" "$g" > "$MODULO/evidence/timed-groups/$g.log" 2>&1
  ec=$?
  e=$(date +%s.%N)
  t=$(python3 -c "print(f'{$e-$s:.3f}')")
  p=$(grep -o '[0-9]* verificacoes aprovadas' "$MODULO/evidence/timed-groups/$g.log" | tail -1 | grep -o '[0-9]*' || echo 0)
  f=$(grep -c 'FALHA' "$MODULO/evidence/timed-groups/$g.log" || true)
  echo "$g,$ec,$p,$f,$t" >> "$OUT"
  echo "$g exit=$ec pass=$p falhas=$f ${t}s"
done
echo "DONE -> $OUT"
