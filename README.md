# GiraOS Elite v4.1

Sistema operacional proprio (C++20 freestanding) otimizado para hardware real (**Dell Inspiron 5558** — Intel Core i3-5005U Broadwell, Intel HD Graphics 5500, Qualcomm Atheros QCA9565 Wi-Fi + AR3012 Bluetooth, Realtek RTL810xE/RTL8168, SSD SATA/NVMe GPT) e plataformas x86_64/ARM64.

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
