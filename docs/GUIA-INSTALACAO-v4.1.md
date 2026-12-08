# GiraOS Elite v4.1 — Guia de Instalação e Manual Dell Inspiron 15 5558

Este guia cobre a instalação segura do **GiraOS Elite v4.1** em computadores UEFI x86-64, com instruções dedicadas ao **Dell Inspiron 15 5558** (CPU Intel Broadwell-U, Intel HD Graphics 5500, SSD SATA AHCI).

## 1. Pré-requisitos de Segurança (Dell Inspiron 15 5558)

1. **Carregador AC conectado (obrigatório):** no Dell Inspiron 15 5558, quando a bateria está em **0% / 11,5 V** (ou com carregador sem chip de identificação Dell no pino central), qualquer desconexão do cabo durante o particionamento causa desligamento imediato e pode corromper o SSD. O `GiraOS-Setup.exe` bloqueia a instalação se o carregador AC não estiver conectado.
2. **Backup prévio:** copie seus arquivos pessoais importantes antes de alterar partições.
3. **BitLocker:** caso esteja ativo na unidade `C:`, suspenda (`manage-bde -protectors -disable C:`) ou desative antes de instalar.
4. **Configuração da BIOS/UEFI (`F2` ao ligar):**
   - **Boot List Option:** `UEFI`
   - **SATA Operation:** `AHCI` (não usar RAID)
   - **Secure Boot:** `Disabled` (o carregador `BOOTX64.EFI` do GiraOS não é assinado pela Microsoft)

## 2. Métodos de Instalação pelo Windows (`GiraOS-Setup.exe`)

Execute `GiraOS-Setup.exe` como administrador. O instalador oferece quatro modos:

1. **Instalar ao lado do Windows (Recomendado):**
   - Valida o carregador AC;
   - Desativa automaticamente a Inicialização Rápida do Windows (`HiberbootEnabled = 0` no Registro);
   - Exporta backup automático do menu de boot (`bcdedit /export` em `C:\GiraOS\Logs\BCD-backup-*.bcd`);
   - Reduz `C:` com segurança (ou usa espaço não alocado) e cria a partição FAT32 `GIRAOS_DATA`;
   - Grava `\EFI\GiraOS\BOOTX64.EFI` e `giraos.cfg` na ESP com conferência SHA-256, mantendo `\EFI\Microsoft` intocado;
   - Registra `GiraOS Elite` no firmware UEFI e agenda a cópia dos logs para `C:\GiraOS\Logs`.
2. **Criar Pendrive Live USB (Sem alterar o SSD):**
   - Ideal para testar o GiraOS Elite v4.1 antes de mexer nas partições internas;
   - Grava `\EFI\BOOT\BOOTX64.EFI`, `giraos.cfg` (`modo=live`), `giraos_disk\` e `GiraOS-Logs\` com verificação SHA-256 em um pendrive removível FAT32;
   - Reinicie o notebook, pressione **`F12`** no logo da Dell e selecione o pendrive em *UEFI Boot*.
3. **Substituir o Windows:**
   - Prepara o GiraOS na ESP com `instalador=1` após validar AC, desativar Inicialização Rápida e exportar o backup do BCD;
   - O disco só é apagado após confirmação explícita dentro do Instalador do GiraOS no próximo boot.
4. **Remover o GiraOS:**
   - Exporta backup do BCD, remove as entradas UEFI, apaga `\EFI\GiraOS` e `GIRAOS_DATA` e oferece estender `C:`.

## 3. Se o GiraOS não aparecer no boot do Dell Inspiron 15 5558

Em algumas revisões de firmware Dell (como BIOS A18), a ordem UEFI pode ignorar entradas adicionadas via Windows. Use o procedimento oficial da Dell:

1. Reinicie o notebook e pressione **`F2`** para abrir o setup UEFI.
2. Acesse **`Boot Sequence`** → clique em **`Add Boot Option`**.
3. Em *Boot Option Name*, digite **`GiraOS Elite`**.
4. Em *File Name*, navegue até a partição EFI e selecione **`\EFI\GiraOS\BOOTX64.EFI`**.
5. Salve com **Apply** → **Exit**. Você também pode alternar manualmente pressionando **`F12`** no logo da Dell.

## 4. Comandos Essenciais do GiraShell (Terminal)

Após entrar no GiraOS Elite v4.1, abra o Terminal (**GiraShell**) para inspecionar o hardware e gerar relatórios:

| Comando | Função |
|---|---|
| `hw` | Exibe CPU, barramento PCI, resumo v4.1 do Dell Inspiron 15 5558 e inventário de drivers |
| `rede` | Mostra IPv4/IPv6, DHCP, ARP e estado honesto de Ethernet Realtek, USB Tethering e Wi-Fi QCA9565 |
| `disco` | Lista SSDs/discos físicos, tabela GPT, partição ESP, NVMe e estado de persistência (`GIRAOS_DATA`) |
| `log [erros\|avisos\|N]` | Exibe o registro de diagnóstico do kernel em pt-BR com filtro por severidade ou quantidade |
| `v4` / `inspiron` | Resumo compacto dos subsistemas v4.1 (persistência, GPU, áudio, rede, energia Dell) |
| `desempenho ligar` | Remove a limitação de clock (`BD PROCHOT`) causada por carregador Dell não identificado, com guarda térmica |
| `diagnostico` | Grava relatório completo em Markdown em `GIRAOS_DATA\GiraOS-Logs\ultimo.md` |

## 5. Matriz Honesta de Hardware — Dell Inspiron 15 5558

| Componente | Estado no GiraOS Elite v4.1 | Observação |
|---|---|---|
| CPU Intel Broadwell-U (i3/i5/i7-5xxxU) | Suporte completo | SMP ativo; controle `BD PROCHOT` / `PL1`/`PL2` via `desempenho` |
| Vídeo Intel HD Graphics 5500 | Suporte completo | Framebuffer UEFI GOP + compositor nativo |
| Armazenamento SSD SATA AHCI | Suporte completo | Exige `SATA Operation = AHCI` na BIOS |
| USB 3.0 xHCI, teclado ABNT2 e touchpad | Suporte completo | Gestos e mapeamento de teclas mortas nativos |
| Áudio Realtek ALC3234 (Intel HDA) | Suporte completo | Driver HDA nativo |
| Ethernet Realtek RTL810xE / RTL8168 | Driver nativo v4.1 | `net/rtl8168.hpp` |
| USB Tethering (smartphone via cabo USB) | Driver nativo v4.1 | Suporta `RNDIS`, `CDC-ECM` e `CDC-NCM` (`net/usb_tethering.hpp`) |
| Wi-Fi Dell DW1707 (Qualcomm QCA9565) | Experimental / parcial | `net/wifi_ath9k_pcie.hpp`; depende de hardware/firmware real — prefira Ethernet ou USB Tethering |
| Bateria e carregador (ACPI / EC Dell) | Leitura e diagnóstico | Carga física depende do chip de ID Dell no pino central do adaptador (`docs/CARGA-INSPIRON-5558.md`) |
