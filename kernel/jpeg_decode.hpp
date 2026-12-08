#pragma once
// JPEG (ITU-T T.81 / JFIF / Exif) — leitor.
//
// Suporta: Huffman baseline e estendido (SOF0/SOF1) e progressivo (SOF2,
// inclusive refinamento por aproximacao sucessiva), 8 bits, 1 componente
// (cinza) ou 3 (YCbCr; RGB quando o marcador Adobe pede), qualquer
// subamostragem 1..4, intervalos de reinicio (DRI/RSTn), tabelas de
// quantizacao de 8 e 16 bits e orientacao Exif (1..8).
// Nao suporta: aritmetico, sem perdas, hierarquico, 12 bits e CMYK.
//
// Seguranca: toda leitura confere o tamanho do buffer; dimensoes (ate
// 40 MP), fatores de amostragem e tabelas de Huffman sao validados antes de
// alocar; um fluxo corrompido termina com erro ou com o que deu para ler,
// nunca lendo ou escrevendo fora dos buffers.
#include "kmath.hpp"

namespace img {
namespace jpg {

constexpr uint8_t ZZ[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                            41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                            30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct Huff {                 // agregado sem inicializadores: vive no heap (kmalloc + memset)
    bool    ok;
    uint8_t look_len[512];
    uint8_t look_sym[512];
    int32_t maxcode[18];
    int32_t valoff[18];
    uint8_t vals[256];
};

inline bool build_huff(Huff& h, const uint8_t counts[16], const uint8_t* vals, int nvals) {
    int total = 0;
    for (int i = 0; i < 16; ++i) total += counts[i];
    if (total > 256 || total != nvals) return false;
    for (int i = 0; i < nvals; ++i) h.vals[i] = vals[i];
    int32_t code = 0, k = 0;
    for (int l = 1; l <= 16; ++l) {
        h.valoff[l] = k - code;
        if (counts[l - 1]) { code += counts[l - 1]; k += counts[l - 1]; h.maxcode[l] = code - 1; }
        else h.maxcode[l] = -1;
        if (code > (1 << l)) return false;                    // mais codigos do que cabem no comprimento
        code <<= 1;
    }
    h.maxcode[17] = 0x7FFFFFFF;
    for (int i = 0; i < 512; ++i) { h.look_len[i] = 0; h.look_sym[i] = 0; }
    code = 0; k = 0;
    for (int l = 1; l <= 9; ++l) {
        for (int i = 0; i < counts[l - 1]; ++i, ++k, ++code) {
            int shift = 9 - l;
            for (int j = 0; j < (1 << shift); ++j) {
                int idx = (code << shift) | j;
                h.look_len[idx] = static_cast<uint8_t>(l);
                h.look_sym[idx] = vals[k];
            }
        }
        code <<= 1;
    }
    h.ok = true;
    return true;
}

// Leitor de bits do fluxo entropico (remove o 0x00 apos 0xFF; para nos marcadores).
struct Bits {
    const uint8_t* d = nullptr;
    size_t   n = 0, pos = 0;
    uint32_t buf = 0;
    int      cnt = 0;
    bool     hit = false;   // encontrou um marcador: o resto e preenchido com zeros
    void fill() {
        while (cnt <= 24) {
            uint32_t b = 0;
            if (!hit && pos < n) {
                if (d[pos] == 0xFF) {
                    if (pos + 1 < n && d[pos + 1] == 0x00) { b = 0xFF; pos += 2; }
                    else if (pos + 1 < n && d[pos + 1] == 0xFF) { ++pos; continue; }   // bytes de preenchimento
                    else hit = true;
                } else b = d[pos++];
            }
            buf |= b << (24 - cnt);
            cnt += 8;
        }
    }
    uint32_t peek(int k) { fill(); return buf >> (32 - k); }
    void skip(int k) { buf <<= k; cnt -= k; }
    uint32_t get(int k) { if (k <= 0) return 0; uint32_t v = peek(k); skip(k); return v; }
    static int extend(uint32_t v, int s) { return s == 0 ? 0 : (v < (1u << (s - 1)) ? static_cast<int>(v) - (1 << s) + 1 : static_cast<int>(v)); }
    int decode(const Huff& h) {
        uint32_t p = peek(16);
        uint32_t idx = p >> 7;
        if (h.look_len[idx]) { skip(h.look_len[idx]); return h.look_sym[idx]; }
        for (int l = 10; l <= 16; ++l) {
            int32_t code = static_cast<int32_t>(p >> (16 - l));
            if (code <= h.maxcode[l]) {
                skip(l);
                int32_t vi = code + h.valoff[l];
                return (vi >= 0 && vi < 256) ? h.vals[vi] : -1;
            }
        }
        return -1;
    }
    // Fim de um intervalo de reinicio: descarta os bits e consome o RSTn.
    void restart() {
        buf = 0; cnt = 0; hit = false;
        while (pos + 1 < n) {
            if (d[pos] == 0xFF && d[pos + 1] >= 0xD0 && d[pos + 1] <= 0xD7) { pos += 2; return; }
            if (d[pos] == 0xFF && d[pos + 1] != 0x00 && d[pos + 1] != 0xFF) return;   // outro marcador
            ++pos;
        }
    }
};

struct Comp {
    int      id = 0, h = 1, v = 1, tq = 0, td = 0, ta = 0;
    int      bw = 0, bh = 0;       // blocos na grade (com sobra ate o fim da MCU)
    int      cbw = 0, cbh = 0;     // blocos de fato cobertos pela imagem (varreduras nao intercaladas)
    int      dc = 0;
    int16_t* coef = nullptr;
    uint8_t* pix = nullptr;        // bw*8 x bh*8
};

class Decoder {
public:
    const char* error = nullptr;
    ~Decoder() { release(); if (tabs_) kfree(tabs_); tabs_ = nullptr; }
    bool decode(const uint8_t* d, size_t n, Image& im) {
        if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return fail("nao e JPEG");
        // 8 tabelas de Huffman (~11 KiB) no heap, para nao pesar na pilha do kernel
        tabs_ = static_cast<Huff*>(kmalloc(sizeof(Huff) * 8));
        if (!tabs_) return fail("memoria insuficiente");
        memset(tabs_, 0, sizeof(Huff) * 8);
        size_t p = 2;
        bool frame = false, done_scan = false;
        while (p + 4 <= n) {
            if (d[p] != 0xFF) { ++p; continue; }
            uint8_t m = d[p + 1];
            if (m == 0xFF) { ++p; continue; }
            p += 2;
            if (m == 0xD9) break;                                  // EOI
            if (m >= 0xD0 && m <= 0xD7) continue;                  // RST solto
            if (p + 2 > n) break;
            size_t len = (static_cast<size_t>(d[p]) << 8) | d[p + 1];
            if (len < 2 || p + len > n) return fail("segmento truncado");
            const uint8_t* s = d + p + 2;
            size_t sl = len - 2;
            switch (m) {
                case 0xC0: case 0xC1: case 0xC2:
                    if (frame) return fail("dois quadros");
                    if (!parse_sof(s, sl, m == 0xC2)) return false;
                    frame = true;
                    break;
                case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
                    return fail("JPEG aritmetico, sem perdas ou hierarquico nao suportado");
                case 0xC4: if (!parse_dht(s, sl)) return false; break;
                case 0xDB: if (!parse_dqt(s, sl)) return false; break;
                case 0xDD: if (sl < 2) return fail("DRI invalido"); restart_ = (s[0] << 8) | s[1]; break;
                case 0xE1: parse_exif(s, sl); break;
                case 0xEE: if (sl >= 12 && s[0] == 'A' && s[1] == 'd' && s[2] == 'o' && s[3] == 'b' && s[4] == 'e') { adobe_ = true; transform_ = s[11]; } break;
                case 0xDA: {
                    if (!frame) return fail("varredura antes do quadro");
                    size_t used = 0;
                    if (!scan(s, sl, d + p + len, n - (p + len), used)) return false;
                    done_scan = true;
                    p += len + used;
                    continue;
                }
                default: break;                                    // APPn, COM etc.
            }
            p += len;
        }
        if (!frame || !done_scan) return fail("JPEG sem dados de imagem");
        return finish(im);
    }
    int orientation() const { return orient_; }

private:
    Comp     c_[3];
    int      nc_ = 0, w_ = 0, h_ = 0, hmax_ = 1, vmax_ = 1, mcux_ = 0, mcuy_ = 0;
    bool     progressive_ = false, adobe_ = false;
    int      transform_ = 1, restart_ = 0, orient_ = 1, eobrun_ = 0;
    uint16_t q_[4][64] = {};
    bool     qok_[4] = {};
    Huff*    tabs_ = nullptr;
    Huff&    dc(int i) { return tabs_[i & 3]; }
    Huff&    ac(int i) { return tabs_[4 + (i & 3)]; }

    bool fail(const char* e) { error = e; return false; }
    void release() { for (Comp& c : c_) { if (c.coef) kfree(c.coef); if (c.pix) kfree(c.pix); c.coef = nullptr; c.pix = nullptr; } }

    bool parse_sof(const uint8_t* s, size_t n, bool prog) {
        if (n < 6) return fail("SOF curto");
        if (s[0] != 8) return fail("JPEG de 12 bits nao suportado");
        h_ = (s[1] << 8) | s[2]; w_ = (s[3] << 8) | s[4]; nc_ = s[5];
        progressive_ = prog;
        if (w_ <= 0 || h_ <= 0 || !dims_valid(static_cast<uint64_t>(w_), static_cast<uint64_t>(h_))) return fail("dimensoes invalidas ou grandes demais");
        if (nc_ == 4) return fail("JPEG CMYK nao suportado");
        if (nc_ != 1 && nc_ != 3) return fail("numero de componentes invalido");
        if (n < 6 + static_cast<size_t>(nc_) * 3) return fail("SOF curto");
        hmax_ = vmax_ = 1;
        for (int i = 0; i < nc_; ++i) {
            Comp& c = c_[i];
            c.id = s[6 + i * 3]; c.h = s[7 + i * 3] >> 4; c.v = s[7 + i * 3] & 15; c.tq = s[8 + i * 3];
            if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.tq > 3) return fail("amostragem ou tabela invalida");
            if (c.h > hmax_) hmax_ = c.h;
            if (c.v > vmax_) vmax_ = c.v;
        }
        if (nc_ == 1) { c_[0].h = c_[0].v = 1; hmax_ = vmax_ = 1; }   // cinza: a grade e de um bloco
        mcux_ = (w_ + 8 * hmax_ - 1) / (8 * hmax_);
        mcuy_ = (h_ + 8 * vmax_ - 1) / (8 * vmax_);
        for (int i = 0; i < nc_; ++i) {
            Comp& c = c_[i];
            c.bw = mcux_ * c.h; c.bh = mcuy_ * c.v;
            int cw = (w_ * c.h + hmax_ - 1) / hmax_, ch = (h_ * c.v + vmax_ - 1) / vmax_;
            c.cbw = (cw + 7) / 8; c.cbh = (ch + 7) / 8;
            size_t blocks = static_cast<size_t>(c.bw) * static_cast<size_t>(c.bh);
            c.coef = static_cast<int16_t*>(kmalloc(blocks * 64 * sizeof(int16_t)));
            if (!c.coef) return fail("memoria insuficiente");
            memset(c.coef, 0, blocks * 64 * sizeof(int16_t));
        }
        return true;
    }
    bool parse_dqt(const uint8_t* s, size_t n) {
        size_t p = 0;
        while (p < n) {
            int pq = s[p] >> 4, tq = s[p] & 15;
            ++p;
            if (tq > 3 || pq > 1) return fail("DQT invalido");
            size_t need = pq ? 128 : 64;
            if (p + need > n) return fail("DQT truncado");
            for (int k = 0; k < 64; ++k) {
                uint16_t v = pq ? static_cast<uint16_t>((s[p + 2 * k] << 8) | s[p + 2 * k + 1]) : s[p + k];
                q_[tq][ZZ[k]] = v ? v : 1;
            }
            qok_[tq] = true;
            p += need;
        }
        return true;
    }
    bool parse_dht(const uint8_t* s, size_t n) {
        size_t p = 0;
        while (p < n) {
            if (p + 17 > n) return fail("DHT truncado");
            int tc = s[p] >> 4, th = s[p] & 15;
            if (tc > 1 || th > 3) return fail("DHT invalido");
            const uint8_t* counts = s + p + 1;
            int total = 0;
            for (int i = 0; i < 16; ++i) total += counts[i];
            if (p + 17 + static_cast<size_t>(total) > n) return fail("DHT truncado");
            Huff& h = tc ? ac(th) : dc(th);
            if (!build_huff(h, counts, s + p + 17, total)) return fail("tabela de Huffman invalida");
            p += 17 + static_cast<size_t>(total);
        }
        return true;
    }
    // Orientacao Exif (tag 0x0112 no IFD0).
    void parse_exif(const uint8_t* s, size_t n) {
        if (n < 14 || s[0] != 'E' || s[1] != 'x' || s[2] != 'i' || s[3] != 'f' || s[4] != 0 || s[5] != 0) return;
        const uint8_t* t = s + 6;
        size_t tn = n - 6;
        bool le = t[0] == 'I' && t[1] == 'I';
        if (!le && !(t[0] == 'M' && t[1] == 'M')) return;
        auto u16 = [&](size_t o) -> uint32_t { return o + 2 > tn ? 0 : (le ? (t[o] | (t[o + 1] << 8)) : ((t[o] << 8) | t[o + 1])); };
        auto u32 = [&](size_t o) -> uint32_t {
            if (o + 4 > tn) return 0;
            return le ? (t[o] | (t[o + 1] << 8) | (t[o + 2] << 16) | (static_cast<uint32_t>(t[o + 3]) << 24))
                      : ((static_cast<uint32_t>(t[o]) << 24) | (t[o + 1] << 16) | (t[o + 2] << 8) | t[o + 3]);
        };
        size_t ifd = u32(4);
        if (ifd + 2 > tn) return;
        uint32_t cnt = u16(ifd);
        for (uint32_t i = 0; i < cnt && i < 256; ++i) {
            size_t e = ifd + 2 + static_cast<size_t>(i) * 12;
            if (e + 12 > tn) return;
            if (u16(e) == 0x0112) { uint32_t v = u16(e + 8); if (v >= 1 && v <= 8) orient_ = static_cast<int>(v); return; }
        }
    }

    bool block_baseline(Comp& c, int16_t* blk, Bits& b) {
        const Huff& hd = dc(c.td);
        const Huff& ha = ac(c.ta);
        int t = b.decode(hd);
        if (t < 0 || t > 11) return fail("codigo DC invalido");
        c.dc = kstd::clamp_i32(c.dc + Bits::extend(b.get(t), t), -32768, 32767);   // arquivo hostil nao estoura
        blk[0] = static_cast<int16_t>(c.dc);
        for (int k = 1; k < 64;) {
            int rs = b.decode(ha);
            if (rs < 0) return fail("codigo AC invalido");
            int r = rs >> 4, sz = rs & 15;
            if (sz == 0) {
                if (r != 15) break;                                // fim do bloco
                k += 16;
                continue;
            }
            k += r;
            if (k > 63) return fail("bloco corrompido");
            blk[ZZ[k]] = static_cast<int16_t>(Bits::extend(b.get(sz), sz));
            ++k;
        }
        return true;
    }
    bool block_dc_prog(Comp& c, int16_t* blk, Bits& b, int ah, int al) {
        if (ah == 0) {
            int t = b.decode(dc(c.td));
            if (t < 0 || t > 11) return fail("codigo DC invalido");
            c.dc = kstd::clamp_i32(c.dc + Bits::extend(b.get(t), t), -32768, 32767);
            blk[0] = static_cast<int16_t>(c.dc * (1 << al));
        } else if (b.get(1)) {
            blk[0] = static_cast<int16_t>(blk[0] | (1 << al));
        }
        return true;
    }
    bool block_ac_prog(Comp& c, int16_t* blk, Bits& b, int ss, int se, int ah, int al) {
        const Huff& ha = ac(c.ta);
        if (ah == 0) {
            if (eobrun_ > 0) { --eobrun_; return true; }
            for (int k = ss; k <= se;) {
                int rs = b.decode(ha);
                if (rs < 0) return fail("codigo AC invalido");
                int r = rs >> 4, sz = rs & 15;
                if (sz == 0) {
                    if (r < 15) { eobrun_ = (1 << r) - 1; if (r) eobrun_ += static_cast<int>(b.get(r)); break; }
                    k += 16;
                    continue;
                }
                k += r;
                if (k > se) return fail("bloco corrompido");
                blk[ZZ[k]] = static_cast<int16_t>(Bits::extend(b.get(sz), sz) * (1 << al));
                ++k;
            }
            return true;
        }
        // refinamento (aproximacao sucessiva)
        int16_t bit = static_cast<int16_t>(1 << al);
        if (eobrun_ > 0) {
            --eobrun_;
            for (int k = ss; k <= se; ++k) {
                int16_t& v = blk[ZZ[k]];
                if (v != 0 && b.get(1) && (v & bit) == 0) v = static_cast<int16_t>(v > 0 ? v + bit : v - bit);
            }
            return true;
        }
        int k = ss;
        while (k <= se) {
            int rs = b.decode(ha);
            if (rs < 0) return fail("codigo AC invalido");
            int r = rs >> 4, sz = rs & 15;
            int val = 0;
            if (sz == 0) {
                if (r < 15) { eobrun_ = (1 << r) - 1; if (r) eobrun_ += static_cast<int>(b.get(r)); r = 64; }
            } else {
                if (sz != 1) return fail("refinamento invalido");
                val = b.get(1) ? bit : -bit;
            }
            while (k <= se) {
                int16_t& v = blk[ZZ[k++]];
                if (v != 0) {
                    if (b.get(1) && (v & bit) == 0) v = static_cast<int16_t>(v > 0 ? v + bit : v - bit);
                } else {
                    if (r == 0) { v = static_cast<int16_t>(val); break; }
                    --r;
                }
            }
        }
        return true;
    }

    bool scan(const uint8_t* s, size_t n, const uint8_t* data, size_t dn, size_t& used) {
        if (n < 1) return fail("SOS curto");
        int ns = s[0];
        if (ns < 1 || ns > nc_ || n < 1 + static_cast<size_t>(ns) * 2 + 3) return fail("SOS invalido");
        int idx[4];
        for (int i = 0; i < ns; ++i) {
            int id = s[1 + i * 2], tables = s[2 + i * 2];
            idx[i] = -1;
            for (int k = 0; k < nc_; ++k) if (c_[k].id == id) idx[i] = k;
            if (idx[i] < 0) return fail("componente desconhecido");
            c_[idx[i]].td = tables >> 4; c_[idx[i]].ta = tables & 15;
            if (c_[idx[i]].td > 3 || c_[idx[i]].ta > 3) return fail("tabela invalida");
        }
        int ss = s[1 + ns * 2], se = s[2 + ns * 2], ah = s[3 + ns * 2] >> 4, al = s[3 + ns * 2] & 15;
        if (progressive_) {
            if (ss > se || se > 63 || al > 13 || (ss == 0 && se != 0) || (ss > 0 && ns != 1)) return fail("varredura progressiva invalida");
        } else {
            ss = 0; se = 63; ah = al = 0;
        }
        for (int i = 0; i < ns; ++i) {
            const Comp& c = c_[idx[i]];
            bool need_dc = ss == 0 && ah == 0, need_ac = se > 0;
            if ((need_dc && !dc(c.td).ok) || (need_ac && !ac(c.ta).ok)) return fail("tabela de Huffman ausente");
        }
        if (ns > 1) {
            int blocks = 0;
            for (int i = 0; i < ns; ++i) blocks += c_[idx[i]].h * c_[idx[i]].v;
            if (blocks > 10) return fail("MCU grande demais");
        }
        Bits b;
        b.d = data; b.n = dn;
        for (Comp& c : c_) c.dc = 0;
        eobrun_ = 0;
        auto one = [&](Comp& c, int bx, int by) -> bool {
            int16_t* blk = c.coef + (static_cast<size_t>(by) * static_cast<size_t>(c.bw) + static_cast<size_t>(bx)) * 64;
            if (!progressive_) return block_baseline(c, blk, b);
            if (ss == 0) return block_dc_prog(c, blk, b, ah, al);
            return block_ac_prog(c, blk, b, ss, se, ah, al);
        };
        int todo = restart_;
        auto restart_point = [&]() {
            if (!restart_) return;
            if (--todo > 0) return;
            todo = restart_;
            b.restart();
            for (Comp& c : c_) c.dc = 0;
            eobrun_ = 0;
        };
        bool ok = true;
        if (ns == 1) {
            Comp& c = c_[idx[0]];
            for (int by = 0; by < c.cbh && ok; ++by)
                for (int bx = 0; bx < c.cbw && ok; ++bx) {
                    ok = one(c, bx, by);
                    if (ok && !(by == c.cbh - 1 && bx == c.cbw - 1)) restart_point();
                }
        } else {
            for (int my = 0; my < mcuy_ && ok; ++my)
                for (int mx = 0; mx < mcux_ && ok; ++mx) {
                    for (int i = 0; i < ns && ok; ++i) {
                        Comp& c = c_[idx[i]];
                        for (int v = 0; v < c.v && ok; ++v)
                            for (int h = 0; h < c.h && ok; ++h) ok = one(c, mx * c.h + h, my * c.v + v);
                    }
                    if (ok && !(my == mcuy_ - 1 && mx == mcux_ - 1)) restart_point();
                }
        }
        // posicao do proximo marcador (fim desta varredura)
        size_t p = b.pos;
        while (p + 1 < dn && !(data[p] == 0xFF && data[p + 1] != 0x00 && !(data[p + 1] >= 0xD0 && data[p + 1] <= 0xD7) && data[p + 1] != 0xFF)) ++p;
        used = p;
        if (!ok) {
            if (!progressive_) return false;
            error = nullptr;                                       // progressivo: mostra o que ja chegou
        }
        return true;
    }

    bool finish(Image& im) {
        // IDCT (ponto flutuante, separavel) de cada bloco -> plano do componente
        float cs[8][8];
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x) cs[u][x] = static_cast<float>(0.5 * (u == 0 ? 0.70710678118654752 : 1.0) * kmath::cos((2 * x + 1) * u * kmath::PI / 16.0));
        for (int ci = 0; ci < nc_; ++ci) {
            Comp& c = c_[ci];
            if (!qok_[c.tq]) return fail("tabela de quantizacao ausente");
            const uint16_t* q = q_[c.tq];
            size_t pw = static_cast<size_t>(c.bw) * 8;
            c.pix = static_cast<uint8_t*>(kmalloc(pw * static_cast<size_t>(c.bh) * 8));
            if (!c.pix) return fail("memoria insuficiente");
            for (int by = 0; by < c.bh; ++by)
                for (int bx = 0; bx < c.bw; ++bx) {
                    const int16_t* blk = c.coef + (static_cast<size_t>(by) * static_cast<size_t>(c.bw) + static_cast<size_t>(bx)) * 64;
                    uint8_t* out = c.pix + static_cast<size_t>(by) * 8 * pw + static_cast<size_t>(bx) * 8;
                    bool flat = true;
                    for (int k = 1; k < 64 && flat; ++k) flat = blk[k] == 0;
                    auto clamp_u8f = [](float x) -> uint8_t {
                        if (!(x == x) || x <= 0.0f) return 0;
                        if (x >= 255.0f) return 255;
                        return static_cast<uint8_t>(x);
                    };
                    if (flat) {
                        float fv = static_cast<float>(static_cast<int32_t>(blk[0]) * static_cast<int32_t>(q[0])) * 0.125f + 128.5f;
                        uint8_t pv = clamp_u8f(fv);
                        for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) out[static_cast<size_t>(y) * pw + static_cast<size_t>(x)] = pv;
                        continue;
                    }
                    float F[64], T[64];
                    for (int k = 0; k < 64; ++k) F[k] = static_cast<float>(static_cast<int32_t>(blk[k]) * static_cast<int32_t>(q[k]));
                    for (int v = 0; v < 8; ++v)                     // linhas: u -> x
                        for (int x = 0; x < 8; ++x) {
                            float sum = 0;
                            for (int u = 0; u < 8; ++u) sum += cs[u][x] * F[v * 8 + u];
                            T[v * 8 + x] = sum;
                        }
                    for (int x = 0; x < 8; ++x)                     // colunas: v -> y
                        for (int y = 0; y < 8; ++y) {
                            float sum = 0;
                            for (int v = 0; v < 8; ++v) sum += cs[v][y] * T[v * 8 + x];
                            out[static_cast<size_t>(y) * pw + static_cast<size_t>(x)] = clamp_u8f(sum + 128.5f);
                        }
                }
            kfree(c.coef);
            c.coef = nullptr;
        }
        // reamostragem (bilinear centrada = "fancy upsampling") e conversao de cor
        bool rotate = orient_ >= 5;
        int ow = rotate ? h_ : w_, oh = rotate ? w_ : h_;
        if (!alloc(im, ow, oh, &error)) return false;
        bool rgb = nc_ == 3 && ((adobe_ && transform_ == 0) || (c_[0].id == 'R' && c_[1].id == 'G' && c_[2].id == 'B'));
        for (int y = 0; y < h_; ++y)
            for (int x = 0; x < w_; ++x) {
                float v[3];
                for (int ci = 0; ci < nc_; ++ci) {
                    const Comp& c = c_[ci];
                    size_t pw = static_cast<size_t>(c.bw) * 8;
                    int cw = (w_ * c.h + hmax_ - 1) / hmax_, ch = (h_ * c.v + vmax_ - 1) / vmax_;
                    if (c.h == hmax_ && c.v == vmax_) { v[ci] = c.pix[static_cast<size_t>(y) * pw + static_cast<size_t>(x)]; continue; }
                    float fx = (static_cast<float>(x) + 0.5f) * static_cast<float>(c.h) / static_cast<float>(hmax_) - 0.5f;
                    float fy = (static_cast<float>(y) + 0.5f) * static_cast<float>(c.v) / static_cast<float>(vmax_) - 0.5f;
                    if (fx < 0) fx = 0;
                    if (fy < 0) fy = 0;
                    if (fx > static_cast<float>(cw - 1)) fx = static_cast<float>(cw - 1);
                    if (fy > static_cast<float>(ch - 1)) fy = static_cast<float>(ch - 1);
                    int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
                    int x1 = x0 + 1 < cw ? x0 + 1 : x0, y1 = y0 + 1 < ch ? y0 + 1 : y0;
                    float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
                    auto at = [&](int xx, int yy) { return static_cast<float>(c.pix[static_cast<size_t>(yy) * pw + static_cast<size_t>(xx)]); };
                    float a = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx, b = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
                    v[ci] = a + (b - a) * ty;
                }
                int r, g, bb;
                if (nc_ == 1) { r = g = bb = static_cast<int>(v[0] + 0.5f); }
                else if (rgb) { r = static_cast<int>(v[0] + 0.5f); g = static_cast<int>(v[1] + 0.5f); bb = static_cast<int>(v[2] + 0.5f); }
                else {
                    float Y = v[0], cb = v[1] - 128.0f, cr = v[2] - 128.0f;
                    r = static_cast<int>(Y + 1.402f * cr + 0.5f);
                    g = static_cast<int>(Y - 0.344136f * cb - 0.714136f * cr + 0.5f);
                    bb = static_cast<int>(Y + 1.772f * cb + 0.5f);
                }
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bb = bb < 0 ? 0 : bb > 255 ? 255 : bb;
                // orientacao Exif: posicao de saida
                int ox = x, oy = y;
                switch (orient_) {
                    case 2: ox = w_ - 1 - x; break;
                    case 3: ox = w_ - 1 - x; oy = h_ - 1 - y; break;
                    case 4: oy = h_ - 1 - y; break;
                    case 5: ox = y; oy = x; break;
                    case 6: ox = h_ - 1 - y; oy = x; break;
                    case 7: ox = h_ - 1 - y; oy = w_ - 1 - x; break;
                    case 8: ox = y; oy = w_ - 1 - x; break;
                    default: break;
                }
                im.px[static_cast<size_t>(oy) * static_cast<size_t>(ow) + static_cast<size_t>(ox)] =
                    0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(bb);
            }
        im.has_alpha = false;
        release();
        return true;
    }
};

} // namespace jpg

inline bool decode_jpeg(const uint8_t* d, size_t n, Image& im, const char** err) {
    jpg::Decoder dec;
    if (dec.decode(d, n, im)) return true;
    im.release();
    if (err) *err = dec.error ? dec.error : "JPEG invalido";
    return false;
}

} // namespace img

