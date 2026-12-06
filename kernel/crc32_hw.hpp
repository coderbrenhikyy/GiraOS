// GiraOS Elite v2.2 — CRC32 por hardware (frente desempenho/validacao).
//
// NOVO na v2.2. Resolve o gargalo G-04 da v2.1: o CRC32 escalar por tabela
// media 0,09 GB/s em 64 MiB (relatorio de desempenho v2.1, secao 5.3). O
// modulo cache-cpu ja previa o despacho (`dispatch::select_crc_path()`),
// mas nenhum caminho rapido existia: este header implementa o caminho.
//
// CORRECAO IMPORTANTE (achado desta frente, verificado por teste real):
// a instrucao CRC32 (SSE4.2) e a instrucao CRC32 do ARMv8 NAO calculam
// o CRC-32/IEEE (polinomio 0x04C11DB7, o de `kernel/perf_bench.hpp` e
// do zlib) — elas calculam o **CRC-32C/Castagnoli** (polinomio
// 0x1EDC6F41). Prova executada nesta sessao: "123456789" pela instrucao
// da 0xE3069283 (check value do CRC-32C), nao 0xCBF43926 (check value
// do CRC-32/IEEE). A recomendacao G-04 da v2.1 ("usar a instrucao
// CRC32") estava, portanto, incompleta: o CRC-32/IEEE existente NAO
// pode usar a instrucao. O que este header faz:
//   * implementa o **CRC-32C** escalar (tabela, polinomio refletido
//     0x82F63B78) e por hardware (SSE4.2 / ARM CRC), bit a bit iguais;
//   * expoe o CRC-32/IEEE escalar como referencia (`ieee_escalar()`),
//     para ninguem confundir os dois — os valores sao diferentes;
//   * `calcular()` = CRC-32C (o unico que o hardware acelera).
// Caminhos de integridade NOVOS do kernel devem usar CRC-32C (via
// `calcular()`); o CRC-32/IEEE existente continua escalar ate alguem
// decidir migra-lo — e uma decisao de formato, nao de desempenho.
//
//   * x86_64: instrucao CRC32 (SSE4.2, folha 1 ECX bit 20), 8 bytes por
//     passo (`__builtin_ia32_crc32di`), com cauda de 4/2/1 bytes.
//   * ARM64: instrucoes CRC32B/H/W/X (extensao CRC, ID_AA64ISAR0_EL1),
//     8 bytes por passo. Codigo presente, NAO TESTADO: nao ha
//     cross-compiler ARM64 nem QEMU neste ambiente (ver RELATORIO).
//   * Sem o recurso (ou sem a flag), o caminho escalar por tabela e
//     usado. A escolha e SEMPRE por `dispatch::select_crc_path()`,
//     nunca por presuncao.
//
// Regras de seguranca:
//   * As rotinas de hardware usam `__attribute__((target(...)))` para
//     que o resto do kernel continue compilado sem SSE4.2/CRC: o
//     compilador nao pode vazar as instrucoes para fora da funcao.
//   * `por_hardware()` NUNCA e chamada sem antes confirmar o recurso
//     em `cpu::Features` (ver `calcular()`); chamar direto num CPU sem
//     SSE4.2/CRC gera #UD (x86) ou excecao de instrucao (ARM).
//   * Leituras desalinhadas usam `memcpy` para o valor de 64 bits —
//     nunca um cast para `uint64_t*` (UB em desalinhado).
//   * AVX-512 nao e usado aqui nem em nenhum caminho rapido desta
//     versao (estado ZMM nao salvo na troca de contexto).
//
// Freestanding: so "../include/types.hpp" e "../arch/dispatch.hpp"
// (que so inclui "../arch/cpu.hpp" e "../include/types.hpp").
// Compativel com -Wall -Wextra -Werror e -fsanitize=address,undefined.
#pragma once
#include "../include/types.hpp"
#include "../arch/dispatch.hpp"

namespace crc32hw {

// Check values ("123456789"): CRC-32C = 0xE3069283; CRC-32/IEEE = 0xCBF43926.
constexpr uint32_t kCheckCrc32c = 0xE3069283u;
constexpr uint32_t kCheckCrc32Ieee = 0xCBF43926u;

// Caminho efetivo, decidido pelo despacho unico do kernel.
enum class Caminho : uint8_t { Escalar = 0, SSE42, ARM_CRC };

inline Caminho caminho(const cpu::Features& f) {
    switch (dispatch::select_crc_path(f)) {
        case dispatch::CrcPath::SSE42_CRC32: return Caminho::SSE42;
        case dispatch::CrcPath::ARM_CRC32: return Caminho::ARM_CRC;
        default: return Caminho::Escalar;
    }
}

inline bool hw_disponivel(const cpu::Features& f) {
    return caminho(f) != Caminho::Escalar;
}

inline const char* caminho_nome(Caminho c) {
    switch (c) {
        case Caminho::SSE42: return "CRC-32C (SSE4.2)";
        case Caminho::ARM_CRC: return "CRC-32C (ARMv8 CRC)";
        default: return "CRC-32C escalar (tabela)";
    }
}

// ---------------------------------------------------------- escalar
// Tabela de CRC-32C (polinomio refletido 0x82F63B78 = Castagnoli).
inline void tabela(uint32_t t[256]) {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (0x82F63B78u ^ (c >> 1)) : (c >> 1);
        t[i] = c;
    }
}

// CRC-32C escalar (tabela). Mesmo valor que o hardware, byte a byte.
inline uint32_t escalar(const uint8_t* p, size_t n, const uint32_t t[256]) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// CRC-32/IEEE escalar (polinomio refletido 0xEDB88320) — REFERENCIA
// APENAS. E o algoritmo de `kernel/perf_bench.hpp::crc32()`. Nao e
// acelerado por este header: a instrucao calcula CRC-32C, nao este.
// Mantido aqui para que nenhum chamador confunda os dois valores.
inline void tabela_ieee(uint32_t t[256]) {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        t[i] = c;
    }
}
inline uint32_t ieee_escalar(const uint8_t* p, size_t n, const uint32_t t[256]) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ------------------------------------------------- hardware x86_64
#if defined(__x86_64__)
#if defined(__GNUC__) || defined(__clang__)
// `target("sse4.2")`: so esta funcao pode emitir CRC32. O chamador
// garante o recurso (ver `calcular()`); sem ele, #UD.
// Devolve CRC-32C (a instrucao usa o polinomio de Castagnoli).
__attribute__((target("sse4.2"))) inline uint32_t por_hardware_x86(const uint8_t* p, size_t n) {
    uint64_t c = 0xFFFFFFFFull;
    size_t i = 0;
    // Cabeca desalinhada, byte a byte, ate o alinhamento de 8.
    while (i < n && ((uintptr_t)(p + i) & 7u) != 0) {
        c = __builtin_ia32_crc32qi((uint32_t)c, p[i]);
        ++i;
    }
    // Corpo: 8 bytes por instrucao (leitura por memcpy, sem UB).
    for (; i + 8 <= n; i += 8) {
        uint64_t v = 0;
        __builtin_memcpy(&v, p + i, 8);
        c = __builtin_ia32_crc32di(c, v);
    }
    // Cauda: 4, 2 e 1 bytes.
    if (i + 4 <= n) {
        uint32_t v = 0;
        __builtin_memcpy(&v, p + i, 4);
        c = __builtin_ia32_crc32si((uint32_t)c, v);
        i += 4;
    }
    if (i + 2 <= n) {
        uint16_t v = 0;
        __builtin_memcpy(&v, p + i, 2);
        c = __builtin_ia32_crc32hi((uint32_t)c, v);
        i += 2;
    }
    if (i < n) c = __builtin_ia32_crc32qi((uint32_t)c, p[i]);
    return (uint32_t)(c ^ 0xFFFFFFFFull);
}
#endif
#endif

// --------------------------------------------------- hardware ARM64
// NAO TESTADO (sem cross-compiler ARM64 nem QEMU neste ambiente).
// Compila sob aarch64 com GCC/Clang; a selecao em tempo de execucao
// passa por `caminho()` (flag `crc32` de ID_AA64ISAR0_EL1).
// Devolve CRC-32C (a instrucao ARM CRC tambem usa Castagnoli).
#if defined(__aarch64__)
#if defined(__GNUC__) || defined(__clang__)
__attribute__((target("arch=armv8-a+crc"))) inline uint32_t por_hardware_arm(const uint8_t* p, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    size_t i = 0;
    while (i < n && ((uintptr_t)(p + i) & 7u) != 0) {
        c = __builtin_aarch64_crc32b(c, p[i]);
        ++i;
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t v = 0;
        __builtin_memcpy(&v, p + i, 8);
        c = __builtin_aarch64_crc32x(c, v);
    }
    if (i + 4 <= n) {
        uint32_t v = 0;
        __builtin_memcpy(&v, p + i, 4);
        c = __builtin_aarch64_crc32w(c, v);
        i += 4;
    }
    if (i + 2 <= n) {
        uint16_t v = 0;
        __builtin_memcpy(&v, p + i, 2);
        c = __builtin_aarch64_crc32h(c, v);
        i += 2;
    }
    if (i < n) c = __builtin_aarch64_crc32b(c, p[i]);
    return c ^ 0xFFFFFFFFu;
}
#endif
#endif

// ------------------------------------------------------------- API
// CRC-32C (init 0xFFFFFFFF, xor final). Escolhe hardware quando
// `dispatch::select_crc_path(f)` o autoriza; senao, escalar.
// `tab` so e usada no caminho escalar (pode ser nula com hardware).
// NAO e o CRC-32/IEEE de perf_bench.hpp — ver o cabecalho.
inline uint32_t calcular(const uint8_t* p, size_t n, const cpu::Features& f,
                         const uint32_t tab[256]) {
    if (!p) return 0;
    switch (caminho(f)) {
#if defined(__x86_64__)
        case Caminho::SSE42:
#if defined(__GNUC__) || defined(__clang__)
            return por_hardware_x86(p, n);
#else
            break;
#endif
#endif
#if defined(__aarch64__)
        case Caminho::ARM_CRC:
#if defined(__GNUC__) || defined(__clang__)
            return por_hardware_arm(p, n);
#else
            break;
#endif
#endif
        default:
            break;
    }
    return tab ? escalar(p, n, tab) : 0;
}

// Vetor de referencia "123456789" -> 0xE3069283 (check value do CRC-32C).
inline bool confere_check_value(const cpu::Features& f, const uint32_t tab[256]) {
    static const uint8_t v[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    return calcular(v, sizeof v, f, tab) == kCheckCrc32c;
}

}  // namespace crc32hw
