# RELATÓRIO DE DESEMPENHO — GiraOS Elite v2.2

Data: 2026-12-06. Coordenador: GiraAssist, para Henrique (GitHub `coderbrenhikyy`).
Detalhe, CSVs e logs: `work/v2.2/modules/desempenho/RELATORIO-DESEMPENHO-v2.2.md`
e `evidence/`. Os números finais da suíte integrada estão em
RELATORIO-TESTES-v2.2.md (rodada do coordenador).

## 1. Resultados medidos (frente de desempenho, host AMD EPYC 9D25)

- **Suíte unitária `giraos_sim` (ASan+UBSan, processo único): 2.976
  verificações, 0 falhas, 102,3 s, exit 0** (v2.1: 2.009/75 na rodada
  cronometrada — a diferença é fixture completa + TLS com servidor
  rodando; ver §3). **57 grupos cronometrados, 136,4 s.**
- **Cenário boot-to-desktop: 58/0 nas 3 resoluções, exit 0, 26–32 s**
  (v2.1: 56/2, exit 1, 121–209 s). 24 PPMs gravados em 640×480.
- **CRC-32C por hardware (SSE4.2): 13,4–14,3 ms, 4,4–4,6 GB/s em 8
  execuções — ganho 29×–48× sobre o escalar.** Testes v2.2: 188/0;
  harness: 300/0 por rodada.
- **5 suítes dos módulos: 938/0** (idem v2.1); **installer_audit: 23/23,
  0 defeitos.**
- Nenhuma regressão v2.1→v2.2 nos proxies (memcpy 3,2–4,5 ms,
  compositor 1080p 1,1–3,1 ms, export 125–180 ms, import 382–472 ms);
  benches de memória/disco variam ±30% entre rodadas.

## 2. Correção de diagnóstico: CRC-32C, não IEEE

A instrução SSE4.2 calcula **CRC-32C, não IEEE** (prova:
`"123456789"` → `0xE3069283`). A recomendação G-04 da v2.1 estava
incompleta. Medido (-O2, mediana de 3, 64 MiB, sink volátil): CRC32C
escalar 0,080 GB/s → SSE4.2 3,478 GB/s (**43,5×**); SHA-256 software
0,045 GB/s → SHA-NI 0,300 GB/s (**6,7×**); CRC IEEE slicing-by-8
0,339 GB/s (**4,33×** sobre o byte-a-byte de 0,078 GB/s).

## 3. Por que a v2.1 marcava 75 falhas (e a v2.2 não)

- As 22 falhas da rodada cronometrada v2.1 eram infra, não código:
  20 do TLS (servidor de teste não rodando → re-execução 69/0) e 2 do
  forge (`build/forge/` inexistente no CWD → 49/0). Scripts corrigidos.
- **P-01 (crash `ide`) era dependente de fixture, não defeito puro de
  código:** com as fixtures completadas, `ide` passa 18/0. O código
  seguia sem guarda de nulo em `active_tab()` (latente) — a guarda foi
  implementada na v2.2 pela frente de integração.
- A suíte verde depende de fixtures completas — sem elas, ~50 falhas voltam.

## 4. Teste máximo — veredito NÃO reproduzível neste host

O mesmo código é APROVADO numa rodada e REPROVADO na seguinte (MEDIO
3,57×→1,24×; MAXIMO 1,35×→4,12×; HOST 1,27×→5,49×). Estabelecido:
sobrevivência sem crash/OOM e RSS dentro da arena nas 8 execuções.
O critério (3× sobre base de ~1,5 ms) **não serve como porta de
release em host compartilhado** — exige host dedicado ou critério por
percentil.

## 5. Medições quebradas da v2.1 (estado final)

- Freestanding: **corrigida**. Boot-to-desktop: **corrigida**.
- Suíte dos editores: `run_tests.sh` (em `work/modules/editores/`)
  estava sem +x — `chmod +x` aplicado; suíte 179/0.
- `tests/run_perf.cpp` **não compila** (conflito `include/types.hpp`
  com a libc) — substituído por `tests/run_perf_v22.cpp`.
- Build do sim: primeira tentativa morreu após 14 min por `/tmp`
  (tmpfs 512 MiB) cheio; corrigido com `TMPDIR` em disco.

## 6. NÃO TESTADO AQUI

QEMU/CI/hardware físico e o caminho ARM64 (CRC e cache): clang/lld/
mingw/QEMU ausentes. Entregue e validado sem execução: CI com 6 jobs
(YAML validado), `tools/qemu_boot_v22.sh` (dry-run exit 2), 
`tools/qemu_verify_v22.py` (lógica validada com logs sintéticos),
`docs/CHECKLIST-HARDWARE-FISICO-v2.2.md`, guarda `#error` do header
ARM64 verificada. Tempos são do host (proxy), não do sistema real.
