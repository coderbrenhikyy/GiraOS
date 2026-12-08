---
name: loop-de-verificacao
description: Gate bloqueante unico (freestanding-lint -> design-lint -> testes unitarios -> ASan/UBSan -> fuzzing -> reachability) com um comando.
---
# Loop de Verificacao (GiraOS)

1. Execute o gate unificado: `make verify-r2`.
2. O loop deve falhar imediatamente em qualquer:
   - header libc/STL proibido (`make freestanding-lint`);
   - warning de compilacao (`-Wall -Wextra -Werror`);
   - erro de memoria/UB (`-fsanitize=address,undefined -fno-sanitize-recover=undefined`);
   - regressao em testes unitarios, WAL power-loss, vetores cripto ou fuzzing de parsers;
   - drift de alcance em producao (`make prod-reachability-check`).
3. Cole a saida literal de cada etapa como evidencia; nunca silencie warnings ou desative sanitizers.
