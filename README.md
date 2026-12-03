# GiraOS Elite

Sistema operacional UEFI (x86_64 e ARM64) com desktop, apps e ferramentas de desenvolvimento próprios.

- Compilar: `./build.sh` · Compilar e testar: `./build.sh test` (clang, lld, g++, ffmpeg, node, python3)
- Só um grupo de testes (depois de um `./build.sh test`): `./build/host/giraos_sim unit build/fixtures gif`
  (os nomes estão no fim de `tests/host_sim.cpp`) · *fuzzing* mais longo: `GIRAOS_FUZZ_MULT=20 GIRAOS_FUZZ_SEED=7 ./build/host/giraos_sim unit build/fixtures fuzz`
- Fontes: `python3 tools/gen_fonts.py <pasta_woff2>` (fonttools + brotli)
- Cartão SD para Raspberry Pi: [docs/raspberry-pi.md](docs/raspberry-pi.md)
- Estado atual, o que funciona e o que falta: [docs/ESTADO-v1.2.md](docs/ESTADO-v1.2.md)
