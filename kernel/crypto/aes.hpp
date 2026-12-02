#pragma once
// AES-128/256 (FIPS 197, so cifragem: o GCM nao usa a decifragem) e o AEAD
// AES-GCM (NIST SP 800-38D).
//
// Limitacao conhecida: a S-box e uma tabela indexada por dados secretos, o que
// permite ataques de temporizacao de cache por quem roda codigo na mesma
// maquina. O GHASH usa multiplicacao bit a bit com mascaras (sem tabelas).
// Uma versao com AES-NI/ARMv8-AES ainda nao foi escrita.
#include "sha2.hpp"

namespace crypto {

struct Aes {
    uint32_t rk[60] = {};
    int      rounds = 0;

    static const uint8_t* sbox() {
        static constexpr uint8_t S[256] = {
            0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76, 0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0,
            0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0, 0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
            0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75, 0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0,
            0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84, 0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
            0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8, 0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5,
            0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2, 0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
            0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb, 0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c,
            0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79, 0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
            0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a, 0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e,
            0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e, 0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
            0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16};
        return S;
    }
    static uint32_t sub_word(uint32_t w) {
        const uint8_t* S = sbox();
        return static_cast<uint32_t>(S[w >> 24]) << 24 | static_cast<uint32_t>(S[(w >> 16) & 255]) << 16 | static_cast<uint32_t>(S[(w >> 8) & 255]) << 8 | S[w & 255];
    }
    bool set_key(const uint8_t* key, size_t len) {
        int nk = len == 16 ? 4 : len == 32 ? 8 : 0;
        if (!nk) return false;
        rounds = nk + 6;
        for (int i = 0; i < nk; ++i) rk[i] = static_cast<uint32_t>(key[4 * i]) << 24 | static_cast<uint32_t>(key[4 * i + 1]) << 16 | static_cast<uint32_t>(key[4 * i + 2]) << 8 | key[4 * i + 3];
        uint32_t rcon = 1;
        for (int i = nk; i < 4 * (rounds + 1); ++i) {
            uint32_t t = rk[i - 1];
            if (i % nk == 0) {
                t = sub_word((t << 8) | (t >> 24)) ^ (rcon << 24);
                rcon = (rcon << 1) ^ ((rcon >> 7) * 0x11b);
            } else if (nk == 8 && i % nk == 4) t = sub_word(t);
            rk[i] = rk[i - nk] ^ t;
        }
        return true;
    }
    static uint8_t xt(uint8_t x) { return static_cast<uint8_t>((x << 1) ^ ((x >> 7) * 0x1b)); }
    void encrypt(const uint8_t in[16], uint8_t out[16]) const {
        const uint8_t* S = sbox();
        uint8_t s[16];
        for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ (rk[i / 4] >> (24 - 8 * (i % 4))));
        for (int r = 1; r <= rounds; ++r) {
            uint8_t t[16];
            for (int c = 0; c < 4; ++c)                        // SubBytes + ShiftRows
                for (int row = 0; row < 4; ++row) t[4 * c + row] = S[s[4 * ((c + row) % 4) + row]];
            if (r != rounds) {                                 // MixColumns
                for (int c = 0; c < 4; ++c) {
                    uint8_t* a = t + 4 * c;
                    uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], all = static_cast<uint8_t>(a0 ^ a1 ^ a2 ^ a3);
                    a[0] = static_cast<uint8_t>(a0 ^ all ^ xt(static_cast<uint8_t>(a0 ^ a1)));
                    a[1] = static_cast<uint8_t>(a1 ^ all ^ xt(static_cast<uint8_t>(a1 ^ a2)));
                    a[2] = static_cast<uint8_t>(a2 ^ all ^ xt(static_cast<uint8_t>(a2 ^ a3)));
                    a[3] = static_cast<uint8_t>(a3 ^ all ^ xt(static_cast<uint8_t>(a3 ^ a0)));
                }
            }
            for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(t[i] ^ (rk[4 * r + i / 4] >> (24 - 8 * (i % 4))));
        }
        memcpy(out, s, 16);
        wipe(s, sizeof(s));
    }
};

struct AesGcm {
    static constexpr size_t TAG = 16;

    // Multiplicacao em GF(2^128) (GCM, bits refletidos), sem desvios dependentes de dados.
    static void gmul(uint8_t x[16], const uint8_t h[16]) {
        uint64_t zh = 0, zl = 0;
        uint64_t vh = 0, vl = 0;
        for (int i = 0; i < 8; ++i) { vh = (vh << 8) | h[i]; vl = (vl << 8) | h[8 + i]; }
        for (int i = 0; i < 128; ++i) {
            uint64_t bit = (x[i / 8] >> (7 - (i % 8))) & 1;
            uint64_t m = 0 - bit;
            zh ^= vh & m; zl ^= vl & m;
            uint64_t lsb = vl & 1;
            vl = (vl >> 1) | (vh << 63);
            vh = (vh >> 1) ^ (0xE100000000000000ULL & (0 - lsb));
        }
        for (int i = 0; i < 8; ++i) { x[i] = static_cast<uint8_t>(zh >> (56 - 8 * i)); x[8 + i] = static_cast<uint8_t>(zl >> (56 - 8 * i)); }
    }
    static void ghash_update(uint8_t y[16], const uint8_t h[16], const uint8_t* d, size_t n) {
        while (n) {
            size_t take = n < 16 ? n : 16;
            for (size_t i = 0; i < take; ++i) y[i] ^= d[i];
            gmul(y, h);
            d += take; n -= take;
        }
    }
    static void ctr(const Aes& a, const uint8_t j0[16], const uint8_t* in, uint8_t* out, size_t n) {
        uint8_t cb[16], ks[16];
        memcpy(cb, j0, 16);
        while (n) {
            for (int i = 15; i >= 12; --i) if (++cb[i]) break;    // inc32
            a.encrypt(cb, ks);
            size_t take = n < 16 ? n : 16;
            for (size_t i = 0; i < take; ++i) out[i] = static_cast<uint8_t>(in[i] ^ ks[i]);
            in += take; out += take; n -= take;
        }
        wipe(ks, sizeof(ks));
    }
    static void tag_of(const Aes& a, const uint8_t j0[16], const uint8_t* aad, size_t alen, const uint8_t* ct, size_t clen, uint8_t tag[16]) {
        uint8_t h[16] = {}, y[16] = {}, lens[16];
        a.encrypt(h, h);
        ghash_update(y, h, aad, alen);
        ghash_update(y, h, ct, clen);
        uint64_t ab = uint64_t(alen) * 8, cb = uint64_t(clen) * 8;
        for (int i = 0; i < 8; ++i) { lens[i] = static_cast<uint8_t>(ab >> (56 - 8 * i)); lens[8 + i] = static_cast<uint8_t>(cb >> (56 - 8 * i)); }
        ghash_update(y, h, lens, 16);
        uint8_t ek[16];
        a.encrypt(j0, ek);
        for (int i = 0; i < 16; ++i) tag[i] = static_cast<uint8_t>(y[i] ^ ek[i]);
        wipe(h, sizeof(h));
    }
    static void j0_of(const uint8_t iv[12], uint8_t j0[16]) { memcpy(j0, iv, 12); j0[12] = j0[13] = j0[14] = 0; j0[15] = 1; }

    static bool seal(const uint8_t* key, size_t klen, const uint8_t iv[12], const uint8_t* aad, size_t alen, const uint8_t* pt, size_t n, uint8_t* out) {
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t j0[16];
        j0_of(iv, j0);
        ctr(a, j0, pt, out, n);
        tag_of(a, j0, aad, alen, out, n, out + n);
        wipe(&a, sizeof(a));
        return true;
    }
    static bool open(const uint8_t* key, size_t klen, const uint8_t iv[12], const uint8_t* aad, size_t alen, const uint8_t* in, size_t n, uint8_t* out) {
        if (n < TAG) return false;
        Aes a;
        if (!a.set_key(key, klen)) return false;
        uint8_t j0[16], tag[16];
        j0_of(iv, j0);
        size_t clen = n - TAG;
        tag_of(a, j0, aad, alen, in, clen, tag);
        bool ok = ct_equal(tag, in + clen, 16);
        if (ok) ctr(a, j0, in, out, clen);
        wipe(&a, sizeof(a));
        return ok;
    }
};

} // namespace crypto
