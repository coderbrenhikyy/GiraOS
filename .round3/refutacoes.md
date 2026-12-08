# Revisão Adversarial Independente — Rodada 3 (`.round3/refutacoes.md`)

Data: 2026-12-07
Escopo: Verificação adversarial dos 5 pontos obrigatórios definidos na Seção 4 do Prompt Mestre da Rodada 3 (`A1`, `A2`, `B1`, `B2`, `C1`).

## A1 — `RevocationDenylist` (`net/x509.hpp`)
- **Cenários atacados:** assinatura inválida (1 bit invertido), lista expirada (`now > not_after`), lista truncada (`8` bytes), *rollback* (`seq=1` após `seq=2`), 65ª entrada (overflow de capacidade), hash duplicado, lista ausente/expirada sob `FAIL_CLOSED_STRICT`.
- **Evidência literal:** `[GiraOS R3-A1 Signed RevocationDenylist Suite] PASS=80 FAIL=0` (`[VERIFICADO]`).
  - Assinatura inválida é rejeitada (`BAD_SIGNATURE`) **antes** de qualquer mutação de `hashes[]`/`count` (`dl.count == 0`).
  - `validate()` falha fechado com `"denylist_unavailable"` ou `"denylist_expired"` quando `DenylistPolicy::FAIL_CLOSED_STRICT` está ativo, e retorna `"certificate_revoked"` para folha, intermediário ou raiz âncora revogada.
- **Risco residual honesto:** No boot atual (`kernel/main.cpp`), ainda não existe arquivo `denylist.gdl1` pré-empacotado na partição ESP; portanto, em produção o status permanece `MECANISMO PRONTO + PIPELINE ASSINADO (aguardando alimentação de arquivo GDL1 no boot)`.

## A2 — Gate de Alcance por Uso Real (`tools/prod_reachability_check.py`)
- **Cenário atacado:** Criar um módulo-isca (`kernel/_r3_decoy_unused_probe.hpp`) incluído por um entrypoint de produção (`kernel/_r3_decoy_entry_probe.cpp`), porém sem nenhum símbolo chamado.
- **Evidência literal:** `python3 tests/r3_reachability_decoy_test.py` -> `PASS: r3_reachability_decoy_test (modulo-isca incluido e nunca chamado foi ACUSADO corretamente)` (`[VERIFICADO]`).
- **Sinalização real em produção:** O próprio gate acusou na lista de vigilância (`watch`) dois headers incluídos sem uso pleno no boot principal: `arch/intel_hd5500.hpp` e `kernel/installer_stream64.hpp`.

## B1 — Migração de Discos Legados do WAL (`val_len != 8`)
- **Cenário atacado:** Disco gravado antes da Rodada 2 (com `CHECKPOINT_END.val_len == 0` na geração 2) sendo lido pela v4.4.
- **Evidência literal:** `[GiraOS R3-B1 WAL Hardening Suite] PASS=9 FAIL=0` (`[VERIFICADO]`):
  - **Por padrão:** `verify_checkpoint_bank()` **rejeita** `val_len == 0` em `generation >= 2` (impede bypass de CRC agregado por omissão).
  - **Plano de migração explícito:** ativando `set_allow_legacy_v1_checkpoint(true)` explicitamente durante migração controlada, o disco legado recupera `k1=legacy` intacto e o próximo `flush_now()` já grava em formato v2 (`val_len == 8` com contagem + CRC agregado).
  - **Amplificação de escrita medida:** `87.040 B/flush` (`85,0 KiB`), teto teórico `149,4 MiB/h` a 1 flush/2 s; `flush_now()` sem `dirty_count` agora evita reescrita redundante em disco.

## B2 — Cobertura Real do Fuzzing (`gcov` 1 seed vs. 5 seeds + corpus)
- **Cenário atacado:** Verificar se a cobertura reportada é real e efetivamente cresce ao adicionar sementes estruturadas no corpus (`tests/fuzz_corpus/`).
- **Evidência literal (`gcov` real sobre `tests/r3_fuzz_coverage_suite.cpp`):**
  - `kernel/elf_validate.hpp`: **8,00% → 74,00%** (+66,0 pp)
  - `net/dhcp.hpp`: **9,68% → 77,42%** (+67,7 pp)
  - `net/http.hpp`: **78,00% → 95,00%** (+17,0 pp)
  - `kernel/fat32_rw.hpp`: **12,96% → 31,48%** (+18,5 pp)
  - `net/ipv6.hpp`: **23,75% → 31,25%** (+7,5 pp)
  - `net/dns.hpp`: **42,16% → 46,08%** (+3,9 pp)
  - `net/x509.hpp`: **12,57% → 14,86%** (+2,3 pp)
- **Limite honesto:** Parsers com máquina de estados profunda (`net/wpa2.hpp` 8,67%, `net/x509.hpp` 14,86%, `kernel/json.hpp` 13,30%) precisam de fuzzing guiado por cobertura (`libFuzzer` em `tools/runbook/50-fuzz.sh`, `PENDENTE` sem `clang++`).

## C1 — Segurança e `--dry-run` do Runbook (`tools/runbook/`)
- **Cenário atacado:** (a) Sintaxe e falha segura quando faltam ferramentas; (b) garantia de que **nenhum** script toca `/dev/sd*`, `/dev/nvme*` ou `/dev/mmcblk*`.
- **Evidência literal:**
  - `bash -n` -> `SYNTAX_OK` em todos os 7 scripts (`00..50`).
  - `grep -rnE '/dev/(sd|nvme|mmcblk)' tools/runbook/*.sh` -> `SAFETY_CHECK_OK: 0 referencias a dispositivos reais nos scripts`.
  - Todos os 7 scripts executaram com `--dry-run` e `EXIT=0`, emitindo cabeçalho padronizado e listando exatamente as 7 ferramentas ausentes no sandbox (`clang++`, `ld.lld`, `x86_64-w64-mingw32-g++`, `x86_64-w64-mingw32-windres`, `qemu-system-x86_64`, `qemu-system-aarch64`, `fsck.fat`).
