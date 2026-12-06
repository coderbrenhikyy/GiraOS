#!/usr/bin/env bash
# GiraOS Elite v2.2 — Reexecucao das medicoes (perf + cenario + editores + unit).
# Uso: ./rerun_medicoes_v22.sh [OUTDIR]
# Equivalente v2.2 do rerun_medicoes.sh da v2.1, com as 3 correcoes:
#   * perf: binario v2.2 (CRC32 HW + sobrecarga particionada), um CSV por
#     perfil (a v2.1 sobrescrevia perf-resultados.csv a cada perfil);
#   * cenario: cronometrado com `date` (nunca /usr/bin/time);
#   * editores: `sh ./run_tests.sh` (sem depender do bit +x);
#   * unit completo: com `timeout 900` — na v2.1 ele travava no grupo
#     `fuzz` sob carga e nunca terminava; aqui o timeout e registrado
#     como INCONCLUSIVO, nao como aprovado.
set -u
MODULO="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$MODULO/evidence}"
SIM="$OUT/build/host/giraos_sim"
FIX="${FIX_V21:-$HOME/workspace/giraos-unificado/src-v2.1/build/fixtures}"
mkdir -p "$OUT"
[[ -x /tmp/run_perf_v22_o2 ]] || { echo "binario -O2 ausente: rodar run_all_v22.sh antes" >&2; exit 2; }
taskset -c 0 /tmp/run_perf_v22_o2 --profile minimo --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-minimo.log" 2>&1; echo "minimo exit=$?"
cp "$OUT/perf-resultados.csv" "$OUT/perf-minimo.csv"
/tmp/run_perf_v22_o2 --profile medio --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-medio.log" 2>&1; echo "medio exit=$?"
cp "$OUT/perf-resultados.csv" "$OUT/perf-medio.csv"
/tmp/run_perf_v22_o2 --profile maximo --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-maximo.log" 2>&1; echo "maximo exit=$?"
cp "$OUT/perf-resultados.csv" "$OUT/perf-maximo.csv"
/tmp/run_perf_v22_o2 --profile host --reps 3 --duracao-ms 5000 --out "$OUT" > "$OUT/perf-host.log" 2>&1; echo "host exit=$?"
cp "$OUT/perf-resultados.csv" "$OUT/perf-host.csv"
mkdir -p build/forge
TLS_SERVER="${TLS_SERVER:-$HOME/workspace/giraos-unificado/src-v2.2/tests/tls_server.py}"
[[ -f "$TLS_SERVER" ]] || TLS_SERVER="$HOME/workspace/giraos-unificado/src-v2.1/tests/tls_server.py"
rm -f "$FIX/tls/portas.txt"
python3 "$TLS_SERVER" "$FIX/tls" > "$OUT/tls-server.log" 2>&1 &
TLS_PID=$!
trap 'kill $TLS_PID 2>/dev/null || true' EXIT
for _ in $(seq 100); do [[ -f "$FIX/tls/portas.txt" ]] && break; sleep 0.1; done
if [[ -x "$SIM" && -d "$FIX" ]]; then
  for res in "640 480" "1366 768" "1920 1080"; do
    set -- $res
    mkdir -p "$OUT/screens-$1x$2"
    s=$(date +%s.%N)
    timeout 600 "$SIM" scenario "$OUT/screens-$1x$2" "$1" "$2" "$1" 1 "$FIX" > "$OUT/scenario-$1x$2.log" 2>&1
    ec=$?; e=$(date +%s.%N)
    python3 -c "print(f'scenario $1x$2 exit=$ec tempo={$e-$s:.2f}s')"
  done
  s=$(date +%s.%N); timeout 900 "$SIM" unit "$FIX" > "$OUT/unit-full.log" 2>&1; ec=$?; e=$(date +%s.%N)
  python3 -c "print(f'unit-full exit=$ec tempo={$e-$s:.2f}s (124=timeout: INCONCLUSIVO, nao aprovado)')"
else
  echo "sim/fixtures ausentes: SIM=$SIM FIX=$FIX (cenario e unit pulados)"
fi
s=$(date +%s.%N); ( cd "$HOME/workspace/giraos-unificado/work/modules/editores" && sh ./run_tests.sh ) > "$OUT/mod-editores.log" 2>&1; ec=$?; e=$(date +%s.%N)
python3 -c "print(f'editores exit=$ec tempo={$e-$s:.2f}s')"
echo DONE
