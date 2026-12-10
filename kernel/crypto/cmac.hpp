#pragma once
// AES-128-CMAC (RFC 4493). Usado no MIC do EAPOL-Key do WPA3-SAE (descritor
// versao 3, IEEE 802.11-2020). Sem dependencias alem de aes.hpp.
#include "aes.hpp"
#include "sha2.hpp"

namespace crypto {

// Dobra em GF(2^128): out = in << 1, com XOR de 0x87 se o bit alto saiu.
inline void cmac_dbl(const uint8_t in[16], uint8_t out[16]) {
    uint8_t carry = static_cast<uint8_t>(in[0] >> 7);
    for (int i = 0; i < 15; ++i) out[i] = static_cast<uint8_t>((in[i] << 1) | (in[i + 1] >> 7));
    out[15] = static_cast<uint8_t>((in[15] << 1) ^ (carry ? 0x87 : 0x00));
}

inline void aes_cmac128(const uint8_t key[16], const uint8_t* msg, size_t n, uint8_t out[16]) {
    Aes a;
    a.set_key(key, 16);
    uint8_t zero[16] = {}, L[16], K1[16], K2[16];
    a.encrypt(zero, L);
    cmac_dbl(L, K1);
    cmac_dbl(K1, K2);

    // Numero de blocos e se o ultimo esta completo (n > 0 e multiplo de 16).
    size_t blocks = (n + 15) / 16;
    bool last_full = n != 0 && (n % 16) == 0;
    if (blocks == 0) blocks = 1;

    uint8_t x[16] = {}, blk[16];
    for (size_t b = 0; b + 1 < blocks; ++b) {
        for (int i = 0; i < 16; ++i) blk[i] = static_cast<uint8_t>(x[i] ^ msg[16 * b + size_t(i)]);
        a.encrypt(blk, x);
    }
    // Ultimo bloco: completo -> XOR K1; incompleto -> padding 0x80 00.. e XOR K2.
    size_t off = 16 * (blocks - 1);
    size_t rem = n - off;
    uint8_t last[16] = {};
    if (last_full) {
        for (int i = 0; i < 16; ++i) last[i] = msg[off + size_t(i)];
        for (int i = 0; i < 16; ++i) last[i] ^= K1[i];
    } else {
        for (size_t i = 0; i < rem; ++i) last[i] = msg[off + i];
        last[rem] = 0x80;
        for (int i = 0; i < 16; ++i) last[i] ^= K2[i];
    }
    for (int i = 0; i < 16; ++i) blk[i] = static_cast<uint8_t>(x[i] ^ last[i]);
    a.encrypt(blk, out);

    secure_zero(&a, sizeof(a));
    secure_zero(K1, sizeof(K1));
    secure_zero(K2, sizeof(K2));
    secure_zero(L, sizeof(L));
}

} // namespace crypto
