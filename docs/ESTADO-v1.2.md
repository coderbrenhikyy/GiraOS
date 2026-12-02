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
| Testes unitários (ASan + UBSan) | 445 aprovados, 0 falhas (eram 271 na v1.1; 154 novos de rede) |
| Cenários de desktop em 640×480, 1366×768, 1920×1080, 3840×2160 | 4 × 50 aprovados (eram 4 × 46) |
| ELF x86_64 do GiraForge CC executados nativamente | 3/3 idênticos ao gcc/g++ |
| Vitrine 1280×720 | 52 aprovadas, 60 capturas (15 em `docs/capturas/`) |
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

### 2.5 Rede base: virtio-net, Ethernet, ARP, IPv4, ICMP, UDP, DHCP e DNS

| Peça | Arquivo | O que faz |
|---|---|---|
| Interface de placa | `net/nic.hpp` | contrato entre driver e pilha |
| Primitivas | `net/proto.hpp` | ordem de bytes, somas RFC 1071 (IPv4/ICMP/UDP com pseudo-cabeçalho), endereços |
| Driver | `arch/virtio_net.hpp` | virtio 1.x por PCI (1AF4:1041 e 1AF4:1000 transicional), filas RX/TX, MAC e enlace pelo espaço do dispositivo; índices e tamanhos vindos do dispositivo são conferidos |
| Descoberta | `arch/net_native.hpp` + HALs | só no modo nativo (no modo firmware o driver do UEFI é dono da placa) |
| Pilha | `net/net.hpp` | Ethernet II; cache ARP (16 entradas, expiração, 3 tentativas, fila de 4 pacotes); IPv4 com soma, rota direta/gateway e entrega local (127/8 e o próprio IP); eco ICMP nos dois sentidos e erros "inalcançável"; UDP com multiplexação de portas; cliente DHCP (DISCOVER→OFFER→REQUEST→ACK, retransmissão 1–16 s, NAK, renovação em T1, religação em T2, expiração, queda de enlace); resolvedor DNS tipo A (3 tentativas, cache positivo e negativo, CNAME) |
| Leitores hostis | `net/dns.hpp`, `net/dhcp.hpp` | ponteiros de compressão só para trás + limite de 16 saltos, rótulos reservados, nomes > 253 bytes, opções DHCP fora dos limites |
| Terminal | `ui/shell.hpp` | `rede` (placa, MAC, IP/prefixo, gateway, DNS, estado do DHCP, contadores), `rede renovar`, `rede arp`, `ping <ip\|nome> [-c N]` e `dns <nome>`, sem bloquear (Ctrl+C cancela) |
| Barra superior | `ui/desktop_render.hpp` | ícone de rede apagado sem endereço IP, aceso com IP válido |

*Ajustes → Rede* (tela já existente, não alterada) passou a mostrar dados reais porque lê a mesma API,
e o botão "Renovar DHCP" agora renova de verdade.

**Como foi validado (somente simulação; nenhum hardware ou QEMU):**
- o `virtio_net::Driver` real é inicializado pelo caminho PCI completo contra um espaço de configuração
  falso cuja BAR é memória do hospedeiro (`arch/host/vnet_sim.hpp`). Limitação: memória comum em vez de
  MMIO, então registradores como `queue_select` não reagem como num dispositivo real;
- do outro lado das virtqueues há um roteador virtual (`arch/host/vrouter.hpp`) com rede no estilo do
  QEMU "user" (10.0.2.2 gateway, 10.0.2.3 DNS, 10.0.2.15 concedido) e nomes no TLD reservado `.test`.
  Ele tem soma de verificação e leitura de pacotes próprias, para conferir a pilha contra uma
  implementação independente. Ao longo dos testes ele não encontrou nenhuma soma errada nem quadro curto;
- testes: vetores do RFC 1071, 400 segmentos UDP comparados com a implementação independente, DNS
  truncado em cada byte, 30 000 respostas DNS e 20 000 mensagens DHCP mutadas, 20 000 quadros
  mutados no caminho de entrada inteiro, todos os estados do DHCP, ARP (cache, fila, expiração,
  desistência), ping nos dois sentidos, broadcast ignorado, UDP, entradas inválidas do dispositivo,
  anel de TX cheio e os comandos do terminal. Nos cenários de desktop, o kernel obtém IP pelo laço
  principal e o `ping` do terminal recebe resposta.

**Para testar no QEMU (não executado aqui):** `-netdev user,id=n0 -device virtio-net-pci,netdev=n0`.
O ping para fora da rede "user" do QEMU depende de permissão de ICMP no hospedeiro.

### 2.6 TCP, HTTP e o Navegador na web

| Peça | Arquivo | O que faz |
|---|---|---|
| TCP (cliente) | `net/net.hpp` | aperto de mão com MSS; recepção em ordem num anel de 32 KiB com janela real; retransmissão go-back-N com RTO da RFC 6298 e regra de Karn; sonda de janela zero; FIN/TIME_WAIT; RST exato e ACK de desafio (RFC 5961); RST para conexões desconhecidas; 4 conexões simultâneas |
| HTTP/1.1 | `net/http.hpp` | URL (porta, consulta, %XX, recusa usuário@ e IPv6), resolução de links da RFC 3986, corpo por Content-Length, chunked e fechamento, até 5 redirecionamentos, limites de 32 KiB de cabeçalho e 8 MiB de corpo, Content-Length duplicado recusado |
| Navegador | `ui/apps/app_browser.hpp` | carrega `http://` sem travar (página "Carregando…" com KiB recebidos), links relativos e absolutos no mesmo servidor, endereço digitado sem esquema vira `http://`, barra de endereços atualizada após redirecionamento, páginas de erro específicas (servidor não encontrado, sem rede, recusado, tempo esgotado) |
| HTTPS | — | **não implementado**. `https://` mostra uma página dizendo isso e oferece a versão `http://`; nada simula conexão segura |

O rodapé de *Ajustes → Rede* foi corrigido (citava SNP, que não existe).

**Validação (simulação):** o roteador virtual ganhou um servidor TCP/HTTP próprio em 198.51.100.10:80
com páginas normais, grandes (200 000 bytes), chunked, redirecionamentos, laço de redirecionamento,
corpo curto, RST no meio e respostas hostis. Testes: aperto de mão, RTO, fechamento limpo nos dois
lados, porta recusada, SYN sem resposta (desiste após 31 s), controle de fluxo com leitor lento
(janela zero e reabertura), perda de segmento nos dois sentidos com recuperação e conteúdo idêntico,
RST para segmento perdido, 20 000 segmentos TCP mutados, 9 casos de resolução de URL e o Navegador
abrindo página http, seguindo link relativo e redirecionamento. Captura: `docs/capturas/v18b_navegador_http.png`.

**Pendências da rede:** TLS/HTTPS (e por isso a busca pelo Google, que exige HTTPS); imagens de páginas
da web (só imagens locais aparecem); IPv6; Wi-Fi e outras placas Ethernet (e1000, RTL8139, USB); rede no
modo firmware (SNP); remontagem de fragmentos IPv4; recepção TCP fora de ordem (hoje descarta e pede de novo).

## 3. O que NÃO foi feito

O pedido cobre 24 frentes; esta rodada entregou a base funcionando, os três bugs,
a imagem SD e a correção do FAT. **Todo o resto abaixo continua como na v1.1:**

- **Rede:** base, TCP e HTTP prontos (seções 2.5 e 2.6). Falta TLS, então `https://` não abre.
  Também faltam Wi-Fi, IPv6 e outras placas.
- **Navegador:** sem favoritos, histórico persistente, abas ou motor de busca (o Google exige HTTPS).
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

Ordem sugerida para as próximas rodadas, por dependência: (1) TLS 1.3 (SHA-256, HKDF, X25519,
ChaCha20-Poly1305/AES-GCM, X.509 e raízes) para abrir `https://` e a busca; (2) (3) favoritos/busca no Navegador; (4) redesenho da IDE e da Música;
(5) apps novos, um por rodada.
