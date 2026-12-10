# Etapa 85 — Ancoragem USB (celular) e log de desempenho no Dell Inspiron 5558

> **STATUS DESTE ROTEIRO:** escrito e revisado por leitura. **Nada aqui foi executado em hardware
> real.** Cada passo marcado como `[ ]` precisa de log do dono da máquina para virar evidência.

## 0. Objetivo

1. Testar a ancoragem USB de um celular Android no Dell Inspiron 5558, com o GiraOS já instalado no SSD.
2. Coletar o log necessário para diagnosticar o FPS baixo.

## 1. Ancoragem USB

- [ ] **1.1 Boot.** Ligue o GiraOS e espere o ambiente de trabalho aparecer.
- [ ] **1.2 Ativar no celular.** Em *Configurações > Rede > Ponto de acesso e modem* (Hotspot e ancoragem),
  ative **Ancoragem USB**. Conecte o cabo antes ou depois do boot: o notebook detecta dispositivos
  plugados depois do boot (varredura das portas a cada 200 ms).
- [ ] **1.3 Log esperado.** Na categoria `USB`, nesta ordem:
  - `[USB] xHCI porta N: novo dispositivo detectado (hot-plug)`
  - `[USB] xHCI porta N: dispositivo VVVV:PPPP classe CC/SS/PP, velocidade S`
  - `[USB] xHCI porta N: K interface(s) classe/sub/proto: ...`
  - `[USB] xHCI porta N: ancoragem USB (RNDIS) pronta, MAC ...`
  - `[GiraOS Elite] Rede: ancoragem USB ativa; pedindo DHCP ao celular`
- [ ] **1.4 Barra superior.** Deve mostrar **"Celular via USB"**.

### 1.5 Linhas de falha

Se aparecer qualquer uma destas no log `USB`, copie a linha inteira:

- `ENABLE_SLOT falhou`
- `ADDRESS_DEVICE falhou`
- `GET_DESCRIPTOR ... nao respondeu`
- `SET_CONFIGURATION falhou`
- `RNDIS: INITIALIZE sem resposta valida`
- `RNDIS: SET do filtro de pacotes falhou`
- `ancoragem USB parou: falha na transmissao (bulk OUT)` ou `erro no bulk IN` (a NIC cai e a pilha volta para a placa do boot)
- `RNDIS: QUERY do MAC falhou; motivo 0x...` NAO impede a ancoragem: o driver usa um MAC local sintetizado (`MAC nao informado pelo aparelho`); copie a linha mesmo assim
- `ancoragem: so RNDIS e suportado por enquanto (CDC-ECM/NCM pendentes)`

Na última, o celular expõe NCM ou ECM em vez de RNDIS. Nesse caso, envie os números de
classe/sub/proto da linha `interface(s)`.

**Limites conhecidos:** só RNDIS está implementado (ECM e NCM não); um pacote Ethernet por
transferência USB; a transmissão é síncrona.

## 2. Log de desempenho (FPS baixo)

A cada 10 s o log de voo ganha uma linha `PERF`, por exemplo:

`[PERF] fps=56 redesenhos/s=1 quadro_us=99789 linhas_vram=106 cpu=6% cpu_mhz=... temp=...C PROCHOT=nao bdprochot=ignora turbo=on`

- [ ] **2.1 Gerar o relatório.** No terminal do GiraOS, rode `diagnostico`. Ele grava o relatório com o
  log de voo em `GIRAOS_DATA:\GiraOS-Logs\` e, após a tarefa agendada copiar, em
  `C:\Program Files\GiraOS\Logs\GiraOS-Data\`.
- [ ] **2.2 Alternativa no Windows.** Abra `GiraOS-Logs\voo-atual.log`.
  (O comando `voo` do assistente só funciona com o servidor de teste; no Dell use `diagnostico`.)

| Sinal na linha `PERF` | Significado |
|---|---|
| `cpu_mhz` bem abaixo de 2000 MHz (base) com `PROCHOT=ATIVO` | Throttling pelo EC (verifique o ID do carregador) |
| `bdprochot=ignora` | Desbloqueio por software ativo |
| `quadro_us` alto com `cpu_mhz` normal | Custo de renderização/apresentação, não throttling |

Para reverter o desbloqueio: `desempenho desligar` restaura os valores de firmware;
`desempenho boot off` impede a aplicação automática no boot.

## 3. O que enviar de volta

- [ ] Linhas `[USB]` do log, da detecção até a barra mostrar o estado.
- [ ] Linhas `[PERF]` do log.
- [ ] Modelo do celular (fabricante e modelo).
- [ ] Texto que a barra superior mostra.
- [ ] Arquivo do `diagnostico`, anexado (não resumido).
