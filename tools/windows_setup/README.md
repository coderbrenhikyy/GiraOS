# GiraOS Setup para Windows (GiraOS-Setup.exe) — Elite v4.8.3

Instalador gráfico nativo para Windows 10/11 (x86-64), otimizado para o **Dell Inspiron 15 5558**, que instala ou prepara o **GiraOS Elite v4.8.3**:

| Modo | O que faz | Windows / SSD |
|---|---|---|
| **Instalar ao lado do Windows (recomendado)** | Valida carregador AC, desativa a Inicialização Rápida (`HiberbootEnabled = 0`), exporta backup do BCD (`bcdedit /export`), reduz `C:`, cria `GIRAOS_DATA` (FAT32), grava `\EFI\GiraOS\BOOTX64.EFI` + `giraos.cfg` com SHA-256 na ESP e registra "GiraOS Elite" no firmware UEFI | Preservado (dual boot com menu GiraOS / Windows) |
| **Substituir o Windows** | Valida AC, desativa Inicialização Rápida, exporta backup do BCD, grava o GiraOS na ESP com `instalador=1` e configura o próximo boot; o Instalador do GiraOS só apaga o disco após confirmação final | Apagado somente após confirmação dentro do GiraOS |
| **Criar Pendrive Live USB** | Grava `\EFI\BOOT\BOOTX64.EFI`, `giraos.cfg` (`modo=live`), `giraos_disk\` e `GiraOS-Logs\` com verificação SHA-256 em um pendrive removível FAT32 | **SSD interno e Windows intocados** |
| **Remover o GiraOS** | Exporta backup do BCD, remove as entradas UEFI, apaga `\EFI\GiraOS` e a partição `GIRAOS_DATA` e devolve o espaço a `C:` | Volta a ser o único sistema |

Arquivo único: a interface GDI+ e o carregador UEFI x86-64 vão embutidos no `.exe` (recurso `GIRAOS_EFI`). O carregador vem **somente** embutido — nenhum arquivo ao lado do `.exe` é usado, por desenho, contra sideloading externo.

## Proteções específicas para o Dell Inspiron 15 5558

1. **Carregador AC obrigatório antes de particionar/instalar:** o verificador bloqueia o avanço se o notebook estiver na bateria e exibe alerta explícito quando a bateria está em **0% / 11,5 V** (comportamento típico do Inspiron 5558 com carregador sem chip de ID Dell no pino central).
2. **Inicialização Rápida desativada automaticamente:** grava `HiberbootEnabled = 0` em `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Power` antes de particionar ou gravar na ESP, evitando NTFS em estado hibernado.
3. **Backup automático do BCD:** executa `bcdedit /export C:\Program Files\GiraOS\Logs\BCD-backup-AAAA-MM-DD_HHhMM.bcd` antes de alterar entradas de inicialização.
4. **Dica oficial da Dell (UEFI):** se a entrada "GiraOS Elite" não aparecer automaticamente após reiniciar, entre no setup da BIOS em **`F2 → Boot Sequence → Add Boot Option`**, dê o nome `GiraOS Elite` e selecione o arquivo **`\EFI\GiraOS\BOOTX64.EFI`**. Para iniciar pelo Pendrive Live USB, pressione **`F12`** no logo da Dell e selecione o pendrive em *UEFI Boot*.

## Relatório detalhado

Todos os passos vão para `C:\Program Files\GiraOS\Logs\instalador-windows-AAAA-MM-DD_HHhMM.md`:
- inventário da máquina (fabricante, modelo, SKU, BIOS, CPU, RAM, bateria, versão do Windows);
- cada verificação (OK / AVISO / ERRO) e bloqueios de segurança;
- cada comando executado (`reg`, `diskpart`, `bcdedit`, `mountvol`, `manage-bde`, `powershell`, `schtasks`) com código de saída, duração e saída completa;
- `giraos.cfg` gravado (hash PBKDF2 omitido), SHA-256 do `BOOTX64.EFI` relido e caminho do backup do BCD.

A tarefa agendada `GiraOS\Copiar relatorios` (a cada logon) copia automaticamente `GIRAOS_DATA:\GiraOS-Logs\*` e `ESP:\EFI\GiraOS\logs\*` para a Área de Trabalho, em `GiraOS-Logs\`.

## Antes de instalar no Dell Inspiron 15 5558

1. Conecte o **carregador AC** e mantenha-o firme durante todo o processo.
2. Faça backup dos seus arquivos importantes.
3. Se o BitLocker estiver ativo, suspenda (`manage-bde -protectors -disable C:`) ou desligue.
4. Na BIOS (`F2`): **Boot List Option = UEFI**, **SATA Operation = AHCI** e **Secure Boot = Disabled**.
5. Execute `GiraOS-Setup.exe` como administrador. Para testar sem risco, use o **Modo simulação** ou crie primeiro um **Pendrive Live USB**.

## Se a tela "Espaço para o GiraOS" trava (ex.: "O Windows limita em 141 MB")

O Windows só deixa reduzir `C:` até o último arquivo que ele não consegue mover (paginação, hibernação, pontos de restauração, diário do NTFS). O Setup lê o evento 259 do Desfragmentador para saber qual é. Quando o Windows **não registrou** esse evento, o botão **Liberar espaço** (a partir da 4.6.0) tenta as causas comuns, uma a uma, medindo o limite depois de cada uma e parando assim que cabe o mínimo de 1 GB:

1. desligar a hibernação (`powercfg /h off`; desliga também a Inicialização Rápida — religue com `powercfg /h on` se quiser);
2. recriar o diário do NTFS (`fsutil usn deletejournal /d /n C:`);
3. apagar os pontos de restauração de `C:` (`vssadmin delete shadows /for=C: /all /quiet`) — **só se você autorizar numa pergunta separada**, porque não tem volta;
4. desligar a paginação por um boot (o PC reinicia; o Setup reabre sozinho e devolve a paginação ao terminar).

Antes de começar, o Setup mostra essa lista e pede confirmação. Se mesmo assim o Windows continuar limitando (arquivo de sistema no fim do volume), reduza `C:` com um particionador offline (ex.: GParted num pendrive), deixe 1 GB ou mais **não alocado** e abra o Setup de novo: ele detecta o espaço e o usa ("Método: Espaço não alocado").

Os mesmos quatro passos podem ser feitos à mão, num Prompt de Comando como administrador. Esta correção foi compilada (MinGW, `-Werror`) e a decisão de oferecer o botão tem teste de host; **a execução real dos comandos não foi testada num Windows** (o wine deste ambiente não roda o instalador).

## Linha de comando

| Opção | Efeito |
|---|---|
| `--simulacao` | Inicia em modo simulação (registra todos os comandos sem alterar o computador) |
| `--autoteste` | Valida SHA-256, PBKDF2 (RFC 7914), formato da senha, carregador embutido, `giraos.cfg` e leitura do GUID do `bcdedit`; grava `autoteste.txt` |
| `--copiar-logs` | Copia os relatórios do GiraOS para a Área de Trabalho, em `GiraOS-Logs` (usado pela tarefa agendada) |
| `--gerar-cfg=GUID` | Gera `teste-giraos.cfg` idêntico ao da instalação real |
| `--maquina-teste=inspiron5558` | Abre a interface com o perfil real do Inspiron 15 5558 em simulação forçada |
| `--retomar` | Retoma automaticamente após reinício sem arquivo de paginação |

## Compilação

```sh
./build.sh          # requer mingw-w64 (x86_64-w64-mingw32-g++ / windres) e build/x86_64/EFI/BOOT/BOOTX64.EFI
```

Saída: `build/windows/GiraOS-Setup.exe` (binário estático, sem DLLs externas).
