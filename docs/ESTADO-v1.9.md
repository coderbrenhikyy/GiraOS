# GiraOS Elite v1.9 — estado real desta rodada

Data: 05/12/2026. Esta rodada junta três entregas sobre a v1.8:

- **v1.8.1**: auditoria reproduzida do instalador e do FAT32, com correções.
- **v1.8.2**: o kernel voltou a compilar nas 4 arquiteturas, e as pendências da v1.8.1 foram fechadas (nomes FAT, GUIDs, CRC da GPT, partição Dados).
- **v1.9**: Central de Conectividade, com detecção automática de bateria, Wi-Fi, Bluetooth, rádio e TV, rádio pela Internet (MP3 e AAC), TV pela Internet (IPTV: HLS e MPEG-TS com H.264, AAC e MP3), mais as correções achadas na revisão.

Todo número citado aqui vem de execução, não de leitura do código. As condições estão na seção 1.

---

## 1. Verificação

| Verificação | Resultado |
|---|---|
| `bash build.sh` (clang/lld 18, `-Wall -Wextra -Werror`) | x86_64 `BOOTX64.EFI`, ARM64 `BOOTAA64.EFI`, ARMv7 `BOOTARM.EFI` e RISC-V 64 `giraos_rv64.elf`: todos compilam **sem avisos** |
| Suíte do simulador (`giraos_sim unit`, 41 grupos, ASan + UBSan) | **1255 aprovadas, 12 falhas**. As 12 falhas são idênticas, linha por linha, às da v1.8 original e dependem de fixtures ELF/PE/Mach-O que exigem um compilador cruzado MinGW ausente neste ambiente (grupos archive, compat, forge, fuzz e shell_apps). **0 erros de sanitizador** |
| Grupo novo `v19` (rádio, TV, Wi-Fi, BT, bateria) | **79 aprovadas, 0 falhas** |
| Roteiro visual (`giraos_sim scenario`, 1366×768) | 5 verificações novas da Central de Conectividade aprovadas, com capturas das 5 abas. As 2 falhas de PE são as mesmas da base (falta o `windows_x64.exe`) |
| Harness do instalador (`tests/installer_audit.cpp`, 21 cenários) | **0 defeitos** (na v1.8 original: 18 reproduzidos) |
| QEMU x86_64 + OVMF | rede 10/0 e firmware 11/0; núcleo OK, exceto 1 meta de desempenho; USB, NVMe e v1.7 não concluídos (ver Parte C) |

Base de comparação: a v1.8 original deu 1167 aprovadas e 12 falhas na suíte. Com a v1.8.1, foram 1176 e 12.

---

## 2. Histórico de versões (o que foi alterado e corrigido)

As versões 1.2 a 1.7 estão documentadas em `docs/ESTADO-v1.2.md` … `docs/ESTADO-v1.7.md`, reproduzidos na íntegra neste documento unificado. Resumo:

| Versão | Principais entregas |
|---|---|
| 1.2 | Repositório reconstituído; rede virtio-net, ARP, IPv4, ICMP, UDP, DHCP e DNS; TCP, HTTP e navegador; TLS 1.3 próprio; Lume (revelação de fotos); JPEG; Câmera, Estúdio, Pipo, Tempo de uso e Gaspar; Revela (vídeo multifaixa H.264/MP4); AAC-LC; GIF; H.264 Main/High com CABAC; ISO para emuladores |
| 1.3 | Núcleo x86_64 com interrupções, threads preemptivas, SMP e paginação; ARM64 com GIC, timer e PSCI; xHCI nativo; NVMe nativo; AVX2 no compositor; rotação de tela; thread de entrada |
| 1.4–1.6 | Ver documentos próprios (instalador, áudio, apps, compatibilidade, Forge) |
| 1.7 | Criptografia em hardware (SHA-NI, AES-NI, PCLMULQDQ, ARMv8 SHA2/AES/PMULL); GiraShell com pipes, `;`, `&&` e filtros; `bench`; Paleta de Comandos `Ctrl+K`; 16 correções da auditoria v1.6 |
| 1.8 | Instalador em disco (GPT + ESP FAT32 + Dados), Gaspar turbinado e demais itens do pacote v1.8 |
| **1.8.1** | Auditoria reproduzida do instalador (seção 2.1) |
| **1.8.2** | Compilação nas 4 arquiteturas e pendências do instalador (seção 2.2) |
| **1.9** | Conectividade completa e correções da revisão (seções 2.3 e 2.4) |

### 2.1 v1.8.1 — instalador e FAT32 (18 defeitos reproduzidos, todos corrigidos)

| ID | Defeito na v1.8 | Correção |
|---|---|---|
| T1a/T1b | O `BOOTX64.EFI` gravado era um stub de 34/57 bytes, não um PE. O disco instalado não dava boot ("No bootable option or device was found") | O carregador relê o próprio `\EFI\BOOT\BOOTX64.EFI` e o repassa ao kernel (`boot_efi_image`/`boot_efi_size`). O instalador valida MZ, PE, AMD64, PE32+ e subsistema 10/11/12 **antes** de gravar; sem payload válido, recusa sem tocar no disco |
| T2 | A FAT cobria só 50% dos clusters (TmpVal2 sem a divisão por 2 da fatgen103) | Fórmula da especificação; FAT cobre de 100% a 101% dos clusters |
| T3/T3b | "Disco cheio" falso em cerca de 50%; com espaço liberado por outro SO, cadeias além da FAT, FAT1 e FAT2 divergentes e diretório raiz sobrescrito | `open()` limita `total_clusters_` à capacidade da FAT; formatação correta |
| T4 | Formatar um disco usado deixava lixo na FAT | As duas FATs são zeradas inteiras, em blocos de 128 setores |
| T5/T5b/T5c | Queda de energia durante a sobrescrita perdia o arquivo em 78 de 85 pontos; sobrescrever sem espaço destruía o arquivo | Ordem segura: cadeia nova → flush → entrada de diretório → flush → libera a antiga. **0 de 88 pontos de corte** perdem dados |
| T7 | O pendrive de boot aparecia como alvo de instalação, e em primeiro | Disco de boot excluído; mínimo de 36 MiB |
| T8 | Disco 4Kn dava a mensagem errada | Mensagem própria |
| T11 | Discos acima de 1 TiB: spc fixo em 8 ultrapassava o limite de clusters; 3000 GiB era truncado para 2048 GiB | Tabela de spc da especificação; mais de 2 TiB é recusado |
| T12 | `Device::write` multissetor descartava setores sujos do cache | Grava os setores sujos antes de invalidar |

### 2.2 v1.8.2 — compilação real e pendências fechadas

- **A v1.8 não compilava em 3 das 4 arquiteturas.** Faltava `#include "irq.hpp"` em `arch/ahci.hpp`, `-mcmodel=medany` no RISC-V (relocações fora de alcance), havia ajustes nas HALs ARM64 e x86_64, e o `GetPosition` do EFI estava com o tipo errado. Agora compila em todas.
- **T6, nomes FAT.** A camada de diretórios foi reescrita (fatgen103 §7 e a especificação LFN de 1999):
  - UTF-8 ↔ UTF-16LE, com pares substitutos;
  - alias 8.3 com `~N` único e caracteres inválidos trocados por `_`;
  - bits NT de minúsculas;
  - conjunto LFN validado (ordinal e checksum), entradas que atravessam setores e clusters;
  - limite de 65.536 entradas, que também detecta laços na FAT;
  - carimbos de data e hora reais, rename entre pastas e rmdir.
- **T9a.** GUIDs GPT (disco, ESP e Dados) e número de série do volume FAT agora vêm do CSPRNG do kernel (RDSEED/RDRAND, RNDR, EFI_RNG + jitter). Antes eram constantes, e dois discos instalados tinham o mesmo GUID.
- **T9b.** O cabeçalho GPT é validado (UEFI 2.10 §5.3.2: assinatura, revisão, tamanho, CRC do cabeçalho, MyLBA e CRC da tabela), com fallback para o cabeçalho de backup no último LBA.
- **T10.** A partição Dados passou a ser usada: `/disco` = pasta `giraos_disk` da partição de dados (`dados=<GUID>` no `giraos.cfg`). Antes ela era formatada e ficava vazia, e `/disco` caía na ESP como `/disco/disco`.
- **T13/T14** (data FAT válida e entrada de rótulo de volume): corrigidos. `fsck.fat -n` limpo em todas as imagens.
- **QEMU.** O teste de rede x86_64 passa a verificar o histórico do navegador contra o servidor TLS local (determinístico), em vez de example.com, que depende da Internet real e de proxies de inspeção TLS.

### 2.3 v1.9 — Central de Conectividade (recursos novos)

Novo app **Conectividade** (`ui/apps/app_connect.hpp`, janela `WIN_CONNECT`) com 5 abas, ícone no Dock e comandos de terminal (`conectividade`, `bateria [perfil X]`, `wifi`, `bt`, `radio …`, `tv …`).

| Aba | O que faz de verdade |
|---|---|
| **Bateria** | Lê ACPI (`_BST`/`_BIF`/`_BIX`): carga, tensão, corrente, capacidade de projeto, química e fabricante. Estima a autonomia por potência ou por regressão (seção 3.6). Alertas em 20%, 10% e 5%, com economia de energia automática. Três perfis: Equilibrado, Economia e Alto Desempenho |
| **Wi-Fi e rede** | Mostra a placa de rede ativa (virtio-net, e1000 etc.), estado, IP, roteador, DNS e concessão DHCP, com teste de latência (ICMP). Detecta adaptadores Wi-Fi por PCI (vendor:device ou classe 02/80) e por USB |
| **Bluetooth** | Detecta controladores Bluetooth por USB (classe E0/01/01, Bluetooth Core Vol 4 Part B) e por VID:PID, inclusive a metade BT de placas combo |
| **Rádio** | Rádio pela Internet: Icecast/SHOUTcast **MP3 e AAC (ADTS)**, metadados ICY (título da música), listas `.m3u`/`.pls`, diretório de estações do Brasil (radio-browser.info), URL livre, volume, gravação em `.mp3`/`.aac` e reconexão automática (1 s, 2 s, 4 s) |
| **TV** | TV pela Internet (IPTV): HLS (lista mestra → variante pela banda; lista de mídia ao vivo e VOD) e MPEG-TS direto por HTTP, com vídeo H.264 e áudio AAC ou MP3. Lista de canais do Brasil (iptv-org), filtro por grupo, foto do quadro (`Imagens/tv_N.ppm`) e volume |

Base de chips (`arch/wireless_db.hpp`, cerca de 50 IDs): Wi-Fi Intel AX200/AX201/AX210/AX211, Realtek RTL8821CE/8822BE/8822CE/8852AE/8852BE, MediaTek MT7921/MT7921K/MT7922, Qualcomm QCA6174/QCA6390/WCN6855, Broadcom BCM4360/BCM4364; adaptadores USB Realtek RTL8188/8811/8812 e MT7921AU; Bluetooth Intel AX2xx, Realtek RTL8761B e MediaTek MT7921; TV/rádio: Realtek RTL2832U (DVB-T/FM/SDR), Afatech AF9015, ITE IT9135, Silicon Labs Si470x (FM + RDS) e Griffin radioSHARK. Para cada chip: driver Linux de referência e arquivo de firmware.

Inventário USB: o carregador UEFI coleta os dispositivos USB antes de `ExitBootServices` (BootInfo). O xHCI nativo completa a lista, sem duplicar VID:PID.

### 2.4 v1.9 — defeitos encontrados na revisão e corrigidos

| # | Defeito | Efeito | Correção | Teste |
|---|---|---|---|---|
| 1 | O estimador de bateria guardava uma amostra por segundo | As 32 amostras cobriam 31 s; com a carga mudando 1% a cada minutos, a regressão nunca via variação e a estimativa por tendência **nunca funcionava** | Amostra quando a carga muda ou a cada 60 s | v19 bateria |
| 2 | AAC da TV cortado em blocos de tamanho fixo | Um quadro ADTS partido por bloco: cerca de 23 ms de silêncio a cada cerca de 4 s | Corte no fim do último quadro ADTS completo (`bcast::adts_cut`) | `adts_cut` |
| 3 | Quadros B exibidos na ordem de decodificação | Imagem "tremendo" para trás em canais com quadros B | Fila de reordenação por PTS (RQ = 4) | b-pyramid: 50 quadros em ordem crescente de PTS |
| 4 | HLS com AES-128, fMP4/CMAF ou vídeo HEVC | Lixo decodificado em silêncio | Recusados com mensagem clara ("criptografado", "fMP4", "H.265/HEVC não suportado (só H.264)") | 3 testes |
| 5 | **Cliente HTTP em modo streaming** comparava o buffer restante (já consumido por `take()`) com o Content-Length | Qualquer stream com tamanho declarado (TS direto, rádio com Content-Length) falhava no fim com "conexão encerrada antes do fim da resposta" e parava após 2 quadros | Contador `body_got_` do total de bytes do corpo | TS direto por HTTP: 40+ quadros |
| 6 | `net::http::resolve` tratava `rtmp://x/y` e `ftp://x/c` como caminhos relativos | Listas M3U/PLS geravam URLs como `http://servidor/listas/rtmp://...` | Esquema RFC 3986 §3.1 (`ALPHA *(ALPHA/DIGIT/+/-/.) ":"`): esquema diferente de http(s) é recusado e contado como ignorado | M3U e PLS |
| 7 | Título ICY com apóstrofo escapado (`It''s`) | O título aparecia com aspas duplicadas | `''` → `'` (SHOUTcast v2/Liquidsoap) | ICY byte a byte |
| 8 | `TvPlayer::stop()` não reiniciava o demux nem os contadores | Ao trocar de canal, a PMT anterior (versão 0 repetida) era mantida: um canal com áudio MP3 depois de um com AAC ficava **mudo** | `stop()` reinicia demux e contadores | TS com áudio MP3 toca |
| 9 | AAC aberto do zero a cada bloco (`open()`) | Sobreposição MDCT e gerador de ruído PNS reiniciados: **116.144 amostras divergentes** em 8 s e um clique a cada bloco | `AacDecoder::open_next()` preserva overlap, forma da janela e `rnd_` do PNS: **0 amostras divergentes** (idêntico bit a bit ao arquivo inteiro) | emenda AAC |
| 10 | Rádio só aceitava MP3 | Estações AAC/AAC+ (comuns no Brasil e no Radio Paradise) eram recusadas | Caminho AAC completo no `RadioPlayer` (Content-Type `audio/aac`, `audio/aacp`, `audio/x-aac` ou detecção pelos bytes em `application/octet-stream`); gravação vira `.aac` | 4 testes |
| 11 | Duas estações pré-configuradas (Mellow 128 e Rock 128) eram AAC, mas estavam listadas como MP3 | Falhavam ao tocar | Mellow passou para o fluxo MP3 192k; Rock ficou como AAC (agora suportado) | conferido por HTTP real |
| 12 | Destrutores em `bcast::Playlist` e `ConnectApp` | O desktop global ganhou destrutor, e o kernel freestanding não ligava (`undefined symbol: atexit`) | Sem destrutor em objetos globais; `bcast::PlaylistGuard` libera as listas locais em todos os retornos | `build.sh` |
| 13 | Gerador de fixtures: `ffprobe` devolvia "50\n\n50" | Fixture inválida | Primeiro valor numérico | v19 |
| 14 | Testes com expectativa errada (cabeçalho P6 de 14 bytes, não 15; blocos ICY vazios não contam) | — | Testes corrigidos | v19 |

### 2.5 Comparação completa: v1.8 × v1.9

#### Números

| Item | v1.8 (original) | v1.9 | Diferença |
|---|---|---|---|
| Arquivos no código-fonte | 235 | 245 | +10 novos, 33 alterados |
| Linhas C/C++ | 99.973 | 104.765 | +4.792 (patch: +5.177 / −368 linhas) |
| Arquiteturas que compilam | **1 de 4** (só x86_64; ARM64, ARMv7 e RISC-V falhavam) | **4 de 4**, sem avisos | corrigido |
| Testes no simulador (41 grupos) | 1167 aprovados / 12 falhas | 1255 aprovados / 12 falhas | +88 aprovados; as 12 falhas são as mesmas (falta MinGW) |
| Testes de conectividade (`v19`) | não existiam | 79 aprovados / 0 falhas | novo |
| Defeitos do instalador reproduzidos | 18 | **0** (23 cenários corretos) | −18 |
| Perda de arquivo com queda de energia | 78 de 85 pontos de corte | **0 de 88** | corrigido |
| Disco instalado dá boot | **não** (stub de 34 bytes) | sim (PE validado antes de gravar) | corrigido |
| Área utilizável do FAT32 | cerca de 50% | 100% | ×2 |
| GUIDs de disco/partição | fixos (iguais em todo disco) | aleatórios do CSPRNG | corrigido |
| Partição Dados | formatada e nunca usada | `/disco` | corrigido |
| Nomes de arquivo | 8.3 com perdas | LFN UTF-16, acentos, emoji, `~N` | novo |
| Bateria | só a porcentagem | autonomia (2 métodos), alertas, economia automática, 3 perfis | novo |
| Wi-Fi / Bluetooth | não apareciam | detectados por PCI/USB, com chip, driver e firmware | novo (detecção) |
| Rádio | não existia | Internet: MP3 + AAC, ICY, M3U/PLS, diretório BR, gravação, reconexão | novo |
| TV | não existia | IPTV: HLS + MPEG-TS, H.264 + AAC/MP3, lista BR, foto do quadro | novo |
| AAC em blocos (TV/rádio) | clique a cada bloco (116.144 amostras divergentes em 8 s) | emenda bit a bit (0 divergentes) | corrigido |
| HTTP em streaming com Content-Length | parava após cerca de 2 quadros | contínuo | corrigido |
| Comandos de terminal | 213 palavras-chave | 224 | +`conectividade`, `bateria`, `wifi`, `bt`, `radio`, `tv` … |
| Janelas/apps | sem Conectividade | + Central de Conectividade (5 abas, ícone no Dock) | novo |

#### O que muda para o usuário

- **Instalar no disco agora funciona de verdade.** Na v1.8, o disco instalado não dava boot, o FAT enchia na metade e uma queda de energia apagava arquivos. Na v1.9, o disco dá boot, usa todo o espaço, não perde dados em queda de energia e guarda os arquivos do usuário na partição Dados.
- **Nomes de arquivo com acento e longos** ("Relatório de Março.txt") funcionam e são lidos corretamente pelo Windows, Linux e macOS.
- **Bateria com tempo restante** ("1 h 54 min até esvaziar"), aviso em 20%, 10% e 5%, e economia de energia que liga sozinha.
- **Rádio e TV ao vivo pela Internet**, com estações e canais do Brasil já listados.
- **Wi-Fi e Bluetooth aparecem** com o nome do chip e o motivo de ainda não conectarem (firmware proprietário). Antes eles simplesmente não existiam para o sistema.
- **Sistema compila nas 4 arquiteturas**: é possível gerar ARM64 (Raspberry Pi 4/5), ARMv7 e RISC-V.

#### O que melhora por dentro

- Cliente HTTP robusto para streaming: contagem de corpo correta e URLs de outros esquemas recusadas (RFC 3986).
- Decodificador AAC com estado contínuo entre blocos (MDCT/TDAC e PNS preservados).
- Vídeo com quadros B exibido na ordem certa (fila por PTS).
- Formatos não suportados (HEVC, HLS criptografado, fMP4, Opus) recusados com mensagem clara, em vez de lixo na tela ou silêncio.
- Instalador com validação prévia do payload, barreiras de flush e GPT verificada por CRC, com backup.
- Testes: +88 verificações automáticas, harness de 23 cenários de disco e roteiro visual da Conectividade.

#### O que continua igual (limitações herdadas)

- As 12 falhas da suíte que dependem do compilador cruzado MinGW (fixtures PE/ELF).
- Sem associação Wi-Fi, pareamento Bluetooth ou sintonia de TV aberta (detalhes na seção 4).

---

## 3. Teoremas, fórmulas e cálculos

### 3.1 FAT32: tamanho da FAT (Microsoft fatgen103)

Com \(S\) setores na partição, \(R\) reservados (32), \(N_F = 2\) FATs e \(s_c\) setores por cluster:

\[
T_1 = S - R,\qquad T_2 = \frac{256\,s_c + N_F}{2},\qquad \text{FATSz} = \left\lceil \frac{T_1}{T_2} \right\rceil
\]

A divisão por 2 em \(T_2\) vem das entradas de 4 bytes da FAT32. Sem ela (v1.8), a FAT tinha metade do tamanho: com 36 MiB (\(S = 73728\), \(s_c = 1\)), FATSz = 286 setores (36.608 entradas) para cerca de 72.552 clusters. Com a fórmula correta, FATSz = 572 (73.216 entradas ≥ 72.552 clusters).

O tipo FAT é decidido **só** pela contagem de clusters: \(65525 \le N_c \le 0\text{x}0FFFFFF5\). Com \(s_c = 1\):

| Tamanho | Clusters | FAT32 válido? |
|---|---:|---|
| 32 MiB | 64.488 | não |
| 33 MiB | 66.504 | sim |
| 36 MiB | 72.552 | sim |

Daí o mínimo de 36 MiB (com margem para a GPT). Exemplo: 600 MiB → \(s_c = 8\), FATSz = 1199 (o `mkfs.fat` usa cerca de 1200).

Tabela de \(s_c\) para setores de 512 B: ≤ 260 MiB → 1; ≤ 8 GiB → 8; ≤ 16 GiB → 16; ≤ 32 GiB → 32; acima disso, 64. `BPB_TotSec32` tem 32 bits, então o máximo é \(2^{32}-1\) setores ≈ 2 TiB.

### 3.2 CRC-32 incremental (GPT)

O CRC-32 (polinômio refletido 0xEDB88320) satisfaz:

\[
\text{crc32}(A \,\|\, B) = \lnot\,\text{upd}(\text{upd}(\text{0xFFFFFFFF}, A), B)
\]

Isso permite validar a tabela de partições GPT lida setor a setor, sem um buffer de 16 KiB. Vetor de teste: crc32("123456789") = 0xCBF43926.

### 3.3 Barreiras de flush (sobrescrita atômica)

Invariante: em todo instante, a entrada de diretório aponta para uma cadeia completa e gravada. A sequência é: escreve a cadeia nova (C'), flush, troca a entrada E: C → C', flush, libera C. Um corte em qualquer ponto deixa E → C (antes da segunda barreira) ou E → C' (depois dela). Como C só é liberada depois que E → C' está persistido, não existe estado com E apontando para clusters livres. Verificado nos 88 pontos de corte possíveis: 0 perdas.

### 3.4 Epoch → FAT

Data civil pelo algoritmo inverso de `days_from_civil` (H. Hinnant). Empacotamento:

\[
\text{data} = (\text{ano} - 1980) \ll 9 \;|\; \text{mês} \ll 5 \;|\; \text{dia}, \qquad \text{hora} = h \ll 11 \;|\; m \ll 5 \;|\; \lfloor s/2 \rfloor
\]

Exemplo: 2026-12-05 12:34:56 → data 0x5D85, hora 0x645C. Fora de 1980–2107, usa 2026-01-01.

### 3.5 Alias 8.3 e UTF-16

- Alias `BASE~N`: o menor \(N\) livre no diretório, com a base encurtada para caber \(8 - (\lfloor\log_{10} N\rfloor + 2)\) caracteres.
- Checksum LFN: \(\text{sum} = ((\text{sum} \gg 1) \,|\, (\text{sum} \ll 7)) + c\), rotação de 8 bits sobre os 11 bytes do alias.
- Pares substitutos: para \(U \ge \text{0x10000}\), \(U' = U - \text{0x10000}\), \(\text{hi} = \text{0xD800} + (U' \gg 10)\), \(\text{lo} = \text{0xDC00} + (U' \,\&\, \text{0x3FF}\)). Um substituto isolado vira U+FFFD.

### 3.6 Autonomia da bateria

- **Método 1 (potência).** \(E = \tfrac{pct}{100} \cdot C_{\text{projeto}}\) [mWh], \(P = |I| \cdot V / 1000\) [mW], \(t = 60\,E/P\) [min]. Carregando: \(t = 60\,(1 - pct/100)\,C/P\).
  - Exemplo: \(C = 50\,000\) mWh, 65%, \(I = 1500\) mA, \(V = 11{,}4\) V → \(E = 32\,500\) mWh, \(P = 17\,100\) mW, \(t \approx 114\) min.
- **Método 2 (tendência, mínimos quadrados).** Com \(N\) amostras \((t_i, p_i)\):

\[
b = \frac{N \sum t_i p_i - \sum t_i \sum p_i}{N \sum t_i^2 - \left(\sum t_i\right)^2}\ \ [\%/\text{s}]
\]

  Descarregando (\(b < 0\)): \(t = pct / (-b) / 60\) min. Exige \(N \ge 4\) e janela de 60 s ou mais.
  - Exemplo: 80, 79, 78, 77 e 76% em 0, 60, 120, 180 e 240 s → \(b = -1/60\) %/s → 76 min.
- **Amostragem (defeito 1).** Com uma amostra por segundo e 32 posições, a janela era de 31 s. Uma carga que cai 1% em cerca de 60 s não muda nessa janela, o denominador seguia válido mas \(b = 0\), e o método nunca dava resultado. Com amostras a cada 60 s ou a cada mudança, a janela chega a cerca de 32 min.

### 3.7 MP3 em fluxo: falso sincronismo

Um cabeçalho MPEG começa com 11 bits de sincronismo; em dados aleatórios, \(P(\text{sync}) = 2^{-11}\) por posição. Exigir 3 cabeçalhos consecutivos coerentes (mesma versão, taxa e canais, cada um na posição prevista pelo tamanho do anterior) reduz a probabilidade de falso sincronismo para cerca de \((2^{-11} \cdot \tfrac{1}{3})^{2} \cdot 2^{-11}\) por posição, menos de \(10^{-10}\).

### 3.8 ADTS

O cabeçalho tem 7 bytes (9 com CRC): sincronismo 0xFFF, layer = 00 e `aac_frame_length` de **13 bits** (bytes 3 a 5, até 8191, incluindo o cabeçalho):

\[
L = ((b_3 \,\&\, 3) \ll 11) \;|\; (b_4 \ll 3) \;|\; (b_5 \gg 5)
\]

`adts_cut` percorre o buffer e devolve o fim do último quadro inteiro. O detector `sniff_audio` distingue ADTS (layer 00) de MP3 (layer ≠ 00, taxa de bits ≠ 1111, frequência ≠ 11).

### 3.9 Emenda AAC (open_next)

A saída do bloco \(k\) da IMDCT é \(y_k[n] = z_k[n] + o_{k-1}[n]\), onde \(o_{k-1}\) é a segunda metade da janela anterior. Reabrir o decodificador zera \(o\): a primeira metade de cada bloco sai sem a sobreposição. Além disso, o PNS gera ruído com \(r \leftarrow 1664525\,r + 1013904223\), e zerar \(r\) muda o ruído. `open_next` guarda \(o\), a forma da janela e \(r\). Resultado medido em 11 blocos (8 s, 44,1 kHz estéreo): 0 amostras diferentes contra a decodificação contínua. Com `open()` comum, 116.144 amostras diferentes.

### 3.10 Reamostragem Q32

\(\text{passo} = \lfloor r_{\text{src}} \cdot 2^{32} / r_{\text{dst}} \rfloor\). Para 44,1 → 48 kHz, passo = 3.946.001.203 (0,91875 − 4,7·10⁻¹¹). Interpolação linear \(y = a + (b-a)\,f\), com \(f\) em Q16. O erro de fase acumulado fica abaixo de \(2^{-32}\) amostra por amostra de saída, cerca de 8·10⁻⁶ amostra em 1 hora. O último quadro de cada bloco é guardado como \(x[0]\) do seguinte, então a interpolação é contínua entre blocos (e entre blocos AAC emendados).

### 3.11 MPEG-TS, PTS e reordenação

- PTS em 90 kHz: a 25 q/s, \(\Delta\text{PTS} = 90000/25 = 3600\).
- A fila de reordenação tem RQ = 4 posições. Com b-pyramid (até 2 quadros B entre referências), a distância máxima entre a ordem de decodificação e a de exibição é 3, então 4 posições bastam para exibir em ordem crescente de PTS. Exibe-se sempre o de menor PTS quando há RQ−1 = 3 quadros na fila; com menos, só no fim do fluxo ou, ao vivo, se o mais antigo já passou da hora em 150 ms (evita congelar a imagem).
- CRC-32/MPEG-2 (PSI, não refletido, polinômio 0x04C11DB7, inicial 0xFFFFFFFF): crc("123456789") = **0x0376E6E7**. Uma seção com o CRC anexado dá resto **0**.
- `continuity_counter` de 4 bits por PID; `discontinuity_indicator` zera a contagem.

### 3.12 HLS (RFC 8216)

- Lista ao vivo recarregada a cada `target_duration / 2` quando não mudou (§6.3.4) e a cada `target_duration` quando mudou.
- Variante escolhida: a maior `BANDWIDTH` ≤ limite (3 Mbit/s). Se nenhuma couber, a menor.
- `#EXT-X-KEY` com METHOD ≠ NONE → recusa (criptografado); `#EXT-X-MAP` → recusa (fMP4).

---

## 4. Limites honestos

- **Wi-Fi e Bluetooth**: a detecção é real (PCI/USB, com chip, driver de referência e firmware), mas **não há driver de associação/pareamento**. Os chips modernos exigem firmware proprietário que o GiraOS não embute. A rede que funciona é cabeada ou virtual (virtio-net, e1000).
- **Rádio = rádio pela Internet**. Não há driver de rádio FM nem de SDR. Os sintonizadores USB são detectados e identificados.
- **TV = IPTV**. Não há driver DVB/ISDB. O Brasil usa **ISDB-T**: a tabela tem sintonizadores DVB-T e SDR, e IDs ISDB-T não foram incluídos por não estarem verificados.
- **Não suportados (com mensagem clara)**: HEVC, AES-128/SAMPLE-AES, fMP4/CMAF, Ogg/Opus no rádio, AAC Main/SSR/LTP. HE-AAC (SBR implícito) toca só o núcleo AAC-LC (som abafado, velocidade correta). HLS com áudio em faixa separada (`#EXT-X-MEDIA TYPE=AUDIO`) fica sem som.
- **ARM64 no QEMU**: compila sem avisos, mas não foi possível observar o boot completo neste ambiente (só o banner do AAVMF). Pendente.
- O diretório de estações (radio-browser.info) passou a incluir todos os codecs. Estações em formatos não suportados mostram o erro em vez de tocar.

---

## 5. Opinião técnica e roadmap

O que está sólido: o instalador e o FAT32, depois da auditoria; o cliente HTTP/TLS próprio; os decodificadores (H.264 com CABAC, AAC-LC, MP3); e a suíte de testes com sanitizadores, que pegou todos os defeitos desta rodada.

O que mais limita o uso real: a falta de Wi-Fi. Em notebooks modernos, sem Ethernet, rádio e TV não têm rede.

Prioridades sugeridas:

1. **Wi-Fi**: um driver para uma família com firmware redistribuível (ex.: Intel iwlwifi, cujo firmware tem licença de redistribuição), carregado de `/disco/firmware`, mais WPA2-PSK (PBKDF2-SHA1, 4-way handshake, CCMP-AES, todos montáveis sobre a criptografia que já existe).
2. **Bluetooth HCI por USB** (classe E0) para controladores que dispensam firmware, e áudio A2DP/SBC.
3. **TV**: áudio alternativo do HLS (`#EXT-X-MEDIA`), AES-128 (AES-CBC já existe no kernel), HE-AAC com SBR e fMP4.
4. **Rádio**: Ogg/Opus e HLS de rádio.
5. **ARM64 no QEMU**: depurar o boot (timeout maior, `-cpu cortex-a72`, outro firmware AAVMF).
6. **ISDB-T**: com um sintonizador USB verificado, demodulação via SDR (OFDM 13 segmentos, 1-seg com H.264 + HE-AAC).
7. **CI**: rodar `installer_audit`, `fsck.fat` e o grupo `v19` a cada build, mais o boot QEMU com o `BOOTX64.EFI` real.

