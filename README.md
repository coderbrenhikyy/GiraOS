# GiraOS Elite

Sistema operacional UEFI (x86_64 e ARM64) com desktop, apps e ferramentas de desenvolvimento próprios.

- Compilar: `./build.sh` · Compilar e testar: `./build.sh test` (clang, lld, g++, ffmpeg, node, python3)
- Só um grupo de testes (depois de um `./build.sh test`): `./build/host/giraos_sim unit build/fixtures gif`
  (os nomes estão no fim de `tests/host_sim.cpp`) · *fuzzing* mais longo: `GIRAOS_FUZZ_MULT=20 GIRAOS_FUZZ_SEED=7 ./build/host/giraos_sim unit build/fixtures fuzz`
- Fontes: `python3 tools/gen_fonts.py <pasta_woff2>` (fonttools + brotli)
- ISO UEFI para emuladores (Zelicra, UTM, Vectras, QEMU) e pendrive: `python3 tools/make_iso.py --arch x86_64 --out giraos.iso`
  (opções: `--disk PASTA` vira `/disco`, `--cfg "resolucao=1280x720;teclado=us"`; requer xorriso e mtools; seção 2.20 do estado)
- QEMU: `python3 tools/qemu_run.py x86_64 saida/ --iso giraos.iso --dispositivos "-vga std -device qemu-xhci -device usb-tablet"`
  · rede nos dois modos: `./build.sh qemu`
- `giraos.cfg` (raiz do volume de boot): `modo=auto|nativo|firmware`, `resolucao=LxA`, `escala=100|125|150|200`, `teclado=abnt2|us`
- Cartão SD para Raspberry Pi: [docs/raspberry-pi.md](docs/raspberry-pi.md)
- Estado atual, o que funciona e o que falta: [docs/ESTADO-v1.2.md](docs/ESTADO-v1.2.md)
