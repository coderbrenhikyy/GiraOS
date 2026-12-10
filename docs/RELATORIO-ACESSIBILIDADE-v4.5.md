# Relatório — Acessibilidade e Wi-Fi/Bluetooth (GiraOS Elite v4.5.0, frente a11y)

Data: 2026-12-09. Ambiente: sandbox Linux, 2 núcleos; g++ 15 (ASan+UBSan, `-Wall -Wextra -Werror`) no simulador de host; clang 21 + lld (4 arquiteturas UEFI, `-Werror`), MinGW-w64 (Setup.exe), QEMU 10.2.1 TCG com OVMF/AAVMF, Wine 10. Nenhum teste em hardware físico.

## Resultado

| Verificação | Comando | Resultado literal |
|---|---|---|
| A11y 640×480 | `./build/host/giraos_sim a11y build/a11y 640 480 build/fixtures` | `41 verificacoes aprovadas, 0 falhas` |
| A11y 1280×720 | `... a11y build/a11y 1280 720 ...` | `43 verificacoes aprovadas, 0 falhas` |
| A11y 1366×768 | `... a11y build/a11y 1366 768 ...` | `43 verificacoes aprovadas, 0 falhas` |
| A11y 1920×1080 | `... a11y build/a11y 1920 1080 ...` | `45 verificacoes aprovadas, 0 falhas` |
| A11y 2560×1440 | `... a11y build/a11y 2560 1440 ...` | `47 verificacoes aprovadas, 0 falhas` |
| Narrador no QEMU (boot UEFI real, só teclado) | `python3 tests/qemu_a11y_test.py` | `14 verificacoes a11y QEMU, 0 falhas` (x86_64 e ARM64) |
| Suíte unitária completa (ASan+UBSan) | `./build/host/giraos_sim unit build/fixtures` | `3537 verificacoes aprovadas, 0 falhas` (linha de base: 3511 ok, 5 falhas) |
| Cenários 640×480 / 1366×768 / 1920×1080 / 3840×2160 | `giraos_sim scenario ...` | `58 verificacoes aprovadas, 0 falhas` em cada |
| Vitrine 1280×720 (todos os apps) | `giraos_sim showcase build/vitrine 1280 720` | `315 verificacoes aprovadas, 0 falhas` |
| Exportações conferidas por decodificadores independentes | `tests/check_exports.py` | todas `[OK]` (Pillow, wave, ffmpeg bit a bit) |
| Wi-Fi rádio / Bluetooth / redes salvas (testes avulsos ASan) | `tests/wifi_bt_*_tests.hpp` | `332 ok, 0 falhas` · `547 ok, 0 falharam` · `PASS=232 FAIL=0` |
| Suíte mestre v4 | `tests/v4_master_test.cpp` | `PASS=90 FAIL=0` |
| Design lint | `python3 tools/design_lint.py` | `PASS ... WCAG AA min=5.21:1 ...` |
| Build 4 arquiteturas + instalador | `bash build.sh` | `=== Compilacao concluida sem avisos (-Werror) ===` |
| Núcleo no QEMU (regressão) | `python3 tests/qemu_kernel_test.py` | `61 verificacoes, 0 falhas` (x86_64 e ARM64) |
| Instalador no Wine | `wine build/windows/GiraOS-Setup.exe --autoteste` | `TUDO OK (0 falha(s))` |

## 1. Navegação 100% teclado (meta: nota 5)

Teste `tests/a11y_tests.hpp` (modo `a11y` do simulador). Para **cada um dos 31 apps**: abre a janela, Ctrl+F6 leva o foco para dentro, Tab percorre até dar a volta, Shift+Tab volta pelo mesmo caminho, Esc devolve o foco. Falha se algum HotRect do app (área clicável registrada pelo widget) não for alcançado ou se houver armadilha de foco.

Log literal (1280×720):

```
[diag] teclado Configurações controles= 35 alcancados= 35 ciclo=sim volta=sim esc=sim
[diag] teclado Revela         controles= 68 alcancados= 68 ciclo=sim volta=sim esc=sim
[diag] teclado Forma 3D       controles= 62 alcancados= 62 ciclo=sim volta=sim esc=sim
[diag] teclado Estúdio       controles= 47 alcancados= 47 ciclo=sim volta=sim esc=sim
[diag] 100% teclado: 31 de 31 apps, 610 controles no total, areas clicaveis em uso 37 de 2048
```

Em 640×480: `31 de 31 apps, 463 controles`; 1366×768: `618`; 1920×1080 e 2560×1440: `635`.

Sobre o dado de partida "709 de 2048": era a soma de todas as áreas clicáveis do quadro (barra, dock, várias janelas abertas). O teste novo mede por app, com uma janela focada de cada vez; "37 de 2048" é o que fica registrado no quadro final (Configurações + barra). Os arrays do teste foram dimensionados para 2048, então nenhuma área é descartada.

Correções feitas para chegar a 100%: escopo de foco por janela (Ctrl+F6), foco em popups e menus, `hit_at` público para o teste, e nomes em controles que não tinham rótulo.

## 2. Árvore de acessibilidade + Narrador (meta: nota 7)

`ui/a11y.hpp` monta a árvore a partir dos widgets: cada nó tem papel (janela, botão, interruptor, guia, deslizante), nome, estado (ativo, selecionado, ligado/desligado), valor (deslizante 0..1000) e pai/filhos. O Desktop expõe a árvore (`a11y_tree()`), e o Narrador fala **a descrição do nó focado da árvore** (`describe_hot` usa a mesma árvore, sem strings soltas). Controle sem rótulo herda o texto visível desenhado dentro dele; se não houver nenhum, recebe um nome de reserva pelo tipo, e o teste falha se sobrar algum sem nome.

Log literal (1280×720):

```
[diag] arvore: 29 nos (1 janelas, 27 controles, 3 interruptores, 0 sem rotulo proprio), valida=1
[diag] no focado: 'Minimizar, botão' (pai 'Configurações') · Narrador: 'Minimizar, botão'
```

**Prova em emulador (Gate N2).** Cada fala do Narrador agora também sai na serial como `[narrador] ...`. `tests/qemu_a11y_test.py` faz boot UEFI real no QEMU (OVMF x86_64 e AAVMF ARM64) e usa só teclado (sendkey): Enter na tela de bloqueio, Win+Ctrl+Enter liga o Narrador, F10 abre o Iniciar, digita "configura" e Enter, Ctrl+F6, Tab ×6, Shift+Tab ×2, Esc, Win+Ctrl+Enter desliga. Serial literal (idêntica nas duas arquiteturas):

```
[narrador] Narrador ligado. Tab percorre os controles, Enter ativa.
[narrador] Menu Iniciar
[narrador] Configurações, janela
[narrador] Minimizar, botão
[narrador] Maximizar, botão
[narrador] Fechar, botão
[narrador] Conta: Administrador, botão
[narrador] Buscar configurações…, botão
[narrador] Personalização, guia, selecionada
[narrador] Sistema, guia
[narrador] Personalização, guia, selecionada
[narrador] Buscar configurações…, botão
[narrador] Narrador desligado
  [OK] QEMU x86_64: so pelo teclado, o foco percorre >= 6 controles nomeados (nome, papel) (8 distintos)
  [OK] QEMU x86_64: Shift+Tab volta pelos mesmos controles (sem armadilha de foco)
  [OK] QEMU arm64: so pelo teclado, o foco percorre >= 6 controles nomeados (nome, papel) (8 distintos)
14 verificacoes a11y QEMU, 0 falhas
```

O QEMU achou um defeito que o host não mostrava: o botão de conta era lido como "AD" (iniciais do avatar). Agora é "Conta: Administrador".

## 3. Escala de texto 100/125/150/200% (meta: nota 6)

Para cada escala, o teste abre os 31 apps e audita **todo rótulo de botão e guia** (falha se o texto não couber e for cortado) e **toda sobreposição entre controles** (falha se dois controles se cruzam sem um conter o outro). A escala segue a regra do Windows: só fica disponível se a área lógica resultante tiver pelo menos 1024×576. Pedir uma escala acima disso fica limitado à maior disponível, e o teste verifica esse limite.

Log literal:

```
1920x1080 [diag] escala 100%: 31 apps, rotulos de controle cortados=0, controles sobrepostos=0
1920x1080 [diag] escala 125%: 31 apps, rotulos de controle cortados=0, controles sobrepostos=0
1920x1080 [diag] escala 150%: 31 apps, rotulos de controle cortados=0, controles sobrepostos=0
1920x1080 [diag] escala 200%: indisponivel em 1920x1080 (area logica 960x540 < 1024x576) -> fica em 150%
2560x1440 [diag] escala 200%: 31 apps, rotulos de controle cortados=0, controles sobrepostos=0
```

Defeitos reais achados e corrigidos (antes da correção o teste falhava):
- 640×480: 15 itens da navegação compacta de Configurações sem nome; sobreposições no Revela e no Estúdio; "Modelos e precisão" (Clima) e "Exportar" (Contatos) cortados.
- 150% em 1920×1080: no Instalador, o cartão do Gaspar invadia o rodapé "Continuar" (modo compacto quando a janela é baixa); "Multicam" (Editor de Vídeo) e "Estroboscópio" (Lanterna) cortados (abas e modos passam a quebrar em linhas).
- Layouts responsivos: barra do Desenho em 2 linhas, botões do Jogo e do Lume, abas do inspetor do Editor de Vídeo, modo estreito do Estúdio ("Painel"/"Editor") e modo baixo do Revela ("Ajustes"/"Visor").
- O botão primeiro tira o ícone e depois desce a fonte (`Type::caption_med`) antes de cortar.
- Os mascotes flutuantes do Instalador (o ganso e os bilhetes) ficam por cima do layout de propósito. Eles foram marcados `HSTATE_FLOATING`, ganharam nome e seguem alcançáveis por teclado, mas ficam fora só da auditoria de sobreposição.

## 4. Preferências em Ajustes (alto contraste, movimento reduzido, tamanho de texto)

```
[diag] Alto contraste: antes=desligado depois=ligado, filtro=3, Narrador 'ligado', arvore 'Alto contraste, interruptor, ligado'
[diag] movimento: com animacao x=965->918; reduzido x=918 no 1o quadro
```

O teste verifica que o alto contraste muda de fato os pixels da tela, que "Reduzir movimento" (novo interruptor, controle 137) mostra o aviso já na posição final e abre o Iniciar sem animação, e que o tamanho de texto escolhido vira a escala real da interface.

## 5. Notificação "Bem-vindo…" cortada

Causa real: o aviso quebra em até 3 linhas, mas a animação de entrada parava no meio do deslize, porque a cena não era redesenhada durante a animação. O aviso ficava 47 px para fora da borda direita. Agora a cena fica "suja" enquanto o aviso desliza, e o texto quebra dentro do retângulo. Asserção nova: retângulo dentro da tela, altura ≥ necessária, sem reticências.

```
640x480   [diag] toast: valido=1 cabe=1 linhas=2 ret=278,40 350x76 (precisa h=76) titulo 242/276 px
1280x720  [diag] toast: valido=1 cabe=1 linhas=2 ret=918,40 350x76 (precisa h=76) titulo 242/276 px
2560x1440 [diag] toast: valido=1 cabe=1 linhas=2 ret=2017,60 525x114 (precisa h=114) titulo 372/414 px
```

## 6. Wi-Fi e Bluetooth como no Windows/macOS

Painel Wi-Fi: redes disponíveis reais ouvidas pelo driver (beacons 802.11 parseados), segurança de cada uma (WPA2, WPA antiga, aberta, WPA3), intensidade do sinal, rede conectada com IP e botão **Desconectar**, **Redes conhecidas** com "Auto: sim/não" e Esquecer, senha com mostrar/ocultar, conexão sem travar a interface e **conexão automática** a redes conhecidas quando voltam ao alcance. Bluetooth: busca, pareamento SSP com código Confirmar/Recusar, Meus dispositivos e Remover.

O teste fala com o driver real do QCA9565 (`net/wifi_qca95xx_pcie.hpp`) por meio de um ponto de acesso simulado (`tests/fake_ap.hpp`: beacons, autenticação, associação, 4-way handshake WPA2 e DHCP):

```
[diag] rede: Casa-GiraOS    -45 dBm canal 6 seguranca=WPA2
[diag] rede: Predio-WPA     -66 dBm canal 6 seguranca=WPA
[diag] rede: Cafe-Aberto    -71 dBm canal 6 seguranca=aberta
[diag] rede: Vizinho-WPA3   -80 dBm canal 6 seguranca=WPA3
[diag] conexao: clique levou 90 ms (UI segue respondendo), conectado=1 ssid=Casa-GiraOS ip=192.168.1.100
[diag] auto: conectado=1 msg 'Conectado a Casa-GiraOS · IP 192.168.1.100'
[diag] WPA3: msg 'Nao foi possivel conectar: rede WPA3-SAE: SAE nao implementado nesta versao'
```

O teste também verifica: Desconectar envia deauth e não reconecta sozinho; reconectar pela lista de conhecidas sem redigitar a senha; "Auto: não" desliga a conexão automática; rede aberta conecta sem senha; Esquecer remove; Bluetooth com Create Connection no HCI, código 123456 com Confirmar/Recusar, pareado vai para Meus dispositivos, Remover apaga a chave. Capturas em `build/a11y/<res>_wifi_0*.ppm` e `<res>_bt_0*.ppm`.

## Limites honestos

- **Sem hardware físico.** Nada foi testado no Dell Inspiron 5558.
- **Wi-Fi real:** o anel de DMA do QCA9565 (168C:0036) ainda não está implementado. No notebook o driver detecta a placa, mas nenhum quadro de rádio passa, então as redes reais **não aparecem ainda**. Tudo acima foi provado com o driver real falando com um ponto de acesso simulado pelo `RadioTransport`. O QEMU não emula Wi-Fi.
- **Bluetooth real:** a busca depende de HCI Inquiry no controlador real, que alimenta `add_discovered`. No sandbox, os dispositivos vêm do controlador simulado.
- **WPA3-SAE** não está implementado; a interface diz isso claramente em vez de falhar calada.
- **Escala:** 150% só fica disponível a partir de 1536×864 e 200% a partir de 2048×1152 (regra do Windows). No painel do Dell (1366×768) o máximo é 125%.
- Falta i18n/RTL e conformidade WCAG 2.1 AA integral (Nota 8+).
