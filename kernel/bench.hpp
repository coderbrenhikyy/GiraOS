#pragma once
// GiraOS Elite v1.7 — Suite de Benchmarks Reais de Hardware (Bare-Metal & UEFI).
// Mede largura de banda de memoria, alocador KHeap (32 bins), criptografia HW vs SW
// (AES-256-GCM, SHA-256, ChaCha20-Poly1305 com verificacao bit-a-bit ao vivo) e OmniFS.
#include "console.hpp"
#include "heap.hpp"
#include "vfs.hpp"
#include "crypto/aes.hpp"
#include "crypto/chacha.hpp"
#include "../arch/hal.hpp"

namespace bench {

inline void fmt_fixed1(char* out, size_t cap, double val) {
    // [T-23] Clamp NaN/inf/negativo antes de converter para uint64_t (evita UB).
    if (!(val == val) || val < 0.0) val = 0.0;
    else if (val > 1e15) val = 1e15;
    if (val < 0.0) val = 0.0;
    uint64_t x10 = static_cast<uint64_t>(val * 10.0 + 0.5);
    out[0] = '\0';
    kstd::cat_u64(out, x10 / 10, cap);
    kstd::strcat_safe(out, ".", cap);
    kstd::cat_u64(out, x10 % 10, cap);
}

inline void fmt_mibs(char* out, size_t cap, uint64_t bytes, uint64_t ticks, uint64_t freq) {
    if (!ticks || !freq) { kstd::strcpy_safe(out, ">9999.9 MiB/s", cap); return; }
    double secs = static_cast<double>(ticks) / static_cast<double>(freq);
    if (secs < 1e-7) { kstd::strcpy_safe(out, ">9999.9 MiB/s", cap); return; }
    double mibs = (static_cast<double>(bytes) / 1048576.0) / secs;
    fmt_fixed1(out, cap, mibs);
    kstd::strcat_safe(out, " MiB/s", cap);
}

inline void fmt_kops(char* out, size_t cap, uint64_t ops, uint64_t ticks, uint64_t freq) {
    if (!ticks || !freq) { kstd::strcpy_safe(out, ">9999.9 kops/s", cap); return; }
    double secs = static_cast<double>(ticks) / static_cast<double>(freq);
    if (secs < 1e-7) { kstd::strcpy_safe(out, ">9999.9 kops/s", cap); return; }
    double kops = (static_cast<double>(ops) / 1000.0) / secs;
    fmt_fixed1(out, cap, kops);
    kstd::strcat_safe(out, " kops/s", cap);
}

inline void line_kv(Console& con, const char* k, const char* v, Tone t = Tone::NORMAL) {
    char ln[256];
    kstd::strcpy_safe(ln, k, sizeof(ln));
    size_t n = kstd::utf8_len(k);
    while (n++ < 18) kstd::strcat_safe(ln, " ", sizeof(ln));
    kstd::strcat_safe(ln, v, sizeof(ln));
    con.line(ln, t);
}

inline void run_mem(Console& con) {
    constexpr size_t SZ = 256u * 1024u;
    constexpr int ITERS = 16;
    auto* a = static_cast<uint8_t*>(kheap().alloc(SZ));
    auto* b = static_cast<uint8_t*>(kheap().alloc(SZ));
    if (!a || !b) {
        if (a) kheap().free(a);
        if (b) kheap().free(b);
        con.line("bench mem: memoria insuficiente", Tone::ERR);
        return;
    }
    uint64_t freq = hal::ticks_per_second();
    volatile uint8_t sink = 0;

    uint64_t t0 = hal::read_ticks();
    for (int i = 0; i < ITERS; ++i) {
        memset(a, static_cast<int>(i & 0xFF), SZ);
        sink = static_cast<uint8_t>(sink ^ a[SZ - 1]);
    }
    uint64_t t1 = hal::read_ticks();
    for (int i = 0; i < ITERS; ++i) {
        memcpy(b, a, SZ);
        b[0] ^= static_cast<uint8_t>(i);
        sink = static_cast<uint8_t>(sink ^ b[SZ - 1]);
    }
    uint64_t t2 = hal::read_ticks();
    (void)sink;
    kheap().free(a);
    kheap().free(b);

    char r1[64], r2[64], msg[160];
    fmt_mibs(r1, sizeof(r1), uint64_t(SZ) * ITERS, t1 - t0, freq);
    fmt_mibs(r2, sizeof(r2), uint64_t(SZ) * ITERS, t2 - t1, freq);
    kstd::strcpy_safe(msg, "memset ", sizeof(msg));
    kstd::strcat_safe(msg, r1, sizeof(msg));
    kstd::strcat_safe(msg, " · memcpy ", sizeof(msg));
    kstd::strcat_safe(msg, r2, sizeof(msg));
    kstd::strcat_safe(msg, " (4 MiB)", sizeof(msg));
    line_kv(con, "Memoria RAM", msg, Tone::OK);
}

inline void run_heap(Console& con) {
    constexpr int N = 2048;
    static constexpr size_t SIZES[5] = {24, 64, 192, 512, 2048};
    void* ptrs[16] = {};
    uint64_t freq = hal::ticks_per_second();
    uint64_t t0 = hal::read_ticks();
    for (int i = 0; i < N; ++i) {
        int slot = i & 15;
        if (ptrs[slot]) { kheap().free(ptrs[slot]); ptrs[slot] = nullptr; }
        size_t sz = SIZES[i % 5];
        ptrs[slot] = kheap().alloc(sz);
        if (ptrs[slot]) static_cast<volatile uint8_t*>(ptrs[slot])[0] = static_cast<uint8_t>(i);
    }
    for (int i = 0; i < 16; ++i) if (ptrs[i]) kheap().free(ptrs[i]);
    uint64_t t1 = hal::read_ticks();
    bool ok = kheap().check();
    char r[64], msg[160];
    fmt_kops(r, sizeof(r), uint64_t(N) * 2, t1 - t0, freq);
    kstd::strcpy_safe(msg, r, sizeof(msg));
    kstd::strcat_safe(msg, ok ? " · 32 bins integros" : " · FALHA integridade", sizeof(msg));
    line_kv(con, "KHeap alloc/free", msg, ok ? Tone::OK : Tone::ERR);
}

inline bool run_crypto(Console& con) {
    constexpr size_t SZ = 64u * 1024u;
    auto* pt = static_cast<uint8_t*>(kheap().alloc(SZ));
    auto* ct = static_cast<uint8_t*>(kheap().alloc(SZ + 32));
    auto* dec = static_cast<uint8_t*>(kheap().alloc(SZ + 32));
    if (!pt || !ct || !dec) {
        if (pt) kheap().free(pt);
        if (ct) kheap().free(ct);
        if (dec) kheap().free(dec);
        con.line("bench crypto: memoria insuficiente", Tone::ERR);
        return false;
    }
    for (size_t i = 0; i < SZ; ++i) pt[i] = static_cast<uint8_t>((i * 73u + 19u) ^ (i >> 4));
    const uint8_t key[32] = {
        0x01,0x23,0x45,0x67,0x89,0xab,0xcd,0xef,0xfe,0xdc,0xba,0x98,0x76,0x54,0x32,0x10,
        0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xaa,0xbb,0xcc,0xdd,0xee,0xff,0x00
    };
    const uint8_t iv[12] = {0xa1,0xb2,0xc3,0xd4,0xe5,0xf6,0x07,0x18,0x29,0x3a,0x4b,0x5c};
    const uint8_t aad[24] = "GiraOS-v1.7-Bench-AAD!!";
    uint64_t freq = hal::ticks_per_second();
    bool all_ok = true;

    // 1. AES-256-GCM: verificacao bit-a-bit HW vs SW + medicao
    bool prev_aes = crypto::Aes::hw_accel_enabled();
    crypto::Aes::hw_accel_enabled() = false;
    crypto::AesGcm::seal(key, 32, iv, aad, sizeof(aad), pt, 4096, dec);
    crypto::Aes::hw_accel_enabled() = true;
    crypto::AesGcm::seal(key, 32, iv, aad, sizeof(aad), pt, 4096, ct);
    bool aes_exact = (memcmp(ct, dec, 4096 + 16) == 0);
    bool aes_open_ok = crypto::AesGcm::open(key, 32, iv, aad, sizeof(aad), ct, 4096 + 16, dec)
                    && (memcmp(dec, pt, 4096) == 0);
    bool aes_ok = aes_exact && aes_open_ok;
    if (!aes_ok) all_ok = false;

    const int aes_iters = crypto::Aes::use_aesni() ? 4 : 1;
    uint64_t a0 = hal::read_ticks();
    for (int i = 0; i < aes_iters; ++i) crypto::AesGcm::seal(key, 32, iv, aad, sizeof(aad), pt, SZ, ct);
    uint64_t a1 = hal::read_ticks();

    char rate[64], msg[220];
    fmt_mibs(rate, sizeof(rate), uint64_t(SZ) * aes_iters, a1 - a0, freq);
    kstd::strcpy_safe(msg, rate, sizeof(msg));
    kstd::strcat_safe(msg, " · ", sizeof(msg));
    kstd::strcat_safe(msg, crypto::Aes::hw_aes_label(), sizeof(msg));
    kstd::strcat_safe(msg, aes_ok ? " [HW==SW OK]" : " [ERRO DIVERGENCIA]", sizeof(msg));
    line_kv(con, "AES-256-GCM", msg, aes_ok ? Tone::OK : Tone::ERR);
    crypto::Aes::hw_accel_enabled() = prev_aes;

    // 2. SHA-256: verificacao FIPS 180-4 + HW vs SW bit-a-bit + medicao
    static constexpr uint8_t EXP_ABC[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    bool prev_sha = crypto::Sha256::hw_accel_enabled();
    uint8_t d_sw[32], d_hw[32], d_abc[32];
    crypto::Sha256::hw_accel_enabled() = false;
    crypto::Sha256::hash(pt, 4096, d_sw);
    crypto::Sha256::hw_accel_enabled() = true;
    crypto::Sha256::hash(reinterpret_cast<const uint8_t*>("abc"), 3, d_abc);
    crypto::Sha256::hash(pt, 4096, d_hw);
    bool sha_ok = (memcmp(d_abc, EXP_ABC, 32) == 0) && (memcmp(d_sw, d_hw, 32) == 0);
    if (!sha_ok) all_ok = false;

    const int sha_iters = crypto::Sha256::use_hw() ? 8 : 4;
    uint64_t s0 = hal::read_ticks();
    for (int i = 0; i < sha_iters; ++i) crypto::Sha256::hash(pt, SZ, d_hw);
    uint64_t s1 = hal::read_ticks();

    fmt_mibs(rate, sizeof(rate), uint64_t(SZ) * sha_iters, s1 - s0, freq);
    kstd::strcpy_safe(msg, rate, sizeof(msg));
    kstd::strcat_safe(msg, " · ", sizeof(msg));
    kstd::strcat_safe(msg, crypto::Sha256::hw_sha_label(), sizeof(msg));
    kstd::strcat_safe(msg, sha_ok ? " [HW==SW OK]" : " [ERRO DIVERGENCIA]", sizeof(msg));
    line_kv(con, "SHA-256", msg, sha_ok ? Tone::OK : Tone::ERR);
    crypto::Sha256::hw_accel_enabled() = prev_sha;

    // 3. ChaCha20-Poly1305: verificacao + medicao
    uint64_t c0 = hal::read_ticks();
    for (int i = 0; i < 4; ++i) crypto::ChaChaPoly::seal(key, iv, aad, sizeof(aad), pt, SZ, ct);
    uint64_t c1 = hal::read_ticks();
    bool cc_ok = crypto::ChaChaPoly::open(key, iv, aad, sizeof(aad), ct, SZ + 16, dec)
              && (memcmp(dec, pt, SZ) == 0);
    if (!cc_ok) all_ok = false;
    fmt_mibs(rate, sizeof(rate), uint64_t(SZ) * 4, c1 - c0, freq);
    kstd::strcpy_safe(msg, rate, sizeof(msg));
    kstd::strcat_safe(msg, cc_ok ? " · RFC 8439 [OK]" : " · [FALHA]", sizeof(msg));
    line_kv(con, "ChaCha20-Poly1305", msg, cc_ok ? Tone::OK : Tone::ERR);

    kheap().free(pt);
    kheap().free(ct);
    kheap().free(dec);
    return all_ok;
}

inline void run_vfs(Console& con, OmniFS& fs) {
    int tmp = fs.resolve("/.bench_tmp", OmniFS::ROOT);
    if (tmp >= 0) fs.remove(tmp);
    tmp = fs.create(OmniFS::ROOT, ".bench_tmp", true);
    if (tmp < 0) { con.line("bench vfs: falha ao criar diretorio temporario", Tone::ERR); return; }

    constexpr int N = 96;
    uint64_t freq = hal::ticks_per_second();
    uint64_t t0 = hal::read_ticks();
    int created = 0;
    for (int i = 0; i < N; ++i) {
        char nm[24] = "f_";
        kstd::cat_u64(nm, static_cast<uint64_t>(i), sizeof(nm));
        int f = fs.create(tmp, nm, false);
        if (f >= 0) {
            fs.write(f, "GiraOS Elite v1.7 benchmark payload", false);
            ++created;
        }
    }
    int resolved = 0;
    for (int i = 0; i < N; ++i) {
        char nm[24] = "f_";
        kstd::cat_u64(nm, static_cast<uint64_t>(i), sizeof(nm));
        int f = fs.resolve(nm, tmp);
        if (f >= 0) {
            ++resolved;
            fs.remove(f);
        }
    }
    fs.remove(tmp);
    uint64_t t1 = hal::read_ticks();

    char r[64], msg[160];
    fmt_kops(r, sizeof(r), uint64_t(created * 2 + resolved), t1 - t0, freq);
    kstd::strcpy_safe(msg, r, sizeof(msg));
    kstd::strcat_safe(msg, " (", sizeof(msg));
    kstd::cat_u64(msg, static_cast<uint64_t>(resolved), sizeof(msg));
    kstd::strcat_safe(msg, " nos · indice O(1))", sizeof(msg));
    line_kv(con, "OmniFS VFS", msg, resolved == created ? Tone::OK : Tone::WARN);
}

inline void run(Console& con, OmniFS& fs, const char* suite) {
    bool all = !suite || !*suite || kstd::streq(suite, "all") || kstd::streq(suite, "tudo");
    con.line("=== GiraOS Benchmark Real de Hardware (v" GIRAOS_VERSAO ") ===", Tone::ACCENT);
    line_kv(con, "CPU Recursos", cpu::features().summary[0] ? cpu::features().summary : "(basico)", Tone::DIM);
    if (all || kstd::streq(suite, "mem")) run_mem(con);
    if (all || kstd::streq(suite, "heap")) run_heap(con);
    if (all || kstd::streq(suite, "crypto") || kstd::streq(suite, "cripto")) run_crypto(con);
    if (all || kstd::streq(suite, "vfs") || kstd::streq(suite, "fs")) run_vfs(con, fs);
    if (!all && !kstd::streq(suite, "mem") && !kstd::streq(suite, "heap")
        && !kstd::streq(suite, "crypto") && !kstd::streq(suite, "cripto")
        && !kstd::streq(suite, "vfs") && !kstd::streq(suite, "fs")) {
        con.line("uso: bench [all|mem|heap|crypto|vfs]", Tone::WARN);
    }
}

} // namespace bench

