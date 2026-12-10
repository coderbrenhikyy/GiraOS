# Etapa 80 — Validação de Wi-Fi e Bluetooth no Dell Inspiron 15 5558

> **STATUS DESTE ROTEIRO:** escrito e revisado por leitura. **Nada aqui foi executado em hardware
> real.** Cada passo marcado como `[ ]` precisa de log do dono da máquina para virar evidência.
> Até lá, o scorecard mantém o eixo "Hardware Real" no teto sem silício.

## 0. O que já está verificado em host (sem hardware)

| Área | Como foi verificado | Resultado |
|---|---|---|
| Wi-Fi QCA9565 (driver, máquina de estados, DHCP, cofre de redes) | `make test-wifi-bt` (suíte do rádio, ponto de acesso simulado `tests/fake_ap.hpp`) | 367/367, ASan+UBSan |
| WPA2-PSK (4-Way, MIC HMAC-SHA1, CCMP) | suíte do rádio + vetores | OK em host |
| WPA3-SAE (commit/confirm H2E P-256, PMK/KCK/PTK, MIC CMAC) | `make test-wpa3` (44/44) e `make wpa3-vectors-check` (vetores do script Python independente) | OK em host |
| Bluetooth (SSP, A2DP, pilha AR3012 contra transporte simulado) | `make test-wifi-bt` (suíte BT) | 547/547 |
| WPS enrollee (PIN e PBC, DH grupo 5, KDF, E-Hash, KWA) | `make test-wps` (83/83, vetores Python) | OK em host |
| Lint freestanding (headers novos) | `make freestanding-lint` | verde |

**Isto NÃO prova:** que o adaptador real associa com um roteador real; que o firmware carrega no
AR3012 do seu notebook; que WPA3 ou WPS funcionam com o seu roteador.

## 1. Regra de segurança

- O coletor de inventário é **somente leitura**. Ele não altera configuração, não instala nada e não usa internet.
- O carregamento de firmware do Bluetooth **escreve na RAM do adaptador USB**, não na bateria, no EC ou na flash
  do notebook. Ainda assim, o roteiro 60 (bateria/EC) continua valendo: **nunca** grave em `0x09`, `0x0B`, EC ou `MSR 0x1FC`.
- Não rode os passos de Wi-Fi/BT em uma máquina de produção sem backup. Use o notebook de teste.

## 2. Pré-requisitos

1. Live USB do GiraOS gravada com a imagem validada no passo 20 (`tools/runbook/20-qemu-x86.sh`) e com log de boot salvo.
2. Dell Inspiron 15 5558 ligado na fonte.
3. Roteador de teste com três redes (anote SSID, senha, canal e modo de segurança):
   - uma WPA2-PSK (`Casa-GiraOS`, por exemplo);
   - uma WPA3-SAE, **ou** modo misto WPA2/WPA3 (anote qual é; o modo misto ainda usa o caminho WPA2);
   - uma aberta (opcional, para o caso sem senha).
4. Um celular ou fone Bluetooth para parear (com modo de pareamento ativo).

## 3. Identificação do hardware (antes de tudo)

Confirme que a máquina é a esperada. Os IDs abaixo vêm do pre-boot do próprio notebook:

| Componente | Identificador esperado | Onde conferir |
|---|---|---|
| Wi-Fi | `PCI\VEN_168C&DEV_0036&SUBSYS_020E1028&REV_01` (QCA9565) | Gerenciador de dispositivos ou coletor |
| Ethernet | `PCI\VEN_10EC&DEV_8136` (RTL810xE) | coletor |
| Bluetooth | USB Atheros AR3012 (`0CF3:3004`, ou `0CF3:E005` / `0CF3:311D`) | coletor |
| GPU | Intel HD 5500 | coletor |

Se o Wi-Fi aparecer com outro ID, **pare**: o driver QCA9565 não foi escrito para ele.

## 4. Coleta somente leitura (Windows, antes de bootar a live USB)

1. Copie `tools/inventario/Coletar-Hardware-GiraOS.ps1` para o notebook.
2. Abra o PowerShell na pasta do script e rode `powershell -ExecutionPolicy Bypass -File .\Coletar-Hardware-GiraOS.ps1`.
3. Guarde o `GiraOS-Inventario-<data>.txt` gerado. Ele também lista as redes ao redor (gabarito para comparar com o scanner do GiraOS).

> **NOTA:** o coletor **não foi executado** no ambiente de desenvolvimento (sem Windows/PowerShell).
> A primeira execução real é a validação dele. Se a saída estiver vazia ou com erro, abra um
> relatório com o texto do erro em vez de corrigir sem log.

## 5. Wi-Fi no GiraOS (live USB)

Para cada passo, anote o **resultado literal** que aparece na tela e a linha correspondente do log serial.

- [ ] **5.1 Detecção.** O painel Wi-Fi (ícone de rede na barra) mostra o estado do driver QCA9565 e não mostra
  "sem adaptador". Log: linha de inicialização do driver com `168C:0036`.
- [ ] **5.2 Varredura.** Clique em "Atualizar". As redes do roteador aparecem com sinal (dBm), canal e segurança corretos.
  Compare com o gabarito do coletor: nome, canal e segurança devem bater.
- [ ] **5.3 WPA2.** Conecte à rede WPA2 com a senha. Esperado: estado "conectado", IP por DHCP, e o link
  aparece como WPA2 no painel.
- [ ] **5.4 Conexão automática.** Salve a rede com "conexão automática" marcada, desconecte e desligue e ligue o rádio. Esperado: reconecta sem pedir a senha de novo.
- [ ] **5.5 Senha errada.** Digite uma senha errada numa rede WPA2. Esperado: mensagem de senha incorreta, sem travar a interface.
- [ ] **5.6 WPA3-SAE.** Conecte à rede WPA3 (ou misto, com a nota abaixo). Esperado: conecta e o painel mostra WPA3.
  **Se o roteador for misto WPA2/WPA3, o GiraOS usa o caminho WPA2. Registre qual caminho foi usado.**
- [ ] **5.7 Desconectar.** O botão "Desconectar" leva ao estado sem IP e o sinal some do painel de conectado.
- [ ] **5.8 Modo avião.** Com a rede conectada, ative o modo avião. Esperado: a conexão cai, não há IP, e uma tentativa de reconexão falha sem travar a interface.

Critério de **PARADA**: se o driver travar a máquina, apareça `#GP`/`#PF` no serial, ou o log mostrar
"WPA3-SAE" em uma rede que não é WPA3, pare e envie o log serial completo.

## 6. WPS (PBC e PIN) — integrado, **não validado com roteador real**

O enrollee WPS está ligado ao driver (`connect_wps`) e à tela Wi-Fi (caixa de senha da rede: "WPS · botão" e
"WPS · PIN"). Só foi exercitado contra o Registrar simulado do repositório. **Este runbook é o primeiro teste real.**
Pré-requisito: o QCA9565 precisa de transporte de rádio real (o anel de DMA ainda não existe); sem ele, nada abaixo
roda no Dell e o resultado correto é "adaptador sem transporte de rádio".

- [ ] **6.1 PBC.** Ative o WPS por botão no roteador. Na tela Wi-Fi toque na rede e escolha "WPS · botão" dentro da
  janela de ~2 min do roteador. Esperado: conecta e a rede fica salva. Se falhar, anote a mensagem exibida e o log serial.
- [ ] **6.2 PIN do roteador.** Digite o PIN impresso na etiqueta (8 dígitos) no campo e toque em "WPS · PIN".
  Esperado: conecta. Roteadores com WPS-PIN desligado, com bloqueio por tentativas ou que exigem PIN gerado por
  eles devem falhar com "O WPS não foi concluído": isso **não** é, por si só, defeito do GiraOS — registre o modelo.
- [ ] **6.2b PIN gerado pelo GiraOS.** Toque em "Gerar PIN": o PIN de 8 dígitos aparece na mensagem. No roteador use "adicionar aparelho por PIN" e digite-o. Esperado: conecta. Cada toque gera um PIN novo.
- [ ] **6.3 Segurança.** O PIN nunca deve aparecer no log serial nem na mensagem de erro. Confirme no log.

- [ ] **6.4 Rede oculta.** Com um roteador que não anuncia o nome (SSID oculto): toque em "Outra rede (oculta)…", digite o nome exato, Enter, a senha, e "Conectar". Esperado: conecta (WPA2) e fica salva; com senha errada, mensagem de falha sem exibir a senha.

## 7. Bluetooth no GiraOS (live USB)

- [ ] **7.1 Detecção.** O painel Bluetooth mostra o adaptador AR3012 (USB `0CF3:3004`, ou os outros dois IDs).
- [ ] **7.2 Carregamento de firmware.** O driver carrega o firmware pelo caminho ath3k. Log: linha de
  inicialização do HCI. **Escreve apenas na RAM do adaptador.**
- [ ] **7.3 Varredura e pareamento.** O celular aparece como visível. Ao parear, aparece a confirmação SSP
  (Confirmar/Recusar) e, ao confirmar, o dispositivo passa a "pareado".
- [ ] **7.4 Conectado e desconectar.** O dispositivo pareado aparece como conectado; "Desconectar" o tira da lista de conectados sem apagar o pareamento.
- [ ] **7.5 Remover.** "Remover" apaga o pareamento; o próximo pareamento pede confirmação de novo.

Critério de **PARADA**: falha de carregamento de firmware repetida, travamento do USB ou perda de energia do
notebook durante o carregamento. Desligue, remova o adaptador e colete o log.

## 8. Registro de evidência

Para cada item marcado `[ ]` acima, registre:

- data e hora;
- versão do GiraOS (`CHANGELOG.md`, topo);
- resultado literal;
- o log serial correspondente (arquivo anexado, não resumido).

Sem esse registro o item **não** conta como validado, e o scorecard não sobe.

## 9. Limites conhecidos (o que este roteiro não cobre)

- Interoperabilidade com roteadores reais: **não validada** em nenhuma das redes (WPA2, WPA3, misto). O SAE interopera com o `sae.c` do hostap (harness em `tests/interop/`), o que não substitui um roteador.
- WPA3 com PMF obrigatório: o GiraOS anuncia proteção de quadros de gerenciamento, mas **não implementa** os
  quadros protegidos. Redes que exigem PMF podem recusar a conexão.
- WPS: ligado ao driver e à UI (botão, PIN do roteador, PIN gerado pelo GiraOS), mas só provado contra Registrar simulado.
- Constante-tempo: a exponenciação do WPS (DH) **não é de tempo constante**; a exposição é um risco local, não mitigado.
- DMA do QCA9565: o anel de DMA **não está implementado**; sem ele o rádio real não transmite nem recebe.
  Os passos 5.x só funcionarão quando isso estiver pronto. Hoje, a validação em hardware é
  de detecção e de carregamento, não de tráfego.
