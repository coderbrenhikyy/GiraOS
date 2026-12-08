# GiraOS Elite v1.11: recursos de sistema "high end" (tela, acessibilidade e produtividade)

## 1. Objetivo e diagnóstico

O pedido da rodada foi aproximar o GiraOS dos sistemas de referência (macOS, Windows 11, Linux/GNOME, Android/One UI e iPadOS) e implementar o que faltava. Antes de codificar, comparei a interface atual com esses sistemas.

| Recurso | macOS | Windows 11 | One UI / iPadOS | GiraOS v1.10 | GiraOS v1.11 |
|---|---|---|---|---|---|
| Busca universal (Spotlight) | Sim | Sim | Sim | Sim | Sim |
| Central de controle | Sim | Sim | Sim | Sim | Sim (10 mosaicos) |
| Alt+Tab / visão de tarefas / áreas virtuais | Sim | Sim | Parcial | Sim | Sim |
| Encaixe de janelas (Snap Layouts) | Parcial | Sim | Tela dividida | Sim | Sim |
| Histórico de notificações | Sim | Sim | Sim | Sim | Sim |
| Não perturbe que guarda os avisos | Sim (Foco) | Sim | Sim | **Não: descartava** | **Sim** |
| Captura de tela do sistema | Cmd+Shift+3/4 | Win+Shift+S | Botões | **Não** | **Sim** |
| Histórico da área de transferência | Não nativo | Win+V | Sim | **Não** | **Sim** |
| Luz noturna (Night Shift) | Sim | Sim | Sim | **Não** | **Sim** |
| Filtros de cor (cinza, inverter, daltonismo) | Sim | Sim | Sim | **Não** | **Sim** |
| Lupa de tela | Sim | Sim | Sim | **Não** | **Sim** |

## 2. Changelog v1.10 → v1.11

| # | Tipo | Arquivo | Mudança |
|---|---|---|---|
| 1 | Novo | `ui/display_fx.hpp` | Pós-processamento de exibição em inteiros Q8: luz noturna (curva do corpo negro), tons de cinza, cores invertidas, alto contraste, correção vermelho/verde (daltonização) e cálculo da origem da lupa |
| 2 | Alterado | `ui/compositor.hpp` | `present()` passa por `present_fx()` quando há efeito ativo. O quadro processado vai para um buffer próprio (`post_`), e o backbuffer fica intacto, com o mesmo diff por linha do shadow. A lupa usa vizinho mais próximo com passo Q16. Novos `set_display_fx`, `set_zoom`, `shown_pixel` e `fx_pending` |
| 3 | Novo | `ui/screenshot.hpp` | Captura de tela em PNG (sem o ponteiro e sem filtros) em `/usuarios/admin/Imagens/Capturas`, com nome no estilo do macOS ("Captura 2026-12-05 às 20.31.07.png"), sufixo -2, -3 para nomes repetidos e cópia em `/disco/imagens/capturas` quando o volume é gravável |
| 4 | Novo | `ui/clip_history.hpp` | Histórico da área de transferência: 12 itens, hash FNV-1a, item repetido sobe para o topo, itens fixados não saem, prévia sem cortar UTF-8 e limite de 8 KB por item |
| 5 | Alterado | `ui/desktop.hpp` | Atalhos: Ctrl+Shift+3 e Win+Shift+S (tela), Ctrl+Shift+4 (janela), Win+V (área de transferência), Win + / Win − / Win+Esc (lupa), Ctrl+Alt+N (luz noturna) e Win+Ctrl+C (filtro). Painel Win+V com teclado (setas, Enter, P fixa, Del remove, L limpa) e mouse. Flash branco de 180 ms na captura |
| 6 | Corrigido | `ui/desktop.hpp` | **Defeito:** com "Não perturbe", os avisos eram descartados e não iam para o histórico. Agora não aparecem na tela, mas ficam guardados, como no Foco do macOS e no One UI |
| 7 | Corrigido (durante a v1.11) | `ui/desktop.hpp` | Mudar a luz noturna ou o filtro pelo terminal só atualizava a tela no próximo movimento do mouse. Agora `tick()` refaz o quadro quando há efeito pendente |
| 8 | Interface | `ui/desktop_render.hpp` | Central de controle com 10 mosaicos (entram Luz noturna, Filtro de cor, Lupa e Captura de tela; "Mostrar FPS" e "Ampliar dock" continuam em Configurações), controle deslizante da intensidade da luz noturna, painel do histórico da área de transferência e ajuda (F1) com os atalhos novos |
| 9 | Terminal | `ui/shell.hpp` | Comandos `captura [janela]`, `luz [0-100\|ligar\|desligar]` e `filtro [nenhum\|cinza\|invertido\|contraste\|deutan]` |
| 10 | Persistência | `include/boot_info.hpp`, `kernel/system.hpp` | `PersistedSettings` versão 6: `night_light` e `color_filter`, gravados na NVRAM com "Salvar ajustes". A estrutura continua com 32 bytes (`static_assert`), e as versões antigas são lidas sem alteração |
| 11 | Testes | `tests/v111_tests.hpp` | Grupo unitário `v111` e cenário na vitrine |

## 3. Matemática

### 3.1 Luz noturna

A intensidade \(s\in[0,100]\) define a temperatura alvo:

\[ T(s) = 6500 - 38\,s \quad (T(0)=6500\ \mathrm{K},\ T(50)=4600\ \mathrm{K},\ T(100)=2700\ \mathrm{K}) \]

Os ganhos dos canais vêm dos pontos de Tanner Helland normalizados por 6500 K, que tem cor \((255,254,250)\):

| T (K) | verde | azul | Q8 (verde, azul) |
|---|---|---|---|
| 6500 | 1,000 | 1,000 | 256, 256 |
| 5500 | 0,929 | 0,896 | 238, 229 |
| 4500 | 0,862 | 0,744 | 221, 190 |
| 3500 | 0,772 | 0,548 | 198, 140 |
| 2700 | 0,665 | 0,348 | 170, 89 |

Entre os pontos \(K_i \le T \le K_{i+1}\), a interpolação é linear e inteira:

\[ g(T) = G_i + \frac{(G_{i+1}-G_i)(T-K_i)}{K_{i+1}-K_i} \]

Cada canal passa por uma tabela de 256 entradas, \(\mathrm{lut}(v) = \lfloor (v\cdot g + 128)/256 \rfloor\). Exemplo: o branco a 2700 K vira \((255,169,89)\), que confere com Helland \((255,169,87)\) dentro do arredondamento.

**Teorema 3.1 (monotonia).** Como \(G\) e \(B\) são crescentes em \(T\), e \(T\) é decrescente em \(s\), os ganhos verde e azul não aumentam com \(s\). Além disso, \(B_i \le G_i\) em todos os pontos, então o azul nunca supera o verde e a cor só esquenta. O teste confere isso para os 101 valores de \(s\).

### 3.2 Filtros de cor

- **Cinza (Rec. 709):** \(Y = (54R + 183G + 19B + 128) \gg 8\). Os pesos 54, 183 e 19 somam 256 e aproximam 0,2126, 0,7152 e 0,0722.
- **Inverter:** \(c' = 255 - c\). É uma involução, \(f(f(c)) = c\).
- **Alto contraste:** \(c' = \mathrm{clamp}(1{,}5\,(c-128) + 128)\), com ponto fixo em 128.
- **Correção vermelho/verde (daltonização):**
  - simulação deuteranope em RGB: \(S = \begin{pmatrix}.625&.375&0\\.7&.3&0\\0&.3&.7\end{pmatrix}\);
  - erro: \(e = c - Sc\);
  - correção: \(c' = c + \begin{pmatrix}0&0&0\\.7&1&0\\.7&0&1\end{pmatrix} e\).

**Teorema 3.2 (cinzas preservados na daltonização).** Cada linha de \(S\) soma 1. Logo, para \(c = (x,x,x)\), \(Sc = c\), \(e = 0\) e \(c' = c\). O teste confere isso para 52 tons de cinza.

### 3.3 Lupa

Com zoom \(z = q/256\) (1,5x, 2x, 3x ou 4x) e ponteiro em \(c\), a origem da janela visível na imagem original é:

\[ o = c - \lfloor c/z \rfloor, \qquad \text{largura visível } v = \lfloor E/z \rfloor \]

O ponto \(c\) aparece na tela em \((c-o)\,z = \lfloor c/z\rfloor z \in (c - z,\ c]\). Ou seja, fica parado sob o ponteiro, com erro menor que 1 pixel da imagem original.

**Teorema 3.3 (a lupa nunca sai da tela).** Como \(0 \le c \le E\), temos \(o = c(1 - 1/z) \ge 0\) e \(o + v \le E(1-1/z) + E/z = E\). O código mantém um limite de segurança para o arredondamento. A amostragem usa passo Q16, \(\text{step} = \lfloor 2^{24}/q \rfloor\), com \(x_{fonte} = o + (x\cdot \text{step}) \gg 16\).

### 3.4 Custo

- **Luz noturna e filtros:** só nas linhas alteradas, com 3 consultas de tabela por pixel (cinza e daltonização somam cerca de 6 multiplicações).
- **Lupa:** quadro inteiro a cada apresentação, \(W\cdot H\) leituras. Em 1366×768 isso dá cerca de 1,05 M pixels. O shadow continua limitando a cópia para a VRAM às faixas alteradas.
- **Memória:** um buffer extra de \(W\cdot H\cdot 4\) bytes (4,2 MB em 1366×768), alocado só no primeiro uso. Sem RAM, a tela aparece sem o efeito, e nunca preta.

### 3.5 Histórico da área de transferência

A detecção de mudança é \(h = \mathrm{FNV1a}_{64}(\text{texto}) \oplus n\). A probabilidade de colisão entre \(k\) textos é \(\approx k^2/2^{65}\), desprezível. O custo é \(O(n)\) por quadro só quando a área de transferência muda de hash, e o texto é percorrido uma vez.

## 4. Verificação

| Suíte | Resultado |
|---|---|
| Unitários v1.11 (filtros, luz noturna, lupa, captura PNG, histórico) | 18 aprovadas, 0 falhas |
| Regressão v1.9/v1.10 (unit v19) | 96 aprovadas, 0 falhas |
| Vitrine completa 1366x768 | 269 aprovadas, 2 falhas (TLS: exigem servidor OpenSSL externo, não é regressão) |
| Cenário 1366x768 | 56 aprovadas, 2 falhas (PE herdadas da base v1.8) |
| build.sh (x86_64, ARM64, RISC-V, host) | sem avisos com -Werror |

Defeito real encontrado e corrigido nesta rodada: mudar o filtro pelo terminal não redesenhava a tela até o próximo evento. Agora o tick consulta `fx_pending()` e força o redesenho.

## 5. Limites desta rodada

- A lupa usa vizinho mais próximo, sem suavização bilinear: fica "pixelada" em 3x e 4x, como a lupa clássica do Windows.
- A captura de área livre (Cmd+Shift+4 com seleção por arraste) não foi implementada; a v1.11 captura a tela inteira ou a janela em foco.
- O histórico da área de transferência fica só na RAM e se perde ao reiniciar, como no Windows sem sincronização.
- A luz noturna não tem agendamento automático (pôr do sol ou horário). É um próximo passo natural, porque o relógio já existe.
- Continuam valendo os limites da v1.10: sem Wi-Fi/Bluetooth nativos, ARM64 sem iniciar no QEMU e sem teste em hardware real.

## 6. Próximos passos sugeridos

1. Agendar a luz noturna (horário fixo e pôr do sol pela latitude).
2. Captura de área por seleção e gravação de tela (já existe o codificador GIF).
3. Lupa bilinear e modo lente (janela flutuante).
4. Leitor de tela (TTS) e navegação completa por teclado com anel de foco visível.
5. Sincronizar a área de transferência com o histórico persistente em `/disco`.

