---
name: falha-de-energia
description: Injecao sistematica de queda de energia (modelo CrashMonkey/B3) em 100% dos pontos de escrita do WAL/disco, verificando recuperacao sem corrupcao silenciosa.
---
# Teste de Queda de Energia (GiraOS)

1. Intercepte todas as escritas de setor (`write`) e barreiras (`flush`) em um disco simulado com log de operacoes.
2. Para cada ponto de corte `k = 0 .. N` (incluindo escrita parcial de setor / torn write e falha de `flush()`):
   - Congele a imagem do disco exatamente no ponto `k`;
   - Destrua toda a RAM volatil (nova instancia limpa do store);
   - Execute `recover_from_disk()`;
   - Assevere que o estado recuperado e **exatamente** o estado duravel anterior ou o novo estado integro — nunca estado corrompido, nunca perda de chaves ja comitadas em flush anterior.
3. Exija ping-pong atomico em disco: jamais sobrescreva in-place o unico banco valido em disco.
