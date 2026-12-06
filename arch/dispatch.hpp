#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — despacho por recursos da CPU (arch/dispatch.hpp).
//
// NOVO na v2.1 (módulo cache-cpu). Regra única, aplicada em todos os
// caminhos rápidos do kernel (memcpy/memset do compositor, AES, SHA,
// CRC/popcount):
//   recurso ausente => flag false => caminho escalar.
//   recurso presente => caminho acelerado, SEMPRE com fallback escalar
//   quando o tamanho não compensa ou o estado não foi habilitado.
//
// AVX-512: NUNCA usável nesta versão. cpu::features().avx512f_hw só diz
// que o hardware anuncia AVX512F e que o XCR0 tem opmask/ZMM; o kernel
// NÃO salva o estado ZMM (registros ZMM0-ZMM31 / opmask) na troca de
// contexto, portanto nenhuma rotina pode usar AVX-512 até que o
// salvamento de estado estendido seja implementado. can_use_avx512()
// devolve sempre false, de propósito, e o motivo está documentado aqui
// e no relatório — não é um bug, é uma trava de segurança.
//
// Freestanding: só "../arch/cpu.hpp" e "../include/types.hpp".
#include "cpu.hpp"

namespace dispatch {

enum class MemcpyPath : uint8_t { SCALAR = 0, SSE2, SSE41, AVX, AVX2, ERMS };
enum class AesPath : uint8_t { SCALAR = 0, AES_NI, ARM_AES };
enum class ShaPath : uint8_t { SCALAR = 0, SHA_NI, ARM_SHA2 };
enum class CrcPath : uint8_t { SCALAR = 0, SSE42_CRC32, ARM_CRC32 };
enum class SimdPath : uint8_t { SCALAR = 0, SSE2, SSE41, AVX, AVX2 };

inline const char* memcpy_path_name(MemcpyPath p) {
    switch (p) {
        case MemcpyPath::SSE2: return "SSE2";
        case MemcpyPath::SSE41: return "SSE4.1";
        case MemcpyPath::AVX: return "AVX";
        case MemcpyPath::AVX2: return "AVX2";
        case MemcpyPath::ERMS: return "ERMS (rep movsb)";
        default: return "escalar";
    }
}
inline const char* aes_path_name(AesPath p) {
    switch (p) {
        case AesPath::AES_NI: return "AES-NI";
        case AesPath::ARM_AES: return "AES (ARM)";
        default: return "escalar";
    }
}
inline const char* sha_path_name(ShaPath p) {
    switch (p) {
        case ShaPath::SHA_NI: return "SHA-NI";
        case ShaPath::ARM_SHA2: return "SHA2 (ARM)";
        default: return "escalar";
    }
}

// Maior caminho SIMD utilizável, sem considerar tamanho: AVX2 exige AVX
// ativo (XCR0 com x87+SSE+AVX); AVX exige a flag avx; SSE4.1 exige
// sse41; o piso x86_64 é SSE2. Sem SSE2, escalar.
inline SimdPath best_simd_path(const cpu::Features& f) {
    if (f.avx2 && f.avx) return SimdPath::AVX2;
    if (f.avx) return SimdPath::AVX;
    if (f.sse41) return SimdPath::SSE41;
    if (f.sse2) return SimdPath::SSE2;
    return SimdPath::SCALAR;
}

// memcpy/memset: ERMS (rep movsb/stosb) só compensa acima de rep_min
// (soc::tune().rep_min, em geral 64 com FSRM e 512 sem); abaixo disso o
// caminho SIMD/escalar é mais barato que a chamada ao rep. `size` é o
// tamanho da cópia em bytes.
inline MemcpyPath select_memcpy_path(const cpu::Features& f, size_t size, uint32_t rep_min) {
    if (f.erms && size >= rep_min && rep_min > 0) return MemcpyPath::ERMS;
    switch (best_simd_path(f)) {
        case SimdPath::AVX2: return MemcpyPath::AVX2;
        case SimdPath::AVX: return MemcpyPath::AVX;
        case SimdPath::SSE41: return MemcpyPath::SSE41;
        case SimdPath::SSE2: return MemcpyPath::SSE2;
        default: return MemcpyPath::SCALAR;
    }
}
inline MemcpyPath select_memcpy_path(const cpu::Features& f, size_t size) {
    return select_memcpy_path(f, size, 512);
}
// memset usa a mesma tabela (rep stosb no lugar de rep movsb).
inline MemcpyPath select_memset_path(const cpu::Features& f, size_t size, uint32_t rep_min) {
    return select_memcpy_path(f, size, rep_min);
}

// AES: AES-NI (x86) ou AES (ARM) quando a flag existe; senão, o software
// em tempo constante (kernel/crypto/aes.hpp) — nunca se presume AES-NI.
inline AesPath select_aes_path(const cpu::Features& f) {
    if (f.aes) return AesPath::AES_NI;
    if (f.arm_aes) return AesPath::ARM_AES;
    return AesPath::SCALAR;
}
// SHA: SHA-NI (x86, folha 7 EBX bit 29) ou SHA2 (ARM); senão, software.
inline ShaPath select_sha_path(const cpu::Features& f) {
    if (f.sha) return ShaPath::SHA_NI;
    if (f.arm_sha2) return ShaPath::ARM_SHA2;
    return ShaPath::SCALAR;
}
// CRC32/popcount: SSE4.2 traz CRC32 (e POPCNT é folha 1 ECX bit 23).
inline CrcPath select_crc_path(const cpu::Features& f) {
    if (f.sse42) return CrcPath::SSE42_CRC32;
    if (f.crc32) return CrcPath::ARM_CRC32;
    return CrcPath::SCALAR;
}

// AVX-512: sempre falso nesta versão (ver cabeçalho). A função existe
// para que nenhum chamador teste avx512f_hw por engano: o único teste
// correto de "posso usar AVX-512" é este.
inline bool can_use_avx512(const cpu::Features& /*f*/) { return false; }
inline const char* avx512_disabled_reason() {
    return "estado ZMM/opmask nao salvo na troca de contexto";
}

// Linha de relatório em pt-BR para `sys`: ex.:
//   "Despacho: memcpy AVX2, AES AES-NI, SHA escalar, AVX512F desativado (estado ZMM nao salvo)"
inline bool format_dispatch(char* buf, size_t cap, const cpu::Features& f) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    kstd::strcat_safe(buf, "Despacho: memcpy ", cap);
    kstd::strcat_safe(buf, memcpy_path_name(select_memcpy_path(f, 4096)), cap);
    kstd::strcat_safe(buf, ", AES ", cap);
    kstd::strcat_safe(buf, aes_path_name(select_aes_path(f)), cap);
    kstd::strcat_safe(buf, ", SHA ", cap);
    kstd::strcat_safe(buf, sha_path_name(select_sha_path(f)), cap);
    kstd::strcat_safe(buf, ", AVX512F desativado (", cap);
    kstd::strcat_safe(buf, avx512_disabled_reason(), cap);
    kstd::strcat_safe(buf, ")", cap);
    return true;
}

}  // namespace dispatch
