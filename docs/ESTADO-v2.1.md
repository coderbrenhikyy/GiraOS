# GiraOS Elite v2.1: unificação v1.13 + v2.0 e escopo ampliado

## 1. Objetivo

Unificar o GiraOS Elite v1.13 e o v2.0 numa única árvore v2.1, sem perder
nada de nenhum dos dois lados, e incorporar o escopo ampliado pedido em
2026-12-06: caches L1/L2/L3, GPU/aceleração, x86_64 Intel + AMD completo,
drivers com detecção automática (TV a cabo, rádio, Wi-Fi, Bluetooth,
bateria), instalador melhorado, desktop Goose com cursor que se esconde e
assistente de bem-estar, teclado virtual completo, editores de vídeo e foto
high-end, auditoria de segurança e teste máximo com sobrecarga e perfis
mínimo/máximo. Regra do trabalho: nada de ponta solta, tudo conectado e
funcional, e nunca afirmar que algo funcionou sem teste real.

## 2. Changelog v1.13 + v2.0 → v2.1

### 2.1 Fusão (base v1.13 + portar as adições da v2.0)

A regra inicial era "base v2.0 + 17 arquivos só-v1.13", mas a revisão manual
dos 3 arquivos de alerta mostrou com evidência que a base v2.0 pura
regrediria: `ui/desktop.hpp` (v1.13: 2801 linhas, 25 marcadores v1.11–v1.13;
v2.0: 2263 linhas, 4 marcadores), `arch/arm64/kernel_arm64.cpp` (v1.13:
1084 linhas com pilhas de emergência e tabelas no KHeap; v2.0: 890 linhas,
sem elas) e `tests/v19_tests.hpp` (fundido a partir da v1.13: 96–97
aprovadas contra 78 da baseline v2.0). Decisão: **base v1.13 + portar as
adições da v2.0**. Detalhes e cada conflito em `RELATORIO-FUSAO-v2.1.md`.

- União: 267 arquivos (212 idênticos, 32 divergentes, 17 só-v1.13, 6 só-v2.0).
- Da v2.0 foram portados: AES-NI/ARM AES (`aes.hpp`), WPA2-PSK
  (`net/wpa2.hpp`), BT HCI (`arch/bt_hci.hpp`), HLS AES-128/fMP4, ISDB-T,
  testes v20 e os mosaicos do Centro de Controle (Show FPS, Ampliar dock).
- Da v1.13 foram preservados os 17 arquivos exclusivos (screenshot,
  gravação de tela, clipboard, TTS, AES-CBC, testes v1.11–v1.13, efeitos de
  tela, geo, agendamento noturno).
- `include/versao.hpp`: versão `"2.1"`.

### 2.2 Caches L1/L2/L3 e CPU Intel/AMD (`arch/cache.hpp`, `arch/cpu.hpp`)

- Detecção da topologia por CPUID folha 4 (Intel) e 0x8000001D (AMD), com
  fallback folha 2; tamanhos, associatividade, linha (64 B) e
  compartilhamento por núcleo/CCX; `format_cache()` em pt-BR.
- Alocador e escalonador conscientes de cache (`kernel/cache_alloc.hpp`,
  `kernel/cache_sched.hpp`, `kernel/cache_tune.hpp`): alinhamento a linha de
  cache, prefetch, afinidade, evitar false sharing, política por núcleo/CCX.
- CPUID completo: vendor GenuineIntel/AuthenticAMD, família/modelo/stepping
  (regra da família **base** para o modelo estendido — a regra antiga lia o
  modelo 0x01 num Zen 5 que é 0x11), brand string, matriz de gerações
  (Pentium 4 → Arrow Lake, K8 → Zen 5), despacho SSE→AVX512/AES-NI/SHA com
  fallback escalar; APIC/x2APIC, TSC invariante, MTRR, PAT, NX, páginas 1 GiB.
- Medição e relato em `sys`/`cpus` (Shell mostra "Cache L1/L2/L3" e "GPU").

### 2.3 GPU e aceleração (`arch/gpu.hpp`, `arch/virtio_gpu.hpp`)

- Detecção por PCI: virtio-gpu (1AF4:1041/1050), Intel (8086), AMD (1002),
  NVIDIA (10DE), Bochs (1234:1111), VMware (15AD:0405); `has_accel()` só é
  verdadeiro para virtio-gpu; fallback seguro GOP/VESA sem GPU.
- Compositor acelerado quando possível (`ui/compositor_accel.hpp`); sem
  GPU, o caminho de software continua idêntico.

### 2.4 Drivers com detecção automática

- TV a cabo (`arch/tv_cable.hpp`): DVB-C/T/T2, ISDB-T, EPG/EIT, gravação .ts,
  integrado ao app TV/IPTV.
- Rádio (`arch/radio_fm.hpp`): FM 76–108 MHz, AM 530–1700 kHz, RDS, HLS, Ogg.
- Wi-Fi (`net/wifi_detect.hpp`, `net/wifi_assoc.hpp`) e Bluetooth
  (`net/bt_detect.hpp`, `net/bt_hci_transport.hpp`) com detecção de chipsets
  e carregamento de firmware verificado por SHA-256 (`net/fw_verify.hpp`,
  `docs/MANIFESTO-FIRMWARE.md`); sem manifesto com hash, o firmware fica
  UNPINNED por projeto e o carregamento é recusado.
- Bateria (`arch/battery.hpp`): detecção, nível/estado, economia de energia.

### 2.5 Instalador, Goose e teclado virtual

- Instalador v2.1 (`ui/apps/installer_v21.hpp`): pre-checagem, progresso e
  backend separados da GUI; `InstallerApp` deixou de ser `final` e
  `run_install()` virou virtual para a subclasse poder existir.
- Cursor que se esconde após 3 s de inatividade (configurável) e reaparece ao
  mover (`ui/cursor_idle.hpp`); assistente de bem-estar (`ui/wellness.hpp`):
  pausa a cada 50 min, água a cada 90 min, refeição 12:00/19:00, silêncio
  22:00–07:00, intervalos configuráveis, sem ser invasivo.
- Teclado virtual ABNT2 completo (`ui/vkeyboard.hpp`): letras, números,
  símbolos, acentos mortos pt-BR, navegação; aparece por detecção automática
  de touch.

### 2.6 Editores high-end

- Vídeo (`kernel/media/editor.hpp`, `color.hpp`, `fx.hpp`, `render.hpp`,
  `vmath.hpp`, `ui/apps/app_video_editor.hpp`): timeline 16 faixas/64 clipes,
  multicam, correção de cor estilo filme (LUT 3D 17³, curvas Hermite,
  Lift/Gamma/Gain, grão, presets Dehancer), 9 blend modes, chroma key,
  estabilização, render até 1080p (4K recusado de propósito).
- Foto (`kernel/photo/editor2.hpp`, `upscale.hpp`, `heal.hpp`,
  `ui/apps/app_photo_editor.hpp`): curvas/HSL/máscaras/camadas/histórico,
  inpainting por difusão, clone, olhos vermelhos; upscaling Lanczos-3 +
  denoise bilateral + nitidez guiada por borda (PSNR 2x: 37,08 dB com
  nitidez; **não é IA treinada** — o pipeline é clássico e documentado como tal).
- Janelas registradas no desktop: `WIN_VEDITOR = 23`, `WIN_PHOTO_EDITOR = 24`,
  `WIN_COUNT = 25`; comandos de Shell `veditor`/`foto` pendentes (ver §5).

### 2.7 Segurança e desempenho

- Auditoria (14 achados, 9 corrigidos com evidência; 5 pendentes
  documentados): ver `RELATORIO-SEGURANCA-v2.1.md`. Patches S-01–S-12
  aplicados onde havia patch (fMP4 largesize, tfdt, Playlist, rádio, RAMDisk,
  installer audit).
- Teste máximo com sobrecarga e perfis mínimo/máximo: ver
  `RELATORIO-DESEMPENHO-v2.1.md` e §4.

## 3. Matemática

### 3.1 Topologia de cache (CPUID folha 4 / 0x8000001D)

Para cada nível, com `ways = ((EBX >> 22) & 0x3FF) + 1`,
`partitions = ((EBX >> 12) & 0x3FF) + 1`,
`line = (EBX & 0xFFF) + 1`, `sets = ECX + 1`:

```
tamanho = ways × partitions × line × sets
```

No hospedeiro de validação (AMD EPYC 9D25): L1d 48 KiB/12 vias, L1i
32 KiB/8 vias, L2 1 MiB/16 vias, L3 32 MiB/16 vias, linha 64 B — confere
com `lscpu`.

### 3.2 Bloco de cópia derivado da L2

```
bloco(L2) = clamp(L2 / 8, 4 KiB, 64 KiB)
```

Medido (64 MiB, host): 4 KiB → 5,058 ms; 32 KiB → 3,474 ms;
64 KiB → 3,280 ms (melhor); 256 KiB → 3,270 ms (empata, sem ganho).
Conclusão: 64 KiB é o teto útil neste host (L2 1 MiB); blocos maiores não
pagam o custo de ocupar a L2.

### 3.3 Compositor: retângulo sujo vs quadro cheio

Em 1920×1080, varrer o quadro cheio custa 1,159 ms e redesenhar só o
retângulo sujo 200×100 custa 0,004 ms — ~290× mais rápido. Varrer o quadro
por ladrilhos **não** é mais rápido que o linear (medido); o ganho vem do
recorte, não do ladrilho.

### 3.4 Upscaling (foto)

Lanczos-3 puro 2x: PSNR 36,62 dB. Com denoise bilateral + nitidez guiada
por borda: 37,08 dB. O ganho de +0,46 dB vem da nitidez, não de "IA":
o algoritmo é interpolação + filtragem clássica, e o relatório diz isso.

### 3.5 Sobrecarga: fator de degradação

```
x = tempo_sob_carga / tempo_base
```

Critério: sobreviver com x ≤ 5,0 no mínimo e x ≤ 3,0 nos demais. Medido:
mínimo x = 1,03; médio x = 0,94; máximo x = 1,00; host x = 1,00 — todos
APROVADO. O degradador só desce de nível após 60 quadros bons seguidos.

## 4. Verificação

Ambiente: g++ 13.3.0, host AMD EPYC 9D25, 4 vCPUs, sem clang/lld/mingw/QEMU.
Compilação do simulador: `g++ -std=c++20 -O0 -g0 -fno-exceptions -fno-rtti
-fno-math-errno -Wall -Wextra -Werror -fsanitize=address,undefined
-fno-sanitize-recover=undefined` (`-O0 -g0` por limite de memória do
ambiente, não `-O1 -g` do `build.sh` — ver RELATORIO-TESTES-v2.1.md).

- Suíte unitária completa por grupo: **57 grupos, 2.970 verificações
  aprovadas, 0 falhas, 0 erros de sanitizador** (`work/test-groups3.log`).
- Grupos novos: cache 71, cpu_gpu 81, drivers 190, goose 181, video 165,
  photo 108, cache_cpu 166, gpu 123, drivers_extra 164, editores 179,
  goose_glue 57, perf 112.
- `installer_audit`: 23/23 OK (com patch S-12).
- Binários nativos sem clang: `tests/make_binarios_sem_clang.py` regenera
  os 5 binários byte-idênticos (sha256 conferidos); grupos compat 17/0,
  archive 18/0, fuzz 6/0, shell_apps 30/0, forge 49/0.
- TLS e2e: 69/0; rede: 158/0; v19: 97/0; v20: 29/0.

Desempenho por perfil (build `-O2` sem sanitizadores, evidência em
`work/modules/desempenho-estresse/evidence/`):

| Medida (host de validação) | MÍNIMO (1 CPU, 512 MiB) | MÉDIO (2 CPU) | MÁXIMO (4 CPU, 8 GiB) |
|---|---|---|---|
| memcpy 64 MiB | 3,297 ms / 18,96 GB/s | 3,941 ms / 15,86 GB/s | 3,166 ms / 19,74 GB/s |
| compositor 1080p cheio | 1,159 ms | 1,147 ms | — |
| compositor sujo 200×100 | 0,004 ms | 0,004 ms | 0,004 ms |
| upscale bilinear 2x 640×480 | 4,771 ms, PSNR 34,02 dB | 4,709 ms | — |
| ACES 1M px | 2,273 ms | 2,242 ms | — |
| export 64 MiB (disco host) | 74,156 ms | 95,702 ms | — |
| import 64 MiB (disco host) | 252,317 ms | 298,889 ms | — |
| abertura de app (simulada) | 1,570 ms (orçamento 800 ms) | 2,205 ms (500 ms) | 2,833 ms (300 ms) |
| sobrecarga (fator x) | 1,03 APROVADO | 0,94 APROVADO | 1,00 APROVADO |

A abertura de app é um proxy de working set, não a abertura real de um app
na GUI — o número é um limite inferior, não uma medida de app real.

## 5. O que não foi possível fazer, e por quê

- **Hardware físico**: nada foi testado em hardware físico. GPU só com PCI
  falso; driver 2D virtio-gpu não existe (só o esqueleto
  `arch/virtio_gpu.hpp` + `arch/native_skel.hpp`); VRAM desconhecida.
  Wi-Fi/Bluetooth/bateria/rádio/TV validados no simulador com dispositivos
  falsos; em hardware físico, seguem como NÃO TESTADO.
- **QEMU/clang/mingw**: não instalados neste ambiente; validação cruzada das
  4 arquiteturas fica para o CI (`.github/workflows/giraos.yml`).
- **Apps de vídeo/foto**: registrados no desktop só como entradas (as
  subclasses `ui::App` com desenho de janela estão pendentes) e os comandos
  de Shell `veditor`/`foto` ainda não foram registrados. O estado, o layout,
  os atalhos e os testes existem e passam; falta a GUI.
- **ARM64 sem detecção de cache** (falta CTR_EL0/CLIDR_EL1); folha 4 Intel
  nunca exercitada em CPU real (host é AMD) — só registradores sintéticos.
- **Segurança**: pendências P-01–P-05 e S-09/S-10 sem patch; S-04 parcial
  (`Playlist::key`/`rendition` sem guarda). Ver
  `RELATORIO-SEGURANCA-v2.1.md`.
- **Desenho da janela do app de vídeo** não existe (só estado/layout/atalhos).
- **Catálogo de fotos sem persistência**; EPG não armazenado; call sites de
  boot (cache_tune, gpu::enumerate) e `shelldrv`/`connectui` no Shell ainda
  não ligados; `classificar_gargalo()` sem medidas ao vivo.
- **Gap residual de 7.523 bytes (0,10%)** entre o conteúdo textual extraído
  da v1.13 e o total declarado no `.md` original — hipótese: convenção de
  contagem do gerador; nenhum arquivo está faltando (contagem verificada:
  261 arquivos textuais extraídos, 335 na v2.1 final).

## 6. Próximos passos sugeridos

1. Rodar o CI com clang/lld/QEMU (validação cruzada x86_64/ARM64/ARMv7/RISC-V).
2. Implementar as subclasses `ui::App` dos editores e os comandos de Shell
   `veditor`/`foto`; ligar os call sites de boot e da Central.
3. Driver 2D virtio-gpu real e medição de VRAM.
4. Detecção de cache ARM64 (CTR_EL0/CLIDR_EL1) e teste da folha 4 Intel em
   CPU Intel real.
5. Resolver as pendências de segurança P-01–P-05, S-09, S-10 e S-04.
6. Validar Wi-Fi/Bluetooth/bateria/rádio/TV em hardware físico e registrar
   os resultados.
