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

    void seed_hardware(const uint8_t* boot_seed, size_t boot_len) {
        uint8_t hw[64];
        size_t got = hal::entropy(hw, sizeof(hw));
        if (got) add_entropy(hw, got);
        if (boot_len) add_entropy(boot_seed, boot_len);
        wipe(hw, sizeof(hw));
        uint64_t j[32];                                 // jitter do contador de ciclos
        for (int i = 0; i < 32; ++i) { uint64_t a = hal::read_ticks(); for (uint64_t k = 0; k < 64 + (a & 31); ++k) asm volatile("" ::: "memory"); j[i] = hal::read_ticks() - a; }
        add_entropy(j, sizeof(j));
        if (got >= 32 || boot_len >= 32) strength_ = Strength::HARDWARE;
        else if (strength_ == Strength::NONE) strength_ = Strength::WEAK;
    }

    void fill(void* out, size_t n) {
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
    uint64_t u64() { uint64_t v; fill(&v, sizeof(v)); return v; }

    Strength strength() const { return strength_; }
    const char* status() const {
        return strength_ == Strength::HARDWARE ? "forte (fonte de hardware)" : strength_ == Strength::WEAK ? "fraca (sem fonte de hardware; so jitter)" : "nao semeado";
    }
    uint64_t requests() const { return requests_; }

private:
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
    uint64_t jitter_ = 0, events_ = 0, requests_ = 0;
    bool     dirty_ = false;
    Strength strength_ = Strength::NONE;
};

inline Rng& rng() {
    static constinit Rng r{};
    return r;
}

} // namespace crypto

