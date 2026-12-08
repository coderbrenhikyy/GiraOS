#pragma once
// GiraOS Elite v4.4 (R3-C2 / Preparacao T-30): validador freestanding de segmentos ELF64.
// Rejeita: magic/classe/endianness/arquitetura invalidos, segmentos W+X (violacao W^X),
// desalinhamento de pagina, filesz > memsz, OOB de arquivo, enderecos de kernel e sobreposicao.
#include <stdint.h>
#include <stddef.h>
#include "abi/giraos_abi_v1.h"
#include "user_access.hpp"

namespace elf_val {

inline constexpr uint32_t PT_LOAD = 1u;
inline constexpr uint32_t PF_X    = 1u;
inline constexpr uint32_t PF_W    = 2u;
inline constexpr uint32_t PF_R    = 4u;
inline constexpr uint16_t EM_X86_64 = 62u;
inline constexpr uint16_t EM_AARCH64 = 183u;

enum class Err : uint8_t {
    OK = 0,
    TOO_SMALL,
    BAD_MAGIC,
    BAD_CLASS_OR_ENDIAN,
    BAD_MACHINE,
    BAD_PHDR_TABLE,
    WX_VIOLATION,
    BAD_ALIGNMENT,
    BAD_SIZES,
    NON_USER_ADDRESS,
    OVERLAP,
    NO_LOAD_SEGMENTS
};

struct Segment {
    uint64_t vaddr = 0;
    uint64_t offset = 0;
    uint64_t filesz = 0;
    uint64_t memsz = 0;
    uint32_t flags = 0;
};

struct Summary {
    uint64_t entry = 0;
    uint16_t machine = 0;
    uint32_t load_count = 0;
    Segment  loads[16]{};
};

inline uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}
inline uint32_t rd32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
inline uint64_t rd64(const uint8_t* p) {
    return uint64_t(rd32(p)) | (uint64_t(rd32(p + 4)) << 32);
}

inline Err validate_elf64(const uint8_t* img, size_t len, Summary& out) {
    out = Summary{};
    if (!img || len < 64u) return Err::TOO_SMALL;
    if (img[0] != 0x7Fu || img[1] != 'E' || img[2] != 'L' || img[3] != 'F') return Err::BAD_MAGIC;
    if (img[4] != 2u || img[5] != 1u || img[6] != 1u) return Err::BAD_CLASS_OR_ENDIAN; // ELF64, LE, v1
    const uint16_t e_type = rd16(img + 16);
    const uint16_t e_mach = rd16(img + 18);
    if ((e_type != 2u && e_type != 3u) || (e_mach != EM_X86_64 && e_mach != EM_AARCH64)) return Err::BAD_MACHINE;

    const uint64_t e_entry = rd64(img + 24);
    const uint64_t e_phoff = rd64(img + 32);
    const uint16_t e_phentsize = rd16(img + 54);
    const uint16_t e_phnum = rd16(img + 56);
    if (!user_access::is_canonical_user_addr(e_entry)) return Err::NON_USER_ADDRESS;
    if (e_phentsize < 56u || e_phnum == 0u || e_phnum > 64u) return Err::BAD_PHDR_TABLE;
    if (e_phoff > len || static_cast<uint64_t>(e_phnum) * e_phentsize > len - e_phoff) return Err::BAD_PHDR_TABLE;

    out.entry = e_entry;
    out.machine = e_mach;

    for (uint16_t i = 0; i < e_phnum; ++i) {
        const uint8_t* ph = img + e_phoff + static_cast<size_t>(i) * e_phentsize;
        const uint32_t p_type = rd32(ph + 0);
        if (p_type != PT_LOAD) continue;
        if (out.load_count >= 16u) return Err::BAD_PHDR_TABLE;

        const uint32_t p_flags  = rd32(ph + 4);
        const uint64_t p_offset = rd64(ph + 8);
        const uint64_t p_vaddr  = rd64(ph + 16);
        const uint64_t p_filesz = rd64(ph + 32);
        const uint64_t p_memsz  = rd64(ph + 40);
        const uint64_t p_align  = rd64(ph + 48);

        // Regra W^X absoluta: proibe segmento gravavel e executavel simultaneamente
        if ((p_flags & PF_W) && (p_flags & PF_X)) return Err::WX_VIOLATION;
        if (p_memsz == 0u || p_filesz > p_memsz) return Err::BAD_SIZES;
        if (p_offset > len || p_filesz > len - p_offset) return Err::BAD_SIZES;
        if (p_align != 0u && ((p_align & (p_align - 1u)) != 0u || (p_vaddr % GIRAOS_PAGE_SIZE) != (p_offset % GIRAOS_PAGE_SIZE))) {
            return Err::BAD_ALIGNMENT;
        }
        if (p_memsz > 0x10000000ULL) return Err::BAD_SIZES; // teto 256 MiB por segmento
        if (!user_access::validate_user_range(p_vaddr, static_cast<size_t>(p_memsz))) return Err::NON_USER_ADDRESS;

        const uint64_t seg_lo = p_vaddr & ~(GIRAOS_PAGE_SIZE - 1u);
        const uint64_t seg_hi = ((p_vaddr + p_memsz - 1u) | (GIRAOS_PAGE_SIZE - 1u));
        for (uint32_t j = 0; j < out.load_count; ++j) {
            const uint64_t o_lo = out.loads[j].vaddr & ~(GIRAOS_PAGE_SIZE - 1u);
            const uint64_t o_hi = ((out.loads[j].vaddr + out.loads[j].memsz - 1u) | (GIRAOS_PAGE_SIZE - 1u));
            if (!(seg_hi < o_lo || seg_lo > o_hi)) return Err::OVERLAP;
        }
        out.loads[out.load_count++] = Segment{p_vaddr, p_offset, p_filesz, p_memsz, p_flags};
    }

    if (out.load_count == 0u) return Err::NO_LOAD_SEGMENTS;
    return Err::OK;
}

} // namespace elf_val
