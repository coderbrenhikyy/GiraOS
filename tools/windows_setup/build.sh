#!/bin/sh
# Gera GiraOS-Setup.exe (um unico arquivo: interface + carregador UEFI x86-64 embutido).
# Requer: mingw-w64 (x86_64-w64-mingw32-g++ / windres) e build/x86_64/EFI/BOOT/BOOTX64.EFI ja compilado.
set -e
cd "$(dirname "$0")"
OUT=${1:-../../build/windows/GiraOS-Setup.exe}
mkdir -p "$(dirname "$OUT")"
[ -f ../../build/x86_64/EFI/BOOT/BOOTX64.EFI ] || { echo "falta build/x86_64/EFI/BOOT/BOOTX64.EFI (rode ./build.sh na raiz)"; exit 1; }
(cd res && x86_64-w64-mingw32-windres -O coff setup.rc -o ../setup_res.o)
x86_64-w64-mingw32-g++ -std=c++20 -static -municode -mwindows -O2 -s -ffile-prefix-map="$PWD=." -Wl,--no-insert-timestamp \
  -Wall -Wextra -Wno-missing-field-initializers -Werror \
  setup.cpp setup_res.o -o "$OUT" -lgdiplus -lcomctl32 -lshlwapi -lole32 -luuid -lbcrypt -ldwmapi
rm -f setup_res.o
echo "ok: $OUT ($(wc -c < "$OUT") bytes)"
