# GiraOS Elite v1.12: fase final dos recursos de sistema "high end"

## 1. Objetivo

A v1.11 deixou cinco pendências declaradas: lupa sem suavização, sem captura por área, histórico da área de transferência só na RAM, luz noturna sem agendamento e sem gravação de tela. A v1.12 fecha as cinco, acrescenta navegação por teclado com anel de foco na central de controle e corrige o corte da central de controle em telas de 768 px.

| Recurso | macOS | Windows 11 | One UI / iPadOS | GiraOS v1.11 | GiraOS v1.12 |
|---|---|---|---|---|---|
| Captura de tela inteira | Cmd+Shift+3 | PrtSc | Botões | Sim | Sim |
| Captura por seleção de área | Cmd+Shift+4 | Win+Shift+S | Recorte | **Não** | **Sim** (mouse, toque ou teclado) |
| Captura de janela | Cmd+Shift+4, Espaço | Alt+PrtSc | Não | Ctrl+Shift+4 | Ctrl+Shift+5, Espaço ou clique na seleção |
| Gravação de tela | Cmd+Shift+5 | Win+Alt+R | Gravador | **Não** | **Sim** (GIF, até 12 s) |
| Luz noturna agendada | Pôr do sol / horário | Pôr do sol / horário | Pôr do sol / horário | **Não** | **Sim** (cálculo solar local) |
| Transição suave da luz noturna | Sim | Sim | Sim | Degrau | **Rampa de 30 min** |
| Lupa suavizada | Sim | Sim | Sim | Vizinho mais próximo | **Bilinear** (configurável) |
| Área de transferência após reiniciar | Não nativo | Fixados persistem | Sim | **Não** | **Fixados persistem** |
| Navegação por teclado com foco visível | Sim | Sim | Parcial | Parcial | **Sim na central de controle** |

## 2. Changelog v1.11 → v1.12

| # | Tipo | Arquivo | Mudança |
|---|---|---|---|
| 1 | Novo | `ui/night_schedule.hpp` | Agenda da luz noturna: modo manual, horário fixo (passo de 15 min) e do pôr ao nascer do sol. Cálculo solar NOAA simplificado com `acos` por Newton (o kmath não tinha), noite e dia polares, rampa linear de 30 min, "ligar/desligar até a próxima borda" |
| 2 | Novo | `ui/screen_rec.hpp` | Gravador de tela em GIF89a: redução por média de caixa s×s (s = teto(max/640)), 10 quadros/s, atraso real por quadro, limite de 120 quadros com parada automática e gravação em `Vídeos/Gravações` |
| 3 | Alterado | `ui/display_fx.hpp`, `ui/compositor.hpp` | Lupa bilinear em inteiros (R e B na mesma palavra, máscara 0x00FF00FF), ativada por padrão. `set_zoom_smooth` e `lupa suave/nitida` |
| 4 | Alterado | `ui/screenshot.hpp` | `save_named` genérico (PNG e GIF), nome com prefixo e extensão configuráveis |
| 5 | Alterado | `ui/clip_history.hpp` | `serialize`/`parse` dos itens fixados em `/disco/uso/area_transferencia.dat`. Itens não fixados nunca vão ao disco (senhas copiadas). Leitura tolerante a arquivo truncado ou corrompido |
| 6 | Alterado | `ui/desktop.hpp` | Seleção de área: Ctrl+Shift+4 e Win+Shift+S, arrastar, clique sem arrastar = janela sob o ponteiro, Enter = tela inteira, Espaço = janela em foco, setas e Shift+setas pelo teclado, Tab confirma, Esc cancela. Win+Alt+R grava. Ctrl+Shift+5 captura a janela em foco. Agenda verificada a cada segundo. Central de controle com Tab, setas, Enter e Espaço |
| 7 | Interface | `ui/desktop_render.hpp` | Moldura da seleção (escurece fora, alças nos cantos, tamanho W × H, mira com coordenadas e dica no topo); indicador vermelho de gravação com cronômetro na barra de menus (clique para parar); 12 mosaicos (entram "Gravar tela" e "Capturar área"); mosaico da luz noturna mostra "Liga às 22:00 · agenda"; anel de foco de 2 px; ajuda F1 atualizada |
| 8 | Corrigido | `ui/desktop_render.hpp` | **Defeito:** com 12 mosaicos a central de controle passava de 768 px e cortava a faixa de papéis de parede. Em telas com menos de 900 px lógicos, os mosaicos ficam com 46 px e espaço de 6 px |
| 9 | Terminal | `ui/shell.hpp` | `captura area`, `gravar`, `lupa [suave\|nitida]`, `luz agendar HH:MM HH:MM`, `luz sol [lat lon]`, `luz manual`, `luz status` (mostra a agenda e o nascer e o pôr do sol) |
| 10 | Persistência | `include/boot_info.hpp`, `kernel/system.hpp` | `PersistedSettings` v7: modo, início, fim, latitude, longitude (int16 em dois bytes) e lupa suave nos 7 bytes que estavam reservados. Continua com 32 bytes; v6 e anteriores carregam os padrões (Rio de Janeiro, 22:00 a 07:00) |
| 11 | Biblioteca | `include/types.hpp` | `kstd::cat_i64` (negativos e INT64_MIN sem estouro) |
| 12 | Testes | `tests/v112_tests.hpp`, `tests/v111_tests.hpp` | Grupo unitário `v112` e cenário na vitrine. O teste da v1.11 de captura de janela passou para Ctrl+Shift+5 |

## 3. Matemática

### 3.1 Posição do sol

Com \(n\) o dia do ano e \(B = 2\pi(n-81)/365\):

\[ \text{EoT} = 9{,}87\,\sin 2B - 7{,}53\,\cos B - 1{,}5\,\sin B \quad \text{(minutos)} \]
\[ \delta = 23{,}44^\circ \sin B \]
\[ \cos H = \frac{\sin(-0{,}833^\circ) - \sin\varphi\,\sin\delta}{\cos\varphi\,\cos\delta} \]
\[ t_{\text{meio-dia}} = 720 - 4\lambda - \text{EoT} + \text{fuso}, \qquad t_{\text{nascer}} = t_{\text{meio-dia}} - 4H, \qquad t_{\text{pôr}} = t_{\text{meio-dia}} + 4H \]

O termo \(-0{,}833^\circ\) soma a refração atmosférica (34') e o raio do disco solar (16'). Se \(\cos H > 1\) o sol não nasce (noite polar: a luz fica ligada o dia todo); se \(\cos H < -1\) não se põe (dia polar: não há noite).

**Resultados medidos contra tabelas publicadas:** Rio de Janeiro em 05/12 deu nascer 05:00 e pôr 18:29 (tabela: 05:04 e 18:28); Londres em 21/06 deu 04:43 e 21:21 (tabela: 04:43 e 21:21). O teste aceita até 6 min. O desvio vem da equação do tempo simplificada e de a declinação ser aproximada por um seno.

### 3.2 acos por Newton

O kmath não tem `acos`. Resolvo \(f(t) = \cos t - x = 0\) em \([0, \pi]\):

\[ t_{k+1} = t_k + \frac{\cos t_k - x}{\sin t_k}, \qquad t_0 = \frac{\pi}{2} - x - \frac{x^3}{6} \]

O chute vem da série de \(\arcsin\). Em \(x = \pm 1\) a derivada zera, então os extremos são devolvidos direto. Medido: \(|\cos(\operatorname{acos} x) - x| < 10^{-9}\) em 286 pontos de \([-1, 1]\).

### 3.3 Rampa da agenda

Para a janela \([a, b)\) em minutos (podendo atravessar a meia-noite), com \(L = (b - a) \bmod 1440\), \(s = (t - a) \bmod 1440\) e \(u = L - s\):

\[ f(t) = \begin{cases} 0 & s \ge L \\ 256 \cdot \min\!\left(1, \tfrac{s}{F}, \tfrac{u}{F}\right) & \text{caso contrário} \end{cases}, \qquad F = \min(30, L/2) \]

A intensidade aplicada é \(\lfloor (I \cdot f + 128) / 256 \rfloor\).

**Teorema.** \(f\) é contínua por partes, nunca passa de 256 e é monótona não decrescente nos primeiros \(F\) minutos. Prova: \(s/F\) cresce com \(s\); \(u/F\) só limita quando \(u < F\), o que exige \(s > L - F \ge F\). Logo, para \(s < F\), \(f = 256\,s/F\). O teste verifica a monotonicidade minuto a minuto, \(f(22{:}15) = 128\) e \(f(06{:}45) = 128\) na janela 22:00 a 07:00.

### 3.4 Interpolação bilinear em inteiros

\[ \operatorname{lerp}(a, b, f) = \left\lfloor \frac{a\,(256 - f) + b\,f}{256} \right\rfloor, \qquad f \in [0, 256) \]
\[ \operatorname{bilinear} = \operatorname{lerp}(\operatorname{lerp}(p_{00}, p_{10}, f_x), \operatorname{lerp}(p_{01}, p_{11}, f_x), f_y) \]

**Teorema (sem vazamento entre canais).** Com R e B isolados por `0x00FF00FF` e processados numa mesma palavra de 32 bits, cada faixa de 16 bits recebe no máximo \(255 \cdot (256 - f) + 255 \cdot f = 65280 < 65536\). Logo não há transporte de B para G nem de R para o canal alfa. O teste confirma \(\operatorname{lerp}(\text{magenta}, \text{magenta}, f) = \text{magenta}\) e \(\operatorname{lerp}(\text{preto}, \text{branco}, 128) = 127\) em cada canal.

### 3.5 Redução da gravação

\[ s = \left\lceil \frac{\max(L, A)}{640} \right\rceil, \qquad L' = \lfloor L/s \rfloor, \quad A' = \lfloor A/s \rfloor \]

Cada pixel de saída é a média arredondada dos \(s^2\) pixels de origem: \(\lfloor (\sum c + s^2/2) / s^2 \rfloor\). Como \(L' \le 640\) sempre que \(L \le 640\,s\), a saída nunca passa do limite de 1024 do codificador. Em 1366×768 a escala é 3 e a saída 455×256. Em 4K a escala é 6 e a saída 640×360.

O atraso de cada quadro do GIF é o tempo real até o quadro seguinte. Por isso o quadro só é escrito quando o próximo chega, e o último usa o tempo até a parada.

### 3.6 Formato da área de transferência

```
GCLIP1\n
<bytes em decimal>\n<texto>\n      (repetido, do mais antigo ao mais novo)
```

O leitor para no primeiro registro inválido: sem dígitos, mais de 6 dígitos, comprimento zero ou acima de 8 KB, ou falta do `\n` final. Ele nunca lê além de `n`. O teste trunca o arquivo em todas as posições e lê 300 arquivos aleatórios sob AddressSanitizer.

## 4. Verificação

| Suíte | Resultado | Observação |
|---|---|---|
| `unit v112` (agenda da luz noturna, NOAA, gravador, bilinear, histórico) | 18 aprovadas / 0 falhas | Rio: nascer 5:00, pôr 18:29; Londres: 4:43 / 21:21 |
| `unit v111` | 18 / 0 | sem regressão |
| `unit v19` | 96 / 0 | sem regressão |
| `showcase 1366x768` (vitrine completa) | 289 / 2 | as 2 falhas são de TLS e exigem servidor OpenSSL externo (ambiente) |
| `scenario 1366x768` | 56 / 2 | 2 falhas PE herdadas da base v1.8 |
| `build.sh` (x86_64, ARM64, RISC-V, `-Werror`) | sem avisos | `BOOTX64.EFI` 6,47 MB |

Medições: gravação de 8 quadros em 455×256 (264 KB GIF); agenda 10:00–11:00 com intensidade efetiva 32; lupa 4× com 512 cores distintas no modo suave contra 199 no nítido.

Defeito corrigido durante a verificação: com 12 tiles, a central de controle em 1366×768 cortava a faixa de papéis de parede; agora usa tiles compactos (altura 46, espaço 6) quando a tela tem menos de 900 px de altura. O teste de seleção de área também ficou estável (espera de 300 ms e tolerância de 3 px).

## 5. Limites desta rodada

- A gravação é em GIF (paleta de 256 cores por quadro, sem áudio). Vídeo H.264 ou MP4 com som exigiria um codificador de vídeo, que o GiraOS ainda não tem.
- A gravação cobre a tela inteira. Gravar só uma área ou uma janela fica para a próxima rodada; a seleção de área já existe.
- A localização do pôr do sol é manual (`luz sol lat lon`, padrão Rio de Janeiro), porque não há GPS nem geolocalização por Wi-Fi.
- O anel de foco por teclado cobre a central de controle, o Win+V, a busca, o Alt+Tab e os menus. Ainda não percorre os controles dentro de todas as janelas de apps.
- Continua sem leitor de tela com voz (TTS).
- Continuam valendo os limites anteriores: sem Wi-Fi, Bluetooth nem TV digital nativos; a versão ARM64 não inicia no QEMU; não houve teste em hardware real.

## 6. Próximos passos sugeridos

1. Gravar só a área selecionada (reaproveitando a seleção) e mostrar uma miniatura flutuante depois da captura, como no macOS.
2. Leitor de tela: síntese de voz por formantes sobre o mixer de áudio que já existe.
3. Anel de foco em todos os controles dos apps (Ajustes, Arquivos).
4. Agendar o modo escuro com a mesma agenda solar.
5. Investigar o ARM64 no QEMU (o ponto de entrada do UEFI AArch64).

