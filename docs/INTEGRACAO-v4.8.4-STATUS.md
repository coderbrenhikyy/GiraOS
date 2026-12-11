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
