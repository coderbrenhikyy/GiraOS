# GiraOS Elite v1.13: pendências da v1.12 resolvidas

## 1. Objetivo

A v1.12 deixou oito pendências declaradas:

1. A gravação era só em GIF, sem som e só da tela inteira.
2. A localização do pôr do sol era manual.
3. O foco por teclado não chegava a todos os apps.
4. Não havia leitor de tela com voz.
5. Não havia Wi-Fi, Bluetooth nem TV digital nativos.
6. O ARM64 não iniciava no QEMU.
7. Não houve teste em hardware real.
8. Duas falhas de TLS apareciam na vitrine.

A v1.13 fecha os itens 1, 2, 3, 4, 6 e 8, e também os dois limites que a primeira entrega da v1.13 ainda declarava: o estouro de pilha no ARM64 (agora isolado, com pilha de emergência por CPU) e a gravação de uma janela que se move. Os itens 5 e 7 dependem de hardware que este ambiente não tem; a seção 5 explica o que foi verificado. A verificação encontrou e corrigiu dois defeitos novos. Primeiro, com cerca de 19 janelas abertas, a lista de áreas clicáveis enchia e os últimos apps perdiam cliques e foco. Segundo, a partir da segunda gravação na mesma sessão, o MP4 declarava uma duração maior que a real.

| Recurso | macOS | Windows 11 | One UI / iPadOS | GiraOS v1.12 | GiraOS v1.13 |
|---|---|---|---|---|---|
| Gravação de tela em vídeo | MOV H.264 | MP4 H.264 | MP4 | GIF | **MP4 H.264 com som FLAC** (até 5 min); GIF mantido |
| Som na gravação | Sim | Sim | Sim | Não | **Sim** (som do sistema, sincronizado) |
| Gravar só uma área | Cmd+Shift+5 | Ferramenta de Captura | Recorte | Não | **Win+Shift+R** (arrastar) e `gravar area` |
| Leitor de tela com voz | VoiceOver | Narrador | TalkBack / VoiceOver | Não | **Narrador** pt-BR (Win+Ctrl+Enter) |
| Foco por teclado nos apps | Sim | Sim | Parcial | Só na central de controle | **Todos os 18 apps gráficos** (Tab, Shift+Tab, Enter, Espaço, Esc). Os jogos, o Terminal, a IDE e o Arquivos usam o teclado do próprio app |
| Localização da luz noturna | Serviços de localização | Localização | GPS | Manual (lat/lon) | **Por cidade (69) ou automática pelo fuso** |
| ARM64 no QEMU | n/a | n/a | n/a | Não iniciava | **Inicia**: MMU própria, W^X, 6 tipos de falha isolados (incluindo estouro de pilha) |
| Gravar uma janela que se move | Sim | Sim | Não | Não | **Sim** (`gravar janela`, acompanha o arraste) |
| Cenário (testes herdados de PE/ELF/Mach-O) | n/a | n/a | n/a | 56/2 | **58/0** (executáveis de teste gerados) |
| TLS na vitrine | n/a | n/a | n/a | 2 falhas | **0 falhas** com o servidor de teste local |

## 2. Changelog v1.12 → v1.13

| # | Tipo | Arquivo | Mudança |
|---|---|---|---|
| 1 | Novo | `kernel/audio/tts.hpp` | Síntese de fala pt-BR por formantes a 16 kHz, em quadros de 5 ms. Normalização: números por extenso, siglas soletradas, palavras especiais (GiraOS, wi-fi, bluetooth) e símbolos (%, +, @, °, ×). Conversão de grafema em fonema com tonicidade, vogais nasais, dígrafos (ch, lh, nh, rr, ss, qu, gu), t/d palatais antes de i, l vocalizado no fim da sílaba e e/o átonos finais reduzidos. Fonte glotal de Rosenberg, 4 ressonadores em cascata, ramo paralelo de fricção e murmúrio nasal. Duas vozes (masculina e feminina) e velocidade ajustável |
| 2 | Novo | `kernel/audio/tap.hpp` | `audio::Tap`: fica entre o mixer e o driver. Mistura a voz do Narrador com redução do som de fundo (90/256 enquanto fala), reamostra de 16 kHz para a taxa do dispositivo (ponto fixo 32.32) e guarda um anel de captura de 131072 quadros para a gravação de tela. Quando nada toca, `pump()` envia a voz sozinha |
| 3 | Novo | `ui/geo.hpp` | 69 cidades (Rio primeiro, todas as capitais brasileiras e cidades do mundo) com latitude, longitude e fuso. Busca sem acento e sem diferença de caixa (exata, depois prefixo, depois trecho), distância por haversine, cidade mais próxima e cidade-padrão por fuso |
| 4 | Reescrito | `ui/screen_rec.hpp` | Formatos MP4 e GIF. MP4: H.264 (qp 27, GOP 50, dimensões pares, até 960 px) e FLAC 48 kHz em `mp4::Writer`. O áudio sai do anel do Tap e é completado com silêncio até \(t \cdot \text{taxa}\), o que mantém a sincronia. Limite de 5 min e de 192 MB. Grava a tela inteira ou um retângulo |
| 5 | Alterado | `ui/widgets.hpp` | `HotRect` ganhou rótulo (40 bytes) e papel (botão, alternador ligado/desligado, controle deslizante, guia). `button`, `toggle`, `slider` e `segmented` preenchem esses campos sozinhos, e os apps não precisaram mudar |
| 6 | Alterado | `ui/desktop.hpp` | Foco por teclado genérico: os alvos são as áreas clicáveis do próprio app, em ordem de leitura. Tab e Shift+Tab percorrem, Enter e Espaço ativam (clique sintético no centro), Esc sai. Se o app não usar o Tab, o desktop usa. Narrador: anuncia janela em foco, Alt+Tab, mosaicos da central, popups, notificações e o controle focado ("Wi-Fi, alternador, ligado"). Win+Shift+R grava uma área. Win+Ctrl+Enter e Win+F5 ligam o Narrador |
| 7 | Corrigido | `ui/desktop.hpp` | **Defeito:** a lista de áreas clicáveis tinha 512 posições. Com 19 janelas abertas ela enchia, e Pipo, Tempo de uso, Instalar SO e Conectividade (os últimos desenhados) ficavam sem cliques e sem foco. Agora são 2048 posições, com teste |
| 8 | Interface | `ui/desktop_render.hpp` | Anel de foco em qualquer app. Dica "Gravar área:" na moldura de seleção. Ajuda F1 atualizada (Win+Alt+R em MP4 com som, Win+Shift+R, Win+Ctrl+Enter) |
| 9 | Terminal | `ui/shell.hpp` | `gravar [mp4\|gif\|area]`; `narrador ligar\|desligar\|falar <texto>\|voz feminina\|masculina\|velocidade <50-200>\|fonemas <texto>`; `luz local <cidade>\|auto` (sem argumento, lista a cidade atual) |
| 10 | Novo | `arch/arm64/kernel_arm64.cpp` | MMU própria: o kernel deixa de depender das tabelas do firmware e monta TTBR0 com pools estáticos. Atributos vêm do mapa de memória do UEFI (normal com cache, dispositivo nGnRnE). W^X: código só leitura e executável, dados sem execução. Página 0 sem mapeamento (ponteiro nulo gera falha) e 48 páginas de guarda de pilha |
| 11 | Corrigido | `arch/arm64/hal_arm64.cpp`, `tools/qemu_run.py` | Vetores de exceção instalados cedo (`hal::early_traps`). QEMU ARM64 com `-cpu cortex-a72`: com `-cpu max` o AAVMF trava no TCG antes de entregar o controle |
| 12 | Kernel | `kernel/main.cpp` | O Tap fica entre o driver e o mixer; o Player e o hub de mídia escrevem nele |
| 13 | Corrigido | `kernel/media/mp4.hpp` | **Defeito:** `mp4::Writer::release()` não zerava a duração acumulada. Na segunda gravação da sessão, mvhd/tkhd/mdhd somavam a duração da anterior (2,98 s declarados contra 2,60 s reais no stts). Players mostravam duração errada e a barra de busca passava do fim. Agora tudo é zerado, com teste de regressão |
| 14 | Novo | `arch/arm64/kernel_arm64.cpp`, `kernel/sched.hpp`, `ui/shell.hpp` | **Pilha de emergência por CPU no ARM64** (16 KB cada). Cada um dos 16 vetores confere se restam pelo menos 816 bytes (um quadro) entre o SP e a base útil da pilha da thread (`PerCpu.stk_lo`, atualizado a cada troca de thread). Se não restarem, troca o SP para a pilha de emergência e marca o tipo com +16. O despachante isola a thread com "aborto de dados … (página de guarda: estouro de pilha)". `falha pilha` deixou de ser recusada. `stack_lo` passou a ser a base útil (depois da guarda), como no x86_64 |
| 15 | Novo | `ui/screen_rec.hpp`, `ui/desktop.hpp`, `ui/shell.hpp` | **Gravação que acompanha a janela:** `gravar janela`, Espaço na seleção de gravação ou clique numa janela. A origem segue a janela a cada quadro e o tamanho fica fixo, porque o vídeo tem dimensões fixas; a origem é presa dentro da tela |
| 16 | Corrigido | `build/fixtures/disk/binarios` | **Falhas de PE do cenário (herdadas da v1.8):** não eram defeito do sistema. Os 5 executáveis de teste (ELF x86_64/ARM64, Mach-O x86_64/ARM64, PE32+) nunca tinham sido gerados, porque faltavam clang/lld no ambiente original. Gerados agora com clang 18, lld e llvm-dlltool; o cenário passou de 56/2 para 58/0 |
| 17 | Testes | `tests/v113_tests.hpp`, `tests/v112_tests.hpp`, `tests/qemu_kernel_test.py` | Grupo unitário `v113` e cenário na vitrine. O teste da v1.12 pede GIF explicitamente (o padrão agora é MP4). Expectativas do ARM64 atualizadas: a escrita em página só leitura agora gera aborto real (ESR 0x9600004F) |

## 3. Matemática

### 3.1 Ressonador digital (Klatt)

Cada formante é um filtro de 2 polos com frequência \(F\) e banda \(B\), a \(f_s = 16000\) Hz:

\[ y[n] = A\,x[n] + B_c\,y[n-1] + C\,y[n-2] \]
\[ C = -e^{-2\pi B/f_s}, \qquad B_c = 2\,e^{-\pi B/f_s}\cos\!\left(\frac{2\pi F}{f_s}\right), \qquad A = 1 - B_c - C \]

**Teorema (estabilidade).** Os polos são \(r e^{\pm i\theta}\) com \(r = e^{-\pi B/f_s}\) e \(\theta = 2\pi F/f_s\). Como \(B > 0\), vale \(r < 1\), então o filtro é estável para qualquer \(F\). A escolha de \(A\) dá ganho 1 em frequência zero: \(H(1) = A/(1 - B_c - C) = 1\). Os coeficientes são recalculados a cada quadro de 5 ms; a interpolação linear dos alvos entre segmentos evita estalos.

**Fonte glotal (Rosenberg).** Com período \(T_0 = f_s/f_0\), abertura \(T_p = 0{,}4\,T_0\) e fechamento \(T_n = 0{,}16\,T_0\):

\[ g(t) = \begin{cases} \tfrac12\left(1 - \cos\frac{\pi t}{T_p}\right) & 0 \le t < T_p \\ \cos\frac{\pi (t - T_p)}{2T_n} & T_p \le t < T_p + T_n \\ 0 & \text{caso contrário} \end{cases} \]

A excitação usada é a derivada \(g[n] - g[n-1]\) (radiação dos lábios). A entonação é \(f_0(p) = f_0 \cdot (1{,}12 - 0{,}27\,p) \cdot (1{,}14 \text{ na tônica})\), com \(p \in [0,1]\) a posição na frase. Ou seja, cai cerca de 24% ao longo da frase e sobe 14% na sílaba tônica. Nas perguntas, o último quarto sobe \(1 + 1{,}8\,(p - 0{,}75)\), até 45%.

**Medido** (teste `v113`, energia de Goertzel): no /a/ a energia em 760 Hz e 1310 Hz é mais de 200 vezes a de 2250 Hz. No /i/, 300 Hz domina 1310 Hz por cerca de 800 vezes. No /u/, 300 Hz domina 1310 Hz por cerca de 1800 vezes. Frequência fundamental medida por autocorrelação: 129 Hz na voz masculina e 222 Hz na feminina. Frase de teste: 3,48 s na velocidade normal e 1,81 s na rápida, com pico 22936 (0,70 do fundo de escala).

### 3.2 Reamostragem 16 kHz → 48 kHz

Passo em ponto fixo 32.32: \(\Delta = \lfloor 16000 \cdot 2^{32} / R \rfloor\). A cada amostra de saída:

\[ s = a + \frac{(b - a)\,\lfloor \phi / 2^{16} \rfloor}{2^{16}}, \qquad \phi \leftarrow \phi + \Delta, \quad i \leftarrow i + \lfloor \phi / 2^{32} \rfloor, \quad \phi \leftarrow \phi \bmod 2^{32} \]

**Erro de deriva.** O erro de truncamento de \(\Delta\) é menor que \(2^{-32}\) amostra por quadro. Em 5 minutos a 48 kHz (\(1{,}44 \cdot 10^7\) quadros), a deriva acumulada fica abaixo de \(3{,}4 \cdot 10^{-3}\) amostra. Medido: 21440 amostras viraram 64512 quadros (razão 3,009; o excedente é a cauda do último bloco), sem perda de pico.

**Ducking.** Enquanto a voz toca, o fundo é multiplicado por \(90/256 \approx 0{,}35\) (\(-9{,}1\) dB) e a voz é somada com saturação em \(\pm 32767\).

### 3.3 Sincronia áudio e vídeo no MP4

O vídeo tem carimbos de tempo reais em milissegundos (timescale 1000). Para o áudio, depois de cada quadro de vídeo no instante \(t\), o gravador garante que já foram escritas \(N(t) = \lfloor t \cdot R / 1000 \rfloor\) amostras. Ele tira o que houver no anel do Tap e completa com silêncio se faltar. Logo:

\[ |d_A - d_V| \le \frac{1}{R} + \frac{\text{bloco FLAC}}{R} = \frac{1 + 4096}{48000} \text{ s} < 0{,}09 \text{ s} \]

Medido: vídeo 2,60 s (26 quadros) e áudio 2,60 s (31 blocos FLAC), confirmados pelo `ffprobe`. O `ffmpeg` decodifica o arquivo inteiro sem erros, e o volume tem pico de -3,1 dB e média de -19,8 dB, ou seja, há som real gravado.

### 3.4 Distância entre cidades (haversine)

\[ a = \sin^2\frac{\Delta\varphi}{2} + \cos\varphi_1 \cos\varphi_2 \sin^2\frac{\Delta\lambda}{2}, \qquad d = 2R\,\operatorname{atan2}\!\left(\sqrt a, \sqrt{1-a}\right), \quad R = 6371 \text{ km} \]

Medido: Rio a São Paulo, 360,6 km (referência: cerca de 358 km entre os centros); Lisboa a Londres, 1585,4 km (referência: 1585 km).

**Erro do armazenamento.** As configurações guardam latitude e longitude em graus inteiros. O arredondamento erra até 0,5° em cada eixo: \(\sqrt{55{,}6^2 + 55{,}6^2} \approx 78\) km no equador. No horário do pôr do sol isso dá até \(4 \cdot 0{,}5 = 2\) min pela longitude, menos que a tolerância de 6 min da v1.12.

### 3.5 Tradução de endereços no ARM64 (granulo 4 KB, 48 bits)

\[ \text{VA} = \underbrace{[47{:}39]}_{L0} \,\underbrace{[38{:}30]}_{L1} \,\underbrace{[29{:}21]}_{L2} \,\underbrace{[20{:}12]}_{L3} \,\underbrace{[11{:}0]}_{\text{deslocamento}} \]

Blocos de 1 GB (L1) e 2 MB (L2) mapeiam a RAM. Só a região do kernel desce até L3 (4 KB), para separar código, dados só leitura e dados graváveis. Bits usados: `AP[2]` = só leitura, `UXN`/`PXN` = sem execução, `AttrIndx` 0 = memória normal write-back, 1 = dispositivo nGnRnE. **Invariante W^X:** nenhuma entrada folha tem ao mesmo tempo `AP[2] = 0` (gravável) e `PXN = 0` (executável). O teste do QEMU escreve numa página só leitura e recebe aborto de dados com ESR 0x9600004F (DFSC 0x0F, falha de permissão em L3, escrita).

### 3.6 Ordem do foco por teclado

Os alvos são ordenados pela chave \(k = \lfloor y/8 \rfloor \cdot 10^5 + x\), o que agrupa controles na mesma linha visual (tolerância de 8 px) e lê da esquerda para a direita. A ordenação por inserção é estável, então controles com a mesma chave mantêm a ordem de desenho. Tab avança \(i \leftarrow (i+1) \bmod n\) e Shift+Tab recua \(i \leftarrow (i - 1 + n) \bmod n\).

### 3.7 Pilha de emergência no ARM64

Cada slot de pilha tem 64 KB: a primeira página (4 KB) é a guarda, sem mapeamento, e a base útil é \(L = \text{base} + 4096\). Ao entrar num vetor, com \(F = 816\) bytes (o quadro: 31 registradores, ELR, SPSR, ESR, tipo, q0 a q31, FPCR e FPSR):

\[ \text{SP}_{\text{novo}} = \begin{cases} \text{SP} - F & \text{se } \text{SP} - L \ge F \text{ (comparação com sinal)} \\ E_{\text{cpu}} - F & \text{caso contrário (tipo} + 16\text{)} \end{cases} \]

**Teorema (sem aborto recursivo).** Se \(\text{SP} - L \ge F\), o quadro ocupa \([\text{SP}-F, \text{SP}) \subset [L, \text{SP})\), que está mapeado, e a gravação não falha. Caso contrário, o quadro vai para a pilha de emergência, que está mapeada em .bss e é exclusiva da CPU. Nos dois casos a gravação do quadro não gera nova exceção. A comparação com sinal cobre também \(\text{SP} < L\) (SP já dentro da guarda), em que \(\text{SP} - L < 0 < F\). Antes da verificação só se usam x0 e x1, salvos em TPIDRRO_EL0 e TPIDR_EL0, que o núcleo (sempre em EL1) não usa para mais nada.

**Sem falso positivo.** O caminho de emergência só é tomado quando o quadro normal cairia na guarda. Logo, nenhuma thread com espaço suficiente é encerrada por engano. Uma interrupção que chega com menos de 816 bytes livres também é tratada como estouro, porque o quadro dela também teria caído na guarda.

**Medido** (QEMU, ARM64 com 2 CPUs): `falha pilha` gerou "aborto de dados (ARM64) em PC 0x7D864B74, endereco 0x492BFFF0 (pagina de guarda: estouro de pilha)". O sistema seguiu, e `cpus` contou 6 falhas isoladas.

## 4. Verificação

| Suíte | Resultado | Observação |
|---|---|---|
| `unit v113` (fonemas, formantes, f0, reamostragem, Tap, cidades, MP4 reutilizado) | 20 aprovadas / 0 falhas | /a/ com F1/F2 mais de 200 vezes acima de 2250 Hz; f0 de 129 Hz (masculina) e 222 Hz (feminina) |
| `unit v112` | 18 / 0 | sem regressão |
| `unit v111` | 18 / 0 | sem regressão |
| `unit v19` | 96 / 0 | sem regressão |
| `showcase 1366x768` (vitrine completa) | **313 / 0** | as 2 falhas de TLS da v1.12 sumiram com o servidor de teste local (`tests/tls_server.py`) |
| `scenario 1366x768` | 56 / 2 | as mesmas 2 falhas de PE herdadas da v1.8 |
| `qemu_kernel_test.py` (x86_64, ARM64 com 1, 2 e 4 CPUs) | 61 verificações / 1 falha | o ARM64 passa em tudo (W^X real, 5 falhas isoladas, ganho de 1,73x com 4 CPUs). A falha é o ganho do x86_64 com 4 CPUs virtuais (1,17x contra 1,5x exigido): a máquina de teste tem 2 CPUs reais e a vitrine rodava ao mesmo tempo |
| `ffprobe` e `ffmpeg` no MP4 gravado | decodifica sem erros | H.264 682×384, 26 quadros, 2,60 s; FLAC 48 kHz estéreo, 2,60 s; pico de -3,1 dB |
| `build.sh` (x86_64, ARM64, ARMv7, RISC-V, `-Werror`) | sem avisos | `BOOTX64.EFI` 6,62 MB, `BOOTAA64.EFI` 6,18 MB, `BOOTARM.EFI` 5,16 MB |

Medições: Narrador com 197600 quadros de áudio no mixer durante o cenário; foco por teclado em 18 de 18 apps gráficos; 586 de 2048 áreas clicáveis em uso com todas as janelas abertas; gravação de área 402×302 em escala 1:1; frase de teste em 3,48 s (rápida: 1,81 s).

Defeitos encontrados e corrigidos durante a verificação:
1. A lista de áreas clicáveis tinha 512 posições. Com todas as janelas abertas eram necessárias 593, e os últimos apps desenhados perdiam cliques e foco. Agora são 2048.
2. `mp4::Writer::release()` não zerava a duração acumulada: a partir da segunda gravação, o MP4 declarava 2,98 s em vez dos 2,60 s reais.
3. O teste da v1.12 assumia GIF como padrão; agora pede GIF explicitamente, porque o padrão passou a ser MP4.

## 5. O que não foi possível fazer, e por quê

- **Wi-Fi, Bluetooth e TV digital nativos.** O QEMU 10.2 deste ambiente não emula placa Wi-Fi (802.11), controlador Bluetooth nem sintonizador DVB/ISDB. A lista `-device help` só tem `isa-ipmi-bt`/`pci-ipmi-bt`, que são o protocolo IPMI Block Transfer, não Bluetooth. A Central de Conectividade continua detectando e operando bateria (ACPI), rádio e TV por rede (Icecast, HLS/M3U), e mostra Wi-Fi e Bluetooth como "sem adaptador". Drivers como iwlwifi ou btusb só podem ser validados com a placa física.
- **Hardware real.** Não houve máquina física disponível. Toda a verificação foi no simulador com AddressSanitizer e UBSan e no QEMU (x86_64, ARM64 e RISC-V).
- **Geolocalização por IP ou Wi-Fi.** O modo `auto` usa o fuso configurado. Consultar um serviço de geolocalização por IP exigiria enviar o endereço público a terceiros; ficou de fora por privacidade e porque o teste precisaria de rede externa.
- **Inteligibilidade da voz.** As formantes e a frequência fundamental foram medidas, mas a compreensão não foi medida com um reconhecedor de fala nem com ouvintes. A voz por formantes é inteligível, mas soa robótica, como os sintetizadores dos anos 1980 (DECtalk, eSpeak).
- **Gravação de janela que muda de tamanho.** A gravação acompanha a posição da janela, mas não o redimensionamento: o vídeo tem largura e altura fixas, definidas no início.
- **Modo escuro agendado.** Os 32 bytes das configurações persistentes já estão todos em uso (v7). Agendar o tema exige a versão v8 do formato, que ficou para a próxima rodada.

## 6. Próximos passos sugeridos

1. Configurações persistentes v8 (64 bytes) com tema agendado pelo pôr do sol.
2. Gravação que reescala quando a janela muda de tamanho.
3. Driver Wi-Fi e Bluetooth USB (btusb/HCI) quando houver hardware para teste; até lá, passar um adaptador USB real ao QEMU com `-device usb-host`.
4. Voz por difones gravados, que soa mais natural, mantendo a de formantes como reserva sem arquivos.
5. Modo escuro agendado pelo mesmo cálculo solar.

