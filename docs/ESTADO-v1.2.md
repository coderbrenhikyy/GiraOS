# GiraOS Elite v1.2 — estado real desta rodada

Este documento separa **o que foi feito e verificado** do **que continua pendente**.
Três níveis de validação aparecem abaixo, sempre identificados:
- **simulador**: o kernel compilado para o hospedeiro, com ASan + UBSan (`./build.sh test`);
- **QEMU**: as imagens UEFI reais (`BOOTX64.EFI`, `BOOTAA64.EFI`) inicializadas no QEMU 8.2 com
  OVMF/AAVMF, ou seja hardware **emulado** (`./build.sh qemu`, seção 2.10);
- **hardware físico**: **nenhum teste**. Nenhum PC, Raspberry Pi, notebook ou periférico real foi usado.

## 1. Verificação

| Verificação | Resultado |
|---|---|
| Compilação UEFI x86_64 e ARM64, `-Werror` | OK |
| Testes unitários (ASan + UBSan, heap do kernel visível ao ASan) | 649 aprovados, 0 falhas (eram 271 na v1.1; os novos cobrem rede, criptografia, TLS, Navegador, Lume, JPEG, GIF, AAC, os apps da seção 2.14, a mídia do Revela, 2.15, o H.264 Main/High, 2.19, o *fuzzing* da seção 2.16 e a apresentação por GOP.Blt, 2.20) |
| Cenários de desktop em 640×480, 1366×768, 1920×1080, 3840×2160 | 4 × 53 aprovados (eram 4 × 46), inclusive GIF animado tocando e pausando em Imagens |
| ELF x86_64 do GiraForge CC executados nativamente | 3/3 idênticos ao gcc/g++ |
| Vitrine 1280×720 (agora dentro do `./build.sh test`) | 233 aprovadas, 87 capturas (42 em `docs/capturas/`) |
| Decodificador H.264 contra a decodificação do ffmpeg: 9 fluxos Baseline + 13 Main/High (CABAC, quadros B, ponderada, 8×8, matrizes) + Annex B | todos os quadros iguais **bit a bit**, em ordem de exibição (2.19) |
| MP4 exportado pelo Revela (H.264 + FLAC) decodificado pelo ffmpeg | vídeo igual bit a bit ao do GiraOS; áudio igual à mistura em WAV |
| WAV exportado pelo Estúdio lido pelo módulo `wave` do Python | 2 canais, 16 bits, 44,1 kHz, 10,6 s |
| Leitor JPEG contra o Pillow (libjpeg-turbo), 10 vetores | todos ≥ 51 dB de PSNR (praticamente idênticos) |
| Leitor GIF contra o Pillow, 7 arquivos de 3 gravadores (próprio, Pillow, ffmpeg) | 30 quadros idênticos pixel a pixel, com atrasos e repetição (2.18) |
| Decodificador AAC-LC contra o ffmpeg (estéreo, 5.1, blocos curtos, TNS, PNS, intensidade, M/S, pulsos) | 99–117 dB de SNR, diferença máxima de 1 LSB (2.17) |
| *Fuzzing* com sementes reais mutadas, sob ASan + UBSan | 4610 arquivos por execução (imagens, áudio, compactados, zlib, FAT, executáveis, HTML, MP4/H.264) sem erro de memória (2.16, 2.19) |
| Arquivos exportados pelo Lume conferidos pelo Pillow (decodificador independente) | JPEG e PNG 900×600 abrem; PSNR JPEG × PNG = 40,4 dB |
| TLS 1.3 contra OpenSSL 3.5 real (Python `ssl`) | 20 verificações aprovadas (ver 2.7) |
| QEMU x86_64 (OVMF) e ARM64 (AAVMF), imagem UEFI real com virtio-net | 2 × 10 aprovadas no modo nativo (seção 2.10) e 2 × 11 no modo firmware, pela placa do UEFI (SNP, 2.20), inclusive acesso real à Internet, o Navegador, a FAT do disco de boot íntegra e o QEMU vivo até o fim do roteiro (2.21) |
| ISO para emuladores (Zelicra e afins), 512 MB e 1 núcleo, 14 configurações de vídeo/entrada/disco | 14/14 com imagem, toque ou mouse e teclado; rede real nas 2 com placa (2.20). No aplicativo Zelicra em si: **não testado** |
| Revela abrindo MP4 H.264 High com quadros B na imagem UEFI real (QEMU x86_64 e ARM64) | quadros 0, 1 e 2 em ordem, cada um casa com o do ffmpeg; roteiro com captura de tela, não automático (2.19) |
| Hardware físico | **não testado** |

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

### 2.7 HTTPS: TLS 1.3, certificados e criptografia própria

| Peça | Arquivo | O que faz |
|---|---|---|
| Hashes | `kernel/crypto/sha2.hpp` | SHA-256/384/512, HMAC, HKDF, comparação em tempo constante |
| Cifras | `kernel/crypto/chacha.hpp`, `aes.hpp` | ChaCha20-Poly1305 (RFC 8439) e AES-128/256-GCM |
| Troca de chaves | `kernel/crypto/x25519.hpp` | X25519 (RFC 7748), tempo constante |
| Assinaturas | `kernel/crypto/bignum.hpp`, `rsa.hpp`, `ecc.hpp` | Montgomery até 4096 bits; RSA PKCS#1 v1.5 e PSS; ECDSA P-256/P-384 (só verificação) |
| Aleatoriedade | `kernel/crypto/random.hpp` + HALs + boot | gerador ChaCha20 com troca de chave a cada pedido; fontes: RDSEED/RDRAND, RNDR, `EFI_RNG_PROTOCOL` lido antes do ExitBootServices, jitter de ciclos e de chegada de pacotes. `rede` mostra se a fonte é forte ou fraca |
| X.509 | `net/x509.hpp` | DER estrito, cadeia até a raiz, basicConstraints, pathLen, keyUsage, EKU, validade, nome por subjectAltName (curinga de um rótulo, IP); extensão crítica desconhecida = recusa |
| Raízes | `net/roots.hpp` (gerado por `tools/gen_roots.py`) | 119 raízes do pacote Mozilla do sistema (licença em `docs/licencas/raizes-mozilla.txt`); raízes extras em `/disco/certificados/*.der` |
| TLS 1.3 | `net/tls.hpp` | X25519; TLS_AES_128_GCM_SHA256 e TLS_CHACHA20_POLY1305_SHA256; CertificateVerify ECDSA e RSA-PSS; KeyUpdate; modo de compatibilidade; certificado de cliente vazio quando pedido |
| HTTP | `net/http.hpp` | `https://` e redirecionamentos para `https://`; corpo até o fechamento sem `close_notify` é tratado como truncado |
| Navegador | `ui/apps/app_browser.hpp` | abre `https://`; erro de certificado vira página "Conexão segura falhou" sem carregar nada; texto com espaços busca no **Google (padrão)**, com DuckDuckGo e Bing na página inicial (gravado em `Settings.search_engine`, NVRAM v4) |

**Validação (tudo em software, nenhum hardware):**
- vetores oficiais: FIPS 180-4, RFC 4231, RFC 5869, RFC 8439, FIPS 197, GCM (McGrew/Viega), RFC 7748 com 1000 iterações;
- assinaturas ECDSA P-256/P-384 e RSA 2048/3072/4096 (PKCS#1 e PSS) geradas pela biblioteca `cryptography`, e versões adulteradas recusadas;
- **as 119 raízes reais lidas pelo parser e as 116 autoassinaturas SHA-2 conferidas** (as outras 3 usam SHA-1, que não é verificado);
- cadeias de teste com um defeito cada (expirada, ainda não válida, outro nome, autoassinada, intermediária sem CA, EKU só de cliente, sem intermediária) e 20 000 certificados mutados;
- **TLS 1.3 de ponta a ponta contra OpenSSL 3.5** (`tests/tls_server.py`), passando pela virtio-net simulada e pelo roteador virtual, que encaminha a porta 443 para o servidor real (`tests/sock_bridge.cpp`): ECDSA e RSA, as duas cifras, IP literal, 120 000 bytes, `close_notify`, truncamento, todos os certificados defeituosos, raiz desconhecida, relógio ausente, servidor só com TLS 1.2 e **um byte adulterado no caminho (no handshake e nos dados), sempre detectado**;
- vitrine: o Navegador abre `https://servidor.giraos.test/` com a raiz importada de `/disco/certificados`, mostra a página de erro para certificado expirado e monta as URLs de busca. Captura: `docs/capturas/v18c_navegador_https.png`.

`./build.sh test` sobe o servidor TLS de teste sozinho (precisa de Python com `ssl` e do pacote `cryptography`).

**Limitações conhecidas do TLS:** sem TLS 1.2 (sites só com 1.2 recebem mensagem clara); sem HelloRetryRequest
(servidor que recusa X25519); **sem verificação de revogação** (OCSP/CRL) e sem Certificate Transparency; sem retomada
de sessão; a S-box do AES é tabela (sujeita a temporização de cache por código na mesma máquina; ChaCha20 não tem isso);
`nameConstraints` crítica faz o certificado ser recusado; raízes Ed25519/P-521 não são carregadas. Um site real
(`https://example.com/`) foi aberto pelo QEMU (seção 2.10); nenhum outro site foi testado.

### 2.8 Navegador: abas, favoritos, histórico e cadeado

- **Abas** (até 6): cada uma com endereço, histórico de voltar/avançar, rolagem, conexão HTTP/TLS e documento próprios.
  Abas em segundo plano continuam carregando; trocar de aba reexibe o documento guardado sem baixar de novo.
  Ctrl+T nova aba, Ctrl+W fecha a aba (a janela só fecha na última), Ctrl+Tab / Ctrl+Shift+Tab alternam, botões na faixa de abas.
- **Favoritos** com pastas (Geral, Trabalho, Estudos, Lazer): estrela na barra de endereços ou Ctrl+D; página
  `gira://favoritos` (Ctrl+B) para abrir, remover, reordenar e mover entre pastas.
- **Histórico** (até 200 páginas, sem duplicar recarregamentos): página `gira://historico` (Ctrl+H) agrupada por dia, com "Limpar histórico".
- Favoritos e histórico ficam em `/disco/navegador/favoritos.txt` e `historico.txt` (texto, um item por linha) e são
  gravados no volume de boot quando o firmware permite (modo firmware); no modo nativo duram até desligar.
- **Cadeado** na barra de endereços e nas abas para páginas que vieram por TLS com certificado validado.
- Testes (vitrine): abrir/trocar/fechar abas, carregamento em segundo plano, voltar por aba, favoritos (adicionar,
  pasta, reordenar, remover, reler do arquivo com linha inválida), histórico (registro, página, limpar), Ctrl+W.
  Capturas: `v18d_navegador_abas_favorito.png`, `v18e_navegador_favoritos.png`, `v18f_navegador_historico.png`.

**Pendências da rede:** imagens de páginas da web (só imagens locais aparecem); IPv6; Wi-Fi e outras placas Ethernet
(e1000, RTL8139, USB); rede no modo firmware (SNP); remontagem de fragmentos IPv4; recepção TCP fora de ordem (hoje
descarta e pede de novo).

### 2.9 IDE (GiraStudio) no visual do sistema, e o bug dos vãos entre tokens

- **Bug corrigido:** o editor posicionava cada token numa grade fixa de 9 px por caractere, mas a fonte
  monoespaçada da IDE avança 8 px (13 px de corpo). Resultado: um vão depois de cada palavra realçada
  (`#include   <stdio.h>`, `int  fib (int  n)`). A grade agora é o avanço medido da própria fonte, e um teste
  de regressão nos 4 cenários confere isso depois que a janela termina de abrir. A primeira linha do painel de
  saída também era cortada (cálculo de linha de base do texto antigo) e foi corrigida.
- **Visual refeito sobre o tema do sistema** (claro/escuro, cor de destaque): barra de ferramentas com ícone e
  rótulo (Executar em destaque, Salvar, Verificar, Novo, Assistente), seletor de perfil em pílula, explorador com
  ícones de pasta/arquivo coloridos por linguagem e setas, abas com ícone, indicador de modificado e botão de
  fechar, barra de busca/renomear em campo arredondado, popup de autocompletar em cartão, painel inferior com abas
  com ícones e contador de problemas, problemas com ícone de erro/aviso, terminal em fundo próprio, barra de
  estado com perfil, caminho, posição, linguagem e codificação. Interface em Inter; código em JetBrains Mono;
  cores de sintaxe próprias para tema claro e escuro.
- Nenhuma função da IDE mudou: os testes existentes (abrir projeto, autocompletar, renomear, F12, F5, Ctrl+F7,
  perfis) continuam passando. Captura: `docs/capturas/v33_ide.png`.

**Música:** todas as entradas da janela de música (F7, Dock, Iniciar, Arquivos, comando `player`) levam ao app
redesenhado na v1.1 (capa, controles, abas Fila/Biblioteca/Equalizador/Visualizador, `docs/capturas/v34_musica.png`).
Não há mais um caminho com o visual antigo em texto, então o item da lista de bugs já estava resolvido.

### 2.10 Validação no QEMU (hardware emulado) e na Internet real

O QEMU 8.2 com OVMF (x86_64) e AAVMF (ARM64) foi instalado neste ambiente. `tests/qemu_net_test.py`
(também `./build.sh qemu`) inicializa a **imagem UEFI real** com uma `virtio-net-pci` na rede "user" do QEMU,
desbloqueia a tela, abre o terminal e digita comandos pela porta serial (independe do layout de teclado).
Verificações, nas duas arquiteturas, **todas aprovadas**:

| Verificação | x86_64 | ARM64 |
|---|---|---|
| driver virtio-net encontra a placa (x86: portas 0xCF8; ARM64: ECAM via ACPI MCFG) | OK (PCI 00:02.0) | OK (PCI 00:04.0) |
| DHCP do QEMU: 10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3 | OK | OK |
| `rede`, `dns localhost` | OK | OK |
| `web http://` (TCP real até um servidor do hospedeiro) | OK | OK |
| `web https://` — TLS 1.3 com OpenSSL, cadeia ECDSA validada até a raiz de `/disco/certificados` | OK | OK |
| `https://` de 120 000 bytes | OK | OK |
| aleatoriedade (RDSEED/RDRAND no x86, RNDR no ARM64) | forte | forte |

E, só registrado (depende da rede do ambiente), **funcionou nas duas**: `ping 10.0.2.2` (0% de perda),
`dns example.com` (endereço real) e **`https://example.com/` da Internet real**: TLS 1.3 com
`TLS_AES_128_GCM_SHA256`, CertificateVerify RSA-PSS, cadeia WebPKI real validada pelas 119 raízes do
sistema. O Navegador abriu a mesma página (`navegador https://example.com/`).
Capturas: `docs/capturas/qemu/` (terminal e Navegador nas duas arquiteturas).

**Bug real achado assim:** no example.com, depois de uma quebra de linha as palavras seguintes voltavam
para a margem e eram desenhadas por cima da que quebrou ("relying" + "on it"). Causa: a palavra que
quebrava a linha não desmarcava `line_start`. Corrigido (e espaços no início de linha quebrada deixaram
de contar); o teste de regressão usa o HTML do site e foi conferido por mutação (sem a correção ele falha).
Também: navegar por código (terminal, testes) agora pede redesenho.

**Novos comandos do terminal:** `web <url>` (estado, tipo, tamanho, dados do TLS e começo do corpo;
corpo binário não é despejado) e `navegador [url]`. O kernel registra na serial cada mudança de
endereço IP. `tools/qemu_run.py` ganhou `--net` e serial bidirecional (`send`).

**Limites desta validação:** QEMU é emulação. Placas reais (e1000, Realtek, Intel Wi-Fi), USB e
o Raspberry Pi continuam sem teste; ARMv7 não foi testado.

### 2.11 Foto de perfil (Ajustes > Conta)

Nova página **Conta** em Ajustes (também aberta pelo usuário no menu Iniciar e pelo cabeçalho da barra
lateral de Ajustes):

- **Escolher foto…** lista as imagens (PNG, JPEG, BMP, PPM, QOI) de `/usuarios/admin` e `/disco`;
- **editor de recorte**: a imagem inteira aparece numa caixa, com o quadrado do recorte e o círculo do
  avatar; fora do recorte fica escurecido. Para ajustar dá para **arrastar** a imagem com o mouse,
  usar as **setas** ou o **zoom** (100–400%, botões − / + ou controle deslizante). Há
  **pré-visualização redonda** ao vivo em dois tamanhos (96 e 44 px);
- **Salvar foto** reduz o recorte para 256 × 256 por média de área e grava `/disco/usuario/foto.bmp`
  (volume de boot no modo firmware). **Remover** volta às iniciais e apaga o arquivo; **Cancelar** descarta;
- a foto aparece **em todo lugar que mostra o perfil**: tela de bloqueio, menu Iniciar, barra lateral e
  página Conta de Ajustes. Todos usam a mesma função `draw_avatar()` (`ui/profile.hpp`), que tem máscara
  circular com antialias 4 × 4 e cache por tamanho, invalidado quando a foto muda;
- a foto é **carregada no boot** a partir do arquivo.

Testes (vitrine, pela rota real de eventos de mouse): o usuário no Iniciar abre a Conta; a lista inclui
as duas pastas; o recorte começa centralizado; **arrastar** move o recorte durante o gesto e para na
borda; mover sem botão não altera nada. Com uma imagem sintética metade vermelha, metade azul, o recorte
salvo é a metade certa (por arraste e pelas setas). `foto.bmp` tem 256 × 256 e é idêntica à foto em
memória. Também são testados: remover (apaga o arquivo), zoom e setas, e recarregar do arquivo
("reinício"), que devolve os mesmos pixels. Os pixels do avatar **na tela** do Iniciar e da tela de
bloqueio são iguais aos da foto, e o canto do avatar é transparente.
Com 9 páginas, a barra lateral de Ajustes encolhe o espaçamento em janelas baixas. Um cenário novo confere,
nas 4 resoluções, que **Conta** fica visível; sem o ajuste, ele falha em 640×480 (conferido por mutação).
Capturas: `v23b_conta_recorte.png`, `v23c_conta_com_foto.png`, `v49_bloqueio_tema_claro.png`.
Capturas de Ajustes e do Navegador que mudaram foram atualizadas, inclusive as do Navegador que ainda
mostravam o bug de sobreposição de palavras da seção 2.10.

O que falta: há um usuário só (a conta local "Administrador"). Ainda não há como trocar o nome,
criar outros usuários ou usar a câmera como fonte da foto, porque não existe driver de câmera.

Infraestrutura de teste: cada falha agora é descarregada na hora (`fflush`). Antes, se um sanitizador
abortasse, a saída em buffer, com as falhas anteriores, se perdia.

### 2.12 Lume: revelação de fotos no estilo Lightroom (app novo)

App novo **Lume** (dock, Iniciar e busca). O motor fica em `kernel/photo/develop.hpp` e a interface em
`ui/apps/app_lume.hpp`. Todo o processamento é próprio, em C++ sem bibliotecas.

**Biblioteca e fluxo.** Tira de miniaturas com as fotos de `/disco/fotos` e `/usuarios/admin/Imagens`. As
miniaturas são geradas aos poucos, uma por quadro. Há histograma RGB ao vivo e comparação antes/depois com
divisória arrastável (`\`). O histórico registra uma entrada por ação; arrastar um controle vira uma entrada
só. Funcionam desfazer/refazer (Ctrl+Z, Ctrl+Y) e clicar em qualquer estado anterior sem perder os seguintes.
**Edição não destrutiva:** o original nunca é alterado (a vitrine confere o hash do arquivo). Os ajustes ficam
num arquivo `foto.png.lume` de texto ao lado da foto. Ele é gravado 1,5 s depois da última mudança e lido
de volta ao reabrir a foto.

**Ferramentas.**
- **Básico:** temperatura, matiz, exposição, contraste, realces, sombras, brancos, pretos, vibração (protege
  tons de pele) e saturação.
- **Curva** de pontos: Hermite monótona, com até 8 pontos, criar e arrastar na tela.
- **Detalhe:** nitidez (máscara de nitidez na luminância), redução de ruído de luminância (filtro bilateral) e
  de cor, correção manual de lente (distorção, aberração cromática, vinheta), vinheta de efeito e granulação.
- **Máscaras locais:** radial e linear (posicionadas arrastando na foto) e "assunto" (automática), cada uma
  com exposição, contraste, saturação, temperatura e suavidade da borda. Também dá para inverter e ver a
  máscara sobreposta.
- **Exportar** em JPEG (gravador baseline próprio, 4:2:0, qualidade ajustável), PNG (DEFLATE próprio), BMP,
  QOI ou PPM, nos tamanhos original, 2048 px, 1080 px ou 50%. Os arquivos vão para `/disco/exportados`.

**Óptica (simulação).** Há 8 perfis de lente: Helios-44-2 58 mm, Jupiter-9 85 mm (soviéticas), Petzval 58 e
85 mm, Optex 4 mm e 8 mm, ARRI/Zeiss Ultra Prime 10 mm e Master Zoom 16,5–110 mm (este com controle de
distância focal). Dois perfis podem ser misturados (A ↔ B), com intensidade e redemoinho ajustáveis.

Cada perfil combina:
- distorção radial (olho de peixe nas Optex);
- aberração cromática;
- vinheta e curvatura de campo (bordas suaves nas Petzval);
- brilho difuso e véu;
- formato do bokeh: disco, olho de gato e borda de bolha de sabão;
- redemoinho tangencial.

O desfoque usa uma pirâmide gaussiana com **convolução normalizada**: o assunto nítido não "vaza" para o
fundo em volta dele. A primeira versão tinha essa auréola, e ela foi vista e corrigida nesta rodada. Os
realces desfocados viram discos com o formato da lente. O **Desfoque automático** estima o assunto e o mapa
de profundidade e liga o desfoque.

**Filmes (inspirados em Kodak).** Há 14 perfis:
- negativos coloridos: Portra 160, 400 e 800, Ektar 100, Gold 200, UltraMax 400 e ColorPlus 200;
- positivos (cromo): Ektachrome E100 e Kodachrome 64;
- negativos de cinema: Vision3 250D e 500T, com halação;
- preto e branco: Tri-X 400, T-Max 100 e T-Max P3200.

Cada perfil é uma LUT 3D 33³ gerada de um modelo com curva característica por camada (pé e ombro), balanço,
desvio de matiz e saturação por setor, tratamento de tons de pele, tonalidade de sombras e realces, granulação
e halação. Há ajustes individuais de intensidade, contraste, saturação, calor, grão e halação.

**Predefinições.** São 12 de fábrica (combinações de filme, lente e ajustes). O usuário pode:
- **salvar** com nome digitado (em `/usuarios/admin/Lume/predefinicoes`);
- **compartilhar**, que grava o arquivo `.lumepreset` em `/disco/predefinicoes` (volume de boot);
- **importar** arquivos `.lumepreset` de `/disco` e `/usuarios/admin`; arquivos inválidos são recusados.

Uma predefinição aplica só o "visual": não mexe nas máscaras nem no ponto de foco.

**Honestidade sobre o que é aproximado:**
- Os perfis de lente e de filme são **aproximações visuais ajustadas a olho** a partir de características
  publicamente descritas. **Não são medições** de lentes ou filmes reais e não reproduzem a física exata. A
  interface diz isso no painel de filmes.
- Kodak, Portra, Ektar, Ektachrome, Kodachrome, Vision3, Tri-X, T-Max, Gold, UltraMax e ColorPlus são marcas
  da Eastman Kodak Company. Helios, Jupiter, Petzval, Optex, ARRI e Zeiss são marcas de seus donos. Os nomes
  só identificam o que se tenta imitar.
- A detecção de assunto e profundidade é **heurística, sem IA**: nitidez local, tons de pele (YCbCr) e
  posição no quadro. Funciona quando o assunto é a parte mais nítida ou tem pele. Em fotos com tudo em foco,
  o resultado se apoia só na posição.
- Uma foto 2D não guarda perspectiva. A "compressão" de teleobjetiva **não é recriada**: a distância focal do
  zoom muda o enquadramento (recorte central, até 3×), a distorção e a quantidade de desfoque.

Testes:
- **32 unitários:**
  - parâmetros padrão devolvem a foto original (erro ≤ 1/255);
  - +1 EV dobra a luz;
  - o tom nunca inverte a ordem, mesmo com ajustes extremos;
  - realces recuperam luz estourada;
  - curva e arquivo `.lume` (ida e volta);
  - arquivos inválidos ou enormes não estouram buffers (ASan);
  - olho de peixe em barril;
  - plano de foco nítido com fundo desfocado;
  - bokeh redondo na lente neutra e em olho de gato na Helios;
  - P&B neutro e os 14 filmes;
  - máscaras;
  - estimativa de assunto;
  - grão repetível;
  - redução de ruído e nitidez;
  - zlib, PNG, QOI e PPM sem perdas, e estrutura do JPEG.
- **57 na vitrine**, pelos eventos reais de mouse, roda e teclado. Cobrem: deslizar a exposição,
  Ctrl+Z/Ctrl+Y, predefinição, filme, Helios com desfoque automático (pessoa nítida, fundo desfocado),
  antes/depois, curva, máscara arrastada, salvar predefinição com nome digitado, compartilhar, importar,
  histórico, exportar JPEG e PNG e reabrir a edição.
- O JPEG e o PNG exportados são **abertos pelo Pillow** no `./build.sh test`: um decodificador independente,
  com PSNR de 40,4 dB entre os dois.

Capturas: `v60_lume_biblioteca.png`, `v61_lume_filme_trix.png`, `v62_lume_helios_desfoque.png`,
`v63_lume_antes_depois.png`, `v64_lume_curva.png`, `v65_lume_mascara.png`.

**Limites atuais:**
- sem RAW, recorte/rotação, painel HSL nem pincel;
- a revelação roda inteira a cada ajuste e não é progressiva, então em máquinas lentas a interface espera;
- a exportação usa cerca de 70 bytes por pixel e recusa, com aviso, tamanhos que não cabem na memória
  (por exemplo, 12 MP pede uns 840 MB: use 2048 px).

**Achado no caminho (corrigido):** a tabela inicial de empilhamento de janelas listava só 14 das 16 janelas.
Sobravam duas cópias do Explorador, e Forma 3D e Revela ficavam de fora. Com o Explorador aberto, a visão de
tarefas (F8) o mostrava em vários cartões, e ele era desenhado mais de uma vez por quadro. Agora a tabela é
conferida na compilação (`static_assert`: cada janela uma vez). Um cenário novo nas 4 resoluções confere
"cada janela em um cartão só"; com a tabela antiga ele falha (conferido por mutação).

### 2.13 Leitor JPEG (todos os apps abrem .jpg)

O sistema só gravava JPEG. Agora `kernel/jpeg_decode.hpp` lê JPEG, e o leitor está ligado a `img::decode`.
Assim **Lume, Imagens, Ajustes (foto de perfil) e o Arquivos** abrem `.jpg` e `.jpeg`.

O que é suportado:
- Huffman baseline e estendido (SOF0/SOF1) e **progressivo** (SOF2, inclusive refinamento por aproximação
  sucessiva);
- 8 bits, cinza ou YCbCr, com qualquer subamostragem (1 a 4); RGB quando o marcador Adobe pede;
- intervalos de reinício (DRI/RSTn) e tabelas de quantização de 8 e 16 bits;
- **orientação Exif** de 1 a 8: a foto de celular "deitada" aparece em pé;
- reamostragem do croma bilinear centrada, equivalente ao "fancy upsampling" do libjpeg.

Não é suportado: codificação aritmética, sem perdas, hierárquico, 12 bits e CMYK. Esses casos são recusados
com mensagem clara.

**Segurança:**
- toda leitura confere o tamanho do buffer;
- dimensões (até 40 MP), fatores de amostragem e tabelas de Huffman (códigos impossíveis) são validados
  **antes** de alocar;
- o preditor de DC é limitado, para um arquivo hostil não estourar inteiro;
- um fluxo corrompido termina com erro, ou com o que deu para ler no caso progressivo.

**Testes:**
- 10 vetores gravados pelo **Pillow** (libjpeg-turbo, implementação independente): 4:2:0, 4:4:4, 4:2:2,
  qualidade 100, cinza, com reinício, tamanho ímpar 33×17, progressivo 4:2:0 e 4:4:4, Exif 6. Todos são
  comparados com a decodificação do próprio Pillow, com PSNR de **51 a 71 dB**, ou seja, praticamente
  idênticos.
- 600+ arquivos truncados ou com bytes trocados, rodando sob ASan/UBSan: nada trava nem lê fora do buffer.
- Cabeçalhos hostis são recusados: 65535×65535 sem alocar, altura zero, tabela de Huffman impossível e
  arquivos mínimos inválidos.
- Na vitrine, o Lume abre uma foto de câmera com orientação 6 e a mostra em pé
  (`v67_lume_jpeg_exif.png`).

O Navegador ainda não mostra imagens de páginas da web: o leitor existe, mas falta ligá-lo ao HTML.

### 2.14 Apps novos: Câmera, Estúdio, Pipo (jogo 2.5D), Tempo de uso e o companheiro Gaspar

Os quatro apps que faltavam foram feitos nesta rodada. Todos estão no dock, no Iniciar e na busca, e cada um
tem testes unitários e na vitrine (pelos eventos reais de mouse e teclado).

**Câmera** (`kernel/camera.hpp`, `ui/apps/app_camera.hpp`). O sistema **não tem driver de câmera real**:
- não há UVC (câmera USB, que depende de um driver xHCI integrado) nem CSI (Raspberry Pi);
- o app diz isso ("Câmeras reais: 0") e começa sem fonte;
- a fonte disponível é uma **câmera virtual**, sempre marcada "SIMULAÇÃO".

A câmera virtual tem:
- três cenas sintéticas: dia com sol, retrato e cidade à noite com estrelas;
- um sensor simulado: exposição é luz × obturador × ISO; o ruído de fótons e de leitura cresce com o ISO; há
  saturação e desfoque pela distância de foco com abertura f/2 fixa;
- uma "lente suja" opcional, para testar o aviso.

Os recursos funcionam sobre esse sensor simulado:
- exposição automática (programa obturador → ISO → obturador);
- balanço de branco automático pelos pixels quase neutros;
- foco automático por contraste, medido no rosto;
- detecção de rostos (tom de pele em YCbCr + componentes conectados) e de cena (noite, retrato, contraluz,
  paisagem);
- aviso de pouca luz e aviso de lente suja (prior do canal escuro de He et al.; névoa real também dispara).

Modos:
- Auto, Manual (ISO, obturador, compensação, balanço de branco, foco, contraste, saturação e nitidez);
- Retrato (desfoque do fundo pelo motor do Lume);
- Noite (8 quadros empilhados), HDR (3 exposições e fusão), Longa exposição (16 quadros) e Astrofotografia
  (16 quadros de 1 s);
- Sequência (5 fotos) e temporizador de 3 ou 10 s.

As fotos são gravadas em JPEG, 800×600, em `/disco/fotos/camera`, e aparecem no Lume.

**Indisponíveis, com o motivo na tela:** abertura (fixa), flash, estabilização (sem giroscópio), zoom óptico,
panorâmica (sem sensor de movimento) e captura por gestos (não implementada).

**Estúdio** (`kernel/audio/studio.hpp`, `ui/apps/app_studio.hpp`). Criação musical com até 6 faixas, piano
roll (clique cria e apaga notas, com duração escolhida e oitava), grade de bateria de 16 passos por compasso
e andamento de 60 a 180 BPM.

Os instrumentos são sintetizados aqui:
- sintetizador subtrativo: osciladores com polyBLEP, filtro de estado variável com ressonância e envelope,
  ADSR;
- **Trautônio**: inspirado no Mixtur-Trautonium (Trautwein/Sala). Tem oscilador dente de serra, subharmônicos
  f/2 a f/5, dois formantes e portamento. Aproxima o princípio do instrumento, não modela o circuito;
- piano aditivo com inarmonicidade de corda;
- baixo;
- bateria: bumbo, caixa, chimbal fechado e aberto, palmas.

Mixer: volume, pan, mudo/solo e envios por faixa. Efeitos: delay pingue-pongue sincronizado, reverb de
Schroeder/Freeverb e limitador no mestre.

O Estúdio toca pelo player do sistema e exporta **WAV** (16 bits, estéreo, 44,1 kHz) para
`/disco/exportados`. Os projetos `.gstudio` são texto. Abre com uma música de demonstração.

**Pipo e o Vale dos Ventos** (`ui/apps/app_platform.hpp`). É um jogo de plataforma **original**: personagem,
fases, arte e nomes próprios, inspirado no gênero sem copiar nenhum jogo. Tem 3 fases.

Física em passo fixo de 120 Hz:
- aceleração e atrito, corrida;
- pulo com altura variável, "tempo de coiote" e pulo antecipado;
- molas, plataformas de mão única e blocos-surpresa;
- besouros, que se pisa para vencer;
- espinhos, sementes (50 dão uma vida), lanternas de salvamento e folha planadora.

O visual é 2.5D: blocos com frente, topo e lateral em projeção oblíqua, e fundo em camadas com paralaxe. O
recorde fica em `/disco/jogos/pipo.txt`.

Para o jogo, o teclado PS/2 passou a informar **tecla solta**, só para as teclas de jogo, e só os apps que
pedem recebem. Isso tem teste próprio. No modo firmware (UEFI) não existe tecla solta, e o jogo estima a tecla
segurada pela repetição automática.

Um teste põe um **robô** (anda e pula diante de parede, buraco, espinho ou besouro) para completar a fase 1.

**Tempo de uso e Gaspar, o ganso** (`ui/companion.hpp`, `ui/apps/app_usage.hpp`).

O tempo de uso conta os segundos do app em foco, por dia, e guarda 7 dias:
- o tempo ocioso (mais de 5 minutos sem entrada) não conta e encerra a sessão;
- há limite diário com aviso e pausa da contagem;
- os dados ficam em `/disco/uso/tempo.txt`;
- o app mostra hoje por app e os últimos 7 dias.

**Gaspar** é um companheiro de área de trabalho no espírito do Desktop Goose, mas com arte, nome e comportamento
próprios. Ele anda por cima das janelas, deixa pegadas, dorme quando ninguém mexe no computador e foge quando
é clicado. Depois de 50 minutos (configurável) de uso contínuo, traz um **bilhete sugerindo uma pausa**.

Controle do usuário:
- vem **desligado**;
- **Shift+F11** o liga e desliga a qualquer momento. A tecla é configurável (F11, F12, F6 ou F7), sempre com
  Shift: são teclas de função livres, para não atrapalhar quem digita maiúsculas;
- pausar, pegadas, bilhetes, seguir o cursor, balões, velocidade e tamanho são todos ajustáveis;
- ele **nunca move nem prende o cursor**, e só recebe cliques feitos em cima dele ou dos bilhetes.

Testes:
- **48 unitários.** O robô completa a fase 1, e a física do pulo, da parede, dos besouros, do bloco e da
  plataforma foi conferida. O Trautônio gera subharmônicos (medidos pelo algoritmo de Goertzel), e o Lá sai em
  440 Hz. Também foram conferidos o limitador, o reverb, o mudo/pan, o WAV e o projeto (ida e volta e arquivos
  inválidos). Na câmera: a exposição automática de dia e de noite, o HDR com menos estouro e menos ruído nas
  sombras, a pilha noturna (ruído menor que a metade), as estrelas, o rosto e a lente suja. No uso: dias, limite
  e arquivo. No ganso: atalho, pegadas, pausa, bilhete, sono e clique.
- **42 na vitrine.** Câmera sem fonte; câmera virtual; rosto com foco de cerca de 1,2 m; foto JPEG legível;
  temporizador; sequência. Notas no piano roll e na bateria; tocar; exportar. Jogo com tecla pressionada e solta
  de verdade, pulo e pausa. Contagem de uso; Shift+F11; bilhete fechado no ×; clique que não vaza; troca do
  atalho para Shift+F12.

Capturas: `v68_camera_sem_camera.png`, `v69_camera_retrato.png`, `v70_camera_noite.png`,
`v71_estudio_bateria.png`, `v72_estudio_trautonio.png`, `v73_pipo_titulo.png`, `v74_pipo_fase1.png`,
`v75_companheiro_bilhete.png`, `v76_tempo_de_uso_companheiro.png`, `v77_tempo_de_uso_hoje.png`.

**Achados no caminho (corrigidos):**
- O arquivo de uso perdia o lugar dos dias, porque os dias vazios eram compactados.
- O balanço de branco "mundo cinza" deixava a pele azulada em fundo verde, e o rosto não era detectado.
- O foco automático não desfocava recortes pequenos (o limite era medido em pixels da imagem inteira) e
  escolhia o infinito.
- O desfoque da lente virtual estava fraco demais para f/2.

**Limites:**
- a câmera só é real quando houver driver;
- o Estúdio renderiza a música antes de tocar (não é em tempo real) e não tem MIDI nem gravação de áudio;
- o jogo não tem som nem editor de fases;
- o ganso não tem som.

### 2.15 Revela: editor de vídeo multifaixa, com H.264/MP4 e áudio

A seção 12 do pedido listava 14 itens. O que cada um virou:

| Pedido | Feito |
|---|---|
| Múltiplas trilhas | 4 faixas: **V1** (principal, edição "magnética"), **V2** (imagem sobre imagem: opacidade, tamanho, posição), **A1** e **A2** (áudio) |
| Edição de áudio | volume por clipe (0–200%), entrada e saída suaves, silenciar clipe ou faixa, áudio embutido dos vídeos com transição cruzada no corte, forma de onda na faixa |
| Cortes, divisão e reorganização | dividir no cursor (S), excluir fechando o buraco na V1, aparar arrastando as bordas, mover arrastando (com ímã no cursor e nas bordas), duplicar, trocar de lugar com o vizinho, mudar de faixa |
| Linha do tempo | régua em segundos, zoom (−, +, ajustar), rolagem, miniaturas dos clipes, marcadores das transições |
| Controles de reprodução | tocar/pausar (espaço, K, L), quadro a quadro (←/→), 1 s (Shift+←/→), início/fim; o áudio da prévia sai pelo player do sistema |
| Transições | dissolver, pelo preto, cortina e deslizar, centradas no corte; usam os quadros além do ponto de corte quando a fonte tem, senão congelam a ponta |
| Ajustes de vídeo | velocidade 0,25×–4× (o áudio acompanha, mudando o tom como fita), cor por clipe (rodas Lift/Gamma/Gain e 6 parâmetros), película |
| Importação de formatos | MP4, MOV e M4V (H.264 + áudio MP3, FLAC ou PCM), GVQ, PNG, JPEG, BMP, QOI, PPM, WAV, MP3, FLAC e Ogg Vorbis |
| H.264 e MP4 | decodificador e codificador H.264 próprios; leitor e gravador MP4 próprios (detalhes abaixo) |
| Exportação em resoluções | MP4 em 360p, 480p, 720p ou 1080p, em 3 qualidades; GVQ sem perdas (até 480p); só o áudio em WAV ou FLAC; LUT `.cube`; quadro PNG |
| Desempenho de renderização | prévia na resolução do visor; quadros de "proxy" ≤ 960×540 em cache; LUT 3D por clipe guardada (6 em cache); efeitos espaciais da película ficam fora da reprodução (entram na exportação); exportação em segundo plano, 1–3 quadros por tique, com progresso e cancelar |
| Gerenciamento de memória | cache LRU de quadros com orçamento em bytes (48 MB) compartilhado por todas as fontes; fotos reduzidas a 1920×1080 ao abrir; áudio decodificado uma vez por fonte (até 8 min); a exportação estima a memória e recusa antes de começar, com aviso |
| Arquitetura de mídia expansível | `kernel/media/source.hpp` (uma interface para vídeo, foto e áudio), `h264.hpp`, `h264_enc.hpp`, `mp4.hpp`, `kernel/audio/flac_enc.hpp`; novo codec = novo caso em `Source::open` |

O Revela também abre direto do Explorador (MP4/MOV/M4V/GVQ e projetos `.revela`), salva o projeto em texto
(`.revela`), tem desfazer/refazer em pilha (Ctrl+Z, Ctrl+Y; o arrasto inteiro vira um passo só) e se ajusta a
janelas baixas: o visor fica com pelo menos ~42% da altura e as páginas viram grades que cabem na altura.

**Decodificador H.264** (`kernel/media/h264.hpp`, perfil Baseline restrito):
- **Entropia e predição:** CAVLC, fatias I e P (várias por quadro), intra 4×4 (9 modos), 16×16 e PCM.
- **Movimento:** partições P de 16×16 a 4×4 e P_Skip; luma em 1/4 de pixel (6 taps), croma em 1/8.
- **Referências:** até 16, com reordenação e marcação por janela deslizante e MMCO.
- **Pós-processamento:** filtro de desbloqueio e recorte.
- **Entrada:** amostras de MP4 ou fluxo Annex B.
- **Verificação:** **9 fluxos do libx264 saem iguais, bit a bit, à decodificação do próprio ffmpeg.**
  - Os vetores cobrem fatias, 4 referências, QP 2 e 51, desbloqueio com deslocamentos e desligado, intra restrito
    com atualização intra e partições 4×4.
  - Mutações de propósito no filtro, no 1/4 de pixel, na predição intra e na de vetor são todas detectadas.
- **Velocidade:** 720p a cerca de 100 qps no hospedeiro (sem SIMD).
- **Robustez:** 300 arquivos corrompidos (bits trocados, bytes aleatórios, truncados) rodam sob ASan/UBSan.

Bugs que o *fuzzing* achou, todos corrigidos:
- um SPS novo no meio do quadro mudava o tamanho da imagem em montagem;
- referência de outro tamanho fazia a compensação escrever fora do buffer;
- um modo intra pedindo vizinho inexistente lia memória não inicializada;
- níveis enormes estouravam inteiros (agora limitados à faixa de 16 bits da norma).

Também apareceu um padrão de código que o GCC compila errado com `-fsanitize=undefined`:
`(c ? v : u)[i] = f()` carrega um registrador só num dos ramos. Foi reescrito.

**Codificador H.264** (`h264_enc.hpp`):
- **Ferramentas:** macroblocos I16×16 (4 modos de luma e 4 de croma), P16×16 com vetor em 1/4 de pixel e P_Skip, CAVLC.
- **Busca de movimento:** candidatos, passos 8/4/2/1 e refinamento em planos de meio pixel.
- **Cor:** BT.601 sinalizado no VUI.
- **Consistência:** a reconstrução usa as mesmas rotinas do decodificador, e a referência de cada quadro P é o
  próprio decodificador do GiraOS lendo o quadro anterior.
- **Verificação:** a cada `./build.sh test`, **o ffmpeg decodifica o MP4 exportado pelo Revela igual, bit a bit,
  aos quadros que o GiraOS decodifica** (216 quadros em 360p). A versão do teste isolado foi conferida também em
  176×144, 96×64, 34×18, 640×360 e 1280×720, com QP 18 a 40.
- **Eficiência** (conteúdo de teste 720p com ruído), comparada ao x264 Baseline:
  - 943 KB a 44,5 dB contra 867 KB a 43,5 dB;
  - 1,34 MB a 47,2 dB contra 1,19 MB a 47,6 dB.
  Em vídeo natural a diferença deve ser maior, porque faltam intra 4×4, subpartições, várias referências e decisão
  por taxa-distorção.
- **Velocidade:** cerca de 40 qps em 720p no hospedeiro.

**MP4** (`mp4.hpp`):
- **Leitor:**
  - tabelas de amostras completas, lista de edição (atraso do MP3) e QuickTime v1/v2;
  - recusa explícita de MP4 fragmentado;
  - avisos claros para HEVC, AV1, VP9, MPEG-4 Parte 2, AAC, Opus, AC-3 e ALAC.
- **Gravador:** "faststart" (o índice vem antes dos dados), H.264 + FLAC.
- **Verificação:** o ffprobe vê "Constrained Baseline, smpte170m, 24/1" e o áudio FLAC com a mesma duração do vídeo.

**FLAC** (`kernel/audio/flac_enc.hpp`):
- **Ferramentas:** preditores fixos de ordem 0 a 4, Rice particionado e o melhor arranjo estéreo (L/R, L/S, R/S ou M/S).
- **Verificação:** sem perdas, conferido pelo nosso decodificador e pelo ffmpeg. O áudio FLAC dentro do MP4
  exportado é idêntico à mistura exportada em WAV (432 000 amostras).

**Testes novos:**
- **13 unitários:**
  - H.264: os 9 fluxos bit a bit, Annex B, perfil High recusado, ida e volta do codificador (PSNR ≥ 36 dB),
    tamanhos inválidos e 300 arquivos corrompidos;
  - MP4: áudio MP3/FLAC/PCM e AAC recusado;
  - FLAC: ida e volta sem perdas;
  - fontes e cache: abertura das fontes, acesso aleatório igual ao sequencial e orçamento do cache.
- **Vitrine:**
  - projeto padrão e dissolver no corte;
  - edição: dividir sem mudar a imagem, excluir com fechamento, desfazer e refazer, aparar, reorganizar;
  - faixas e áudio: V2, troca de faixa de áudio e mistura;
  - projeto salvo e reaberto;
  - exportações: MP4 360p, WAV, LUT e PNG.
- **Conferência externa** (`tests/check_exports.py`): o ffmpeg decodifica o MP4 exportado e compara vídeo e áudio
  com o GiraOS.

Capturas: `v56_revela_edicao.png`, `v57_revela_imagem_sobre_imagem.png`, `v58_revela_cor.png`,
`v59_revela_pelicula_antes_depois.png`, `v59b_revela_exportar.png`.

**No QEMU (imagens UEFI reais):** o comando novo do terminal `abrir <arquivo>` abre qualquer arquivo no app
padrão. Com `abrir /disco/videos/mar_ao_entardecer.mp4`, o Revela abriu o MP4 e decodificou o H.264 nas duas
arquiteturas:
- x86_64 em 1920×1080: `docs/capturas/qemu/x86_64_revela.png`;
- ARM64 em 1024×768, onde a janela se ajusta e esconde o painel de mídia: `docs/capturas/qemu/arm64_revela.png`.
Isso foi um roteiro com captura de tela, conferido a olho; não é um teste automático do `./build.sh qemu`.

**Limites (honestos):**
- **H.264 só no perfil Baseline:** era assim nesta seção; agora Main e High também abrem (seção 2.19). O
  entrelaçado continua recusado.
- **Áudio AAC:** era recusado nesta seção; agora é decodificado (seção 2.17).
- **O codificador é mais simples que o x264** (tamanhos acima) e usa QP constante, sem controle de taxa de bits.
- **Prévia:**
  - o áudio é misturado à frente (até 2 min) e tocado pelo player do sistema;
  - o vídeo segue o relógio;
  - a velocidade da prévia de 1080p no QEMU não foi medida.
- **Ainda faltam** títulos/texto, quadros-chave de animação, importação de LUT e gravação de áudio.
- **A exportação fica na memória** (o sistema de arquivos é em RAM): exportações longas em 1080p são limitadas
  pela memória. A estimativa aparece e é conferida antes de começar.
- **Nada testado em hardware físico.**

### 2.16 Robustez: heap visível ao ASan e *fuzzing* de todos os leitores

**Heap visível ao AddressSanitizer** (`kernel/heap.hpp`, só no simulador):
- o KHeap avisa o ASan de cada bloco entregue e devolvido, então ler memória já liberada ou além do
  tamanho pedido acusa erro na hora, como num `malloc` comum;
- blocos liberados passam por uma quarentena antes de serem reaproveitados (pega uso após liberação tardio);
- marcas por bloco detectam liberação dupla e liberação de ponteiro inválido.

O primeiro achado foi do próprio heap: `kvec::push(v[i])` e `kbuf::append` com dados do próprio buffer
liam a área antiga depois de realocar. Os dois agora copiam antes de crescer.

**Fuzzing determinístico** (`tests/fuzz_tests.hpp`), a cada `./build.sh test`. Cada leitor recebe arquivos
reais mutados (bits e bytes trocados, trechos repetidos ou apagados, truncamento):

| Leitor | Arquivos por execução |
|---|---|
| Imagens: PNG (todos os tipos, Adam7), BMP, PPM, QOI, JPEG baseline/progressivo/reinício, GIF animado (todos os quadros, duas voltas) | 1440 |
| Áudio: WAV 8/16/float, FLAC 16/24, MP3 CBR/VBR, Ogg Vorbis, AAC (estéreo, 5.1, pulsos), M4A — decodificação inteira e busca | 480 |
| Compactados: ZIP, TAR, TAR.GZ, GZIP, RAR 4 e 5 — listar e extrair | 840 |
| Fluxos zlib/DEFLATE | 300 |
| Volumes FAT16/FAT32 com metadados corrompidos — montar e importar | 120 |
| Executáveis ELF, PE e Mach-O — inspecionar | 750 |
| Páginas HTML no Navegador de verdade — interpretar, diagramar e desenhar | 80 |
| MP4/H.264 (seções 2.15 e 2.19; eram 300 antes do Main/High) | 600 |

A semente e o tamanho da rodada mudam com `GIRAOS_FUZZ_SEED` e `GIRAOS_FUZZ_MULT` (até 100×), para rodadas
longas fora do `./build.sh test`.

Bugs que o *fuzzing* achou, todos corrigidos:
- estouros de 32 bits em verificações de limite (ZIP, RAR5, BMP, WAV, FLAC, Vorbis): um tamanho enorme
  "dava a volta" e passava na conferência;
- comportamento indefinido de sinal no FLAC (deslocamento de número negativo);
- laço infinito no WAV com um bloco de tamanho zero;
- leituras além do buffer nos carregadores ELF, PE e Mach-O (tabelas apontando para fora do arquivo);
- o Navegador lia atributos HTML além do fim da etiqueta. A leitura de atributos foi reescrita e agora aceita
  aspas simples, valores sem aspas e espaços em volta do `=`, e não confunde nomes que só terminam igual
  (`data-src` não é `src`).

### 2.17 Áudio AAC-LC: arquivos `.aac`, `.m4a` e o som dos vídeos MP4

`kernel/audio/aac.hpp` é um decodificador AAC-LC próprio (ISO/IEC 14496-3), sem bibliotecas:
- **Sintaxe:** elementos SCE, CPE, LFE, CCE, PCE, FIL e DSE; Huffman em dois níveis para as 11 tabelas
  espectrais e a de fatores de escala; códigos de escape até 8191.
- **Ferramentas:** pulsos, TNS (filtro de forma de ruído), M/S, estéreo por intensidade, substituição
  perceptual de ruído (PNS).
- **Banco de filtros:** janelas seno e KBD, as quatro sequências (longa, início, oito curtas, fim) com
  sobreposição, IMDCT por FFT.
- **Taxas e canais:** 8 a 96 kHz; mono, estéreo, 5.1 e 7.1, misturados para estéreo (centro e surround a −3 dB;
  o LFE fica de fora).
- **Contêineres:**
  - ADTS (`.aac`), com ID3v2 na frente (título, artista, álbum);
  - MP4/M4A/M4B: a faixa vira quadros ADTS para o mesmo decodificador.
  A lista de edição corta o atraso do codificador no início e o enchimento no fim, então a duração sai exata,
  sem silêncio sobrando. Os metadados iTunes (`©nam`, `©ART`, `©alb`) também são lidos.
- **Busca:** exata, pelo índice de quadros (salta ao quadro anterior ao alvo e decodifica só o necessário).

**Onde aparece:** o Player toca `.aac`, `.m4a` e `.m4b`; o Explorador reconhece os tipos pelo conteúdo; o
Revela agora tem o som dos vídeos MP4 com AAC (o caso comum de celulares e câmeras). O M4A também aceita MP3,
FLAC e PCM dentro do MP4.

**Verificação**, sempre contra a decodificação do ffmpeg:
- 9 vetores do codificador AAC do ffmpeg (48, 11,025, 32, 96, 8 e 16 kHz; TNS; intensidade; 5.1) e um vetor
  com pulsos montado bit a bit pelo gerador de testes, porque o codificador do ffmpeg nunca emite pulsos;
- **SNR de 99 a 117 dB em todos, diferença máxima de 1 LSB** (arredondamento), sem atraso, mesmo tamanho;
- contadores internos provam que cada ferramenta foi exercitada (janelas curtas, TNS, PNS, intensidade, M/S,
  pulsos, KBD);
- M4A: igual ao ffmpeg no trecho comum, duração pela lista de edição, metadados e busca (ida e volta);
- o som de um MP4 com AAC chega ao Revela igual ao do ffmpeg.

**Limites (honestos):**
- **HE-AAC (SBR) e HE-AAC v2 (PS):** toca só a camada base AAC-LC, em metade da taxa (som abafado), e avisa.
- **AAC Main, SSR, LTP, AAC-LD/ELD e quadros de 960 amostras:** recusados com o motivo.
- **xHE-AAC (USAC) e AAC dentro de MPEG-TS:** não suportados.
- **Mistura para estéreo:** coeficientes fixos; os coeficientes de matriz opcionais do PCE não são lidos. O 5.1 foi
  conferido contra o ffmpeg; o 7.1 é misturado pela mesma regra, mas não tem vetor de referência.

### 2.18 GIF: imagens estáticas e animadas

`kernel/gif.hpp` lê GIF87a e GIF89a:
- **Decodificação:** LZW de 2 a 12 bits, inclusive CLEAR no meio do fluxo e tabela cheia sem CLEAR
  ("deferred clear"); paletas global e local; entrelaçamento em 4 passadas; transparência.
- **Animação:** composição como nos navegadores:
  - descartes 0/1 (mantém), 2 (limpa o retângulo para transparente) e 3 (volta ao quadro anterior);
  - atraso por quadro (0 ou 1 centésimo viram 100 ms, como no Chrome e no Firefox);
  - contagem de repetições NETSCAPE2.0 (sem a extensão, toca uma vez).
- **Memória:** um quadro por vez sobre uma tela RGBA, então a memória não cresce com o número de quadros.
  Quadros fora da tela ou maiores que o limite de pixels são pulados sem decodificar.

**Onde aparece:**
- **Imagens:** toca o GIF animado com o tempo de cada quadro, mostra "quadro 3/16" e pausa/retoma com P ou
  com o botão. No fim, respeita a contagem de repetições do arquivo.
- **Revela:** um GIF animado vira **clipe de vídeo**, numa linha do tempo de centésimos (a unidade do
  formato), com o quadro certo em cada instante, adiante e de volta. O cache guarda um item por quadro do GIF.
  Um GIF estático entra como foto.
- **Os outros apps** que usam o leitor de imagens abrem `.gif` pelo primeiro quadro: Ajustes (papel de parede),
  Lume e as imagens das páginas locais do Navegador. O Explorador abre o GIF no Imagens.

**Verificação:** 7 arquivos de três gravadores diferentes:
- um codificador próprio do gerador de testes, que controla cada detalhe: descartes 1/2/3, paletas locais de
  2 e 8 cores, entrelaçamento, CLEAR a cada 7 códigos, tabela cheia sem CLEAR, GIF87a, extensões de comentário,
  texto e aplicação que precisam ser puladas;
- o gravador do Pillow (foto entrelaçada, transparência, animação com paletas locais e retângulos parciais);
- o do ffmpeg (paleta otimizada, pixels transparentes onde nada mudou).

**Os 30 quadros saem idênticos, pixel a pixel, à decodificação do Pillow**, com os mesmos atrasos e a mesma
contagem de repetições; a animação volta ao primeiro quadro igual. Também: 53 cortes do arquivo (todos sob
ASan), tela vazia, arquivo só com cabeçalho e quadro maior que a tela; e o *fuzzing* da seção 2.16 percorre
todos os quadros de 270 GIFs corrompidos.

**Limites (honestos):**
- **Revela achata a transparência** sobre preto (igual ao PNG): não há composição por alfa entre faixas.
- **Extensão de texto simples** (quase nunca usada) é pulada, não desenhada.
- **Quadro que passa da tela:** é recortado nos limites da tela. O Pillow aumenta a tela nesse caso, e os
  navegadores não fazem todos igual; não há vetor de teste para isso.

### 2.19 H.264 Main e High: CABAC, quadros B e transformada 8×8

O decodificador `kernel/media/h264.hpp` foi reescrito para ler, além do Baseline, os perfis **Main e
High**: os perfis dos vídeos de celular, câmera e web. Vale para quadros progressivos 4:2:0 de 8 bits.
Antes esses vídeos eram recusados com "CABAC não suportado".

**Ferramentas novas:**
- **CABAC** (seção 9.3 da norma), completo para quadros:
  - motor aritmético e 460 contextos, inicializados por QP e por `cabac_init_idc`;
  - todos os elementos de sintaxe: `mb_type` I/P/B, `sub_mb_type`, `ref_idx`, `mvd` (sufixo UEG3),
    `coded_block_pattern`, `mb_qp_delta`, modos intra, `transform_size_8x8_flag`, `coded_block_flag`, mapas de
    significância e níveis (sufixo UEG0).
  - As tabelas normativas (rangeTabLPS, transIdxLPS, os pares m,n de inicialização e os incrementos dos blocos
    8×8) são extraídas do libavcodec do sistema por `tools/gen_h264_cabac.py`, não digitadas à mão.
  - O gerador refaz a máquina de estados pela regra da norma e confere com a tabela extraída.
  - Ele também identifica cada tabela de inicialização por valores conhecidos da norma. Foi assim que se
    descobriu que, no binário, a tabela das fatias I fica por último, e não primeiro.
- **Quadros B:**
  - todas as partições e subpartições (16×16 até 4×4), com L0, L1 e bipredição;
  - B_Skip e B_Direct com predição direta **espacial** e **temporal** (escala pela distância de POC), com e sem
    `direct_8x8_inference`;
  - o movimento de cada imagem de referência fica guardado para servir de bloco co-localizado.
- **Predição ponderada:**
  - explícita em P e B, inclusive a mesma referência duas vezes com pesos diferentes (o x264 faz isso com
    `weightp=2`);
  - implícita em B, com os pesos pela distância de POC.
- **High:**
  - transformada 8×8, tanto em CAVLC (4 blocos intercalados) quanto em CABAC;
  - predição intra 8×8 com a filtragem das amostras de referência;
  - matrizes de escala no SPS e no PPS, com as regras de recuo A e B;
  - segundo deslocamento de QP de croma.
- **Ordem de exibição:**
  - POC dos tipos 0, 1 e 2, inclusive a MMCO 5;
  - listas L0/L1 por POC, com a troca dos dois primeiros quando as listas saem iguais;
  - reordenação e marcação de longo prazo.
  - O decodificador entrega cada quadro na ordem de decodificação, com `poc()` e `idr()`. Quem exibe reordena: o
    leitor de MP4 usa o pts da tabela ctts.
- **Desbloqueio de quadros B:** o bS compara as imagens e os vetores das duas listas, inclusive em par cruzado.
  Com transformada 8×8, as bordas internas de 4 em 4 são puladas. O Cr usa o QP dele.

**Recusados com mensagem clara, sem travar:**
- entrelaçado (campos ou MBAFF);
- sem perdas (*transform bypass*);
- 4:2:2, 4:4:4 e 4:0:0;
- mais de 8 bits;
- fatias SP/SI, particionamento de dados e FMO.

**Verificação: bit a bit contra o ffmpeg, a cada `./build.sh test`.** São 13 fluxos novos do libx264,
comparados quadro a quadro em ordem de exibição com a decodificação do próprio ffmpeg:

| Fluxo | O que exercita |
|---|---|
| `cabac_ip` | CABAC em I/P, 3 referências, todas as partições |
| `cabac_wp` | ponderada explícita com referências duplicadas (fade do mandelbrot) |
| `cabac_b` | B em pirâmide, direta espacial, ponderada implícita |
| `cabac_b_temporal`, `temporal_piramide` | direta temporal, inclusive co-localizado que é quadro B de referência |
| `main_cavlc_b` | quadros B em CAVLC (Main sem CABAC) |
| `high_completo` | 4 quadros B adaptativos, 4 referências, trellis, `subme=9`, intra 8×8 |
| `high_cavlc` | transformada 8×8 em CAVLC |
| `high_cqm`, `cqm_arquivo` | matrizes JVT (regra A no PPS) e matrizes próprias de arquivo |
| `cabac_fatias` | 3 fatias CABAC por quadro, desbloqueio com deslocamentos |
| `qp_baixo_high` | QP 3 com ruído forte (níveis grandes, sufixo UEG0) |
| `gop_aberto` | GOP aberto: quadros B antes do I usam o GOP anterior |

Também na suíte:
- os 9 fluxos Baseline continuam idênticos;
- Annex B com quadros B, ordenado pelo POC;
- os 4 arquivos que precisam ser recusados.

Fora da suíte, porque os arquivos são grandes: 720p (30 quadros) e 1080p High com quadros B (30 quadros)
também saíram idênticos.

**No Revela** (`kernel/media/source.hpp`):
- **Ordem certa:** o quadro *f* de um MP4 é o *f*-ésimo em ordem de exibição (pts), não a *f*-ésima amostra.
- **Cache:** quadros que precisam ser decodificados antes da vez (as referências dos quadros B) ficam guardados
  em 4:2:0, até 6, e saem quando chega a vez deles. Assim, tocar e exportar continua linear.
- **GOP aberto:** um quadro exibido antes do próprio quadro-chave começa a decodificar do GOP anterior.
- **Teste:** 50 pedidos de quadro (adiante, de trás para frente e salteados) num MP4 High com 4 quadros B saem
  iguais ao ffmpeg.

**Na imagem UEFI real (QEMU, x86_64 em 1920×1080 e ARM64 em 1024×768):**
- `abrir /disco/videos/mar_high.mp4` abre no Revela um MP4 High 640×360 com 2 quadros B seguidos
  (`has_b_frames=2`) e áudio AAC-LC.
- O roteiro avança dois quadros com →. Os quadros 0 (I), 1 e 2 (os dois B) aparecem em ordem: o contador
  mostra 00, 01 e 02.
- Cada captura foi comparada com os três primeiros quadros do ffmpeg, reduzidos ao tamanho do visor. Cada uma casa
  melhor com o próprio quadro: 26,8 a 27,0 dB, contra no máximo 23,9 dB com os vizinhos.
- O valor absoluto é baixo porque a prévia aplica a película padrão do projeto (Cinema 250D com vinheta) e a
  redução do visor é outra. A igualdade bit a bit do decodificador é conferida na suíte, não aqui.
- Capturas: `docs/capturas/qemu/x86_64_revela_high.png` e `arm64_revela_high_quadro_b.png`.
- Foi um roteiro com captura de tela, como o da seção 2.15, e não um teste automático do `./build.sh qemu`.

**Velocidade:** a compensação de movimento foi reescrita.
- **Antes:** testava os limites da imagem em cada toque do filtro de 6 taps.
- **Agora:** lê uma janela com as bordas já repetidas, uma vez por bloco, e calcula os filtros separados, com a
  mesma aritmética da norma.

Números no hospedeiro (Xeon 2,1 GHz, um núcleo, sem SIMD):

| Fluxo | Velocidade |
|---|---|
| 720p Baseline | 99 qps; o decodificador anterior fazia 75 qps no mesmo arquivo |
| 720p High com quadros B | 94 qps |
| 1080p High com quadros B | 45 qps |

O codificador usa a mesma rotina, então a busca de movimento dele também ficou mais rápida.

**Robustez:**
- Na suíte, o *fuzzing* de MP4/H.264 passou de 300 para 600 arquivos. São 10 sementes, inclusive CABAC,
  quadros B, ponderada e matrizes.
- Fora da suíte, 5.100 arquivos com amostras e SPS/PPS corrompidos, busca fora de ordem e amostras truncadas.
- Tudo sob ASan e UBSan, sem erro de memória e com o heap íntegro.

**Bugs achados pelos vetores, corrigidos:**
- **Peso padrão rejeitado.** O peso padrão de uma referência sem peso sinalizado é 2^denominador, que vale 128
  com denominador 7. Ele era rejeitado como fora da faixa; só os pesos sinalizados ficam em −128..127.
- **Matriz errada com `cqm=jvt`.** Um PPS com matriz, mas sem nenhuma lista, sobre um SPS sem matriz cai na
  regra A (as matrizes padrão), não nas listas planas do SPS. É assim que o x264 sinaliza `cqm=jvt`.

**Limites (honestos):**
- **Sem vetor de teste**, porque o x264 não gera:
  - POC tipo 1;
  - ponderada explícita em B (`weighted_bipred_idc` 1);
  - `direct_8x8_inference` = 0;
  - I_PCM em CABAC;
  - longo prazo e MMCO 2 a 6;
  - segundo deslocamento de croma diferente do primeiro;
  - `disable_deblocking_filter_idc` = 2.

  Estão implementados conforme a norma, mas nunca foram comparados com outra implementação.
- **Lacunas em `frame_num`** (quadros perdidos de propósito, `gaps_in_frame_num_value_allowed_flag`): os quadros
  "inexistentes" que a norma manda criar para a janela deslizante não são criados. Um fluxo assim decodifica,
  mas as referências podem sair erradas. Nenhum vetor testa isso.
- **Entrelaçado** (TV, câmeras antigas) continua recusado.
- **A exportação continua em Baseline:** o codificador não ganhou CABAC nem quadros B.
- **Um núcleo, sem SIMD.** 1080p a 45 qps no hospedeiro deve ficar bem abaixo disso num QEMU sem KVM ou num
  Raspberry Pi; não foi medido.
- **Muitos quadros B seguidos:** um vídeo com mais de 6 quadros esperando a vez ainda toca certo, mas volta a
  decodificar desde o quadro-chave quando o cache não basta (mais lento).

### 2.20 ISO para emuladores (Zelicra e afins) e o modo firmware em hardware de emulador

**Pedido:** um arquivo para testar o GiraOS no aplicativo Android *Zelicra PC Emulator* (QEMU por dentro,
x86-64 e ARM64, escolhe BIOS ou UEFI olhando a ISO; versão gratuita com 512 MB, 1 núcleo e sem Internet).

**`tools/make_iso.py` (novo):** gera uma ISO UEFI híbrida, no mesmo layout das ISOs do Ubuntu:
- a imagem FAT (partição EFI) traz `EFI/BOOT/BOOTX64.EFI` ou `BOOTAA64.EFI`, `giraos.cfg` e `giraos_disk/`
  (que vira `/disco`);
- o El Torito tem uma entrada só, UEFI (0xEF), que aponta para essa imagem, anexada no fim da ISO como
  partição 2 de uma GPT. O firmware acha o sistema como CD-ROM (El Torito) ou como disco (GPT);
- não há entrada de BIOS, então quem escolhe olhando a ISO só encontra a opção UEFI;
- depois de gerar, confere a ISO: uma partição EFI na GPT, só entradas UEFI no catálogo, o setor do catálogo
  igual ao da GPT e cada arquivo da FAT, lido de volta, igual ao original.
```
python3 tools/make_iso.py --arch x86_64 --out giraos-x86_64.iso --disk PASTA --cfg "resolucao=1280x720;teclado=us"
```

**`tools/qemu_run.py`:** ganhou `--iso`, `--cd-bus ide|scsi|usb`, `--hd` (imagem como disco, em modo
*snapshot*), `--hd-bus`, `--dispositivos` (troca vídeo e entrada, para imitar outros emuladores), `--smp`,
`--cpu`, `--machine`, e toque/apontador absoluto pelo QMP nos roteiros (`toque fx fy`, `aponta fx fy`).

**Matriz de configurações de emulador.** A ISO foi iniciada no QEMU com 512 MB e 1 núcleo (o limite da versão
gratuita do Zelicra) em configurações que um emulador Android costuma usar: vídeo `std`, `virtio-vga`,
`virtio-gpu-pci` e `ramfb`; entrada PS/2, USB (`usb-kbd`, `usb-tablet`, `usb-mouse`) e virtio; CD em IDE, SCSI e
USB, e a ISO como disco. O roteiro desbloqueia a tela, toca em dois pontos, toca no ícone de Arquivos e digita
no terminal; um script compara as capturas.

A primeira rodada achou **três falhas reais**:

1. **Tablet/toque USB ignorado no modo nativo (x86).** Com PS/2 presente, o GiraOS escolhia o modo nativo;
   o QEMU entrega o toque ao `usb-tablet`, e o GiraOS nativo não tem driver USB. Correção: a escolha
   automática vai para o modo firmware quando há dispositivo USB HID (teclado, mouse, tablet) e nenhum
   virtio-input (motivo 9 em `boot_mode_reason_str`).
2. **Tablet USB parado também no modo firmware.** O descritor de relatório HID era pedido com 1024 bytes.
   O UsbBus do EDK2 devolve `EFI_DEVICE_ERROR` quando o dispositivo manda menos bytes que o pedido. Por
   isso **nenhum** HID genérico (tablet, tela de toque, controle de jogo) funcionava em firmware EDK2,
   e não só no Zelicra. Correção: todo pedido usa o tamanho exato (9 bytes da configuração → `wTotalLength` →
   tamanho do descritor de relatório no descritor HID da interface). A serial agora registra o que foi
   achado em cada interface HID (`[GiraOS] HID USB: s1p1:fw-tecl s0p0:tablet`).
3. **Tela preta com `virtio-gpu-pci`.** O GOP do virtio-gpu só oferece Blt (sem framebuffer linear). O boot
   agora aceita esse modo, força o modo firmware (o Blt exige os Boot Services, vale até sobre
   `modo=nativo`) e o compositor apresenta por `GOP.Blt`: as linhas alteradas viram faixas (união em x, até
   8 linhas iguais de vão, no máximo 128 linhas por faixa), porque cada Blt do virtio-gpu custa dois
   comandos ao host. Teste novo no simulador (`compositor_blt`): tela igual ao backbuffer, só os retângulos
   alterados copiados e quadro idêntico sem chamada nenhuma.

**Rede no modo firmware (SNP), novo.** Quando o toque só funciona pelo firmware, a rede também precisa
funcionar nele (o Zelicra pago tem Internet). `arch/efi_snp.hpp` usa a placa do próprio UEFI pelo
`EFI_SIMPLE_NETWORK_PROTOCOL`:
- abre o SNP de forma exclusiva, o que desliga a pilha de rede do firmware (MNP), que senão consumiria os
  quadros recebidos;
- os buffers de envio só voltam a ser usados quando o firmware os devolve (`GetStatus`), como manda a norma;
- quadro maior que o buffer é descartado sem estourar nada.

Isso também deve dar rede a PCs reais cujo firmware tem driver de rede (UNDI), coisa que o modo nativo não
tem; **não testado em hardware**. `./build.sh qemu` agora roda a bateria de rede duas vezes por arquitetura:
modo nativo (virtio-net próprio) e modo firmware (`modo=firmware`, SNP). **Resultado: 7/7 nas quatro rodadas**,
inclusive `https://example.com/` da Internet real pelo SNP. (Esse resultado escondia uma queda do QEMU no ARM64; com o
teste corrigido, são 10/10 no modo nativo e 11/11 no firmware: seção 2.21.)

**Layout do teclado: `teclado=us|abnt2` no `giraos.cfg` (novo).** No modo firmware o UEFI entrega
caracteres do layout US; o GiraOS os converte em posições de tecla e aplica o layout escolhido (padrão ABNT2),
o que acerta um teclado ABNT2 físico. Mas um emulador Android que converte o teclado virtual em teclas US
faria `https://` virar `httpsÇ;;`. A chave nova define o layout inicial quando nada foi salvo na NVRAM. As
ISOs para o Zelicra saem com `teclado=us`; a troca continua em Ajustes ou com `teclado abnt2` no terminal.

**Também corrigido:**
- `/sistema/boot.log` dizia "UEFI ExitBootServices" mesmo no modo firmware; e `/dev/framebuffer0`
  sempre dizia "framebuffer linear". Agora os dois dizem o que aconteceu;
- os textos visíveis diziam "GiraOS Elite 1.0". Agora vêm de `include/versao.hpp` (`GIRAOS_NOME`); o
  `build.sh` lê a versão de lá;
- o texto de *Ajustes → Rede* agora cita o SNP no modo firmware.

**Resultado com as ISOs finais** (`GiraOS_v1.2_x86_64.iso` e `GiraOS_v1.2_arm64.iso`, com `teclado=us`), 512 MB e
1 núcleo, QEMU 8.2 com OVMF/AAVMF. "Toque" quer dizer que o ponteiro foi para os dois pontos tocados, que o
toque no ícone abriu Arquivos e que o texto digitado apareceu no terminal (capturas comparadas por script e olhadas).

| # | Máquina | Vídeo | Entrada / extra | Modo escolhido | Resultado |
|---|---|---|---|---|---|
| x1 | x86_64 q35 | `std` | PS/2 (padrão do QEMU) | nativo | mouse relativo 1:1 e teclado OK |
| x2 | x86_64 q35 | `std` | `usb-tablet` | firmware | toque OK |
| x3 | x86_64 q35 | `std` | `usb-kbd` + `usb-tablet` | firmware | toque OK |
| x4 | x86_64 q35 | `virtio-vga` | `usb-tablet` | firmware | toque OK |
| x5 | x86_64 q35 | `virtio-gpu-pci` (só Blt) | `usb-tablet` | firmware, GOP.Blt | toque OK (antes: tela preta) |
| x6 | x86_64 q35 | `std` | `usb-mouse` | firmware | mouse relativo 1:1 e teclado OK |
| x7 | x86_64 `pc` (i440FX), CPU `qemu64` | `std` | `usb-tablet` | firmware | toque OK |
| x8 | x86_64 q35 | `std` | `usb-tablet` + `virtio-net` | firmware, rede SNP | toque; DHCP, ping, DNS e `https://example.com/` real OK |
| a1 | ARM64 virt, `cortex-a72` | `ramfb` (800×600) | `usb-kbd` + `usb-tablet` | firmware | toque OK (antes: ponteiro parado) |
| a2 | ARM64 virt, `cortex-a72` | `virtio-gpu-pci` (só Blt) | `usb-kbd` + `usb-tablet` | firmware, GOP.Blt | toque OK (antes: tela preta) |
| a3 | ARM64 virt, `cortex-a72` | `ramfb` | `virtio-keyboard` + `virtio-tablet` | nativo | toque OK |
| a4 | ARM64 virt, `cortex-a72` | `ramfb` | USB, **CD no barramento USB** | firmware | toque OK |
| a5 | ARM64 virt, `cortex-a72` | `ramfb` | USB, **ISO como disco** (virtio-blk) | firmware | toque OK |
| a6 | ARM64 virt, `cortex-a72` | `ramfb` | USB + `virtio-net` | firmware, rede SNP | toque; DHCP, ping, DNS e `https://example.com/` real OK |

Antes das correções, só x1 e a3 funcionavam por inteiro.

**Observações:**
- Com um `mouse_move` grande de uma vez (300 ou −2000), o mouse PS/2 parecia andar menos que o pedido. A causa
  é a fila PS/2 do QEMU, que tem 16 bytes: o resto do movimento fica acumulado no QEMU. Em passos pequenos,
  como faz um mouse de verdade, o movimento é exato (x1). Não é defeito do GiraOS;
- no ARM64 com `cortex-a72`, a CPU não tem RNDR e a máquina não tem virtio-rng, então nem a CPU nem o firmware
  dão entropia. O GiraOS informa "Aleatoriedade: fraca" (o TLS funciona, mas as chaves dependem só do *jitter*
  e dos eventos). Com CPU `max`, ou em x86_64 (RDRAND), fica "forte";
- **nada disso foi feito no aplicativo Zelicra.** Não se sabe quais dispositivos ele liga; a matriz cobre os
  mais comuns.

### 2.21 O teste de rede escondia uma queda do QEMU (corrigido no teste; o sistema não mudou)

Ao fechar este pacote, a conferência das capturas mostrou que faltava `arm64_navegador_internet.png` na rodada ARM64 do modo firmware. O registro dizia `processo terminou cedo, rc= -11`: o **processo do QEMU** morreu com SIGSEGV logo depois de `navegador https://example.com/`. As 7 verificações já tinham passado antes disso, e o teste não olhava o código de saída do `qemu_run.py`. Por isso a rodada tinha saído como "7 de 7".

**Diagnóstico:**
1. **Reprodução:** a queda se repetiu nas duas vezes, sempre no mesmo ponto. Só acontece no ARM64 em modo firmware; não acontece no x86_64 em modo firmware nem nos dois modos nativos.
2. **Hipótese testada e descartada: a pilha.** No modo firmware, o kernel roda na pilha do UEFI. No EDK2, a pilha da fase DXE é alocada com 128 KiB (`STACK_SIZE 0x20000` em `MdeModulePkg/Core/DxeIplPeim/DxeIpl.h`). O experimento foi um build em que o kernel ganhou pilha própria de 1 MiB, pintada com um padrão, e o comando `mem` mostrava o pico de uso. O resultado:
   - a queda continuou igual;
   - o pico medido depois do Navegador foi **25 KiB**.

   O experimento foi desfeito.
3. **O QEMU sob o gdb** mostrou que a queda é dentro do próprio QEMU:
   - a pilha de chamadas era `malloc` ← `thread_pool_submit_aio` ← `bdrv_co_preadv_part`;
   - uma mesma função da camada de blocos aparecia em recursão;
   - o `rsp` estava exatamente no início de uma página, a página de guarda da pilha de uma corrotina do QEMU.
4. **A causa:** o disco do teste era o **vvfat** do QEMU (`-drive file=fat:rw:pasta`), que finge um disco FAT a partir de uma pasta do hospedeiro. No modo firmware, o Navegador grava o histórico em `/disco/navegador/historico.txt`, e o GiraOS o grava no volume de boot pelo driver FAT do próprio UEFI. A leitura seguinte desse volume derruba o vvfat do QEMU 8.2. A documentação do QEMU apresenta esse modo de gravação como "disponível para testes (estágio beta)".
5. **Contraprova:** mesmo roteiro e mesmo binário, mas num disco FAT de verdade (a ISO híbrida usada como disco virtio). Não houve queda: o Navegador abriu a página e o sistema continuou respondendo.

**Correção (só no ambiente de teste):**
- **ESP em imagem FAT de verdade:** `tools/qemu_run.py` monta o ESP com mtools, pelo mesmo código do `make_iso.py` e com 32 MiB livres, em vez de usar o vvfat. Sem mtools, volta ao vvfat e avisa.
- **Conferência ao final:** o `qemu_run.py` confere a imagem com `fsck.fat -n` e lista o que o GiraOS gravou nela.
- **`tests/qemu_net_test.py` mais exigente.** Agora:
  - o QEMU tem de chegar vivo ao fim do roteiro;
  - depois do Navegador, F4 devolve o foco ao Terminal e `mem` tem de responder (a serial digita na janela em foco);
  - a FAT tem de estar íntegra;
  - no modo firmware, o histórico do Navegador tem de estar gravado no volume de boot.

  São **10 verificações no modo nativo e 11 no modo firmware**.

**Resultado:** nas quatro rodadas do `./build.sh qemu`, **todas as verificações passaram**: 10 de 10 no modo nativo e 11 de 11 no modo firmware, nas duas arquiteturas. O ARM64 em modo firmware, que caía, agora abre o Navegador em `https://example.com/` e continua respondendo. O `fsck.fat` não acha erro na FAT, e o histórico do Navegador (47 bytes) ficou gravado no volume de boot.

**O sistema não mudou.** Os dois `.EFI` recompilados depois da correção são iguais aos deste pacote byte a byte, exceto o `TimeDateStamp` do cabeçalho PE. As ISOs entregues continuam valendo. A matriz de emuladores (2.20) não usou vvfat: deu boot pela ISO, como CD ou como disco. Por isso não foi afetada. O `./build.sh test` (simulador, 649 testes) não foi repetido depois de `acc0ebe`, porque a correção não muda nada do que ele compila ou executa: `tools/qemu_run.py` e `tests/qemu_net_test.py` só rodam no `./build.sh qemu`, e a mudança no `tools/make_iso.py` é um parâmetro novo, desligado por padrão.

**Observações:**
- a queda é um defeito do QEMU (vvfat): um convidado não deveria conseguir derrubar o emulador;
- o que o GiraOS grava numa FAT de verdade ficou íntegro segundo o `fsck.fat`;
- a gravação no volume de boot só foi conferida no QEMU, com os drivers FAT do OVMF e do AAVMF;
- quando a ISO é usada como CD, o volume é só de leitura. Não foi conferido o que acontece com a gravação do histórico nesse caso. Pelo código, a gravação falha e o histórico só vale até desligar.

## 3. O que NÃO foi feito

O pedido cobre 24 frentes; esta rodada entregou a base funcionando, os três bugs,
a imagem SD e a correção do FAT. **Todo o resto abaixo continua como na v1.1:**

- **Rede:** base, TCP, HTTP e HTTPS/TLS 1.3 prontos (seções 2.5 a 2.7), nos dois modos (virtio-net próprio no
  nativo, SNP do firmware no modo firmware, 2.20). Faltam Wi-Fi, IPv6 e drivers nativos de outras placas.
- **Navegador:** HTTPS, busca, abas, favoritos, histórico e cadeado prontos; imagens de páginas da web ainda não aparecem.
- **Kernel:** sem multitarefa preemptiva, MMU/ring 3, SMP, IPC. ARMv7 e RISC-V não iniciados.
  xHCI e NVMe não integrados.
- **IDE e Música:** ambas no visual do sistema (seção 2.9).
- **Apps novos:** todos criados (Lume 2.12, leitor JPEG 2.13, Câmera, Estúdio, Pipo, Tempo de uso e o
  companheiro 2.14). A câmera depende de um driver real (UVC/CSI) que ainda não existe.
- **Revela:** editor multifaixa com H.264/MP4 pronto (2.15), com o som AAC dos vídeos (2.17) e GIF animado
  como clipe (2.18) e H.264 Main/High, com CABAC, quadros B e 8×8 (2.19). Faltam títulos, animação por
  quadros-chave e vídeo entrelaçado.
- **Ajustes:** foto de perfil pronta (2.11); um usuário só. **Forma 3D:** só primitivas.
- **Detecção de hardware / adaptação por tipo de dispositivo / rotação:** a escolha do modo agora considera
  USB HID e vídeo só por Blt (2.20); rotação e adaptação por tipo de dispositivo não foram feitas.
- **USB no modo nativo:** não há driver xHCI próprio. Por isso, com teclado/toque USB e sem virtio-input, o
  GiraOS fica no modo firmware (2.20), inclusive em PCs reais com teclado USB (antes iam para o nativo pelo
  8042 emulado). `modo=nativo` no `giraos.cfg` força o anterior.
- **Zelicra:** a ISO foi testada só no QEMU deste ambiente, imitando configurações de emuladores Android (2.20);
  o aplicativo em si não foi usado.
- **Otimização (AVX2 etc.):** não feita. **Segurança:** todos os leitores de arquivo passam por *fuzzing* a cada
  execução dos testes (2.16), mas não houve auditoria externa nem *fuzzing* guiado por cobertura (libFuzzer/AFL).
- **Vídeos de demonstração:** não gravados.

Ordem sugerida para as próximas rodadas: (1) imagens nas páginas do Navegador; (2) kernel (preemptivo, MMU,
SMP) e drivers (xHCI → câmera UVC); (3) SIMD na compensação de movimento e no desbloqueio, para 1080p em
máquinas fracas.

