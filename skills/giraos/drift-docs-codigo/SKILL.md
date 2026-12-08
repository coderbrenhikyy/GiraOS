---
name: drift-docs-codigo
description: Verifica automaticamente se modulos marcados como ativos em SECURITY.md e docs/GAP-PROMPT-MESTRE.md sao alcancaveis a partir dos entrypoints de producao.
---
# Verificacao de Drift Docs <-> Codigo (GiraOS)

1. Execute `python3 tools/prod_reachability_check.py` (ou `make prod-reachability-check`).
2. Construa o grafo transitivo de `#include` a partir de `kernel/main.cpp`, `boot/uefi_boot.cpp` e `arch/*/*.cpp`.
3. Falhe o gate se:
   - Existirem wrappers de redirecionamento para `experimental/` dentro de `kernel/`, `arch/` ou `net/`;
   - Qualquer modulo listado como ativo (sem qualificador "planejado"/"biblioteca pronta"/"simulado") em `SECURITY.md` nao for alcancavel em producao.
4. Atualize `docs/GAP-PROMPT-MESTRE.md` e `SECURITY.md` no mesmo commit de qualquer mudanca arquitetural.
