# GiraOS Elite v1.4 — estado real desta rodada

Este documento separa **o que foi auditado, corrigido, implementado e verificado** do **que continua pendente**, preservando a distinção rigorosa dos três ambientes de teste:

- **Simulador hospedeiro** (`./build.sh test`): kernel + interface + aplicações compilados no hospedeiro Linux sob **AddressSanitizer (ASan)** e **UndefinedBehaviorSanitizer (UBSan)**;
- **QEMU** (`./build.sh qemu` e `tests/qemu_v14_test.py`): imagens UEFI reais (`BOOTX64.EFI`, `BOOTAA64.EFI`, `BOOTARM.EFI`) executadas sobre **hardware emulado** (OVMF / AAVMF / AAVMF32);
- **Hardware físico**: **nenhum teste**. Nenhum PC, notebook, Raspberry Pi, celular, placa Intel e1000 física, controlador USB ou SSD NVMe real foi testado nesta rodada nem nas anteriores.

O histórico completo das rodadas anteriores permanece em [ESTADO-v1.3.md](ESTADO-v1.3.md) (núcleo preemptivo, SMP, xHCI, NVMe, AVX2, rotação) e [ESTADO-v1.2.md](ESTADO-v1.2.md) (rede TCP/IP, TLS 1.3, Navegador, Lume, Revela, Câmera, Estúdio, Pipo, Tempo de uso).

---

## 1. Resumo de verificação (v1.4)

| Verificação | Resultado | Ambiente |
|---|---|---|
| Compilação cruzada `-Wall -Wextra -Werror` (`./build.sh`) | **4/4 alvos sem avisos**: `BOOTX64.EFI` (5,4 MiB), `BOOTAA64.EFI` (5,0 MiB), `BOOTARM.EFI` (4,5 MiB, PE32 ARMv7) e objetos ELF `riscv64` (`RV64GC`) | Compilação (`clang++` + `lld`) |
| Testes unitários + fuzzing + segurança v1.4 | **1.042 aprovadas, 0 falhas** (eram 1.006 na v1.3; +36 novas verificações para GIF89a, perfil animado, 48 MiB, IPv6/ICMPv6/NDP/SLAAC + 5.000 quadros mutados, Intel e1000, detecção de hardware e `.gdrv` com SHA-256 e bloqueio de *path traversal*) | Simulador (ASan + UBSan) |
| ELFs `x86_64` gerados pelo GiraForge CC | **3/3 idênticos ao `gcc`/`g++`** (`c_app`, `c_torture`, `conta_cpp`) | Execução nativa Linux |
| Cenários de desktop em 4 resoluções (`640×480`, `1366×768`, `1920×1080`, `3840×2160`) | **4 × 53 = 212 aprovadas, 0 falhas** | Simulador (ASan + UBSan) |
| Vitrine 1280×720 + decodificadores independentes (`Pillow`, `wave`, `ffmpeg`) | **249 aprovadas, 0 falhas** — inclui validação independente por `Pillow` do GIF animado gerado a partir de vídeo H.264 MP4 (`v14_perfil_video.gif`) | Simulador (ASan + UBSan) |
| QEMU v1.4 (`tests/qemu_v14_test.py`): Intel e1000 nativo + IPv6 + Auto-Drivers HTTP/SHA-256 + boot ARMv7-A | **9/9 aprovadas, 0 falhas** | QEMU (`x86_64` + `armv7`) |
| QEMU núcleo preemptivo, SMP (`-smp 1/2/4`), falhas isoladas e pânico (`tests/qemu_kernel_test.py`) | **60/60 aprovadas, 0 falhas** (`x86_64` e `ARM64` GICv2/GICv3) | QEMU (`x86_64` + `arm64`) |
| QEMU USB nativo xHCI (`tests/qemu_usb_test.py`) | **20/20 aprovadas, 0 falhas** (`x86_64`, `ARM64`, UHCI, hub, BAR > 512 GiB) | QEMU (`x86_64` + `arm64`) |
| QEMU NVMe nativo (`tests/qemu_nvme_test.py`) | **20/20 aprovadas, 0 falhas** (`x86_64`, `ARM64`, firmware) | QEMU (`x86_64` + `arm64`) |
| QEMU rede de ponta a ponta (`tests/qemu_net_test.py x86_64`) | **10/10 aprovadas, 0 falhas** (virtio-net, DHCP, DNS, HTTP, TLS 1.3 e Internet real `https://example.com/` HTTP 200) | QEMU (`x86_64`) |
| Imagem SD Raspberry Pi (`tools/make_sd_image.py`) e ISO UEFI (`tools/make_iso.py`) | **OK**: imagem FAT32 64 MiB verificada por releitura + SHA-256; ISO GPT + El Torito 13,2 MB verificada | Software (sem hardware físico) |
| Hardware físico | **Não testado** | — |

---

## 2. Achados da auditoria e correções realizadas

1. **Central de Controle — bloco de Rede exibia estado estático falso (`ui/desktop_render.hpp`)**: o bloco "Rede" exibia sempre `"Sem rede"` e estado desligado mesmo quando havia interface conectada via DHCP. Corrigido para consultar `net::stack().up()` e exibir o endereço IPv4 real e o estado ativo do enlace.
2. **Tela de bloqueio — ícone de rede não refletia queda do enlace (`ui/desktop_render.hpp`)**: o indicador de rede no canto superior direito usava sempre a cor cheia. Corrigido para alternar entre cor ativa e esmaecida conforme `net::stack().up()`.
3. **Versão desatualizada hardcoded (`"1.0"`) em 3 pontos (`ui/apps/app_about.hpp`, `ui/apps/app_settings.hpp`, `ui/shell.hpp`)**: substituídos por `GIRAOS_NOME` / `GIRAOS_VERSAO` (`include/versao.hpp` → `"1.4"`).
4. **Redesenho ausente em `SettingsApp::go_page()` (`ui/apps/app_settings.hpp`)**: alternâncias programáticas de página não sinalizavam `request_redraw()`, causando atraso de um quadro nos alvos de clique; corrigido na própria `go_page()`.
5. **Sobreposição de subtítulo na página Conta (`ui/apps/app_settings.hpp`)**: detectada na inspeção visual das capturas em 1280×720; ajustados o texto e o espaçamento lateral dos botões.
6. **Segurança no gerenciador de drivers (`kernel/driver_mgr.hpp`)**:
   - bloqueio de *path traversal* (`../`, `/`, `\`, `.`) em identificadores de pacote (`is_safe_id()` aceita apenas `[A-Za-z0-9_-]`);
   - exigência obrigatória de SHA-256 completo (64 dígitos hexadecimais) — pacotes sem hash ou adulterados são rejeitados antes de tocar o VFS ou o volume de boot.
7. **E/S PCI privilegiada no simulador Linux (`arch/pci_access.hpp`)**: `pci::system_access()` protegia apenas por `__x86_64__`, executando `outl` privilegiado em *ring 3* no simulador hospedeiro. Corrigido para restringir acesso direto a portas PCI apenas a alvos bare-metal (`!defined(__linux__) && !defined(__APPLE__)`) e habilitar ECAM em RISC-V 64.
8. **Multicast IPv6 no Intel e1000 (`arch/e1000.hpp`)**: habilitado `RCTL.MPE` (`1 << 4`) para recepção de quadros multicast IPv6 (`33:33:...`) necessários para NDP e Router Advertisements.
9. **Portabilidade 32 bits ARMv7 (`include/types.hpp`, `kernel/heap.hpp`, `kernel/compat/x86emu.hpp`, `kernel/compat/a64emu.hpp`, `boot/uefi_boot.cpp`)**:
   - substituído `__int128` por `kstd::umul128`/`kstd::imul128` portáveis;
   - corrigido cabeçalho PE de `BOOTARM.EFI` (`0x01C4` → `0x01C2`, `EFI_IMAGE_MACHINE_ARMTHUMB_MIXED`) exigido pelo `AAVMF32`;
   - habilitação de VFP/NEON (`CPACR` cp10/cp11 + `FPEXC.EN`) na entrada de `efi_main` no ARMv7, eliminando exceção *Undefined OpCode* durante inicialização no `AAVMF32`.

---

## 3. Funcionalidades implementadas na v1.4

### 3.1 Aba de pesquisa integrada na pílula inferior (Dock)
- **Onde está**: `ui/desktop_render.hpp` (`render_dock`, `render_dock_search`), `ui/desktop.hpp` (`Popup::DOCK_SEARCH`, `search_filtered`, `activate_dock_search`), `ui/widgets.hpp` (`Hit::DOCK_SEARCH`, `Hit::DOCK_SEARCH_TAB`, `Hit::DOCK_SEARCH_WEB`).
- Cápsula interativa **Pesquisar** embutida diretamente na pílula inferior ao lado do botão Iniciar (recolhe graciosamente para botão de lupa em telas muito estreitas).
- Painel flutuante em vidro (GiraGlass) ancorado acima da pílula com **5 abas de filtro** (`Tudo`, `Apps`, `Arquivos`, `Ações`, `Web`, navegáveis por clique ou tecla `Tab`), acesso rápido, arquivos recentes, calculadora instantânea, busca em arquivos/apps/ações e busca direta na Web abrindo o Navegador Gira.

### 3.2 GIF animado na tela de bloqueio/perfil + Conversor nativo Vídeo → GIF + Limite de 48 MiB
- **Codificador GIF89a próprio (`kernel/gif_enc.hpp`)**: freestanding C++20, sem bibliotecas externas; quantização adaptativa por quadro (256 cores via corte mediano em histograma RGB555), *dithering* ordenado Bayer 4×4, extensão `NETSCAPE2.0` (loop infinito), *Graphic Control Extension* com atraso por quadro e compressão LZW de largura variável (9..12 bits).
- **Perfil animado (`ui/profile.hpp`)**: `UserProfile` suporta fotos estáticas e GIFs animados (`set_gif`, `set_animated_frames`, `tick(now_ms)`), cache circular anti-serrilhado por quadro, persistência em `/disco/usuario/foto.gif` (recarregado automaticamente no boot) e renderização animada em tempo real na **tela de bloqueio**, no **menu Iniciar** e em **Configurações → Conta**.
- **Conversor Vídeo → GIF em Configurações → Conta (`ui/apps/app_settings.hpp`)**: seleciona vídeos reais (`.mp4` H.264, `.mov`, `.m4v`, `.gvq` até 48 MiB) via `media::Source`, permite ajustar início (`-1s`/`+1s`), duração (`1–5 s`), taxa de quadros (`8/10/12/15 FPS`), enquadramento circular e zoom, pré-visualiza o quadro e exporta o GIF89a animado diretamente para `/disco/usuario/foto.gif` e `/usuarios/admin/perfil_video.gif`, aplicando-o imediatamente à tela de bloqueio.
- **Limite máximo de arquivo elevado para 48 MiB**: atualizado em `OmniFS::MAX_FILE_BYTES` (`kernel/vfs.hpp`, devolvendo `FsError::TOO_LARGE` acima de 48 MiB), `net::http::Client::MAX_BODY` (`net/http.hpp`), `SettingsApp::MAX_MEDIA_BYTES` e `drvmgr::MAX_PKG_BYTES`.

### 3.3 Detecção automática de hardware, download/instalação de drivers `.gdrv` e otimização por dispositivo
- **Inventário real de hardware (`arch/hw_detect.hpp`, `boot/uefi_boot.cpp`)**: lê PCI/PCIe (configuração real no bare-metal), ACPI FADT (`PM_Profile`), SMBIOS tipo 3 (`smbios_chassis`), CPUID/MIDR/SoC, framebuffer GOP, rede, áudio, armazenamento e entrada — **sem fabricar dispositivos ausentes**. Classifica automaticamente em **Computador desktop**, **Notebook**, **Tablet**, **Celular**, **Televisão**, **Dispositivo híbrido** ou **Máquina virtual** (`ui/device_class.hpp`).
- **Gerenciador automático de drivers (`kernel/driver_mgr.hpp`)**:
  - aplica otimizações locais imediatas adequadas ao dispositivo (pré-busca `soc::Tune`, modo Blt leve, alvos táteis, escala 150% em TV);
  - baixa catálogo `<repo>/manifest.gdrv` via HTTP/HTTPS (TLS 1.3), filtra apenas pacotes compatíveis com arquitetura e IDs reais (`pci:VVVV:DDDD`, `arch:*`, `soc:*`, `disp:*`), baixa cada `.gdrv` (até 48 MiB), valida **SHA-256 obrigatório**, rejeita pacotes adulterados ou com *path traversal*, salva em `/disco/drivers/<id>.gdrv` (e no volume de boot no modo firmware) e recarrega automaticamente no boot.
- **Interface e Terminal**: nova página **Configurações → Dispositivos e Drivers** (`PAGE_DRIVERS = 9`) com botões *"Detectar, Baixar e Otimizar"* e *"Otimizar local"*, mais comando `drivers` / `hw` / `dispositivos` (`otimizar`, `atualizar`, `repo <url>`) no GiraShell.

### 3.4 Driver Ethernet nativo Intel e1000/e1000e + Pilha IPv6/ICMPv6/NDP/SLAAC
- **Intel e1000 / e1000e (`arch/e1000.hpp`, integrado em `arch/net_native.hpp`)**: driver PCI MMIO nativo para 82540EM (`8086:100E`), 82545EM, 82574L (`8086:10D3`), I217/I219 com anéis RX/TX de 32 descritores na `.bss`, leitura de MAC por `RAL0`/`RAH0` ou EEPROM, detecção de enlace, `RCTL.MPE` e validação contra descritores RX hostis. Validado no QEMU com `-device e1000,netdev=e0` (DHCP + HTTP + download de drivers).
- **IPv6 (`net/ipv6.hpp`, integrado em `net/net.hpp`)**: endereço link-local EUI-64 (`fe80::`), Router Solicitation ao subir o enlace, autoconfiguração SLAAC `/64` via Router Advertisement, Neighbor Solicitation/Advertisement com cache NDP de 16 entradas, ICMPv6 Echo Request/Reply (`ping6`) e formatação RFC 5952 exibida em `rede` e *Configurações → Rede*.

### 3.5 Expansão de arquiteturas: ARMv7-A (bootável no QEMU) e RISC-V 64 (`RV64GC`)
- **ARMv7-A 32 bits (`arch/armv7/hal_arm32.cpp`)**: HAL completo (CP15 Generic Timer `CNTFRQ`/`CNTVCT`, UART PL011, modo firmware UEFI, virtio/ECAM, builtins aritméticos freestanding PE32). Compila `build/armv7/EFI/BOOT/BOOTARM.EFI` com `-Werror` e **inicializa de verdade no `qemu-system-arm` (`-machine virt -cpu cortex-a15`) com `AAVMF32_CODE.fd`** até a área de trabalho gráfica e o GiraShell.
- **RISC-V 64 (`arch/riscv64/hal_riscv64.cpp`)**: HAL completo (`rdtime` CSR, UART NS16550A, modo firmware UEFI, virtio/ECAM). Todos os módulos do kernel e bootloader compilam sem avisos para `riscv64-unknown-elf` (`-march=rv64gc -mabi=lp64d -Wall -Wextra -Werror`). *Ligação para PE32+ EFI de RISC-V não concluída porque o `lld-link` da toolchain atual não possui alvo `riscv64-unknown-windows` (requer empacotamento ELF→PE32+ ou `gnu-efi`/stub RISC-V; documentado honestamente na seção 8).*

### 3.6 Forma 3D — texturas procedurais, escultura de vértices e animação turntable
- **Em `ui/apps/app_forma.hpp`**:
  - 5 materiais/texturas procedurais avaliados em espaço local por pixel (`Liso`, `Xadrez`, `Madeira`, `Mármore`, `Grade`);
  - 3 deformações/escultura de malha (`Torcer`, `Onda`, `Afunilar`) aplicadas no rasterizador, no mapa de sombras, no arame e na exportação Wavefront `.obj`;
  - animação *turntable* em tempo real (`App::animating()` + botão ▶ na barra lateral).

---

## 4. Relatório de segurança

Auditoria realizada exclusivamente sobre o próprio código-fonte em ambiente local controlado (simulador ASan+UBSan e QEMU).

| Área | Situação v1.4 | Verificação |
|---|---|---|
| Gerenciador de drivers `.gdrv` | SHA-256 obrigatório (64 hex); rejeição de pacotes adulterados (1 bit) ou sem hash; sanitização estrita de `pkg.id` (`[A-Za-z0-9_-]`) bloqueando *path traversal* | Unitário (`tests/v14_tests.hpp`) + QEMU HTTP real (`tests/qemu_v14_test.py`) |
| Pilha IPv6 / ICMPv6 / NDP | Verificação de comprimentos de cabeçalho, checksum pseudo-header e limites de opções NDP; **5.000 quadros mutados** sem erro de memória | Simulador (ASan + UBSan) |
| Driver Intel e1000 | Validação de `EOP`, flags de erro e limites `14..1514` nos descritores RX antes de copiar memória | Unitário (`tests/v14_tests.hpp`) + QEMU |
| Codificador GIF89a + Limite 48 MiB | Limites explícitos (`MAX_DIM = 1024`, `MAX_FRAMES = 120`, `OmniFS::MAX_FILE_BYTES = 48 MiB`, `HTTP MAX_BODY = 48 MiB`); verificação com alocação exata de 48 MiB + recusa de `48 MiB + 1 B` (`FsError::TOO_LARGE`) | Simulador (ASan + UBSan) + Pillow |
| Fuzzing de parsers (imagens, áudio, compactados, FAT, MP4/H.264) | Mantido integralmente sob ASan+UBSan: 1.440 imagens + 480 áudios + 840 arquivos + 120 FAT + 600 MP4/H.264 mutados, **0 falhas de memória** | Simulador (ASan + UBSan) |
| Isolamento de falhas e privilégio | `x86_64`: 7/7 falhas isoladas (NX, W^X, página 0 ausente, 48 guardas de pilha); `ARM64`: 4/4 falhas suportadas pelo mapeamento do firmware; **tudo ainda executa em ring 0 / EL1** (sem isolamento de processos ring 3 / EL0 e sem IOMMU) | QEMU (`tests/qemu_kernel_test.py`: 60/60) |
| TLS 1.3 e raízes | 119 raízes carregadas, 116/116 autoassinaturas conferidas, TLS 1.3 validado contra OpenSSL e `https://example.com/` | Simulador + QEMU |

---

## 5. Relatório de desempenho

Medições desta rodada (QEMU TCG sem KVM e simulador no hospedeiro):

| Medida | Resultado v1.4 |
|---|---|
| Compositor SIMD (1920×1080 × 40, simulador CPU com AVX2) | Mistura: SSE2 `5,96` → AVX2 `3,13` ciclos/px (**1,90×**); Comparação: SSE2 `4,16` → AVX2 `2,86` (**1,45×**) |
| Lume paralelo 4 CPUs (QEMU TCG, bit a bit idêntico) | `x86_64`: `26 226 ms → 16 371 ms` (**1,60×**, FNV `0x9339B07B`); `ARM64`: `19 566 ms → 12 035 ms` (**1,62×**, FNV `0x7FDF7388`) |
| 3 threads de hash × 1 thread (QEMU `x86_64` `-smp 4`) | **1,91×** (CPUs 0–3 a 100%) |
| Leitura sequencial NVMe 32 MiB (QEMU TCG) | `x86_64`: `38 MiB/s` (841 ms); `ARM64`: `31 MiB/s` (1018 ms) |
| Divisão justa em 1 núcleo (2 laços sem ceder) | `x86_64`: `22,4% / 22,5%`; `ARM64`: `24,2% / 25,4%` |
| Uso de heap pós-boot no QEMU | `x86_64`: ~43 MiB usados / 935 MiB; `ARMv7-A`: ~18,9 MiB usados / 512 MiB |

---

## 6. Relatório de compatibilidade

| Alvo | Situação real |
|---|---|
| QEMU `x86_64` (`q35`, OVMF), `virtio-net`, **Intel e1000**, xHCI, NVMe, `-smp 1/2/4` | **Testado e aprovado** (modos nativo e firmware) |
| QEMU `ARM64` (`virt`, AAVMF), GICv2/GICv3, `virtio-net`, xHCI, NVMe, `-smp 1/2/4` | **Testado e aprovado** (modos nativo e firmware) |
| QEMU `ARMv7-A` (`virt`, Cortex-A15, `AAVMF32_CODE.fd`, `BOOTARM.EFI`) | **Testado e aprovado** (modo firmware UEFI: boot gráfico, desktop, GiraShell, `sys`/`drivers`/`mem`) |
| RISC-V 64 (`RV64GC`, `arch/riscv64/hal_riscv64.cpp`) | **Compilado sem avisos (`-Werror`) em objetos ELF**; não bootado no QEMU por ausência de empacotamento PE32+ EFI no `lld-link` |
| Raspberry Pi 3/4/5 (imagem SD via `tools/make_sd_image.py`) | Imagem FAT32 64 MiB gerada e verificada por SHA-256; **hardware físico não testado** (requer firmware UEFI `pftf`) |
| PCs reais, notebooks, celulares, tablets, Wi-Fi físico, câmeras UVC/CSI | **Não testados** |

---

## 7. Capturas e vídeo desta rodada

### Simulador (`docs/capturas/`)
- `v80_forma3d_textura_escultura.png` — Forma 3D com textura procedural mármore, deformação *Torcer* e rotação *turntable*
- `v81_pilula_pesquisa.png` — Aba de pesquisa integrada na pílula inferior (painel flutuante com 5 abas)
- `v82_pilula_pesquisa_filtro.png` — Pesquisa na pílula filtrando aplicativos
- `v83_config_drivers.png` — *Configurações → Dispositivos e Drivers* (detecção de hardware e perfil de otimização)
- `v84_config_video_gif.png` — *Configurações → Conta* com conversor nativo Vídeo → GIF (recorte, trecho e FPS)
- `v85_bloqueio_gif_q0.png` e `v86_bloqueio_gif_q1.png` — Tela de bloqueio exibindo o GIF animado gerado do vídeo em quadros distintos
- `v87_central_v14.png` — Central de Controle com estado real da rede

### QEMU — hardware emulado (`docs/capturas/qemu/`)
- `v14_demo_qemu_x86_64.mp4` — Vídeo H.264 (`1280×800`, 39 quadros do monitor QEMU) mostrando `x86_64` com Intel e1000, IPv6, download HTTP+SHA-256 de driver `.gdrv`, pílula com pesquisa e Central de Controle
- `v14_x86_64_area_trabalho.png` — Área de trabalho no QEMU `x86_64` com a nova pílula inferior com pesquisa
- `v14_x86_64_e1000_drivers.png` — Terminal no QEMU `x86_64` mostrando Intel e1000 (`pci:8086:100e`) ativo e pacote `x64-e1000-opt.gdrv` instalado
- `v14_armv7_bloqueio.png` e `v14_armv7_desktop.png` — Boot real de **ARMv7-A (32 bits UEFI)** no `qemu-system-arm` (`Cortex-A15`, `AAVMF32`)

---

## 8. O que NÃO foi concluído (e o motivo exato)

- **Wi-Fi nativo bare-metal e Bluetooth/Rádio/TV físicos**: exigem drivers específicos por chipset e blobs de firmware proprietários (Intel `iwlwifi`, Broadcom, Realtek, Qualcomm); sem hardware físico nem redistribuição de firmware proprietário.
- **ARM64 tabelas de página próprias (W^X e páginas de guarda)** e **isolamento de processos em ring 3 / EL0 + IPC**: continuam pendentes para uma rodada futura; o isolamento atual protege contra falhas entre threads de núcleo (e `x86_64` já possui W^X + NX + páginas de guarda).
- **RISC-V 64 bootável em PE32+ EFI**: o HAL e o sistema inteiro compilam sem avisos para `riscv64-unknown-elf`, mas falta um empacotador ELF→PE32+ EFI (o `lld-link` da toolchain atual não suporta `-target riscv64-unknown-windows`).
- **Câmera física (UVC/CSI) e acelerômetro para rotação automática por sensor**: dependem de hardware e drivers de barramento isócrono USB / I2C.
- **Validação em hardware físico real**: todas as execuções foram em simulador (ASan+UBSan) e QEMU (hardware emulado).

---

## 9. Relatório final por componente

| Componente | Corrigido / Aprimorado | Implementado na v1.4 | Testes e resultado | Virtual × físico | Limites restantes |
|---|---|---|---|---|---|
| Pílula inferior + Pesquisa (`desktop_render.hpp`, `desktop.hpp`) | — | Cápsula Pesquisar + painel 5 abas + busca Web | Vitrine + QEMU capturas | Simulador + QEMU | — |
| GIF89a + Vídeo→GIF + Bloqueio animado (`gif_enc.hpp`, `profile.hpp`, `app_settings.hpp`) | Redraw em `go_page()`, espaçamento na Conta | Codificador GIF89a, conversor MP4/GVQ→GIF, bloqueio animado | Unitário + Vitrine + Pillow independente | Simulador | Exportação até 48 quadros/128 px para perfil |
| Limite de arquivo 48 MiB (`vfs.hpp`, `http.hpp`, `driver_mgr.hpp`) | Limite anterior 8 MiB no HTTP | 48 MiB uniformes + `FsError::TOO_LARGE` | Unitário 48 MiB exatos + recusa 48 MiB+1 | Simulador | Limitado à RAM disponível no OmniFS |
| Hardware + Auto-Drivers (`hw_detect.hpp`, `driver_mgr.hpp`) | Guarda PCI no host; SHA-256 obrigatório; bloqueio *path traversal* | Inventário PCI/ACPI/SMBIOS, 7 categorias, catálogo `.gdrv` HTTP/SHA-256, página Ajustes + `drivers` | Unitário + QEMU HTTP real (`x64-e1000-opt.gdrv`) | Simulador + QEMU | Repositório padrão requer rede/servidor configurado; não compila drivers C binários em tempo real |
| Intel e1000/e1000e (`arch/e1000.hpp`, `net_native.hpp`) | `RCTL.MPE` para multicast IPv6 | Driver PCI MMIO nativo RX/TX com validação | Unitário + QEMU DHCP/HTTP/drivers | Simulador + QEMU | Sem MSI/IRQ; consulta no laço |
| IPv6 (`net/ipv6.hpp`, `net/net.hpp`) | — | EUI-64 `fe80::`, RS/RA SLAAC, NDP, ICMPv6 `ping6`, RFC 5952 | Unitário + 5.000 quadros fuzz + QEMU | Simulador + QEMU | TCP/UDP ainda priorizam IPv4; transporte IPv6 completo futuro |
| ARMv7-A 32 bits (`arch/armv7/hal_arm32.cpp`, `boot/uefi_boot.cpp`) | `__int128`, PE Machine `0x01C2`, VFP/NEON `CPACR`/`FPEXC` | HAL AArch32, builtins PE32, alvo `./build.sh` | Compilação `-Werror` + boot gráfico QEMU (`3/3`) | QEMU (`qemu-system-arm`) | Modo firmware cooperativo (sem preempção AArch32) |
| RISC-V 64 (`arch/riscv64/hal_riscv64.cpp`) | ECAM e `CpuArch::RISCV64` | HAL `RV64GC` (`rdtime`, NS16550A) | Compilação ELF `-Werror` | Compilação apenas | Falta empacotamento PE32+ EFI para boot UEFI |
| Forma 3D (`app_forma.hpp`) | — | 5 texturas procedurais, 3 deformações de malha, animação *turntable* | Vitrine + exportação OBJ | Simulador | Sem texturas bitmap UV externas |
| UI/UX (Central, Bloqueio, Sobre, Shell) | Rede da Central, ícone Wi-Fi bloqueio, versão `"1.0"`→`"1.4"` | Identidade consistente v1.4 | Vitrine + QEMU | Simulador + QEMU | — |

---

## 10. Licenças

Nenhum código ou binário proprietário de terceiros foi adicionado na v1.4. Todo o código novo (`gif_enc.hpp`, `e1000.hpp`, `hw_detect.hpp`, `driver_mgr.hpp`, `ipv6.hpp`, `hal_arm32.cpp`, `hal_riscv64.cpp`, `v14_tests.hpp`, `qemu_v14_test.py`) é autoral, escrito em C++20 freestanding / Python a partir de especificações públicas (GIF89a, Intel 8254x SDM, RFC 4861/4862/5952, UEFI 2.10, ARMv7-A ARM, RISC-V Privileged Spec). As fontes OFL (`Inter`, `JetBrains Mono`, `Source Serif 4`) e a `GiraSans` mantêm suas licenças em `docs/licencas/`.

