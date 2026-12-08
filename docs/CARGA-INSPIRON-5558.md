# Engenharia de Energia & Carregamento Forcado Seguro — Dell Inspiron 5558 (GiraOS Elite v4.0)

## 1. Diagnostico Profundo do Bloqueio da Dell (Protocolo 1-Wire PS_ID)
Nos notebooks Dell Inspiron 15 5558 (Intel Core i3-5005U Broadwell, BIOS A18), o conector da fonte possui um **pino central (`PS_ID`)** ligado diretamente ao **Embedded Controller (EC)** da placa-mae. Dentro de um carregador original Dell existe um chip EEPROM 1-Wire **Dallas/Maxim DS2501 / DS2502** que responde com uma string de identificacao assinada (`DELL00AC045195023...` para 45W, `DELL00AC065195033...` para 65W, etc.).

Quando o carregador nao e original (ou o pino central esta rompido), o EC toma **duas acoes simultaneas**:
1. **Ativa `PROCHOT#` externo:** trava a CPU Broadwell em ~400–800 MHz (`BD PROCHOT` em `MSR 0x1FC`).
2. **Bloqueia a carga da bateria:** mantem o bit `Charge Inhibit` no CI carregador (**TI BQ24735/BQ24737** ou **Intersil ISL88731**, endereco SMBus `0x09`) e/ou trava a habilitacao de carga no proprio EC.

---

## 2. Solucao Completa em Duas Camadas (Software + Hardware)

### Camada 1 — Modulo Nativo no Kernel (`arch/dell_safe_charge.hpp` + `arch/ec_charge.hpp` + `arch/intel_pm.hpp`)
Dois caminhos de carga distintos — nao confundir (decisao B2, 2026-12-08):
- **Dono unico da escrita: `arch/ec_charge.hpp` (`ecchg::Manager`).** E o unico ligado ao boot
  (automatico por padrao no 5558; `carga boot off` desliga). Escada por evidencia
  EC -> BQ com prova de corrente (20 s por degrau, minimo 150 mA), `reapply()` a cada 250 ms
  e restauracao total em qualquer falha. Escritas no EC so via `acpi_ec::rmw_byte()` com
  lista de permissao (0x07 mascara 0xE0, 0x3B mascara 0x01).
- **`arch/dell_safe_charge.hpp` (`SafeChargeController`) NAO e executado em producao:**
  nenhum codigo de producao chama `init()`/`start()`/`tick()` dele. Ele serve como leitor de
  telemetria da Smart Battery (`carga verificar` / `carga diagnostico`: saude %, ciclos,
  tensao, corrente) e como referencia dos estagios seguros. Se um dia for ligado como dono,
  ele ja tem prova de corrente (aborta se a corrente nunca aparecer) e RMW com lista de
  permissao — mas nunca os dois donos juntos.
- **Sensores vivos (P1-1, corrigido nesta frente):** o `ecchg` alimenta sua prova de
  corrente com telemetria VIVA da Smart Battery via SMBus (SoC 0x0D, corrente 0x0A, tensao
  0x09, temperatura 0x08, status 0x16), lida a cada tick; `power::manager().snapshot()` nao
  e mais fonte primaria (num boot normal, pct fica -1 e ac_online e sempre true). Sem
  resposta do SBS, o caminho recusa (falha fechada); telemetria perdida ha mais de 5 s
  aborta e restaura. `ac_present` vem de fonte viva: o BQ 0x09 so responde alimentado pelo
  adaptador — hipotese a confirmar no 5558 real; se o BQ responder alimentado pela bateria,
  o corte por perda de corrente (60 s) continua como backstop. Corrente e travada no teto
  do carregador (`adapter_w x 0,85 - 10 W`; desconhecido = 1152 mA), com rampa suave
  (512 mA) abaixo de 5% de SoC e supervisao de temperatura/sobretensao/|dV|/alarme SBS.

1. **Desbloqueio de `BD PROCHOT` (`MSR 0x1FC`, bit 0):** automatico **somente** no Inspiron 5558
   quando o diagnostico detecta o EC limitando a CPU (`ec_throttle_suspected`: BD PROCHOT ligado
   + PROCHOT ativo + temperatura segura), aplicado em memoria no boot sem gravar configuracao;
   nas demais maquinas e opt-in (`desempenho boot on`); `desempenho ligar` passa a implicar boot
   e `desempenho boot off` / `desempenho desligar` inibem o automatico. A protecao termica
   interna do silicio (`TCC / TjMax`) e a guarda termica (restaura o firmware a `TjMax - 5 C`)
   nunca sao desligadas. Temperatura ilegivel conta como insegura: sem leitura valida, o
   auto nao dispara e `configure()`/`set_bd_prochot()` recusam desligar o BD PROCHOT.
   A guarda roda 1x/s no desktop e tem cao-de-guarda (> 2 s sem guarda restaura o firmware),
   acionado tambem pelo laco ocioso do kernel; sem desktop e sem nucleo ocioso nao ha guarda
   por software garantida. A restauracao e sincrona no nucleo corrente e assincrona nos
   demais (laco ocioso); um nucleo sob carga de 100% pode manter os MSRs modificados ate
   ficar ocioso — 2 s apos restaurar, o serial denuncia os nucleos sem confirmacao.
2. **Acesso Direto ao ACPI EC (`0x62`/`0x66`) e SMBus Intel Broadwell (`PCI 00:1f.3`):** comunica-se diretamente com o Charger IC (`0x09`) e com a Smart Battery (`0x0B`).
3. **Maquina de Estados *Safe Trickle-to-Nominal* (`dell_power::SafeChargeController`) — REFERENCIA, nao executada em producao (ver acima):**
   - **Estagio 1 — Recuperacao (0%–5%):** inicia em **256 mA** e sobe ate **512 mA** (faixa 250–500 mA) para reativar celulas em descarga profunda sem aquecimento.
   - **Estagio 2 — Carga Lenta Continua (5%–85%):** escala gradualmente **768 mA -> 1024 mA -> 1152 mA** (faixa 750–1200 mA) **somente se** a temperatura da bateria (`SMBus 0x08`) estiver abaixo de **40,0 C** e a tensao (`SMBus 0x09`) subir de forma estavel.
   - **Estagio 3 — Taper CV (85%–99%):** reduz suavemente para **512 mA -> 256 mA** ate 100%.
   - **Watchdog Periodico (1,5 s):** renova `ChargeOption (0x12)` (limpa bit `Charge Inhibit`), `ChargeCurrent (0x14)` e, somente quando autorizado e validado contra `SBS ChargingVoltage (0x0B:0x15)` dentro da janela segura 3S/4S, `ChargeVoltage (0x15)`.
   - **Protecao Termica e Sobretensao:** reducao imediata para 384 mA acima de 40,0 C; corte total + restauracao dos registradores originais se `temp >= 45,0 C`, `CPU >= 85 C`, sobretensao, variacao brusca (`|dV| > 600 mV`) ou desconexao da fonte.
4. **Telemetria Real (`carga verificar` / `carga diagnostico`, e Configuracoes → Energia e Bateria → Detalhes avancados):** le `RelativeStateOfCharge (0x0D)`, `RemainingCapacity (0x0F)`, `FullChargeCapacity (0x10)`, `DesignCapacity (0x18)`, `CycleCount (0x17)`, `Voltage (0x09)`, `Current (0x0A)` e `Temperature (0x08)`, exibindo saude % (`Full/Design`), ciclos, tensao e corrente. Se a bateria nao informar `DesignCapacity (0x18)`, a saude % nao e calculada — nunca inventada. A barra do sistema usa `power::manager()`, nao esta telemetria; `ui_v4::read_battery_bar` so e chamada em teste (o diagnostico le a telemetria direto, sem passar por ela).

### Diagnostico antes de qualquer promessa de carga
Antes de `carga ativar`, rode `carga verificar` (ou `carga diagnostico`): se a saude % estiver
abaixo de ~50% ou os ciclos forem muito altos, a bateria pode estar morta e nenhum metodo de
carga (software ou plano B) a recupera. O roteiro de medicao no hardware real (via GiraLink) e:
`carga verificar` → dump do EC com carregador ligado/desligado → `carga ativar` e observar por
60 s (`%`, tensao 0x09, corrente 0x0A). Sucesso = corrente > 0 sustentada e % subindo. Falha =
corrente 0 apos 20 s por degrau → o EC venceu → cair para o plano B (camada 2).

### Camada 2 — Enganar Fisicamente o Hardware (Emulador 1-Wire `PS_ID` DS2502 em `tools/dell_adaptador_id/`)
**Importante (Transparencia de Hardware):** Se o firmware do EC do Inspiron 5558 cortar fisicamente a linha de potencia (`ACFET`/`BATFET`) ou sobrescrever o barramento SMBus mais rapido que o watchdog de software, nenhum sistema operacional sozinho consegue gerar pulsos eletricos no pino central `PS_ID` (pois esse pino e ligado apenas ao EC, nao a CPU).

Para enganar **fisicamente** o hardware fazendo o Dell 5558 acreditar que o carregador e um **Dell Original de 45W ou 65W** (forçando o proprio EC a carregar lento e seguro):
- Utilize o firmware AVR pronto em `tools/dell_adaptador_id/` — **so o `.hex` da potencia
  da etiqueta do carregador** (se a etiqueta estiver ilegivel ou a potencia for
  desconhecida: pare aqui e nao monte nada; nunca anuncie mais watts que o carregador
  aguenta — risco de incendio). O guia `GUIA-MONTAGEM.md` e a autoridade; nenhum `.hex`
  e "recomendado" ou "padrao" sem a etiqueta:
  - `dell_id_45W.hex` (perfil 45W / ~2.31 A)
  - `dell_id_65W.hex` (perfil 65W / ~3.34 A)
- Grave o `.hex` em um microcontrolador **ATtiny85** (ou Arduino Nano/Pro Mini), ligue GND ao negativo do cabo DC e o pino de dados 1-Wire (com resistor pull-up/protecao conforme `tools/dell_adaptador_id/README.md`) ao pino central `PS_ID` do plugue Dell.
- Resultado: o BIOS A18 passa a exibir `AC Adapter = 45W` (ou `65W`) sem aviso, o EC libera o carregamento nativamente e o `ecchg::Manager` do GiraOS (tick de 250 ms no desktop, sensores vivos via SBS) continua monitorando temperatura, tensao e corrente em tempo real — o `SafeChargeController` (`dell_safe_charge.hpp`) NAO monitora nada em producao (nao e executado; ver Camada 1). **Nao verificado no Inspiron 5558 do Henrique ainda** — e afirmacao a testar (bateria fora, F2 → Device Info → Adapter Type), nao fato.
