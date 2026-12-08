// Benchmark de hash (CRC32 IEEE / CRC32C / SHA-256) da frente Drivers v2.2.
// Mediana de 3 repeticoes por caminho, buffer de 64 MiB, sink volatil
// para o -O2 nao eliminar o laco.
// Compilar SEM sanitizers (timing): 
//   g++ -std=c++20 -O2 -Wall -Wextra -Werror -I. tests/run_bench_hash.cpp -o /tmp/bench_hash
//   ./bench_hash
// O CRC32 IEEE byte-a-byte e a linha de base da v2.1 (0,15 GB/s no
// relatorio de desempenho-estresse; a medicao propria esta abaixo).
#include <cstdio>
#include <cstring>
#include <new>
#include "../arch/hash_accel.hpp"

extern "C" {
    // clock_gettime manual: <chrono>/<cstdint> entram em conflito com
    // include/types.hpp, que redefine uint64_t.
    struct bench_timespec { long tv_sec; long tv_nsec; };
    int clock_gettime(int clk_id, struct bench_timespec* tp);
}
#define CLOCK_MONOTONIC_BENCH 1

static volatile uint64_t g_sink = 0;

static double now_seconds() {
    bench_timespec ts{};
    clock_gettime(CLOCK_MONOTONIC_BENCH, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
}

// Mediana de 3 repeticoes. `fn` recebe (buf, len) e devolve um valor
// acumulado no sink volatil.
template <typename F>
static double bench_median(F&& fn, const uint8_t* buf, size_t len) {
    double times[3];
    for (int r = 0; r < 3; ++r) {
        double t0 = now_seconds();
        uint64_t v = fn(buf, len);
        double t1 = now_seconds();
        g_sink = g_sink + (v);
        times[r] = t1 - t0;
    }
    // Mediana de 3: o valor do meio.
    if (times[0] > times[1]) { double t = times[0]; times[0] = times[1]; times[1] = t; }
    if (times[1] > times[2]) { double t = times[1]; times[1] = times[2]; times[2] = t; }
    if (times[0] > times[1]) { double t = times[0]; times[0] = times[1]; times[1] = t; }
    return times[1];
}

static void fill_pattern(uint8_t* buf, size_t n, uint32_t seed) {
    uint32_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[i] = static_cast<uint8_t>(x >> 24);
    }
}

int main() {
    const size_t kSize = 64ull * 1024ull * 1024ull;
    uint8_t* buf = new (std::nothrow) uint8_t[kSize];
    if (!buf) { printf("falha ao alocar 64 MiB\n"); return 1; }
    fill_pattern(buf, kSize, 0x12345678u);
    cpu::detect(false);
    const cpu::Features& f = cpu::features();
    printf("host: SSE4.2=%d SHA-NI=%d AVX2=%d\n", f.sse42 ? 1 : 0, f.sha ? 1 : 0, f.avx2 ? 1 : 0);
    printf("caminhos: %s | %s\n", hashaccel::crc32c_path_name(f), hashaccel::sha256_path_name(f));
    printf("buffer: 64 MiB, mediana de 3 repeticoes\n\n");

    double t_byte = bench_median([](const uint8_t* b, size_t n) {
        return static_cast<uint64_t>(hashaccel::crc32_ieee_byte_update(0, b, n));
    }, buf, kSize);
    double t_slice = bench_median([](const uint8_t* b, size_t n) {
        return static_cast<uint64_t>(hashaccel::crc32_ieee(b, n));
    }, buf, kSize);
    double t_c32c_sw = bench_median([](const uint8_t* b, size_t n) {
        return static_cast<uint64_t>(hashaccel::crc32c_sw_update(0, b, n));
    }, buf, kSize);
    double t_c32c_hw = bench_median([&f](const uint8_t* b, size_t n) {
        return static_cast<uint64_t>(hashaccel::crc32c(b, n, f));
    }, buf, kSize);
    double t_sha_sw = bench_median([](const uint8_t* b, size_t n) {
        uint8_t d[32];
        hashaccel::sha256_sw(b, n, d);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | d[i];
        return v;
    }, buf, kSize);
    double t_sha_hw = bench_median([](const uint8_t* b, size_t n) {
        uint8_t d[32];
        hashaccel::sha256(b, n, d);
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | d[i];
        return v;
    }, buf, kSize);

    double gib = static_cast<double>(kSize) / 1073741824.0;
    printf("CRC32 IEEE byte-a-byte (baseline v2.1): %.3f s  %.3f GB/s\n", t_byte, gib / t_byte);
    printf("CRC32 IEEE slicing-by-8 (escalar)    : %.3f s  %.3f GB/s  (%.2fx)\n", t_slice, gib / t_slice, t_byte / t_slice);
    printf("CRC32C escalar (tabela)              : %.3f s  %.3f GB/s\n", t_c32c_sw, gib / t_c32c_sw);
    printf("CRC32C SSE4.2 (hardware)             : %.3f s  %.3f GB/s  (%.2fx vs escalar)\n", t_c32c_hw, gib / t_c32c_hw, t_c32c_sw / t_c32c_hw);
    printf("SHA-256 software                     : %.3f s  %.3f GB/s\n", t_sha_sw, gib / t_sha_sw);
    printf("SHA-256 SHA-NI (hardware)            : %.3f s  %.3f GB/s  (%.2fx vs software)\n", t_sha_hw, gib / t_sha_hw, t_sha_sw / t_sha_hw);
    printf("sink=%llu (anti-eliminacao)\n", static_cast<unsigned long long>(g_sink));
    delete[] buf;
    return 0;
}
