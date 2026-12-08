#pragma once
// GiraOS Elite — frente Cache L1/L2/L3: CR0 e PAT do x86_64 (funcoes puras).
//
// Este header NAO toca em registrador nenhum: so calcula os valores que
// arch/x86_64/kernel_x86.cpp escreve no boot. Por ser puro, e testavel no
// host (tests/cache_tests.hpp) sem MSR/CR0 real.
//
// CR0 (Intel SDM vol. 3, 2.5): CD = bit 30 (cache disable), NW = bit 29
// (not write-through), TS = bit 3 (task switched), EM = bit 2 (emulation).
// Com CD=1 ou NW=1 o processador roda sem cache — o GiraOS limpa os
// quatro bits no BSP e nos APs (GAP-05/GAP-06). A mascara e a mesma que o
// trampolim dos APs ja usava (kernel_x86.cpp: ~0x6000000CULL).
//
// PAT (IA32_PAT, MSR 0x277; Intel SDM vol. 3, 11.12.4): 8 entradas de 3
// bits nos bytes do MSR. Tipos: 0 = UC, 1 = WC, 4 = WT, 5 = WP, 6 = WB,
// 7 = UC-. O PAT do firmware costuma ser 0x0007040600070406 (PA7 = UC).
// O PAT do GiraOS muda SO a PA7 para WC (1), para o framebuffer GOP
// poder usar write-combining; as demais entradas sao PRESERVADAS do
// firmware (gira_pat_from_firmware), nunca reescritas de uma constante.
// O indice PAT de uma PTE e formado por
// PAT(bit 7 em paginas de 4 KiB / bit 12 em paginas grandes) : PCD : PWT:
//   indice 7 (WC) = PAT=1, PCD=1, PWT=1  -> bits 0x80|0x10|0x08 = 0x98;
//   indice 2 (UC-) = PAT=0, PCD=1, PWT=0 -> bit 0x10.
// O tipo efetivo e o mais restritivo entre PAT e MTRR (SDM 11.5.2.2):
// WC via PAT num range com MTRR UC vira UC — nunca pior que o firmware.
// UC- DEFERE ao MTRR: com MTRR WB sobre o range, o efetivo e WB mesmo
// com a PTE em UC-; por isso o remapeamento de MMIO exige PA2 == UC- NO
// PAT DO FIRMWARE (pat_ucm_ok) E cobertura UC no MTRR (ver abaixo).
// Se a validacao falhar (PAT do firmware fora do padrao, ou CPU sem PAT),
// o boot MANTEM o PAT do firmware e o framebuffer fica em WB: fallback
// seguro, nunca um PAT inventado.
#include "../../include/types.hpp"

namespace x86_cache {

// ---- CR0 ----
constexpr uint64_t CR0_CD = 1ULL << 30;
constexpr uint64_t CR0_NW = 1ULL << 29;
constexpr uint64_t CR0_TS = 1ULL << 3;
constexpr uint64_t CR0_EM = 1ULL << 2;
constexpr uint64_t CR0_CACHE_MASK = CR0_CD | CR0_NW | CR0_TS | CR0_EM;  // 0x6000000C

// CR0 com caches habilitados: limpa CD/NW/TS/EM, preserva todo o resto
// (PE, MP, WP, PG etc. — em particular WP, que load_page_tables liga).
inline uint64_t cache_enable_cr0(uint64_t cr0) { return cr0 & ~CR0_CACHE_MASK; }

// true quando CD=NW=TS=EM=0, isto e, quando o cache esta habilitado.
inline bool cr0_cache_ok(uint64_t cr0) { return (cr0 & CR0_CACHE_MASK) == 0; }

// ---- PAT ----
constexpr uint8_t PAT_UC = 0, PAT_WC = 1, PAT_WT = 4, PAT_WP = 5, PAT_WB = 6, PAT_UCM = 7;
// PAT do firmware padrao (OVMF/EDK2, KVM, firmware do Dell 5558):
// PA0 WB, PA1 WT, PA2 UC-, PA3 UC, PA4 WB, PA5 WT, PA6 UC-, PA7 UC.
constexpr uint64_t kFirmwarePatStandard = 0x0007040600070406ULL;
// PAT do GiraOS com firmware padrao: igual ao padrao, so com PA7 = WC.
constexpr uint64_t kGiraPat = 0x0107040600070406ULL;

// Tipo de memoria da entrada `idx` (0..7) de um valor de PAT.
inline uint8_t pat_memtype(uint64_t pat, unsigned idx) {
    if (idx > 7) return PAT_UC;
    return static_cast<uint8_t>((pat >> (idx * 8)) & 0x7u);
}

// [S-01/H-03] true so quando o PAT do firmware e EXATAMENTE o padrao
// esperado (as 8 entradas). A versao anterior so verificava PA0 == WB e
// o kGiraPat reescrevia as 8 entradas: um firmware com PA1..PA6
// diferentes teria essas entradas mudadas em silencio.
inline bool pat_firmware_is_standard(uint64_t fw_pat) {
    return fw_pat == kFirmwarePatStandard;
}

// [S-01] PAT do GiraOS derivado DO FIRMWARE: preserva PA0..PA6 byte a
// byte e muda SO a PA7 para WC. Com firmware padrao o resultado e
// kGiraPat; com firmware nao-padrao so a PA7 muda e o resto continua
// sendo o que o firmware programou.
inline uint64_t gira_pat_from_firmware(uint64_t fw_pat) {
    return (fw_pat & 0x00FFFFFFFFFFFFFFULL) | (static_cast<uint64_t>(PAT_WC) << 56);
}

// [S-01] true quando a PA2 do PAT dado e UC-: e a condicao para o
// remapeamento de MMIO para UC- (indice PAT 2) significar alguma coisa.
// Independe do WC do framebuffer: o MMIO usa este teste, nao g_pat_wc_ok.
inline bool pat_ucm_ok(uint64_t pat) {
    return pat_memtype(pat, 2) == PAT_UCM;
}

// Bits de PTE (pagina de 4 KiB) para os tipos que o GiraOS programa:
// framebuffer em WC (indice PAT 7) e MMIO em UC- (indice PAT 2).
// (Em paginas grandes o bit PAT e o 12, nao o 7: o FB/MMIO sao sempre
// remapeados em paginas de 4 KiB por set_pages(), ver kernel_x86.cpp.)
constexpr uint64_t PTE_WC_4K = 0x80ULL | 0x10ULL | 0x08ULL;  // PAT|PCD|PWT = 0x98
constexpr uint64_t PTE_UCM_4K = 0x10ULL;                     // PCD = 0x10

// ---- MTRR (SDM vol. 3, 11.11) ----
// Leitura dos MTRRs variaveis no boot (kernel_x86.cpp): IA32_MTRR_CAP
// (0xFE, VCNT nos bits 0..7), IA32_MTRR_DEF_TYPE (0x2FF, tipo padrao
// nos bits 0..7) e pares base/mascara (0x200 + 2i / 0x201 + 2i).
// Os MTRRs fixos cobrem so < 1 MiB e nao entram aqui: os ranges
// verificados (BARs >= 1 MiB, framebuffer) so dependem dos variaveis.
//
// Porque isto existe (S-06/H-02): PAT UC- DEFERE ao MTRR. Um BAR
// remapeado para UC- so e efetivamente nao-cacheavel quando o MTRR do
// range tambem nao e WB. mtrr_range_uc_covered() e o teste
// CONSERVADOR: exige um MTRR variavel UC cobrindo o range INTEIRO e
// nenhum outro MTRR variavel sobreposto a qualquer parte dele
// (sobreposicao de tipos diferentes nao e modelada alem disso — o
// resultado "coberto" vale para firmwares sem sobreposicao, que e o
// caso tipico; "nao coberto" significa "sem prova de UC", nao
// necessariamente WB). O boot REGISTRA os ranges sem cobertura em vez
// de assumir.
constexpr uint8_t MTRR_UC = 0, MTRR_WC = 1, MTRR_WT = 4, MTRR_WP = 5, MTRR_WB = 6;
constexpr int kMtrrVarMax = 16;  // teto lido no boot (VCNT tipico: 8..10)

struct MtrrVar {
    uint64_t base_msr = 0;  // IA32_MTRR_PHYSBASEn
    uint64_t mask_msr = 0;  // IA32_MTRR_PHYSMASKn
};

inline bool mtrr_var_valid(const MtrrVar& v) { return (v.mask_msr & (1ULL << 11)) != 0; }
inline uint8_t mtrr_var_type(const MtrrVar& v) { return static_cast<uint8_t>(v.base_msr & 0xFFu); }
inline uint64_t mtrr_var_base(const MtrrVar& v) { return v.base_msr & 0x000FFFFFFFFFF000ULL; }
inline uint64_t mtrr_var_size(const MtrrVar& v) {
    const uint64_t m = v.mask_msr & 0x000FFFFFFFFFF000ULL;
    return (~m & 0x000FFFFFFFFFF000ULL) + 0x1000ULL;
}
inline bool mtrr_var_covers(const MtrrVar& v, uint64_t lo, uint64_t hi) {
    if (!mtrr_var_valid(v)) return false;
    const uint64_t b = mtrr_var_base(v);
    const uint64_t s = mtrr_var_size(v);
    return lo >= b && hi <= b + s;
}
inline bool mtrr_var_overlaps(const MtrrVar& v, uint64_t lo, uint64_t hi) {
    if (!mtrr_var_valid(v)) return false;
    const uint64_t b = mtrr_var_base(v);
    const uint64_t s = mtrr_var_size(v);
    return lo < b + s && b < hi;
}

// true quando o range [lo, hi) tem tipo efetivo UC com PAT UC-:
// tipo padrao UC, ou um MTRR variavel UC cobrindo o range inteiro sem
// nenhum outro MTRR variavel sobreposto. def_type = tipo padrao
// (bits 0..7 de IA32_MTRR_DEF_TYPE); fora de [0..7] trata como WB.
inline bool mtrr_range_uc_covered(uint64_t lo, uint64_t hi, const MtrrVar* vars, int n, uint8_t def_type) {
    if (lo >= hi) return false;
    if (def_type == MTRR_UC) return true;
    if (!vars || n <= 0) return false;
    bool uc_full = false;
    for (int i = 0; i < n; ++i) {
        if (mtrr_var_type(vars[i]) != MTRR_UC && mtrr_var_overlaps(vars[i], lo, hi)) return false;
        if (mtrr_var_type(vars[i]) == MTRR_UC && mtrr_var_covers(vars[i], lo, hi)) uc_full = true;
    }
    return uc_full;
}

}  // namespace x86_cache
