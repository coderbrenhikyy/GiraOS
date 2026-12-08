#pragma once
// GiraOS Elite v4.1 — Seguranca de dados em repouso:
//   1. Cofre AEAD (ChaCha20-Poly1305) para chaves Bluetooth/SSP (nunca em claro na ESP)
//   2. Hash criptografico por bloco (SHA-256) + raiz Merkle para integridade nao-forjavel
//   3. Metadados OTA A/B com geracao monotonica + anti-rollback (hash canonico sem padding)
//   4. Escrita de CrashDump polling-only, sem alocacao e sem lock (hash canonico sem padding)
//   5. Cofre local de chaves/tokens AES-256-GCM em repouso (padrao FreeLLMAPI:
//      descriptografia por requisicao em memoria + limpeza imediata via secure_zero)
#include "../include/types.hpp"
#include "crypto/sha2.hpp"
#include "crypto/chacha.hpp"
#include "crypto/aes.hpp"
#include "crypto/pbkdf2.hpp"

namespace data_at_rest {

// Barreira volatil para zerar segredos/chaves sem remocao por otimizacao (DSE).
inline void secure_zero(void* p, size_t n) noexcept {
    crypto::secure_zero(p, n);
}

// Guarda RAII minimalista para limpeza garantida ao sair do escopo.
struct ScopedZero {
    void*  ptr;
    size_t len;
    ScopedZero(void* p, size_t n) noexcept : ptr(p), len(n) {}
    ~ScopedZero() noexcept { secure_zero(ptr, len); }
    ScopedZero(const ScopedZero&) = delete;
    ScopedZero& operator=(const ScopedZero&) = delete;
};

namespace detail {
inline void hash_u32_le(crypto::Sha256& h, uint32_t v) noexcept {
    uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu)
    };
    h.update(b, sizeof(b));
}

inline void hash_u64_le(crypto::Sha256& h, uint64_t v) noexcept {
    uint8_t b[8] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8) & 0xFFu),
        static_cast<uint8_t>((v >> 16) & 0xFFu),
        static_cast<uint8_t>((v >> 24) & 0xFFu),
        static_cast<uint8_t>((v >> 32) & 0xFFu),
        static_cast<uint8_t>((v >> 40) & 0xFFu),
        static_cast<uint8_t>((v >> 48) & 0xFFu),
        static_cast<uint8_t>((v >> 56) & 0xFFu)
    };
    h.update(b, sizeof(b));
}
} // namespace detail

// ============================================================ 1. Cofre AEAD para chaves BT/SSP
struct SealedKeyBlob {
    static constexpr uint32_t MAGIC = 0x4B564752u; // "RGVK"
    uint32_t magic = MAGIC;
    uint32_t version = 1;
    uint8_t  nonce[12]{};
    uint8_t  ciphertext[64]{};
    uint8_t  tag[16]{};
    uint16_t plain_len = 0;
};

// Deriva chave de cofre (32 B) via HKDF-SHA256 a partir de segredo do usuario/TPM + sal.
inline void derive_vault_key(const uint8_t* user_secret, size_t secret_len,
                             const uint8_t salt[16], uint8_t out_key[32]) {
    uint8_t prk[32]{};
    ScopedZero prk_guard(prk, sizeof(prk));
    crypto::Hmac<crypto::Sha256>::mac(salt, 16, user_secret, secret_len, prk);
    const uint8_t info[] = "GiraOS-KeyVault-AEAD-v24\x01";
    crypto::Hmac<crypto::Sha256>::mac(prk, 32, info, sizeof(info) - 1, out_key);
}

inline bool seal_key_aead(const uint8_t vault_key[32], const uint8_t nonce[12],
                          const uint8_t* plain, size_t plain_len,
                          const uint8_t* aad, size_t aad_len,
                          SealedKeyBlob& out) {
    if (!vault_key || !nonce || !plain || plain_len == 0 || plain_len > sizeof(out.ciphertext)) return false;
    out = SealedKeyBlob{};
    memcpy(out.nonce, nonce, 12);
    out.plain_len = static_cast<uint16_t>(plain_len);
    uint8_t tmp[80]{};
    ScopedZero tmp_guard(tmp, sizeof(tmp));
    crypto::ChaChaPoly::seal(vault_key, nonce, aad, aad_len, plain, plain_len, tmp);
    memcpy(out.ciphertext, tmp, plain_len);
    memcpy(out.tag, tmp + plain_len, 16);
    return true;
}

inline bool unseal_key_aead(const uint8_t vault_key[32], const SealedKeyBlob& blob,
                            const uint8_t* aad, size_t aad_len,
                            uint8_t* out_plain, size_t out_cap) {
    if (!vault_key || !out_plain || blob.magic != SealedKeyBlob::MAGIC || blob.plain_len == 0 ||
        blob.plain_len > sizeof(blob.ciphertext) || out_cap < blob.plain_len) return false;
    uint8_t tmp[80]{};
    ScopedZero tmp_guard(tmp, sizeof(tmp));
    memcpy(tmp, blob.ciphertext, blob.plain_len);
    memcpy(tmp + blob.plain_len, blob.tag, 16);
    bool ok = crypto::ChaChaPoly::open(vault_key, blob.nonce, aad, aad_len,
                                       tmp, static_cast<size_t>(blob.plain_len) + 16, out_plain);
    if (!ok) secure_zero(out_plain, blob.plain_len);
    return ok;
}

// ============================================================ 2. Raiz Merkle SHA-256 (ate 32 blocos)
inline void compute_merkle_root(const uint8_t block_hashes[][32], size_t count, uint8_t out_root[32]) {
    if (!count) { memset(out_root, 0, 32); return; }
    uint8_t level[32][32]{};
    size_t n = count > 32 ? 32 : count;
    for (size_t i = 0; i < n; ++i) memcpy(level[i], block_hashes[i], 32);
    while (n > 1) {
        size_t next_n = 0;
        for (size_t i = 0; i < n; i += 2) {
            uint8_t pair[64]{};
            memcpy(pair, level[i], 32);
            memcpy(pair + 32, (i + 1 < n) ? level[i + 1] : level[i], 32);
            crypto::Sha256::hash(pair, 64, level[next_n++]);
        }
        n = next_n;
    }
    memcpy(out_root, level[0], 32);
}

// ============================================================ 3. Metadados OTA A/B com Anti-Rollback Monotonico
struct OtaMeta {
    static constexpr uint32_t MAGIC = 0x41544F47u; // "GOTA"
    uint32_t magic = MAGIC;
    uint64_t generation = 0;      // estritamente monotonica
    uint32_t min_security_ver = 1;// anti-rollback: recusa versoes inferiores
    uint32_t active_slot = 0;     // 0=A, 1=B
    uint32_t slot_ver[2] = {1, 0};
    uint8_t  slot_tries[2] = {3, 0};
    uint8_t  boot_fail_streak = 0;// Modo Seguro em 3 falhas
    uint8_t  _pad = 0;
    uint8_t  sha256[32]{};        // integridade canonica dos campos semanticos (zero bytes de padding)
};

// Serializacao canonica little-endian: nunca cobre bytes de padding/lixo da struct.
inline void hash_ota_meta(const OtaMeta& m, uint8_t out[32]) noexcept {
    crypto::Sha256 h;
    detail::hash_u32_le(h, m.magic);
    detail::hash_u64_le(h, m.generation);
    detail::hash_u32_le(h, m.min_security_ver);
    detail::hash_u32_le(h, m.active_slot);
    detail::hash_u32_le(h, m.slot_ver[0]);
    detail::hash_u32_le(h, m.slot_ver[1]);
    uint8_t flags[3] = { m.slot_tries[0], m.slot_tries[1], m.boot_fail_streak };
    h.update(flags, sizeof(flags));
    h.final(out);
}

inline void seal_ota_meta(OtaMeta& m) {
    m.magic = OtaMeta::MAGIC;
    m._pad = 0;
    hash_ota_meta(m, m.sha256);
}

inline bool verify_ota_meta(const OtaMeta& m) {
    if (m.magic != OtaMeta::MAGIC || m.active_slot > 1) return false;
    uint8_t expected[32]{};
    ScopedZero exp_guard(expected, sizeof(expected));
    hash_ota_meta(m, expected);
    return crypto::ct_equal(expected, m.sha256, 32);
}

// Seleciona o mais recente e valido entre dois slots alternados A/B de metadados (resistente a corte de energia).
inline bool select_latest_ota_meta(const OtaMeta& copy0, const OtaMeta& copy1, OtaMeta& out) {
    bool v0 = verify_ota_meta(copy0);
    bool v1 = verify_ota_meta(copy1);
    if (!v0 && !v1) return false;
    if (v0 && !v1) { out = copy0; return true; }
    if (!v0 && v1) { out = copy1; return true; }
    out = (copy1.generation >= copy0.generation) ? copy1 : copy0;
    return true;
}

inline bool apply_ota_update(OtaMeta& cur, uint32_t new_security_ver) {
    if (cur.active_slot > 1u || cur.generation == ~0ULL) return false;
    // Anti-rollback: recusa downgrade abaixo de min_security_ver
    if (new_security_ver < cur.min_security_ver) return false;
    uint32_t target = cur.active_slot ^ 1u;
    cur.slot_ver[target] = new_security_ver;
    cur.slot_tries[target] = 3;
    cur.active_slot = target;
    // min_security_ver so e promovido apos confirm_ota_boot() (permite rollback se o novo slot falhar no boot)
    ++cur.generation;
    seal_ota_meta(cur);
    return true;
}

inline bool confirm_ota_boot(OtaMeta& cur) {
    if (cur.active_slot > 1u) return false;
    if (cur.slot_ver[cur.active_slot] > cur.min_security_ver) {
        cur.min_security_ver = cur.slot_ver[cur.active_slot];
    }
    cur.slot_tries[cur.active_slot] = 0;
    ++cur.generation;
    seal_ota_meta(cur);
    return true;
}

// ============================================================ 4. CrashDump raw polling-only (zero alloc, zero lock)
struct RawCrashRecord {
    static constexpr uint32_t MAGIC = 0x52434447u; // "GDCR"
    uint32_t magic = MAGIC;
    uint32_t arch_id = 1;
    uint64_t ip = 0, sp = 0, cr2_far = 0, err = 0;
    char     reason[64]{};
    uint8_t  sha256[32]{};
};

// Hash canonico campo a campo (imune a padding de alinhamento ou lixo de memoria).
inline void hash_raw_crash(const RawCrashRecord& rec, uint8_t out[32]) noexcept {
    crypto::Sha256 h;
    detail::hash_u32_le(h, rec.magic);
    detail::hash_u32_le(h, rec.arch_id);
    detail::hash_u64_le(h, rec.ip);
    detail::hash_u64_le(h, rec.sp);
    detail::hash_u64_le(h, rec.cr2_far);
    detail::hash_u64_le(h, rec.err);
    h.update(rec.reason, sizeof(rec.reason));
    h.final(out);
}

// Grava em area raw reservada sem alocacao e sem lock (seguro durante panico com CPUs paradas).
inline bool write_raw_crash_polling(uint8_t* raw_area, size_t raw_cap,
                                    uint32_t arch_id, uint64_t ip, uint64_t sp,
                                    uint64_t cr2_far, uint64_t err, const char* reason) noexcept {
    if (!raw_area || raw_cap < sizeof(RawCrashRecord)) return false;
    RawCrashRecord rec{};
    rec.magic = RawCrashRecord::MAGIC;
    rec.arch_id = arch_id;
    rec.ip = ip; rec.sp = sp; rec.cr2_far = cr2_far; rec.err = err;
    if (reason) kstd::strcpy_safe(rec.reason, reason, sizeof(rec.reason));
    hash_raw_crash(rec, rec.sha256);
    memcpy(raw_area, &rec, sizeof(RawCrashRecord));
    return true;
}

inline bool verify_raw_crash_on_next_boot(const uint8_t* raw_area, size_t raw_cap, RawCrashRecord& out) {
    if (!raw_area || raw_cap < sizeof(RawCrashRecord)) return false;
    memcpy(&out, raw_area, sizeof(RawCrashRecord));
    if (out.magic != RawCrashRecord::MAGIC) {
        secure_zero(&out, sizeof(out));
        return false;
    }
    uint8_t expected[32]{};
    ScopedZero exp_guard(expected, sizeof(expected));
    hash_raw_crash(out, expected);
    if (!crypto::ct_equal(expected, out.sha256, 32)) {
        secure_zero(&out, sizeof(out));
        return false;
    }
    return true;
}

// ============================================================ 5. Cofre local AES-256-GCM (padrao FreeLLMAPI)
// Chaves/tokens de API ficam criptografados em repouso com AES-256-GCM;
// descriptografados somente em memoria para o escopo de uma requisicao e zerados
// imediatamente apos o uso via secure_zero. Nunca logar segredos em texto plano.
inline bool derive_local_vault_key(const char* passphrase, size_t pass_len,
                                   const uint8_t salt[16], uint8_t out_key[32],
                                   uint32_t iter = pbkdf2::DEFAULT_ITER) {
    if (!passphrase || pass_len == 0 || !salt || !out_key || iter == 0) return false;
    pbkdf2::sha256(passphrase, pass_len, salt, 16, iter, out_key, 32);
    return true;
}

struct LocalKeyVault {
    static constexpr size_t MAX_ENTRIES    = 16;
    static constexpr size_t MAX_ID_LEN     = 31;
    static constexpr size_t MAX_SECRET_LEN = 128;

    struct Entry {
        bool     used = false;
        char     key_id[MAX_ID_LEN + 1]{};
        uint8_t  nonce[12]{};
        uint8_t  raw_nonce[12]{};
        uint8_t  ciphertext[MAX_SECRET_LEN]{};
        uint8_t  tag[crypto::AesGcm::TAG]{};
        uint16_t secret_len = 0;
    };

    Entry    entries[MAX_ENTRIES]{};
    uint64_t nonce_counter_ = 0;

    ~LocalKeyVault() noexcept { wipe_all(); }

    static size_t build_aad(const char* key_id, uint8_t out_aad[64]) noexcept {
        static constexpr char PREFIX[] = "GiraOS-LocalVault-v41:";
        constexpr size_t plen = sizeof(PREFIX) - 1;
        size_t id_len = kstd::strlen(key_id);
        if (id_len > MAX_ID_LEN) id_len = MAX_ID_LEN;
        memcpy(out_aad, PREFIX, plen);
        memcpy(out_aad + plen, key_id, id_len);
        return plen + id_len;
    }

    int find_slot(const char* key_id) const noexcept {
        if (!key_id || !key_id[0]) return -1;
        for (size_t i = 0; i < MAX_ENTRIES; ++i) {
            if (entries[i].used && kstd::streq(entries[i].key_id, key_id)) return static_cast<int>(i);
        }
        return -1;
    }

    bool nonce_in_use(const uint8_t nonce[12]) const noexcept {
        bool reused = false;
        for (size_t i = 0; i < MAX_ENTRIES; ++i) {
            if (entries[i].used &&
                (crypto::ct_equal(entries[i].nonce, nonce, 12) ||
                 crypto::ct_equal(entries[i].raw_nonce, nonce, 12))) {
                reused = true;
            }
        }
        return reused;
    }

    uint64_t nonce_counter() const noexcept { return nonce_counter_; }

    // Armazena/atualiza segredo criptografado em repouso (AES-256-GCM).
    // Combina o nonce fornecido com contador monotonico nonce_counter_ (preservado apos remove())
    // para impedir qualquer reuso de nonce AES-GCM.
    bool store(const uint8_t master_key[32], const char* key_id, const uint8_t nonce[12],
               const uint8_t* secret, size_t secret_len) {
        if (!master_key || !key_id || !key_id[0] || !nonce || !secret ||
            secret_len == 0 || secret_len > MAX_SECRET_LEN) return false;
        size_t id_len = kstd::strlen(key_id);
        if (id_len > MAX_ID_LEN) return false;
        if (nonce_counter_ == ~0ULL || nonce_in_use(nonce)) return false;

        int slot = find_slot(key_id);
        if (slot < 0) {
            for (size_t i = 0; i < MAX_ENTRIES; ++i) {
                if (!entries[i].used) { slot = static_cast<int>(i); break; }
            }
        }
        if (slot < 0) return false;

        const uint64_t ctr = ++nonce_counter_;
        uint8_t eff_nonce[12]{};
        ScopedZero nonce_guard(eff_nonce, sizeof(eff_nonce));
        memcpy(eff_nonce, nonce, 12);
        for (size_t i = 0; i < 8; ++i) {
            eff_nonce[4 + i] ^= static_cast<uint8_t>((ctr >> (8 * i)) & 0xFFu);
        }
        if (nonce_in_use(eff_nonce)) return false;

        uint8_t aad[64]{};
        ScopedZero aad_guard(aad, sizeof(aad));
        size_t aad_len = build_aad(key_id, aad);

        uint8_t tmp[MAX_SECRET_LEN + crypto::AesGcm::TAG]{};
        ScopedZero tmp_guard(tmp, sizeof(tmp));
        if (!crypto::AesGcm::seal(master_key, 32, eff_nonce, aad, aad_len, secret, secret_len, tmp)) {
            return false;
        }

        Entry& e = entries[slot];
        secure_zero(&e, sizeof(e));
        e.used = true;
        memcpy(e.key_id, key_id, id_len);
        e.key_id[id_len] = '\0';
        memcpy(e.nonce, eff_nonce, 12);
        memcpy(e.raw_nonce, nonce, 12);
        memcpy(e.ciphertext, tmp, secret_len);
        memcpy(e.tag, tmp + secret_len, crypto::AesGcm::TAG);
        e.secret_len = static_cast<uint16_t>(secret_len);
        return true;
    }

    // Descriptografa apenas em memoria durante a chamada de `fn(const uint8_t* plain, size_t len)`
    // e limpa o buffer imediatamente apos o retorno via ScopedZero (secure_zero).
    template <typename Fn>
    bool with_decrypted(const uint8_t master_key[32], const char* key_id, Fn&& fn) const {
        if (!master_key || !key_id || !key_id[0]) return false;
        int slot = find_slot(key_id);
        if (slot < 0) return false;
        const Entry& e = entries[slot];
        if (!e.used || e.secret_len == 0 || e.secret_len > MAX_SECRET_LEN) return false;

        uint8_t aad[64]{};
        ScopedZero aad_guard(aad, sizeof(aad));
        size_t aad_len = build_aad(e.key_id, aad);

        uint8_t tmp[MAX_SECRET_LEN + crypto::AesGcm::TAG]{};
        ScopedZero tmp_guard(tmp, sizeof(tmp));
        memcpy(tmp, e.ciphertext, e.secret_len);
        memcpy(tmp + e.secret_len, e.tag, crypto::AesGcm::TAG);

        uint8_t plain[MAX_SECRET_LEN]{};
        ScopedZero plain_guard(plain, sizeof(plain));
        if (!crypto::AesGcm::open(master_key, 32, e.nonce, aad, aad_len,
                                  tmp, static_cast<size_t>(e.secret_len) + crypto::AesGcm::TAG, plain)) {
            return false;
        }
        fn(static_cast<const uint8_t*>(plain), static_cast<size_t>(e.secret_len));
        return true;
    }

    bool remove(const char* key_id) noexcept {
        int slot = find_slot(key_id);
        if (slot < 0) return false;
        secure_zero(&entries[slot], sizeof(Entry));
        return true;
    }

    void wipe_all() noexcept {
        secure_zero(entries, sizeof(entries));
    }

    bool has(const char* key_id) const noexcept { return find_slot(key_id) >= 0; }

    size_t count() const noexcept {
        size_t n = 0;
        for (size_t i = 0; i < MAX_ENTRIES; ++i) if (entries[i].used) ++n;
        return n;
    }
};

} // namespace data_at_rest
