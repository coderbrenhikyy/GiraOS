# GiraOS Elite v2.2: fechar o fosso de integração, dívida de segurança e drivers reais

## 1. Objetivo

A v2.1 unificou v1.13 + v2.0 e acrescentou escopo novo, mas deixou 4
pendências estruturais, listadas pelo usuário em 2026-12-06 e priorizadas
por impacto. A v2.2 resolve o que é resolvível no simulador host e marca
com honestidade o que só é validável em CI/QEMU ou hardware físico:

1. **Fechar o fosso de integração** — código já escrito, mas desligado:
   editores com janela e comandos de Shell, ganchos de boot
   (`cache::detect()`, `soc::tune()`, `gpu::enumerate()`), persistência
   em `/disco` e telemetria ao vivo no painel `perf`. Inclui a correção
   do achado crítico P-01 (grupo `ide` quebrava o simulador).
2. **Dívida de segurança e concorrência** — os 8 achados abertos da v2.1
   (P-02, P-03, P-04, S-04, S-09, S-10, S-12, P-05), nenhum crítico.
3. **Validação cruzada (CI/QEMU) e hardware físico** — pipeline e scripts
   preparados; execução NÃO TESTADA AQUI (clang/lld/mingw/QEMU ausentes).
4. **Drivers reais e otimizações (v2.2+)** — transporte USB HCI real
   (btusb: SSP, A2DP-Sink, HFP), Wi-Fi ath9k_htc com firmware em
   `/disco/firmware`, CRC32/SHA-NI por hardware e compositor 4K/8K.

Regra do trabalho (a mesma da v2.1): nada de ponta solta no que for
testável no simulador, e nunca afirmar que algo funcionou sem teste real.
`include/versao.hpp`: versão `"2.2"`.

## 2. Changelog v2.1 → v2.2

### 2.1 Integração (fosso fechado)

- **P-01 resolvido.** `open_workspace()` era `void` e falhava em
  silêncio; `test_ide()` dereferenciava `active_tab()` nulo
  (`host_sim.cpp:1179:38: member access within null pointer of type
  'const struct Tab'`). Agora devolve `bool`, tem fallback para o
  primeiro arquivo do diretório, `close_tab()` preserva a aba ativa, e
  o teste verifica a guarda antes de dereferenciar. Reprodução:
  pristino sem fixtures crasha (exit 1); patchado sem fixtures falha
  limpo (CHECK da guarda, sem crash); com fixtures, `ide` 20/0
  (18 antigas + 2 CHECKs novos).
- **Editores ligados.** `VideoEditorApp` novo
  (`ui/apps/app_video_editor_ui.hpp`, 608 linhas: estado/layout
  existentes, render real, `.vedit` + importação de mídia, Ctrl+S,
  export 360p–1080p); `PhotoEditorApp` registrado; comandos `veditor`/
  `video` e `foto`/`photo` no Shell; registro no desktop
  (`WIN_VEDITOR = 23`, `WIN_PHOTO_EDITOR = 24`, `WIN_COUNT = 25`).
  Correção encontrada pelo harness: o `.vedit` não serializava o nome
  do projeto — linha `name` opcional e retrocompatível.
- **Boot e despacho.** `cache_tune::configure_from_detected()` +
  `gpu::detect()` no `hal::init` (x86_64, ARM64 e host) com fallback
  GOP/NONE; log em `kernel_init()`; presets de rádio restaurados no
  boot. Shell é dono de `tvcable::Manager`/`radiofm::Manager`;
  `tv cabo`, `radio fm/am/rds`, `wifi status`, `bt status` despacham
  para o shelldrv; ConnectApp ligada aos mesmos gerentes via
  `bind_drivers()` + `connectui::TabModel`. Correção encontrada pelo
  harness: scan sem tuner dizia "0 canais" — agora diz "nenhum
  sintonizador detectado".
- **Persistência e telemetria.** `catalog_store.hpp` novo: catálogo de
  fotos, presets de rádio e EPG em `/disco/config/` (versionados,
  linhas ruins contadas, ausente → −1). `classificar_ao_vivo()` só usa
  entradas medidas; o painel mostra resolução e GPU detectadas.
  `app_ms` continua `"n/d"` por não existir fonte de medição ao vivo.

### 2.2 Segurança e concorrência (8 de 8 corrigidos e provados)

| Achado | Correção | Prova |
|---|---|---|
| P-02 races `static bool` (4 sítios) | Mesmo spinlock `__atomic_*` de A-06 em `studio.hpp`, `vorbis.hpp` (ogg_crc, inverse_db), `develop.hpp` | TSan limpo: 8 threads × 3000 iterações × 4 tabelas, 4/4 (com `setarch -R`; sem ele até hello-world falha — mesma instabilidade da v2.1) |
| P-03 lifetime DER | `UserAnchors::add` copia os bytes para buffer interno (`store_[16][4096]`); teto documentado | 12/12 + fuzz DER determinístico 100.000 iterações, 0 crashes (ASan/UBSan) |
| P-04 realloc interior | Assinatura `MAGIC` em cabeçalho+rodapé + `block_ok()` | 16 verificações: `p+8/+16/+1/+63`, cabeçalho forjado e pilha/liberado rejeitados |
| P-05 kvec | Guarda fail-fast (`__builtin_trap`) + `at()`/`try_back()`/`empty()` | Morte por sinal provada em filho forkado |
| P-05 precisão log2 | `vmath`/`develop` unificados com `ed_math` (atanh + Taylor) | Erro máx. log2 0,306727 → 1,93e-06 nas 3 cópias, bit-idênticas |
| S-04 `key()`/`rendition()` | Sentinela, mesmo padrão de `at()` | 11 verificações, incl. parse HLS real com KEY+MEDIA |
| S-09 WPA2 `rsn_len` | `process_msg1` rejeita `> 65535` sem avançar o estado | 65535 aceito, 65536 rejeitado |
| S-10 editor | Saturação `__int128` em `len_frames`/`src_frame_at` (+ `end()`) | 8 verificações; regressões de `video_tests.hpp` preservadas |
| S-12 SIGBUS disco cheio | Pré-checagem `statvfs` + fill sob handler SIGBUS (`sigsetjmp`) + handler no `installer_audit` | **Provado com disco cheio real** (tmpfs 96/64/32/20 MiB): rc=2 limpo; a 32/20 MiB um SIGBUS real foi convertido em rc=2 com mensagem — o modo de falha da v2.1, agora sem morte por sinal |

A camada 2 de S-12 (fill protegido contra a corrida) foi implementada,
mas não acionada diretamente em 8 tentativas — a camada 1 resolve antes
por construção; camadas 1 e 3 estão provadas. Handshake TLS externo:
**NÃO TESTADO** — TCP conecta, mas o handshake direto falha
(`WRONG_VERSION_NUMBER`): a porta 443 é interceptada por middlebox/proxy
neste ambiente. Via túnel CONNECT, TLS 1.3 funciona; o cliente GiraOS
não tem suporte a proxy. Cobertura substituta: grupo `tls` local (69/0).

### 2.3 Drivers reais

- **Bluetooth USB (btusb).** Transporte USB Bulk/Interrupt real
  (`arch/btusb.hpp`, interface `XhciBtOps`); SSP, A2DP-Sink e HFP
  (`net/bt_profiles.hpp`) — a Central não mostra mais "pareamento não
  disponível nesta versão" quando o gerente está ligado. Suíte
  standalone: 359 verificações, 0 falhas, 0 erros de sanitizador
  (-O0 e -O2, ASan+UBSan). **NÃO TESTADO:** `XhciBtOps` real sobre o
  `xhci::Controller` (o xHCI v2.1 só configura endpoints de interrupção
  HID; faltam Configure Endpoint bulk/isócrono e enqueue genérico),
  interop A2DP/HFP contra dispositivos reais, áudio SCO e decode SBC
  (não implementados), persistência das chaves SSP.
- **Wi-Fi ath9k_htc.** Família escolhida: **ath9k_htc / AR9271 (USB
  0x0CF3:0x9271)** — decisão documentada em
  `docs/DECISAO-WIFI-ATH9K-HTC.md` (vs iwlwifi/rtw88/mt76; firmware
  redistribuível). Driver (`net/wifi_ath9k_htc.hpp`) + carregamento e
  verificação de firmware em `/disco/firmware` (SHA-256 pinado,
  `net/fw_verify.hpp`); o instalador deve colocar
  `ath9k_htc/htc_9271-1.4.0.fw` e o SHA-256 em
  `/disco/firmware/manifest.txt` (o hash do blob real NÃO está fixado
  em lugar nenhum — medir com `sha256sum`). Datapath 802.11 real:
  **NÃO TESTADO**.
- **Hash por hardware.** `arch/hash_accel.hpp`: CRC32C SSE4.2 e SHA-256
  SHA-NI via `arch/dispatch.hpp`. Medido no host (-O2, mediana de 3,
  buffer 64 MiB, sink volátil): CRC32C escalar 0,080 GB/s → SSE4.2
  **3,478 GB/s (43,5×)**; SHA-256 software 0,045 GB/s → SHA-NI
  **0,300 GB/s (6,7×)**. Correção de diagnóstico: a instrução calcula
  **CRC-32C, não IEEE** (`"123456789"` → `0xE3069283`); o ganho IEEE é
  o slicing-by-8 (0,339 GB/s, 4,33× sobre o byte-a-byte de 0,078 GB/s).
  A recomendação G-04 da v2.1 estava incompleta nesse ponto.
- **Virtio-GPU 2D real e compositor 4K/8K.** `arch/virtio_gpu_real.hpp`
  (probe PCI + negociação VIRTIO 1.0 + fila 0 + GET_DISPLAY_INFO;
  attach positivo só testado no caso sem dispositivo — MMIO real exige
  QEMU). Teto de 4.096 ladrilhos removido em
  `ui/compositor_accel.hpp`; `present_rects()` não trunca mais em
  MAX_DIRTY_RECTS (16) em `arch/virtio_gpu.hpp`. Testes 4K/8K com
  dirty-rect na suíte standalone (359/0).

### 2.4 Validação cruzada e hardware físico

- **CI preparado, NÃO EXECUTADO AQUI.** `.github/workflows/giraos.yml`
  ganhou 3 jobs (`cross-toolchain` clang/lld + mingw,
  `qemu-boot-v22` com BOOTX64/BOOTAA64/BOOTARM e verificação de W^X e
  pilhas de emergência ARM64, `perf-v22`); YAML validado, 6 jobs.
  `tools/qemu_boot_v22.sh` (dry-run exit 2 listando ferramentas
  ausentes) e `tools/qemu_verify_v22.py` (lógica validada com logs
  sintéticos). clang/lld/mingw/QEMU **ausentes** neste ambiente.
- **Hardware físico: NÃO TESTADO.** Checklist completo em
  `docs/CHECKLIST-HARDWARE-FISICO-v2.2.md` (notebook Intel Core
  i3-5005U, SSD SATA/AHCI; folha 4 do CPUID Intel em processador real;
  leitura ACPI/SMBIOS de bateria; AHCI/USB nativo). Código de leitura
  ARM64 EL1 pronto em `arch/arm64/cache_el1_boot.hpp`
  (CTR_EL0/CLIDR_EL1/CCSIDR_EL1, flag `GIRAOS_CACHE_ARM64_EL1`),
  com guarda `#error` verificada — **NÃO TESTADO EM HARDWARE FÍSICO**.

### 2.5 Desempenho v2.2 (medido)
- CRC-32C por hardware: 13,4–14,3 ms, 4,4–4,6 GB/s em 8 execuções
  (ganho 29×–48× sobre o escalar). Testes v2.2: 188/0; harness: 300/0.
- Cenário boot-to-desktop: 58/0 nas 3 resoluções, 26–32 s (v2.1: 56/2,
  121–209 s); 24 PPMs gravados em 640×480 após corrigir a criação do
  diretório de saída.
- **Teste máximo: veredito NÃO reproduzível neste host** — o mesmo
  código é APROVADO numa rodada e REPROVADO na seguinte (MEDIO
  3,57×→1,24×; MAXIMO 1,35×→4,12×; HOST 1,27×→5,49×). Estabelecido:
  sobrevivência sem crash/OOM e RSS dentro da arena nas 8 execuções.
  O critério (3× sobre base de ~1,5 ms) não serve como porta de
  release em host compartilhado. Nenhuma regressão de desempenho
  v2.1→v2.2 nos proxies (memcpy 3,2–4,5 ms, compositor 1080p 1,1–3,1
  ms, export 125–180 ms, import 382–472 ms); benches de memória/disco
  variam ±30% entre rodadas.
- 3 medições quebradas da v2.1: freestanding **corrigida**; boot-to-desktop
  **corrigida**; suíte dos editores: o script `run_tests.sh` vive fora da
  árvore (em `work/modules/editores/`) e estava sem +x — `chmod +x`
  aplicado agora nesse arquivo de trabalho; a suíte roda via `sh` (179/0)
  e via execução direta após o chmod.
- Regressão de integração M3 encontrada: `tests/run_perf.cpp` **não
  compila** (tipos de `include/types.hpp` conflitam com a libc em
  qualquer ordem de include) — o CI v2.1 nunca o compilava. O harness
  v2.2 é C/POSIX puro por isso; `tests/run_perf_v22.cpp` o substitui.

### 2.6 Teclado virtual integrado (fix v2.2, 2026-12-06)

- **Problema confirmado.** `ui/vkeyboard.hpp` tinha a lógica completa
  do teclado ABNT2 (`should_show()`, `Keyboard` com acentos mortos /
  Shift / Caps / AltGr, `FocusHook`), mas **nenhum código de produção
  a usava** — só o próprio header e `tests/goose_tests.hpp` a
  referenciavam. O cabeçalho citava ganchos que não existiam no código.
  A cena 05 de capturas 4K estava marcada como falha esperada.
- **Integração (caminho de produção).** `DesktopEnvironment`
  (`ui/desktop.hpp` + `ui/desktop_render.hpp`) agora mantém
  `vkeyboard::Keyboard` + `FocusHook` como membros; `handle_mouse()`
  alimenta `note_touch_event()` a cada `InputEvent.source == 1` (ou
  lê `devc::state().touch_seen` direto na decisão); `vk_text_focused()`
  mapeia todos os campos de texto — terminal (caso principal),
  busca do Explorador, Spotlight / Iniciar / busca do dock, Notas,
  IDE e navegador (barra de endereço ou Localizar, via novo
  `BrowserApp::address_focused()`); `render_vkeyboard()` desenha o
  overlay ABNT2 na parte inferior quando `should_show()` libera,
  respeitando `Settings.touch_mode` (0 automático, 1 sempre, 2 nunca);
  toques sobre o teclado viram `Keyboard::press()` por hit-test
  (mesma geometria do desenho) e a saída é entregue ao campo focado
  (CHAR insere cp/cp2; ACTION vira Backspace/Delete/Enter/Tab/setas/
  Home/End/PgUp/PgDn/Esc; HIDE esconde até o foco mudar). O teclado
  físico não muda: o virtual é adicional.
- **Prova.** Novo grupo `vkeyboard` (`tests/vkeyboard_integration_tests.hpp`):
  48 verificações, 0 falhas — toque + foco mostra e desenha o teclado
  (pixel do framebuffer conferido), `ç` / `´+a=á` / Shift+`a`=`A` /
  Apagar / setas chegam ao terminal, Spotlight e busca do Explorador
  recebem caracteres, `touch_mode=2` nunca mostra, `touch_mode=1`
  mostra sem toque, sem foco não mostra, Ocultar esconde até tocar no
  campo. Suíte completa: 58 grupos (57 da v2.2 + `vkeyboard`),
  3.026 verificações, 0 falhas; `goose` 181/0, `goose_glue` 57/0,
  `installer_audit` 23/23. A versão segue **2.2** (nota "teclado
  virtual integrado"). A cena 05 passou a ser essencial no job de
  capturas 4K (`work/github-v2.2/capturas/capture_4k.py`).
- **Limites honestos.** Só testado no simulador host; sem hardware
  touch real; cena 05 em QEMU real NÃO TESTADA AQUI (sem QEMU neste
  ambiente — roda no GitHub Actions). Detalhes em
  `work/github-v2.2/vkeyboard-fix/RELATORIO-VKEYBOARD-FIX.md`.

## 3. Pendências honestas (não testado / não feito)

- CI/QEMU: pipeline preparado, nunca executado (sem clang/lld/mingw/QEMU).
- Hardware físico: nada testado; folha 4 do CPUID Intel, bateria
  ACPI/SMBIOS, AHCI/USB nativo e leitura ARM64 EL1 aguardam silício real.
- `XhciBtOps` real, datapath 802.11 real, attach positivo da virtio-gpu,
  interop A2DP/HFP real, áudio SCO, decode SBC, persistência de chaves SSP.
- Preview de vídeo sem decodificação de quadros ao vivo; `.fotoedit`
  sem carga; `app_ms` sem fonte de medição; catálogo/EPG sem dono em
  produção (só os presets de rádio têm carga no boot).
- Handshake TLS contra servidor externo real (middlebox no ambiente).
- Teste máximo como porta de release: critério instável em host
  compartilhado; exige host dedicado ou critério por percentil.
- Fuzzing longo e sementes reais de mídia (o fuzz X.509 DER foi
  determinístico, 100.000 iterações).
- TSan só com `setarch -R` (ASLR desligado) nesta VM.

## 4. Arquivos novos na v2.2 (em relação à v2.1)

Ver Parte D do documento final. Resumo: `arch/hash_accel.hpp`,
`arch/btusb.hpp`, `arch/virtio_gpu_real.hpp`,
`arch/arm64/cache_el1_boot.hpp`, `net/bt_profiles.hpp`,
`net/wifi_ath9k_htc.hpp`, `kernel/crc32_hw.hpp`,
`kernel/perf_overload_v22.hpp`, `kernel/photo/catalog_store.hpp`,
`ui/apps/app_video_editor_ui.hpp`, `tests/run_integracao.cpp`,
`tests/run_integracao.sh`, `tests/drivers_v22_tests.hpp`,
`tests/run_drivers_v22_tests.cpp`, `tests/run_bench_hash.cpp`,
`tests/perf_v22_tests.hpp`, `tests/run_perf_v22.cpp`,
`tests/run_perf_v22_tests.cpp`, `docs/CHECKLIST-HARDWARE-FISICO-v2.2.md`,
`docs/ESTADO-v2.2.md`, `tools/qemu_boot_v22.sh`,
`tools/qemu_verify_v22.py`, `tools/capture_4k.py`,
`tests/vkeyboard_integration_tests.hpp`, `run_all_v22.sh`,
`run_timed_groups_v22.sh`, `rerun_medicoes_v22.sh`,
`.github/workflows/giraos.yml` (alterado: +3 jobs, e +1 job
`screenshots-videos-4k` na publicação).

## 5. Correção pós-v2.2: teclado virtual integrado (2026-12-06)

`ui/vkeyboard.hpp` era lógica pura sem uso em produção. Integração real:
`DesktopEnvironment` inclui o teclado, desenha o overlay ABNT2 quando
`vkeyboard::should_show()` é verdadeiro (toque + foco em campo de texto,
respeitando `Settings.touch_mode`), e roteia toques nas teclas ao campo
focado. Novo grupo de testes `vkeyboard`: 48/0; suíte total 58 grupos,
3.026 verificações, 0 falhas. README v2.2, workflow com o job de capturas
4K e `tools/capture_4k.py` foram incorporados à árvore canônica (antes
existiam só no staging de publicação).
