# Registro de Decisões Técnicas — Rodada 2 (`.round2/decisoes.md`)

Data: 2026-12-07

## DEC-01 — Aplicação do Patch `GiraOS-v4.1-to-v4.2-audit.patch` na Base v4.1
- **Contexto:** Ao aplicar o patch sobre a extração limpa de `GiraOS-Elite-v4.1-Unificado (1).md`, os 23 arquivos de código/docs aplicaram com 0 conflitos; apenas `.giradev/relatorio_autonomo.{json,md}` (que o patch removia) divergiram por timestamp/caminho local de execução anterior.
- **Decisão:** Aplicar o patch nos 23 arquivos (`git apply --exclude='.giradev/relatorio_autonomo.*'`) e remover os 2 relatórios autônomos via `git rm`, produzindo exatamente o mesmo diffstat (`25 files changed, 795 insertions(+), 235 deletions(-)`).
- **Motivo:** Preservar integridade 100% fiel da baseline v4.2-audit sem alterar o conteúdo de código.

## DEC-02 — Substituição de `libFuzzer` por Harnesses Determinísticos/Mutacionais com GCC ASan+UBSan
- **Contexto:** O ambiente sandbox possui `g++ 12.2.0`, mas não possui `clang++` nem `libFuzzer`.
- **Decisão:** Construir harnesses de fuzzing mutacional + corpus adversarial determinístico (`tests/r2_parser_fuzz_suite.cpp`) compilados com `g++ -std=c++20 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined`, mantendo compatibilidade para execução futura com `clang++ -fsanitize=fuzzer,address,undefined` no CI.
- **Motivo:** Cumprir o gate N1 da Trilha 4 (*nenhum parser sem harness*) com evidência executável real neste ambiente, sem fingir execução de `libFuzzer`.

## DEC-03 — Classificação Estrita de R2 Físico (`arch/dell_safe_charge.hpp`, `kernel/installer.hpp`, `boot/uefi_boot.cpp`)
- **Contexto:** As correções de `GIRA-23..25`, `GIRA-31` e `GIRA-35` passaram em testes de host (`v42_audit_hardening_test`: `PASS=44 FAIL=0`), mas não há QEMU/OVMF nem Dell Inspiron 15 5558 físico neste ambiente.
- **Decisão:** Manter todos os itens R2 físicos marcados explicitamente como **`PENDENTE DE APROVAÇÃO HUMANA / VALIDAÇÃO EM HARDWARE`** no scorecard e relatório, bloqueando subida para N2 no eixo Hardware Real até log real fornecido pelo dono.
- **Motivo:** Regra de ouro do Prompt Mestre (seções 0.7, 6.6 e 9): nunca declarar validação em hardware real sem execução real supervisionada.

## DEC-04 — Remoção dos 7 Wrappers de 3 Linhas para `experimental/` (Lente Ponytail)
- **Contexto:** 7 arquivos fora de `experimental/` (`arch/drivers_v23.hpp`, `net/ecosystem_v23.hpp`, `kernel/girafs.hpp`, `kernel/gpkg.hpp`, `kernel/resilience_v23.hpp`, `kernel/ring3_el0.hpp`, `kernel/v30_foundations.hpp`) contêm apenas `#include "../experimental/..."` e só são incluídos por testes.
- **Decisão:** Remover os 7 wrappers e apontar os testes diretamente para `../experimental/...`, eliminando a ilusão de que esses módulos compõem o kernel de produção.
- **Motivo:** Reduzir drift estrutural (`GIRA-34`) e aplicar Ponytail (remover código morto/enganoso sem alterar lógica de produção).

## DEC-05 — Revogação de Certificados X.509 (`GIRA-36`): Modelo OneCRL Embarcado vs. OCSP Online
- **Contexto:** Em um SO freestanding sem daemon de cache OCSP/CRL externo, consultas síncronas HTTP OCSP durante o handshake TLS adicionam latência, falha de disponibilidade (*soft-fail*) e superfície de ataque.
- **Decisão:** Implementar verificação de revogação determinística via lista compacta de hashes SHA-256 de SPKI/Certificado revogados (modelo OneCRL / CRLite da Mozilla/Chrome) diretamente em `net/x509.hpp`, com API extensível (`RevocationList`) para injeção em runtime/atualização assinada.
- **Motivo:** Menor mudança segura e testável (Ponytail), zero dependência de rede externa durante o handshake e 100% determinística sob ASan/UBSan.

## DEC-06 — Reimplementação de Skills Próprias em vez de Dependências Externas
- **Contexto:** Seção 4.3 do Prompt Mestre trata skills/scripts de terceiros como código não confiável.
- **Decisão:** Reimplementar todas as ideias úteis (Ponytail, GStack, ECC, FreeLLMAPI, CrashMonkey/B3, SLSA/CycloneDX) como skills declarativas nativas em `skills/giraos/*/SKILL.md` e registrar o racional em `skills/EXTERNAS.md`, com zero dependência de pacotes externos em runtime.
- **Motivo:** Elimina risco de *supply chain* e *prompt injection* via repositórios externos.
