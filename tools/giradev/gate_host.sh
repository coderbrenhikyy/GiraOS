#!/bin/sh
# Gate completo: -Werror + ASan/UBSan (sem recover) + suite rapida (_telq).
# Compila em build/host/ (nao em /tmp, que pode estar montado como noexec).
set -e
mkdir -p build/host
g++ -std=c++20 -O1 -g -fno-exceptions -fno-rtti -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    tests/_telq.cpp arch/host/hal_host.cpp -o build/host/giradev_telq
OUT="$(./build/host/giradev_telq)"
LAST="$(printf '%s\n' "$OUT" | tail -1)"
printf '%s\n' "$LAST" >&2
printf '%s\n' "$LAST" | grep -q 'FALHAS 0'
