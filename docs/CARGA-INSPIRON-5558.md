# Engenharia de Energia & Carregamento Forcado Seguro — Dell Inspiron 5558 (GiraOS Elite v4.0)

## 1. Diagnostico Profundo do Bloqueio da Dell (Protocolo 1-Wire PS_ID)
Nos notebooks Dell Inspiron 15 5558 (Intel Core i3-5005U Broadwell, BIOS A18), o conector da fonte possui um **pino central (`PS_ID`)** ligado diretamente ao **Embedded Controller (EC)** da placa-mae. Dentro de um carregador original Dell existe um chip EEPROM 1-Wire **Dallas/Maxim DS2501 / DS2502** que responde com uma string de identificacao assinada (`DELL00AC045195023...` para 45W, `DELL00AC065195033...` para 65W, etc.).

Quando o carregador nao e original (ou o pino central esta rompido), o EC toma **duas acoes simultaneas**:
1. **Ativa `PROCHOT#` externo:** trava a CPU Broadwell em ~400–800 MHz (`BD PROCHOT` em `MSR 0x1FC`).
2. **Bloqueia a carga da bateria:** mantem o bit `Charge Inhibit` no CI carregador (**TI BQ24735/BQ24737** ou **Intersil ISL88731**, endereco SMBus `0x09`) e/ou trava a habilitacao de carga no proprio EC.

---

## 2. Solucao Completa em Duas Camadas (Software + Hardware)

### Camada 1 — Modulo Nativo no Kernel (`arch/dell_safe_charge.hpp` + `arch/ec_charge.hpp` + `arch/intel_pm.hpp`)
Implementada nativamente no GiraOS Elite v4.0 para inicializar automaticamente com seguranca:
1. **Desbloqueio de `BD PROCHOT` (`MSR 0x1FC`, bit 0):** limpa o bit `BD PROCHOT` no boot para liberar o clock nominal da CPU, preservando 100% da protecao termica interna do silicio (`TCC / TjMax`).
2. **Acesso Direto ao ACPI EC (`0x62`/`0x66`) e SMBus Intel Broadwell (`PCI 00:1f.3`):** comunica-se diretamente com o Charger IC (`0x09`) e com a Smart Battery (`0x0B`).
3. **Maquina de Estados *Safe Trickle-to-Nominal* (`dell_power::SafeChargeController`):**
   - **Estagio 1 — Recuperacao (0%–5%):** inicia em **256 mA** e sobe ate **512 mA** (faixa 250–500 mA) para reativar celulas em descarga profunda sem aquecimento.
   - **Estagio 2 — Carga Lenta Continua (5%–85%):** escala gradualmente **768 mA -> 1024 mA -> 1152 mA** (faixa 750–1200 mA) **somente se** a temperatura da bateria (`SMBus 0x08`) estiver abaixo de **40,0 C** e a tensao (`SMBus 0x09`) subir de forma estavel.
   - **Estagio 3 — Taper CV (85%–99%):** reduz suavemente para **512 mA -> 256 mA** ate 100%.
   - **Watchdog Periodico (1,5 s):** renova `ChargeOption (0x12)` (limpa bit `Charge Inhibit`), `ChargeCurrent (0x14)` e, somente quando autorizado e validado contra `SBS ChargingVoltage (0x0B:0x15)` dentro da janela segura 3S/4S, `ChargeVoltage (0x15)`.
   - **Protecao Termica e Sobretensao:** reducao imediata para 384 mA acima de 40,0 C; corte total + restauracao dos registradores originais se `temp >= 45,0 C`, `CPU >= 85 C`, sobretensao, variacao brusca (`|dV| > 600 mV`) ou desconexao da fonte.
4. **Telemetria Real na Barra (`ui_v4::read_battery_bar`):** le `RelativeStateOfCharge (0x0D)`, `RemainingCapacity (0x0F)`, `FullChargeCapacity (0x10)`, `Voltage (0x09)` e `Current (0x0A)`, exibindo porcentagem real, potencia em Watts (W), tempo estimado e status (`Carregando - Modo Seguro`).

### Camada 2 — Enganar Fisicamente o Hardware (Emulador 1-Wire `PS_ID` DS2502 em `tools/dell_adaptador_id/`)
**Importante (Transparencia de Hardware):** Se o firmware do EC do Inspiron 5558 cortar fisicamente a linha de potencia (`ACFET`/`BATFET`) ou sobrescrever o barramento SMBus mais rapido que o watchdog de software, nenhum sistema operacional sozinho consegue gerar pulsos eletricos no pino central `PS_ID` (pois esse pino e ligado apenas ao EC, nao a CPU).

Para enganar **fisicamente** o hardware fazendo o Dell 5558 acreditar que o carregador e um **Dell Original de 45W ou 65W** (forçando o proprio EC a carregar lento e seguro):
- Utilize o firmware AVR pronto em `tools/dell_adaptador_id/`:
  - `dell_id_45W.hex` (**recomendado para carga lenta e segura**, limita a corrente de entrada no EC para perfil 45W / ~2.31 A)
  - `dell_id_65W.hex` (perfil padrao 65W / ~3.34 A)
- Grave o `.hex` em um microcontrolador **ATtiny85** (ou Arduino Nano/Pro Mini), ligue GND ao negativo do cabo DC e o pino de dados 1-Wire (com resistor pull-up/protecao conforme `tools/dell_adaptador_id/README.md`) ao pino central `PS_ID` do plugue Dell.
- Resultado: o BIOS A18 passa a exibir `AC Adapter = 45W` (ou `65W`) sem aviso, o EC libera o carregamento nativamente e o `dell_safe_charge.hpp` do GiraOS continua monitorando temperatura, tensao e corrente em tempo real.
