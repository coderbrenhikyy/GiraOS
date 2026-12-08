# GiraOS Elite v2.6 — Estado real

Tudo abaixo compila com `-Werror` em x86_64, ARM64, ARMv7 e RISC-V 64 (`./build.sh`, zero avisos),
passa na suíte de host com ASan+UBSan (**379 OK / 0 falhas**, `tests/_telq.cpp`) e foi exercitado no
QEMU 10.2 (OVMF/AAVMF). Renode **não está instalado** neste ambiente; não foi usado.

## Celular, rede e apps (pedido 2)
| Item | Onde | Teste | Ressalva |
| :--- | :--- | :--- | :--- |
| Ancoragem (hotspot) USB/BT/Wi-Fi/dados | `net/router.hpp` (NAT, DHCP, DNS), `net/ppp.hpp` | grupo `apps26` | Wi-Fi AP depende de placa com modo AP e driver; o Inspiron 5558 (Intel 3160/Dell 1707) **não tem driver Wi-Fi nativo no GiraOS** — use modem/celular USB ou cabo |
| Operadoras BR 2G–5G (Vivo, Claro, TIM, Algar, MVNOs; Oi/Nextel marcadas como desativadas) | `kernel/telephony/operators_br.hpp`, `at_modem.hpp` | `telefonia` | Requer modem USB com comandos AT (3GPP 27.007) |
| Lanterna | `ui/apps/app_lanterna.hpp`: luz de tela 2700–6500 K, LEDs do teclado, SOS/Morse, estrobo ≤3 Hz | `apps26` | Flash de câmera de celular exige driver I2C/GPIO: devolve "indisponível" |
| Contatos + discador, importação/exportação iCloud/Google (vCard/CardDAV) | `kernel/contacts.hpp`, `net/carddav.hpp` | `contatos` | Precisa de senha de app (Google/Apple) e rede |
| SMS (PDU GSM-7/UCS-2, multipartes) / RCS | `kernel/telephony/sms_pdu.hpp`, comando `sms` | `terminal26` | **RCS não é possível** sem acordo com operadora/Google Jibe: só SMS |
| Editores de foto e vídeo | `kernel/media/` (CLAHE, balanço de branco, inpainting, estabilização RTS) | `ciencia26` | Contraste local ×2,07; erro angular de branco 0,37° (vs 15,95°); inpainting 38,0 dB vs 10,8 dB; jitter 2,85→0,57 px — medidos em imagens sintéticas, não comparados com Photoshop/Premiere |
| Clima: local, alertas INMET, atualização a cada 30 min | `kernel/weather/`, app Clima, comando `clima` | `clima`, `terminal26` | Backtest (docs/clima-backtest.md): MAE 0,98 °C, 88,1% dentro de ±2 °C; chuva no curto prazo 94,6–99%. **Nenhuma previsão garante 90–100% para todos os dias** |
| Instalador refinado + ganso | `ui/apps/app_installer.hpp` | capturas `shots/v26/instalador` | — |

## Inspiron 5558 (pedido 3)
- **Dual boot pelo Windows:** `tools/windows_setup` → `GiraOS-Setup.exe` (GDI+, 7 etapas, modos
  Instalar ao lado / Substituir / Remover). Reduz C: com diskpart, cria `GIRAOS_DATA` (FAT32),
  grava `\EFI\GiraOS\BOOTX64.EFI` na ESP com SHA-256 relido, cria a entrada no bcdedit e no firmware.
  Autoteste 11/11 (`--autoteste`).
- **Dual boot no próprio GiraOS:** `kernel/installer_dual.hpp` (GPT + NVRAM); no teste E2E os bytes do Windows ficaram idênticos.
- **Carregador não original (equivalente ao ThrottleStop):** `arch/intel_pm.hpp` + comandos
  `desempenho` / `throttlestop` / `prochot`. Desliga BD PROCHOT (MSR 0x1FC bit 0), ajusta PL1/PL2 (RAPL 0x610)
  com guarda térmica (religa acima do limite). Testes `energia` 36/36 com MSRs simulados.
  No QEMU a função se recusa corretamente ("máquina virtual: MSRs de energia não são expostos").
- **Carregar a bateria:** nenhum software consegue isso sozinho. O BIOS/EC só libera a carga quando lê o chip
  DS2502 do adaptador (fio central). Por isso há `tools/dell_adaptador_id`: firmware AVR (ATmega328P, ex.: Arduino Nano/Pro Mini 16 MHz) que emula o chip
  1-Wire com o ID de 45/65/90 W (`dell_id_*.hex`, CRC 0xFB conferido com o projeto de referência, teste 15/15).
  É um circuito que você monta no fio central (sem pull-up extra: o notebook já tem o dele); siga o README e confira a ligação antes de energizar.
- `ec` lê o controlador embarcado (só leitura, sem escrever).

## Logs detalhados (pedido 5)
- **Instalador .exe:** `C:\GiraOS\Logs\instalador-windows-AAAA-MM-DD_HHhMM.md` — máquina, cada verificação,
  cada comando com código de saída e duração, script do diskpart, cfg (senha omitida), SHA-256 e resultado.
- **Dentro do GiraOS:** relatório de diagnóstico completo (`diagnostico` ou automático no boot) em
  `GIRAOS_DATA\GiraOS-Logs\` e na ESP: CPU/energia, carregador, discos, PCI, ACPI (tabelas em `acpi/`),
  falhas de cada driver. A partição `GIRAOS_DATA` aparece no Windows como uma unidade comum.
- `GiraOS-Setup.exe --copiar-logs` copia os relatórios do GiraOS para `C:\GiraOS\Logs`.

## Teste E2E (QEMU x86_64, disco Windows simulado)
O cfg gerado pelo Setup na ESP → menu de boot → tela de bloqueio "Rafael Gira" → senha → área de trabalho →
terminal com `rafael@inspiron-5558` → `desempenho`, `ec`, `clima`, `sms`, `diagnostico`
(`shots/v26/e2e_setup`).

## Limitações honestas
- O `GiraOS-Setup.exe` foi testado no **Wine 10** e no QEMU, **não em um Windows real**. Rode primeiro com
  `--simulacao` (ou marque "Modo simulação"): tudo é registrado e nada é alterado.
- Antes do modo real: faça backup, desative o BitLocker (ou anote a chave), a Inicialização Rápida e o Secure Boot (F2 no Dell).
- A pasta de perfil interna continua `/usuarios/admin` (usada por todos os apps); o nome de usuário, o host e o prompt seguem o cfg.
- Wi-Fi do Inspiron e a placa de rede Realtek não têm driver nativo; para rede use modem/celular USB (ancoragem) ou placa compatível (e1000/virtio).

## Relatório real do Inspiron 5558 (2026-12-07) e correções

O primeiro relatório do `GiraOS-Setup.exe` num Inspiron 5558 real (BIOS A18, i3-5005U, Patriot Burst 240 GB, Windows 10 Pro 22H2) mostrou cinco problemas. Todos foram corrigidos:

| Problema no relatório | Causa | Correção |
| :--- | :--- | :--- |
| "Redução permitida: não informada", mas o plano pedia 32 000 MB | o diskpart em pt-BR escreve `O número máximo de bytes recuperáveis é: 1538 MB`; o leitor esperava `(N MB)` | `analise.hpp: parse_querymax` entende pt-BR, en-US, es-ES, `(N MB)` e separador de milhar (6 vetores no `--autoteste`) |
| Só 1,5 GB reduzíveis com 184,8 GB livres | um arquivo que não pode ser movido no fim de C: | o Setup lê o evento 259 do Desfragmentador (`wevtutil`), nomeia o arquivo (paginação, hibernação, pontos de restauração, diário USN, MFT) e oferece o botão "Liberar espaço" |
| Mínimo de 8 GB para a partição de dados | exagerado: o GiraOS roda da ESP | mínimo de 1 GB, recomendado 4 GB, máximo 32 GB; margem de 128 MB abaixo do limite do Windows |
| Ponto de restauração antes da redução | a cópia de sombra é imóvel e diminui o limite | o ponto de restauração passa a ser criado depois da partição |
| ESP e entradas antigas não conferidas | 2 entradas "GiraOS Elite v2.6" já estavam no firmware | a ESP é montada só para leitura, o espaço livre é medido, o carregador existente é comparado e as entradas antigas são listadas e substituídas |
| Bateria 0% sem diagnóstico | só `GetSystemPowerStatus` | `powercfg /batteryreport /xml` informa a capacidade de projeto, a carga total, a saúde e os ciclos |

A paginação é desligada só por um boot: o valor original de `PagingFiles` fica em `HKLM\SOFTWARE\GiraOS\Setup\PagingFilesOriginal`. A tarefa `GiraOS\Retomar instalacao` reabre o Setup (`--retomar`), e a paginação é restaurada ao terminar a instalação ou ao fechar o Setup.

`GiraOS-Setup.exe --maquina-teste=inspiron5558` reproduz esse relatório real na interface sem consultar nem alterar o PC. O modo simulação fica travado, e "Reiniciar" não reinicia. As capturas 12 a 16 em `shots/v26/windows_setup/` foram feitas assim.
