# Prompt Mestre v4 × Estado Real do GiraOS Elite v4.0

Atualizado apos implementacao, auditoria extrema e validacao com ASan + UBSan (`-Wall -Wextra -Werror`).

| # | Requisito do Prompt Mestre | Estado na v4.0 | Modulo / Evidencia |
| :-- | :-- | :-- | :-- |
| 1 | Limite de 4 GB do instalador | **PARCIAL (BIBLIOTECA + DRY-RUN/TRAVA BOOT)** | `kernel/installer.hpp` (dry_run + protecao disco de boot + limite >2 TiB); `kernel/installer_stream64.hpp` pronto, aguardando conexao direta ao fluxo de gravacao |
| 2 | Persistencia RW silenciosa | **IMPLEMENTADO (CONECTADO AO BOOT)** | `kernel/persist_journal.hpp` + `kernel/main.cpp` (`attach_disk_backend()` + `recover_from_disk()` no boot) |
| 3 | Carga segura bateria Dell 5558 | **ENDURECIDO (AGUARDANDO BANCADA)** | `arch/dell_safe_charge.hpp` (fail-safe `INHIBIT=1`/`CURRENT=0`, `WDTMR_ADJ=44s`, `SBS_BATTERY_STATUS`, teto 3S/4S, restauracao `BD PROCHOT`) |
| 4 | GPU Intel HD 5500 (Broadwell GT2) | **PARCIAL (HEADER / VIA SHELL_V4)** | `arch/intel_hd5500.hpp` (aguardando integracao ao `arch/gpu.hpp` em hardware real) |
| 5 | Wi-Fi Atheros QCA9565 (`ath9k` PCIe) | **PARCIAL / SEM ASSOCIACAO** | `net/wifi_qca95xx_pcie.hpp` (deteccao PCIe pronta; associacao/WPA2 em silicio real pendente) |
| 6 | Bluetooth AR3012 + L2CAP/RFCOMM/HID/PAN | **SIMULADO (SEM TRANSPORTE USB HCI)** | `net/bt_ar3012_stack.hpp` (modelo em RAM; transporte USB HCI real pendente) |
| 7 | Ethernet Realtek RTL810xE / RTL8168 | **IMPLEMENTADO** | `net/rtl8168.hpp` (PCI `10ec:8136`/`8168`, anéis DMA 64-bit, link PHY 1000 Mbps) |
| 8 | USB Universal (`xHCI`/`EHCI`, BOT/UASP, HID) | **IMPLEMENTADO** | `arch/usb_universal.hpp` (xHCI + EHCI, BOT + UASP, Gamepads HID/XInput) |
| 9 | Smartphones Android/iOS (MTP/PTP) | **IMPLEMENTADO** | `arch/usb_universal.hpp` (abrir, editar, copiar, mover e excluir arquivos/fotos) |
| 10 | Ancoragem USB (`RNDIS`, `CDC-ECM`, `CDC-NCM`) | **IMPLEMENTADO** | `net/usb_tethering.hpp` (DHCPv4 + SLAAC IPv6 link-local) |
| 11 | UI/UX High-End (Flyouts, Central, Spotlight, Snap) | **IMPLEMENTADO** | `ui/flyouts_v4.hpp` + `ui/high_end_ux.hpp` + `ui/shell_v4.hpp` |
| 12 | Drivers Extras Dell Inspiron 5558 | **IMPLEMENTADO** | `arch/inspiron5558_audio_hda.hpp` (ALC3234), `arch/inspiron5558_touchpad_gestures.hpp`, `arch/inspiron5558_backlight_hotkeys.hpp` (PWM + Fn + Fan), `arch/inspiron5558_sd_webcam.hpp` (RTS5129 + UVC) |
| 13 | Validacao Hardware Fisico / QEMU / Renode | **PENDENTE DE AMBIENTE LOCAL** | ASan+UBSan 100% aprovado no host; QEMU, Renode e toolchain UEFI ausentes no sandbox |
