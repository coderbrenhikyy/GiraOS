#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — topologia de caches L1/L2/L3 (arch/cache.hpp).
//
// FUSAO-M1: conteudo do modulo cache_topo.hpp dobrado em
// arch/cache.hpp (a v2.1 ja integrava o mesmo conteudo como cache.hpp;
// manter os dois arquivos duplicaria todo o namespace cache::).
// arch/cache.hpp alimentando soc::tune()). Consolida o trabalho de
// work/impl-cache/arch/cache.hpp (decodificação CPUID folha 4 /
// 0x8000001D / folha 2, alinhamento, prefetch, relatório) — fórmulas e
// testes desse módulo foram preservados e revalidados aqui — e acrescenta
// o que faltava nele:
//   * ARM64 real: decodificação pura de CTR_EL0 / CLIDR_EL1 / CCSIDR_EL1
//     (parse_ctr / parse_clidr / parse_ccsidr) e leitura no boot quando
//     GIRAOS_CACHE_ARM64_EL1 está definido (bare metal, EL1). Sem essa
//     flag, no host/simulador, só CTR_EL0 é lido (seguro em EL0) e a
//     topologia completa fica marcada como indisponível — nunca inventada.
//   * CPUID falso injetável: set_fake_cpuid() permite que o host_sim
//     teste detect() com valores sintéticos de Intel/AMD, sem CPU real.
//   * Agrupamento por L3: share_group_id() / same_l3_group() a partir do
//     APIC ID e de shared_logical (fórmula do AMD APM, apêndice E.4.15).
//
// Detecção da hierarquia de caches do processador e utilitários conscientes
// de cache para o resto do kernel. Freestanding: só "../include/types.hpp"
// e os helpers kstd; nada da biblioteca padrão.
//
// Fontes, por arquitetura (nesta ordem de preferência em x86_64):
//   1. AMD: CPUID folha 0x8000001D (cache properties), sub-folhas 0..n.
//      EAX[4:0] tipo (0 = fim, 1 = dados, 2 = instrução, 3 = unificado),
//      EAX[9:5] nível, EAX[8] auto-inicializável, EAX[9] totalmente
//      associativo, EAX[25:14] NumSharingCache (processadores lógicos que
//      compartilham o nível, menos 1; EAX[31:26] é reservado na AMD — NÃO
//      há "núcleos que compartilham" nesta folha, ver shared_cores).
//   2. Intel: CPUID folha 4 (deterministic cache parameters), sub-folhas.
//      Mesmo leiaute de EBX/ECX/EDX; EAX[25:14] = threads que compartilham
//      menos 1 e EAX[31:26] = núcleos que compartilham menos 1.
//   3. Fallback: CPUID folha 2 (descritores de cache, tabela Intel). Só
//      usado quando nenhuma folha determinística devolveu nível algum.
//      Descritores desconhecidos são ignorados, nunca inventados.
//   EBX/ECX (folhas 4 e 0x8000001D, iguais nas duas):
//      linha = (EBX[11:0] + 1) bytes; partições = (EBX[21:12] + 1);
//      vias  = (EBX[31:22] + 1); conjuntos = ECX + 1;
//      tamanho = vias * partições * linha * conjuntos.
//   EDX: bit 0 = WBINVD/INVD não garantidos nos níveis abaixo;
//      bit 1 = cache inclusiva dos níveis abaixo; bit 2 = indexação complexa.
//      (O bit 0 NÃO é "inclusiva": no AMD Zen a L3 — vítima, não inclusiva —
//      devolve EDX = 1 e a L2 devolve EDX = 2.)
//
// ARM64: não há CPUID. detect() NÃO inventa valores: marca a topologia
// como indisponível e anota que a leitura deve ser feita via CTR_EL0
// (tamanho da linha) e CLIDR_EL1/CCSIDR_EL1 (níveis), quando houver
// suporte no boot. RISC-V e outras arquiteturas: idem, sem valores.
//
// Política de afinidade (para o escalonador e par::rows — DOCUMENTADA,
// não imposta aqui, porque a topologia exata de CCX/socket NÃO é
// detectada por estas folhas):
//   - L1d/L1i e, em geral, L2 são privados do núcleo (compartilhados só
//     pelas threads SMT do mesmo núcleo): prefira manter uma thread e os
//     dados que ela toca no mesmo núcleo; migrar para outro núcleo perde
//     L1/L2. Dois núcleos distintos nunca compartilham L1.
//   - L3 é compartilhada por vários núcleos (shared_logical diz quantos
//     processadores lógicos a compartilham). Threads que trocam dados
//     devem ficar dentro do mesmo grupo L3 quando houver escolha.
//   - NÃO se afirma aqui que a L3 corresponde a um CCX, socket ou die:
//     no AMD Zen cada CCX tem sua L3, mas o CPUID 0x8000001D não diz
//     onde começa/termina um CCX. Para agrupar núcleos por L3 é preciso
//     combinar com o APIC ID: ShareId = LocalApicId >> log2(shared_logical
//     arredondado para a potência de 2 seguinte); núcleos com o mesmo
//     ShareId compartilham o nível (AMD APM, vol. 3, apêndice E.4.15).
//     Sem APIC ID não há agrupamento — só a contagem.
//   - Linha de cache: o tamanho detectado (em geral 64 B) é o que vale
//     para alinhar estruturas; CACHE_LINE_DEFAULT = 64 é só o valor de
//     segurança quando nada foi detectado.

#include "../include/types.hpp"

namespace cache {

// ------------------------------------------------------------------ tipos
enum class Type : uint8_t { NONE = 0, DATA = 1, INSTRUCTION = 2, UNIFIED = 3 };
enum class Source : uint8_t {
    NONE = 0,           // nada detectado
    LEAF4 = 1,          // Intel, folha 4
    AMD_8000001D = 2,   // AMD, folha 0x8000001D
    LEAF2 = 3,          // fallback, folha 2
    ARM64_SEM_CPUID = 4,  // ARM64: sem CPUID — usar CTR_EL0/CLIDR_EL1
    OUTRA_ARQ = 5,      // outra arquitetura sem fonte conhecida
    ARM64_CCSIDR = 6,   // ARM64: CLIDR_EL1 + CCSIDR_EL1 (só com EL1)
    ARM64_CTR = 7       // ARM64: só CTR_EL0 lido (linha mínima); topologia incompleta
};

constexpr uint32_t MAX_LEVELS = 4;          // L1d, L1i, L2, L3
constexpr uint32_t CACHE_LINE_DEFAULT = 64;  // segurança quando nada foi detectado
// [S-09] Maior linha suportada: 256 B (ex.: A64FX). A versao anterior
// descartava linhas de 256 B e caia para 64 B, e todo o resto do kernel
// passava a usar o valor errado. 256 B continua sendo o teto: linhas
// maiores que isso sao rejeitadas como dado corrompido.
constexpr uint32_t CACHE_LINE_MAX = 256;     // maior linha suportada (A64FX: 256 B)

struct CacheLevel {
    Type     type = Type::NONE;
    uint8_t  level = 0;              // 1, 2 ou 3
    bool     valid = false;
    uint32_t size_bytes = 0;         // tamanho total do nível
    uint32_t ways = 0;               // associatividade
    uint32_t line_size = 0;          // bytes por linha
    uint32_t sets = 0;               // conjuntos
    uint32_t partitions = 0;         // partições (em geral 1)
    uint32_t shared_logical = 0;     // processadores lógicos que compartilham o nível
    uint32_t shared_cores = 0;       // núcleos que compartilham (só Intel folha 4; 0 = desconhecido)
    bool     inclusive = false;      // EDX bit 1: inclusiva dos níveis abaixo
    bool     fully_associative = false;  // EAX bit 9
    bool     self_initializing = false;  // EAX bit 8
};

struct CacheTopology {
    CacheLevel levels[MAX_LEVELS]{};
    uint32_t   count = 0;
    Source     source = Source::NONE;
    bool       detected = false;     // true quando ao menos um nível foi preenchido
    uint32_t   line_hint = 0;        // linha mínima (ARM64 CTR_EL0) quando não há níveis; 0 = sem pista
    char       vendor[13]{};         // "GenuineIntel" / "AuthenticAMD" / ""
    char       note[96]{};           // motivo da indisponibilidade, quando houver
};

inline CacheTopology& topology() {
    static CacheTopology t{};
    return t;
}

// ------------------------------------------------------------------ utilitários
inline bool is_power_of_two(uint32_t v) { return v != 0 && (v & (v - 1)) == 0; }

inline const char* type_name(Type t) {
    switch (t) {
        case Type::DATA: return "dados";
        case Type::INSTRUCTION: return "instrucao";
        case Type::UNIFIED: return "unificado";
        default: return "desconhecido";
    }
}
inline const char* source_name(Source s) {
    switch (s) {
        case Source::LEAF4: return "folha 4 (Intel)";
        case Source::AMD_8000001D: return "folha 0x8000001D (AMD)";
        case Source::LEAF2: return "folha 2 (descritores)";
        case Source::ARM64_SEM_CPUID: return "ARM64 sem CPUID";
        case Source::ARM64_CCSIDR: return "ARM64 CLIDR/CCSIDR (EL1)";
        case Source::ARM64_CTR: return "ARM64 CTR_EL0 (linha minima)";
        case Source::OUTRA_ARQ: return "arquitetura sem fonte de cache";
        default: return "nenhuma fonte";
    }
}

// ------------------------------------------------------------------ decodificação pura
// Decodifica UMA sub-folha determinística (folha 4 ou 0x8000001D: mesmo
// leiaute de registradores). Retorna false quando o tipo é 0 (fim da
// lista) ou os valores são inválidos. Função pura: testável no host com
// valores sintéticos, sem CPUID.
inline bool parse_leaf4(uint32_t a, uint32_t b, uint32_t c, uint32_t d, CacheLevel& out) {
    out = CacheLevel{};
    const uint32_t type = a & 0x1F;
    if (type == 0 || type > 3) return false;
    const uint32_t level = (a >> 5) & 0x7;
    if (level < 1 || level > 3) return false;
    const uint64_t line = (b & 0xFFFu) + 1;
    const uint64_t partitions = ((b >> 12) & 0x3FFu) + 1;
    const uint64_t ways = ((b >> 22) & 0x3FFu) + 1;
    const uint64_t sets = static_cast<uint64_t>(c) + 1;
    const uint64_t size = ways * partitions * line * sets;
    // Linha implausível (menor que 32 B, maior que CACHE_LINE_MAX ou não
    // potência de 2) é dado corrompido/zerado, não um nível real: rejeita.
    if (line < 32 || line > CACHE_LINE_MAX || !is_power_of_two(static_cast<uint32_t>(line))) return false;
    if (size == 0 || size > 0xFFFFFFFFull) return false;
    out.type = static_cast<Type>(type);
    out.level = static_cast<uint8_t>(level);
    out.valid = true;
    out.size_bytes = static_cast<uint32_t>(size);
    out.ways = static_cast<uint32_t>(ways);
    out.line_size = static_cast<uint32_t>(line);
    out.sets = static_cast<uint32_t>(sets);
    out.partitions = static_cast<uint32_t>(partitions);
    out.shared_logical = ((a >> 14) & 0xFFFu) + 1;
    out.inclusive = (d & (1u << 1)) != 0;
    out.fully_associative = (a & (1u << 9)) != 0;
    out.self_initializing = (a & (1u << 8)) != 0;
    return true;
}

// Decodifica UM descritor da folha 2 (tabela Intel, SDM vol. 2A, tabela 11-2).
// Retorna false para 0x00, 0xFF (sem descritor) e descritores desconhecidos
// ou que não são cache (TLB, prefetch etc.): eles são ignorados, nunca
// convertidos em nível inventado. "sets" é derivado do tamanho anunciado.
inline bool parse_leaf2_descriptor(uint8_t desc, CacheLevel& out) {
    out = CacheLevel{};
    // (tipo, nível, tamanho em KiB, vias, linha em bytes)
    struct Desc { uint8_t code; Type type; uint8_t level; uint32_t kib; uint32_t ways; uint32_t line; };
    static constexpr Desc TABLE[] = {
        {0x06, Type::INSTRUCTION, 1, 8, 4, 32},   {0x08, Type::INSTRUCTION, 1, 16, 4, 32},
        {0x09, Type::INSTRUCTION, 1, 32, 4, 64},  {0x0A, Type::DATA, 1, 8, 2, 32},
        {0x0C, Type::DATA, 1, 16, 4, 32},         {0x0D, Type::DATA, 1, 16, 4, 64},
        {0x0E, Type::DATA, 1, 24, 6, 64},         {0x2C, Type::DATA, 1, 32, 8, 64},
        {0x30, Type::INSTRUCTION, 1, 32, 8, 64},  {0x60, Type::DATA, 1, 16, 8, 64},
        {0x66, Type::DATA, 1, 8, 4, 64},          {0x67, Type::DATA, 1, 16, 4, 64},
        {0x68, Type::DATA, 1, 32, 4, 64},
        {0x21, Type::UNIFIED, 2, 256, 8, 64},     {0x41, Type::UNIFIED, 2, 128, 4, 32},
        {0x42, Type::UNIFIED, 2, 256, 4, 32},     {0x43, Type::UNIFIED, 2, 512, 4, 32},
        {0x44, Type::UNIFIED, 2, 1024, 4, 32},    {0x45, Type::UNIFIED, 2, 2048, 4, 32},
        {0x48, Type::UNIFIED, 2, 3072, 12, 64},   {0x49, Type::UNIFIED, 2, 4096, 16, 64},
        {0x4E, Type::UNIFIED, 2, 6144, 24, 64},   {0x78, Type::UNIFIED, 2, 1024, 4, 64},
        {0x79, Type::UNIFIED, 2, 128, 8, 64},     {0x7A, Type::UNIFIED, 2, 256, 8, 64},
        {0x7B, Type::UNIFIED, 2, 512, 8, 64},     {0x7C, Type::UNIFIED, 2, 1024, 8, 64},
        {0x7D, Type::UNIFIED, 2, 2048, 8, 64},    {0x7F, Type::UNIFIED, 2, 512, 2, 64},
        {0x80, Type::UNIFIED, 2, 512, 8, 64},     {0x82, Type::UNIFIED, 2, 256, 8, 32},
        {0x83, Type::UNIFIED, 2, 512, 8, 32},     {0x84, Type::UNIFIED, 2, 1024, 8, 32},
        {0x85, Type::UNIFIED, 2, 2048, 8, 32},    {0x86, Type::UNIFIED, 2, 512, 4, 64},
        {0x87, Type::UNIFIED, 2, 1024, 8, 64},
        {0x22, Type::UNIFIED, 3, 512, 4, 64},     {0x23, Type::UNIFIED, 3, 1024, 8, 64},
        {0x25, Type::UNIFIED, 3, 2048, 8, 64},    {0x29, Type::UNIFIED, 3, 4096, 8, 64},
        {0x46, Type::UNIFIED, 3, 4096, 4, 64},    {0x47, Type::UNIFIED, 3, 8192, 8, 64},
        {0x4A, Type::UNIFIED, 3, 6144, 12, 64},   {0x4B, Type::UNIFIED, 3, 8192, 16, 64},
        {0x4C, Type::UNIFIED, 3, 12288, 12, 64},  {0x4D, Type::UNIFIED, 3, 16384, 16, 64},
        {0xD0, Type::UNIFIED, 3, 512, 4, 64},     {0xD1, Type::UNIFIED, 3, 1024, 4, 64},
        {0xD2, Type::UNIFIED, 3, 2048, 4, 64},    {0xD6, Type::UNIFIED, 3, 1024, 8, 64},
        {0xD7, Type::UNIFIED, 3, 2048, 8, 64},    {0xD8, Type::UNIFIED, 3, 4096, 8, 64},
        {0xDC, Type::UNIFIED, 3, 1536, 12, 64},   {0xDD, Type::UNIFIED, 3, 3072, 12, 64},
        {0xDE, Type::UNIFIED, 3, 6144, 12, 64},   {0xE2, Type::UNIFIED, 3, 2048, 16, 64},
        {0xE3, Type::UNIFIED, 3, 4096, 16, 64},   {0xE4, Type::UNIFIED, 3, 8192, 16, 64},
        {0xEA, Type::UNIFIED, 3, 12288, 24, 64},  {0xEB, Type::UNIFIED, 3, 18432, 24, 64},
        {0xEC, Type::UNIFIED, 3, 24576, 24, 64},
    };
    for (size_t i = 0; i < sizeof(TABLE) / sizeof(TABLE[0]); ++i) {
        if (TABLE[i].code != desc) continue;
        const uint32_t size = TABLE[i].kib * 1024u;
        const uint32_t per_way = TABLE[i].ways * TABLE[i].line;
        if (per_way == 0 || size % per_way != 0) return false;
        out.type = TABLE[i].type;
        out.level = TABLE[i].level;
        out.valid = true;
        out.size_bytes = size;
        out.ways = TABLE[i].ways;
        out.line_size = TABLE[i].line;
        out.sets = size / per_way;
        out.partitions = 1;
        out.shared_logical = 1;  // folha 2 não informa compartilhamento
        out.shared_cores = 0;    // desconhecido
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ ARM64: CTR / CLIDR / CCSIDR
// Decodificação PURA dos registradores ARM64 de cache (ARM ARM, DDI 0487):
//   CTR_EL0  [3:0]   IminLine: log2 do nº de palavras na menor linha de
//            instrução; [19:16] DminLine: idem para dados. Linha em bytes
//            = 4 * 2^DminLine (palavra = 4 B). [27:24] CWG, [31:28] ERG.
//   CLIDR_EL1: Ctype por nível, 3 bits a partir do bit 3*nível:
//            0 = sem cache, 1 = só instrução, 2 = só dados,
//            3 = I e D separados, 4 = unificado. LoC [26:24], LoU [29:27].
//   CCSIDR_EL1 (após selecionar o nível em CSSELR_EL1: Level = nível-1
//            nos bits [3:1], InD = 0 dados/unificado, 1 instrução):
//            LineSize [2:0]: linha = 2^(LineSize+4) bytes;
//            Associativity [12:3] = vias - 1; NumSets [27:13] = conjuntos - 1;
//            tamanho = vias * conjuntos * linha; WT [31], WB [30],
//            RA [29], WA [28].
// Funções puras: testáveis no host com valores sintéticos, sem MRS.
// A leitura real (MRS) só existe em detect(), guardada por
// GIRAOS_CACHE_ARM64_EL1 para CLIDR/CCSIDR (registradores EL1: ler em
// EL0 — ex.: host_sim no Linux — geraria exceção; CTR_EL0 é seguro em EL0).
inline uint32_t arm64_line_bytes_from_log2words(uint32_t log2words) {
    if (log2words > 6) return 0;  // linha implausível (> 256 B)
    return 4u << log2words;       // 4 B por palavra * 2^log2words
}
// CTR_EL0 -> linhas mínimas de dados e de instrução (0 = inválido).
inline bool parse_ctr(uint64_t ctr, uint32_t& dmin_line, uint32_t& imin_line) {
    dmin_line = arm64_line_bytes_from_log2words(static_cast<uint32_t>((ctr >> 16) & 0xFu));
    imin_line = arm64_line_bytes_from_log2words(static_cast<uint32_t>(ctr & 0xFu));
    return dmin_line >= 16 && dmin_line <= 128 && imin_line >= 16 && imin_line <= 128;
}
// CLIDR_EL1 -> que tipo de cache existe em cada nível (1..3). Devolve
// false quando nenhum nível tem cache (CLIDR zerado).
inline bool parse_clidr(uint64_t clidr, uint8_t ctype[4]) {
    bool any = false;
    for (int lv = 0; lv < 4; ++lv) ctype[lv] = 0;
    for (uint8_t lv = 1; lv <= 3; ++lv) {
        // [v2.5] Ctype<n> ocupa os bits [3n-1:3n-3] (ARM ARM D19.2): Ctype1 = [2:0].
        // A v2.4 deslocava 3*lv e lia a L1 no campo da L2 (QEMU cortex-a72:
        // L1d=0, L2=0 no boot). Corrigido, com o teste do host ajustado.
        const uint32_t t = static_cast<uint32_t>((clidr >> (3 * (lv - 1))) & 0x7u);
        ctype[lv] = static_cast<uint8_t>(t <= 4 ? t : 0);
        if (ctype[lv] != 0) any = true;
    }
    return any;
}
// CCSIDR_EL1 -> um nível. Devolve false com registrador zerado ou valores
// implausíveis (linha fora de 16..128 B ou não potência de 2).
inline bool parse_ccsidr(uint32_t ccsidr, uint8_t level, Type type, CacheLevel& out) {
    out = CacheLevel{};
    if (level < 1 || level > 3 || ccsidr == 0) return false;
    const uint32_t line = 1u << (((ccsidr & 0x7u) + 4));
    const uint32_t ways = ((ccsidr >> 3) & 0x3FFu) + 1;
    const uint32_t sets = ((ccsidr >> 13) & 0x7FFFu) + 1;
    const uint64_t size = static_cast<uint64_t>(ways) * sets * line;
    if (line < 16 || line > 128 || !is_power_of_two(line)) return false;
    if (size == 0 || size > 0xFFFFFFFFull) return false;
    out.type = type;
    out.level = level;
    out.valid = true;
    out.size_bytes = static_cast<uint32_t>(size);
    out.ways = ways;
    out.line_size = line;
    out.sets = sets;
    out.partitions = 1;
    out.shared_logical = 1;  // CCSIDR não informa compartilhamento
    out.shared_cores = 0;    // desconhecido (não é 1)
    return true;
}
// Declaração antecipada: add_level() é definida mais abaixo (após a
// seção de CPUID); decode_arm64_topology() precisa dela aqui.
inline void add_level(CacheTopology& t, const CacheLevel& lv);

// Monta uma topologia ARM64 a partir dos valores já lidos (CTR + CLIDR +
// um CCSIDR por entrada presente, na ordem L1d, L1i, L2, L3). `ccsidr`
// tem até 4 entradas e `ccsidr_count` diz quantas são válidas; entradas
// zeradas são ignoradas. Devolve false quando nada foi preenchido.
inline bool decode_arm64_topology(uint64_t ctr, uint64_t clidr, const uint32_t* ccsidr,
                                  uint32_t ccsidr_count, CacheTopology& t) {
    t = CacheTopology{};
    uint32_t dmin = 0, imin = 0;
    if (parse_ctr(ctr, dmin, imin)) t.line_hint = dmin;
    uint8_t ctype[4]{};
    if (!parse_clidr(clidr, ctype)) {
        t.source = Source::ARM64_SEM_CPUID;
        kstd::strcpy_safe(t.note, "CLIDR_EL1 nao informa nenhum nivel de cache", sizeof(t.note));
        return false;
    }
    uint32_t idx = 0;
    for (uint8_t lv = 1; lv <= 3; ++lv) {
        const uint8_t ct = ctype[lv];
        if (ct == 0) continue;
        if (ct == 1 || ct == 3) {  // instrução (separada)
            if (idx < ccsidr_count) {
                CacheLevel out{};
                if (parse_ccsidr(ccsidr[idx], lv, Type::INSTRUCTION, out)) add_level(t, out);
            }
            ++idx;
        }
        if (ct == 2 || ct == 3 || ct == 4) {  // dados ou unificado
            if (idx < ccsidr_count) {
                CacheLevel out{};
                const Type ty = (ct == 4) ? Type::UNIFIED : Type::DATA;
                if (parse_ccsidr(ccsidr[idx], lv, ty, out)) add_level(t, out);
            }
            ++idx;
        }
    }
    if (!t.detected) {
        t.source = Source::ARM64_SEM_CPUID;
        kstd::strcpy_safe(t.note, "CCSIDR_EL1 nao informou nenhum nivel valido", sizeof(t.note));
        return false;
    }
    t.source = Source::ARM64_CCSIDR;
    return true;
}

// ------------------------------------------------------------------ CPUID (x86_64) — com fonte injetável
// Fonte de CPUID: por padrão, a instrução real (x86_64). Os testes do
// host_sim instalam uma fonte falsa com set_fake_cpuid() e passam a
// exercitar detect() com valores sintéticos de Intel/AMD, sem CPU real.
// A fonte devolve false para folhas que ela não fornece (registradores
// zerados). Fora do x86_64, sem fonte falsa, cpuid() devolve zeros.
struct CpuidRegs {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
};
using CpuidFn = bool (*)(uint32_t leaf, uint32_t sub, CpuidRegs& out);
inline CpuidFn& cpuid_source() {
    static CpuidFn fn = nullptr;
    return fn;
}
inline void set_fake_cpuid(CpuidFn fn) { cpuid_source() = fn; }
// [T-23] Guarda RAII para restaurar fonte CPUID automaticamente ao sair do escopo.
struct FakeCpuidGuard {
    CpuidFn prev;
    explicit FakeCpuidGuard(CpuidFn fn) noexcept : prev(cpuid_source()) { cpuid_source() = fn; }
    ~FakeCpuidGuard() noexcept { cpuid_source() = prev; }
    FakeCpuidGuard(const FakeCpuidGuard&) = delete;
    FakeCpuidGuard& operator=(const FakeCpuidGuard&) = delete;
};
inline void clear_fake_cpuid() { cpuid_source() = nullptr; }
inline bool cpuid_is_fake() { return cpuid_source() != nullptr; }

inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t& a, uint32_t& b, uint32_t& c, uint32_t& d) {
    CpuidFn fn = cpuid_source();
    if (fn) {
        CpuidRegs r{};
        if (fn(leaf, sub, r)) {
            a = r.eax; b = r.ebx; c = r.ecx; d = r.edx;
        } else {
            a = b = c = d = 0;
        }
        return;
    }
#if defined(__x86_64__)
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(leaf), "c"(sub));
#else
    a = b = c = d = 0;
#endif
}
inline bool cpuid_available() {
#if defined(__x86_64__)
    return true;
#else
    return cpuid_is_fake();
#endif
}

inline void add_level(CacheTopology& t, const CacheLevel& lv) {
    if (!lv.valid || t.count >= MAX_LEVELS) return;
    for (uint32_t i = 0; i < t.count; ++i) {
        if (t.levels[i].level == lv.level && t.levels[i].type == lv.type) return;  // duplicado: fica o primeiro
    }
    t.levels[t.count++] = lv;
    t.detected = true;
}

// Lê uma folha determinística inteira (4 ou 0x8000001D). Em Intel preenche
// shared_cores (EAX[31:26] + 1); na AMD esse campo é reservado e fica 0.
// Sem guarda de arquitetura: cpuid() já devolve zeros fora do x86_64 e
// valores falsos quando set_fake_cpuid() está ativo, por isso estas
// funções são usadas também pelo caminho de teste com CPUID falso.
inline void detect_deterministic(CacheTopology& t, uint32_t leaf, bool intel) {
    for (uint32_t sub = 0; sub < 16; ++sub) {
        uint32_t a = 0, b = 0, c = 0, d = 0;
        cpuid(leaf, sub, a, b, c, d);
        CacheLevel lv{};
        if (!parse_leaf4(a, b, c, d, lv)) break;  // tipo 0 = fim da lista
        if (intel) lv.shared_cores = ((a >> 26) & 0x3Fu) + 1;
        add_level(t, lv);
    }
}

inline void detect_leaf2(CacheTopology& t) {
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid(2, 0, a, b, c, d);
    if (a & 0x80000000u) return;  // bit 31: folha 2 inválida, usar folha 4
    const uint32_t regs[4] = {a, b, c, d};
    for (int r = 0; r < 4; ++r) {
        for (int k = 0; k < 4; ++k) {
            if (r == 0 && k == 0) continue;  // byte 0 de EAX = contagem, não descritor
            const uint8_t desc = static_cast<uint8_t>((regs[r] >> (k * 8)) & 0xFFu);
            if (desc == 0x00 || desc == 0xFF) continue;
            CacheLevel lv{};
            if (parse_leaf2_descriptor(desc, lv)) add_level(t, lv);
        }
    }
    if (t.detected) t.source = Source::LEAF2;
}

// Detecção x86 por CPUID (real ou falso injetado). Ordem de preferência:
// AMD 0x8000001D, depois folha 4 da Intel, depois folha 2.
inline void detect_x86(CacheTopology& t) {
    uint32_t max_basic = 0, max_ext = 0, b = 0, c = 0, d = 0;
    cpuid(0, 0, max_basic, b, c, d);
    // EBX, EDX, ECX nessa ordem formam a string do fabricante.
    const uint32_t vend[3] = {b, d, c};
    for (int i = 0; i < 3; ++i) {
        t.vendor[i * 4 + 0] = static_cast<char>(vend[i] & 0xFFu);
        t.vendor[i * 4 + 1] = static_cast<char>((vend[i] >> 8) & 0xFFu);
        t.vendor[i * 4 + 2] = static_cast<char>((vend[i] >> 16) & 0xFFu);
        t.vendor[i * 4 + 3] = static_cast<char>((vend[i] >> 24) & 0xFFu);
    }
    t.vendor[12] = '\0';
    cpuid(0x80000000, 0, max_ext, b, c, d);
    const bool amd = kstd::streq(t.vendor, "AuthenticAMD");
    if (amd && max_ext >= 0x8000001Du) {
        detect_deterministic(t, 0x8000001D, false);
        if (t.detected) t.source = Source::AMD_8000001D;
    }
    if (!t.detected && max_basic >= 4) {
        detect_deterministic(t, 4, !amd);
        if (t.detected) t.source = Source::LEAF4;
    }
    if (!t.detected) detect_leaf2(t);  // pode marcar Source::LEAF2
    if (!t.detected) kstd::strcpy_safe(t.note, "CPUID nao informou nenhum nivel de cache", sizeof(t.note));
}

#if defined(__aarch64__)
// Leitura ARM64 no boot. CTR_EL0 é seguro em EL0; CLIDR/CCSIDR são EL1
// e só são lidos quando GIRAOS_CACHE_ARM64_EL1 está definido (bare metal).
inline void detect_arm64(CacheTopology& t) {
    uint64_t ctr = 0;
    asm volatile("mrs %0, CTR_EL0" : "=r"(ctr));
    uint32_t dmin = 0, imin = 0;
    if (parse_ctr(ctr, dmin, imin)) t.line_hint = dmin;
#if defined(GIRAOS_CACHE_ARM64_EL1)
    uint64_t clidr = 0;
    asm volatile("mrs %0, CLIDR_EL1" : "=r"(clidr));
    uint8_t ctype[4]{};
    if (parse_clidr(clidr, ctype)) {
        // Conta quantos CCSIDR serão lidos (ordem L1d, L1i, L2, L3).
        uint32_t ccsidr[4]{};
        uint32_t n = 0;
        for (uint8_t lv = 1; lv <= 3 && n < 4; ++lv) {
            const uint8_t ct = ctype[lv];
            if (ct == 0) continue;
            if (ct == 1 || ct == 3) {
                const uint64_t sel = (static_cast<uint64_t>(lv - 1) << 1) | 1u;  // instrução
                uint64_t v = 0;
                asm volatile("msr CSSELR_EL1, %0" :: "r"(sel));
                asm volatile("isb");
                asm volatile("mrs %0, CCSIDR_EL1" : "=r"(v));
                ccsidr[n++] = static_cast<uint32_t>(v);
            }
            if (ct == 2 || ct == 3 || ct == 4) {
                const uint64_t sel = (static_cast<uint64_t>(lv - 1) << 1) | 0u;  // dados/unificado
                uint64_t v = 0;
                asm volatile("msr CSSELR_EL1, %0" :: "r"(sel));
                asm volatile("isb");
                asm volatile("mrs %0, CCSIDR_EL1" : "=r"(v));
                ccsidr[n++] = static_cast<uint32_t>(v);
            }
        }
        if (decode_arm64_topology(ctr, clidr, ccsidr, n, t)) return;
        // decode_arm64_topology zerou t; restaura a pista de linha.
        if (dmin) t.line_hint = dmin;
    }
    t.source = Source::ARM64_CTR;
    kstd::strcpy_safe(t.note, "so CTR_EL0 lido: topologia completa exige EL1 (CLIDR/CCSIDR)",
                      sizeof(t.note));
#else
    t.source = Source::ARM64_CTR;
    kstd::strcpy_safe(t.note, "so CTR_EL0 lido: topologia completa exige EL1 (CLIDR/CCSIDR)",
                      sizeof(t.note));
#endif
}
#endif

// Preenche topology(). Pode ser chamada mais de uma vez (recomeça do zero).
//   * Fonte falsa instalada (set_fake_cpuid): caminho x86 com os valores
//     falsos, em qualquer arquitetura — é o caminho dos testes do host_sim.
//   * x86_64: CPUID real. ARM64: CTR_EL0 (+ CLIDR/CCSIDR com EL1, ver acima).
//   * Outras arquiteturas: indisponível, sem inventar valores.
inline void detect() {
    CacheTopology& t = topology();
    t = CacheTopology{};
    if (cpuid_is_fake()) {
        detect_x86(t);
        return;
    }
#if defined(__x86_64__)
    detect_x86(t);
#elif defined(__aarch64__)
    detect_arm64(t);
#else
    t.source = Source::OUTRA_ARQ;
    kstd::strcpy_safe(t.note, "arquitetura sem fonte conhecida de topologia de cache", sizeof(t.note));
#endif
}

// ------------------------------------------------------------------ consultas
inline const CacheLevel* find(uint8_t level, Type type) {
    const CacheTopology& t = topology();
    for (uint32_t i = 0; i < t.count; ++i) {
        if (t.levels[i].level == level && t.levels[i].type == type) return &t.levels[i];
    }
    return nullptr;
}
inline const CacheLevel* find_level(uint8_t level) {
    const CacheTopology& t = topology();
    for (uint32_t i = 0; i < t.count; ++i) {
        if (t.levels[i].level == level) return &t.levels[i];
    }
    return nullptr;
}
inline uint32_t level_size(uint8_t level, Type type) {
    const CacheLevel* lv = find(level, type);
    return lv ? lv->size_bytes : 0;
}
inline uint32_t l1d_size() { return level_size(1, Type::DATA); }
inline uint32_t l1i_size() { return level_size(1, Type::INSTRUCTION); }
inline uint32_t l2_size() { return level_size(2, Type::UNIFIED); }
inline uint32_t l3_size() { return level_size(3, Type::UNIFIED); }
inline bool has_level(uint8_t level) { return find_level(level) != nullptr; }

// Tamanho da linha de cache a usar para alinhar estruturas: o da L1d
// quando detectado; a pista do CTR_EL0 (ARM64) quando houver; 64 B caso
// contrário. Nunca devolve 0.
inline uint32_t cache_line_size() {
    const CacheLevel* l1d = find(1, Type::DATA);
    if (l1d && l1d->line_size >= 32 && l1d->line_size <= CACHE_LINE_MAX && is_power_of_two(l1d->line_size))
        return l1d->line_size;
    const CacheLevel* any = find_level(1);
    if (any && any->line_size >= 32 && any->line_size <= CACHE_LINE_MAX && is_power_of_two(any->line_size))
        return any->line_size;
    const uint32_t hint = topology().line_hint;
    if (hint >= 16 && hint <= CACHE_LINE_MAX && is_power_of_two(hint)) return hint;
    return CACHE_LINE_DEFAULT;
}

// Quantos processadores lógicos compartilham o nível (0 = desconhecido).
inline uint32_t shared_logical(uint8_t level) {
    const CacheLevel* lv = find_level(level);
    return lv ? lv->shared_logical : 0;
}
// Quantos núcleos compartilham o nível. Só a folha 4 da Intel informa;
// na AMD e no fallback da folha 2 devolve 0 (desconhecido — NÃO é 1).
inline uint32_t shared_cores(uint8_t level) {
    const CacheLevel* lv = find_level(level);
    return lv ? lv->shared_cores : 0;
}
// Maior nível presente (0 = nenhum). Em geral é a última cache (LLC).
inline uint8_t largest_level() {
    uint8_t m = 0;
    const CacheTopology& t = topology();
    for (uint32_t i = 0; i < t.count; ++i) if (t.levels[i].level > m) m = t.levels[i].level;
    return m;
}

// ------------------------------------------------------------------ agrupamento por L3 (APIC ID)
// Identificador do grupo que compartilha um nível de cache, a partir do
// APIC ID local e de quantos processadores lógicos compartilham o nível:
//   ShareId = LocalApicId >> log2(shared_logical arredondado p/ pot. de 2)
// (AMD APM, vol. 3, apêndice E.4.15). Dois núcleos com o mesmo ShareId
// compartilham o nível; com shared_logical <= 1 cada núcleo é seu grupo.
// NÃO se afirma que o grupo é um CCX, socket ou die: o CPUID não diz
// onde um CCX começa ou termina. Sem APIC ID não há agrupamento — só a
// contagem (shared_logical). Funções puras, testáveis sem hardware.
inline uint32_t log2_ceil_u32(uint32_t v) {
    if (v <= 1) return 0;
    uint32_t s = 0;
    uint32_t p = 1;
    while (p < v) {
        p <<= 1;
        ++s;
        if (s >= 31) break;
    }
    return s;
}
inline uint32_t share_group_id(uint32_t apic_id, uint32_t shared_logical) {
    if (shared_logical <= 1) return apic_id;
    return apic_id >> log2_ceil_u32(shared_logical);
}
inline bool same_l3_group(uint32_t apic_a, uint32_t apic_b, uint32_t shared_logical) {
    if (shared_logical <= 1) return apic_a == apic_b;
    return share_group_id(apic_a, shared_logical) == share_group_id(apic_b, shared_logical);
}
// Grupo L3 do processador atual, pela topologia detectada (0 = desconhecido).
inline uint32_t my_l3_group(uint32_t apic_id) {
    const uint32_t sh = shared_logical(3);
    if (sh == 0) return 0;
    return share_group_id(apic_id, sh) + 1;  // +1: 0 fica reservado p/ desconhecido
}

// ------------------------------------------------------------------ alinhamento e false sharing
// Alinhar a 64 B (CACHE_LINE_DEFAULT) é o padrão do kernel — já usado em
// e1000/virtio/xhci — porque a linha detectada costuma ser 64 B; quando
// ela for maior, cache_line_size() diz o valor exato para alinhamentos
// calculados em tempo de execução (ver cache_aligned_ptr).
#define CACHE_ALIGNED alignas(64)

// Uma instância por linha de cache: dois CacheAligned<T> seguidos nunca
// dividem a mesma linha de 128 B (o tamanho da struct é arredondado para
// múltiplo do alinhamento), então contadores por CPU — como Pool::rows_by
// em parallel.hpp ou as estatísticas por CPU de kthread — não sofrem
// false sharing em linhas de ate 128 B. [S-09] A versao anterior era
// alignas(64) e o proprio comentario admitia que nao isolava linhas de
// 128 B, enquanto o teste afirmava "sem false sharing" a partir de
// sizeof(slot) == 64. Linhas de 256 B (ex.: A64FX) NAO sao isoladas por
// este tipo: para elas use cache_aligned_ptr() em tempo de execucao.
template <typename T>
struct alignas(128) CacheAligned {
    T value{};
};

inline size_t align_up(size_t v, size_t align) {
    if (align == 0 || !is_power_of_two(static_cast<uint32_t>(align))) return v;
    return (v + align - 1) & ~(align - 1);
}
inline size_t align_down(size_t v, size_t align) {
    if (align == 0 || !is_power_of_two(static_cast<uint32_t>(align))) return v;
    return v & ~(align - 1);
}
inline bool is_aligned(const void* p, size_t align) {
    return (reinterpret_cast<uintptr_t>(p) & (align - 1)) == 0;
}
inline bool is_cache_aligned(const void* p) { return is_aligned(p, cache_line_size()); }

// Tamanho arredondado para cima, em múltiplos da linha de cache: use para
// dimensionar buffers por CPU (ex.: fatias de par::rows) de modo que o
// fim de um buffer não caia na mesma linha que o começo do próximo.
inline size_t cache_aligned_size(size_t n) { return align_up(n, cache_line_size()); }

// Alocador consciente de cache, sem heap próprio: devolve o primeiro
// endereço alinhado à linha de cache dentro de [raw, raw + raw_size) com
// ao menos `need` bytes livres a partir dele, ou nullptr quando não cabe.
// Uso no kernel: reserve `need + linha - 1` bytes (kmalloc ou memória
// estática) e arredonde com esta função; guarde o ponteiro original para
// liberar. Em bare metal a coerência de DMA continua sendo obrigação do
// chamador (flush/invalidate onde o barramento não é coerente).
inline void* cache_aligned_ptr(void* raw, size_t raw_size, size_t need) {
    if (!raw || need == 0) return nullptr;
    const uintptr_t base = reinterpret_cast<uintptr_t>(raw);
    const uintptr_t aligned = align_up(base, cache_line_size());
    if (aligned < base || aligned - base >= raw_size) return nullptr;
    if (raw_size - static_cast<size_t>(aligned - base) < need) return nullptr;
    return reinterpret_cast<void*>(aligned);
}

// ------------------------------------------------------------------ prefetch
// Prefetch de leitura (localidade temporal alta). Em x86_64/ARM64 vira
// __builtin_prefetch; nas demais arquiteturas é no-op. Nunca falha:
// endereço inválido em prefetch não gera exceção, só é ignorado.
inline void prefetch0(const void* p) {
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm__) || defined(__riscv)
    if (p) __builtin_prefetch(p, 0, 3);
#else
    (void)p;
#endif
}
inline void prefetch_write(const void* p) {
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm__) || defined(__riscv)
    if (p) __builtin_prefetch(p, 1, 3);
#else
    (void)p;
#endif
}

// ------------------------------------------------------------------ icache
// Sincroniza a cache de instrucao com o que a CPU escreveu em [p, p+n):
// depois de copiar/gerar codigo, a CPU nao pode executar linhas velhas
// da icache. x86_64: icache coerente com a D-cache por arquitetura, mas
// o `clflush` por linha + `mfence` torna a coerencia EXPLICITA (e e a
// unica operacao de manutencao disponivel em ring 0 sem `wbinvd`, que
// descarregaria TODAS as caches). ARM64: `dc cvau` (limpa D ate o PoU)
// + `ic ialluis` + barreiras, a sequencia do ARM ARM. Sem efeito fora
// dessas arquiteturas (barreira de compilador). Nunca falha: endereco
// invalido em `clflush`/`dc` nao gera excecao, so e ignorado.
// Uso: apos copiar o trampolim dos APs (kernel_x86.cpp) e apos qualquer
// escrita de codigo que venha a ser executada. Nao ha JIT nem carregador
// de ELF executavel em producao hoje; o primitivo existe para o trampolim
// e para o futuro, com teste no host (tests/cache_tests.hpp).
// [H-07] icache_sync_count(): cada chamada REAL incrementa o contador
// (inclusive o no-op de endereco nulo/vazio, que retorna antes). O
// teste usa o contador para detectar regressao para stub vazio: um
// icache_sync() que nao fizesse nada nao incrementaria nada. O contador
// prova INVOCACAO no caminho real, nao o efeito do flush no hardware:
// no host x86 o flush e arquiteturalmente desnecessario e o efeito so
// seria observavel em ARM64 nao-coerente ou QEMU (ver o teste).
inline uint64_t& icache_sync_count() {
    static uint64_t n = 0;
    return n;
}
inline void icache_sync(const void* p, size_t n) {
    ++icache_sync_count();
    if (!p || n == 0) return;
#if defined(__x86_64__) || defined(__aarch64__)
    const size_t line = cache_line_size();
    const uintptr_t a0 = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    const uintptr_t e = reinterpret_cast<uintptr_t>(p) + n;
#endif
#if defined(__x86_64__)
    for (uintptr_t a = a0; a < e; a += line)
        asm volatile("clflush (%0)" :: "r"(a) : "memory");
    asm volatile("mfence" ::: "memory");
#elif defined(__aarch64__)
    for (uintptr_t a = a0; a < e; a += line)
        asm volatile("dc cvau, %0" :: "r"(a) : "memory");
    asm volatile("dsb ish\n\tic ialluis\n\tdsb ish\n\tisb" ::: "memory");
#else
    asm volatile("" ::: "memory");
#endif
}

// ------------------------------------------------------------------ relatório
// "48 KiB" / "32 MiB" / "512 B". Devolve false só quando o buffer é nulo.
inline bool format_size(char* buf, size_t cap, uint32_t bytes) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    if (bytes >= 1024 * 1024 && bytes % (1024 * 1024) == 0) {
        kstd::cat_u64(buf, bytes / (1024 * 1024), cap);
        kstd::strcat_safe(buf, " MiB", cap);
    } else if (bytes >= 1024 && bytes % 1024 == 0) {
        kstd::cat_u64(buf, bytes / 1024, cap);
        kstd::strcat_safe(buf, " KiB", cap);
    } else {
        kstd::cat_u64(buf, bytes, cap);
        kstd::strcat_safe(buf, " B", cap);
    }
    return true;
}

inline void append_level(char* buf, size_t cap, const CacheLevel& lv) {
    char tmp[32];
    kstd::strcat_safe(buf, "L", cap);
    kstd::cat_u64(buf, lv.level, cap);
    kstd::strcat_safe(buf, lv.type == Type::DATA ? "d" : lv.type == Type::INSTRUCTION ? "i" : "", cap);
    kstd::strcat_safe(buf, " (", cap);
    kstd::strcat_safe(buf, type_name(lv.type), cap);
    kstd::strcat_safe(buf, "): ", cap);
    format_size(tmp, sizeof(tmp), lv.size_bytes);
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, ", ", cap);
    kstd::cat_u64(buf, lv.ways, cap);
    kstd::strcat_safe(buf, " vias, linha ", cap);
    kstd::cat_u64(buf, lv.line_size, cap);
    kstd::strcat_safe(buf, " B, ", cap);
    kstd::cat_u64(buf, lv.sets, cap);
    kstd::strcat_safe(buf, " conjuntos, ", cap);
    kstd::cat_u64(buf, lv.shared_logical, cap);
    kstd::strcat_safe(buf, lv.shared_logical == 1 ? " logico compartilha" : " logicos compartilham", cap);
    if (lv.shared_cores > 0) {
        kstd::strcat_safe(buf, " (", cap);
        kstd::cat_u64(buf, lv.shared_cores, cap);
        kstd::strcat_safe(buf, lv.shared_cores == 1 ? " nucleo)" : " nucleos)", cap);
    }
    kstd::strcat_safe(buf, lv.inclusive ? ", inclusiva" : ", nao inclusiva", cap);
    kstd::strcat_safe(buf, "\n", cap);
}

// Relatório em pt-BR para `sys`/`cpus`. Sempre escreve algo (mesmo sem
// detecção) e nunca escreve além de `cap`. Devolve false só com buf nulo.
inline bool format_cache(char* buf, size_t cap) {
    if (!buf || cap == 0) return false;
    buf[0] = '\0';
    const CacheTopology& t = topology();
    kstd::strcat_safe(buf, "Caches", cap);
    if (t.vendor[0]) {
        kstd::strcat_safe(buf, " (", cap);
        kstd::strcat_safe(buf, t.vendor, cap);
        kstd::strcat_safe(buf, ", ", cap);
        kstd::strcat_safe(buf, source_name(t.source), cap);
        kstd::strcat_safe(buf, ")", cap);
    }
    kstd::strcat_safe(buf, ":\n", cap);
    if (!t.detected) {
        kstd::strcat_safe(buf, "nao detectados: ", cap);
        kstd::strcat_safe(buf, t.note[0] ? t.note : "sem informacao", cap);
        kstd::strcat_safe(buf, "\nlinha de cache: ", cap);
        char tmp[32];
        tmp[0] = '\0';
        kstd::cat_u64(tmp, cache_line_size(), sizeof(tmp));
        kstd::strcat_safe(buf, tmp, cap);
        kstd::strcat_safe(buf, t.line_hint ? " B (pista do CTR_EL0)\n" : " B (padrao)\n", cap);
        return true;
    }
    for (uint32_t i = 0; i < t.count; ++i) append_level(buf, cap, t.levels[i]);
    kstd::strcat_safe(buf, "Linha de cache: ", cap);
    char tmp[32];
    tmp[0] = '\0';
    kstd::cat_u64(tmp, cache_line_size(), sizeof(tmp));
    kstd::strcat_safe(buf, tmp, cap);
    kstd::strcat_safe(buf, " B\n", cap);
    return true;
}

}  // namespace cache
