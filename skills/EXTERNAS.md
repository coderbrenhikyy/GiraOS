# Registro de Skills e Ferramentas Externas Avaliadas (`skills/EXTERNAS.md`)

Data de revisao: 2026-12-07
Politica (Prompt Mestre §4.3): codigo e instrucoes externas sao tratados como **nao confiaveis**. Preferimos reimplementar a ideia em `skills/giraos/` a depender de pacotes de terceiros em tempo de execucao.

| Referencia / Origem | Versao / Data | Licenca | O que foi revisado | Decisao |
|---|---|---|---|---|
| **Ponytail** (metodologia YAGNI / menor mudanca) | Conceito (Rodada 1, 2026-12-07) | N/A (metodologia) | Regra de simplicidade, lista de remocao e ledger de divida sem cortar seguranca | **REIMPLEMENTADO** em `skills/giraos/ponytail-escada/SKILL.md` (zero codigo externo) |
| **gstack** (revisao por modo / careful-freeze-guard) | Conceito (Rodada 1, 2026-12-07) | N/A (metodologia) | Revisao multi-perspectiva e travas em areas criticas | **REIMPLEMENTADO** em `skills/giraos/revisao-por-modo/SKILL.md` |
| **ECC** (loop de verificacao + TDD de achado) | Conceito (Rodada 1, 2026-12-07) | N/A (metodologia) | Gate unico bloqueante e fluxo RED->GREEN por achado | **REIMPLEMENTADO** em `skills/giraos/loop-de-verificacao/` e `tdd-de-achado/` |
| **FreeLLMAPI** (orcamento, checkpoint, degradacao elegante) | Conceito (Rodada 1, 2026-12-07) | N/A (metodologia) | Unidades idempotentes, checkpoints e higiene de segredos | **REIMPLEMENTADO** em `skills/giraos/orcamento-e-retomada/SKILL.md` |
| **CrashMonkey / B3** (UT Austin, OSDI '18 / ACM TOS '19) | Paper 2019 (acesso 2026-12-07) | Pesquisa academica (Apache-2.0 no repo original) | Metodologia de injecao deterministica de queda de energia em cada operacao de escrita | **REIMPLEMENTADO** (ideia apenas) em `skills/giraos/falha-de-energia/SKILL.md` e `tests/r2_wal_powerloss_test.cpp` |
| **Reproducible Builds / CycloneDX / SLSA v1.2** | Specs 2022-2026 (acesso 2026-12-07) | CC-BY-SA / Apache-2.0 | `SOURCE_DATE_EPOCH`, inventarios de componentes com SHA-256 e proveniencia | **REIMPLEMENTADO** (ideia apenas) em `skills/giraos/release-gate/SKILL.md` e `SBOM.json` |
| **Nenhum script externo via `curl | bash` ou `latest`** | N/A | N/A | Nenhuma dependencia externa de agente foi instalada no repositorio | **REJEITADO** por politica de supply chain (§4.3) |
