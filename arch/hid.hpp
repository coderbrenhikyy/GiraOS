#pragma once
// HID genérico do GiraOS: interpreta o descritor de relatório (report
// descriptor) de qualquer dispositivo USB HID e decodifica os relatórios.
//
//  * Controles (gamepad/joystick, com fio ou sem fio por receptor USB 2,4 GHz):
//    eixos X/Y/Z/Rx/Ry/Rz, direcional (hat switch) e até 32 botões.
//  * Telas de toque e canetas (página Digitizer): toque (tip switch), X/Y
//    absolutos, identificação do contato e número de contatos.
//  * Mouses e tablets fora do protocolo boot (X/Y relativos ou absolutos,
//    roda).
// Independente de plataforma: usado pelo modo firmware (EFI_USB_IO) e
// testado no simulador com descritores reais.
#include "../include/types.hpp"

namespace hid {

enum class Kind : uint8_t { UNKNOWN, MOUSE, TABLET, GAMEPAD, TOUCH, KEYBOARD };

struct Field {
    uint16_t page, usage;
    uint16_t bit, size;      // posicao no relatorio (apos o byte de Report ID)
    int32_t  lmin, lmax;
    uint8_t  report_id;
    bool     relative;
    uint8_t  collection;     // indice da colecao logica (contatos de toque)
};

struct Device {
    static constexpr int MAXF = 96;
    Field f[MAXF]{};
    int nf = 0;
    Kind kind = Kind::UNKNOWN;
    bool uses_ids = false;
};

constexpr uint16_t PAGE_DESKTOP = 0x01, PAGE_BUTTON = 0x09, PAGE_DIGITIZER = 0x0D;
constexpr uint16_t U_X = 0x30, U_Y = 0x31, U_Z = 0x32, U_RX = 0x33, U_RY = 0x34, U_RZ = 0x35, U_WHEEL = 0x38, U_HAT = 0x39;
constexpr uint16_t U_TIP = 0x42, U_CONTACT_ID = 0x51, U_CONTACT_COUNT = 0x54, U_IN_RANGE = 0x32;

// [T-15] Limites e diagnostico do parser HID (defesa contra BadUSB / descritores malformados).
constexpr uint32_t MAX_REPORT_BITS = 8192;
struct Diag {
    uint64_t truncated_reports = 0;
    uint64_t rejected_fields   = 0;
    uint64_t bad_long_items    = 0;
};
inline Diag& diag() {
    static Diag d{};
    return d;
}

// Interpreta o descritor. Retorna false se nao reconhecer nada util.
inline bool parse(const uint8_t* d, size_t n, Device& dev) {
    dev = Device{};
    if (!d || n == 0) return false;
    uint16_t page = 0;
    int32_t lmin = 0, lmax = 0;
    uint32_t rsize = 0, rcount = 0;
    uint8_t rid = 0;
    uint16_t usages[32];
    int nus = 0;
    uint32_t umin = 0, umax = 0;
    bool have_range = false;
    uint32_t bitpos[256]{};       // por Report ID
    uint8_t coll = 0, depth = 0;
    uint16_t app_page = 0, app_usage = 0;
    struct G { uint16_t page; int32_t lmin, lmax; uint32_t rsize, rcount; uint8_t rid; };
    G stack[4];
    int sp = 0;
    size_t i = 0;
    while (i < n) {
        uint8_t b = d[i++];
        if (b == 0xFE) { if (i + 2 > n) { ++diag().bad_long_items; break; } size_t l = d[i]; if (l > n - (i + 2)) { ++diag().bad_long_items; break; } i += 2 + l; continue; } // [T-15] item longo validado
        uint32_t sz = b & 3; if (sz == 3) sz = 4;
        if (i + sz > n) break;
        uint32_t v = 0;
        for (uint32_t k = 0; k < sz; ++k) v |= static_cast<uint32_t>(d[i + k]) << (8 * k);
        int32_t sv = sz == 1 ? static_cast<int8_t>(v) : (sz == 2 ? static_cast<int16_t>(v) : static_cast<int32_t>(v));
        i += sz;
        uint8_t type = (b >> 2) & 3, tag = (b >> 4) & 15;
        if (type == 1) {               // global
            switch (tag) {
                case 0: page = static_cast<uint16_t>(v); break;
                case 1: lmin = sv; break;
                case 2: lmax = (lmin >= 0 && sz < 4 && sv < 0) ? static_cast<int32_t>(v) : sv; break;
                case 7: rsize = v; break;
                case 8: rid = static_cast<uint8_t>(v); dev.uses_ids = true; break;
                case 9: rcount = v; break;
                case 10: if (sp < 4) stack[sp++] = {page, lmin, lmax, rsize, rcount, rid}; break;
                case 11: if (sp > 0) { G& g = stack[--sp]; page = g.page; lmin = g.lmin; lmax = g.lmax; rsize = g.rsize; rcount = g.rcount; rid = g.rid; } break;
                default: break;
            }
        } else if (type == 2) {        // local
            uint32_t full = sz == 4 ? v : (static_cast<uint32_t>(page) << 16) | v;
            switch (tag) {
                case 0: if (nus < 32) usages[nus++] = static_cast<uint16_t>(v); if (sz == 4) page = static_cast<uint16_t>(full >> 16); break;
                case 1: umin = v; have_range = true; break;
                case 2: umax = v; have_range = true; break;
                default: break;
            }
        } else if (type == 0) {        // main
            if (tag == 10) {           // Collection
                ++depth;
                if (v == 1 && depth == 1 && nus > 0) { app_page = page; app_usage = usages[0]; }   // colecao de aplicacao
                if (v == 2) ++coll;    // logica (um contato de toque)
            } else if (tag == 12) {    // End Collection
                if (depth) --depth;
            } else if (tag == 8) {     // Input
                bool constant = v & 1, variable = v & 2, rel = v & 4;
                uint32_t& bp = bitpos[rid];
                if (rcount > 64 || rsize < 1 || rsize > 32) { nus = 0; have_range = false; umin = umax = 0; continue; }   // item invalido: ignora
                for (uint32_t k = 0; k < rcount; ++k) {
                    // [T-15] Teto de 8192 bits por Report ID: aborta campo excedente sem truncar bp.
                    if (bp > MAX_REPORT_BITS || rsize > MAX_REPORT_BITS - bp) {
                        ++diag().rejected_fields;
                        break;
                    }
                    uint16_t u = 0;
                    if (have_range) u = static_cast<uint16_t>(umin + k <= umax ? umin + k : umax);
                    else if (nus) u = usages[k < static_cast<uint32_t>(nus) ? k : static_cast<uint32_t>(nus - 1)];
                    if (!constant && variable && u && dev.nf < Device::MAXF && rsize <= 32)
                        dev.f[dev.nf++] = {page, u, static_cast<uint16_t>(bp), static_cast<uint16_t>(rsize), lmin, lmax, rid, rel, coll};
                    bp += rsize;
                }
            }
            nus = 0; have_range = false; umin = umax = 0;
            (void)coll;
        }
    }
    // classificacao pela colecao de aplicacao
    if (app_page == PAGE_DESKTOP && (app_usage == 0x04 || app_usage == 0x05 || app_usage == 0x08)) dev.kind = Kind::GAMEPAD;
    else if (app_page == PAGE_DIGITIZER && (app_usage == 0x04 || app_usage == 0x02 || app_usage == 0x01)) dev.kind = Kind::TOUCH;
    else if (app_page == PAGE_DESKTOP && app_usage == 0x06) dev.kind = Kind::KEYBOARD;
    else if (app_page == PAGE_DESKTOP && (app_usage == 0x02 || app_usage == 0x01)) {
        bool abs_xy = false;
        for (int k = 0; k < dev.nf; ++k) if (dev.f[k].page == PAGE_DESKTOP && dev.f[k].usage == U_X && !dev.f[k].relative) abs_xy = true;
        dev.kind = abs_xy ? Kind::TABLET : Kind::MOUSE;
    }
    return dev.kind != Kind::UNKNOWN && dev.nf > 0;
}

inline uint32_t bits(const uint8_t* r, size_t n, uint32_t bit, uint32_t size) {
    uint32_t v = 0;
    for (uint32_t k = 0; k < size; ++k) {
        uint32_t b = bit + k;
        if ((b >> 3) >= n) break;
        v |= static_cast<uint32_t>((r[b >> 3] >> (b & 7)) & 1) << k;
    }
    return v;
}
inline int32_t value(const Field& f, const uint8_t* r, size_t n) {
    uint32_t v = bits(r, n, f.bit, f.size);
    if (f.lmin < 0 && f.size < 32 && (v >> (f.size - 1)) & 1) return static_cast<int32_t>(v | (~0u << f.size));
    return static_cast<int32_t>(v);
}
// -1000..1000 a partir da faixa logica (eixos absolutos)
inline int32_t norm1000(const Field& f, int32_t v) {
    int64_t span = static_cast<int64_t>(f.lmax) - f.lmin;
    if (span <= 0) return 0;
    return static_cast<int32_t>((static_cast<int64_t>(v - f.lmin) * 2000) / span - 1000);
}

struct PadState {
    int32_t axis[6] = {0, 0, 0, 0, 0, 0};   // X Y Z Rx Ry Rz em -1000..1000
    int8_t  hat_x = 0, hat_y = 0;
    uint32_t buttons = 0;                    // bit 0 = botao 1
};
struct TouchState {
    bool    down = false;
    int32_t x = 0, y = 0;                    // 0..65535
    int     contacts = 0;
    int32_t x2 = 0, y2 = 0;                  // segundo contato (gestos)
    bool    down2 = false;
};
struct PointerState { int32_t dx = 0, dy = 0, wheel = 0; bool absolute = false; int32_t x = 0, y = 0; uint8_t buttons = 0; };

// Decodifica um relatorio (r = bytes recebidos, incluindo o Report ID se houver).
inline bool decode_pad(const Device& dev, const uint8_t* r, size_t n, PadState& out) {
    uint8_t id = dev.uses_ids && n ? r[0] : 0;
    const uint8_t* p = dev.uses_ids ? r + 1 : r;
    size_t pn = dev.uses_ids && n ? n - 1 : n;
    bool any = false;
    for (int k = 0; k < dev.nf; ++k) {
        const Field& f = dev.f[k];
        if (f.report_id != id) continue;
        any = true;
        int32_t v = value(f, p, pn);
        if (f.page == PAGE_BUTTON && f.usage >= 1 && f.usage <= 32) { if (v) out.buttons |= 1u << (f.usage - 1); else out.buttons &= ~(1u << (f.usage - 1)); }
        else if (f.page == PAGE_DESKTOP && f.usage >= U_X && f.usage <= U_RZ) out.axis[f.usage - U_X] = norm1000(f, v);
        else if (f.page == PAGE_DESKTOP && f.usage == U_HAT) {
            int32_t pos = v - f.lmin, cnt = f.lmax - f.lmin + 1;
            static constexpr int8_t HX[8] = {0, 1, 1, 1, 0, -1, -1, -1}, HY[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
            if (cnt == 8 && pos >= 0 && pos < 8) { out.hat_x = HX[pos]; out.hat_y = HY[pos]; }
            else if (cnt == 4 && pos >= 0 && pos < 4) { out.hat_x = HX[pos * 2]; out.hat_y = HY[pos * 2]; }
            else { out.hat_x = 0; out.hat_y = 0; }
        }
    }
    return any;
}

inline bool decode_touch(const Device& dev, const uint8_t* r, size_t n, TouchState& out) {
    uint8_t id = dev.uses_ids && n ? r[0] : 0;
    const uint8_t* p = dev.uses_ids ? r + 1 : r;
    size_t pn = dev.uses_ids && n ? n - 1 : n;
    bool any = false;
    // primeiro e segundo contato = primeira e segunda colecao logica com X/Y
    int first = -1, second = -1;
    for (int k = 0; k < dev.nf; ++k) {
        const Field& f = dev.f[k];
        if (f.report_id != id || f.page != PAGE_DESKTOP || f.usage != U_X) continue;
        if (first < 0) first = f.collection; else if (second < 0 && f.collection != first) second = f.collection;
    }
    bool tip1 = false, tip2 = false;
    for (int k = 0; k < dev.nf; ++k) {
        const Field& f = dev.f[k];
        if (f.report_id != id) continue;
        any = true;
        int32_t v = value(f, p, pn);
        bool c1 = f.collection == first, c2 = second >= 0 && f.collection == second;
        int64_t span = static_cast<int64_t>(f.lmax) - f.lmin;
        int32_t s = span > 0 ? static_cast<int32_t>((static_cast<int64_t>(v - f.lmin) * 65535) / span) : 0;
        if (f.page == PAGE_DIGITIZER && f.usage == U_TIP) { if (c1 || first < 0) tip1 = v != 0; else if (c2) tip2 = v != 0; }
        else if (f.page == PAGE_DESKTOP && f.usage == U_X) { if (c1) out.x = s; else if (c2) out.x2 = s; }
        else if (f.page == PAGE_DESKTOP && f.usage == U_Y) { if (c1) out.y = s; else if (c2) out.y2 = s; }
        else if (f.page == PAGE_DIGITIZER && f.usage == U_CONTACT_COUNT) out.contacts = v;
    }
    out.down = tip1;
    out.down2 = tip2;
    if (!out.contacts) out.contacts = (tip1 ? 1 : 0) + (tip2 ? 1 : 0);
    return any;
}

inline bool decode_pointer(const Device& dev, const uint8_t* r, size_t n, PointerState& out) {
    uint8_t id = dev.uses_ids && n ? r[0] : 0;
    const uint8_t* p = dev.uses_ids ? r + 1 : r;
    size_t pn = dev.uses_ids && n ? n - 1 : n;
    bool any = false;
    out.dx = out.dy = out.wheel = 0;
    for (int k = 0; k < dev.nf; ++k) {
        const Field& f = dev.f[k];
        if (f.report_id != id) continue;
        any = true;
        int32_t v = value(f, p, pn);
        if (f.page == PAGE_BUTTON && f.usage >= 1 && f.usage <= 3) { if (v) out.buttons |= static_cast<uint8_t>(1u << (f.usage - 1)); else out.buttons &= static_cast<uint8_t>(~(1u << (f.usage - 1))); }
        else if (f.page == PAGE_DESKTOP && (f.usage == U_X || f.usage == U_Y)) {
            if (f.relative) (f.usage == U_X ? out.dx : out.dy) = v;
            else {
                out.absolute = true;
                int64_t span = static_cast<int64_t>(f.lmax) - f.lmin;
                int32_t s = span > 0 ? static_cast<int32_t>((static_cast<int64_t>(v - f.lmin) * 65535) / span) : 0;
                (f.usage == U_X ? out.x : out.y) = s;
            }
        } else if (f.page == PAGE_DESKTOP && f.usage == U_WHEEL) out.wheel = v;
    }
    return any;
}

} // namespace hid

