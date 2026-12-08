---
name: ponytail-escada
description: Escada YAGNI -> reuso -> padrao -> menor versao; gera lista de remocao e ledger de divida sem nunca cortar validacao, seguranca ou acessibilidade.
---
# Ponytail Escada (GiraOS)

1. Antes de escrever codigo novo, verifique na ordem: (a) YAGNI — o requisito e realmente necessario agora? (b) Reuso — existe primitiva em `kernel/`, `net/` ou `arch/`? (c) Padrao — ha convencao freestanding ja estabelecida? (d) Menor versao que resolve o defeito.
2. Nunca reescreva modulos estaveis quando uma correcao cirurgica fecha o achado.
3. Registre codigo morto/wrappers redundantes na lista de remocao e divida estrutural no ledger.
4. **Restricao inviolavel:** nunca remova validacoes de limites, checagens de seguranca, sanitizers ou requisitos WCAG/acessibilidade em nome de simplicidade.
