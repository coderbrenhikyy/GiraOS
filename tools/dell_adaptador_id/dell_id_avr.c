/* GiraOS — emulador DS2502 para o pino central do carregador Dell (ATmega328P / Arduino Nano 16 MHz).
 * Compilar: avr-gcc -mmcu=atmega328p -DF_CPU=16000000UL -Os -std=gnu11 -Wall -Wextra -Werror dell_id_avr.c -o dell_id.elf
 *           avr-objcopy -O ihex dell_id.elf dell_id.hex  (gravar com avrdude -c arduino -p m328p -P /dev/ttyUSB0 -U flash:w:dell_id.hex)
 * Linha de ID: pino D2 (PD2). DRENO ABERTO: o pino so vai a 0 V ou fica em alta impedancia;
 * NUNCA e ligado em nivel alto (o pull-up e do notebook). Leia o README antes de montar. */
#include <avr/io.h>
#include <avr/interrupt.h>
#include "ds2502_core.h"

#ifndef WATTS
#define WATTS 65            /* 45, 65 ou 90 — NUNCA acima da potencia real do seu carregador */
#endif
#if WATTS != 45 && WATTS != 65 && WATTS != 90
#error "WATTS deve ser 45, 65 ou 90"
#endif

#define OW_BIT   (1 << PD2)
#define LINE_HI  (PIND & OW_BIT)
#define PULL_LOW() (DDRD |= OW_BIT)   /* PORTD.2 permanece 0 -> pino em 0 V */
#define RELEASE()  (DDRD &= (uint8_t)~OW_BIT)

/* Timer1 livre, prescaler 8 -> 2 contagens por microssegundo a 16 MHz. */
#define US(x) ((uint16_t)((x) * 2u))
static inline uint16_t now(void) { return TCNT1; }

static ds_t ds;

/* Espera a linha subir; devolve a duracao do pulso baixo em contagens. */
static uint16_t wait_high_from(uint16_t t0) {
    while (!LINE_HI) { if ((uint16_t)(now() - t0) > US(2000)) break; }
    return (uint16_t)(now() - t0);
}

/* -1 = reset detectado, senao o bit lido. */
static int read_bit(void) {
    while (LINE_HI) { }
    uint16_t t0 = now();
    while ((uint16_t)(now() - t0) < US(25)) { }
    int v = LINE_HI ? 1 : 0;
    uint16_t dur = wait_high_from(t0);
    return dur >= US(400) ? -1 : v;
}

static int write_bit(int v) {
    while (LINE_HI) { }
    uint16_t t0 = now();
    if (!v) { PULL_LOW(); while ((uint16_t)(now() - t0) < US(32)) { } RELEASE(); }
    uint16_t dur = wait_high_from(t0);
    return dur >= US(400) ? -1 : 0;
}

static void presence(void) {
    uint16_t t0 = now();
    while ((uint16_t)(now() - t0) < US(20)) { }
    t0 = now(); PULL_LOW();
    while ((uint16_t)(now() - t0) < US(120)) { }
    RELEASE();
    ds_on_reset(&ds);
}

int main(void) {
    PORTD &= (uint8_t)~OW_BIT; RELEASE();
    TCCR1A = 0; TCCR1B = (1 << CS11); /* /8 */
    cli();                            /* tempos de 1-Wire exigem laco sem interrupcoes */
    if (ds_setup(&ds, WATTS) != 0) for (;;) { }
    for (;;) {
        /* espera um pulso de reset (>= 400 us em baixo) */
        while (LINE_HI) { }
        if (wait_high_from(now()) < US(400)) continue;
        presence();
        for (;;) {
            int reset = 0;
            if (ds_wants_tx(&ds)) {
                int b = ds_next_tx(&ds);
                for (int i = 0; i < 8 && !reset; ++i) if (write_bit((b >> i) & 1) < 0) reset = 1;
            } else {
                uint8_t b = 0;
                for (int i = 0; i < 8 && !reset; ++i) { int v = read_bit(); if (v < 0) reset = 1; else b |= (uint8_t)(v << i); }
                if (!reset) ds_on_byte(&ds, b);
            }
            if (reset) { presence(); }
        }
    }
}
