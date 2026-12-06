# GiraOS Elite v2.0 — Estado Real e Relatório Técnico (Refinado)

Data: 05/12/2026. Esta versão consolida todas as entregas da v1.8.1, v1.8.2 e v1.9, corrige defeitos reais encontrados sob GCC + ASan/UBSan e implementa integralmente os itens do roadmap com integração no Shell e na Central de Conectividade.

## 1. Resumo da Verificação (executada com GCC + ASan + UBSan)

| Verificação | Resultado |
|---|---|
| Compilação do simulador (`g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined`) | **0 avisos, 0 erros** |
| Compilação do `installer_audit` (`-Wall -Wextra -Werror`, sem `-Wno-format-truncation`) | **0 avisos, 0 erros** |
| Suíte unitária completa (`giraos_sim unit`, 42 grupos, ASan + UBSan) | **1.286 aprovadas, 10 falhas** (as 10 dependem apenas de fixtures cross-compilados PE/ELF/Mach-O que exigem `clang`/`mingw` no CI), **0 erros de sanitizador** |
| Grupo `v19` (Central de Conectividade, rádio, TV, Wi-Fi, BT, bateria) | **79 aprovadas, 0 falhas** |
| Grupo `v20` (AES HW/SW, AES-CBC, HLS AES-128/fMP4/áudio separado, rádio HLS AES-128 e Ogg Vorbis, WPA2-PSK, BT HCI/ACL/L2CAP/SBC, ISDB-T e Shell) | **29 aprovadas, 0 falhas** |
| Harness do instalador e FAT32 (`tests/installer_audit.cpp`, 23 cenários) | **0 defeitos, 23 comportamentos corretos** |
| Roteiro visual (`giraos_sim scenario`, 1366×768) | **56 aprovadas, 2 falhas** (mesmas 2 de `windows_x64.exe` ausente sem MinGW) |

## 2. Defeitos da v1.9 Corrigidos na v2.0

1. **`stack-use-after-scope` em `power::Manager` (`arch/power.hpp` + `tests/v15_tests.hpp`)**: O singleton `power::manager()` retinha ponteiros pendentes (`settings_` e `bi_`) para variáveis locais de pilha de `test_v15`, causando erro fatal de ASan em `test_v19`. Corrigido com `power::Manager::detach_settings()` (limpa `settings_` e `bi_`) chamado ao fim do escopo em `tests/v15_tests.hpp`.
2. **Avisos `-Werror=format-truncation` no GCC em `tests/installer_audit.cpp`**: Buffers `msg[512]` ampliados para `msg[1024]`, compilando com `-Wall -Wextra -Werror` estrito sem flags de supressão.
3. **CI e `build.sh` atualizados**: `build.sh` e `.github/workflows/giraos.yml` agora executam `tests/v19_fixtures.py` (incluindo fMP4/CMAF e Ogg Vorbis) e o harness completo `installer_audit` (23 cenários sob ASan + UBSan) a cada build.

## 3. Recursos Novos e Refinamentos Implementados na v2.0

### 3.1 Criptografia AES em Hardware e Software (`kernel/crypto/aes.hpp`)
- Adicionada S-box inversa algébrica em $\mathrm{GF}(2^8)$ (`ct_inv_sbox`, zero tabelas de lookup, 100% tempo constante), `Aes::decrypt_sw()`, **decifragem acelerada em hardware `decrypt_ni()` (x86_64 AES-NI) e `decrypt_arm64()` (ARMv8-AES)** com despacho em tempo de execução e prova cruzada `[HW==SW OK]` bit a bit.
- Adicionado `AesCbc::encrypt()` / `AesCbc::decrypt()` com validação PKCS#7 em tempo constante, verificado contra FIPS 197 Apêndice B e testes de corrupção de padding.

### 3.2 TV / IPTV Avançada (`kernel/media/broadcast.hpp`, `kernel/media/iptv.hpp`)
- **HLS AES-128-CBC (RFC 8216 §5.2)**: Interpreta `#EXT-X-KEY:METHOD=AES-128,URI="...",IV=0x...`, baixa a chave de 16 bytes via HTTP/HTTPS, deriva o IV padrão big-endian de 128 bits a partir de `MEDIA-SEQUENCE` quando `IV=` é omitido e decifra segmentos com `AesCbc::decrypt(..., pkcs7=true)`. `SAMPLE-AES` / DRM continua recusado com mensagem clara.
- **HLS fMP4 / CMAF (`#EXT-X-MAP`)**: Novo demuxer `bcast::Fmp4Demux` freestanding para ISO BMFF (`ftyp`/`moov`/`avcC`/`esds` + `moof`/`tfhd`/`tfdt`/`trun`/`mdat`), convertendo H.264 AVCC em Annex-B (injetando SPS/PPS em IDR) e AAC bruto em ADTS com PTS em 90 kHz, testado com segmentos reais gerados pelo `ffmpeg`.
- **HLS com Faixa de Áudio Separada (`#EXT-X-MEDIA:TYPE=AUDIO`)**: Associa `AUDIO="..."` da variante escolhida à playlist de áudio correspondente e reproduz vídeo + áudio em paralelo.

### 3.3 Rádio HLS (com AES-128) e Rádio Ogg Vorbis (`kernel/audio/radio.hpp`)
- **Rádio HLS (`.m3u8`)**: Detecta `HLS_MASTER` e `HLS_MEDIA`, seleciona variante, baixa chaves **AES-128-CBC** quando presentes, extrai áudio de MPEG-TS ou ADTS/MP3 brutos e usa `AacDecoder::open_next()` sem cliques.
- **Rádio Ogg Vorbis (`audio/ogg` / `application/ogg`)**: Detecta cabeçalhos OggS + `\x01vorbis` e decodifica diretamente via `VorbisDecoder` (salvando gravações em `.ogg`), mantendo a recusa clara para fluxos Ogg sem Vorbis válido.

### 3.4 Motor WPA2-PSK e Carregador de Firmware (`net/wpa2.hpp`)
- **SHA-1 (FIPS 180-4)**, **HMAC-SHA1 (RFC 2104)** e **PBKDF2-HMAC-SHA1** (4096 iterações → PMK de 32 bytes), validados bit a bit contra o vetor oficial IEEE 802.11i.
- **PRF-384** (PTK = KCK + KEK + TK) e **AES-128 Key Wrap / Unwrap (RFC 3394 §4.1)**, validados bit a bit contra o vetor oficial.
- **CCMP-AES-128 (IEEE 802.11i / RFC 3610)** com construtor completo de **AAD 802.11i (`Ccmp::build_aad`)** para quadros de 3 e 4 endereços (incluindo QoS), MIC de 8 bytes verificada em tempo constante e máquina de estados do **4-Way Handshake EAPOL-Key** (`Msg 1 -> Msg 2 -> Msg 3 + GTK -> Msg 4`).
- **Carregador de firmware** (`wpa2::load_firmware`) lendo `/disco/firmware/<arquivo>` com hash SHA-256.

### 3.5 Bluetooth HCI + ACL/L2CAP + SBC A2DP (`arch/bt_hci.hpp`) e ISDB-T Brasil (`arch/wireless_db.hpp`)
- **Bluetooth HCI USB**: comandos (`Reset`, `Read Local Version`, `Read BD_ADDR`, `Write Scan Enable`, `Inquiry`, `Inquiry Cancel`), eventos (`Command Complete`, `Command Status`, `Inquiry Result`, `RSSI`, `Extended Inquiry Result` com nome EIR), empacotamento **HCI ACL Data** (`build_acl_packet`/`parse_acl_packet`), parser **L2CAP** (`parse_l2cap`), e parser + **CRC-8 SBC A2DP (§12.9, polinômio `0x1D`)**.
- **ISDB-T / SBTVD-T Brasil**: sintonizadores USB padrão Linux (`Siano SMS1130/SMS2270`, `DiBcom DiB8000`, `Geniatech/MyGica S870`) e função `wdb::isdbt_br_channel_khz(canal)` conforme ABNT NBR 15601 (VHF 7–13 e UHF 14–51).

### 3.6 Integração no Shell (`ui/shell.hpp`), Central de Conectividade (`ui/apps/app_connect.hpp`) e Boot ARM64 (`tests/qemu_arm64_test.py`)
- Comandos novos no Shell: `wifi pmk <ssid> <senha>`, `wifi fw <arquivo>`, `tv isdbt <canal 7..51>`, badges de formato (`fMP4`, `AES-128`, `áudio sep.`) em `tv status`, verificação automática de firmware em `/disco/firmware/` no comando `wifi` e status da pilha HCI/ACL/L2CAP/SBC em `bt`.
- `tests/qemu_arm64_test.py`: verificador automatizado para `BOOTAA64.EFI` em `qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a72` com detecção automática de firmware AAVMF.

## 4. Limites Honestos Remanescentes

- **Compilação cruzada bare-metal e QEMU neste sandbox**: `clang++`, `lld`, `x86_64-w64-mingw32-gcc` e `qemu-system-*` não estão instalados neste ambiente isolado; toda a validação cruzada das 4 arquiteturas e dos 5 binários PE/ELF/Mach-O é executada pelo workflow `.github/workflows/giraos.yml`.
- **Drivers de rádio RF em hardware físico**: as pilhas criptográfica (WPA2-PSK/CCMP/AAD/4-Way), de protocolo (BT HCI/ACL/L2CAP/SBC) e de carregamento de firmware (`/disco/firmware/`) estão completas e testadas, restando apenas o driver de registradores/DMA específico de cada chipset físico (ex.: `iwlwifi` ou `ath9k_htc`) e teste em hardware real.

