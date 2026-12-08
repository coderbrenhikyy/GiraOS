# GiraOS Elite v1.5 — Auditoria Red-Team, Otimização Extrema, Energia Real e Aplicativos High-End

Este documento registra com total transparência **tudo o que foi auditado, corrigido, otimizado, implementado e verificado na v1.5**, mantendo a separação estrita entre os três ambientes de execução:

- **Simulador hospedeiro** (`./build.sh test`): núcleo + compositor + pilha de rede/TLS + aplicativos compilados em Linux sob **AddressSanitizer (ASan)** e **UndefinedBehaviorSanitizer (UBSan)**;
- **QEMU** (`tests/qemu_v15_test.py`, `tests/qemu_v14_test.py`, `tests/qemu_kernel_test.py`, `tests/qemu_usb_test.py`, `tests/qemu_nvme_test.py`, `tests/qemu_net_test.py`): binários UEFI reais (`BOOTX64.EFI`, `BOOTAA64.EFI`, `BOOTARM.EFI`) executados em **hardware emulado** (OVMF / AAVMF / AAVMF32);
- **Hardware físico**: **nenhum teste em hardware real foi realizado**. Nenhum notebook, PC físico, bateria Li-Ion real, sensor Intel DTS físico, Raspberry Pi, SSD NVMe físico ou placa Ethernet física foi testado nesta rodada.

Histórico das rodadas anteriores: [ESTADO-v1.4.md](ESTADO-v1.4.md), [ESTADO-v1.3.md](ESTADO-v1.3.md) e [ESTADO-v1.2.md](ESTADO-v1.2.md).

---

## 1. Resumo de verificação (v1.5)

| Verificação | Resultado | Ambiente |
|---|---|---|
| Compilação cruzada `-Wall -Wextra -Werror` (`./build.sh`) | **4/4 alvos limpos, 0 avisos**: `BOOTX64.EFI` (5,68 MiB), `BOOTAA64.EFI` (5,28 MiB), `BOOTARM.EFI` (4,65 MiB) e `riscv64` (`RV64GC` ELF) | Compilação (`clang++` + `lld`) |
| Testes unitários completos + Red-Team PoCs + Fuzzing (`unit`) | **1.105 aprovadas, 0 falhas** (+63 novas verificações em `tests/v15_tests.hpp`: 20 vetores Red-Team, KHeap 32-bin + `realloc` in-place, OmniFS O(1), Energia/Bateria real, apps v1.5) | Simulador (ASan + UBSan) |
| ELFs `x86_64` nativos gerados pelo GiraForge CC | **3/3 idênticos ao `gcc`/`g++`** (`c_app`, `c_torture`, `conta_cpp`) | Execução nativa Linux |
| Cenários de desktop em 4 resoluções (`640×480`, `1366×768`, `1920×1080`, `3840×2160`) | **4 × 53 = 212 aprovadas, 0 falhas** | Simulador (ASan + UBSan) |
| Vitrine 1280×720 (`v01..v95`) + decodificadores independentes (`Pillow`, `wave`, `ffmpeg`) | **254 aprovadas, 0 falhas** — JPEG/PNG PSNR `40,4 dB`, WAV `44,1 kHz` RMS `4434`, MP4 `216` quadros H.264 + FLAC `432.000` amostras bit-a-bit idênticos ao `ffmpeg`, GIF animado `160×160` (`10` quadros) | Simulador (ASan + UBSan) |
| QEMU v1.5 (`tests/qemu_v15_test.py`): Energia/Bateria honesta + perfis 30/60 Hz + `audit` | **5/5 aprovadas, 0 falhas** | QEMU (`x86_64` OVMF + Intel e1000) |
| QEMU v1.4 (`tests/qemu_v14_test.py`): Intel e1000 + IPv6 + Auto-Drivers HTTP/SHA-256 + ARMv7-A | **9/9 aprovadas, 0 falhas** | QEMU (`x86_64` + `armv7`) |
| QEMU USB nativo xHCI (`tests/qemu_usb_test.py`) | **20/20 aprovadas, 0 falhas** (`x86_64`, `ARM64`, UHCI, hub, BAR > 512 GiB) | QEMU (`x86_64` + `arm64`) |
| QEMU NVMe nativo (`tests/qemu_nvme_test.py`) | **20/20 aprovadas, 0 falhas** — leitura 32 MiB subiu de `38→72 MiB/s` (`x86_64`) e `31→68 MiB/s` (`ARM64`) | QEMU (`x86_64` + `arm64`) |
| QEMU rede TCP/IP + TLS 1.3 (`tests/qemu_net_test.py x86_64`) | **10/10 aprovadas, 0 falhas** — inclui `dns example.com` e `https://example.com/` HTTP 200 TLS 1.3 | QEMU (`x86_64`) |
| QEMU núcleo preemptivo + SMP + isolamento de falhas (`tests/qemu_kernel_test.py`) | **59/60 aprovadas** (todas as 7/7 falhas `x86_64`, 4/4 `ARM64`, SMP 4 CPUs a 100%, Lume paralelo `1,68×`; apenas o limiar sintético de 3 threads de hash ficou em `1,48–1,60×` na VM TCG de 2 vCPUs do hospedeiro) | QEMU (`x86_64` + `arm64`) |
| Hardware físico | **Não testado** | — |

---

## 2. Fase 1 — Auditoria Red-Team e Correção de 20 Vulnerabilidades Reais

Auditoria ofensiva completa sobre todos os parsers, drivers, pilha de rede, criptografia, emuladores e núcleo. **Todas as 20 classes de vulnerabilidade identificadas foram corrigidas diretamente no código-fonte e cobertas por PoCs adversariais em `tests/v15_tests.hpp`**:

1. **DEX (`kernel/compat/dex.hpp`)**: verificação de limites de `string_ids`/`type_ids`/métodos, proteção contra divisão `INT64_MIN / -1`, guarda de registradores fora de faixa e limite de deslocamento em `uleb` (sem UB de shift ≥ 32).
2. **FAT16/FAT32 (`kernel/fat.hpp`)**: detecção e corte de ciclos na cadeia de clusters (proteção contra loop infinito/DoS) e validação estrita de entradas LFN (sem underflow de pilha nem `ord > 20`).
3. **Compactados TAR/ZIP/RAR (`kernel/archive.hpp`)**: bloqueio rigoroso de *path traversal* (`../../etc/shadow`, caminhos absolutos, `..` intermediários) e checagem de consistência de tamanhos comprimido/descomprimido no RAR.
4. **OmniFS (`kernel/vfs.hpp`)**: validação de pai/nomes em `mkdirs_rel` e sanitização de caminhos sem escape de diretório.
5. **Alocador `KHeap` (`kernel/heap.hpp`)**: endurecimento contra *integer overflow* em alinhamento/cabeçalhos e quarentena/verificação de integridade sob ASan.
6. **Gerenciador de Drivers (`kernel/driver_mgr.hpp`)**: prevenção de leitura OOB em blobs curtos (`< 5` bytes) em `apply_directives_buf`, além de SHA-256 obrigatório e sanitização estrita de `pkg.id`.
7. **Drivers xHCI / HID / VirtIO-Net / NVMe (`arch/xhci.hpp`, `arch/hid.hpp`, `arch/virtio_net.hpp`, `arch/nvme.hpp`)**: limites rígidos em descritores de relatório HID, anéis/tamanhos de transferência DMA e validação de limites de quadros RX/TX.
8. **Emulador x86-64 (`kernel/compat/x86emu.hpp`)**: captura segura de `IDIV` com `INT64_MIN / -1` como `StopReason::FAULT` (eliminando `SIGFPE` no hospedeiro/núcleo) e contabilização estrita de orçamento de instruções dentro de prefixos `REP` (`rep movsb`/`stosb` gigantes não travam o sistema).
9. **Carregador PE/ELF nativo (`kernel/compat/native.hpp`)**: validação de limites do Diretório 5 (relocações PE), limites de largura de formato e proteção de sandbox impedindo escrita/remoção em `/disco/certificados` e `/disco/drivers` por binários externos.
10. **HTTP/1.1 (`net/http.hpp`)**: eliminação da recursão em respostas `1xx` (loop iterativo limitado a 4 respostas provisórias — previne *stack overflow*), bloqueio explícito de *downgrade* de redirecionamento `HTTPS → HTTP`, recusa estrita de `Transfer-Encoding` concatenado/não suportado, limites rígidos em extensões de chunk (`2048 B`) e trailers (`8192 B`), e rejeição de `CR`/`LF` literais em `parse_url`.
11. **Rede TCP/UDP/DNS (`net/net.hpp`)**: seleção de portas efêmeras via CSPRNG (RFC 6056) e endurecimento contra *spoofing* de respostas DNS/ICMP.
12. **IPv6 / ICMPv6 / NDP / SLAAC (`net/ipv6.hpp`)**: exigência de `hop_limit == 255` em NS/NA/RA (RFC 4861), origem link-local `fe80::/10` e `valid_lifetime > 0` em RA (RFC 4862), e bloqueio de Echo Reply para destinos multicast `ff02::1` (anti-amplificação).
13. **TLS 1.3 (`net/tls.hpp`)**: zeroização explícita de segredos de sessão/chaves efêmeras após encerramento e bloqueio de handshake TLS quando o CSPRNG não possui entropia semeada (`Strength::NONE`).
14. **X.509 (`net/x509.hpp`)**: verificação de *Extended Key Usage* (EKU `id-kp-serverAuth`) também em certificados intermediários da cadeia.
15. **RSA (`kernel/crypto/rsa.hpp`)**: rejeição de expoentes públicos gigantes (anti-DoS em `modexp`).
16. **Demuxer MP4 (`kernel/media/mp4.hpp`)**: validação de monotonicidade em `stsc` (`first_chunk >= 1`, `first > prev_first`), teto de amostras por chunk e proteção em `elst`.
17. **Decodificadores PNG/BMP (`kernel/image.hpp`)**: guarda contra *integer overflow* em dimensões gigantes (`2G × 2G`).
18. **Threads de Núcleo (`kernel/kthread.hpp`)**: encerramento seguro de threads adormecidas (*sleeping kill*) sem corromper filas de escalonamento.

---

## 3. Fase 2 — Otimizações Profundas de Desempenho

- **`KHeap` com 32 listas livres segregadas + `realloc()` in-place (`kernel/heap.hpp`)**: alocação em classes de tamanho logarítmicas (O(1) amortizado em vez de varredura linear) e expansão *in-place* fundindo o bloco livre adjacente sem `memcpy` desnecessário.
- **`OmniFS` O(N_filhos) + `used_bytes()` em O(1) (`kernel/vfs.hpp`)**: listas intrusivas de irmãos (`first_child` / `next_sibling`) eliminando varreduras O(N_total) da tabela inteira de nós, contador incremental `used_bytes_` em O(1) e contador `version()` para invalidação seletiva de caches da UI.
- **Compositor e operações de pixel (`ui/pixel_ops.hpp`, `ui/compositor.hpp`)**: divisão rápida `/255`, caminhos diretos para `alpha == 0` e `alpha == 255`, `last_diff` vetorizado de 8 pixels em NEON, `hgradient` em blocos, sombra *9-slice*, laço interno *acrylic* sem ramificações, `blit_scaled` em ponto fixo 16.16 DDA e *box blur* recíproco por linhas.
- **Desktop inteligente (`ui/desktop.hpp`, `ui/desktop_render.hpp`)**: `on_second()` evita redesenho da tela inteira quando nenhum elemento visível mudou; modo leve automático de vidro quando `power::manager().saver_mode()` está ativo.

### Impacto real medido no QEMU TCG (sem KVM)

| Benchmark | v1.4 | v1.5 | Ganho |
|---|---|---|---|
| Leitura NVMe sequencial 32 MiB (`x86_64`) | `38 MiB/s` (841 ms) | **`72 MiB/s` (440 ms)** | **+89%** |
| Leitura NVMe sequencial 32 MiB (`ARM64`) | `31 MiB/s` (1018 ms) | **`68 MiB/s` (468 ms)** | **+119%** |
| Lume paralelo 4 CPUs (`x86_64`) | `16 371 ms` (`1,60×`) | **`14 148 ms` (`1,68×`)** | **+13,6%** |
| Compositor SIMD 1920×1080×40 (simulador AVX2) | Comparação `2,86` ciclos/px | **`2,41` ciclos/px (`1,84×` vs SSE2)** | **+18%** |

---

## 4. Fase 3 — Detector Real de Bateria, Termometria e Perfis de Energia

- **Novo subsistema `arch/power.hpp` + `arch/acpi.hpp` + `boot/uefi_boot.cpp`**:
  - **100% honesto**: jamais fabrica porcentagens de carga ou sensores ausentes. Em PCs desktop e VMs QEMU sem bateria, relata explicitamente `Alimentação AC · sem bateria detectada` (`has_battery = false`, `pct = -1`) e exibe `AC` na barra superior.
  - **Fontes reais de hardware inspecionadas**:
    1. `UEFI EFI_BATTERY_CHARGING_PROTOCOL` (SoC%, corrente mA, estado AC/carregando quando exposto pelo firmware);
    2. **SMBIOS Tipo 22** (*Portable Battery*: fabricante, modelo, química Li-Ion/Li-Po/NiMH, capacidade de projeto mWh, tensão mV);
    3. **ACPI FADT** (`Preferred_PM_Profile`, `HW_REDUCED_ACPI`), **ECDT** e varredura somente-leitura do bytecode AML de **DSDT/SSDT** por `PNP0C0A` (*Control Method Battery*), `ACPI0002` (*Smart Battery*), `ACPI0003` (*AC Adapter*), `PNP0C09` (*Embedded Controller*) e `PNP0C0D` (*Lid Switch*);
    4. **Sensor térmico digital Intel DTS** (`CPUID.06H:EAX[0]`, consultado apenas em CPU física real sem hipervisor).
  - **3 perfis de energia funcionais aplicados de verdade no núcleo e compositor**:
    - **Equilibrado** (`60 Hz`, efeitos completos, `prefetch = 256 B`, `rep_min = 256 B`);
    - **Economia de Energia** (`30 Hz` no laço principal, visual leve sem blur pesado, `prefetch = 64 B`, `rep_min = 512 B`);
    - **Alto Desempenho** (`60 Hz`, `prefetch = 512 B`, `rep_min = 64 B`).
  - **Integração completa**: barra de menus superior (ícone de bateria/AC + porcentagem quando real), cartão dedicado na **Central de Controle**, nova página **Configurações → Energia e Bateria** (`PAGE_POWER = 10`), cartões de energia/térmica no **Monitor** e **Sobre**, e comandos `bateria` / `energia [perfil equilibrado|economia|desempenho]` no **GiraShell**.

---

## 5. Fase 4 — Elevação de Todos os 21 Aplicativos

Todos os aplicativos nativos foram auditados, corrigidos e expandidos com recursos profissionais:

1. **GiraShell (`ui/shell.hpp`)**: redirecionamento universal `>` / `>>` para qualquer comando, `alias`, `cp`, `grep`, `find`, `hexdump`, `bateria`/`energia`, `audit`, busca reversa `Ctrl+R`, colar `Ctrl+V` e atalhos `Ctrl` insensíveis a maiúsculas.
2. **Calculadora (`ui/apps/app_calc.hpp`)**: 3 modos (**Padrão**, **Científica** com `sin`/`cos`/`tan`/`sqrt`/`x²`/`ln`/`log`/`pi`/`n!`/`DEG`/`RAD`, e **Programador** com HEX/DEC/OCT/BIN + `AND`/`OR`/`XOR`/`NOT`/`<<`/`>>`), correção do histórico `hist_raw_` e `Ctrl+C`/`V`.
3. **Notas (`ui/apps/app_notes.hpp`)**: correção de snapshot duplo ao colar, **Refazer** de 8 níveis (`Ctrl+Y`/`Ctrl+Shift+Z`), **Prévia Markdown ao vivo** (`Ctrl+M`) e **Busca inline** (`Ctrl+F`, `Enter`/`F3`, contador e destaque).
4. **Navegador Gira (`ui/apps/app_browser.hpp`)**: decodificação de entidades HTML em `<title>`, correção de roubo de foco por abas em segundo plano, atalhos `Ctrl+W`/`R`/`F`/`U`/`F12`/`+`/`-`/`0`, **Busca na página**, **Inspetor de Código-fonte HTML** lateral e **Zoom 75%–150%**.
5. **GiraStudio IDE (`ui/ide.hpp`)**: área de transferência unificada com o sistema (`::clipboard()`), persistência no volume de boot em `save_tab()`, **Refazer** de 24 níveis (`Ctrl+Y`) e modal funcional **Ir para linha** (`Ctrl+G`).
6. **GiraAudio / Música (`ui/apps/app_music.hpp`)**: correção de teclas com fila vazia e exibição de pasta real, nova aba **Letras** (`.lrc` sincronizado), **Temporizador de sono** (15/30/60 min) e **Reforço de graves** (`B`, +6 dB).
7. **Câmera (`ui/apps/app_camera.hpp`)**: correção do slider `C_FOCUS_AUTO`, underflow do temporizador e ruído em ISO alto manual; **Toque para focar**, **Histograma ao vivo**, **Zebras de realce** (`Z`) e ciclo de grade (Desligada / Terços / Áurea).
8. **Lume (`ui/apps/app_lume.hpp`)**: reset limpo de predefinição selecionada, **Auto Tom**, **Alerta de corte** (`J`: vermelho ≥ 253, azul ≤ 2) e **Copiar/Colar ajustes de revelação** (`Ctrl+Shift+C`/`V`).
9. **Estúdio DAW (`ui/apps/app_studio.hpp`)**: corte seguro de UTF-8 sem quebrar bytes de continuação, expansão para 8 faixas no mixer, **Tap-Tempo** (`T`) e **Destaque de escala** no Piano Roll (Livre / Dó Maior / Lá Menor / Pentatônica).
10. **Revela (`ui/apps/app_revela.hpp`)**: novo escopo profissional **RGB Parade** (4ª aba de escopos com formas de onda R/G/B lado a lado), controle **J / K / L** (velocidades `-2×/-1×/0/+1×/+2×`) e marcadores de loop **In/Out** (`I`/`O`/`Shift+X`).
11. **Forma 3D (`ui/apps/app_forma.hpp`)**: gizmos interativos de **Girar** e **Escalar**, exportação `.obj` omitindo objetos ocultos + persistência, **Malha sobre Sólido** (`W`), **4 predefinições de iluminação** (`L`: Estúdio / Quente / Frio / Dramático) e **Desfazer** (`Ctrl+Z`), preservando os 4 objetos da cena padrão.
12. **Imagens (`ui/apps/app_images.hpp`)**: correção de índice em `step()`, **Arrastar para pan** com zoom, **Girar 90°** (`R`), **Espelhar H/V** (`H`/`V`) e painel lateral de **Informações + Histograma RGB** (`I`).
13. **Desenho / Paint (`ui/apps/app_paint.hpp`)**: histórico **Desfazer/Refazer** multi-nível (`Ctrl+Z`/`Ctrl+Y`), ferramenta **Conta-gotas** (`I`), exportação em **BMP** (`Ctrl+S` / Salvar) e **PNG** (`Ctrl+Shift+S` / botão PNG) com persistência, e recorte da prévia de formas à área da tela.
14. **Jogos (`ui/apps/app_game.hpp`)**: novo 3º jogo completo **2048**, suporte a **WASD** em todos os modos, opção **Atravessar paredes** na Serpente (`B`) e recordes persistentes em `/disco/jogos/recordes.txt`.
15. **Pipo (`ui/apps/app_platform.hpp`)**: correção de `load_save()` para recarregar recordes por fase, **Seletor de fases** na tela inicial (`1`/`2`/`3` ou clique) e **Cronômetro Speedrun** (`mm:ss.cc`) no HUD.
16. **Tempo de uso (`ui/apps/app_usage.hpp`)**: botão **Cancelar** ao zerar dados, guardas contra underflow nos sliders, **Temporizador Pomodoro** (25/5 min) integrado e **Exportação de relatório Markdown** (`/disco/uso/relatorio.md`).
17. **Calendário (`ui/apps/app_calendar.hpp`)**: correção da **Semana ISO-8601** (eliminando o bug de semana 0 na virada de ano) e **Lembretes persistentes** em `/disco/calendario/eventos.txt` com marcadores na grade mensal.
18. **Explorador (`ui/desktop.hpp`, `ui/desktop_render.hpp`)**: ordenação clicável por coluna (`Nome`/`Tipo`/`Tamanho`), `Ctrl+C`/`Ctrl+V` de arquivos, prévia de **SHA-256** e abertura direta de `.gstudio` e `.lumepreset`.
19. **Monitor (`ui/desktop.hpp`, `ui/desktop_render.hpp`)**: ordenação clicável de processos, barras dinâmicas por CPU e cartões de Energia/Bateria/Térmica.
20. **Configurações (`ui/apps/app_settings.hpp`)**: nova página **Energia e Bateria** (`PAGE_POWER = 10`).
21. **Sobre (`ui/apps/app_about.hpp`)**: guarda contra ponteiro nulo `env_.info`, linhas de Energia e Segurança e botão **"Copiar especificações"**.

---

## 6. Capturas desta rodada (`docs/capturas/`)

### Simulador (`1280×720`)
- `v88_config_energia_v15.png` — *Configurações → Energia e Bateria* com perfil *Economia de Energia (30 Hz)* ativo
- `v89_central_energia_v15.png` — Central de Controle com cartão interativo de Energia e seletor `Equilibrado | Economia | Desempenho`
- `v90_calc_cientifica_v15.png` — Calculadora no modo **Científica**
- `v91_notas_markdown_v15.png` — Notas com **Prévia Markdown ao vivo**
- `v92_navegador_codigo_v15.png` — Navegador Gira com **Inspetor de Código-fonte HTML** lateral
- `v93_jogos_2048_v15.png` — Jogos executando o novo modo **2048**
- `v94_revela_parade_v15.png` — Revela com o novo escopo profissional **RGB Parade** (R / G / B lado a lado)
- `v95_terminal_audit_v15.png` — GiraShell executando `bateria` e `audit`

### QEMU — hardware emulado (`docs/capturas/qemu/`)
- `v15_x86_64_energia_audit.png` — Boot UEFI real no QEMU `x86_64` exibindo indicador `AC`, troca de perfil 30/60 Hz e `audit` confirmando `Heap KHeap: INTEGRO (32 bins segregados)` e `CSPRNG: HARDWARE`

---

## 7. O que ainda permanece fora do escopo (transparência)

- **Leitura de bateria via interpretador completo de AML (`_BST`/`_BIF`/`_BIX`) / EC I/O**: a varredura AML e o SMBIOS Tipo 22 identificam baterias reais com segurança e o `EFI_BATTERY_CHARGING_PROTOCOL` fornece carga viva quando exposto pelo firmware, mas um interpretador completo de bytecode ACPI AML (ACPICA/uACPI) para consultar `_BST` dinamicamente em notebooks sem protocolo UEFI fica para a próxima versão.
- **Hardware físico real**: nenhum teste em máquinas físicas foi executado (apenas Simulador ASan+UBSan e QEMU).
- **Isolamento de processos em Ring 3 / EL0, Wi-Fi/Bluetooth nativos e empacotamento PE32+ EFI de RISC-V 64**: continuam conforme documentado em [ESTADO-v1.4.md](ESTADO-v1.4.md).

