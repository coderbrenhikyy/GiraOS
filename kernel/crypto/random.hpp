#pragma once
// Gerador de numeros aleatorios criptografico do kernel.
//
// Construcao: um "pool" SHA-256 acumula entropia; a chave do gerador e
// derivada dele e a saida e o fluxo do ChaCha20. Depois de cada pedido a
// chave e trocada pelos primeiros 32 bytes do proprio fluxo ("fast key
// erasure"): quem roubar o estado depois nao recupera saidas antigas.
//
// Fontes (ver Rng::reseed_from_hardware): RDSEED/RDRAND (x86), RNDR (ARMv8.5),
// EFI_RNG_PROTOCOL lido no boot, e variacoes do contador de ciclos (jitter)
// e da chegada de pacotes. Sem nenhuma fonte de hardware o gerador ainda
// funciona, mas status() informa "fraca" para que isso nao passe despercebido.
#include "chacha.hpp"
#include "../spinlock.hpp"

namespace hal { size_t entropy(uint8_t* out, size_t n); uint64_t read_ticks(); }

namespace crypto {

class Rng {
public:
    enum class Strength : uint8_t { NONE, WEAK, HARDWARE };

    void add_entropy(const void* d, size_t n) {
        Sha256 h;
        h.update(pool_, sizeof(pool_));
        h.update(d, n);
        h.final(pool_);
        dirty_ = true;
    }
    // Barato: chamado a cada pacote recebido (o instante de chegada tem jitter real).
    void add_timing(uint64_t t) { jitter_ = (jitter_ ^ t) * 0x100000001B3ULL + (t >> 7); ++events_; }

    // [T-16] Testes de saude SP 800-90B simplificados (Repetition Count + Adaptive Proportion).
    // Rejeita fontes travadas (todos zeros, todos 0xFF ou baixa diversidade).
    static bool health_test_ok(const uint8_t* data, size_t n) {
        if (!data || n < 16) return false;
        // 1. Repetition Count Test (RCT): nao permite >= 8 bytes identicos consecutivos.
        size_t run = 1;
        for (size_t i = 1; i < n; ++i) {
            if (data[i] == data[i - 1]) {
                if (++run >= 8) return false;
            } else {
                run = 1;
            }
        }
        // 2. Adaptive Proportion Test (APT): nenhum valor pode dominar > 50% da amostra.
        uint16_t freq[256]{};
        size_t limit = n / 2;
        for (size_t i = 0; i < n; ++i) {
            if (++freq[data[i]] > limit) return false;
        }
        return true;
    }

    // [T-16] Semente persistente cifrada (misturada no pool, requer >= 32 B saudaveis).
    bool add_persistent_seed(const uint8_t* seed, size_t len) {
        if (!seed || len < 32 || !health_test_ok(seed, len)) {
            ++health_failures_;
            return false;
        }
        add_entropy(seed, len);
        return true;
    }

    void seed_hardware(const uint8_t* boot_seed, size_t boot_len) {
        uint8_t hw[64]{};
        size_t got = hal::entropy(hw, sizeof(hw));
        bool hw_ok = (got >= 32) && health_test_ok(hw, got);
        if (got && !hw_ok) ++health_failures_;
        if (hw_ok) add_entropy(hw, got);

        bool boot_ok = (boot_seed != nullptr && boot_len >= 32) && health_test_ok(boot_seed, boot_len);
        if (boot_seed && boot_len && !boot_ok) ++health_failures_;
        if (boot_ok) add_entropy(boot_seed, boot_len);
        wipe(hw, sizeof(hw));

        uint64_t j[32];                                 // jitter do contador de ciclos
        for (int i = 0; i < 32; ++i) { uint64_t a = hal::read_ticks(); for (uint64_t k = 0; k < 64 + (a & 31); ++k) asm volatile("" ::: "memory"); j[i] = hal::read_ticks() - a; }
        add_entropy(j, sizeof(j));
        if (hw_ok || boot_ok) strength_ = Strength::HARDWARE;
        else if (strength_ == Strength::NONE) strength_ = Strength::WEAK;
    }

    // [T-16] Politica: chaves de longa duracao (X25519 estatica, WireGuard, assinatura)
    // RECUSAM entropia WEAK ou NONE. Exigem obrigatoriamente Strength::HARDWARE.
    bool fill_long_term_key(void* out, size_t n) {
        if (!out || !n || strength_ != Strength::HARDWARE) {
            ++weak_refusals_;
            return false;
        }
        fill(out, n);
        return true;
    }

    // [T-16] Politica para chaves efemeras (TLS): WEAK so e aceito com consentimento explicito.
    bool fill_ephemeral(void* out, size_t n, bool allow_weak_explicit = false) {
        if (!out || !n || strength_ == Strength::NONE) {
            ++weak_refusals_;
            return false;
        }
        if (strength_ == Strength::WEAK) {
            if (!allow_weak_explicit) {
                ++weak_refusals_;
                return false;
            }
            ++weak_ephemeral_warnings_;
        }
        fill(out, n);
        return true;
    }

    uint64_t health_failures() const { return health_failures_; }
    uint64_t weak_refusals() const { return weak_refusals_; }
    uint64_t weak_ephemeral_warnings() const { return weak_ephemeral_warnings_; }

    // [GIRA-32] Saida explicita para IDs nao criptograficos (ex.: GUIDs GPT/serial FAT)
    void fill_non_crypto(void* out, size_t n) { fill_raw(out, n); }

    void fill(void* out, size_t n) {
        // [GIRA-32] Se nao semeado, mistura jitter de relogio antes de gerar qualquer byte
        if (strength_ == Strength::NONE) {
            uint64_t t = hal::read_ticks();
            add_timing(t);
            ++weak_refusals_;
        }
        fill_raw(out, n);
    }

private:
    void fill_raw(void* out, size_t n) {
        gira::IrqSpinGuard guard(lock_);
        uint8_t* o = static_cast<uint8_t*>(out);
        if (dirty_ || events_) rekey();
        uint8_t nonce[12] = {};
        uint8_t blk[64];
        uint32_t ctr = 0;
        chacha20_block(key_, ctr++, nonce, blk);
        memcpy(key_, blk, 32);                           // nova chave antes de entregar qualquer byte
        size_t first = n < 32 ? n : 32;
        memcpy(o, blk + 32, first);
        o += first; n -= first;
        while (n) {
            chacha20_block(key_, ctr++, nonce, blk);
            size_t take = n < 64 ? n : 64;
            memcpy(o, blk, take);
            o += take; n -= take;
        }
        if (ctr > 1) { chacha20_block(key_, ctr, nonce, blk); memcpy(key_, blk, 32); }
        wipe(blk, sizeof(blk));
        ++requests_;
    }
public:
    uint64_t u64() { uint64_t v; fill_non_crypto(&v, sizeof(v)); return v; }

    Strength strength() const { return strength_; }
    const char* status() const {
        return strength_ == Strength::HARDWARE ? "forte (fonte de hardware)" : strength_ == Strength::WEAK ? "fraca (sem fonte de hardware; so jitter)" : "nao semeado";
    }
    uint64_t requests() const { return requests_; }

private:
    gira::Spinlock lock_{};
    void rekey() {
        uint64_t mix[3] = {jitter_, events_, hal::read_ticks()};
        Sha256 h;
        h.update(key_, sizeof(key_));
        h.update(pool_, sizeof(pool_));
        h.update(mix, sizeof(mix));
        h.final(key_);
        dirty_ = false;
        events_ = 0;
    }
    uint8_t  pool_[32] = {};
    uint8_t  key_[32] = {};
    uint64_t jitter_ = 0, events_ = 0, requests_ = 0, health_failures_ = 0, weak_refusals_ = 0, weak_ephemeral_warnings_ = 0;
    bool     dirty_ = false;
    Strength strength_ = Strength::NONE;
};

inline Rng& rng() {
    static constinit Rng r{};
    return r;
}

} // namespace crypto

