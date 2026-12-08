# Etapa 60 — Validação em Hardware Dell Inspiron 15 5558 (Passo 3A — SOMENTE LEITURA)

> **AVISO DE SEGURANÇA FÍSICA (R2):** Este procedimento é **100% SOMENTE LEITURA**.
> **NÃO** execute `safe_charger().start()`, **NÃO** grave nenhum registrador em `0x09` (Charger IC), `0x0B` (Smart Battery), EC (`0x62`/`0x66`) ou `MSR 0x1FC`.

## 1. Pré-requisitos Obrigatórios (Critério de Entrada)
1. Etapas `10-build.sh`, `20-qemu-x86.sh`, `30-instalador-gpt-nvme.sh` e `40-persistencia-corte.sh` concluídas com **PASS** e logs salvos em `logs/`.
2. Live USB gravada com `BOOTX64.EFI` validado no passo 20.
3. Dell Inspiron 15 5558 conectado à fonte original (ou com bateria > 40% e termômetro externo disponível).

## 2. Leituras Obrigatórias em Modo Read-Only
Ao iniciar a Live USB (ou via Linux live com `i2c-tools` em modo somente leitura `i2cget` — **nunca `i2cset`**), registre **literalmente** os valores hexadecimais abaixo:

| Endereço SMBus | Registrador | Nome | Valor Lido (Hex) | Interpretação Esperada |
|---|---|---|---|---|
| `0x09` | `0xFE` | `ManufacturerID` | `0x____` | `0x0040` = TI BQ24735/737; `0x0049` = Intersil/Renesas ISL88731 |
| `0x09` | `0xFF` | `DeviceID` | `0x____` | `0x000B`/`0x000C` = BQ24735/737; `0x0001`/`0x0008` = ISL88731 |
| `0x0B` | `0x19` | `DesignVoltage` | `0x____` (`____ mV`) | `~11100 mV` = 3S (teto 13050 mV); `~14800 mV` = 4S (teto 17400 mV) |
| `0x0B` | `0x09` | `Voltage` | `0x____` (`____ mV`) | Deve estar dentro da janela 3S ou 4S |
| `0x0B` | `0x08` | `Temperature` | `0x____` (`__._ °C`) | `(raw - 2731) / 10.0 °C`; deve estar entre `10 °C` e `40 °C` |
| `0x0B` | `0x16` | `BatteryStatus` | `0x____` | Bits `0xD000` (OVER_CHARGED / TERMINATE_CHARGE / OVER_TEMP) **devem ser 0** |

## 3. Critérios de PARADA IMEDIATA (STOP)
- **PARE IMEDIATAMENTE** e devolva o log sem tentar nenhuma escrita se:
  1. `ManufacturerID == 0x0049` (**ISL88731**) — o caminho ISL88731 está desabilitado por padrão (`kEnableIsl88731 = false`) e exige aprovação humana + revisão de bancada antes de qualquer ativação.
  2. `ManufacturerID`/`DeviceID` for diferente dos esperados acima (chip desconhecido).
  3. Qualquer bit de alarme em `BatteryStatus (0x16 & 0xD000)` estiver ativo ou `Temperature` estiver fora de `10 °C .. 40 °C`.
  4. Qualquer leitura retornar erro SMBus / `0xFFFF` / `0x0000` inesperado.

## 4. Modelo de Arquivo para Devolver (`logs/60-hardware-3A.txt`)
```text
DATA_UTC: YYYY-MM-DDTHH:MM:SSZ
MODELO: Dell Inspiron 15 5558 (BIOS rev: ____)
COMMIT: ____
CHG_0x09_MFG_ID_0xFE: 0x____
CHG_0x09_DEV_ID_0xFF: 0x____
SBS_0x0B_DESIGN_V_0x19: 0x____ (____ mV)
SBS_0x0B_VOLTAGE_0x09: 0x____ (____ mV)
SBS_0x0B_TEMP_0x08: 0x____ (__._ C)
SBS_0x0B_STATUS_0x16: 0x____
OBSERVACOES: ____
```
