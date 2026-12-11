# Integração GiraOS v4.8.4 — status da sincronização

Data da inspeção: 2026-12-11.

## Estado do repositório remoto

O repositório `coderbrenhikyy/GiraOS` estava na branch padrão
`ccr-1980f371-zt7ee6`, commit `fbf45046537e64e1d0fb4362bb84ef21a12d1e6c`.
O README remoto declara GiraOS v1.3. A árvore remota consultada contém 267 blobs
e aproximadamente 24 MB; não contém `.github/workflows` nem
`tools/windows_setup`.

A árvore de trabalho revisada nesta sessão é outra geração do projeto: 1.003
arquivos no diretório extraído, README v4.8.2, macro de versão do código em
4.8.3 e documento mestre denominado v4.8.4. Essas referências não são
equivalentes e precisam ser reconciliadas antes de promover uma versão.

## O que esta branch adiciona

- `tools/windows_setup/analise.hpp`: módulo puro de parsing, pré-verificação
  de segurança, detecção de bloqueadores NTFS e relatório de bateria.
- `tests/windows_setup_host_test.cpp`: testes de regressão para esses
  caminhos; resultado reproduzido no host Linux: 32 aprovados, 0 falhas (inclui overflow numérico/hexadecimal, XML malformado e fail-closed para disco, BitLocker, Secure Boot e ESP).
- `.github/workflows/extended-validation.yml`: jobs de compilação/testes host,
  QEMU x86_64/ARM64, Windows nativo e teste de ABI via Wine.

O módulo importado é somente a camada de política/parse do instalador. Ele não
é o aplicativo gráfico `GiraOS-Setup.exe`, não chama DiskPart, BCD, Registro,
PowerShell ou APIs de partição e não altera discos. O job completo do Setup
fica condicionado à importação posterior de `setup.cpp`, `acoes.hpp`,
`sistema.hpp`, recursos e script de build; enquanto esses arquivos não
existirem na branch, o job os declara ausentes e não finge executar o instalador.

## Plano de sincronização integral

1. Importar a árvore v4.8.x completa a partir de um snapshot canônico do
   repositório, não a partir de trechos de relatório.
2. Resolver a discrepância de versão (`README`, `include/versao.hpp`,
   instalador, changelog, SBOM e nomes de artefatos).
3. Restaurar fontes/fixtures binárias originais e validar hashes; nunca gerar
   fontes ou certificados substitutos.
4. Ativar o build MinGW do `GiraOS-Setup.exe`; executar `--autoteste` em Wine
   como smoke test e no Windows nativo. Exercitar PowerShell em modo Simular
   num Windows runner. Nenhum desses testes substitui teste de particionamento
   em disco descartável nem autorização explícita do usuário.
5. Executar build EFI, testes de host, boot UEFI QEMU x86_64/ARM64, USB, NVMe,
   rede e testes de recuperação. Renode não é o substituto principal neste
   projeto: os roteiros existentes usam UEFI/firmware e os testes de boot
   previstos são QEMU.
6. Só depois de todos os gates passarem, promover para a branch principal e
   criar uma release assinada com SBOM completo.

## Critérios de publicação

Não publicar nem rotular como release final enquanto existir qualquer um dos
seguintes itens: fixture TLS ausente; cobertura SBOM incompleta; falta de
build EFI/boot QEMU; ausência da fonte completa do Setup; canal SECURITY.md
com placeholder; ou pendências de validação em hardware que estejam sendo
apresentadas como suporte confirmado.


## Resultado da CI estendida — 2026-12-11

Run do GitHub Actions: [48770318306](https://github.com/coderbrenhikyy/GiraOS/actions/runs/48770318306), commit `f8d8a071f5c914b26938d7843475bd6364572ee4`. Resultado geral: **success**, cinco jobs concluídos.

- Build EFI x86_64 e ARM64 com `-Werror`: concluído sem avisos do compilador; artefatos `BOOTX64.EFI` e `BOOTAA64.EFI` publicados no artifact `giraos-efi-build` (retenção de 14 dias).
- Suíte integrada de host com ASan/UBSan: concluída; saída final `Todos os testes aprovados`. Fuzzing integrado: 1.006 verificações aprovadas, 0 falhas. A suíte específica da política Windows: **32 PASS / 0 FAIL**.
- Windows nativo (MSYS2/MinGW): compilação e execução do binário concluídas; **32 PASS / 0 FAIL**.
- Wine: compilação cruzada e execução do binário Windows concluídas com sucesso.
- QEMU x86_64/ARM64: boot, firmware, SMP/preempção, isolamento de falhas, USB/xHCI e NVMe concluídos; roteiros reportaram 0 falhas (incluindo 60 verificações do núcleo, 20 USB e 20 NVMe, além dos cenários de boot/firmware).
- **O smoke test do aplicativo gráfico `GiraOS-Setup.exe` foi explicitamente ignorado**: o log confirma que `tools/windows_setup/setup.cpp` e `build.sh` não existem nesta branch. O job termina verde porque a condição de skip está implementada corretamente; isso não é evidência de build ou execução do instalador completo.

Os testes de QEMU e host exercitam a árvore de kernel presente na branch, que ainda se identifica como GiraOS Elite v1.3 no log de build. Não promovem automaticamente o snapshot v4.8.x a release. O PR #5 permanece aberto, sem merge, contra a branch base `ccr-1980f371-zt7ee6`.

## Snapshot de sincronização disponível

Foi localizado no ambiente de trabalho o arquivo `GiraOS_Elite_v4.8.4_GITHUB_VALIDATION.zip` (1.087 entradas; aproximadamente 17,5 MB descompactados). Ele inclui fontes do instalador gráfico (`setup.cpp`, `acoes.hpp`, `sistema.hpp` e recursos), ausentes da branch testada. Contudo, o próprio snapshot contém referências divergentes: README/SECURITY v4.8.2, macro `include/versao.hpp` 4.8.3 e documentação de trabalho v4.8.4. O snapshot ainda não foi importado para o PR nem validado como uma árvore única; sua existência não altera o resultado de skip acima.
