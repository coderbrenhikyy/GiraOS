# GiraOS Elite v1.2 — estado real desta rodada

Este documento separa **o que foi feito e verificado** do **que continua pendente**.
Nada aqui foi testado em hardware físico; tudo foi validado no simulador
hospedeiro (ASan + UBSan) e pela compilação cruzada UEFI. O QEMU não estava
disponível neste ambiente, então **o boot em máquina virtual não foi repetido**
nesta rodada (o da v1.1 não foi reconfirmado).

## 1. Verificação

| Verificação | Resultado |
|---|---|
| Compilação UEFI x86_64 e ARM64, `-Werror` | OK |
| Testes unitários (ASan + UBSan) | 291 aprovados, 0 falhas (eram 271) |
| Cenários de desktop em 640×480, 1366×768, 1920×1080, 3840×2160 | 4 × 48 aprovados (eram 4 × 46) |
| ELF x86_64 do GiraForge CC executados nativamente | 3/3 idênticos ao gcc/g++ |
| Vitrine 1280×720 | 45 aprovadas, 59 capturas (14 em `docs/capturas/`) |
| Boot em QEMU / hardware físico | **não executado** |

Reproduzir: `./build.sh test`.

## 2. O que foi feito

### 2.1 Repositório reconstituído
O repositório estava vazio; o código veio embutido no relatório da v1.1 (108 arquivos).
Faltavam, e foram recriados:
- `ui/font_faces.hpp` — regenerado por `tools/gen_fonts.py` a partir de Inter,
  JetBrains Mono e Source Serif 4 (pacotes `@fontsource`, SIL OFL 1.1). Licenças em `docs/licencas/`.
- `tests/guests/guest.c`, `guest_win.c` e os repositórios de exemplo `c_app`, `c_torture`,
  `js_app`, `js_torture`. **São reescritas**, feitas para satisfazer as mesmas verificações;
  os originais da v1.1 podem ter sido mais exigentes. Se você tiver o .zip, vale restaurá-los.
- `build.sh` agora refaz as fixtures quando qualquer fonte de teste muda (antes só olhava dois scripts).

### 2.2 Bugs conhecidos corrigidos (com teste de regressão)
- **Contador de FPS em 0.** Causa: a composição é sob demanda e o campo contava só
  redesenhos; com a tela parada dava 0. Agora `fps` é a taxa efetiva do laço de 60 Hz
  (cai de verdade se um quadro estourar o prazo) e `redraw_fps` guarda os redesenhos.
- **Indicador de RAM.** Causa: `heap_used()` conta a arena inteira entregue ao KHeap.
  Novo `MemoryManager::in_use()` desconta o que o KHeap ainda tem livre; o comando `info` usa esse valor.
- **`ls -la`.** As opções eram aceitas e ignoradas. Agora `-l` (tipo, proteção, tamanho, hora),
  `-a` (ocultos, `.` e `..`), `-h`, opções combinadas ou separadas, vários caminhos e erro para opção inválida.

### 2.3 Raspberry Pi: imagem de cartão SD
`tools/make_sd_image.py` gera MBR + FAT32 com `EFI/BOOT/BOOTAA64.EFI`, `giraos.cfg` e os
arquivos de firmware passados em `--firmware`, sem root nem ferramentas externas. Depois relê a
imagem com um leitor independente e grava um manifesto SHA-256 (`--verify` confere depois).
Guia em `docs/raspberry-pi.md`.

### 2.4 Achado da auditoria: driver FAT não abria discos particionados
O teste cruzado da imagem SD mostrou que `kernel/fat.hpp` só aceitava volumes sem tabela de
partições, então `montar` falhava em qualquer imagem de cartão/pendrive real. Corrigido: entra na
primeira partição FAT do MBR, com checagem de limites (teste com tabela hostil incluído).

## 3. O que NÃO foi feito

O pedido cobre 24 frentes; esta rodada entregou a base funcionando, os três bugs,
a imagem SD e a correção do FAT. **Todo o resto abaixo continua como na v1.1:**

- **Rede:** sem driver (virtio-net/Ethernet/Wi-Fi), TCP/IP, DHCP, DNS, HTTP ou TLS. O Navegador só abre
  páginas locais e *Ajustes → Rede* é só interface. O ícone de Wi-Fi na barra superior é decorativo.
- **Navegador:** sem favoritos, histórico persistente, abas novas ou motor de busca configurável.
- **Kernel:** sem multitarefa preemptiva, MMU/ring 3, SMP, IPC. ARMv7 e RISC-V não iniciados.
  xHCI, NVMe e TCP não integrados.
- **IDE e Música:** não foram redesenhadas.
- **Apps novos não criados:** editor de fotos tipo Lightroom (o Revela existente não foi ampliado),
  Câmera, estúdio musical/DAW, jogo de plataforma 2.5D, companheiro de desktop e tempo de uso.
- **Revela:** continua com uma trilha, sem áudio, sem corte, sem H.264/MP4, exportação 480×270.
- **Ajustes:** sem foto de perfil. **Forma 3D:** só primitivas.
- **Detecção de hardware / adaptação por tipo de dispositivo / rotação:** não ampliadas.
- **Otimização (AVX2 etc.), fuzzing e auditoria de segurança ampla:** não feitas, além do caso FAT acima.
- **Vídeos de demonstração:** não gravados.

Ordem sugerida para as próximas rodadas, por dependência: (1) virtio-net + TCP/IP + DHCP/DNS + HTTP,
testável no simulador; (2) TLS; (3) favoritos/busca no Navegador; (4) redesenho da IDE e da Música;
(5) apps novos, um por rodada.
