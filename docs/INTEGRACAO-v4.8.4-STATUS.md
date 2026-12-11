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


## Auditoria estática do snapshot do instalador — bloqueadores adicionais

A inspeção do ZIP local identificou código completo do Setup, mas também encontrou problemas que impedem habilitar o job de build/teste sem uma rodada de correções:

1. **PowerShell fail-open em estado de segurança desconhecido (P1):** `Get-PreflightStatus` inicializa `BitLocker=$false` e `SecureBoot=$null`; se `manage-bde` falhar ou `Confirm-SecureBootUEFI` não conseguir determinar o estado, o modo `DualBoot` só bloqueia BitLocker verdadeiro e Secure Boot verdadeiro. Portanto, estado desconhecido pode prosseguir. Corrigir para estados tri-state explícitos e bloquear quando qualquer consulta necessária for desconhecida; validar também UEFI/GPT e a partição ESP antes de escrever BCD/ESP.
2. **Metadados de versão conflitantes:** `README.md` e `SECURITY.md` declaram v4.8.2; `include/versao.hpp` e README do Setup declaram v4.8.3; `CHANGELOG.md` e nome do snapshot declaram v4.8.4; `setup.rc` ainda carimba versão de arquivo/produto 4.8.1 e o manifesto declara 4.5.0. Isso precisa de uma fonte de verdade e geração dos metadados a partir dela.
3. **Escopo de testes insuficiente para o instalador real:** `--autoteste` em `setup.cpp` cobre SHA-256/PBKDF2, formato de configuração, carregador embutido e parsers; não executa as operações reais de DiskPart/BCD/Registro nem simula falhas de API do Windows. O job verde anterior não cobriu este binário.
4. **Risco operacional documentado:** o README do Setup descreve ações potencialmente destrutivas para liberar espaço (hibernação, diário USN, pontos de restauração e paginação). Cada ação deve ter confirmação individual, verificação de retorno e rollback/recuperação testados; a própria documentação diz que a execução real desses comandos ainda não foi testada em Windows.

A camada C++ principal de dual boot faz chamadas a `check_install_preflight` com disco/GPT, BitLocker, Secure Boot e ESP em modo fail-closed. Isso não corrige automaticamente o script PowerShell separado. Até resolver os itens acima e executar testes nativos controlados em VM/disco descartável, o instalador gráfico e o script não devem ser anunciados como prontos para uso.


### Achado crítico adicional — remoção da partição de dados (P1)

Na função `gs::uninstall()` do snapshot, a validação do GUID da partição é:

```cpp
const bool guid_ok = g_simulacao || expected_guid.empty() ||
    (part_of_letter(...) && GUID == expected_guid);
```

Se `giraos.cfg` não existir, estiver ilegível ou não contiver `particao_dados=`, `expected_guid` fica vazio e a guarda passa. Se existir qualquer volume fixo chamado `GIRAOS_DATA` no mesmo disco de C:, a rotina pode executar `delete partition` com base apenas no rótulo, sem provar que o GUID corresponde à instalação que está sendo removida. O caso seguro é o inverso: GUID ausente/inválido deve bloquear a remoção da partição e exigir recuperação manual/inspeção, nunca liberar o delete. Também é necessário testar GUID divergente, arquivo de configuração truncado, partição homônima e simulação.

Esse achado é independente do fail-open no PowerShell e é um bloqueador direto para o modo Remover. Não habilitar o smoke test do Setup como gate de release até corrigir e adicionar testes específicos para esse caminho.


## Rodada de correção local — 2026-12-11 (não integrada à branch)

Com base nas skills de análise de firmware e padrões de segurança de memória consultadas, foi preparado um patch para o snapshot local `GiraOS_Elite_v4.8.4_GITHUB_VALIDATION.zip`:

- `tools/windows_setup/analise.hpp`: adiciona validação estrita de GUID GPT canônico e comparação case-insensitive.
- `tests/windows_setup_host_test.cpp`: adiciona casos para GUID ausente, truncado, inválido, divergente e correspondente.
- `tools/windows_setup/acoes.hpp`: no modo Remover, lê e valida o GUID e a identidade/disco da partição GIRAOS_DATA antes de alterar BCD ou ESP; exige GUID presente e válido quando o volume existe; repete a comparação antes de chamar DiskPart.
- `tools/windows_setup/Instalar-GiraOS-Windows.ps1`: BitLocker, UEFI e Secure Boot passam a ser tri-state; falha de consulta/estado não reconhecido permanece desconhecida e bloqueia DualBoot. Qualquer volume ainda criptografado também bloqueia.

Validação executada no ambiente local:
- Suíte Windows Setup host com GCC + ASan/UBSan: **32 PASS / 0 FAIL**.
- Build/teste integrado da árvore: **não executado**. `bash ./build.sh test` abortou no preflight de toolchain porque o ambiente tem Clang/LLD 17, enquanto o projeto exige major 18; `llvm-objcopy` também não teve versão reconhecida. MinGW e windres não estão instalados.
- PowerShell não está disponível neste ambiente; a alteração do script ainda precisa de parser/teste em Windows PowerShell 5.1/PowerShell 7.
- O patch foi empacotado localmente como `GiraOS_v4.8.4_security-fixes.patch` e o snapshot resultante como `GiraOS_Elite_v4.8.4_SECURITY_PATCHED.zip`. **Essas mudanças ainda não foram aplicadas à branch GitHub** e não devem ser tratadas como correção já publicada.

A consulta ao catálogo NVIDIA não encontrou skill específica para kernel/instalador Windows deste projeto. As skills NVIDIA disponíveis mais próximas são direcionadas a NemoClaw, OpenShell, DOCA/DPU ou auditoria do monorepo NVIDIA Elements e não foram aplicadas fora do escopo. Não foi instalada nenhuma skill; a seleção OMG consultada foi usada como referência de revisão, não como ferramenta executável.
