/* Teste de host: gcc -std=c11 -Wall -Wextra -Werror teste_host.c -o t && ./t */
#include <stdio.h>
#include "ds2502_core.h"
static int fails = 0;
#define CHECK(c, m) do { if (c) printf("OK   %s\n", m); else { printf("FALHA %s\n", m); ++fails; } } while (0)
int main(void) {
    ds_t d;
    uint8_t q[3] = { 0xF0, 0x08, 0x00 };
    CHECK(ds_crc8(q, 3) == 0xFB, "CRC8-Maxim(F0 08 00) == 0xFB (igual ao projeto de referencia)");
    CHECK(ds_setup(&d, 120) == -1, "recusa potencia inexistente (120 W)");
    int ws[3] = { 45, 65, 90 };
    for (int k = 0; k < 3; ++k) {
        ds_setup(&d, ws[k]);
        ds_on_reset(&d); ds_on_byte(&d, 0xCC); ds_on_byte(&d, 0xF0); ds_on_byte(&d, 0x08); ds_on_byte(&d, 0x00);
        int crc = ds_next_tx(&d), a = ds_next_tx(&d), b = ds_next_tx(&d), c = ds_next_tx(&d);
        char want[4]; snprintf(want, 4, "%03d", ws[k]);
        char m[96]; snprintf(m, sizeof m, "%d W: CRC 0xFB e dados '%c%c%c'", ws[k], a, b, c);
        CHECK(crc == 0xFB && a == want[0] && b == want[1] && c == want[2], m);
        uint8_t page[24]; page[0] = a; page[1] = b; page[2] = c;
        for (int i = 3; i < 24; ++i) page[i] = (uint8_t)ds_next_tx(&d);
        int tail = ds_next_tx(&d);
        CHECK(tail == ds_crc8(page, 24), "CRC dos dados ate o fim da pagina confere");
        CHECK(ds_next_tx(&d) == -1, "nada alem do CRC final");
    }
    ds_setup(&d, 65); ds_on_reset(&d); ds_on_byte(&d, 0x33);
    uint8_t rom[8]; for (int i = 0; i < 8; ++i) rom[i] = (uint8_t)ds_next_tx(&d);
    CHECK(rom[0] == 0x09 && ds_crc8(rom, 8) == 0, "Read ROM: familia 0x09 e CRC da ROM valido");
    ds_on_reset(&d); ds_on_byte(&d, 0x55); for (int i = 0; i < 8; ++i) ds_on_byte(&d, rom[i]);
    ds_on_byte(&d, 0xF0); ds_on_byte(&d, 0); ds_on_byte(&d, 0);
    ds_next_tx(&d); { int x = ds_next_tx(&d); CHECK(x == 'D', "Match ROM + leitura do endereco 0 devolve 'D'"); }
    ds_on_reset(&d); ds_on_byte(&d, 0x55); ds_on_byte(&d, 0x77);
    CHECK(!ds_wants_tx(&d), "Match ROM com ROM errada: fica em silencio");
    ds_on_reset(&d); ds_on_byte(&d, 0xCC); ds_on_byte(&d, 0xF0); ds_on_byte(&d, 0xFF); ds_on_byte(&d, 0x00);
    ds_next_tx(&d); CHECK(ds_next_tx(&d) == -1, "endereco fora da memoria: so o CRC do comando");
    printf("%s (%d falha(s))\n", fails ? "FALHOU" : "TUDO OK", fails);
    return fails != 0;
}
