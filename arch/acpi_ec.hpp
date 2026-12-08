#pragma once
#include "../kernel/spinlock.hpp"
// GiraOS Elite v2.6 — Controlador embarcado (EC) ACPI: leitura SOMENTE e mapa de campos AML.
//
// Para que serve: no Dell Inspiron 5558 a decisao de carregar (ou nao) a bateria com um
// carregador nao identificado e tomada no firmware do EC. Para entender exatamente o que
// ele faz na maquina real, o relatorio de diagnostico inclui:
//   * os 256 bytes da RAM do EC (protocolo ACPI 6.5 §12.3: comando 0x80 READ_EC em 0x66,
//     endereco em 0x62, espera IBF=0 / OBF=1 com tempo limite) — NUNCA escreve no EC;
//   * o mapa de campos que o proprio DSDT/SSDT declara sobre a regiao EmbeddedControl
//     (OperationRegion(..., EmbeddedControl, ...) + Field(...)), extraido do AML por um
//     analisador estrutural (ACPI 6.5 §20.2.5.2: DefOpRegion 5B 80, DefField 5B 81,
//     NamedField = NameSeg PkgLength, ReservedField = 00 PkgLength, AccessField = 01 ...).
// Gerando o relatorio com e sem o carregador ligado, a diferenca entre os dois dumps mostra
// quais bytes do EC representam "adaptador presente", "adaptador identificado" e "carga".
//
// v3.0: `write_byte` existe SOMENTE para `rmw_byte` (abaixo), que so a chama para offsets de
// uma LISTA DE PERMISSAO, com mascara, leitura de conferencia e reversao. Nenhum outro modulo
// deve escrever no EC — nem direto, nem via write_byte. Tensao de carga nunca e tocada
// (ver ec_charge.hpp).
#include <stdint.h>
#include <stddef.h>

namespace acpiec {

struct Ops {
    uint8_t (*inb)(uint16_t) = nullptr;
    void    (*outb)(uint16_t, uint8_t) = nullptr;
};
inline Ops& ops() { static Ops o; return o; }

struct Field { char name[5]; uint32_t bit_off; uint16_t bits; };

struct FieldMap {
    static constexpr int MAX = 320;
    Field f[MAX];
    int   n = 0;
    char  regions[4][5]{};
    int   nregions = 0;
    uint32_t region_offset[4]{};
    int   tables = 0;
};

namespace detail {
inline size_t pkglen(const uint8_t* p, size_t avail, uint32_t& v) {
    if (!avail) return 0;
    const uint8_t lead = p[0];
    const uint8_t extra = lead >> 6;
    if (!extra) { v = lead & 0x3F; return 1; }
    if (avail < 1u + extra) return 0;
    v = lead & 0x0F;
    for (uint8_t i = 0; i < extra; ++i) v |= static_cast<uint32_t>(p[1 + i]) << (4 + 8 * i);
    return 1u + extra;
}
inline bool seg_char(uint8_t c, bool lead) { return (c >= 'A' && c <= 'Z') || c == '_' || (!lead && c >= '0' && c <= '9'); }
inline bool is_seg(const uint8_t* p) { return seg_char(p[0], true) && seg_char(p[1], false) && seg_char(p[2], false) && seg_char(p[3], false); }
// NameString (§20.2.2). Devolve bytes consumidos e o ultimo NameSeg (0 se invalido).
inline size_t namestring(const uint8_t* p, size_t avail, char last[5]) {
    size_t i = 0;
    last[0] = 0;
    if (i < avail && p[i] == '\\') ++i;
    while (i < avail && p[i] == '^') ++i;
    if (i >= avail) return 0;
    int segs = 1;
    if (p[i] == 0x00) { return i + 1; }
    if (p[i] == 0x2E) { segs = 2; ++i; }
    else if (p[i] == 0x2F) { if (i + 1 >= avail) return 0; segs = p[i + 1]; i += 2; if (segs <= 0) return 0; }
    if (i + 4u * static_cast<size_t>(segs) > avail) return 0;
    for (int s = 0; s < segs; ++s) if (!is_seg(p + i + 4 * s)) return 0;
    const uint8_t* l = p + i + 4 * (segs - 1);
    for (int k = 0; k < 4; ++k) last[k] = static_cast<char>(l[k]);
    last[4] = 0;
    return i + 4u * static_cast<size_t>(segs);
}
// TermArg constante (o offset das regioes de EC e sempre constante na pratica).
inline size_t const_int(const uint8_t* p, size_t avail, uint32_t& v) {
    if (!avail) return 0;
    switch (p[0]) {
        case 0x00: v = 0; return 1;
        case 0x01: v = 1; return 1;
        case 0x0A: if (avail < 2) return 0; v = p[1]; return 2;
        case 0x0B: if (avail < 3) return 0; v = static_cast<uint32_t>(p[1] | (p[2] << 8)); return 3;
        case 0x0C: if (avail < 5) return 0; v = static_cast<uint32_t>(p[1] | (p[2] << 8) | (p[3] << 16) | (static_cast<uint32_t>(p[4]) << 24)); return 5;
        default: return 0;
    }
}
inline bool same(const char* a, const char* b) { for (int i = 0; i < 4; ++i) if (a[i] != b[i]) return false; return true; }
} // namespace detail

// Acrescenta ao mapa os campos de EC declarados neste bloco AML (DSDT ou SSDT sem cabecalho).
inline void parse_fields(const uint8_t* aml, size_t len, FieldMap& m) {
    using namespace detail;
    if (!aml || len < 8) return;
    ++m.tables;
    // 1) regioes EmbeddedControl (espaco 0x03)
    for (size_t i = 0; i + 8 < len; ++i) {
        if (aml[i] != 0x5B || aml[i + 1] != 0x80) continue;
        char nm[5];
        size_t k = namestring(aml + i + 2, len - i - 2, nm);
        if (!k || !nm[0] || i + 2 + k >= len) continue;
        const uint8_t space = aml[i + 2 + k];
        if (space != 0x03) continue;
        uint32_t off = 0;
        if (!const_int(aml + i + 3 + k, len - i - 3 - k, off)) off = 0;
        bool dup = false;
        for (int r = 0; r < m.nregions; ++r) if (same(m.regions[r], nm)) dup = true;
        if (!dup && m.nregions < 4) { for (int c = 0; c < 5; ++c) m.regions[m.nregions][c] = nm[c]; m.region_offset[m.nregions] = off; ++m.nregions; }
    }
    if (!m.nregions) return;
    // 2) DefField sobre essas regioes
    for (size_t i = 0; i + 8 < len; ++i) {
        if (aml[i] != 0x5B || aml[i + 1] != 0x81) continue;
        uint32_t pl = 0;
        size_t pb = pkglen(aml + i + 2, len - i - 2, pl);
        if (!pb || pl < pb || i + 2 + pl > len) continue;
        const uint8_t* body = aml + i + 2 + pb;
        const size_t blen = pl - pb;
        char rn[5];
        size_t k = namestring(body, blen, rn);
        if (!k || k + 1 > blen) continue;
        int region = -1;
        for (int r = 0; r < m.nregions; ++r) if (same(m.regions[r], rn)) region = r;
        if (region < 0) continue;
        size_t j = k + 1;                      // pula FieldFlags
        uint32_t bit = m.region_offset[region] * 8;
        bool bad = false;
        while (j < blen && !bad) {
            const uint8_t c = body[j];
            if (c == 0x00) {                   // ReservedField (Offset(...) no ASL)
                uint32_t b = 0; size_t q = pkglen(body + j + 1, blen - j - 1, b);
                if (!q) { bad = true; break; }
                bit += b; j += 1 + q;
            } else if (c == 0x01) { j += 3; }  // AccessField
            else if (c == 0x03) { j += 4; }    // ExtendedAccessField
            else if (c == 0x02) { bad = true; } // ConnectField: nao ocorre em regiao de EC
            else if (j + 4 < blen && is_seg(body + j)) {
                uint32_t b = 0; size_t q = pkglen(body + j + 4, blen - j - 4, b);
                if (!q) { bad = true; break; }
                if (m.n < FieldMap::MAX) {
                    Field& f = m.f[m.n++];
                    for (int t = 0; t < 4; ++t) f.name[t] = static_cast<char>(body[j + t]);
                    f.name[4] = 0; f.bit_off = bit; f.bits = static_cast<uint16_t>(b > 0xFFFF ? 0xFFFF : b);
                }
                bit += b; j += 4 + q;
            } else bad = true;
        }
        i += 1 + pl;                           // continua depois deste Field
    }
}

// Valor de um campo (ate 32 bits) a partir do dump de 256 bytes.
inline bool field_value(const Field& f, const uint8_t ram[256], uint32_t& v) {
    if (f.bits == 0 || f.bits > 32 || f.bit_off + f.bits > 256u * 8u) return false;
    v = 0;
    for (uint32_t b = 0; b < f.bits; ++b) {
        const uint32_t pos = f.bit_off + b;
        if ((ram[pos >> 3] >> (pos & 7)) & 1) v |= 1u << b;
    }
    return true;
}

struct Ports { uint16_t data = 0x62, cmd = 0x66; };

// Le um byte do EC (READ_EC 0x80). Tempo limite por espera: `spins` iteracoes (~1 ms).
inline gira::Spinlock& ec_lock() { static gira::Spinlock lk; return lk; }

inline bool read_byte(const Ports& p, uint8_t addr, uint8_t& out, uint32_t spins = 200000) {
    Ops& o = ops();
    if (!o.inb || !o.outb) return false;
    gira::IrqSpinGuard guard(ec_lock());
    auto wait_ibf_clear = [&]() { for (uint32_t s = 0; s < spins; ++s) if (!(o.inb(p.cmd) & 0x02)) return true; return false; };
    auto wait_obf_set = [&]() { for (uint32_t s = 0; s < spins; ++s) if (o.inb(p.cmd) & 0x01) return true; return false; };
    if (o.inb(p.cmd) == 0xFF) return false;         // nada responde nestas portas
    if (o.inb(p.cmd) & 0x01) (void)o.inb(p.data);   // descarta resposta antiga pendente
    if (!wait_ibf_clear()) return false;
    o.outb(p.cmd, 0x80);
    if (!wait_ibf_clear()) return false;
    o.outb(p.data, addr);
    if (!wait_obf_set()) return false;
    out = o.inb(p.data);
    return true;
}

// Escreve um byte no EC (WRITE_EC 0x81). Mesmo protocolo/tempo limite da leitura.
inline bool write_byte(const Ports& p, uint8_t addr, uint8_t val, uint32_t spins = 200000) {
    Ops& o = ops();
    if (!o.inb || !o.outb) return false;
    gira::IrqSpinGuard guard(ec_lock());
    auto wait_ibf_clear = [&]() { for (uint32_t s = 0; s < spins; ++s) if (!(o.inb(p.cmd) & 0x02)) return true; return false; };
    if (o.inb(p.cmd) == 0xFF) return false;
    if (!wait_ibf_clear()) return false;
    o.outb(p.cmd, 0x81);
    if (!wait_ibf_clear()) return false;
    o.outb(p.data, addr);
    if (!wait_ibf_clear()) return false;
    o.outb(p.data, val);
    return wait_ibf_clear();
}

// Leitura-mascara-escrita no EC com LISTA DE PERMISSAO (unico caminho de escrita no EC):
// so 0x07 mascara 0xE0 (habilitacao de carga) e 0x3B mascara 0x01. Qualquer outro endereco ou
// mascara e recusado sem escrever. Todo escritor de carga (ec_charge, dell_safe_charge) DEVE
// passar por aqui — nunca chamar write_byte() direto. A escrita e conferida por releitura.
//
// P2-4 (limite documentado, inerente ao protocolo ACPI): o rmw_byte NAO e atomico contra o
// proprio firmware do EC. O ec_lock() serializa apenas os nossos nucleos; entre o nosso
// read_byte e o write_byte, o firmware do EC pode mudar bits FORA da mascara no mesmo byte
// (0x07 tem 5 bits de semantica desconhecida fora de 0xE0) e o nosso write_byte (byte inteiro)
// os reverte. Janela pequena, risco residual inerente ao protocolo — sem solucao por software
// (o EC nao oferece escrita por bit). O que fazemos: apos escrever, relemos e conferimos os
// bits da mascara (falha se divergirem) e contamos divergencias FORA da mascara em
// rmw_outside_mask_divergences() para o diagnostico denunciar o fenomeno no hardware real.
inline int& rmw_divergence_count() { static int n = 0; return n; }
inline int rmw_outside_mask_divergences() { return rmw_divergence_count(); }
inline bool rmw_byte(const Ports& p, uint8_t addr, uint8_t mask, uint8_t val) {
    if (!((addr == 0x07 && mask == 0xE0) || (addr == 0x3B && mask == 0x01))) return false;
    uint8_t cur = 0;
    if (!read_byte(p, addr, cur)) return false;
    const uint8_t next = static_cast<uint8_t>((cur & ~mask) | (val & mask));
    if (next == cur) return true;
    if (!write_byte(p, addr, next)) return false;
    uint8_t back = 0;
    if (!read_byte(p, addr, back)) return false;
    if ((back & static_cast<uint8_t>(~mask)) != (cur & static_cast<uint8_t>(~mask))) ++rmw_divergence_count();
    return (back & mask) == (val & mask);
}

struct Dump { bool ok = false; int read_ok = 0; uint8_t ram[256]{}; uint8_t status = 0xFF; };

inline Dump dump(const Ports& p) {
    Dump d{};
    if (!ops().inb) return d;
    d.status = ops().inb(p.cmd);
    for (int a = 0; a < 256; ++a) {
        uint8_t v = 0;
        if (read_byte(p, static_cast<uint8_t>(a), v)) { d.ram[a] = v; ++d.read_ok; }
        else if (d.read_ok == 0 && a >= 4) break;    // EC ausente/mudo: nao insiste 256 vezes
    }
    d.ok = d.read_ok == 256;
    return d;
}

} // namespace acpiec
