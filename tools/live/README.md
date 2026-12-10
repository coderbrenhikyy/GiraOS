# giralive — GiraOS ao vivo (dev em tempo real)

`python3 tools/live/giralive.py --help` lista os comandos. Um GiraOS roda em segundo plano no QEMU e cada
comando volta na hora: `start`, `status`, `logs` (só o que chegou desde a última leitura), `grep`, `shot NOME`
(captura de tela em PNG), `key`, `type`, `click`, `toque FX FY` (frações 0..1 da tela), `send` (serial),
`expect TEXTO`, `stop`. Tudo em `build/live/`.

Ciclo típico: editar o código → `bash ./build.sh` → `giralive stop && giralive start` → `expect "Tela: bloqueio"`
→ `key ret` → `toque ...` → `shot ...` → `logs`.

Limites: é QEMU, não o notebook (Wi-Fi QCA9565 e Bluetooth AR3012 não existem lá; o log diz o motivo). A primeira
captura logo após o boot pode sair preta (antes do primeiro quadro): tire de novo. No x86_64 o `giralive` liga um
tablet USB (sem ele o `toque` não move o mouse). O notebook real, via GiraLink: só leitura, ainda não ligado.

## Testar o Assistente sem chave de API

`python3 tools/live/fake_ai_server.py` sobe uma IA falsa compativel com OpenAI na porta 11434 (responde por
palavra-chave: "pasta", "log", "shell", "gravar", "ler", "erro429", "auditoria completa"). Crie
`build/live/disk/assistente.cfg` com `provedor=local`, `modelo=llama3.2` e
`endereco=http://10.0.2.2:11434/v1/chat/completions`, e rode `giralive start --arch x86_64 --net --disk build/live/disk`.
No GiraOS, abra Assistente: ele ja aparece conectado e o botao Auditoria exercita `audit_report` e `save_update`.

## Hot-plug e roda do mouse

`giralive hmp "netdev_add user,id=n1"` e `giralive hmp "device_add usb-net,netdev=n1,id=hp1"` plugam um dispositivo USB com o GiraOS ja
rodando (`device_del hp1` remove); `giralive grep "xHCI porta"` mostra as linhas `[USB]` da enumeracao. `giralive roda down 4` gira a roda do mouse
sobre a janela sob o ponteiro (use `aponta FX FY` antes). Para ver o log de voo (inclui as linhas `[PERF]` a cada 10 s): no Assistente, escreva "voo"
(com `fake_ai_server.py`, que chama a ferramenta `flight_log` e mostra as linhas com `cpu=`).

`bash tools/live/usbnic_test.sh` automatiza o teste da ancoragem USB: sobe o GiraOS sem placa de rede, pluga um `usb-net` (RNDIS) depois do boot, confere enumeracao, handshake e DHCP, e remove. Termina com PASS ou FALHA.
