/* GiraOS — nucleo portavel do emulador DS2502 (ID do carregador Dell).
 * Camada de BYTES (independente de microcontrolador): o sketch .ino cuida dos bits/tempos
 * do 1-Wire e chama ds_on_reset()/ds_on_byte()/ds_next_tx(). Testado no host (teste_host.c).
 * Protocolo (datasheet Maxim DS2502): ROM 0x33 Read ROM, 0xCC Skip ROM, 0x55 Match ROM;
 * Memoria 0xF0 Read Memory: TA1 TA2 -> CRC8(cmd,TA1,TA2) -> dados ate o fim da pagina
 * de 32 bytes -> CRC8 dos dados. */
#ifndef DS2502_CORE_H
#define DS2502_CORE_H
#include <stdint.h>
#include <string.h>

#define DS_MEM 128

static inline uint8_t ds_crc8(const uint8_t* p, int n) {
    uint8_t c = 0;
    for (int i = 0; i < n; ++i) {
        uint8_t b = p[i];
        for (int k = 0; k < 8; ++k) { uint8_t mix = (c ^ b) & 1; c >>= 1; if (mix) c ^= 0x8C; b >>= 1; }
    }
    return c;
}

typedef enum { DS_IDLE, DS_ROMCMD, DS_MATCH, DS_FUNC, DS_ADDR1, DS_ADDR2, DS_TX, DS_DONE } ds_state_t;

typedef struct {
    uint8_t rom[8];
    uint8_t mem[DS_MEM];
    ds_state_t st;
    uint8_t addr_lo, addr_hi, match_i, crc_acc;
    uint8_t tx[3 + DS_MEM + 1];
    int tx_len, tx_pos;
    uint8_t cmdbuf[3];
} ds_t;

/* Monta a memoria com a string de identificacao Dell. `watts` = 45, 65 ou 90.
 * Retorna 0 se ok, -1 se valor nao suportado. NUNCA use um valor maior que o real
 * do seu carregador: o notebook passaria a puxar mais corrente do que ele aguenta. */
static inline int ds_setup(ds_t* d, int watts) {
    const char* id;
    if (watts == 45) id = "DELL00AC045195023CN0CDF577243865Q27F2A05";
    else if (watts == 65) id = "DELL00AC065195033CN0MGJN966161R23HA2A05";
    else if (watts == 90) id = "DELL00AC090195046CN0C80234866161R23HA2A05";
    else return -1;
    memset(d, 0, sizeof *d);
    memset(d->mem, 0xFF, DS_MEM);
    memcpy(d->mem, id, strlen(id));
    static const uint8_t rom7[7] = { 0x09, 0x47, 0x2A, 0x11, 0x55, 0x00, 0x00 }; /* familia 0x09 = DS2502 */
    memcpy(d->rom, rom7, 7);
    d->rom[7] = ds_crc8(d->rom, 7);
    d->st = DS_IDLE;
    return 0;
}

static inline void ds_on_reset(ds_t* d) { d->st = DS_ROMCMD; d->tx_len = d->tx_pos = 0; }

/* Byte recebido do mestre (notebook). */
static inline void ds_on_byte(ds_t* d, uint8_t b) {
    switch (d->st) {
    case DS_ROMCMD:
        if (b == 0xCC) d->st = DS_FUNC;
        else if (b == 0x33) { memcpy(d->tx, d->rom, 8); d->tx_len = 8; d->tx_pos = 0; d->st = DS_TX; }
        else if (b == 0x55) { d->match_i = 0; d->st = DS_MATCH; }
        else d->st = DS_DONE;
        break;
    case DS_MATCH:
        if (b != d->rom[d->match_i]) { d->st = DS_DONE; break; }
        if (++d->match_i == 8) d->st = DS_FUNC;
        break;
    case DS_FUNC:
        if (b == 0xF0) { d->cmdbuf[0] = b; d->st = DS_ADDR1; } else d->st = DS_DONE;
        break;
    case DS_ADDR1: d->cmdbuf[1] = d->addr_lo = b; d->st = DS_ADDR2; break;
    case DS_ADDR2: {
        d->cmdbuf[2] = d->addr_hi = b;
        int a = d->addr_lo | (d->addr_hi << 8);
        int n = 0;
        d->tx[n++] = ds_crc8(d->cmdbuf, 3);
        int start = n;
        if (a < DS_MEM) {
            int end = (a / 32 + 1) * 32;        /* ate o fim da pagina */
            for (int i = a; i < end; ++i) d->tx[n++] = d->mem[i];
            d->tx[n] = ds_crc8(d->tx + start, n - start); ++n;
        }
        d->tx_len = n; d->tx_pos = 0; d->st = DS_TX;
        break;
    }
    default: break;
    }
}

/* Proximo byte a transmitir (-1 se nada). O sketch envia bit a bit nos time slots de leitura. */
static inline int ds_next_tx(ds_t* d) {
    if (d->st != DS_TX || d->tx_pos >= d->tx_len) return -1;
    return d->tx[d->tx_pos++];
}
static inline int ds_wants_tx(const ds_t* d) { return d->st == DS_TX && d->tx_pos < d->tx_len; }
#endif
