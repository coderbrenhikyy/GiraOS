# GiraOS Elite v1.3 — estado real desta rodada

Este documento separa **o que foi feito e verificado** do **que continua pendente**, nos mesmos três
níveis da v1.2, sempre identificados:
- **simulador**: o kernel compilado para o hospedeiro, com ASan + UBSan (`./build.sh test`);
- **QEMU**: as imagens UEFI reais (`BOOTX64.EFI`, `BOOTAA64.EFI`) inicializadas no QEMU 8.2 com
  OVMF/AAVMF, ou seja, hardware **emulado** (`./build.sh qemu`);
- **hardware físico**: **nenhum teste**. Nenhum PC, Raspberry Pi, notebook, SSD, controlador USB ou
  periférico real foi usado nesta rodada nem nas anteriores.

O que vem da v1.2 (rede, TLS, Navegador, Lume, JPEG, GIF, AAC, H.264, Revela, Câmera, Estúdio, Pipo,
Tempo de uso, ISO para emuladores) continua descrito em [ESTADO-v1.2.md](ESTADO-v1.2.md) e não é
repetido aqui; esta rodada mexeu no **núcleo**, nos **drivers nativos**, no **compositor** e na
**adaptação ao dispositivo**.

## 1. Verificação

| Verificação | Resultado |
|---|---|
| Compilação UEFI x86_64 e ARM64, `-Werror` | OK |
| Testes unitários no simulador (ASan + UBSan) | **1012 aprovados, 0 falhas** (1006 antes do adendo de hubs; eram 649 na v1.2; os novos cobrem threads preemptivas, `par::rows` com threads POSIX reais, teclado USB boot, PRP do NVMe, AVX2 × escalar, rotação, categoria do dispositivo e a fila da thread de entrada com produtor e consumidor reais) |
| Cenários de desktop em 640×480, 1366×768, 1920×1080, 3840×2160 | 4 × 53 aprovados |
| ELF x86_64 do GiraForge CC executados nativamente | 3/3 idênticos ao gcc/g++ |
| Vitrine 1280×720 + arquivos exportados conferidos por Pillow, `wave` e ffmpeg | 233 aprovadas |
| QEMU: rede de ponta a ponta (x86_64 e ARM64, modos nativo e firmware) | mesmas 2 × 10 + 2 × 11 verificações da v1.2 (`tests/qemu_net_test.py`), agora com o núcleo preemptivo ativo no modo nativo |
| QEMU: núcleo preemptivo, SMP, falhas isoladas e pânico (`tests/qemu_kernel_test.py`) | **60/60** — x86_64 com `-smp 1`, `-smp 4`, falhas (`-smp 2`) e modo firmware; ARM64 com 1 CPU (GICv2), 4 CPUs (GICv3) e falhas; inclui a frase digitada com a interface presa (2.8) |
| QEMU: USB nativo xHCI (`tests/qemu_usb_test.py`) | **26/26** (20/20 antes do adendo de hubs) — teclado, mouse, tablet, escolha automática do modo, UHCI fica no firmware, hubs em um e dois níveis com teclado atrás, BAR do xHCI acima de 512 GiB numa CPU sem páginas de 1 GiB (2.9) |
| QEMU: NVMe nativo (`tests/qemu_nvme_test.py`) | **20/20** — leitura, FAT16 de 32 MiB importado, SHA-256 igual ao do hospedeiro, teste de escrita com o disco intacto depois, modo firmware sem tocar o NVMe |
| QEMU: rotação da tela | x86_64 nativo (VRAM linear, `rotacao=90` no `giraos.cfg`) e ARM64 firmware (virtio-gpu, só GOP.Blt) giram e voltam; conferido nas capturas |
| Hardware físico | **não testado** |

Reproduzir: `./build.sh test` (simulador) e `./build.sh qemu` (QEMU; precisa de `qemu-system-x86_64`,
`qemu-system-aarch64`, OVMF e AAVMF).

## 2. O que foi feito

### 2.1 Núcleo x86_64 (K1): interrupções, threads preemptivas, SMP e paginação própria
Só no **modo nativo** (no modo firmware o UEFI continua dono das interrupções e o laço segue cooperativo).

| Peça | Arquivo | O que faz |
|---|---|---|
| Descritores | `arch/x86_64/kernel_x86.cpp` | GDT, TSS e IDT próprias com 256 vetores; #DF e #MC em pilha IST |
| Temporizador | idem | LAPIC (xAPIC ou x2APIC) a 1 kHz, calibrado pelo TSC; PIC e IOAPICs mascarados |
| Threads | `kernel/kthread.hpp` | troca de contexto dentro do tratador do timer; estado x87/SSE/AVX salvo por XSAVE (FXSAVE se não houver); prioridade por nível com *round-robin* próprio de cada nível; sono, pausa, fim, contabilidade por CPU |
| SMP | `kernel_x86.cpp` | INIT-SIPI-SIPI com trampolim abaixo de 1 MiB (modo real → longo), uma pilha e um TSS por CPU |
| Paginação | idem | identidade de todo o espaço físico, mais os BARs PCI acima da faixa principal (2.9); **NX** fora do código; **W^X** na imagem (código não gravável, dados não executáveis); página 0 ausente; **páginas de guarda** sob as pilhas |
| Falhas | `kernel/main.cpp`, `kernel/sched.hpp` | falha numa thread de trabalho marca só ela como FALHOU; falha na thread da interface → tela de pânico com registradores, sem reiniciar sozinho |
| Terminal | `ui/shell.hpp` | `cpus`, `ps`, `spawn laco`, `falha div0\|ud\|gp\|nulo\|nx\|ro\|pilha`; o Monitor mostra uso por CPU |

Resultados no QEMU (x86_64): com 1 CPU, dois laços que nunca cedem dividem a CPU (39,1 % e 38,9 %) e a
interface continua respondendo; com 4 CPUs, três *workers* ficam a 100 % em três CPUs e 3 threads de
hash fazem 2,78× o trabalho de 1; as 7 falhas (`div0`, `ud`, `gp`, `nulo`, `nx`, `ro`, `pilha`) ficam
isoladas e são relatadas com o vetor certo (#DE, #UD, #GP, #PF com código 0x11 para NX e 0x3 para escrita
em leitura, #DF pela página de guarda); a NVRAM continua gravando pelo `SetVariable` do firmware com as
tabelas de página próprias.

**Achado da auditoria (corrigido, com teste de regressão):** o teste com `-smp 1` mostrou que o
*round-robin* usava um ponteiro único para todos os níveis de prioridade, e uma thread podia ficar sem CPU.
Agora cada nível tem o seu.

### 2.2 Paralelismo de dados nas CPUs (`kernel/parallel.hpp`)
`par::rows` divide linhas entre a thread da interface e uma ajudante por CPU extra (criadas no primeiro
uso). Sem o núcleo preemptivo, ou com 1 CPU, tudo roda em série. Se uma ajudante falha no meio de uma
fatia, ela é retirada e a fatia é refeita por quem chamou. O motor de revelação do Lume (e da Câmera) usa
`par::rows` nos estágios por pixel, na pirâmide do desfoque e na LUT de filme.

`paralelo teste` revela a mesma imagem em série e em paralelo, compara **bit a bit** e mede (seção 4).

### 2.3 Núcleo ARM64 (K2): GIC, timer genérico, preempção e SMP por PSCI
`arch/arm64/kernel_arm64.cpp`, só no modo nativo, em **EL1**:
- tabela de vetores própria (`VBAR_EL1`); quadro de 816 bytes com x0–x30, SP, ELR, SPSR, ESR e
  q0–q31/FPCR/FPSR salvos a cada troca;
- **GICv2** (MMIO) e **GICv3** (registradores `ICC_*` + redistribuidor por CPU, achado pela afinidade no
  `GICR_TYPER`), descobertos pela MADT; as interrupções e o timer físico deixados pelo UEFI são desligados;
- timer virtual `CNTV` a 1000 Hz, no PPI informado pela GTDT; ceder a CPU por `svc #0x22`;
- as mesmas threads preemptivas do x86_64 (`kernel/kthread.hpp`);
- SMP por **PSCI `CPU_ON`** (HVC ou SMC conforme a FADT); o núcleo secundário entra com a MMU desligada,
  copia TTBR0/TCR/MAIR/SCTLR do núcleo de boot (bloco limpo até o ponto de coerência) e liga a MMU;
- falha numa thread de trabalho isola só ela; na interface → pânico com X0–X29, PC relativo à imagem e
  o motivo (ex.: BRK do compilador); SGI 1 para parar as outras CPUs.

**Limites declarados (não escondidos):** só EL1; as tabelas de página são as do firmware, então **não há
páginas de guarda** (`falha pilha` é recusada no ARM64), e a escrita em `.rdata` não falha porque o
firmware mapeia a imagem como leitura e escrita. `div0` não gera exceção no ARM64 (é o comportamento da
arquitetura: `udiv` por zero dá 0). O teste relata as duas como "proteção ausente", sem fingir.

### 2.4 USB nativo: driver xHCI (`arch/xhci.hpp`)
*Handoff* do firmware (BIOS/OS semaphore), reset, DCBAA e área de rascunho, anel de comandos e de eventos,
reset de porta USB 2, Enable Slot, Address Device, Evaluate Context (EP0 full speed), descritores,
`SET_CONFIGURATION` e Configure Endpoint de interrupção IN. Teclado no protocolo *boot* (uso HID →
scancode → decodificador ABNT2/US, com repetição por software); mouse, tablet, toque e controle pelo
descritor de relatório (`hid::parse`), como no modo firmware. x86_64 e ARM64, por consulta (sem MSI).

Escolha automática: só USB em máquina virtual x86_64 (bit *hypervisor* do CPUID) e todos os controladores
xHCI → modo nativo (hubs USB 2.0 incluídos desde o adendo abaixo). Fora disso a entrada USB continua pelo
firmware, porque o driver **só foi validado no QEMU**. Diagnóstico: comando `usb` e linha `Modo:` na serial.

### 2.5 NVMe nativo (`arch/nvme.hpp`)
Só no modo nativo (no modo firmware o controlador é do UEFI e não é tocado):
- reinicia o controlador (`CC.EN`/`CSTS.RDY` com o prazo de `CAP.TO`), fila de administração de 64
  entradas, Identify do controlador (modelo, série, firmware, MDTS) e do primeiro *namespace* ativo
  (lista CNS 02h);
- Set Features 07h, cria a fila de E/S 1 (CQ + SQ) e lê/grava blocos com PRP (buffer DMA de 64 KiB +
  lista de PRP); *flush* depois de gravar; identificador de comando conferido em cada completamento.

Terminal: `nvme` (estado), `nvme ler <lba> [n]` (hexdump + FNV), `nvme montar` (lê até 64 MiB e importa o
FAT em `/discos/nvme0`, cópia em RAM, sem gravar no disco) e `nvme teste-escrita confirmo` (grava, relê e
devolve os 8 últimos blocos). Novo `sha256 <arquivo>` para conferir integridade.

Limites: um *namespace*, uma fila, sem MSI-X, DMA com mapa identidade e coerente, só páginas de 4 KiB, sem
metadados por bloco; a montagem é cópia em RAM (não há escrita de arquivos no NVMe).

### 2.6 AVX2 real no compositor (`ui/pixel_ops.hpp`)
**Achado da auditoria:** o comentário de `pixel_ops.hpp` prometia AVX2, mas só havia SSE2. Agora as
misturas com cor constante e a comparação de linhas (que decide o que redesenhar) têm caminho AVX2
(`target("avx2")`, despacho por `cpu::features()`: CPUID + XGETBV, ou seja, só com o estado YMM ligado
pelo sistema). `tests/simd_tests.hpp` confere o resultado **idêntico ao escalar bit a bit** em tamanhos e
alinhamentos variados. Um `fill` em AVX2 foi escrito, **medido mais lento** que o atual e removido; a
medição está no comentário. `sys` mostra o caminho em uso.

### 2.7 Rotação da tela e categoria do dispositivo
- Compositor (`ui/compositor.hpp`): o desenho acontece em coordenadas lógicas (tamanho girado) e `present()`
  leva cada pixel ao lugar físico, com escritas alinhadas de 32 bits na VRAM linear; no caminho só por
  GOP.Blt (virtio-gpu) há um quadro físico extra. 0°, 90°, 180° e 270°.
- Entrada: mouse relativo, tablet absoluto e toque giram junto, com o mapeamento inverso.
- Onde mudar: *Ajustes → Aparência → Rotação da tela*, `tela girar 0|90|180|270` no Terminal, ou
  `rotacao=90` no `giraos.cfg`. `tela` mostra o tamanho lógico e físico, a rotação e a categoria.
- `ui/device_class.hpp`: categoria **estimada** (computador, monitor em retrato, tablet, celular) pelo
  tamanho lógico e pelos toques recebidos. Celular abre janelas maximizadas (modo compacto); com toque, os
  ícones do Dock crescem para alvos de 56 pt.

**Não existe rotação automática por sensor**: não há driver de acelerômetro, nem leitura de EDID ou de
bateria; por isso a categoria é uma estimativa e a rotação é manual ou pelo `giraos.cfg`.

### 2.8 Thread de entrada: teclas não se perdem mais com a interface ocupada
**Achado ao gravar o vídeo de demonstração (corrigido, com teste de regressão no QEMU).** No roteiro, o
Navegador não abriu pelo menu Iniciar: a busca recebeu "navegadr" e não achou nada. A causa: no modo nativo
a entrada (8042, serial, virtio-input, xHCI) só era lida pelo laço da interface, uma vez por quadro. Com um
quadro longo (Pipo rodando atrás do menu desfocado, QEMU sem KVM), a fila do próprio controlador transbordou
(16 bytes no 8042 do QEMU; o virtio-input e o HID USB também têm buffers contados) e teclas sumiram. Em
hardware real o mesmo acontece se um quadro demorar o bastante.

Correção: com o núcleo preemptivo, uma thread de sistema **"Entrada"** (prioridade alta, fixa na CPU 0, a da
interface, que o usuário não pode pausar nem encerrar) lê todos os dispositivos de entrada a cada 2 ms e entrega à interface
pela `EventQueue`, agora segura para um produtor e um consumidor (índices com *acquire/release*) e com 512
lugares (~5 s de mouse a 100 Hz com a interface parada). A troca de layout do teclado passa a ser um pedido
que a própria thread aplica. Sem o núcleo preemptivo (modo firmware, simulador) nada muda. `x86_64` e `ARM64`.

Teste: `tests/qemu_kernel_test.py` digita `echo teclado-sem-perdas-abcdefghijklmnopqrstuvwxyz-0123456789`
pelo teclado emulado enquanto `paralelo teste` prende a interface por ~20 s (1 CPU) e confere a frase
inteira, em x86_64 (PS/2) e ARM64. Com o binário anterior, o mesmo roteiro recebeu só `echo tec`. No
simulador, 300 000 eventos passam pela fila entre duas threads POSIX reais sem perda, repetição ou troca
de ordem.

**Segundo achado (rodada final da suíte):** na primeira versão a thread de entrada não tinha CPU fixa. Ao
acordar, a cada 2 ms, ela era escolhida no tick de qualquer CPU e preemptava o worker que estivesse ali; o
worker voltava para a fila, outra CPU (a da interface, que tem folga) o pegava, e a CPU de origem ficava
ociosa até o tick seguinte. Na suíte QEMU com `-smp 4`, uma CPU de worker caiu para 86,5 % de ocupação, e a
verificação "três workers ≥ 90 %" falhou (a CPU da interface subiu de 33,8 % para 42,3 %). Correção: a
thread fica fixa na CPU 0 e reveza com a interface, como já acontecia com 1 CPU. Teste unitário novo em
`tests/kthread_tests.hpp`: com 2 CPUs e um worker na CPU 1, a entrada acordada roda na CPU 0 e não o
preempta (falha com a thread sem CPU fixa, passa com ela fixa).

### 2.9 BARs PCI acima da faixa mapeada (pânico na i440FX com CPU `qemu64`)
**Achado:** a matriz de emuladores refeita com as ISOs v1.3 (seção 5) deu **pânico** numa das 14
configurações: máquina `pc` (i440FX), CPU `qemu64`, xHCI com tablet. A tela mostrou #PF de escrita na
thread "Entrada", CR2 = `0xC000001038`. A `qemu64` não tem páginas de 1 GiB, então a paginação própria
mapeava só até 2^39 = 512 GiB (com páginas de 2 MiB); o OVMF pôs o BAR de 64 bits do xHCI em 768 GiB.
Até a troca de CR3 o firmware mapeava tudo, por isso o driver funcionou no boot e só a thread de entrada,
já com as tabelas próprias, caiu. Qualquer BAR de NVMe, virtio ou vídeo nessa faixa teria o mesmo fim.

Correção (`arch/x86_64/kernel_x86.cpp`, `arch/pci.hpp`): antes de montar as tabelas, com uma CPU e as
interrupções desligadas, percorre o PCI e mede cada BAR de memória que começa acima da faixa principal
(escreve 1 em todos os bits com a decodificação desligada, lê a máscara, devolve o valor). Como uma BAR é
alinhada ao próprio tamanho, ela ocupa GiBs inteiros a partir do seu; esses GiBs entram no mapa de
identidade com PCD (sem cache; um MTRR de *write-combining* do firmware ainda vale). O `cpus` passa a
dizer, por exemplo, "2 MiB, 512 GiB + 1 GiB de BARs PCI acima". A linha do `cpus` também deixou de ser
cortada (o buffer era menor que o texto do núcleo).

Teste: quinta rodada de `tests/qemu_usb_test.py` na mesma configuração (`-machine pc -cpu qemu64`, xHCI
com teclado e tablet): mapa extra presente, sem pânico, teclado digitando, posição exata do tablet e a
linha do núcleo inteira (6 verificações). O pânico do binário anterior está guardado nos registros da
matriz.

### 2.10 Capturas e vídeo
Em `docs/capturas/qemu/` (todas tiradas do QEMU, nenhuma de hardware físico):

| Arquivo | O que mostra |
|---|---|
| `v13_demo_qemu_x86_64.mp4` | vídeo H.264 de 33 s, 1280×800: tela de bloqueio, Terminal (`sys`, `cpus`, `nvme montar` num disco NVMe emulado, `tela`, `usb`, `paralelo teste`), menu Iniciar, Lume, Estúdio, Pipo jogando, Navegador aberto pela busca do menu, Revela, visão de tarefas e `tela girar 90`. Montado a 3 quadros/s a partir de 100 capturas do monitor do QEMU (`-smp 4`, modo nativo, sem KVM, por isso as janelas aparecem aos saltos); a legenda no canto diz isso. A primeira gravação revelou o defeito da seção 2.8 |
| `v13_x86_64_quatro_cpus.png`, `v13_arm64_quatro_cpus_gicv3.png` | `cpus` com 4 CPUs ocupadas |
| `v13_x86_64_paralelo_lume.png`, `v13_arm64_paralelo_lume.png` | `paralelo teste`: série × paralelo, bit a bit |
| `v13_x86_64_falhas_isoladas.png`, `v13_arm64_falhas_isoladas.png` | falhas isoladas nas threads, sistema seguindo |
| `v13_x86_64_panico.png`, `v13_arm64_panico.png` | tela de pânico com registradores |
| `v13_x86_64_nvme.png`, `v13_arm64_nvme.png` | `nvme montar`, `sha256`, `nvme teste-escrita confirmo` |
| `v13_x86_64_usb_xhci.png`, `v13_arm64_usb_xhci.png` | `usb` com os dispositivos HID do driver xHCI |
| `v13_x86_64_rotacao_90.png`, `v13_arm64_rotacao_180.png` | rotação pela VRAM linear e pelo GOP.Blt |

### 2.11 Registro da serial nos testes QEMU (bytes duplicados)
**Achado:** numa rodada da suíte com o hospedeiro carregado, o registro serial do ARM64 trazia "88730"
onde o sistema tinha escrito "8730", e o texto do terminal aparecia como "GiraShelll". O defeito não era
do GiraOS: o roteiro `tools/qemu_run.py` gravava a serial pelo `logfile=` de um chardev *socket* e tinha
uma thread esvaziando o socket. Cada byte do UART vira uma mensagem no socket; quando ele enchia (a thread
ficava sem CPU com `-smp 4`), o QEMU gravava no registro o byte cuja escrita falhou com EAGAIN e de novo
quando o UART o reenviava. Reproduzi isso à parte, com um leitor lento: as duplicatas aparecem só no
registro, nunca na tela. O efeito prático foi um número errado de aceleração do hash lido da serial.

Correção: a saída vai direto para o arquivo (chardev `file`) e a entrada chega por uma FIFO aberta antes
do QEMU, sem socket no caminho. A suíte inteira foi refeita com o roteiro corrigido; os números da
seção 4 são dessa rodada.

### 2.12 Roteiros de teste dependiam de tempo fixo depois do boot
**Achado:** com o roteiro da serial já corrigido, a suíte inteira falhou uma vez em 2 das 20 verificações do
NVMe no ARM64. Os comandos "nvme" e "nvme ler 0" não chegaram ao terminal; ele recebeu só " ler 0".
O registro e a captura mostraram o que houve. O roteiro esperava 3 s depois da linha "Nucleo:" e mandava
Enter, mas nessa rodada (ARM64 emulado, hospedeiro lento) a tela de abertura ainda estava no ar. O Enter
só pulou a abertura, o F4 caiu na tela de bloqueio, que o ignora, e o "n" digitado pela serial desbloqueou a
sessão. O resto virou atalho do app Arquivos: "n" criou um arquivo, "m" uma pasta e "e" executou a pasta
("GiraForge: projeto nao reconhecido"). O sistema fez o que cada tecla pede; o defeito era o roteiro supor
que a abertura já tinha acabado. Reproduzi de propósito, mandando Enter durante a abertura: mesma saída.

Correção (`ui/desktop.hpp` e os quatro `tests/qemu_*_test.py`): o sistema escreve na serial cada troca de
tela (`Tela: bloqueio`, `Tela: sessao iniciada`), e os roteiros esperam essas linhas antes de mandar Enter
e F4. Os roteiros da matriz de emuladores também. As linhas servem ainda para diagnóstico num emulador que
mostre a serial.

## 3. Relatório de segurança

Auditoria **do próprio projeto**, em ambiente controlado (simulador e QEMU locais). Nenhum sistema externo
ou dispositivo de terceiros foi atacado.

| Área | Estado | Como foi verificado |
|---|---|---|
| Leitores de arquivo (imagens, áudio, compactados, FAT, executáveis, HTML, MP4/H.264) | *fuzzing* com sementes reais mutadas a cada `./build.sh test`, sob ASan + UBSan, sem erro de memória | simulador (seção 2.16 da v1.2; mantido) |
| Isolamento de falhas (x86_64) | falha numa thread de trabalho não derruba o sistema; NX, W^X, página 0 ausente e páginas de guarda ativas | QEMU: 7 tipos de falha provocados de propósito |
| Isolamento de falhas (ARM64) | igual para `ud`, `gp`, `nulo`, `nx`; **sem** páginas de guarda e com a imagem gravável (tabelas do firmware) | QEMU: as lacunas são relatadas pelo próprio teste |
| Privilégio | **tudo roda em ring 0 / EL1**. O isolamento é contra *falhas*, não contra código malicioso: uma thread com intenção de corromper o núcleo consegue. Não há processos de usuário (ring 3/EL0) | limitação declarada |
| NVMe | só grava por `nvme teste-escrita confirmo` (exige a palavra), nos 8 últimos blocos, devolvendo o conteúdo original e conferindo; `montar` só lê | QEMU: SHA-256 do disco igual antes e depois |
| NVMe e xHCI contra dispositivo hostil | prazos em toda espera; identificador de comando conferido; descritores USB com comprimento limitado ao buffer e cada entrada checada antes de ser lida | leitura do código + testes unitários; **sem** *fuzzing* do lado do dispositivo |
| DMA | sem IOMMU: um dispositivo PCIe malicioso pode ler/gravar qualquer memória (como em qualquer sistema sem IOMMU configurada) | limitação declarada |
| TLS 1.3 / certificados | inalterado desde a v1.2 (20 verificações contra OpenSSL 3.5) | simulador |

Não houve auditoria externa nem *fuzzing* guiado por cobertura (libFuzzer/AFL).

## 4. Relatório de desempenho

Todos os números abaixo são do **QEMU com TCG** (emulação, sem KVM) ou do simulador, nesta máquina; em
hardware real os valores absolutos serão outros.

| Medida | x86_64 | ARM64 |
|---|---|---|
| Lume revelado em série × paralelo, 4 CPUs (`paralelo teste`), saída idêntica bit a bit | 12 048 ms → 5 333 ms (**2,25×** na rodada final; de 2,18× a 2,87× entre as rodadas da v1.3) | 10 467 ms → 3 815 ms (**2,74×**; de 2,07× a 2,95× entre rodadas) |
| 3 threads de hash × 1 thread (trabalho por tempo) | 3,16× na final (3,30×, 2,78× e 2,70× em rodadas anteriores) | três CPUs a 100 % |
| Leitura NVMe sequencial (32 MiB, `nvme montar`) | 157–283 MiB/s conforme a rodada (157 na final) | 101–200 MiB/s (136 na final) |
| Divisão da CPU com 1 núcleo, dois laços que não cedem | 31,3 % / 31,1 % na final; de 30,9 % a 34,3 % entre rodadas | 39,8 % / 39,6 % na final; de 37,1 % a 39,8 % |

As medidas variam bastante de uma rodada para outra porque o hospedeiro é compartilhado e o QEMU emula
cada vCPU sem KVM. Três leituras ajudam:
- **Hash acima de 3×.** Um ganho maior que 3× com 3 threads não é paralelismo acima do linear: a thread
  sozinha foi medida alguns segundos antes, e a velocidade de uma vCPU emulada muda nesse intervalo. O que a
  medida garante é que as três andam ao mesmo tempo, cada uma perto da velocidade de uma sozinha.
- **Divisão com 1 núcleo.** A igualdade entre os dois laços, que é o que o escalonador promete, se manteve
  em todas as rodadas, com diferença de no máximo 0,4 ponto. A fatia de cada um variou com o hospedeiro.
  Antes da thread de entrada, as duas rodadas medidas deram 39,1 % / 38,9 % e 40,8 % / 40,7 %. Com ela, a
  thread consulta o 8042, a serial, o virtio-input e o xHCI a cada 2 ms, e cada acesso de E/S é caro no
  TCG. Ela custa alguns pontos, mas a variação entre rodadas é do mesmo tamanho, então não dá para dizer
  quantos. Com MSI/IRQ por dispositivo (não feito), esse custo sumiria.
- **Lume.** Com o ganho entre 2,18× e 2,87× no x86_64, a fração paralela efetiva pela lei de Amdahl fica
  entre 0,72 e 0,87; vale como faixa do conjunto convidado + emulador, não como número do algoritmo.

AVX2 × SSE2 no simulador (CPU do hospedeiro, 1920×1080 × 40, ciclos por pixel medidos por RDTSC):
15 execuções seguidas com a máquina livre: mistura com cor constante **mediana 1,34×** (1,02× a 2,34×),
comparação de linhas **mediana 1,42×** (0,95× a 1,94×). A variação entre execuções é grande: a CPU é uma
máquina virtual compartilhada, e a comparação lê duas telas de 8 MB, maiores que o cache, então depende da
banda de memória. Em algumas execuções isoladas o AVX2 empatou ou perdeu por pouco (0,95×). Durante a suíte
QEMU, com o hospedeiro carregado, uma rodada deu 1,01× e 0,96×. O `fill` AVX2 foi mais lento e não é usado.

## 5. Relatório de compatibilidade

| Alvo | Situação |
|---|---|
| QEMU x86_64 (q35, OVMF), 1–4 CPUs, virtio-net, virtio-gpu, `-vga std`, xHCI, NVMe | testado (modo nativo e firmware) |
| QEMU ARM64 (`virt`, AAVMF), GICv2 e GICv3, 1–4 CPUs, virtio-net, virtio-gpu, xHCI, NVMe | testado (modo nativo e firmware) |
| PCs reais x86_64 com UEFI | **não testado**. O modo `auto` só escolhe o nativo em situações conhecidas; o modo firmware é o caminho mais conservador |
| Raspberry Pi 4/5 (com firmware UEFI de terceiros) | **não testado**; imagem SD gerada pela ferramenta da v1.2. O núcleo ARM64 depende de MADT/GTDT/FADT válidas e de PSCI |
| Controladores xHCI reais, SSDs NVMe reais | **não testados**. Os drivers seguem as especificações, mas só conversaram com os modelos do QEMU |
| ARMv7 (32 bits) e RISC-V | **não suportados** (nenhum código de arquitetura) |
| Emuladores Android (Zelicra e afins) | ISOs v1.3 testadas só no QEMU, nas 14 configurações da v1.2 (x86_64 q35 e i440FX, ARM64 `virt` com `cortex-a72`; 512 MB, 1 núcleo); a rodada revelou e corrigiu o defeito da seção 2.9. **No aplicativo, não testado** |

Não há promessa de compatibilidade universal: cada linha "testado" acima se refere a hardware emulado.

## 6. Changelog v1.3

- **Núcleo x86_64:** GDT/TSS/IDT, LAPIC a 1 kHz, threads preemptivas com XSAVE, SMP por INIT-SIPI-SIPI,
  paginação própria com NX, W^X, página 0 ausente e páginas de guarda; falhas isoladas por thread; pânico com
  registradores. Correção do *round-robin* por nível.
- **Paralelismo:** `par::rows`; o Lume e a Câmera revelam nas CPUs disponíveis.
- **Núcleo ARM64:** vetores próprios, GICv2/GICv3, timer virtual, preempção com q0–q31, SMP por PSCI,
  falhas isoladas, pânico com X0–X29.
- **USB nativo (xHCI):** teclado, mouse, tablet, toque e controle HID; escolha automática conservadora.
- **NVMe nativo:** leitura, importação de FAT, teste de escrita com restauração; `sha256`.
- **AVX2** no compositor (misturas e comparação de linhas), idêntico ao escalar.
- **Rotação da tela** 0/90/180/270 com entrada girada; **categoria do dispositivo** com modo compacto no
  celular e alvos de toque maiores.
- **Thread de entrada** a cada 2 ms, fixa na CPU da interface (teclas não se perdem com a interface ocupada, e os workers das outras CPUs não são preemptados por ela); `EventQueue` segura entre threads.
- **BARs PCI acima da faixa mapeada** entram no mapa de identidade (pânico na i440FX com CPU sem páginas de 1 GiB).
- Roteiro de testes QEMU: serial gravada por chardev `file` (o `logfile=` do socket duplicava bytes quando o socket enchia).
- Trocas de tela na serial (`Tela: bloqueio`, `Tela: sessao iniciada`); os roteiros de teste esperam a sessão em vez de um tempo fixo.
- Terminal: `cpus`, `ps`, `spawn`, `falha`, `paralelo teste`, `usb`, `nvme`, `sha256`, `tela`.
- `giraos.cfg`: `rotacao=0|90|180|270`.
- Testes: `tests/qemu_kernel_test.py` (56 + 4 da thread de entrada), `tests/qemu_usb_test.py` (20), `tests/qemu_nvme_test.py` (20),
  `tests/kthread_tests.hpp`, `tests/simd_tests.hpp`, `tests/xhci_tests.hpp`; rotação em `tests/host_sim.cpp`.
- Versão 1.3 em `include/versao.hpp`.

## 7. Relatório final por componente

| Componente | Corrigido | Implementado / refeito | Testes e resultado | Virtual × físico | Depende de hardware | Limites restantes |
|---|---|---|---|---|---|---|
| Escalonador (`kthread.hpp`) | ponteiro único do *round-robin*; "principal" pela prioridade (agora pelo id) | preempção por timer, prioridades, sono, pausa, contabilidade, threads de sistema | unitários + QEMU | só QEMU e simulador | timer LAPIC / CNTV | sem processos de usuário, sem IPC entre processos |
| Núcleo x86_64 | BAR PCI acima de 512 GiB sem mapa (pânico com CPU sem páginas de 1 GiB) | IDT/GDT/TSS, LAPIC, SMP, paginação | QEMU `-smp 1/2/4`, falhas, firmware, i440FX + `qemu64` | só QEMU | APIC, TSC, ACPI MADT | ring 0 apenas; desligar/reiniciar pelos serviços do firmware (sem AML/ACPI próprio, sem suspensão) |
| Núcleo ARM64 | — | vetores, GICv2/v3, timer, PSCI | QEMU GICv2/GICv3, 1–4 CPUs | só QEMU | GIC, timer genérico, PSCI | EL1; tabelas do firmware; sem guardas de pilha |
| Entrada (8042, serial, virtio-input, xHCI) | teclas perdidas com a interface ocupada; a primeira versão da thread preemptava workers em outras CPUs | thread "Entrada" a cada 2 ms, fixa na CPU 0, fila entre threads | QEMU x86_64/ARM64 (frase com a interface presa) + 300 000 eventos no simulador | só QEMU e simulador | — | sem interrupções de dispositivo (a leitura é por consulta a cada 2 ms) |
| Paralelismo | — | `par::rows`, Lume paralelo | unitários (threads POSIX) + QEMU bit a bit | só QEMU | SMP | só o Lume/Câmera usam por enquanto |
| xHCI | hubs USB 2.0 (adendo) | driver HID completo por consulta, com hubs em até 5 níveis | QEMU 26/26 (8 verificações de hub, incluindo dois níveis em cascata) | só QEMU | controlador xHCI | sem reconexão a quente em hubs, sem hubs SuperSpeed, sem TT testado em hub de alta velocidade real, bulk, isócrono, MSI; o caminho SuperSpeed existe no código, mas os dispositivos testados eram full/high speed |
| NVMe | — | driver por consulta, leitura/escrita/flush | QEMU 20/20 | só QEMU | controlador NVMe | um *namespace*, uma fila, sem MSI-X; FAT só em RAM |
| Compositor SIMD | promessa falsa de AVX2 no comentário | AVX2 real em duas rotinas | equivalência bit a bit + medição | simulador (CPU real do hospedeiro) | CPU com AVX2 | demais rotinas seguem em SSE2 |
| Rotação | — | 4 orientações, entrada girada, cfg | 18 verificações + QEMU x86/ARM | só QEMU | GOP / VRAM | sem sensor; sem rotação automática |
| Categoria do dispositivo | — | estimativa e adaptação (compacto, alvos de toque) | unitários | simulador | — | estimativa (sem EDID/bateria) |
| Rede, TLS, Navegador, apps de mídia, jogo | — | inalterados nesta rodada (ver v1.2) | suítes da v1.2, todas aprovadas | QEMU + Internet real (rede) | virtio-net ou SNP | sem Wi-Fi e IPv6 |

## 8. O que NÃO foi feito (e por quê)

- **ARMv7 e RISC-V:** nenhum código de arquitetura; a preempção existe só em x86_64 e ARM64.
- **Wi-Fi e IPv6:** não implementados (Wi-Fi exige drivers e firmware de cada chip; nenhum foi feito).
- **Processos isolados em ring 3/EL0, IPC, MMU por processo:** não feitos; o isolamento atual é de falhas
  entre threads de núcleo.
- **Rotação automática por sensor:** sem driver de acelerômetro. **EDID e bateria:** não lidos.
- **USB:** hubs USB 2.0 já são enumerados (adendo abaixo), mas sem reconexão a quente, sem hubs
  SuperSpeed, sem armazenamento em massa, isócrono (áudio/câmera UVC) e MSI-X. A Câmera continua
  dependendo de um driver UVC/CSI que não existe.
- **NVMe:** sem gravação de arquivos (só o teste de escrita controlado), sem várias filas.
- **ARM64 com tabelas de página próprias** (guardas de pilha, W^X): não feito.
- **Hardware físico:** nada foi testado. Todas as afirmações de funcionamento acima valem para o QEMU e o
  simulador.

## 9. Licenças

Nada de terceiros entrou no código nesta rodada: os drivers, o núcleo e as rotinas SIMD foram escritos a
partir das especificações públicas (Intel SDM, ARM ARM, GIC, PSCI, xHCI 1.2, NVMe 1.4, ACPI 6). As fontes
OFL (Inter, JetBrains Mono, Source Serif 4) e a GiraSans seguem com as licenças em `docs/licencas/`. A
legenda do vídeo foi desenhada pelo ffmpeg com a DejaVu Sans do sistema (licença permissiva Bitstream Vera);
o arquivo da fonte não é distribuído.

## Adendo: hubs USB 2.0 no xHCI nativo

Item da seção 8 que saiu da lista de "não feitos". Mudanças em `arch/xhci.hpp`, `boot/uefi_boot.cpp`
e nos testes:

- **Enumeração recursiva:** `enumerate()` serve tanto para dispositivos ligados à porta raiz quanto para os
  atrás de um hub. Cada dispositivo leva a route string do USB (um nibble por nível de hub), a porta raiz
  do xHCI e o hub pai. Até 5 níveis de hub (`MAX_HUB_LEVEL`), 15 portas por hub e 16 slots.
- **Hub configurado:** a interface de classe 9 (ou a classe do dispositivo) faz o driver ler o descritor de
  hub (`GET_DESCRIPTOR` 0x29), marcar o bit Hub e o número de portas no contexto de slot (Evaluate Context),
  ligar cada porta (`SET_FEATURE PORT_POWER`), resetar as portas com dispositivo e enumerar o que respondeu.
- **TT:** dispositivo LS/FS atrás de hub de alta velocidade recebe os campos de Transaction Translator no
  contexto de slot. Não testado no QEMU (o hub de teste é de plena velocidade).
- **Bootloader:** a escolha automática de modo deixou de recusar o nativo quando há HID atrás de hub. A
  condição que sobrou é a de sempre: máquina virtual x86_64 e controladores todos xHCI.

Testes: `tests/qemu_usb_test.py` tem agora 26 verificações (antes 20), com um hub com teclado atrás (porta
1.1) e outro cenário com dois hubs em cascata (teclado em 1.1.1). Os testes de unidade cobrem a route string
e a velocidade pelo `wPortStatus` (`tests/xhci_tests.hpp`).

Limites que continuam: sem reconexão a quente (as portas são sondadas uma vez, na inicialização), sem hubs
SuperSpeed (o hub SuperSpeed é ignorado), e tudo validado só no QEMU.
