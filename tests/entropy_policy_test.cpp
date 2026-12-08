#include "../kernel/crypto/random.hpp"
extern "C" int printf(const char*, ...);

static bool g_hw_available = false;
static bool g_hw_stuck = false;
static uint8_t g_hw_seed_base = 0x11;

namespace hal {
size_t entropy(uint8_t* out, size_t n) {
    if (!g_hw_available) return 0;
    for (size_t i = 0; i < n; ++i) {
        out[i] = g_hw_stuck ? 0xAA : static_cast<uint8_t>((i * 37 + g_hw_seed_base) ^ (i >> 1));
    }
    return n;
}
uint64_t read_ticks() {
    static uint64_t t = 1000;
    t += 137;
    return t;
}
}

int main() {
    uint8_t key1[32]{}, key2[32]{};

    // 1. Sem seed -> NONE -> recusa tudo
    crypto::Rng r_none{};
    if (r_none.fill_long_term_key(key1, 32)) { printf("FAIL: NONE aceitou long-term\n"); return 1; }
    if (r_none.fill_ephemeral(key1, 32, true)) { printf("FAIL: NONE aceitou ephemeral\n"); return 1; }

    // 2. Sem HW RNG (como qemu64 sem virtio-rng) -> WEAK
    g_hw_available = false;
    crypto::Rng r_weak{};
    r_weak.seed_hardware(nullptr, 0);
    if (r_weak.strength() != crypto::Rng::Strength::WEAK) { printf("FAIL: esperado WEAK\n"); return 1; }
    if (r_weak.fill_long_term_key(key1, 32)) { printf("FAIL: WEAK aceitou chave de longa duracao!\n"); return 1; }
    if (r_weak.fill_ephemeral(key1, 32, false)) { printf("FAIL: WEAK aceitou TLS sem consentimento!\n"); return 1; }
    if (!r_weak.fill_ephemeral(key1, 32, true) || r_weak.weak_ephemeral_warnings() != 1) {
        printf("FAIL: WEAK com consentimento explicito falhou\n"); return 1;
    }

    // 3. HW RNG travado (repeticao 0xAA) -> SP 800-90B health test rejeita e mantem WEAK
    g_hw_available = true;
    g_hw_stuck = true;
    crypto::Rng r_stuck{};
    r_stuck.seed_hardware(nullptr, 0);
    if (r_stuck.strength() == crypto::Rng::Strength::HARDWARE || r_stuck.health_failures() == 0) {
        printf("FAIL: health test aceitou RNG travado!\n"); return 1;
    }

    // 4. HW RNG saudavel (virtio-rng / RDRAND) -> HARDWARE -> chaves distintas
    g_hw_stuck = false;
    g_hw_seed_base = 0x23;
    crypto::Rng r_hw1{};
    r_hw1.seed_hardware(nullptr, 0);
    g_hw_seed_base = 0x79;
    crypto::Rng r_hw2{};
    r_hw2.seed_hardware(nullptr, 0);
    if (r_hw1.strength() != crypto::Rng::Strength::HARDWARE || r_hw2.strength() != crypto::Rng::Strength::HARDWARE) {
        printf("FAIL: HW RNG saudavel nao promoveu para HARDWARE\n"); return 1;
    }
    if (!r_hw1.fill_long_term_key(key1, 32) || !r_hw2.fill_long_term_key(key2, 32)) {
        printf("FAIL: HARDWARE recusou long-term key\n"); return 1;
    }
    if (memcmp(key1, key2, 32) == 0) {
        printf("FAIL: dois boots geraram chave identica!\n"); return 1;
    }

    printf("PASS: T-16 entropy policy + SP 800-90B health tests ok (weak_refusals=%llu, health_failures=%llu)\n",
           (unsigned long long)r_weak.weak_refusals(), (unsigned long long)r_stuck.health_failures());
    return 0;
}
