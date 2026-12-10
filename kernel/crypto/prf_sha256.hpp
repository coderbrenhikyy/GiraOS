#pragma once
// KDF/PRF baseado em SHA-256 (sha256-prf.c da referencia publica, IEEE 802.11-2020 KDF):
//   T_i = HMAC-SHA256(key, LE16(i) || label || data || LE16(bits)), i = 1, 2, ...
// Usado para o PTK do 4-way com AKM SAE (WPA3) e para KCK||PMK do SAE.
#include "sha2.hpp"

namespace crypto {

inline void sha256_prf(const uint8_t* key, size_t klen, const char* label, size_t llen,
                       const uint8_t* data, size_t dlen, uint8_t* out, size_t out_len) {
    const uint16_t bits = static_cast<uint16_t>(out_len * 8);
    uint16_t counter = 1;
    size_t pos = 0;
    while (pos < out_len) {
        uint8_t ctr_le[2] = {static_cast<uint8_t>(counter & 0xFF), static_cast<uint8_t>(counter >> 8)};
        uint8_t bits_le[2] = {static_cast<uint8_t>(bits & 0xFF), static_cast<uint8_t>(bits >> 8)};
        Hmac<Sha256> h;
        h.init(key, klen);
        h.update(ctr_le, 2);
        h.update(label, llen);
        h.update(data, dlen);
        h.update(bits_le, 2);
        uint8_t t[32];
        h.final(t);
        size_t take = out_len - pos < 32 ? out_len - pos : 32;
        for (size_t i = 0; i < take; ++i) out[pos + i] = t[i];
        wipe(t, sizeof(t));
        pos += take;
        ++counter;
    }
}

} // namespace crypto
