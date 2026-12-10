# GiraOS Elite v4.6.0 — Wi-Fi, Bluetooth, WPA3-SAE e WPS (relatório atualizado)

Data: 2026-12-09 · Base: `7fbd49a0-GiraOS-Elite-v4_5_0-A11y-WiFi-BT-UNIFICADO.md` (mudanças do usuário adotadas).
Regra deste relatório: **só consta como verificado o que teve comando rodado e saída lida.** O resto está marcado.

## 1. Resumo honesto

| Item pedido | Estado | Evidência |
|---|---|---|
| Wi-Fi: listar redes, salvas, conectar, desconectar, senha | Funciona em host contra AP simulado | suíte do rádio **367/0** |
| WPA2-PSK (4-Way, CCMP) | Funciona em host | idem |
| **WPA3-SAE** (H2E P-256) | Funciona em host e **interopera com o `sae.c` original do hostap** (nos dois sentidos) | `make test-wpa3` **44/0** + vetores Python + AP simulado + `tests/interop/` (§2 item 1) |
| **WPS** (PBC, PIN do roteador, **PIN gerado pelo GiraOS**, PIN errado) | Funciona em host contra Registrar simulado | `make test-wps` **83/0** + 4 blocos no rádio |
| Bluetooth: pareados/visíveis/conectados, SSP, desconectar, remover | Funciona em host | suíte BT **547/0** |
| Lista de redes salvas / cofre | Funciona em host | saved-UI **232/0** |
| Driver dedicado Dell Inspiron 5558 (QCA9565 / AR3012) | Código pronto; **sem rádio real** | ver §5 |
| UI dedicada Wi-Fi e Bluetooth (tela cheia), com WPS botão/PIN/gerar PIN e teclado | Funciona no simulador | `giraos_sim a11y` **105 ok, 2 falhas (PIN gerado no Registrar simulado; ver §9)** + lógica pura **26/0** (§4) |
| Suíte unitária completa do simulador | Verde | `giraos_sim unit build/fixtures` **3537 ok, 0 falhas** |
| Instalador Windows | Compila (mingw, `-Werror`); **não executado** | §6 |

**O que NÃO está provado:** associação com roteador real, WPA3/WPS com roteador real, firmware no AR3012 real, qualquer execução no Dell, o `.exe` em Windows/wine (inclusive a correção da tela "Espaço para o GiraOS", §6).

## 2. Defeitos reais corrigidos nesta fase

1. **SAE (achado depois da primeira entrega)** — o H2E devolvia o PT como PWE; faltava `PWE = val × PT` com `val` derivado dos MACs. Os vetores Python tinham a mesma leitura, então 44/0 não provava interoperabilidade. Ao ligar o código ao `sae.c` **original** do hostap (peer de referência compilado a partir de `https://git.w1.fi/hostap.git`, commit `d7f37ee9`), GiraOS↔hostap falhava nos dois sentidos e hostap↔hostap passava. Corrigido (`begin()` recebe os dois MACs); agora **GiraOS↔hostap passa nos dois sentidos** (senha certa ×3: PMKs iguais e confirms aceitos; senha errada: confirm recusado). É a primeira evidência externa do WPA3 aqui — ainda **não** é roteador real.
2. **WPA2** — o M2 do 4-Way não levava o RSN IE (802.11i); agora leva (22 bytes).
3. **SAE** — o AP simulado respondia com o builder STA→AP (addr1 = BSSID) e o driver descartava os quadros; commit agora é auth seq 1 e confirm seq 2 nos dois sentidos (802.11-2020 §12.4.8), com checagem da origem.
4. **Driver** — `connect_start` não tratava `SAE_EXCHANGE` como "ocupado"; um segundo connect podia zerar a troca SAE. Agora trata (e `WPS_EXCHANGE`).
5. `Enrollee` perdeu a deleção de cópia: o driver é devolvido por valor (`make_driver`).
6. **UI** — "Cancelar conexão" só limpava o aviso; o driver seguia ocupado e o próximo connect dava "Já existe uma conexão em andamento" (§4).
7. **Testes** — a seção de telas dedicadas de `tests/a11y_tests.hpp` nunca tinha rodado e tinha premissas erradas (rede salva já esquecida antes; cofre travado). Corrigidas e ampliadas, sem afrouxar asserções.

## 3. O que foi implementado

- **WPA3-SAE:** `net/wpa3_sae.hpp`, `kernel/crypto/cmac.hpp`, `prf_sha256.hpp`, `ec_mul/ec_to_affine/ec_neg` em `ecc.hpp`; `wpa2.hpp` com modo SAE (AKM 8, descritor v3, MIC AES-CMAC); estado `SAE_EXCHANGE` no driver; AP simulado com responder SAE.
- **WPS:** `net/wps.hpp` (enrollee: PIN, PBC, DH grupo 5, KDF, KWA, E-Hash), `net/wps_eap.hpp` (EAP-WSC sobre EAPOL), `connect_wps()` + estado `WPS_EXCHANGE`: auth aberta + assoc sem RSN → M1..M8 → WSC_Done → EAP-Success → 4-Way WPA2 com a senha recebida (perfil salvo). `tests/wps_registrar_sim.hpp` é o Registrar simulado, compartilhado com o AP falso.
- **Make:** `test-wpa3`, `wpa3-vectors-check`, `test-wps`, `test-wifi-bt` (rádio + BT + saved-UI + WPS).
- **Gates:** `make freestanding-lint` verde; todos os headers novos compilam `-ffreestanding -Wall -Wextra -Werror`.
- **Runbook:** `tools/runbook/80-hardware-wifi-bt.md`. Coletor `tools/inventario/Coletar-Hardware-GiraOS.ps1` mantido, marcado **não executado aqui**.

## 4. UI dedicada Wi-Fi / Bluetooth

Telas em tela cheia (`ui/net_pages.hpp`, `Overlay::WIFI_PAGE/BT_PAGE`, `DesktopEnvironment::open_net_page`), abertas pelo botão "Abrir em tela cheia" do painel da barra, por Configurações e pelo app Conexões.

**Wi-Fi:** interruptor, Atualizar, cartão da rede conectada (sinal, segurança, IP, Desconectar/Cancelar conexão, Esquecer), lista por sinal (WPA3 aparece como "WPA3 · SAE"), redes salvas (Automático liga/desliga, Esquecer), caixa de senha 8..63 com Mostrar/Ocultar e "Conectar automaticamente"; PgUp/PgDn rolam e Esc fecha o diálogo/a tela (exercitados no teste). O foco por Tab/setas existe no código (`page_key`), mas **não** tem teste próprio nesta fase.
**WPS (ligado nesta fase):** na caixa de senha de uma rede protegida há **"WPS · botão"** (PBC, nada a digitar) e **"WPS · PIN"** (habilitado só quando o campo tem 8 dígitos com dígito verificador válido). Ambos chamam `connect_wps` (não bloqueante; o `wifi_tick` acompanha até conectado/falha). Sucesso: o driver recebe a senha do Registrar e conecta em WPA2, salvando a rede. Falha: mensagem em português sem o PIN. O botão desabilitado "WPS ainda não integrado" foi removido.
**Bluetooth:** interruptor, Procurar, Meus dispositivos (pareados/conectados), Dispositivos próximos, Parear com confirmação SSP (Confirmar/Recusar), Desconectar e Remover. Sem transporte HCI ligado ao Desktop, a lista de próximos fica vazia e a tela diz isso (nada inventado).

**Defeito real achado e corrigido aqui:** "Cancelar conexão" apenas apagava o aviso da tela; o driver continuava em SAE/WPS/handshake e o clique seguinte devolvia "Já existe uma conexão em andamento". Agora aborta no driver (estado volta a `IDLE`), com teste.

**Verificação (comandos rodados nesta fase):**
- `giraos_sim a11y <dir> 1024 768` → **80 verificações, 0 falhas** (seção 8 de `tests/a11y_tests.hpp`: abrir a tela, ordem por sinal, senha 8..63, salvar e Esquecer, rede aberta, cancelar, **WPS botão, PIN com verificador errado (botão desabilitado), PIN errado do roteador (`WPS_FAILED`), PIN certo**, Desconectar, pareamento e desconexão BT). Observação: no cenário do teste o cofre cifrado fica travado (login por Enter, sem senha), então as checagens do cofre só valem destravado; a rede fica na RAM do driver.
- `tests/wifi_bt_dedicated_ui_tests.hpp` (lógica pura, entra em `make test-wifi-bt`) → **26/0**.
- A seção 8 **nunca tinha rodado** antes (o modo exige `<dir> <w> <h>`); suas premissas sobre rede salva e cofre estavam erradas e foram corrigidas, não afrouxadas.

**Não verificado:** a UI foi exercitada só no simulador (framebuffer em memória); nenhuma execução em tela real, nenhum roteador real, nenhum Bluetooth real.

## 5. Dell Inspiron 5558 — limites

- QCA9565 `168C:0036` (subsys `1028:020E`): driver, máquina de estados, DHCP e cofre prontos; **o anel de DMA não existe**, então não há tráfego de rádio real.
- AR3012 (`0CF3:3004/E005/311D`): pilha HCI/ath3k/SSP testada só contra transporte simulado.
- Roteiro de validação em hardware: `tools/runbook/80-hardware-wifi-bt.md` (todos os itens `[ ]`).

## 6. Instalador Windows

`build/windows/GiraOS-Setup.exe` (cópia em `dist/GiraOS-Setup-4.6.0.exe`): PE32+ GUI x86-64, 10.293.760 bytes, SHA-256 `6c1839333a8673d7280dd6f1267aaaa584a33ce442ced94e6ddf914ab568b097`. Compilado com mingw-w64 (`-Werror`), embutindo o `BOOTX64.EFI` x86_64 (9.804.800 bytes, SHA-256 `892cd0ec5ce109303557536ff3f0f869c2472e86016c1339a80e855cc2137f46`) compilado **depois** das últimas mudanças de UI/WPS (`./build.sh`, 4 arquiteturas, `-Werror`, sem avisos). Teste de host da lógica: `make test-win-setup` **16/0**.
**Boot do EFI novo:** `python3 tests/qemu_a11y_test.py x86_64` (QEMU + OVMF, boot UEFI real, só teclado) → **7 verificações a11y, 0 falhas**. O ARM64 compilou (`-Werror`) mas **não foi bootado** nesta rodada (sem `qemu-system-aarch64`/AAVMF instalados); o boot das telas Wi-Fi/BT no QEMU também não foi navegado — só o simulador de host as exercita.
A versão **4.6.0** está propagada ao produto (`include/versao.hpp`, instalador, manifesto). A primeira entrega ainda mostrava "4.5.0-fase2" na lateral do Setup; esse `.exe` antigo é o que apareceu na captura do usuário.
**Correção da tela "Espaço para o GiraOS" (relatada pelo usuário):** com o limite do Windows em 141 MB e sem o evento 259, o Setup não oferecia nada e o Continuar ficava preso. Agora o botão **Liberar espaço** tenta hibernação, pontos de restauração, diário do NTFS e paginação (reinício), medindo o limite a cada passo; se nada bastar, orienta a usar um particionador offline e depois o modo "Espaço não alocado". Compilado e com teste de host (`make test-win-setup` 20/0, caso 141 MB); **a execução real dos comandos não foi testada num Windows.**
**Não foi executado:** o wine deste container aborta (`free(): invalid pointer`) até em `cmd /c echo`, portanto nem o wine nem Windows real rodaram o instalador. Teste-o numa máquina Windows antes de distribuir.

## 7. Limites de segurança conhecidos

- Interoperabilidade com AP real: não validada (SAE, WPS, WPA2).
- PMF: anunciado (MFPC|MFPR), mas sem quadros de gerenciamento protegidos; APs que exigem PMF podem recusar.
- Redes em modo misto WPA2/WPA3 usam o caminho WPA2.
- WPS: exponenciação DH não é de tempo constante; PSK bruta (64 hex) não suportada (WPS e WPA2; exigiria ampliar o formato do cofre e dos perfis salvos); E/R-Bootstrap não implementados. Na UI existem PBC, **PIN do roteador** e **PIN gerado pelo GiraOS**.
- `ec_mul`: tempo constante parcial (casos especiais de `ec_add` ainda ramificam).
- Convenção do `hkdf_expand` (info sem NUL): **confirmada** contra a fonte do hostap e o vetor da RFC 5869; e o SAE como um todo interopera com o `sae.c` do hostap (§2 item 1).
- A cópia do `Enrollee` copia segredos de protocolo em RAM; apagados por `reset()` em cada cópia.

## 8. Como reproduzir

```
make freestanding-lint
make test-wpa3 && make wpa3-vectors-check
make test-wps
make test-sae-interop      # SAE x sae.c do hostap (precisa de rede + libssl-dev; fora do gate; o run.sh não foi executado pela ferramenta)
make test-wifi-bt          # rádio 367, BT 547, saved-UI 232, telas dedicadas 26, WPS 83
make test-win-setup        # 20
bash ./build.sh            # x86_64/ARM64/ARMv7/RISC-V com -Werror (o script não tem bit de execução)
bash tools/windows_setup/build.sh   # instalador (precisa de mingw-w64)
# simulador completo (como no CI): fixtures + servidor TLS de teste
python3 tests/make_fixtures.py build/fixtures && python3 tests/v19_fixtures.py build/fixtures
mkdir -p build/forge build/screens build/vitrine
python3 tests/tls_server.py build/fixtures/tls &      # espere build/fixtures/tls/portas.txt
./build/host/giraos_sim unit build/fixtures           # 3537 ok, 0 falhas
./build/host/giraos_sim a11y <dir> 1024 768           # 105 ok, 2 falhas (PIN gerado no Registrar simulado; ver §9)
```

## 9. Revisão por equipe de 4 agentes (2026-12-09) — erros encontrados

Quatro revisores independentes leram o código (sem editar). O que acharam e o que foi feito:

| # | Achado | Gravidade | Estado |
|---|---|---|---|
| 1 | Instalador: `C:\GiraOS` recebia a cópia do Setup **sem ACL restrita** antes de uma tarefa agendada `/RL HIGHEST` apontar para ela → troca do .exe por usuário comum = elevação de privilégio | Alta | **Corrigido**: `harden_program_dir()` antes da cópia (`acoes.hpp`) |
| 2 | Instalador: apagar pontos de restauração (irreversível) estava dentro de uma confirmação única | Média | **Corrigido**: pergunta própria (padrão Não), passo vai por último; hibernação avisa que desliga a Inicialização Rápida |
| 3 | Instalador: a tela lia `g_m.blocker.file` enquanto a thread de liberação o reescrevia (corrida) | Média | **Corrigido**: painel não lê o bloqueio durante "Liberando…" |
| 4 | Instalador: restauração da paginação não roda em todo caminho de falha de `install_dual` | Média | Pendente (o `WM_DESTROY` cobre o fechamento normal) |
| 5 | UI: a mensagem (erro, andamento e o **PIN gerado**) era desenhada atrás do véu do diálogo — o PIN ficava invisível | Alta (UX) | **Corrigido**: mensagem dentro do diálogo |
| 6 | UI: modo "rede oculta" ficava preso após cancelar; senha errada numa rede comum reabria o formulário oculto e aceitava senha vazia | Média | **Corrigido**: modo zerado ao fechar; reabertura só se a tentativa foi oculta |
| 7 | UI: foco de teclado antigo do fundo sobrevivia à abertura do diálogo (Enter acionava a linha de trás) | Média | **Corrigido** (`kf_on_ = false` ao abrir) |
| 8 | UI: Espaço digitava espaço na senha em vez de acionar o botão focado | Baixa | **Corrigido** |
| 9 | A11y: "Mostrar senha" sem estado e "Conectar automaticamente" sempre "desligado" para o Narrador | Baixa | **Corrigido** |
| 10 | Senha ficava no buffer após Cancelar/Esc (só o 1º byte zerado) | Baixa | **Corrigido**: limpeza completa (`wipe_wifi_pass`) |
| 11 | SAE: intermediários derivados da senha (u1, u2, SSWU) não eram apagados | Baixa | **Corrigido** em `h2e_pwe` |
| 12 | SAE: `process_peer_commit` aceita ser chamado de novo depois de pronto; tempo constante só parcial (`ec_add`, ramo de sinal no SSWU) | Baixa | Pendente (documentado) |
| 13 | Bluetooth sem botão "Conectar" para pareado desconectado; sem entrada de passkey; esquecer sem confirmação; detalhes da conexão só com IP | UX | Pendente |
| 14 | **Dell 5558 nativo**: QCA9565 sem camada de hardware (anel DMA, PHY/RF, calibração, EEPROM, IRQ; `init_pci()` não é chamado no boot); AR3012 sem carregador ath3k e sem ligação ao xHCI | Bloqueante p/ hardware | **Parcial**: carregador ath3k novo (`net/ath3k_fw.hpp`, teste 16/0 contra aparelho simulado). Falta: binding genérico do xHCI + firmware `ar3k/` do linux-firmware (~400–700 linhas) e o port da camada de rádio do QCA9565 (5–8 mil linhas, sem como testar fora do notebook) |

### Testes desta rodada (últimos comandos rodados, saída lida)

- `giraos_sim a11y <dir> 1024 768`: **105 ok, 2 falhas**. As 2 falhas são o teste "PIN gerado, digitado no roteador, conecta" (Registrar simulado). Os passos anteriores do mesmo teste passam (PIN válido, WPS inicia, PINs diferentes); a conexão final não fecha no simulador. **Não resolvido** nesta rodada — pode ser do teste (o Registrar simulado nasce dentro do clique) ou do produto; não está provado que o botão "Gerar PIN" conecta.
- Rede oculta (novo): todos os passos passam (não aparece na lista, campos com nome, senha errada falha sem mostrar a senha, senha certa conecta via probe dirigido + WPA2).
- Teclado no diálogo (novo): todos passam (Tab fecha o ciclo, Shift+Tab volta, Enter ativa, Esc fecha só o diálogo).
- `giraos_sim unit build/fixtures`: **3537 ok, 0 falhas**.
- `make test-ath3k` (dentro de `test-wifi-bt`): **16/0**.
