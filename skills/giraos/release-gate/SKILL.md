---
name: release-gate
description: Gate de release verificando SBOM com hashes SHA-256 e licencas SPDX, CHANGELOG fiel, SOURCE_DATE_EPOCH e build reprodutivel.
---
# Release Gate (GiraOS)

1. Garanta `make verify-r2` verde (`EXIT=0`).
2. Atualize `SBOM.json` incluindo componentes proprios e de terceiros (Mozilla CA bundle, fontes, firmwares) com licencas SPDX e hashes SHA-256 dos artefatos presentes no repositorio.
3. Atualize `CHANGELOG.md` listando apenas mudancas verificadas com ID e evidencia.
4. Exija `SOURCE_DATE_EPOCH` fixado pelo timestamp do commit em builds de release para reprodutibilidade.
5. Para releases publicos (N3), assine binarios e SBOM via `tools/gira_sign.py` com chave fora do repositorio.
