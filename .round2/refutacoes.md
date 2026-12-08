# Registro de Revisão Adversarial Independente — Rodada 2 (`.round2/refutacoes.md`)

Data: 2026-12-07
Escopo: Tentativa sistemática de refutar ou quebrar as 5 ondas da Rodada 2 (`R2-W1` a `R2-W5`) e os itens R2 herdados do patch v4.2.

## 1. Sonda Adversarial #1 — Onda 1 (`R2-W1` WAL Ping-Pong em `kernel/persist_journal.hpp`)
- **Hipótese de ataque:** Um controlador NVMe/SATA sem barreiras intermediárias reordena escritas de modo que o registro `CHECKPOINT_END` do novo banco (`gen=3`) aterrissa íntegro no disco, mas o registro #0 do mesmo banco sofreu *bit-flip* ou *torn-write* antes da queda de energia.
- **Execução literal:** Injetado `disk[10] ^= 0xFFu` no banco 0 (`gen=3`) mantendo `CHECKPOINT_END` intacto, seguido de `recover_from_disk()`.
- **Resultado:** `ADV_PROBE_1_REORDERED_WAL=PASS (val=gen2_ok)` `[VERIFICADO]`. `verify_checkpoint_bank()` validou todos os registros anteriores e o CRC agregado de 8 bytes em `CHECKPOINT_END.val`, rejeitou a geração 3 corrompida e recuperou a geração 2 intacta do banco 1.
- **Risco residual identificado:** Em `kernel/main.cpp:145`, o WAL usa `wal_lba = wal_dev->sector_count - wal_sectors - 64u`. Se um disco tiver uma partição GPT cujo último LBA invada os últimos `wal_sectors + 64` setores, pode haver sobreposição. **Mitigação recomendada (próxima rodada):** alocar partição dedicada GPT para o WAL ou validar que `wal_lba > last_partition_end_lba` antes de anexar.

## 2. Sonda Adversarial #2 — Onda 2 (`R2-W2` Fuzzing de 9 Parsers)
- **Hipótese de ataque:** Cobertura insuficiente por falta de `libFuzzer` (coverage-guided) no ambiente sandbox (sem `clang++`).
- **Resultado:** O harness `tests/r2_parser_fuzz_suite.cpp` executou **20.500 casos** mutacionais e de borda (incluindo loop de compressão DNS `0xC0 0x0C`, headers GPT truncados, pacotes ICMPv6 RA/NA maliciosos e RNDIS/NCM/ECM inválidos) sob GCC 12.2 `-fsanitize=address,undefined -fno-sanitize-recover=undefined` com `CRASH=0`. `[VERIFICADO em host]`
- **Limite honesto:** Fuzzing guiado por cobertura contínua (`libFuzzer`/`AFL++` por horas no CI) continua necessário para subir do gate N1 para o gate N2 da Trilha 4.

## 3. Sonda Adversarial #3 — Onda 3 (`R2-W3` OneCRL em `net/x509.hpp`)
- **Hipótese de ataque:** (a) Saturação da `RevocationList` (>64 entradas) causando buffer overflow; (b) `nullptr` ou `len=0` causando dereferência nula em `Sha256::hash`; (c) revogação de certificado intermediário não bloqueada.
- **Execução literal:** `ADV_PROBE_2_ONECRL_CAP=PASS` (65ª entrada retorna `false` sem OOB; `nullptr`/0 retornam `false`), e `tests/r2_crypto_vectors_test.cpp` confirma rejeição tanto de folha quanto de intermediário com `"certificate_revoked"`. `[VERIFICADO]`
- **Risco residual identificado:** `RevocationList` ainda não verifica revogação contra a raiz âncora (`anchors[]`) nem carrega automaticamente uma lista OneCRL assinada do disco no boot.

## 4. Sonda Adversarial #4 — Onda 4 (`R2-W4` Remoção de Wrappers + `prod_reachability_check.py`)
- **Hipótese de ataque:** Remover os 7 wrappers fora de `experimental/` quebraria builds freestanding (`kernel/main.cpp`, `boot/uefi_boot.cpp`) ou testes legados.
- **Execução literal:** `ADV_MAIN_SYNTAX_OK`, `ADV_UEFI_SYNTAX_OK`, `make verify-r2` (`EXIT=0`), `ring3_vma_test` e `ecdsa_sig_test` (`PASS`). `[VERIFICADO]`

## 5. Sonda Adversarial #5 — Subsistema R2 Físico (`arch/dell_safe_charge.hpp`, `GIRA-23..25`)
- **Achado adversarial real (Residual — R2 Físico):** Em `arch/dell_safe_charge.hpp:457`, a programação e read-back do watchdog hardware `WDTMR_ADJ = 01` (44 s) executa somente quando `chip_ == ChargerChip::BQ24735_737`. Se o Dell 5558 possuir variante `ISL88731`, o watchdog hardware não é verificado por read-back.
- **Status obrigatório:** **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`**. Nenhuma ativação em bateria física deve ocorrer sem confirmar em log read-only o `MfgID`/`DevID` real do CI carregador e validar o datasheet correspondente.
