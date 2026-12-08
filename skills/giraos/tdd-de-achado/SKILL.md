---
name: tdd-de-achado
description: Todo achado de auditoria ou bug vira teste de regressao RED -> GREEN antes da correcao minima.
---
# TDD de Achado (GiraOS)

1. Escreva um teste que reproduz o defeito exato e execute-o sob ASan+UBSan.
2. **RED:** confirme e registre a falha literal antes de tocar no codigo de producao.
3. **GREEN minimo:** aplique a menor correcao possivel (lente Ponytail).
4. Reexecute o teste e toda a suite de regressao (`make verify-r2`).
5. Mantenha o teste permanentemente no repositorio vinculado ao ID do achado (`GIRA-xx` / `R2-xx`).
6. **Proibido:** enfraquecer assercoes do teste para faze-lo passar.
