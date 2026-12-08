#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — CPU: deteccao estendida x86_64 (Intel + AMD) e ARM.
//
// VERSAO ESTENDIDA da v1.13 (arch/cpu.hpp da v1.13 copiada como base e
// estendida; tudo o que existia foi preservado: campos de Features, o
// comportamento de detect(bool) e os ramos ARM64/ARMv7/generico).
// Acrescimos desta versao (x86_64):
//   * fabricante (GenuineIntel / AuthenticAMD / outros), familia, modelo
//     (com familia/modelo estendidos), stepping e brand string;
//   * recursos estendidos: FMA, BMI1, LZCNT, MOVBE, XSAVEOPT, RDSEED/RDRAND,
//     SMAP/SMEP, ADX, PREFETCHW; AMD: SSE4a, XOP, TBM, FMA4, topoext,
//     perfmon (PerfMonV2); TSC invariante, APIC/x2APIC, MTRR, PAT, PSE36,
//     NX, paginas de 1 GiB, HTT, linha de cache e CPUs logicas;
//   * AVX512F: apenas DETECCAO do hardware (folha 7 EBX bit 16 + XCR0 com
//     opmask/ZMM, bits 5, 6 e 7). O recurso fica DESABILITADO por padrao:
//     o kernel nao salva o estado ZMM (registros ZMM0-ZMM31 / opmask) na
//     troca de contexto, portanto nenhuma rotina pode usar AVX-512 ate que
//     o salvamento de estado estendido seja implementado. O campo
//     avx512f (usavel) continua sempre false; avx512f_hw diz apenas que o
//     hardware o anuncia. Nao afirme uso de AVX-512 sem salvar o estado.
//   * matriz de geracoes (generation_name): familia/modelo -> nome da
//     geracao quando conhecido; fora da tabela retorna "desconhecido".
//     Modelos ambiguos (o mesmo modelo em duas geracoes) devolvem o nome
//     combinado, documentado na tabela.
// Acrescimos desta consolidacao (modulo cache-cpu, v2.1):
//   * decodificadores PUROS por folha (decode_vendor_regs, decode_leaf1_regs,
//     decode_leaf7_regs, decode_ext1_regs, ...): detect() passa a ser uma
//     camada fina sobre eles (só CR4/XCR0, que exigem ring 0, ficam em
//     detect()), e decode_fake() preenche Features a partir de uma tabela
//     sintética de folhas — é o que permite ao host_sim testar Intel/AMD
//     com CPUID falso injetado, sem CPU real. Os testes cruzam decode_fake()
//     com o CPUID direto do hospedeiro.
// Regra geral: recurso ausente => flag false e caminho escalar. Nada aqui
// inventa capacidade: tudo vem de CPUID (ou de MIDR, no ARM).
// Freestanding: so "../include/types.hpp" e helpers kstd. Sem headers da std.
#include "../include/types.hpp"

namespace cpu {

// Fabricante x86, lido da folha 0 (EBX, EDX, ECX). OTHER = qualquer outro
// fabricante (ex.: Centaur, Hygon, QEMU/TCG) — detectado, nao presumido.
enum class Vendor : uint8_t { UNKNOWN = 0, INTEL, AMD, OTHER };

struct Features {
    // x86_64 (v1.13, preservados)
    bool sse2 = false, sse3 = false, ssse3 = false, sse41 = false, sse42 = false;
    bool popcnt = false, aes = false, pclmul = false, avx = false, avx2 = false, avx512f = false;
    bool bmi2 = false, erms = false, fsrm = false, sha = false, rdrand = false, rdseed = false;
    // x86_64 (v2.1 — recursos estendidos)
    bool fma = false;       // FMA3 (folha 1 ECX bit 12)
    bool bmi1 = false;      // folha 7 EBX bit 3
    bool lzcnt = false;     // ABM/LZCNT, folha 0x80000001 ECX bit 5 (AMD e Intel)
    bool movbe = false;     // folha 1 ECX bit 22
    bool xsaveopt = false;  // folha 0xD subfolha 1 EAX bit 0
    bool smap = false;      // folha 7 EBX bit 20
    bool smep = false;      // folha 7 EBX bit 7
    bool adx = false;       // folha 7 EBX bit 19
    bool prefetchw = false; // folha 0x80000001 ECX bit 8
    bool sse4a = false;     // AMD, folha 0x80000001 ECX bit 6 (so deteccao)
    bool xop = false;       // AMD, folha 0x80000001 ECX bit 11 (so deteccao)
    bool tbm = false;       // AMD, folha 0x80000001 ECX bit 21 (so deteccao)
    bool fma4 = false;      // AMD, folha 0x80000001 ECX bit 16 (so deteccao)
    bool topoext = false;   // AMD, folha 0x80000001 ECX bit 22
    bool perfmon = false;   // AMD PerfMonV2, folha 0x80000022 EAX bit 0
    bool avx512f_hw = false; // hardware anuncia AVX512F E XCR0 tem opmask/ZMM — NAO usavel (ver cabecalho)
    bool tsc_invariant = false; // TSC constante/invariante, folha 0x80000007 EDX bit 8
    bool apic = false;      // folha 1 EDX bit 9
    bool x2apic = false;    // folha 1 ECX bit 21
    bool mtrr = false;      // folha 1 EDX bit 12
    bool pat = false;       // folha 1 EDX bit 16
    bool pse36 = false;     // folha 1 EDX bit 17
    bool nx = false;        // folha 0x80000001 EDX bit 20
    bool page1gb = false;   // paginas de 1 GiB, folha 0x80000001 EDX bit 26
    bool htt = false;       // Hyper-Threading / multi-thread, folha 1 EDX bit 28
    // ARM (v1.13, preservados)
    bool neon = false, fp = false, lse = false, crc32 = false, arm_aes = false, arm_pmull = false, arm_sha2 = false;
    bool dotprod = false, sve = false, sve2 = false, mops = false, bf16 = false, i8mm = false;
    bool sme = false, mte = false, bti = false, rndr = false;
    uint8_t arm_arch = 0;  // 8 = ARMv8-A, 9 = ARMv9-A (inferido por SVE2/recursos v9)
    uint8_t arm_minor = 0; // 8.x / 9.x aproximado
    // Identificacao x86_64 (v2.1)
    Vendor vendor = Vendor::UNKNOWN;
    char vendor_str[13] = "";  // "GenuineIntel" / "AuthenticAMD" / outro (12 caracteres + NUL)
    char brand[49] = "";       // brand string, folhas 0x80000002-0x80000004 (48 caracteres + NUL)
    char generation[40] = "";  // nome da geracao (generation_name) ou "desconhecido"
    uint8_t family = 0;        // familia efetiva (com extensao)
    uint8_t model = 0;         // modelo efetivo (com extensao)
    uint8_t stepping = 0;      // stepping, 0..15
    uint32_t max_leaf = 0;     // maior folha basica (folha 0 EAX)
    uint32_t max_ext_leaf = 0; // maior folha estendida (folha 0x80000000 EAX)
    uint16_t cache_line = 0;   // linha de cache (CLFLUSH), em bytes; 0 = nao informada
    uint16_t logical_cpus = 0; // CPUs logicas por pacote (folha 1 EBX bits 16-23); 0 = nao informada
    char summary[256] = "";    // resumo estendido: fabricante + geracao + recursos principais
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

// ------------------------------------------------------------------ geracoes
// Matriz familia/modelo -> geracao. Fontes: CPUID oficial Intel (familia 6,
// modelos por geracao) e AMD (familias 0xF-0x1A). "desconhecido" e a resposta
// honesta fora da tabela; modelos que se repetem em duas geracoes devolvem
// o nome combinado (ex.: 0x8E e Kaby Lake e Coffee Lake; 0xB7 e Alder Lake
// e Raptor Lake). Os nomes referem-se a MICROARQUITETURA, nao a linha de
// produto (o mesmo nucleo serve a Ryzen, EPYC, Core i e Xeon).
//   Intel: Pentium 4 (fam. 15) / Core 2 / Nehalem / Westmere / Sandy Bridge /
//     Ivy Bridge / Haswell / Broadwell / Skylake / Kaby-Coffee Lake /
//     Ice Lake / Tiger Lake / Alder Lake / Raptor Lake / Meteor Lake /
//     Lunar Lake / Arrow Lake / Sapphire-Emerald Rapids / Atom.
//   AMD: Athlon 64 (K8) / Phenom (K10) / Bobcat / Bulldozer / Piledriver /
//     Steamroller / Excavator / Jaguar-Puma / Zen / Zen+ / Zen 2 / Zen 3 /
//     Zen 3+ / Zen 4 / Zen 5.
inline const char* generation_name(Vendor v, uint32_t family, uint32_t model) {
    if (v == Vendor::INTEL) {
        if (family == 15) return "Pentium 4 (NetBurst)";
        if (family != 6) return "desconhecido";
        switch (model) {
            case 0x1C: case 0x26: case 0x27: case 0x35: case 0x36:
            case 0x4A: case 0x4D: case 0x5A: case 0x5D: case 0x86:
            case 0x96: case 0x9C:
                return "Atom";
            case 0x0F: case 0x16: case 0x17: case 0x1D:
                return "Core 2";
            case 0x1A: case 0x1E: case 0x1F: case 0x2E:
                return "Nehalem";
            case 0x25: case 0x2C: case 0x2F:
                return "Westmere";
            case 0x2A: case 0x2D:
                return "Sandy Bridge";
            case 0x3A: case 0x3E:
                return "Ivy Bridge";
            case 0x3C: case 0x3F: case 0x45: case 0x46:
                return "Haswell";
            case 0x3D: case 0x47: case 0x4F: case 0x56:
                return "Broadwell";
            case 0x4E: case 0x5E: case 0x55:
                return "Skylake";
            case 0x8E: case 0x9E:
                // Modelo ambiguo: Kaby Lake, Coffee Lake, Comet Lake e
                // Whiskey/Amber Lake reutilizam 0x8E/0x9E.
                return "Kaby Lake / Coffee Lake";
            case 0x66:
                return "Coffee Lake";
            case 0xA5: case 0xA6:
                return "Comet Lake";
            case 0x7D: case 0x7E: case 0x6A: case 0x6C:
                return "Ice Lake";
            case 0x8C: case 0x8D:
                return "Tiger Lake";
            case 0x8F:
                return "Sapphire Rapids";
            case 0xCF:
                return "Emerald Rapids";
            case 0x97: case 0x9A:
                return "Alder Lake";
            case 0xB7: case 0xBA: case 0xBF:
                // Modelo ambiguo: Alder Lake e Raptor Lake partilham 0xB7/0xBA/0xBF.
                return "Alder Lake / Raptor Lake";
            case 0xAA: case 0xAC:
                return "Meteor Lake";
            case 0xBD:
                return "Lunar Lake";
            case 0xC5:
                return "Arrow Lake";
            default:
                return "desconhecido";
        }
    }
    if (v == Vendor::AMD) {
        switch (family) {
            case 15: return "Athlon 64 / Opteron (K8)";
            case 16: return "Phenom (K10)";
            case 18: return "Llano (K10)";
            case 20: return "Bobcat";
            case 21: // Bulldozer e derivados; o modelo decide, fora disto e desconhecido.
                if (model <= 0x0F) return "Bulldozer";
                if (model >= 0x10 && model <= 0x1F) return "Piledriver";
                if (model >= 0x30 && model <= 0x3F) return "Steamroller";
                if (model >= 0x60 && model <= 0x7F) return "Excavator";
                return "desconhecido";
            case 22: return "Jaguar / Puma";
            case 23: // Zen 1-3 (familia 0x17); modelos conhecidos individualmente.
                switch (model) {
                    case 0x01: case 0x11: return "Zen";
                    case 0x18: return "Zen+";
                    case 0x31: case 0x60: case 0x68: case 0x71: return "Zen 2";
                    case 0x21: case 0x50: return "Zen 3";
                    default: return "desconhecido";
                }
            case 25: // Zen 3 / Zen 4 (familia 0x19).
                // CORREÇÃO v2.1 (módulo cache-cpu): faltavam duas faixas
                // Zen 3 — 0x20-0x2F (Vermeer: 5950X/5900X, modelo 0x21) e
                // 0x50-0x5F (Cezanne/Barceló, modelo 0x50) — que caíam
                // em "desconhecido". 0x30-0x3F continua desconhecido
                // (sem produto conhecido nesta faixa).
                if (model <= 0x0F) return "Zen 3";             // Milan
                if (model >= 0x10 && model <= 0x1F) return "Zen 4";  // Genoa
                if (model >= 0x20 && model <= 0x2F) return "Zen 3";  // Vermeer
                if (model >= 0x40 && model <= 0x4F) return "Zen 3+"; // Rembrandt
                if (model >= 0x50 && model <= 0x5F) return "Zen 3";  // Cezanne/Barceló
                if (model >= 0x60 && model <= 0x7F) return "Zen 4";  // Raphael/Phoenix
                return "desconhecido";
            case 26: // Zen 5 (familia 0x1A): Granite Ridge / Turin / Strix Point.
                if (model <= 0x2F) return "Zen 5";
                return "desconhecido";
            default:
                return "desconhecido";
        }
    }
    return "desconhecido";
}

inline const char* generation_name(const Features& f) {
    return generation_name(f.vendor, f.family, f.model);
}

inline const char* vendor_name(Vendor v) {
    switch (v) {
        case Vendor::INTEL: return "Intel";
        case Vendor::AMD: return "AMD";
        case Vendor::OTHER: return "outro fabricante";
        default: return "desconhecido";
    }
}

// ------------------------------------------------------------------ decodificadores puros (x86_64)
// Cada folha do CPUID tem um decodificador que só lê registradores e
// preenche Features — sem asm, sem CR4/XCR0, sem estado global. detect()
// (abaixo) lê o CPUID real e chama estes mesmos decodificadores; os
// testes chamam decode_fake() com uma tabela sintética. A regra de
// família/modelo é a do manual Intel/AMD: família efetiva = base + ext
// quando a base é 0xF; modelo efetivo = (ext << 4) | base quando a
// família BASE é 6 ou 0xF.
inline void decode_vendor_regs(uint32_t b, uint32_t c, uint32_t d, Features& f) {
    f.vendor_str[0] = static_cast<char>(b & 0xFF);
    f.vendor_str[1] = static_cast<char>((b >> 8) & 0xFF);
    f.vendor_str[2] = static_cast<char>((b >> 16) & 0xFF);
    f.vendor_str[3] = static_cast<char>((b >> 24) & 0xFF);
    f.vendor_str[4] = static_cast<char>(d & 0xFF);
    f.vendor_str[5] = static_cast<char>((d >> 8) & 0xFF);
    f.vendor_str[6] = static_cast<char>((d >> 16) & 0xFF);
    f.vendor_str[7] = static_cast<char>((d >> 24) & 0xFF);
    f.vendor_str[8] = static_cast<char>(c & 0xFF);
    f.vendor_str[9] = static_cast<char>((c >> 8) & 0xFF);
    f.vendor_str[10] = static_cast<char>((c >> 16) & 0xFF);
    f.vendor_str[11] = static_cast<char>((c >> 24) & 0xFF);
    f.vendor_str[12] = 0;
    if (kstd::streq(f.vendor_str, "GenuineIntel")) f.vendor = Vendor::INTEL;
    else if (kstd::streq(f.vendor_str, "AuthenticAMD")) f.vendor = Vendor::AMD;
    else if (f.vendor_str[0]) f.vendor = Vendor::OTHER;
    else f.vendor = Vendor::UNKNOWN;
}

// Brand string: 12 registradores das folhas 0x80000002..0x80000004, na ordem.
inline void decode_brand_regs(const uint32_t regs[12], Features& f) {
    char* p = f.brand;
    for (int i = 0; i < 12; ++i) {
        const uint32_t r = regs[i];
        for (int k = 0; k < 4; ++k) *p++ = static_cast<char>((r >> (k * 8)) & 0xFF);
    }
    *p = 0;
    size_t n = kstd::strlen(f.brand);
    while (n > 0 && f.brand[n - 1] == ' ') f.brand[--n] = 0;
}

struct Leaf1Info {
    bool has_xsave = false, has_avx_hw = false, osxsave = false;
};

inline void decode_leaf1_regs(uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                              Features& f, Leaf1Info& info) {
    const uint32_t base_family = (a >> 8) & 0xF;
    const uint32_t base_model = (a >> 4) & 0xF;
    const uint32_t ext_family = (a >> 20) & 0xFF;
    const uint32_t ext_model = (a >> 16) & 0xF;
    f.stepping = static_cast<uint8_t>(a & 0xF);
    {   // [FUSAO-M1] Saturacao A-09 preservada da auditoria v2.1:
        // familia efetiva = 15 + ext (ate 270) nao cabe em uint8_t.
        const uint32_t fam = base_family == 0xF ? base_family + ext_family : base_family;
        f.family = static_cast<uint8_t>(fam > 255 ? 255 : fam);
    }
    // CORREÇÃO v2.1 (módulo cache-cpu): o modelo estendido aplica-se
    // quando a família BASE é 6 ou 0xF — não a efetiva. A versão anterior
    // testava a família efetiva, o que quebrava todos os AMD Zen
    // (família efetiva 23/25/26, base 0xF): um Zen 3 (modelo 0x21)
    // era lido como modelo 0x01. Com a regra correta, 5950X = 0x21 e
    // EPYC 9D25 (família 26) = 0x11 = 17, como o `lscpu` informa.
    f.model = static_cast<uint8_t>((base_family == 6 || base_family == 0xF)
                                       ? ((ext_model << 4) | base_model)
                                       : base_model);
    f.cache_line = static_cast<uint16_t>(((b >> 8) & 0xFF) * 8);
    f.htt = d & (1u << 28);
    {
        // Intel SDM Vol. 2A: EBX[23:16] so e valido quando EDX[28] (HTT) esta ativo.
        const uint16_t raw_lcpus = static_cast<uint16_t>((b >> 16) & 0xFF);
        f.logical_cpus = f.htt ? (raw_lcpus ? raw_lcpus : static_cast<uint16_t>(1)) : static_cast<uint16_t>(1);
    }
    f.apic = d & (1u << 9);
    f.mtrr = d & (1u << 12);
    f.pat = d & (1u << 16);
    f.pse36 = d & (1u << 17);
    f.sse2 = d & (1u << 26);
    f.sse3 = c & 1u; f.pclmul = c & (1u << 1); f.ssse3 = c & (1u << 9); f.sse41 = c & (1u << 19); f.sse42 = c & (1u << 20);
    f.popcnt = c & (1u << 23); f.aes = c & (1u << 25); f.rdrand = c & (1u << 30);
    f.fma = c & (1u << 12);
    f.movbe = c & (1u << 22);
    f.x2apic = c & (1u << 21);
    info.has_xsave = c & (1u << 26);
    info.has_avx_hw = c & (1u << 28);
    info.osxsave = c & (1u << 27);
}

// Folha 7 subfolha 0. `avx_active` = AVX realmente utilizável (XCR0 com
// x87+SSE+AVX) e `xcr0_lo` = XCR0 lido. AVX512F continua SEMPRE
// desativado como usável (o kernel não salva o estado ZMM); avx512f_hw
// só diz que o hardware o anuncia e o XCR0 tem opmask/ZMM (bits 5, 6, 7).
inline void decode_leaf7_regs(uint32_t /*a*/, uint32_t b, uint32_t /*c*/, uint32_t d,
                              Features& f, bool avx_active, uint32_t xcr0_lo, bool osxsave) {
    f.avx2 = avx_active && (b & (1u << 5));
    f.bmi1 = b & (1u << 3);
    f.bmi2 = b & (1u << 8);
    f.erms = b & (1u << 9);
    f.rdseed = b & (1u << 18);
    const bool avx512_hw_bit = b & (1u << 16);
    const bool xcr0_has_zmm = osxsave && ((xcr0_lo & 0xE6u) == 0xE6u);
    f.avx512f_hw = avx512_hw_bit && xcr0_has_zmm;
    f.avx512f = false;  // não usado (estado ZMM não é habilitado)
    f.sha = b & (1u << 29);
    f.fsrm = d & (1u << 4);
    f.smep = b & (1u << 7);
    f.adx = b & (1u << 19);
    f.smap = b & (1u << 20);
}

inline void decode_leaf_d1_regs(uint32_t a, Features& f) { f.xsaveopt = a & 1u; }

inline void decode_ext1_regs(uint32_t /*a*/, uint32_t /*b*/, uint32_t c, uint32_t d, Features& f) {
    f.lzcnt = c & (1u << 5);
    f.sse4a = c & (1u << 6);
    f.prefetchw = c & (1u << 8);
    f.xop = c & (1u << 11);
    f.fma4 = c & (1u << 16);
    f.tbm = c & (1u << 21);
    f.topoext = c & (1u << 22);
    f.nx = d & (1u << 20);
    f.page1gb = d & (1u << 26);
}

inline void decode_ext7_regs(uint32_t d, Features& f) { f.tsc_invariant = d & (1u << 8); }
inline void decode_ext22_regs(uint32_t a, Features& f) { f.perfmon = a & 1u; }

// Resumo estendido em pt-BR (fabricante + geração + recursos principais).
inline void build_summary_x86(Features& f) {
    char* s = f.summary;
    s[0] = 0;
    kstd::strcat_safe(s, f.vendor_str[0] ? f.vendor_str : "desconhecido", sizeof(f.summary));
    kstd::strcat_safe(s, " ", sizeof(f.summary));
    kstd::strcat_safe(s, f.generation, sizeof(f.summary));
    kstd::strcat_safe(s, " |", sizeof(f.summary));
    add(s, sizeof(f.summary), f.sse2, "SSE2");
    add(s, sizeof(f.summary), f.sse42, "SSE4.2");
    add(s, sizeof(f.summary), f.popcnt, "POPCNT");
    add(s, sizeof(f.summary), f.aes, "AES-NI");
    add(s, sizeof(f.summary), f.pclmul, "PCLMULQDQ");
    add(s, sizeof(f.summary), f.fma, "FMA");
    add(s, sizeof(f.summary), f.avx, "AVX");
    add(s, sizeof(f.summary), f.avx2, "AVX2");
    add(s, sizeof(f.summary), f.bmi1, "BMI1");
    add(s, sizeof(f.summary), f.bmi2, "BMI2");
    add(s, sizeof(f.summary), f.lzcnt, "LZCNT");
    add(s, sizeof(f.summary), f.sha, "SHA");
    add(s, sizeof(f.summary), f.erms, "ERMS");
    add(s, sizeof(f.summary), f.fsrm, "FSRM");
    add(s, sizeof(f.summary), f.rdrand, "RDRAND");
    add(s, sizeof(f.summary), f.rdseed, "RDSEED");
    if (f.avx512f_hw) kstd::strcat_safe(s, " AVX512F-HW(detectado, desativado)", sizeof(f.summary));
}

// Uma folha sintética de CPUID para os testes (host_sim).
struct FakeLeaf {
    uint32_t leaf = 0, sub = 0;
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
};
inline bool find_fake_leaf(const FakeLeaf* table, size_t n, uint32_t leaf, uint32_t sub,
                           uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    for (size_t i = 0; i < n; ++i) {
        if (table[i].leaf == leaf && table[i].sub == sub) {
            a = table[i].eax; b = table[i].ebx; c = table[i].ecx; d = table[i].edx;
            return true;
        }
    }
    a = b = c = d = 0;
    return false;
}

// Preenche Features a partir de uma tabela sintética de CPUID.
// `fake_xcr0` é o XCR0 simulado (0x7 = x87+SSE+AVX; 0xE6 = +opmask/ZMM).
// Não toca em CR4/XCR0 reais: é puro e roda em qualquer host. Devolve
// false quando a tabela não tem sequer a folha 0 (nada a decodificar).
inline bool decode_fake(const FakeLeaf* table, size_t n, Features& f, uint64_t fake_xcr0 = 0x7) {
    if (!table || n == 0) return false;
    f = Features{};
    uint32_t a = 0, b = 0, c = 0, d = 0;
    if (!find_fake_leaf(table, n, 0, 0, a, b, c, d)) return false;
    f.max_leaf = a;
    decode_vendor_regs(b, c, d, f);
    if (find_fake_leaf(table, n, 0x80000000, 0, a, b, c, d)) f.max_ext_leaf = a;
    if (f.max_ext_leaf >= 0x80000004) {
        uint32_t regs[12]{};
        int k = 0;
        for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
            if (find_fake_leaf(table, n, leaf, 0, a, b, c, d)) {
                regs[k++] = a; regs[k++] = b; regs[k++] = c; regs[k++] = d;
            }
        }
        decode_brand_regs(regs, f);
    }
    Leaf1Info info{};
    if (find_fake_leaf(table, n, 1, 0, a, b, c, d)) decode_leaf1_regs(a, b, c, d, f, info);
    f.avx = info.has_avx_hw && info.osxsave && ((fake_xcr0 & 6u) == 6u);
    if (f.max_leaf >= 7 && find_fake_leaf(table, n, 7, 0, a, b, c, d))
        decode_leaf7_regs(a, b, c, d, f, f.avx, static_cast<uint32_t>(fake_xcr0), info.osxsave);
    if (f.max_leaf >= 0xD && find_fake_leaf(table, n, 0xD, 1, a, b, c, d))
        decode_leaf_d1_regs(a, f);
    if (f.max_ext_leaf >= 0x80000001 && find_fake_leaf(table, n, 0x80000001, 0, a, b, c, d))
        decode_ext1_regs(a, b, c, d, f);
    if (f.max_ext_leaf >= 0x80000007 && find_fake_leaf(table, n, 0x80000007, 0, a, b, c, d))
        decode_ext7_regs(d, f);
    if (f.max_ext_leaf >= 0x80000022 && find_fake_leaf(table, n, 0x80000022, 0, a, b, c, d))
        decode_ext22_regs(a, f);
    kstd::strcpy_safe(f.generation, generation_name(f), sizeof(f.generation));
    build_summary_x86(f);
    return true;
}

// Atalhos usados pelo resto do kernel (ex.: arch/power.hpp ramifica o
// sensor térmico por fabricante; antes só existia o teste GenuineIntel).
inline bool is_intel(const Features& f) { return f.vendor == Vendor::INTEL; }
inline bool is_amd(const Features& f) { return f.vendor == Vendor::AMD; }
inline bool is_intel() { return is_intel(features()); }
inline bool is_amd() { return is_amd(features()); }

#if defined(__x86_64__)
inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
}

// enable_avx: liga CR4.OSXSAVE e XCR0 (x87|SSE|AVX) — so em ring 0 (bare metal).
// Camada fina sobre os decodificadores puros: só a parte que exige ring 0
// (CR4.OSXSAVE, XCR0) fica aqui; todo o resto é decode_*() / decode_fake().
inline void detect(bool enable_avx) {
    Features& f = features();
    uint32_t a, b, c, d, maxl;
    // Folha 0: maior folha basica + fabricante.
    cpuid(0, 0, maxl, b, c, d);
    f.max_leaf = maxl;
    decode_vendor_regs(b, c, d, f);

    // Maior folha estendida e brand string (folhas 0x80000002-0x80000004).
    cpuid(0x80000000, 0, a, b, c, d);
    f.max_ext_leaf = a;
    f.brand[0] = 0;
    if (f.max_ext_leaf >= 0x80000004) {
        uint32_t regs[12]{};
        int k = 0;
        for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; ++leaf) {
            cpuid(leaf, 0, a, b, c, d);
            regs[k++] = a; regs[k++] = b; regs[k++] = c; regs[k++] = d;
        }
        decode_brand_regs(regs, f);
    }

    // Folha 1: familia/modelo/stepping, recursos basicos, APIC, HTT, cache.
    Leaf1Info info{};
    if (maxl >= 1) {
        cpuid(1, 0, a, b, c, d);
        decode_leaf1_regs(a, b, c, d, f, info);
    }
    bool osxsave = info.osxsave;
    if (info.has_xsave && info.has_avx_hw && !osxsave && enable_avx) {
        uint64_t cr4;
        asm volatile("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1ULL << 18);
        asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
        osxsave = true;
    }
    uint32_t xcr0_lo = 0, xcr0_hi = 0;
    if (osxsave && info.has_avx_hw) {
        uint32_t lo, hi;
        asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        if ((lo & 6) != 6 && enable_avx) {
            lo |= 7;
            asm volatile("xsetbv" :: "a"(lo), "d"(hi), "c"(0) : "memory");
            asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        }
        f.avx = (lo & 6) == 6;
        xcr0_lo = lo; xcr0_hi = hi;
    }
    (void)xcr0_hi;
    if (maxl >= 7) {
        cpuid(7, 0, a, b, c, d);
        decode_leaf7_regs(a, b, c, d, f, f.avx, xcr0_lo, osxsave);
    }
    if (maxl >= 0xD) {
        cpuid(0xD, 1, a, b, c, d);
        decode_leaf_d1_regs(a, f);
    }
    // Folhas estendidas AMD/Intel: LZCNT, SSE4a, XOP, FMA4, TBM, topoext,
    // PREFETCHW, NX, paginas de 1 GiB, TSC invariante.
    if (f.max_ext_leaf >= 0x80000001) {
        cpuid(0x80000001, 0, a, b, c, d);
        decode_ext1_regs(a, b, c, d, f);
    }
    if (f.max_ext_leaf >= 0x80000007) {
        cpuid(0x80000007, 0, a, b, c, d);
        decode_ext7_regs(d, f);
    }
    if (f.max_ext_leaf >= 0x80000022) {
        cpuid(0x80000022, 0, a, b, c, d);
        decode_ext22_regs(a, f);
    }

    kstd::strcpy_safe(f.generation, generation_name(f), sizeof(f.generation));
    build_summary_x86(f);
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
