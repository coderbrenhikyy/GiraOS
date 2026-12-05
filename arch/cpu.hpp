#pragma once
// Recursos de CPU detectados em tempo de execucao (v1.0). Os caminhos rapidos
// do compositor e de memcpy/memset escolhem a implementacao por aqui:
//   x86_64 : SSE2 (base), SSE4.1, AVX2 (habilitado via XCR0 no boot), ERMS/FSRM
//   ARM64  : NEON/ASIMD (base ARMv8-A), LSE, CRC32, AES/SHA, DotProd, SVE/SVE2
//            (ARMv9-A), MOPS (ARMv8.8/v9.3: memcpy/memset em hardware), BF16, I8MM
//   ARMv7  : NEON/VFPv4 quando presentes
#include "../include/types.hpp"

namespace cpu {

struct Features {
    // x86_64
    bool sse2 = false, sse3 = false, ssse3 = false, sse41 = false, sse42 = false;
    bool popcnt = false, aes = false, pclmul = false, avx = false, avx2 = false, avx512f = false;
    bool bmi2 = false, erms = false, fsrm = false, sha = false, rdrand = false, rdseed = false;
    // ARM
    bool neon = false, fp = false, lse = false, crc32 = false, arm_aes = false, arm_pmull = false, arm_sha2 = false;
    bool dotprod = false, sve = false, sve2 = false, mops = false, bf16 = false, i8mm = false;
    bool sme = false, mte = false, bti = false, rndr = false;
    uint8_t arm_arch = 0;  // 8 = ARMv8-A, 9 = ARMv9-A (inferido por SVE2/recursos v9)
    uint8_t arm_minor = 0; // 8.x / 9.x aproximado
    char summary[160] = "";
};

inline Features& features() {
    static constinit Features f{};
    return f;
}

inline void add(char* s, size_t cap, bool on, const char* name) {
    if (!on) return;
    if (s[0]) kstd::strcat_safe(s, " ", cap);
    kstd::strcat_safe(s, name, cap);
}

#if defined(__x86_64__)
inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
}

// enable_avx: liga CR4.OSXSAVE e XCR0 (x87|SSE|AVX) — so em ring 0 (bare metal).
inline void detect(bool enable_avx) {
    Features& f = features();
    uint32_t a, b, c, d, maxl;
    cpuid(0, 0, maxl, b, c, d);
    cpuid(1, 0, a, b, c, d);
    f.sse2 = d & (1u << 26);
    f.sse3 = c & 1u; f.pclmul = c & (1u << 1); f.ssse3 = c & (1u << 9); f.sse41 = c & (1u << 19); f.sse42 = c & (1u << 20);
    f.popcnt = c & (1u << 23); f.aes = c & (1u << 25); f.rdrand = c & (1u << 30);
    bool has_xsave = c & (1u << 26), has_avx_hw = c & (1u << 28);
    bool osxsave = c & (1u << 27);
    if (has_xsave && has_avx_hw && !osxsave && enable_avx) {
        uint64_t cr4;
        asm volatile("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1ULL << 18);
        asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
        osxsave = true;
    }
    if (osxsave && has_avx_hw) {
        uint32_t lo, hi;
        asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        if ((lo & 6) != 6 && enable_avx) {
            lo |= 7;
            asm volatile("xsetbv" :: "a"(lo), "d"(hi), "c"(0) : "memory");
            asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        }
        f.avx = (lo & 6) == 6;
    }
    if (maxl >= 7) {
        cpuid(7, 0, a, b, c, d);
        f.avx2 = f.avx && (b & (1u << 5));
        f.bmi2 = b & (1u << 8);
        f.erms = b & (1u << 9);
        f.rdseed = b & (1u << 18);
        f.avx512f = false; // nao usado (estado ZMM nao e habilitado)
        f.sha = b & (1u << 29);
        f.fsrm = d & (1u << 4);
    }
    char* s = f.summary;
    s[0] = 0;
    add(s, sizeof(f.summary), f.sse2, "SSE2");
    add(s, sizeof(f.summary), f.sse42, "SSE4.2");
    add(s, sizeof(f.summary), f.popcnt, "POPCNT");
    add(s, sizeof(f.summary), f.aes, "AES-NI");
    add(s, sizeof(f.summary), f.pclmul, "PCLMULQDQ");
    add(s, sizeof(f.summary), f.avx, "AVX");
    add(s, sizeof(f.summary), f.avx2, "AVX2");
    add(s, sizeof(f.summary), f.bmi2, "BMI2");
    add(s, sizeof(f.summary), f.sha, "SHA");
    add(s, sizeof(f.summary), f.erms, "ERMS");
    add(s, sizeof(f.summary), f.fsrm, "FSRM");
}
#elif defined(__aarch64__)
#define GIRA_MRS(reg, out) asm volatile("mrs %0, " reg : "=r"(out))
inline uint32_t fld(uint64_t v, int lo) { return static_cast<uint32_t>((v >> lo) & 0xF); }

inline void detect(bool) {
    Features& f = features();
    uint64_t isar0 = 0, isar1 = 0, isar2 = 0, pfr0 = 0, pfr1 = 0, zfr0 = 0, mmfr2 = 0;
    GIRA_MRS("id_aa64isar0_el1", isar0);
    GIRA_MRS("id_aa64isar1_el1", isar1);
    GIRA_MRS("S3_0_C0_C6_2", isar2);   // ID_AA64ISAR2_EL1 (RAZ em CPUs antigas)
    GIRA_MRS("id_aa64pfr0_el1", pfr0);
    GIRA_MRS("id_aa64pfr1_el1", pfr1);
    GIRA_MRS("S3_0_C0_C4_4", zfr0);    // ID_AA64ZFR0_EL1
    GIRA_MRS("id_aa64mmfr2_el1", mmfr2);
    f.fp   = fld(pfr0, 16) != 0xF;
    f.neon = fld(pfr0, 20) != 0xF;
    f.sve  = fld(pfr0, 32) >= 1;
    f.sve2 = f.sve && fld(zfr0, 0) >= 1;
    f.arm_aes   = fld(isar0, 4) >= 1;
    f.arm_pmull = fld(isar0, 4) >= 2;
    f.arm_sha2  = fld(isar0, 12) >= 1;
    f.crc32    = fld(isar0, 16) >= 1;
    f.lse      = fld(isar0, 20) >= 2;
    f.dotprod  = fld(isar0, 44) >= 1;
    f.rndr     = fld(isar0, 60) >= 1;
    f.bf16     = fld(isar1, 44) >= 1;
    f.i8mm     = fld(isar1, 52) >= 1;
    f.mops     = fld(isar2, 16) >= 1;
    f.bti      = fld(pfr1, 0) >= 1;
    f.mte      = fld(pfr1, 8) >= 1;
    f.sme      = fld(pfr1, 24) >= 1;
    (void)mmfr2;
    // Nivel arquitetural aproximado pelos recursos obrigatorios de cada versao.
    f.arm_arch = 8; f.arm_minor = 0;
    if (f.lse) f.arm_minor = 1;
    if (f.dotprod || fld(isar1, 16) >= 1 /* FCMA */) f.arm_minor = 3;
    if (fld(isar1, 20) >= 2 /* LRCPC2 */) f.arm_minor = 4;
    if (f.bf16 && f.i8mm) f.arm_minor = 6;
    if (f.mops) f.arm_minor = 8;
    if (f.sve2) { f.arm_arch = 9; f.arm_minor = f.mops ? 3 : (f.bf16 ? 2 : 0); }
    char* s = f.summary;
    s[0] = 0;
    char lvl[16] = "ARMv";
    kstd::cat_u64(lvl, f.arm_arch, sizeof(lvl));
    kstd::strcat_safe(lvl, ".", sizeof(lvl));
    kstd::cat_u64(lvl, f.arm_minor, sizeof(lvl));
    kstd::strcat_safe(lvl, "-A", sizeof(lvl));
    add(s, sizeof(f.summary), true, lvl);
    add(s, sizeof(f.summary), f.neon, "NEON");
    add(s, sizeof(f.summary), f.lse, "LSE");
    add(s, sizeof(f.summary), f.crc32, "CRC32");
    add(s, sizeof(f.summary), f.arm_aes, "AES");
    add(s, sizeof(f.summary), f.arm_pmull, "PMULL");
    add(s, sizeof(f.summary), f.arm_sha2, "SHA2");
    add(s, sizeof(f.summary), f.dotprod, "DotProd");
    add(s, sizeof(f.summary), f.bf16, "BF16");
    add(s, sizeof(f.summary), f.i8mm, "I8MM");
    add(s, sizeof(f.summary), f.sve, "SVE");
    add(s, sizeof(f.summary), f.sve2, "SVE2");
    add(s, sizeof(f.summary), f.sme, "SME");
    add(s, sizeof(f.summary), f.mops, "MOPS");
    add(s, sizeof(f.summary), f.mte, "MTE");
    add(s, sizeof(f.summary), f.bti, "BTI");
}
#undef GIRA_MRS
#elif defined(__arm__)
inline void detect(bool) {
    Features& f = features();
    f.arm_arch = 7;
#if defined(__ARM_NEON)
    f.neon = true;
#endif
    f.fp = true;
    kstd::strcpy_safe(f.summary, f.neon ? "ARMv7-A VFP NEON" : "ARMv7-A VFP", sizeof(f.summary));
}
#else
inline void detect(bool) {
    Features& f = features();
#if defined(__SSE2__)
    f.sse2 = true;
#endif
    kstd::strcpy_safe(f.summary, f.sse2 ? "SSE2 (hospedeiro)" : "generico", sizeof(f.summary));
}
#endif
} // namespace cpu
