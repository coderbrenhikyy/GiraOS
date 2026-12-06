#pragma once
// GiraOS Elite v2.2 — Aceleracao de hash por hardware (frente Drivers).
//
// Liga o despacho de `arch/dispatch.hpp` (que na v2.1 so EXISTIA: a
// deteccao de SSE4.2/SHA-NI ja estava em `arch/cpu.hpp`, mas nenhum
// caminho de hash a usava) as rotinas reais:
//
//   * CRC-32C (Castagnoli, polinomio refletido 0x82F63B78): instrucao
//     CRC32 do SSE4.2 em x86_64 (`_mm_crc32_u64`) e instrucao CRC32 do
//     ARMv8 (`__crc32d`, extensao CRC) em AArch64. Despacho por
//     `dispatch::select_crc_path()`.
//   * CRC-32/IEEE (ZIP/PNG/GZIP, polinomio refletido 0xEDB88320, o de
//     `archive::crc32`): a instrucao CRC32 do SSE4.2 / ARM NAO calcula
//     este polinomio — ela calcula CRC-32C. Afirmar que o SSE4.2
//     "acelera o CRC32 do ZIP" seria falso. O caminho rapido do IEEE
//     aqui e slicing-by-8 escalar (8 tabelas), sem instrucao especial,
//     com o mesmo resultado bit a bit do byte-a-byte de referencia.
//     (PCLMULQDQ com folding, que aceleraria o IEEE de verdade, fica
//     como trabalho futuro — ver RELATORIO-DRIVERS-v2.2.md.)
//   * SHA-256: `crypto::Sha256` da v2.1 JA despacha para SHA-NI quando
//     `cpu::features().sha` esta ligado (e para ARM SHA2 no ARM64).
//     O que faltava era a LIGACAO: este header expoe
//     `sha256_path()` (via `dispatch::select_sha_path()`), o rotulo
//     do caminho ativo e um `sha256_sw()` de referencia para
//     comparacao, e documenta que o kernel precisa chamar
//     `cpu::detect()` antes de qualquer hash (sem deteccao, tudo
//     cai no escalar — por desenho).
//
// Convencoes (iguais as de `archive::crc32_update`):
//   crc32c_update(crc, p, n): `crc` e o estado ACUMULADO (0 no inicio);
//   crc32c_update(crc32c_update(0, A), B) == crc32c(A||B).
//   crc32c(p, n) == crc32c_update(0, p, n). Idem para o IEEE.
//
// Freestanding: "../include/types.hpp", "cpu.hpp", "dispatch.hpp" e
// "../kernel/crypto/sha2.hpp". Intrinsecos x86 via <nmmintrin.h>
// (SSE4.2) e ARM via <arm_acle.h>, sempre atras de
// `__attribute__((target(...)))` — o TU inteiro NAO precisa de
// -msse4.2/-march=armv8+crc, e o codigo escalar continua compilando
// em qualquer alvo. NUNCA chame as funcoes `*_hw` sem antes
// confirmar o recurso em `cpu::Features`: em CPU sem SSE4.2 a
// instrucao gera #UD (SIGILL no host).
#include "../include/types.hpp"
#include "cpu.hpp"
#include "dispatch.hpp"
#include "../kernel/crypto/sha2.hpp"

#if defined(__x86_64__)
#include <nmmintrin.h>
#elif defined(__aarch64__)
#include <arm_acle.h>
#endif

namespace hashaccel {

// ------------------------------------------------------------------ tabelas
// Tabela CRC-32C (refletido 0x82F63B78) e tabelas slicing-by-8 do IEEE,
// geradas em tempo de compilacao (C++20 constexpr). Nenhum estado
// estatico mutavel: nao ha a race de inicializacao preguicosa que a
// auditoria v2.1 encontrou em `archive::crc32_update` (A-07).
struct Crc32cTable {
    uint32_t t[256];
};
constexpr Crc32cTable make_crc32c_table() {
    Crc32cTable s{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0x82F63B78u ^ (c >> 1)) : (c >> 1);
        s.t[i] = c;
    }
    return s;
}
inline constexpr Crc32cTable CRC32C_TABLE = make_crc32c_table();

struct IeeeTables {
    uint32_t t[8][256];
};
constexpr IeeeTables make_ieee_tables() {
    IeeeTables s{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s.t[0][i] = c;
    }
    for (int k = 1; k < 8; ++k)
        for (uint32_t i = 0; i < 256; ++i)
            s.t[k][i] = (s.t[k - 1][i] >> 8) ^ s.t[0][s.t[k - 1][i] & 0xFFu];
    return s;
}
inline constexpr IeeeTables IEEE_TABLES = make_ieee_tables();

// ------------------------------------------------------------------ CRC-32C
// Referencia escalar (tabela). Vetor: crc32c("123456789") = 0xE3069283.
inline uint32_t crc32c_sw_update(uint32_t crc, const uint8_t* p, size_t n) {
    if (!p) return crc;
    uint32_t c = ~crc;
    for (size_t i = 0; i < n; ++i) c = CRC32C_TABLE.t[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

#if defined(__x86_64__)
// SSE4.2: a instrucao CRC32 opera sobre o estado invertido; blocos de
// 8/4/2/1 bytes. `memcpy` para os loads desalinhados (definido e sem
// custo: o compilador emite um load desalinhado).
__attribute__((target("sse4.2"))) inline uint32_t crc32c_hw_x86_update(uint32_t crc, const uint8_t* p, size_t n) {
    if (!p) return crc;
    uint32_t c = ~crc;
    while (n >= 8) {
        uint64_t v = 0;
        memcpy(&v, p, 8);
        c = _mm_crc32_u64(c, v);
        p += 8;
        n -= 8;
    }
    if (n >= 4) {
        uint32_t v = 0;
        memcpy(&v, p, 4);
        c = _mm_crc32_u32(c, v);
        p += 4;
        n -= 4;
    }
    if (n >= 2) {
        uint16_t v = 0;
        memcpy(&v, p, 2);
        c = _mm_crc32_u16(c, v);
        p += 2;
        n -= 2;
    }
    if (n >= 1) c = _mm_crc32_u8(c, *p);
    return ~c;
}
#elif defined(__aarch64__)
// ARMv8 CRC32: as instrucoes __crc32* tambem calculam CRC-32C
// (Castagnoli), nao o IEEE. Mesma convencao de estado invertido.
__attribute__((target("crc"))) inline uint32_t crc32c_hw_arm_update(uint32_t crc, const uint8_t* p, size_t n) {
    if (!p) return crc;
    uint32_t c = ~crc;
    while (n >= 8) {
        uint64_t v = 0;
        memcpy(&v, p, 8);
        c = __crc32d(c, v);
        p += 8;
        n -= 8;
    }
    if (n >= 4) {
        uint32_t v = 0;
        memcpy(&v, p, 4);
        c = __crc32w(c, v);
        p += 4;
        n -= 4;
    }
    if (n >= 2) {
        uint16_t v = 0;
        memcpy(&v, p, 2);
        c = __crc32h(c, v);
        p += 2;
        n -= 2;
    }
    if (n >= 1) c = __crc32b(c, *p);
    return ~c;
}
#endif

// Despacho: hardware quando o caminho existe, escalar caso contrario.
// `f` vem de `cpu::features()` (depois de `cpu::detect()`).
inline uint32_t crc32c_update(uint32_t crc, const uint8_t* p, size_t n, const cpu::Features& f) {
    switch (dispatch::select_crc_path(f)) {
#if defined(__x86_64__)
        case dispatch::CrcPath::SSE42_CRC32: return crc32c_hw_x86_update(crc, p, n);
#elif defined(__aarch64__)
        case dispatch::CrcPath::ARM_CRC32: return crc32c_hw_arm_update(crc, p, n);
#endif
        default: return crc32c_sw_update(crc, p, n);
    }
}
inline uint32_t crc32c(const uint8_t* p, size_t n, const cpu::Features& f) {
    return crc32c_update(0, p, n, f);
}
inline const char* crc32c_path_name(const cpu::Features& f) {
    switch (dispatch::select_crc_path(f)) {
        case dispatch::CrcPath::SSE42_CRC32: return "CRC32C por hardware (SSE4.2)";
        case dispatch::CrcPath::ARM_CRC32: return "CRC32C por hardware (ARM CRC32)";
        default: return "CRC32C escalar (tabela)";
    }
}

// ------------------------------------------------------------------ CRC-32/IEEE
// Referencia byte-a-byte (o algoritmo de `archive::crc32_update` /
// `perf::crc32`). Vetor: crc32_ieee("123456789") = 0xCBF43926.
inline uint32_t crc32_ieee_byte_update(uint32_t crc, const uint8_t* p, size_t n) {
    if (!p) return crc;
    uint32_t c = ~crc;
    for (size_t i = 0; i < n; ++i) c = IEEE_TABLES.t[0][(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

// Slicing-by-8: 8 bytes por iteracao. Mesmo resultado do byte-a-byte
// (verificado nos testes para todos os comprimentos 0..1024 e em
// blocos de 64 MiB). Nao usa instrucao CRC32: o polinomio IEEE nao e
// o da instrucao.
inline uint32_t crc32_ieee_update(uint32_t crc, const uint8_t* p, size_t n) {
    if (!p) return crc;
    uint32_t c = ~crc;
    while (n >= 8) {
        uint32_t x = c ^ (static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
                          (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24));
        uint32_t y = static_cast<uint32_t>(p[4]) | (static_cast<uint32_t>(p[5]) << 8) |
                     (static_cast<uint32_t>(p[6]) << 16) | (static_cast<uint32_t>(p[7]) << 24);
        c = IEEE_TABLES.t[7][x & 0xFFu] ^ IEEE_TABLES.t[6][(x >> 8) & 0xFFu] ^
            IEEE_TABLES.t[5][(x >> 16) & 0xFFu] ^ IEEE_TABLES.t[4][x >> 24] ^
            IEEE_TABLES.t[3][y & 0xFFu] ^ IEEE_TABLES.t[2][(y >> 8) & 0xFFu] ^
            IEEE_TABLES.t[1][(y >> 16) & 0xFFu] ^ IEEE_TABLES.t[0][y >> 24];
        p += 8;
        n -= 8;
    }
    while (n--) c = IEEE_TABLES.t[0][(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return ~c;
}
inline uint32_t crc32_ieee(const uint8_t* p, size_t n) { return crc32_ieee_update(0, p, n); }

// ------------------------------------------------------------------ SHA-256
// O caminho de hardware JA existe em `crypto::Sha256::block()` (SHA-NI
// em x86_64, ARM SHA2 em AArch64) e e escolhido por
// `Sha256::use_hw()`, que le `cpu::features()`. Estas funcoes sao a
// ligacao via `dispatch.hpp`: o relatorio de caminho e a referencia
// de software para comparacao/benchmark.
inline dispatch::ShaPath sha256_path(const cpu::Features& f) {
    return dispatch::select_sha_path(f);
}
inline const char* sha256_path_name(const cpu::Features& f) {
    switch (dispatch::select_sha_path(f)) {
        case dispatch::ShaPath::SHA_NI: return "SHA-256 por hardware (SHA-NI)";
        case dispatch::ShaPath::ARM_SHA2: return "SHA-256 por hardware (ARM SHA2)";
        default: return "SHA-256 escalar (software)";
    }
}
// true quando o `crypto::Sha256` vai de fato usar a instrucao (requer
// `cpu::detect()` ja executado e o recurso presente). E o teste de
// sanidade da ligacao: `sha256_path()` diz o caminho do dispatch e
// `sha256_hw_active()` diz o que o hash vai fazer.
inline bool sha256_hw_active() { return crypto::Sha256::use_hw(); }
inline void sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}
// Referencia de software: desliga o hardware, calcula, religa.
// Uso single-thread (benchmark/teste). Devolve o digest escalar.
inline void sha256_sw(const uint8_t* data, size_t len, uint8_t out[32]) {
    bool was = crypto::Sha256::hw_accel_enabled();
    crypto::Sha256::hw_accel_enabled() = false;
    crypto::Sha256::hash(data, len, out);
    crypto::Sha256::hw_accel_enabled() = was;
}

// Linha de relatorio em pt-BR para `sys` / bench.
inline bool format_hash_paths(char* buf, size_t cap, const cpu::Features& f) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    kstd::strcat_safe(buf, "Hash: CRC32C ", cap);
    kstd::strcat_safe(buf, crc32c_path_name(f), cap);
    kstd::strcat_safe(buf, ", SHA-256 ", cap);
    kstd::strcat_safe(buf, sha256_path_name(f), cap);
    kstd::strcat_safe(buf, ", CRC32/IEEE slicing-by-8 (sem instrucao para este polinomio)", cap);
    return true;
}

}  // namespace hashaccel
