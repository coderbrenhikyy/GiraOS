#pragma once
// [v2.6 / v4.1] PBKDF2-HMAC-SHA256 (RFC 8018 §5.2) e o formato de senha da conta criada
// pelo instalador:  pbkdf2-sha256$<iteracoes>$<sal 16 B hex>$<chave 32 B hex>
// Padrao v4.1: 310.000 iteracoes (OWASP 2023/2026), comparacao em tempo constante
// e limpeza imediata de segredos em memoria com barreira volatil (secure_zero).
#include "sha2.hpp"

namespace pbkdf2 {

inline void sha256(const void* pw, size_t pl, const void* salt, size_t sl, uint32_t iter, uint8_t* out, size_t olen) {
    if (!out || olen == 0 || iter == 0) return;
    using H = crypto::Hmac<crypto::Sha256>;
    // Pre-computa os estados interno/externo da chave uma unica vez.
    H base; base.init(pw, pl);
    uint32_t blk = 1;
    size_t done = 0;
    uint8_t u[32]{}, t[32]{};
    while (done < olen) {
        uint8_t ctr[4] = {static_cast<uint8_t>(blk >> 24), static_cast<uint8_t>(blk >> 16), static_cast<uint8_t>(blk >> 8), static_cast<uint8_t>(blk)};
        H h = base; h.update(salt, sl); h.update(ctr, 4); h.final(u);
        crypto::secure_zero(&h, sizeof(h));
        memcpy(t, u, 32);
        H h2;
        for (uint32_t i = 1; i < iter; ++i) {
            h2 = base; h2.update(u, 32); h2.final(u);
            for (int k = 0; k < 32; ++k) t[k] ^= u[k];
        }
        crypto::secure_zero(&h2, sizeof(h2));
        size_t take = olen - done < 32 ? olen - done : 32;
        memcpy(out + done, t, take);
        done += take; ++blk;
    }
    crypto::secure_zero(u, sizeof(u));
    crypto::secure_zero(t, sizeof(t));
    crypto::secure_zero(&base, sizeof(base));
}

constexpr uint32_t DEFAULT_ITER = 310000;  // OWASP 2023/2026 (PBKDF2-HMAC-SHA256)

inline void hex(const uint8_t* d, size_t n, char* out) {
    static const char H[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) { out[i * 2] = H[d[i] >> 4]; out[i * 2 + 1] = H[d[i] & 15]; }
    out[n * 2] = 0;
}
inline int unhex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }

// out >= 128 bytes. Preserva iter explicito para testes rapidos; padrao em producao = DEFAULT_ITER (310.000).
inline void make_record(const char* pw, const uint8_t salt[16], uint32_t iter, char* out, size_t cap) {
    if (!pw || !salt || !out || cap == 0 || iter == 0) return;
    uint8_t dk[32]{};
    sha256(pw, kstd::strlen(pw), salt, 16, iter, dk, 32);
    char sh[33]{}, dh[65]{};
    hex(salt, 16, sh); hex(dk, 32, dh);
    kstd::strcpy_safe(out, "pbkdf2-sha256$", cap);
    kstd::cat_u64(out, iter, cap);
    kstd::strcat_safe(out, "$", cap); kstd::strcat_safe(out, sh, cap);
    kstd::strcat_safe(out, "$", cap); kstd::strcat_safe(out, dh, cap);
    crypto::secure_zero(dk, sizeof(dk));
    crypto::secure_zero(dh, sizeof(dh));
}

inline bool verify(const char* pw, const char* rec, uint32_t min_iter = 10000) {
    if (!pw || !rec || !kstd::starts_with(rec, "pbkdf2-sha256$")) return false;
    const char* p = rec + 14;
    uint32_t iter = 0;
    while (*p >= '0' && *p <= '9') { iter = iter * 10 + static_cast<uint32_t>(*p - '0'); if (iter > 10000000) return false; ++p; }
    if (*p++ != '$' || iter == 0 || iter < min_iter) return false;
    uint8_t salt[16]{}, want[32]{}, got[32]{};
    bool ok = false;
    for (int i = 0; i < 16; ++i) {
        int a = unhex(p[i * 2]), b = a >= 0 ? unhex(p[i * 2 + 1]) : -1;
        if (b < 0) goto cleanup;
        salt[i] = static_cast<uint8_t>(a * 16 + b);
    }
    p += 32;
    if (*p++ != '$') goto cleanup;
    for (int i = 0; i < 32; ++i) {
        int a = unhex(p[i * 2]), b = a >= 0 ? unhex(p[i * 2 + 1]) : -1;
        if (b < 0) goto cleanup;
        want[i] = static_cast<uint8_t>(a * 16 + b);
    }
    if (p[64] != '\0') goto cleanup;
    sha256(pw, kstd::strlen(pw), salt, 16, iter, got, 32);
    ok = crypto::ct_equal(want, got, 32);
cleanup:
    crypto::secure_zero(salt, sizeof(salt));
    crypto::secure_zero(want, sizeof(want));
    crypto::secure_zero(got, sizeof(got));
    return ok;
}

} // namespace pbkdf2
