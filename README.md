# GiraOS Elite v4.8.3

## Status real da v4.8.3 (leia primeiro)
- **Foco total em x86_64** para o Dell Inspiron 15 5558; o `giraos.yml` deixou de compilar ARM64, ARMv7 e RISC-V nesta branch.
- **CI:** `.github/workflows/dell5558-x86.yml` (build x86_64, testes de host, instalador no Wine e teste de USB no QEMU).
- **Implementado nesta versao:** xHCI (contagem de interfaces e memoria de slots); Ring 3 (libera frames e slot do primeiro processo ao sair); /usuarios em `giraos_disk/usuarios/` (caminhos fora de /disco e /usuarios sao recusados); instalador (reinstalar nao apaga `giraos_disk`; apagar tudo so com `erase_existing`); instalador Windows (desinstalacao pela chave `dados=`, logs em `Área de Trabalho\GiraOS-Logs`); log (UI_STALL virou aviso; persistencia a cada 5 s); energia do Inspiron 5558 (PL1 nao fica acima do PL2); `installer_audit` com codigo de erro.
- **Nao funciona ou nao foi validado:** Wi-Fi QCA9565 nativo sem associacao; Bluetooth AR3012 sem firmware no repositorio e sem recepcao de ACL; audio sem inicializacao no boot; OOBE com botoes cortados em 640x480; telefone e SMS sem modem; /usuarios validado so no simulador de host.

Nada disto foi testado no Dell 5558 nesta versão.

Sistema operacional proprio (C++20 freestanding) otimizado para hardware real (**Dell Inspiron 5558** — Intel Core i3-5005U Broadwell, Intel HD Graphics 5500, Qualcomm Atheros QCA9565 Wi-Fi + AR3012 Bluetooth, Realtek RTL810xE/RTL8168, SSD SATA/NVMe GPT) nesta versao, apenas x86_64.

## Novo na v4.8.2: Assistente de IA
- **App Assistente** (`ui/apps/app_claude.hpp`): conversa com Claude ou com provedores de plano gratuito (Gemini, Groq, OpenRouter, Mistral, Cerebras), Ollama local ou outro endereco compativel. A aba Conectar tem o passo a passo de cada provedor; a chave fica so na memoria.
- **Auditoria completa**: o botao Auditoria le o registro de voo e o estado do sistema, lista achados por gravidade, corrige configuracao e arquivos e salva correcoes de codigo como pacote `.md` em `/disco/assistente/atualizacoes/`, para aplicar no PC com `tools/giradev`.
- **Piloto automatico**: so leitura e gravar em `/disco/assistente/` rodam sem perguntar; o resto pede autorizacao. Testes: `make test-claude`.
- **Dev ao vivo**: `tools/live/giralive.py` (GiraOS no QEMU) e `tools/live/fake_ai_server.py` (IA falsa para testes). Detalhes em `tools/live/README.md` e no `CHANGELOG.md`.

## Destaques da v4.1
- **GiraDev Autonomo (`tools/giradev/`):** auditoria estatica, execucao automatizada de gates ASan+UBSan e geracao de relatorio completo (`python3 -m tools.giradev audit`).
- **Energia & Carga Forcada Segura Dell 5558 (`arch/dell_safe_charge.hpp` + `tools/dell_adaptador_id/`):** desbloqueio de `BD PROCHOT` (`MSR 0x1FC`), controle ACPI EC/SMBus `00:1f.3` (BQ24735/ISL88731 + Smart Battery), maquina de estados *Safe Trickle-to-Nominal* (256–512 mA em 0–5%, 768–1152 mA abaixo de 40 °C), protecao termica (< 0 °C e >= 45 °C), protecao de tensao e emulador de hardware 1-Wire `PS_ID` DS2502.
- **Instalador >4 GB (64-bit LBA48) & Persistencia Silenciosa:** `kernel/installer_stream64.hpp` (streaming LBA48 + chunks automaticos < 2 GiB) e `kernel/persist_journal.hpp` (RW silencioso com WAL Journal CRC32 e compactacao segura).
- **Drivers Nativos & Conectividade Total:** Intel HD 5500 (`arch/intel_hd5500.hpp`), Wi-Fi QCA9565 (`net/wifi_qca95xx_pcie.hpp`), Ethernet Realtek RTL8168 (`net/rtl8168.hpp`), Bluetooth AR3012 + PAN/BNEP (`net/bt_ar3012_stack.hpp`), USB Universal `xHCI`/`EHCI`/BOT/UASP/HID/XInput/MTP/PTP (`arch/usb_universal.hpp`) e Ancoragem USB `RNDIS`/`CDC-ECM`/`CDC-NCM` (`net/usb_tethering.hpp`).
- **UI/UX High-End Minimalista (`ui/flyouts_v4.hpp` + `ui/shell_v4.hpp`):** Flyout de Wi-Fi, Flyout de Bluetooth (com PAN), Coordenador de Barra com exclusividade mutua, Gerenciador de Arquivos Unificado e Indicador Real de Bateria.

## Validacao Local
```sh
make -j4 test-v24
make test-v4
make test-v4-extreme
sh tools/giradev/gate_host.sh
python3 -m tools.giradev audit --repo .
```
