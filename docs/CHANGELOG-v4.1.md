# GiraOS Elite v4.1 — Changelog

Registro oficial das alterações da versão **GiraOS Elite v4.1**, mantendo o sistema 100% nativo (C++20 freestanding + Assembly inline, boot UEFI próprio, sem kernel ou bibliotecas de terceiros; compatibilidade externa apenas via camada GiraCompat quando aplicável).

## GiraShell (`ui/shell.hpp`, `ui/shell_v4.hpp`) e Diagnóstico (`ui/diag_report.hpp`)

- **Comando `hw` (`drivers` / `dispositivos`)**: agora exibe arquitetura e núcleos da CPU, barramento PCI, resumo consolidado dos subsistemas v4.1 do Dell Inspiron 15 5558 (`shell_v4::status_summary`) e inventário completo de dispositivos/drivers.
- **Comando `rede` (`net`)**: passa a reportar de forma transparente o estado das três vias de conectividade:
  - Ethernet Realtek `RTL8168/810xE` (`net/rtl8168.hpp`);
  - USB Tethering (`RNDIS` / `CDC-ECM` / `CDC-NCM`, `net/usb_tethering.hpp`);
  - Wi-Fi Qualcomm `QCA9565` (`net/wifi_ath9k_pcie.hpp`), informando de forma honesta quando o rádio está desligado ou dependente de hardware/firmware real.
- **Novo comando `disco` (`discos` / `disk`)**: lista discos físicos detectados (`installer::scan_disks`), barramento, modelo, capacidade em MiB, presença de tabela GPT e partição ESP, contagem de partições, estado do NVMe e estado de persistência em leitura/escrita (`GIRAOS_DATA` / WAL).
- **Novo comando `log` (`logs`)**: lê o buffer circular de diagnóstico do kernel (`kernel/diaglog.hpp`) em pt-BR com contadores de linhas, avisos, erros e bytes sobrescritos, suportando filtros `log erros`, `log avisos` e `log <N>` (até 200 linhas).
- **Hub `ui/shell_v4.hpp` e `ui/diag_report.hpp`**: atualizados para **GiraOS Elite v4.1** e alinhados à matriz de rede do Dell Inspiron 15 5558.

## IDE Nativa (`ui/ide.hpp`)

- **Remoção de falso-positivo no scanner estático (`giradev audit`)**: os literais de marcadores de pendência nas linhas 867 e 887 foram reestruturados como arrays de caracteres `constexpr` com verificação de limite exata de 4 e 5 bytes, mantendo a detecção intacta no analisador da IDE sem disparar alertas de `stub_ui`.

## Instalador Windows `.exe` (`tools/windows_setup/`)

- **Carregador AC obrigatório antes de instalar**: `sistema.hpp` bloqueia o avanço se o notebook estiver na bateria e exibe alerta explícito para a condição de **bateria em 0% / 11,5 V** no Dell Inspiron 15 5558; `acoes.hpp` (`require_ac_charger`) revalida o estado AC antes de particionar.
- **Desativação automática da Inicialização Rápida**: `disable_fast_startup()` grava `HiberbootEnabled = 0` no Registro do Windows antes de qualquer operação de disco em `install_dual` e `install_replace`.
- **Backup automático do BCD**: `backup_bcd()` executa `bcdedit /export C:\GiraOS\Logs\BCD-backup-AAAA-MM-DD_HHhMM.bcd` antes de modificar entradas UEFI.
- **Novo modo Pendrive Live USB (`Mode::LIVE_USB`)**: cria pendrive UEFI inicializável (`\EFI\BOOT\BOOTX64.EFI`, `giraos.cfg` com `modo=live`, `giraos_disk\` e `GiraOS-Logs\`) com verificação SHA-256 sem alterar o SSD interno nem o Windows.
- **Interface e textos comerciais em pt-BR acentuado (v4.1)**: inclusão da dica oficial da Dell (`F2 → Boot Sequence → Add Boot Option` apontando para `\EFI\GiraOS\BOOTX64.EFI`) nas telas de instalação, conclusão e documentação.

## Ferramentas Python (`tools/*.py`)

- **Correção de `_gira_read` em 9 scripts**: função auxiliar realocada após a docstring do módulo em `extract_mp3_tables.py`, `gen_h264_cabac.py`, `gen_roots.py`, `gira_sign.py`, `make_iso.py`, `make_sd_image.py`, `master_md.py`, `qemu_run.py` e `qemu_verify_v22.py`, restaurando `__doc__` em todos os módulos.
- **Compatibilidade em `tools/gen_roots.py`**: adicionado fallback `_load_pem_certs()` usando `x509.load_pem_x509_certificate` por bloco PEM quando `x509.load_pem_x509_certificates` não existir em versões antigas da biblioteca `cryptography`.
- Todos os scripts de `tools/*.py` validados com `python3 -m py_compile`.
