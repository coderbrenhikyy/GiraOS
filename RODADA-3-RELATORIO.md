# RELATÓRIO FINAL — RODADA 3: CORREÇÃO DE HONESTIDADE, ENDURECIMENTO E RUNBOOK DE BOOT REAL

**Data:** 07/12/2026  
**Versão resultante:** GiraOS Elite `v4.4.0-round3` (sobre `v4.3.0-round2`)  
**Meta atingida:** **N1 consolidado com evidência honesta** + **N2 preparado para medição** (todo o runbook executável e os gates de preparação entregues; nenhum eixo declarado N2 sem log real do dono).

---

## 1. Resumo Executivo

- **O que mudou de status (incluindo rebaixamentos honestos):**
  1. **`GIRA-36` (Revogação X.509):** Rebaixado de "fechado (OneCRL)" para **`MECANISMO PRONTO + PIPELINE ASSINADO (SEM DADOS EM PRODUÇÃO AINDA)`**; renomeado para `RevocationDenylist` (`GDL1` assinado ECDSA P-256 com anti-rollback, expiração, política `FAIL_OPEN_WARN`/`FAIL_CLOSED_STRICT`, checagem de raiz âncora e `tools/gen_denylist.py`).
  2. **`GIRA-34` (Alcance de produção):** Gate `prod_reachability_check.py` reescrito para exigir **uso real de símbolos** (não apenas `#include`), validado com módulo-isca (`tests/r3_reachability_decoy_test.py` PASS); `experimental/girafs.hpp` removido da verificação de produção do GiraDev.
  3. **Scorecard e Dossiê:** Criada rubrica objetiva (`docs/RUBRICA-SCORECARD.md`), removidas notas arbitrárias do painel (`9,0`/`9,5`) e eliminadas 9 fontes `FRACAS` do dossiê (restam **18 `PRIMÁRIAS`** + **1 `SECUNDÁRIA` USENIX** + **0 `FRACAS`**).
- **O que foi endurecido (Bloco B) e destravado (Bloco C):**
  - WAL agora rejeita `CHECKPOINT_END` com `val_len != 8` em `gen >= 2` (migração legada opt-in), mede amplificação de escrita (`87.040 B/flush = 85,0 KiB`), evita reescrita limpa e valida contra colisão com a última partição GPT no boot (`kernel/main.cpp`).
  - Fuzzing expandido para **13 parsers** com corpus (`tests/fuzz_corpus/`), multi-seed e **cobertura real `gcov`** provada crescendo com corpus (`elf_validate` 8%→74%, `dhcp` 9,7%→77,4%, `http` 78%→95%), além de 8 alvos `libFuzzer` prontos (`tests/fuzz_libfuzzer_r3.cpp`).
  - Caminho **ISL88731** (`FN9258 Rev 3.00`: 5 registradores, sem `0x12`, timeout fixo 175 s) implementado **desabilitado por padrão** (`kEnableIsl88731 = false`) e testado em host com modelo fake (`PASS=13 FAIL=0`), mantido `PENDENTE DE APROVAÇÃO HUMANA`.
  - Entregue runbook executável completo em `tools/runbook/` (`00..60 + README.md`), todos testados em `--dry-run`, mais preparação Ring 3/EL0 (`kernel/abi/giraos_abi_v1.h`, `kernel/user_access.hpp`, `kernel/elf_validate.hpp`, 3 guests destrutivos em `tests/ring3_guests/`).
- **O que o dono precisa executar agora:** Rodar `tools/runbook/00-ambiente.sh` → `10-build.sh` → `20-qemu-x86.sh` → `21-qemu-arm64.sh` → `30-instalador-gpt-nvme.sh` → `40-persistencia-corte.sh` → `50-fuzz.sh` em máquina com toolchain/QEMU (e por último o passo read-only `60-hardware-3A-somente-leitura.md` no Dell 5558) e devolver `logs/`.

---

## 2. Tabela de Correções de Honestidade (Rodada 2 → Rodada 3)

| Alegação da Rodada 2 | Problema Identificado | Novo Status Honesto na Rodada 3 |
|---|---|---|
| `GIRA-36` "fechado com OneCRL" | Lista nascia vazia, sem carga assinada, sem raiz âncora, nome "OneCRL" impreciso | **`MECANISMO PRONTO + PIPELINE ASSINADO, SEM DADOS NO BOOT`** (`RevocationDenylist` GDL1 + ECDSA P-256 + `gen_denylist.py`) |
| `GIRA-34` "fechado" por `prod_reachability_check.py` | Só seguia `#include`, não provava chamada/uso real de símbolo; GiraDev apontava para `experimental/girafs.hpp` | **CORRIGIDO**: gate exige uso real de símbolos (provado por módulo-isca) e lista `INCLUÍDO-MAS-NUNCA-USADO` (`intel_hd5500`, `installer_stream64`) |
| Notas `0–10` e notas do painel (`9,0`/`9,5`) | Sem rubrica mensurável; notas do painel eram arbitrárias | **CORRIGIDO**: criada `docs/RUBRICA-SCORECARD.md`; notas rederivadas e notas numéricas arbitrárias do painel removidas |
| Fontes do dossiê (agregadores/blogs/arXiv) | 9 fontes eram secundárias fracas ou desalinhadas com a versão citada | **CORRIGIDO**: 9 fontes fracas removidas; 18 `PRIMÁRIAS` + 1 `SECUNDÁRIA` qualificada; itens sem primária marcados `[NÃO CONFIRMADO]` |
| Fuzzing "20.500 casos" | Semente única fixa, sem corpus nem medição de cobertura | **CORRIGIDO**: multi-seed parametrizável + corpus + cobertura real `gcov` por parser + alvos `libFuzzer` (`PENDENTE` sem `clang++`) |
| WAL `verify_checkpoint_bank` | Pulava validação agregada quando `val_len == 0` | **CORRIGIDO**: rejeita `val_len != 8` por padrão em `gen >= 2` (migração legada opt-in explícita) + guarda anti-colisão GPT |

---

## 3. Mudanças por Bloco com Evidência Literal RED → GREEN

| ID | Risco | Evidência RED | Evidência GREEN (ASan+UBSan / `-Werror`) |
|---|---|---|---|
| **R3-A1** (`GIRA-36`) | **R2** | `r3_denylist_test.cpp`: `RED_R3_A1_CONFIRMED_EXIT=1` (`revocation_denylist` ausente) | `[GiraOS R3-A1 Signed RevocationDenylist Suite] PASS=80 FAIL=0` |
| **R3-A2** (`GIRA-34`) | **R1** | `r3_reachability_decoy_test.py`: módulo-isca acusado com `rc=1` (`INCLUIDO-MAS-NUNCA-USADO`) | `PASS: prod-reachability-check (0 wrappers, 7/7 criticos COM USO REAL)` + `PASS: r3_reachability_decoy_test` |
| **R3-A3/A4** | **R0** | Ausência de rubrica e 9 fontes fracas no dossiê | `docs/RUBRICA-SCORECARD.md` criada; 18 primárias / 0 fracas em `RODADA-2-DOSSIE-PESQUISA.md` |
| **R3-B1** (WAL) | **R2** | `r3_wal_hardening_test.cpp`: `RED_R3_B1_CONFIRMED_EXIT=1` | `[GiraOS R3-B1 WAL Hardening Suite] PASS=9 FAIL=0` (`87.040 B/flush`) + `MAIN_R3_B1_SYNTAX_OK` |
| **R3-B2** (Fuzz+gcov) | **R2** | Cobertura 1 seed sem corpus: `elf_validate 8%`, `dhcp 9,7%` | 5 seeds + corpus: `elf_validate 74%`, `dhcp 77,4%`, `http 95%`; `PARSERS=13 CASES=17755 CRASH=0` |
| **R3-B3** (ISL88731) | **R2 Físico** | Sem caminho FN9258 e tocava `0x12` inexistente | `[GiraOS R3-B3 ISL88731 Host Model Suite] PASS=13 FAIL=0` (`kEnableIsl88731=false`, **`PENDENTE HARDWARE`**) |
| **R3-C1** (Runbook) | **R0** | Ausência de roteiro executável | 7 scripts `SYNTAX_OK`, `SAFETY_CHECK_OK` (0 `/dev/*`), 7/7 `--dry-run` `EXIT=0` |
| **R3-C2** (Prep Ring 3) | **R1** | Ausência de ABI v1, `user_access`, `elf_validate` e guests | `ABI_C99_OK` + `[GiraOS R3-C2 Ring3/EL0 Prep Suite] PASS=11 FAIL=0` (preparação apenas; **`PENDENTE QEMU`**) |

---

## 4. Scorecard Derivado da Rubrica (`docs/RUBRICA-SCORECARD.md`)

*(Notas numéricas arbitrárias do painel foram removidas conforme R3-A3; cada nota do GiraOS deriva diretamente do critério mensurável da rubrica.)*

| Eixo | Nota R2 | Nota R3 (Rubrica) | Nível | Derivação Objetiva pela Rubrica | Próximo Gate (Nota 7 / N2) |
|---|---:|---:|---|---|---|
| Segurança | 5,2 | **5,5** | **N1** | Cumpre 5 (ASan, SP 800-90B, vetores 100%, W^X código, heap) + metade de 6 (pipeline GDL1 assinado em host, ainda sem arquivo no boot) | W^X verificado em PML4 real no QEMU + `denylist.gdl1` no boot |
| Robustez / Estabilidade | 5,8 | **5,8** | **N1** | Cumpre 5 + 0 crashes em 13 parsers sob ASan+UBSan; falta stress SMP longo | Boot estável em QEMU x86_64/ARM64 (`20/21-qemu-*.sh`) |
| Armazenamento | 6,0 | **6,0** | **N1+** | Cumpre 6 integralmente: WAL ping-pong 100% setores + `val_len==8` estrito + guarda anti-colisão GPT + write amp medida | `fsck.fat -n` + instalador >6 GB + corte abrupto QEMU (`30/40-*.sh`) |
| Hardware Real (Dell 5558) | 2,5 | **2,0** *(rebaixado pela rubrica)* | **N0** | Teto da rubrica sem log de silício = **2,0** (fail-safe + datasheets BQ24735/ISL88731 verificados em host; `PENDENTE HW`) | Passo `60-hardware-3A-somente-leitura.md` no Dell 5558 |
| Rede | 5,8 | **5,8** | **N1** | Cumpre 5 + cobertura `gcov` medida em 13 parsers + `libFuzzer` prontos (`net/wpa2` e `net/x509` ainda com baixa cobertura) | `50-fuzz.sh` com `clang++` + DHCP/HTTPS reais em QEMU |
| Desempenho / Fluidez | 5,5 | **5,5** | **N1** | Budget `t27` + amplificação WAL medida em host (`85 KiB/flush`) | Boot-to-desktop medido em QEMU / 60 FPS Intel HD 5500 |
| UI / UX | 5,0 | **5,0** | **N1** | `design_lint.py` WCAG AA (`min=5.21:1`); flyouts ainda acoplados a drivers simulados | Desacoplar simulações + navegação real em QEMU |
| Acessibilidade | 3,5 | **3,5** | **N0** | Teto atual da rubrica = **3,5** (contraste WCAG AA apenas) | Navegação 100% teclado + HiDPI + leitor de tela |
| Qualidade de Testes | 6,8 | **6,0** *(calibrado pela rubrica)* | **N1+** | Cumpre 6 integralmente (`make verify-r3`, RED→GREEN, `gcov` real, decoy test); teto sem CI cross/QEMU verde = 6,0 | Jobs CI cross/QEMU/fsck verdes com log real |
| Manutenibilidade | 5,8 | **6,0** | **N1+** | Cumpre 6: 0 wrappers mortos, gate por uso real de símbolos, 11 skills | Consolidar CRC32/SHA256 duplicados e fatiar `ui/desktop.hpp` |
| Governança / Supply Chain | 5,5 | **6,0** | **N1+** | Cumpre 6: `auto_promote: false`, `policy.py` default-approval, `SBOM.json` v4.4 com SHA-256, `CHANGELOG.md`, `EXTERNAS.md` | Build reprodutível bit-a-bit (`10-build.sh` 2x SHA-256 idênticos) |
| Prontidão Usuário Final | 2,5 | **2,0** *(rebaixado pela rubrica)* | **N0** | Teto da rubrica sem boot real = **2,0** (código + runbook prontos) | Logs verdes das etapas `10..40` + `60` |

---

## 5. Dossiê de Fontes Revisado (R3-A4)
- **Contagem final:** **18 `PRIMÁRIAS`**, **1 `SECUNDÁRIA` qualificada (USENIX VAULT '19)**, **0 `FRACAS`** (9 fontes fracas removidas).
- **Itens rebaixados para `[NÃO CONFIRMADO]` por falta de fonte primária direta nesta sessão:** versão exata 2026 do Redox OS, arquitetura HarmonyOS NEXT e Haiku `R1/beta6`.

---

## 6. Runbook de Validação Real (`tools/runbook/`)
- **Ordem obrigatória:** `00-ambiente.sh` → `10-build.sh` → `20-qemu-x86.sh` → `21-qemu-arm64.sh` → `30-instalador-gpt-nvme.sh` → `40-persistencia-corte.sh` → `50-fuzz.sh` → `60-hardware-3A-somente-leitura.md`.
- **Critérios de parada:** falha `-Werror`/divergência SHA-256 no passo 10; `#GP`/`#PF` ou marcador ausente nos passos 20/21; erro `fsck.fat` no passo 30; perda de chave no passo 40; **qualquer detecção de ISL88731, chip desconhecido ou alarme SBS no passo 60**.
- **Formato de devolução:** compactar `logs/` intacto (`tar czf giraos-runbook-logs.tar.gz logs/`).

---

## 7. Pendências (`PENDENTE`) e 8. Riscos Residuais / O Que NÃO Foi Feito
- **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`:** `arch/dell_safe_charge.hpp` (incluindo `kEnableIsl88731 = false`), `kernel/installer.hpp`, `boot/uefi_boot.cpp`.
- **`PENDENTE (sem clang++/mingw/QEMU/dosfstools no sandbox)`:** `BOOTX64.EFI`, `GiraOS-Setup.exe`, boot OVMF/AAVMF, `fsck.fat -n`, `50-fuzz.sh` (`libFuzzer`), ativação de Ring 3/EL0 (`PR-2..PR-5` em `docs/PLANO-RING3-EL0-PRS.md`).
- **O que NÃO foi feito nesta rodada:** (1) carga de arquivo `denylist.gdl1` real na ESP no boot (requer imagem ESP real no passo 10/20); (2) drivers reais Wi-Fi QCA9565 / BT AR3012 / Intel HD 5500 (requerem silício); (3) fatiamento de `ui/desktop.hpp` e leitor de tela (pós-N2).

---

## 9. Apêndice — Baseline Literal, `--dry-run` e Métricas Antes/Depois

### Gate Completo (`make verify-r3`)
```text
PASS: freestanding-lint (0 headers libc/STL proibidos)
PASS: prod-reachability-check (0 wrappers experimentais, 260 arquivos alcancaveis, 7/7 criticos COM USO REAL verificado)
INFO INCLUIDO-MAS-NUNCA-USADO (watch): arch/intel_hd5500.hpp, kernel/installer_stream64.hpp
[GiraOS v4.0 Master Suite] PASS=72 FAIL=0
[GiraOS v4.0 EXTREME Stress Suite] PASS=457 FAIL=0
run_goose_tests (ASan+UBSan): 238 verificacoes aprovadas, 0 falhas
[GiraOS v4.2 Audit Hardening Suite] PASS=44 FAIL=0
[GiraOS R2-W1 WAL Power-Loss Suite] PASS=10 FAIL=0
[GiraOS R2-W2 Parser Fuzz Suite] PARSERS=9 CASES=20500 CRASH=0 ASAN_UBSAN=OK
[GiraOS R2-W3 Crypto Vectors + GIRA-36 OneCRL] PASS=17 FAIL=0
PASS: GiraOS Design Language 4.1 design_lint ok (min=5.21:1)
Ran 13 tests in 0.138s — OK (tests.giradev_test)
[GiraOS R3-A1 Signed RevocationDenylist Suite] PASS=80 FAIL=0
[R3-B1 METRIC] bytes_per_flush=87040 (85.0 KiB) | max_rate_2s=149.4 MiB/h
[GiraOS R3-B1 WAL Hardening Suite] PASS=9 FAIL=0
[GiraOS R3-B3 ISL88731 Host Model Suite] PASS=13 FAIL=0
[GiraOS R3-C2 Ring3/EL0 Prep Suite] PASS=11 FAIL=0
[GiraOS R3-B2 Fuzz+Coverage Suite] PARSERS=13 SEEDS=5 CORPUS=8 CASES=17755 CRASH=0
PASS: r3_reachability_decoy_test (modulo-isca incluido e nunca chamado foi ACUSADO corretamente)
=== GiraOS v4.4.0-round3 VERIFY-R3 GATE PASSED (0 FAIL) ===
```

### Cobertura Real `gcov` por Parser (1 seed sem corpus → 5 seeds + corpus)
| Parser | 1 seed / sem corpus | 5 seeds + corpus (8 sementes) | Ganho |
|---|---:|---:|---:|
| `kernel/elf_validate.hpp` | 8,00% | **74,00%** | +66,0 pp |
| `net/dhcp.hpp` | 9,68% | **77,42%** | +67,7 pp |
| `net/http.hpp` | 78,00% | **95,00%** | +17,0 pp |
| `kernel/fat32_rw.hpp` | 12,96% | **31,48%** | +18,5 pp |
| `net/ipv6.hpp` | 23,75% | **31,25%** | +7,5 pp |
| `net/dns.hpp` | 42,16% | **46,08%** | +3,9 pp |
| `net/x509.hpp` | 12,57% | **14,86%** | +2,3 pp |
| `net/usb_tethering.hpp` | 33,73% | **33,73%** | 0,0 pp |
| `kernel/persist_journal.hpp` | 36,26% | **36,26%** | 0,0 pp |
| `net/ppp.hpp` | 23,45% | **23,45%** | 0,0 pp |
| `kernel/json.hpp` | 13,30% | **13,30%** | 0,0 pp |
| `net/wpa2.hpp` | 8,67% | **8,67%** | 0,0 pp |
| `net/bt_ar3012_stack.hpp` | 50,00% | **50,00%** | 0,0 pp |
