#pragma once
// GiraOS Elite v1.10 — AES-128/256 em modo CBC: DECIFRAGEM (FIPS 197 §5.3, NIST SP 800-38A §6.2).
//
// Uso: segmentos HLS "METHOD=AES-128" (RFC 8216 §4.3.2.4 e §5.2): o segmento inteiro e
// cifrado em AES-128-CBC com preenchimento PKCS#7; IV = atributo IV da tag ou, se ausente,
// o numero de sequencia de midia do segmento em 128 bits big-endian.
//
// Cifra inversa (FIPS 197 §5.3):
//   s = in ^ w[Nr];  para r = Nr-1 .. 1: s = InvMixColumns(InvSubBytes(InvShiftRows(s)) ^ w[r]);
//   out = InvSubBytes(InvShiftRows(s)) ^ w[0].
// CBC (SP 800-38A): P_i = D_K(C_i) ^ C_{i-1}, C_0 = IV.
//
// Despacho:
//   x86_64 com AES-NI: aesdec/aesdeclast com chaves da cifra inversa equivalente
//     (dk[0] = w[Nr], dk[i] = InvMixColumns(w[Nr-i]) = aesimc, dk[Nr] = w[0]).
//   Demais (ARM64, ARMv7, RISC-V, x86 sem AES-NI): software com S-box inversa em tabela
//     de 256 bytes derivada da S-box em tempo constante. A tabela NAO e tempo constante:
//     aceitavel aqui porque a chave HLS e entregue em claro ao cliente (nao ha segredo a
//     proteger de canais laterais locais); o AES-GCM do TLS continua 100% tempo constante.
#include "aes.hpp"

namespace crypto {

class AesCbcDecryptor {
public:
    bool set_key(const uint8_t* key, size_t len) {
        if (!enc_.set_key(key, len)) return false;
        build_inv_sbox();
#if defined(GIRA_X86_CRYPTO)
        ni_ = Aes::use_aesni();
        if (ni_) prepare_ni();
#endif
        return true;
    }
    // Decifra n bytes (multiplo de 16) no proprio buffer; iv e atualizado (encadeamento
    // entre chamadas sucessivas do mesmo segmento). Devolve false se n % 16 != 0.
    bool decrypt(uint8_t* buf, size_t n, uint8_t iv[16]) const {
        if (n % 16) return false;
        uint8_t prev[16], cur[16], out[16];
        memcpy(prev, iv, 16);
        for (size_t off = 0; off < n; off += 16) {
            memcpy(cur, buf + off, 16);
            block(cur, out);
            for (int i = 0; i < 16; ++i) buf[off + i] = static_cast<uint8_t>(out[i] ^ prev[i]);
            memcpy(prev, cur, 16);
        }
        memcpy(iv, prev, 16);
        return true;
    }
    // PKCS#7 (RFC 5652 §6.3): ultimo byte k em 1..16 e os k ultimos bytes valem k.
    // Devolve o tamanho sem preenchimento, ou SIZE_MAX se o preenchimento e invalido.
    static size_t pkcs7_unpad(const uint8_t* buf, size_t n) {
        if (!n || n % 16) return static_cast<size_t>(-1);
        uint8_t k = buf[n - 1];
        if (k < 1 || k > 16) return static_cast<size_t>(-1);
        for (size_t i = n - k; i < n; ++i) if (buf[i] != k) return static_cast<size_t>(-1);
        return n - k;
    }
    void block(const uint8_t in[16], uint8_t out[16]) const {
#if defined(GIRA_X86_CRYPTO)
        if (ni_ && Aes::use_aesni()) { block_ni(in, out); return; }
#endif
        block_sw(in, out);
    }
    void block_sw(const uint8_t in[16], uint8_t out[16]) const {
        const int R = enc_.rounds;
        uint8_t s[16], t[16];
        for (int i = 0; i < 16; ++i) s[i] = static_cast<uint8_t>(in[i] ^ rkb(R, i));
        for (int r = R - 1; r >= 0; --r) {
            // InvShiftRows + InvSubBytes: a linha 'row' gira 'row' posicoes para a direita
            for (int c = 0; c < 4; ++c)
                for (int row = 0; row < 4; ++row)
                    t[4 * ((c + row) % 4) + row] = inv_sbox()[s[4 * c + row]];
            for (int i = 0; i < 16; ++i) t[i] = static_cast<uint8_t>(t[i] ^ rkb(r, i));
            if (r) inv_mix(t);
            memcpy(s, t, 16);
        }
        memcpy(out, s, 16);
    }
    static const uint8_t* inv_sbox() { return inv_tab(); }
    bool hardware() const {
#if defined(GIRA_X86_CRYPTO)
        return ni_ && Aes::use_aesni();
#else
        return false;
#endif
    }
    const Aes& encryptor() const { return enc_; }

private:
    Aes enc_;
#if defined(GIRA_X86_CRYPTO)
    bool ni_ = false;
    uint8_t dk_[15][16] = {};
#endif

    uint8_t rkb(int r, int i) const { return static_cast<uint8_t>(enc_.rk[4 * r + i / 4] >> (24 - 8 * (i % 4))); }

    static uint8_t* inv_tab() { static uint8_t t[256]; return t; }
    static bool& inv_ready() { static bool b = false; return b; }
    static void build_inv_sbox() {
        if (inv_ready()) return;
        uint8_t* t = inv_tab();
        for (int x = 0; x < 256; ++x) t[Aes::ct_sbox(static_cast<uint8_t>(x))] = static_cast<uint8_t>(x);
        inv_ready() = true;
    }
    static inline uint8_t xt(uint8_t x) { return Aes::xt(x); }
    // InvMixColumns por coluna: [0e 0b 0d 09] circulante. Fatoracao classica:
    //   u = xt(xt(a0 ^ a2)), v = xt(xt(a1 ^ a3)); a0^=u a1^=v a2^=u a3^=v; depois MixColumns.
    static void inv_mix(uint8_t* t) {
        for (int c = 0; c < 4; ++c) {
            uint8_t* a = t + 4 * c;
            uint8_t u = xt(xt(static_cast<uint8_t>(a[0] ^ a[2])));
            uint8_t v = xt(xt(static_cast<uint8_t>(a[1] ^ a[3])));
            a[0] ^= u; a[1] ^= v; a[2] ^= u; a[3] ^= v;
            uint8_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], all = static_cast<uint8_t>(a0 ^ a1 ^ a2 ^ a3);
            a[0] = static_cast<uint8_t>(a0 ^ all ^ xt(static_cast<uint8_t>(a0 ^ a1)));
            a[1] = static_cast<uint8_t>(a1 ^ all ^ xt(static_cast<uint8_t>(a1 ^ a2)));
            a[2] = static_cast<uint8_t>(a2 ^ all ^ xt(static_cast<uint8_t>(a2 ^ a3)));
            a[3] = static_cast<uint8_t>(a3 ^ all ^ xt(static_cast<uint8_t>(a3 ^ a0)));
        }
    }
#if defined(GIRA_X86_CRYPTO)
    __attribute__((target("aes,sse2"))) void prepare_ni() {
        const int R = enc_.rounds;
        for (int i = 0; i <= R; ++i) {
            __m128i k = Aes::load_rk_ni(enc_.rk + 4 * (R - i));
            if (i > 0 && i < R) k = _mm_aesimc_si128(k);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dk_[i]), k);
        }
    }
    __attribute__((target("aes,sse2"))) void block_ni(const uint8_t in[16], uint8_t out[16]) const {
        const int R = enc_.rounds;
        __m128i m = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in)),
                                  _mm_loadu_si128(reinterpret_cast<const __m128i*>(dk_[0])));
        for (int i = 1; i < R; ++i) m = _mm_aesdec_si128(m, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dk_[i])));
        m = _mm_aesdeclast_si128(m, _mm_loadu_si128(reinterpret_cast<const __m128i*>(dk_[R])));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out), m);
    }
#endif
};

// IV implicito do HLS (RFC 8216 §5.2): numero de sequencia em 128 bits big-endian.
inline void hls_iv_from_sequence(uint64_t seq, uint8_t iv[16]) {
    for (int i = 0; i < 8; ++i) iv[i] = 0;
    for (int i = 0; i < 8; ++i) iv[15 - i] = static_cast<uint8_t>(seq >> (8 * i));
}
// IV explicito "0x" + ate 32 digitos hex (alinhado a direita). false se invalido.
inline bool hls_iv_parse(const char* s, uint8_t iv[16]) {
    if (!s || s[0] != '0' || (s[1] != 'x' && s[1] != 'X')) return false;
    s += 2;
    size_t n = 0; while (s[n]) ++n;
    if (!n || n > 32) return false;
    for (int i = 0; i < 16; ++i) iv[i] = 0;
    for (size_t k = 0; k < n; ++k) {
        char c = s[n - 1 - k];
        int v = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) return false;
        iv[15 - k / 2] = static_cast<uint8_t>(iv[15 - k / 2] | (v << ((k % 2) * 4)));
    }
    return true;
}

}  // namespace crypto

