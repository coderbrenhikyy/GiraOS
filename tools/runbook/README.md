# Runbook de Validação Real — GiraOS Elite (`v4.4.0-round3`)

Este diretório contém os scripts executáveis para validar o GiraOS **fora do sandbox** (em máquina Linux/WSL2 com toolchain cruzada, QEMU/OVMF e, por último, bancada física somente-leitura).

## Regra de Segurança
- **Nenhum script aqui grava em `/dev/sd*`, `/dev/nvme*` ou registradores de bateria.** Todas as imagens de disco são criadas exclusivamente dentro de `build/`.
- Nenhum script instala pacotes automaticamente nem usa `curl | bash`.

## Ordem Obrigatória de Execução e Critérios de Parada

| Ordem | Script / Roteiro | Objetivo | Critério de Parada | Log Gerado |
|---:|---|---|---|---|
| 1 | `./tools/runbook/00-ambiente.sh` | Checar `clang++`, `ld.lld`, `mingw-w64`, `qemu`, `OVMF/AAVMF`, `fsck.fat` | Se faltar ferramenta, instale manualmente via `apt-get` conforme saída | `logs/00-ambiente.log` |
| 2 | `./tools/runbook/10-build.sh` | Compilar `.EFI` + `GiraOS-Setup.exe` 2x com `SOURCE_DATE_EPOCH` e comparar SHA-256 | Qualquer erro `-Werror` ou divergência de SHA-256 bloqueia avanço | `logs/10-build.log`, `logs/10-build-sha256-run{1,2}.txt` |
| 3 | `./tools/runbook/20-qemu-x86.sh` | Boot OVMF x86_64 com timeout e checagem de marcadores seriais | Qualquer marcador `[FAIL]` ou `#GP`/`#PF` bloqueia hardware real | `logs/20-qemu-x86.log`, `logs/20-qemu-x86-serial.txt` |
| 4 | `./tools/runbook/21-qemu-arm64.sh` | Boot AAVMF ARM64 | Sem saída serial ARM64 | `logs/21-qemu-arm64.log`, `logs/21-qemu-arm64-serial.txt` |
| 5 | `./tools/runbook/30-instalador-gpt-nvme.sh` | Disco virtual >6 GiB + `fsck.fat -n -v` | Erro no `fsck.fat` | `logs/30-instalador-gpt-nvme.log` |
| 6 | `./tools/runbook/40-persistencia-corte.sh` | Corte abrupto QEMU + replay WAL em disco virtual | Perda de chave durável | `logs/40-persistencia-corte.log` |
| 7 | `./tools/runbook/50-fuzz.sh` | `libFuzzer` (clang++) nos 8 alvos R3 + dicionário | Qualquer crash salvo em `tests/fuzz_corpus/crashes/` | `logs/50-fuzz.log` |
| 8 | `tools/runbook/60-hardware-3A-somente-leitura.md` | Leitura SMBus read-only no Dell 5558 (SEM gravar carga) | Qualquer chip desconhecido, ISL88731, alarme SBS ou erro SMBus | `logs/60-hardware-3A.txt` |

## Como Devolver os Logs
Compacte a pasta `logs/` sem editar nenhum arquivo (`tar czf giraos-runbook-logs.tar.gz logs/`) e envie na próxima rodada para destravar os gates N2 com evidência real.
