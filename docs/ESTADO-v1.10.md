# GiraOS Elite v1.10: refinamentos de TV (HLS cifrado e faixa de áudio separada)

## 1. Resumo da versão

A v1.10 fecha as duas maiores lacunas da TV pela Internet que ficaram na v1.9:

1. **HLS cifrado com AES-128** (`#EXT-X-KEY:METHOD=AES-128`), que é o formato usado por boa parte dos canais IPTV abertos e de emissoras que protegem o link sem DRM.
2. **Faixa de áudio separada** (`#EXT-X-MEDIA:TYPE=AUDIO` + `AUDIO="grupo"` no `#EXT-X-STREAM-INF`), em que o vídeo vem sem som e o áudio (por exemplo, "Português") vem em outra lista.

Além disso, canais com **DRM** (SAMPLE-AES, FairPlay, Widevine, PlayReady) agora são recusados com uma mensagem clara, em vez de exibir lixo ou travar.

## 2. Changelog v1.9 → v1.10

| # | Tipo | Arquivo | Mudança |
|---|---|---|---|
| 1 | Novo | `kernel/crypto/aes_cbc.hpp` | `crypto::AesCbcDecryptor`: decifração AES-128-CBC, com caminho AES-NI (`aesdec`/`aesdeclast` e chaves inversas por `aesimc`) e caminho de software (S-box inversa e InvMixColumns fatorado); `pkcs7_unpad`; `hls_iv_from_sequence`; `hls_iv_parse("0x…")` |
| 2 | Alterado | `kernel/media/broadcast.hpp` | Parser de `#EXT-X-KEY` (NONE, AES-128 e DRM marcado como não suportado), de `#EXT-X-MEDIA` (grupo, nome, idioma, URI, DEFAULT e AUTOSELECT) e do `AUDIO=` no STREAM-INF; escolha da faixa: DEFAULT > `pt` > AUTOSELECT > primeira |
| 3 | Alterado | `kernel/media/iptv.hpp` | `KeyLoader` (baixa cada chave uma vez e valida 16 bytes), decifração do segmento no próprio buffer, IV explícito ou implícito, 2.º player de lista e segmentos só para o áudio (TS ou packed ADTS/MP3 com ID3), sincronismo de no máximo 2 segmentos de áudio à frente do vídeo, e falha da faixa de áudio que não derruba o vídeo |
| 4 | Corrigido (durante a v1.10) | `kernel/media/iptv.hpp` | Contadores `decrypted_segments` e `keys_loaded` não eram zerados ao trocar de canal |
| 5 | Corrigido (durante a v1.10) | `kernel/media/iptv.hpp` | Uma chave errada numa lista curta deixava o player em "carregando" para sempre. Agora 2 falhas de PKCS#7 seguidas antes de tocar (ou 3 já tocando, ou o fim da lista) encerram com "segmento cifrado inválido (chave ou IV não conferem)" |
| 6 | Corrigido (teste) | `tests/v19_tests.hpp` | No modo `unit`, o simulador não passava por `hal::init`, então `cpu::detect` não rodava e o AES-NI nunca era exercitado. O teste chama `cpu::detect` explicitamente, e agora os dois caminhos (NI e software) são cobertos |
| 7 | Interface | `ui/apps/app_connect.hpp` | A aba TV mostra "cifrado AES-128" e o nome da faixa de áudio (ex.: "AAC (Português)") |
| 8 | Interface | `ui/shell.hpp` | `tv status` ganhou as linhas "Cifragem" (segmentos decifrados e hardware ou software) e "Faixa de áudio" |
| 9 | Testes | `tests/v19_fixtures.py`, `tests/v19_tests.hpp` | Fixtures `hls_aes` (cifradas pelo OpenSSL), `hls_v` e `hls_a`; 17 verificações novas |
| 10 | Versão | `include/versao.hpp` | `GIRAOS_VERSAO "1.10"` |

## 3. Comparação v1.9 × v1.10

| Recurso | v1.9 | v1.10 |
|---|---|---|
| HLS sem cifra | Sim | Sim |
| HLS AES-128 (chave por URI, IV explícito ou da sequência) | Recusado ("cifrado não suportado") | Sim, com AES-NI no x86-64 e software nas outras arquiteturas |
| Rotação de chave no meio da lista | Não | Sim (cada `#EXT-X-KEY` vale até o próximo; a chave só é baixada de novo se a URI mudar) |
| SAMPLE-AES / FairPlay / Widevine / PlayReady | Mensagem genérica | Mensagem específica de DRM (continua sem suporte, por ser proprietário) |
| Chave errada ou corrompida | Não se aplicava | Detectada pelo PKCS#7; nenhum quadro de lixo é exibido |
| Chave com tamanho errado | Não se aplicava | Recusada ("AES-128 exige 16") |
| Áudio em faixa separada (`EXT-X-MEDIA`) | Vídeo sem som | Áudio tocado da faixa escolhida (prioridade para português) |
| Áudio "packed" (ADTS/MP3 cru com ID3) | Não | Sim, na faixa separada |
| Falha só no áudio | Derrubava o canal | O vídeo continua e a interface mostra o erro do áudio |
| Indicação na interface | — | "cifrado AES-128", nome da faixa e linhas novas no `tv status` |

## 4. Matemática e teoremas novos

### 4.1 Decifração CBC

Com blocos cifrados \(C_1..C_n\) e \(C_0 = IV\):

\[ P_i = D_K(C_i) \oplus C_{i-1} \]

Cada \(P_i\) depende só de \(C_i\) e \(C_{i-1}\). Por isso a decifração é feita no próprio buffer, guardando \(C_i\) antes de sobrescrevê-lo (o IV encadeado é copiado para uma variável local de 16 bytes). Não é preciso um segundo buffer do tamanho do segmento.

**Teorema 4.1 (decifração no lugar).** Seja `prev` o último bloco cifrado lido. Se cada iteração copia \(C_i\) para `tmp`, calcula \(D_K(C_i)\oplus prev\) sobre o buffer e então faz `prev = tmp`, o resultado é idêntico ao da decifração com buffers separados. A prova é por indução em \(i\): a única leitura de \(C_{i-1}\) ocorre por `prev`, que foi salvo antes de ser sobrescrito.

### 4.2 IV do HLS (RFC 8216 §5.2)

Sem o atributo `IV`, o IV é o número de sequência \(s\) do segmento em 128 bits big-endian:

\[ IV = 0^{64} \,\|\, \mathrm{be64}(s) \]

Com `IV=0x…`, os até 32 dígitos hexadecimais são alinhados à direita (zeros à esquerda). Entradas com mais de 32 dígitos ou caracteres não hexadecimais são rejeitadas.

### 4.3 PKCS#7

O último byte \(p\) deve satisfazer \(1 \le p \le 16\), e os \(p\) últimos bytes devem ser todos iguais a \(p\). Com chave errada, \(P_n\) é praticamente uniforme, e a probabilidade de o preenchimento conferir por acaso é:

\[ \Pr[\text{válido}] = \sum_{p=1}^{16} 256^{-p} \approx 2^{-8}\,(1 + 2^{-8} + \dots) \approx 0{,}00392 \]

**Teorema 4.2 (detecção de chave errada).** Com \(k\) segmentos independentes, a probabilidade de nenhuma falha de PKCS#7 é \(\approx 0{,}00392^k\). Com o critério "2 falhas seguidas", a chance de o player continuar mostrando lixo por 2 segmentos é \(<1{,}6\times10^{-5}\). Mesmo nesse caso, o demux TS descarta o conteúdo sem o byte de sincronismo 0x47 a cada 188 bytes (probabilidade \(256^{-m}\) para \(m\) pacotes).

### 4.4 Cifra inversa equivalente (FIPS-197 §5.3.5)

O AES-NI só oferece `aesdec`, que aplica InvShiftRows, InvSubBytes, AddRoundKey e InvMixColumns nessa ordem. Para usá-lo, as chaves das rodadas 1..9 são transformadas:

\[ dk_0 = k_{10},\quad dk_r = \mathrm{InvMixColumns}(k_{10-r})\ (1\le r\le 9),\quad dk_{10} = k_0 \]

As chaves transformadas são calculadas com `aesimc`. Isso vale porque InvMixColumns é linear sobre \(\mathrm{GF}(2^8)\): \(\mathrm{IMC}(x\oplus k) = \mathrm{IMC}(x)\oplus \mathrm{IMC}(k)\).

### 4.5 InvMixColumns fatorado (caminho de software)

A matriz inversa \([0e\ 0b\ 0d\ 09]\) é escrita como a MixColumns direta aplicada depois de um pré-passo:

\[ u = xt(xt(a_0 \oplus a_2)),\quad v = xt(xt(a_1 \oplus a_3)) \]
\[ a_0 \mathrel{\oplus}= u,\ a_1 \mathrel{\oplus}= v,\ a_2 \mathrel{\oplus}= u,\ a_3 \mathrel{\oplus}= v,\ \text{depois MixColumns} \]

Aqui \(xt(x) = (x \ll 1) \oplus (0x1b \cdot [x \ge 0x80])\). O custo é de 4 `xtime` a mais por coluna, contra cerca de 12 pela multiplicação direta. Os vetores FIPS-197 C.1 e SP 800-38A F.2.2 conferem nos dois caminhos.

### 4.6 Sincronismo da faixa de áudio

A faixa de áudio é baixada no máximo 2 segmentos à frente do vídeo (fila de áudio `aq_n_ < AQ-2`). Com segmentos de duração \(d\), o atraso de áudio armazenado fica limitado:

\[ 0 \le t_{áudio} - t_{vídeo} \le 2d \]

A memória de áudio fica limitada a \(2d \cdot 48000 \cdot 4\) bytes (1,5 MB para \(d = 4\) s).

## 5. Verificação

| Suíte | v1.9 | v1.10 |
|---|---|---|
| `unit v19` (ASan + UBSan) | 79 / 0 | 96 / 0 |
| Vetores AES (FIPS-197 C.1, SP 800-38A F.2.2) | — | aprovados, NI e software |
| HLS AES-128 de ponta a ponta (cifrado pelo OpenSSL) | — | aprovado, NI e software |
| QEMU x86-64 USB (UHCI, hub, xHCI BAR alto) | aprovado | aprovado |
| QEMU x86-64 NVMe | aprovado | aprovado |
| QEMU ARM64 | não inicia | continua sem iniciar (pendente) |

## 6. Limites que continuam

- Sem driver de Wi-Fi, Bluetooth ou sintonizador DVB/ISDB-T, porque dependem de firmware proprietário. Rádio e TV funcionam só pela Internet.
- O DRM (SAMPLE-AES, FairPlay, Widevine, PlayReady) é detectado e recusado, e não há como suportá-lo sem licença.
- HEVC, fMP4/CMAF, Opus e HE-AAC SBR não são suportados.
- O ARM64 não inicia no QEMU (`-machine virt`). O caminho AES do ARM64 usa software, porque o ARMv8-AES não pode ser verificado em execução neste ambiente.
- Não houve teste em hardware real.

## 7. Próximos passos sugeridos

1. Depurar o boot ARM64 no QEMU (o UEFI `QEMU_EFI.fd` e a serial PL011 cedo) para validar a ARMv8-AES.
2. Suporte a fMP4/CMAF (`#EXT-X-MAP`), cada vez mais comum em canais HLS novos.
3. Troca de faixa de áudio pela interface (hoje a escolha é automática).
4. Legendas WebVTT (`TYPE=SUBTITLES`).

