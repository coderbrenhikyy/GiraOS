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

LOG="$LOG_DIR/50-fuzz.log"
SECS="${FUZZ_SECONDS:-60}"
{
  print_header "50-fuzz (libFuzzer com clang++ nos 8 alvos R3 + dicionario)"
  if [ "$DRY_RUN" -eq 1 ]; then
    echo "DRY-RUN: compilaria tests/fuzz_libfuzzer_r3.cpp com clang++ -fsanitize=fuzzer,address,undefined para FUZZ_TARGET=0..7 e rodaria por ${SECS}s cada usando tests/fuzz_corpus/ e tests/fuzz_corpus/dict/parsers.dict."
    echo "DRY-RUN OK (PENDENTE no sandbox por ausencia de clang++)"
    exit 0
  fi
  command -v clang++ >/dev/null 2>&1 || { echo "FAIL: clang++ ausente (PENDENTE)"; exit 1; }
  mkdir -p "$ROOT/build/fuzz" "$ROOT/tests/fuzz_corpus/crashes"
  for t in 0 1 2 3 4 5 6 7; do
    bin="$ROOT/build/fuzz/fuzz_t$t"
    clang++ -std=c++20 -O2 -g -fsanitize=fuzzer,address,undefined -I"$ROOT" -DFUZZ_TARGET="$t"       "$ROOT/tests/fuzz_libfuzzer_r3.cpp" -o "$bin"
    "$bin" -max_total_time="$SECS" -dict="$ROOT/tests/fuzz_corpus/dict/parsers.dict"       -artifact_prefix="$ROOT/tests/fuzz_corpus/crashes/t${t}_" "$ROOT/tests/fuzz_corpus"
  done
  echo "PASS: libFuzzer 8 alvos concluidos sem crash"
} | tee "$LOG"
