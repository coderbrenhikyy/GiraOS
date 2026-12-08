#pragma once
// GiraLink L1 — sealed box X25519 + HKDF-SHA256 + AES-256-GCM.
//
// Construcao (documentada; o lado Python em work/gira-link/l1_sealedbox.py
// implementa exatamente a mesma):
//   eph_priv <- aleatorio (32 B), eph_pub = X25519(eph_priv, base)
//   shared   = X25519(eph_priv, pub_destinatario)   [recusado se == 0]
//   prk      = HKDF-Extract(salt=eph_pub, ikm=shared)
//   key      = HKDF-Expand(prk, info="gira-link/sealed-box/v1", 32)
//   ct||tag  = AES-256-GCM(key, nonce[12], aad, pt)
//   (H7: o rotulo antigo dizia AES-128-GCM, mas a chave derivada tem 32 B
//   e AesGcm::seal(key, 32, ...) usa 14 rounds — AES-256-GCM de verdade.)
//   saida    = eph_pub || nonce || ct||tag
// A chave efemera, o shared e a chave derivada sao apagados com wipe().
// NUNCA usar a mascara PBKDF2 do prototipo mailbox.py (stand-in, ~20 bits);
// aqui a seguranca vem do X25519, nao do codigo de 6 digitos (o codigo so
// autentica o pareamento — ver identity.hpp — nao cifra nada).
#include "../../include/types.hpp"
#include "../../kernel/crypto/sha2.hpp"
#include "../../kernel/crypto/x25519.hpp"
#include "../../kernel/crypto/aes.hpp"

namespace giralink {

inline constexpr size_t SEALED_EPH_PUB = 32;
inline constexpr size_t SEALED_NONCE = 12;
inline constexpr size_t SEALED_TAG = 16;
inline constexpr size_t SEALED_OVERHEAD = SEALED_EPH_PUB + SEALED_NONCE + SEALED_TAG;

// Entropia do chamador: preenche `n` bytes aleatorios. Em producao, um
// wrapper de crypto::rng().fill_ephemeral(); em testes, um PRNG fixo.
using EntropyFill = bool (*)(void* out, size_t n);

namespace detail {
inline bool all_zero(const uint8_t* p, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= p[i];
    return d == 0;
}
inline bool sealed_derive(const uint8_t eph_pub[32], const uint8_t shared[32], uint8_t key[32]) {
    uint8_t prk[32]{};
    crypto::hkdf_extract<crypto::Sha256>(eph_pub, 32, shared, 32, prk);
    static constexpr char INFO[] = "gira-link/sealed-box/v1";
    bool ok = crypto::hkdf_expand<crypto::Sha256>(prk, 32, INFO, sizeof(INFO) - 1, key, 32);
    crypto::wipe(prk, sizeof(prk));
    return ok;
}
} // namespace detail

// Sela `pt` (n bytes) para `pub[32]`. `out` precisa de n + SEALED_OVERHEAD
// bytes; `out_len` recebe o tamanho escrito. `aad` pode ser nulo/0.
// Retorna false se a pub for invalida, a entropia falhar ou o buffer for curto.
inline bool sealed_seal(const uint8_t pub[32], const uint8_t* pt, size_t n,
                        const uint8_t* aad, size_t aad_len,
                        EntropyFill fill, uint8_t* out, size_t out_cap, size_t& out_len) {
    out_len = 0;
    if (!pub || !pt || !fill || !out || n + SEALED_OVERHEAD > out_cap) return false;
    if (detail::all_zero(pub, 32)) return false;  // ponto de ordem baixa / nulo
    uint8_t eph_priv[32]{}, eph_pub[32]{}, nonce[12]{}, shared[32]{}, key[32]{};
    if (!fill(eph_priv, sizeof(eph_priv)) || !fill(nonce, sizeof(nonce))) {
        crypto::wipe(eph_priv, sizeof(eph_priv));
        return false;
    }
    crypto::x25519_base(eph_pub, eph_priv);
    crypto::x25519(shared, eph_priv, pub);
    crypto::wipe(eph_priv, sizeof(eph_priv));
    bool ok = false;
    if (!detail::all_zero(shared, 32) && detail::sealed_derive(eph_pub, shared, key)) {
        memcpy(out, eph_pub, 32);
        memcpy(out + 32, nonce, 12);
        ok = crypto::AesGcm::seal(key, 32, nonce, aad, aad_len, pt, n, out + 44);
        if (ok) out_len = n + SEALED_OVERHEAD;
    }
    crypto::wipe(shared, sizeof(shared));
    crypto::wipe(key, sizeof(key));
    crypto::wipe(nonce, sizeof(nonce));
    if (!ok) crypto::wipe(out, n + SEALED_OVERHEAD);
    return ok;
}

// Abre um blob `in` (eph_pub || nonce || ct||tag) com a privada `priv[32]`.
// `out` precisa de (in_len - OVERHEAD) bytes. Retorna false em qualquer
// adulteracao (tag, eph_pub invalida, privada errada) sem vazar o motivo.
inline bool sealed_open(const uint8_t priv[32], const uint8_t* in, size_t in_len,
                        const uint8_t* aad, size_t aad_len,
                        uint8_t* out, size_t out_cap, size_t& out_len) {
    out_len = 0;
    if (!priv || !in || !out || in_len < SEALED_OVERHEAD) return false;
    if (detail::all_zero(in, 32)) return false;  // eph_pub invalida
    const uint8_t* eph_pub = in;
    const uint8_t* nonce = in + 32;
    const uint8_t* ct = in + 44;
    size_t ct_len = in_len - 44;  // ct || tag
    if (ct_len - SEALED_TAG > out_cap) return false;
    uint8_t shared[32]{}, key[32]{};
    crypto::x25519(shared, priv, eph_pub);
    bool ok = false;
    if (!detail::all_zero(shared, 32) && detail::sealed_derive(eph_pub, shared, key)) {
        ok = crypto::AesGcm::open(key, 32, nonce, aad, aad_len, ct, ct_len, out);
        if (ok) out_len = ct_len - SEALED_TAG;
    }
    crypto::wipe(shared, sizeof(shared));
    crypto::wipe(key, sizeof(key));
    if (!ok) crypto::wipe(out, out_cap);
    return ok;
}

} // namespace giralink
