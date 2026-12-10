# GiraLink Dev — controle total do Dell 5558 em tempo real (estilo TeamViewer)

Objetivo: o dev (Claude) vê e muda o GiraOS rodando **no hardware nativo**, depois de instalado no SSD.
Estado: **spec + primeira peça (log.read dos logs da caixa-preta)**. O resto abaixo ainda NÃO existe.

## Transporte (o que o Dell precisa para ficar online)
- Celular via USB (ancoragem): o GiraOS já suporta. Ethernet RTL8106E e Wi-Fi nativo ainda não estão provados.
- Caixa de correio: um repositório GitHub do dono; o Dell consulta a cada ~3 s (10 s ocioso). Latência real: segundos.
- O token do GitHub entra **só no Dell** (selado em `/gira/`), nunca em chat. O dev acessa o mesmo repositório pela sessão.

## Modelo de segurança (não muda: é o que impede um terceiro de usar o canal)
1. Pareamento por código de 6 dígitos mostrado na tela do Dell (sealed box X25519 + AES-GCM). Sem ele, nada roda.
2. Todo job é assinado com a chave da sessão (HMAC), com `seq` crescente e sha256 dos argumentos. Job inválido é recusado e auditado.
3. **Modo Dev** é um interruptor LOCAL: o dono liga na tela (Configurações > GiraLink > "Modo Dev") ou com `giralink dev on` no
   GiraShell. Desligado = só as operações de leitura. Ligado = aviso fixo "CONTROLE REMOTO ATIVO" na barra, e o botão de
   desligar do GiraLink corta tudo na hora. A chave da sessão não sobrevive ao reboot (já é assim).
4. Toda operação do modo dev vai para o log de auditoria `/gira/logs/gira-link-audit.log` (op, argumentos resumidos, resultado).
5. A caixa-preta já redige senhas e texto digitado (`[REDACTED]`, `[texto]`).

## Operações
| Op | Modo | Estado | O que faz |
|---|---|---|---|
| `ping`, `status`, `screenshot`, `agent.off` | leitura | existe | — |
| `log.read` | leitura | existe | `path`, `lines<=200`, `offset`; devolve `total` (leitura incremental). Aceita `/gira/logs/*` e os 3 logs da caixa-preta (`GiraOS-Logs/voo-atual.log`, `voo-anterior.log`, `erros-anomalias.log`) |
| `ui.input` | dev | **a fazer** | `{kind: key\|text\|click\|move, ...}` injeta `InputEvent` na fila do desktop |
| `shell.exec` | dev | **a fazer** | roda uma linha no GiraShell e devolve a saída (capturada) |
| `fs.list` / `fs.read` / `fs.write` | dev | **a fazer** | em `/disco` e `/usuarios` (não em `/gira/identity*`) |
| `sys.update` | dev | **a fazer** | grava um EFI novo na ESP em **A/B**: `BOOTX64.EFI.new` + marca de tentativa; se o boot não confirmar em N s, volta ao anterior. O Windows continua no menu de boot (dual boot): nunca bloqueia o notebook |
| `sys.reboot` | dev | **a fazer** | reinicia (confirmando antes de cortar a sessão) |

## Operador (lado do dev)
`tools/giralive.py remoto ...` — mesmos verbos do `giralive` local (`logs`, `shot`, `status`, depois `key`/`type`/`toque`/`send`),
falando o protocolo acima. Reaproveita `tools/l1_sealedbox.py` (pareamento, assinatura, verificação).

## Ordem de construção
1. (feito) `log.read` incremental + caixa-preta.
2. Operador local contra o agente de teste com mailbox em diretório (`tests/giralink_integration_test`): prova o fluxo sem hardware.
3. Modo Dev (interruptor + aviso + auditoria) e `ui.input` + `shell.exec`, cada um com teste de job assinado.
4. Transporte GitHub real no Dell via celular USB (só depois de o dono me dar o repositório).
5. `fs.*` e `sys.update` A/B (o mais perigoso; por último, com recuperação testada em QEMU).

## Riscos que o dono precisa conhecer
- Modo Dev ligado = quem tiver a chave da sessão controla o notebook. A chave só vive em RAM e some no reboot/kill.
- `sys.update` mal feito pode deixar o GiraOS sem bootar; o Windows continua acessível pelo menu de boot (F12) — por isso A/B + dual boot.
- Nada disso foi testado em hardware real.
