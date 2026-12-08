#pragma once
// SMS em modo PDU (3GPP TS 23.040 / 23.038) — v2.6.
//  * alfabeto GSM 7 bits padrao + tabela de extensao (escape 0x1B);
//  * empacotamento de septetos com alinhamento apos o UDH;
//  * UCS-2 (UTF-16BE) com pares substitutos para emoji;
//  * SMS-SUBMIT (envio) e SMS-DELIVER (recebimento), numeros em semi-octetos,
//    carimbo SCTS com fuso, e concatenacao (IEI 0x00 ref 8 bits / 0x08 ref 16).
// Codigo puro e deterministico: testado no hospedeiro (tests/telephony_tests.hpp).
#include "../../include/types.hpp"

namespace sms {

// Tabela GSM 03.38 padrao: indice = septeto, valor = ponto de codigo Unicode.
inline constexpr uint16_t GSM7[128] = {
    '@', 0xA3, '$', 0xA5, 0xE8, 0xE9, 0xF9, 0xEC, 0xF2, 0xC7, '\n', 0xD8, 0xF8, '\r', 0xC5, 0xE5,
    0x394, '_', 0x3A6, 0x393, 0x39B, 0x3A9, 0x3A0, 0x3A8, 0x3A3, 0x398, 0x39E, 0x1B, 0xC6, 0xE6, 0xDF, 0xC9,
    ' ', '!', '"', '#', 0xA4, '%', '&', '\'', '(', ')', '*', '+', ',', '-', '.', '/',
    '0', '1', '2', '3', '4', '5', '6', '7', '8', '9', ':', ';', '<', '=', '>', '?',
    0xA1, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M', 'N', 'O',
    'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', 0xC4, 0xD6, 0xD1, 0xDC, 0xA7,
    0xBF, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
    'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', 0xE4, 0xF6, 0xF1, 0xFC, 0xE0,
};
// Extensao (apos 0x1B): septeto -> Unicode.
struct Ext { uint8_t s; uint16_t cp; };
inline constexpr Ext GSM7_EXT[] = {
    {0x0A, 0x0C}, {0x14, '^'}, {0x28, '{'}, {0x29, '}'}, {0x2F, '\\'}, {0x3C, '['}, {0x3D, '~'}, {0x3E, ']'}, {0x40, '|'}, {0x65, 0x20AC},
};

// -1 = nao representavel; >= 0x100 = escape + (valor & 0xFF)
inline int gsm7_of(uint32_t cp) {
    for (int i = 0; i < 128; ++i) if (GSM7[i] == cp && i != 0x1B) return i;
    for (const Ext& e : GSM7_EXT) if (e.cp == cp) return 0x100 | e.s;
    return -1;
}

// ---------------------------------------------------------------- UTF-8
inline size_t utf8_next(const char* s, size_t n, size_t i, uint32_t& cp) {
    uint8_t c = static_cast<uint8_t>(s[i]);
    if (c < 0x80) { cp = c; return 1; }
    int len = (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
    if (!len || i + static_cast<size_t>(len) > n) { cp = 0xFFFD; return 1; }
    cp = c & (0x7F >> len);
    for (int k = 1; k < len; ++k) {
        uint8_t d = static_cast<uint8_t>(s[i + static_cast<size_t>(k)]);
        if ((d & 0xC0) != 0x80) { cp = 0xFFFD; return 1; }
        cp = (cp << 6) | (d & 0x3F);
    }
    return static_cast<size_t>(len);
}
inline size_t utf8_put(uint32_t cp, char* out, size_t cap, size_t at) {
    char b[4]; size_t l;
    if (cp < 0x80) { b[0] = static_cast<char>(cp); l = 1; }
    else if (cp < 0x800) { b[0] = static_cast<char>(0xC0 | (cp >> 6)); b[1] = static_cast<char>(0x80 | (cp & 0x3F)); l = 2; }
    else if (cp < 0x10000) { b[0] = static_cast<char>(0xE0 | (cp >> 12)); b[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[2] = static_cast<char>(0x80 | (cp & 0x3F)); l = 3; }
    else { b[0] = static_cast<char>(0xF0 | (cp >> 18)); b[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F)); b[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); b[3] = static_cast<char>(0x80 | (cp & 0x3F)); l = 4; }
    if (at + l >= cap) return at;
    for (size_t k = 0; k < l; ++k) out[at + k] = b[k];
    out[at + l] = 0;
    return at + l;
}

enum class Coding : uint8_t { GSM7 = 0, DATA8 = 1, UCS2 = 2 };

// Escolhe a codificacao e conta unidades (septetos para GSM7, 16 bits para UCS2).
struct Plan { Coding coding; uint32_t units; uint32_t parts; uint32_t per_part; };
inline Plan plan(const char* text) {
    size_t n = kstd::strlen(text);
    uint32_t sept = 0, u16 = 0;
    bool gsm = true;
    for (size_t i = 0; i < n;) {
        uint32_t cp; i += utf8_next(text, n, i, cp);
        int g = gsm7_of(cp);
        if (g < 0) gsm = false; else sept += g >= 0x100 ? 2 : 1;
        u16 += cp >= 0x10000 ? 2 : 1;
    }
    Plan p{};
    if (gsm) { p.coding = Coding::GSM7; p.units = sept; p.per_part = sept <= 160 ? 160 : 153; }
    else     { p.coding = Coding::UCS2; p.units = u16;  p.per_part = u16 <= 70 ? 70 : 67; }
    p.parts = p.units == 0 ? 1 : (p.units + p.per_part - 1) / p.per_part;
    return p;
}

// ---------------------------------------------------------------- hex
inline char hexc(uint8_t v) { return static_cast<char>(v < 10 ? '0' + v : 'A' + v - 10); }
inline int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1; }
inline size_t to_hex(const uint8_t* b, size_t n, char* out, size_t cap) {
    if (cap < n * 2 + 1) return 0;
    for (size_t i = 0; i < n; ++i) { out[2 * i] = hexc(b[i] >> 4); out[2 * i + 1] = hexc(b[i] & 15); }
    out[2 * n] = 0;
    return n * 2;
}
inline size_t from_hex(const char* h, uint8_t* out, size_t cap) {
    size_t n = kstd::strlen(h);
    if (n & 1) return 0;
    if (n / 2 > cap) return 0;
    for (size_t i = 0; i < n / 2; ++i) {
        int a = hexv(h[2 * i]), b = hexv(h[2 * i + 1]);
        if (a < 0 || b < 0) return 0;
        out[i] = static_cast<uint8_t>(a << 4 | b);
    }
    return n / 2;
}

// ---------------------------------------------------------------- septetos
// Empacota `n` septetos comecando no bit `fill` (0..6 bits de preenchimento apos o UDH).
inline size_t pack7(const uint8_t* sept, size_t n, uint8_t* out, size_t cap, uint32_t fill_bits = 0) {
    size_t total_bits = fill_bits + n * 7;
    size_t bytes = (total_bits + 7) / 8;
    if (bytes > cap) return 0;
    for (size_t i = 0; i < bytes; ++i) out[i] = 0;
    size_t bit = fill_bits;
    for (size_t i = 0; i < n; ++i) {
        uint32_t v = sept[i] & 0x7F;
        size_t byte = bit / 8, sh = bit % 8;
        out[byte] = static_cast<uint8_t>(out[byte] | (v << sh));
        if (sh > 1 && byte + 1 < bytes) out[byte + 1] = static_cast<uint8_t>(out[byte + 1] | (v >> (8 - sh)));
        bit += 7;
    }
    return bytes;
}
inline size_t unpack7(const uint8_t* in, size_t in_len, size_t n, uint8_t* sept, uint32_t fill_bits = 0) {
    size_t bit = fill_bits, got = 0;
    while (got < n) {
        size_t byte = bit / 8, sh = bit % 8;
        if (byte >= in_len) break;
        uint32_t v = static_cast<uint32_t>(in[byte]) >> sh;
        if (sh > 1 && byte + 1 < in_len) v |= static_cast<uint32_t>(in[byte + 1]) << (8 - sh);
        sept[got++] = static_cast<uint8_t>(v & 0x7F);
        bit += 7;
    }
    return got;
}

// ---------------------------------------------------------------- enderecos
// "+5521999998888" -> TON/NPI 0x91 + semi-octetos. Retorna bytes gravados em out
// (comprimento em digitos, TOA, digitos BCD).
inline size_t encode_address(const char* num, uint8_t* out, size_t cap) {
    bool intl = num[0] == '+';
    const char* d = intl ? num + 1 : num;
    uint8_t digits[24]; size_t nd = 0;
    for (const char* p = d; *p && nd < sizeof(digits); ++p) {
        if (*p >= '0' && *p <= '9') digits[nd++] = static_cast<uint8_t>(*p - '0');
        else if (*p == '*') digits[nd++] = 0xA; else if (*p == '#') digits[nd++] = 0xB;
    }
    size_t need = 2 + (nd + 1) / 2;
    if (need > cap) return 0;
    out[0] = static_cast<uint8_t>(nd);
    out[1] = intl ? 0x91 : 0x81;
    for (size_t i = 0; i < (nd + 1) / 2; ++i) {
        uint8_t lo = digits[2 * i];
        uint8_t hi = 2 * i + 1 < nd ? digits[2 * i + 1] : 0xF;
        out[2 + i] = static_cast<uint8_t>(hi << 4 | lo);
    }
    return need;
}
// Decodifica endereco a partir de `p` (len em digitos/semi-octetos). Retorna bytes consumidos.
inline size_t decode_address(const uint8_t* p, size_t avail, char* out, size_t cap) {
    if (avail < 2 || cap < 2) return 0;
    size_t nd = p[0];
    uint8_t toa = p[1];
    size_t nb = (nd + 1) / 2;
    if (2 + nb > avail) return 0;
    size_t o = 0;
    if ((toa & 0x70) == 0x50) {                       // alfanumerico (ex.: "VIVO"), GSM7 empacotado
        uint8_t sept[16];
        size_t ns = unpack7(p + 2, nb, nd * 4 / 7, sept);
        for (size_t i = 0; i < ns && o + 1 < cap; ++i) { uint16_t cp = GSM7[sept[i]]; o = utf8_put(cp, out, cap, o); }
        out[o] = 0;
        return 2 + nb;
    }
    if ((toa & 0x70) == 0x10 && o + 1 < cap) out[o++] = '+';
    for (size_t i = 0; i < nd && o + 1 < cap; ++i) {
        uint8_t b = p[2 + i / 2];
        uint8_t v = (i & 1) ? (b >> 4) : (b & 15);
        out[o++] = v < 10 ? static_cast<char>('0' + v) : v == 0xA ? '*' : v == 0xB ? '#' : '?';
    }
    out[o] = 0;
    return 2 + nb;
}

// ---------------------------------------------------------------- SUBMIT
struct Submit {
    char     pdu_hex[2 * 176 + 1];   // PDU completo (SCA vazio "00" incluso)
    uint32_t tpdu_len;               // comprimento do TPDU (o parametro de AT+CMGS)
};

// Texto -> 1..max_parts PDUs SMS-SUBMIT. ref = referencia de concatenacao.
// Retorna o numero de partes (0 = erro/texto longo demais).
inline uint32_t build_submit(const char* dest, const char* text, uint8_t ref, Submit* out, uint32_t max_parts, uint8_t mr = 0) {
    Plan pl = plan(text);
    if (pl.parts > max_parts || pl.parts > 255) return 0;
    size_t n = kstd::strlen(text);
    // Converte o texto inteiro para unidades
    static constexpr size_t MAXU = 255 * 160;
    if (pl.units > MAXU) return 0;
    // buffers de unidades: septetos ou UTF-16
    uint8_t  sept[160 * 8];
    uint16_t u16[70 * 8];
    if ((pl.coding == Coding::GSM7 && pl.units > sizeof(sept)) || (pl.coding == Coding::UCS2 && pl.units > sizeof(u16) / 2)) return 0;
    size_t nu = 0;
    for (size_t i = 0; i < n;) {
        uint32_t cp; i += utf8_next(text, n, i, cp);
        if (pl.coding == Coding::GSM7) {
            int g = gsm7_of(cp);
            if (g >= 0x100) { sept[nu++] = 0x1B; sept[nu++] = static_cast<uint8_t>(g & 0x7F); }
            else sept[nu++] = static_cast<uint8_t>(g);
        } else {
            if (cp >= 0x10000) { cp -= 0x10000; u16[nu++] = static_cast<uint16_t>(0xD800 + (cp >> 10)); u16[nu++] = static_cast<uint16_t>(0xDC00 + (cp & 0x3FF)); }
            else u16[nu++] = static_cast<uint16_t>(cp);
        }
    }
    uint32_t parts = pl.parts;
    size_t pos = 0;
    for (uint32_t k = 0; k < parts; ++k) {
        uint8_t t[176]; size_t o = 0;
        bool udh = parts > 1;
        t[o++] = static_cast<uint8_t>(0x01 | (udh ? 0x40 : 0));     // SMS-SUBMIT, UDHI
        t[o++] = static_cast<uint8_t>(mr + k);                      // TP-MR
        size_t al = encode_address(dest, t + o, sizeof(t) - o);
        if (!al) return 0;
        o += al;
        t[o++] = 0x00;                                              // TP-PID
        t[o++] = pl.coding == Coding::UCS2 ? 0x08 : 0x00;           // TP-DCS
        // sem TP-VP (VPF = 00)
        size_t take = pl.per_part;
        if (pl.coding == Coding::GSM7) {
            if (pos + take > nu) take = nu - pos;
            if (take && sept[pos + take - 1] == 0x1B && pos + take < nu) --take;   // nao parte o escape
        } else {
            if (pos + take > nu) take = nu - pos;
            if (take && u16[pos + take - 1] >= 0xD800 && u16[pos + take - 1] < 0xDC00 && pos + take < nu) --take;
        }
        uint8_t ud[140]; size_t udl = 0, udh_len = 0;
        if (udh) { ud[0] = 5; ud[1] = 0x00; ud[2] = 3; ud[3] = ref; ud[4] = static_cast<uint8_t>(parts); ud[5] = static_cast<uint8_t>(k + 1); udh_len = 6; }
        if (pl.coding == Coding::GSM7) {
            uint32_t fill = udh ? static_cast<uint32_t>((7 - (udh_len * 8) % 7) % 7) : 0;
            size_t pb = pack7(sept + pos, take, ud + udh_len, sizeof(ud) - udh_len, fill);
            udl = udh_len + pb;
            t[o++] = static_cast<uint8_t>((udh_len * 8 + fill) / 7 + take);   // TP-UDL em septetos
        } else {
            for (size_t i = 0; i < take; ++i) { ud[udh_len + 2 * i] = static_cast<uint8_t>(u16[pos + i] >> 8); ud[udh_len + 2 * i + 1] = static_cast<uint8_t>(u16[pos + i]); }
            udl = udh_len + take * 2;
            t[o++] = static_cast<uint8_t>(udl);
        }
        if (o + udl > sizeof(t)) return 0;
        for (size_t i = 0; i < udl; ++i) t[o++] = ud[i];
        pos += take;
        out[k].pdu_hex[0] = '0'; out[k].pdu_hex[1] = '0';          // SCA: usa o do SIM
        to_hex(t, o, out[k].pdu_hex + 2, sizeof(out[k].pdu_hex) - 2);
        out[k].tpdu_len = static_cast<uint32_t>(o);
    }
    return parts;
}

// ---------------------------------------------------------------- DELIVER
struct Deliver {
    char     from[40];
    char     smsc[24];
    char     text[700];      // UTF-8 desta parte
    int32_t  year, month, day, hour, minute, second, tz_quarters;
    uint16_t ref;            // referencia de concatenacao (0 = mensagem simples)
    uint8_t  total, seq;     // partes / indice (1..total)
    Coding   coding;
    bool     status_report;
};

inline uint8_t bcd_swap(uint8_t b) { return static_cast<uint8_t>((b & 15) * 10 + (b >> 4)); }

// Decodifica um PDU recebido (+CMT / +CMGR em modo PDU). false = malformado.
inline bool parse_deliver(const char* hex, Deliver& d) {
    uint8_t b[200];
    size_t n = from_hex(hex, b, sizeof(b));
    if (n < 2) return false;
    d = Deliver{};
    size_t o = 0;
    size_t sca_len = b[o++];
    if (sca_len) {
        if (o + sca_len > n) return false;
        char tmp[24]; size_t k = 0;
        if ((b[o] & 0x70) == 0x10) tmp[k++] = '+';
        for (size_t i = 1; i < sca_len && k + 2 < sizeof(tmp); ++i) {
            uint8_t v = b[o + i];
            tmp[k++] = static_cast<char>('0' + (v & 15));
            if ((v >> 4) != 0xF) tmp[k++] = static_cast<char>('0' + (v >> 4));
        }
        tmp[k] = 0;
        kstd::strcpy_safe(d.smsc, tmp, sizeof(d.smsc));
        o += sca_len;
    }
    if (o >= n) return false;
    uint8_t fo = b[o++];
    uint8_t mti = fo & 3;
    if (mti == 2) { d.status_report = true; return true; }          // relatorio de entrega
    if (mti != 0) return false;
    bool udhi = fo & 0x40;
    size_t al = decode_address(b + o, n - o, d.from, sizeof(d.from));
    if (!al) return false;
    o += al;
    if (o + 2 + 7 + 1 > n) return false;
    o++;                                   // PID
    uint8_t dcs = b[o++];
    { int yy = bcd_swap(b[o]); d.year = yy >= 70 ? 1900 + yy : 2000 + yy; }
    d.month = bcd_swap(b[o + 1]); d.day = bcd_swap(b[o + 2]);
    d.hour = bcd_swap(b[o + 3]); d.minute = bcd_swap(b[o + 4]); d.second = bcd_swap(b[o + 5]);
    uint8_t tz = b[o + 6];
    int q = (tz & 0x07) * 10 + (tz >> 4);
    d.tz_quarters = (tz & 0x08) ? -q : q;
    o += 7;
    uint8_t udl = b[o++];
    // Grupo de codificacao (23.038 sec. 4): 00xx = geral, F = dados/classe
    uint8_t alpha = 0;
    if ((dcs & 0xC0) == 0x00) alpha = (dcs >> 2) & 3;
    else if ((dcs & 0xF0) == 0xF0) alpha = (dcs & 0x04) ? 1 : 0;
    else if ((dcs & 0xF0) == 0xE0) alpha = 2;
    d.coding = alpha == 2 ? Coding::UCS2 : alpha == 1 ? Coding::DATA8 : Coding::GSM7;
    const uint8_t* ud = b + o;
    size_t ud_bytes = n - o;
    size_t udh_len = 0;
    if (udhi && ud_bytes) {
        udh_len = static_cast<size_t>(ud[0]) + 1;
        if (udh_len > ud_bytes) return false;
        for (size_t i = 1; i + 1 < udh_len;) {
            uint8_t iei = ud[i], l = ud[i + 1];
            if (i + 2 + l > udh_len) break;
            if (iei == 0x00 && l == 3) { d.ref = ud[i + 2]; d.total = ud[i + 3]; d.seq = ud[i + 4]; }
            if (iei == 0x08 && l == 4) { d.ref = static_cast<uint16_t>(ud[i + 2] << 8 | ud[i + 3]); d.total = ud[i + 4]; d.seq = ud[i + 5]; }
            i += 2 + l;
        }
    }
    size_t to = 0;
    d.text[0] = 0;
    if (d.coding == Coding::GSM7) {
        uint32_t fill = udh_len ? static_cast<uint32_t>((7 - (udh_len * 8) % 7) % 7) : 0;
        size_t skip_sept = udh_len ? (udh_len * 8 + fill) / 7 : 0;
        if (udl < skip_sept) return false;
        size_t ns = udl - skip_sept;
        uint8_t sept[160];
        if (ns > sizeof(sept)) return false;
        size_t got = unpack7(ud + udh_len, ud_bytes - udh_len, ns, sept, fill);
        for (size_t i = 0; i < got; ++i) {
            uint32_t cp;
            if (sept[i] == 0x1B && i + 1 < got) {
                cp = 0xA0;
                for (const Ext& e : GSM7_EXT) if (e.s == sept[i + 1]) cp = e.cp;
                ++i;
            } else cp = GSM7[sept[i]];
            to = utf8_put(cp, d.text, sizeof(d.text), to);
        }
    } else if (d.coding == Coding::UCS2) {
        size_t bytes = udl;
        if (bytes > ud_bytes) bytes = ud_bytes;
        for (size_t i = udh_len; i + 1 < bytes; i += 2) {
            uint32_t u = static_cast<uint32_t>(ud[i] << 8 | ud[i + 1]);
            if (u >= 0xD800 && u < 0xDC00 && i + 3 < bytes) {
                uint32_t lo = static_cast<uint32_t>(ud[i + 2] << 8 | ud[i + 3]);
                if (lo >= 0xDC00 && lo < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
            }
            to = utf8_put(u, d.text, sizeof(d.text), to);
        }
    } else {
        kstd::strcpy_safe(d.text, "[dados binarios]", sizeof(d.text));
    }
    return true;
}

// ---------------------------------------------------------------- remontagem
// Junta partes de SMS concatenados (ate 8 conversas pendentes, 16 partes cada).
class Reassembler {
public:
    static constexpr int SLOTS = 8, MAXP = 16;
    // Retorna true quando a mensagem ficou completa (texto em out).
    bool add(const Deliver& d, char* out, size_t cap, uint64_t now_s) {
        if (!d.total || d.total == 1) { kstd::strcpy_safe(out, d.text, cap); return true; }
        if (d.total > MAXP || !d.seq || d.seq > d.total) return false;
        Slot* s = find(d.from, d.ref, d.total, now_s);
        if (!s) return false;
        Part& p = s->parts[d.seq - 1];
        if (!p.have) { kstd::strcpy_safe(p.text, d.text, sizeof(p.text)); p.have = true; ++s->have; }
        s->t = now_s;
        if (s->have < s->total) return false;
        out[0] = 0;
        for (int i = 0; i < s->total; ++i) kstd::strcat_safe(out, s->parts[i].text, cap);
        *s = Slot{};
        return true;
    }
    int pending() const { int n = 0; for (const Slot& s : slots_) n += s.used; return n; }
    // Descarta conversas incompletas ha mais de `ttl` segundos.
    void expire(uint64_t now_s, uint64_t ttl = 24 * 3600) { for (Slot& s : slots_) if (s.used && now_s - s.t > ttl) s = Slot{}; }
private:
    struct Part { bool have = false; char text[700]{}; };
    struct Slot { bool used = false; char from[40]{}; uint16_t ref = 0; uint8_t total = 0, have = 0; uint64_t t = 0; Part parts[MAXP]{}; };
    Slot* find(const char* from, uint16_t ref, uint8_t total, uint64_t now_s) {
        for (Slot& s : slots_) if (s.used && s.ref == ref && s.total == total && kstd::streq(s.from, from)) return &s;
        Slot* best = nullptr;
        for (Slot& s : slots_) if (!s.used) { best = &s; break; }
        if (!best) { best = &slots_[0]; for (Slot& s : slots_) if (s.t < best->t) best = &s; }
        *best = Slot{};
        best->used = true; best->ref = ref; best->total = total; best->t = now_s;
        kstd::strcpy_safe(best->from, from, sizeof(best->from));
        return best;
    }
    Slot slots_[SLOTS]{};
};

} // namespace sms
