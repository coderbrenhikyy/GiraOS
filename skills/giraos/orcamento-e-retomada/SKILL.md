---
name: orcamento-e-retomada
description: Execucao em ondas pequenas e idempotentes com checkpoint em .round2/, degradacao elegante e zero segredos em texto claro.
---
# Orcamento e Retomada (GiraOS)

1. Divida entregas em ondas atomicas com criterio de aceite mensuravel registrado em `.round2/backlog.md`.
2. Apos cada onda verificada, faca commit pequeno com ID do achado, classe de risco e evidencia.
3. Registre decisoes arquiteturais em `.round2/decisoes.md` e refutacoes adversariais em `.round2/refutacoes.md`.
4. Se uma ferramenta externa (QEMU, clang, hardware fisico) nao existir no ambiente, degrade com honestidade: valide tudo o que e comprovavel no host e classifique o restante como `PENDENTE DE VALIDACAO`.
5. Nunca grave chaves privadas, tokens ou caminhos absolutos de maquina em arquivos versionados.
