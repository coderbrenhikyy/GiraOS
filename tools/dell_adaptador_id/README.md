# Identificação do carregador Dell (emulador DS2502) — LEIA TUDO ANTES

## O problema real do Inspiron 5558
O pino central do conector Dell não leva energia: é uma linha **1-Wire** ligada a um chip
DS2501/DS2502 dentro do carregador original. O EC (controlador embarcado) do notebook lê dele
a potência ("045", "065" ou "090" nos bytes 8–10 da memória). Sem essa resposta o EC:

1. mostra "The AC power adapter wattage and type cannot be determined";
2. **não carrega a bateria** (decisão do firmware do EC, fora do alcance de qualquer sistema operacional);
3. liga o BD PROCHOT e derruba a CPU para ~800 MHz.

O GiraOS resolve o item 3 em software (comando `desempenho`, equivalente ao ThrottleStop).
Os itens 1 e 2 **só se resolvem no hardware**, porque o EC decide sozinho, antes mesmo de qualquer
sistema carregar. Por isso não existe "driver" que faça um carregador não identificado carregar.
O que estiver escrito em contrário é falso ou perigoso (ver "O que foi rejeitado").

## Soluções, da mais segura para a menos
1. **Carregador Dell original** (65 W, conector 4,5 mm), ou um paralelo de boa marca **com chip de ID**.
2. **Testar o cabo/pino central** do carregador atual: um pino central partido dá exatamente esse erro.
3. **Chip DS2502 já programado** ("chip carregador Dell DS2502") soldado no plugue do carregador.
4. **Este emulador** (Arduino Nano) — para quem sabe soldar e medir.

## Como funciona este emulador
- `ds2502_core.h`: protocolo DS2502 completo em bytes (Read ROM 0x33, Skip ROM 0xCC, Match ROM 0x55,
  Read Memory 0xF0 + endereço + CRC8-Maxim), memória com a string Dell (`DELL00AC065195033CN…`).
- `dell_id_avr.c`: tempos 1-Wire (reset ≥ 400 µs, presença de 120 µs, amostragem a 25 µs, bit 0 = 32 µs
  em baixo) para ATmega328P a 16 MHz. **Dreno aberto**: o pino só vai a 0 V ou fica solto, nunca em nível alto.
- `teste_host.c`: 15 verificações no PC; a principal: CRC8(F0 08 00) = **0xFB**, o mesmo valor do projeto
  que já funciona na prática ([seky2205/Hacking-dell-charger](https://github.com/seky2205/Hacking-dell-charger)),
  o que confirma que o notebook pede 3 bytes a partir do endereço 8.

```
gcc -std=c11 -Wall -Wextra -Werror teste_host.c -o t && ./t
avrdude -c arduino -p m328p -P /dev/ttyUSB0 -b 57600 -U flash:w:dell_id_65W.hex
```
(`-b 115200` em Nanos com bootloader novo.) Arquivos prontos: `dell_id_45W.hex`, `dell_id_65W.hex`, `dell_id_90W.hex`.

## Ligação
```
 Notebook (conector)         Arduino Nano
 pino central (ID) ───────── D2
 carcaça (GND)    ───────── GND
 Nano alimentado por um conversor buck 19,5 V -> 5 V a partir do próprio carregador
```
Sem resistor de pull-up: o notebook já tem o dele.

## Regras de segurança (não negociáveis)
- **Anuncie no máximo a potência REAL do seu carregador** (veja a etiqueta). Se ele é de 65 W, use
  `dell_id_65W.hex`. Anunciar 90 W num carregador de 65 W faz o notebook puxar mais corrente do que ele
  aguenta: aquecimento, desligamentos e risco de incêndio. O firmware recusa valores diferentes de 45/65/90.
- Use apenas carregador de **19,5 V** com corrente nominal ≥ 3,34 A (65 W).
- Bateria estufada, com mais de ~5 anos ou que esquenta: troque a bateria, não contorne a proteção.
- Teste primeiro com a bateria fora. Depois confira no setup (F2 → Device Info → Adapter Type) e no GiraOS
  (comando `diagnostico` com o carregador ligado e desligado: o relatório mostra a RAM do EC nos dois casos).

## O que foi rejeitado, e por quê
- **Escrever no EC ou no CI carregador (SMBus do EC) a partir do sistema**: o EC reprograma o carregador
  a cada poucos segundos, os registros não são documentados pela Dell, e corrente/tensão de carga errada
  em íon-lítio causa incêndio. O GiraOS **só lê** o EC (para diagnóstico) e nunca escreve.
- **Desligar o BD PROCHOT sem vigilância**: o GiraOS só desliga com o vigia térmico ativo, que restaura
  os valores de fábrica se a CPU chegar a TjMax − 5 °C.

## Limites deste trabalho
O núcleo de protocolo foi testado no PC e o firmware compila sem avisos para o ATmega328P, mas o tempo
de bit **não foi validado num osciloscópio nem num Inspiron real** neste ambiente. Verifique no aparelho.
