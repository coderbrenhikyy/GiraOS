# GiraOS Elite v2.5 — Estado real

Revisão completa da árvore da v2.4: erros de compilação, arquivos e funções soltas,
integração dos drivers e do Instalador. Tudo abaixo foi compilado com `-Werror` nas
4 arquiteturas e testado (host com ASan/UBSan e QEMU 10.2 com OVMF/AAVMF).

## Correções de build (a v2.4 não compilava/linkava)
- `kernel/runtime.cpp`: símbolos freestanding que faltavam no link UEFI
  (`__security_cookie`/`__security_check_cookie`, `atexit`, `__cxa_atexit`/`__dso_handle`,
  divisão de 128 bits). Removido o "KASLR" falso (`g_kaslr_slide` fixo, nunca usado).
- `boot/uefi_boot.cpp`: `efi_main` semeia o cookie de pilha antes de qualquer função protegida.
- `kernel/media/editor.hpp`: sem `__int128` (não existe no ARMv7).
- `net/tls.hpp`: campo `allow_weak_rng` que os testes usavam e não existia.
- `tests/installer_audit.cpp` (formatos `%llu`), `tests/make_fixtures.py` (ld64.lld detectado, não fixo em `-18`).

## Drivers
- `arch/virtio_rng.hpp` reescrito e **ligado** nos HALs x86_64/ARM64/ARMv7 (antes ninguém chamava).
- `arch/virtio_input.hpp`: invalidação de cache DMA no `poll()` (ARM64 lia eventos velhos).
- `arch/cache.hpp`: `CLIDR` usava `3*lv` (lia a L1 no campo da L2); agora `3*(lv-1)`.
- `arch/xhci.hpp` + `arch/usb_msc.hpp` (**novo na integração**): interface 08h/06h/50h detectada,
  endpoints bulk IN/OUT configurados, transferência síncrona com buffer de rebate DMA de 32 KiB.
  O anel de eventos é compartilhado com a thread de entrada: trava atômica + fila de eventos HID
  adiados (nenhum relatório de teclado/mouse é perdido durante I/O de disco).
  Limitação: sem `reset_recovery` — um STALL desativa o disco até reiniciar; só LUN 0; sem UAS.
- `kernel/fat32_rw.hpp` + HALs: o disco de boot é identificado mesmo se a montagem FAT32 falhar
  (casamento por partição/assinatura ou por tamanho + BPB) e fica fora da lista de destinos.

## Instalador
- `kernel/installer.hpp`: multiarquitetura (PE32+ x86_64/AArch64, PE32 ARMv7), grava
  `EFI/BOOT/<BOOTX64|BOOTAA64|BOOTARM>.EFI`.
- `ui/apps/app_installer.hpp`: uma única classe (antes havia duas versões soltas), etapas
  Boas-vindas → Disco → Revisão/pré-checagem → Instalação → Concluído; pré-checagem real
  (disco gravável, não é o de boot, espaço, PE nativo, SHA-256, bateria), cópia da GPT e
  restauração em caso de falha, tempo medido com o relógio real.
- `ui/shell.hpp`: `instalar` (GUI), `instalar discos`, `instalar --disco X --confirmar X
  [--sem-sha] [--bateria-min N]` usando o mesmo backend `installer_v21::install_flow`.
  `sys` imprime relatórios de várias linhas sem cortar (L3 aparecia truncada).

## Arquivos soltos
- Removido `ui/font.hpp` (fonte 8x8 sem nenhuma referência; o sistema usa `gfont.hpp`/`ofont.hpp`).
- `arch/usb_msc.hpp` agora é usado pelo xHCI e testado (`test_usb_msc`, disco simulado).

## Resultados
| Teste | Resultado |
| :--- | :--- |
| `./build.sh` (x86_64, ARM64, ARMv7, RISC-V 64) | sem avisos (`-Werror`) |
| `giraos_sim unit` (ASan + UBSan) | 2987 verificações, 0 falhas |
| `installer_audit` | 23 comportamentos corretos, 0 defeitos |
| QEMU x86_64: Instalador GUI em NVMe | concluído, SHA-256 verificado |
| QEMU x86_64/ARM64: `instalar --disco usb0` | concluído, SHA-256 verificado |
| QEMU x86_64/ARM64: boot pelo pendrive instalado | desktop + "Persistencia nativa FAT32 R/W: ativa" |

## Não validado / limitações
- Hardware físico (nenhum teste em silício nesta entrega).
- ARMv7: compila, mas não há firmware AAVMF32 no ambiente para boot no QEMU.
- RISC-V 64: compila; boot não testado nesta revisão.
- Renode não disponível no ambiente.
- Bluetooth/Wi-Fi seguem congelados (precisam de isócrono e ligação ao xHCI).
