#pragma once
// Codificador FLAC do GiraOS (sem perdas): blocos de 4096 amostras, 16 bits, mono ou
// estereo, preditores fixos de ordem 0 a 4, codigo de Rice particionado (ordem 0 a 8,
// parametro otimo por particao) e descorrelacao estereo (L/R, L/S, R/S ou M/S, a que
// gastar menos bits). CRC-8 do cabecalho e CRC-16 do quadro conforme a especificacao.
// Usado pelo Revela para o audio do MP4 (caixa fLaC/dfLa) e para exportar .flac.
#include "../heap.hpp"

namespace flac {

struct Bits {
    kbuf* out = nullptr;
    uint64_t acc = 0;
    int nb = 0;
    void put(uint32_t v, int n) {
        if (n <= 0) return;
        if (n > 32) { put(0, n - 32); n = 32; }
        uint64_t mask = n >= 32 ? 0xFFFFFFFFull : ((1ull << n) - 1);
        acc = (acc << n) | (v & mask);
        nb += n;
        while (nb >= 8) { nb -= 8; uint8_t b = static_cast<uint8_t>(acc >> nb); out->append(&b, 1); }
        acc &= nb ? ((1ull << nb) - 1) : 0;
    }
    void sput(int32_t v, int n) { put(static_cast<uint32_t>(v), n); }
    void unary(uint32_t q) { while (q >= 32) { put(0, 32); q -= 32; } put(1, static_cast<int>(q) + 1); }
    void align() { if (nb) put(0, 8 - nb); }
};

inline uint8_t crc8(const uint8_t* d, size_t n) {
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) { c ^= d[i]; for (int k = 0; k < 8; ++k) c = static_cast<uint8_t>((c & 0x80) ? (c << 1) ^ 0x07 : c << 1); }
    return c;
}
inline uint16_t crc16(const uint8_t* d, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) { c ^= static_cast<uint16_t>(d[i] << 8); for (int k = 0; k < 8; ++k) c = static_cast<uint16_t>((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1); }
    return c;
}

class Encoder {
public:
    static constexpr int BLOCK = 4096;
    uint32_t rate = 0, channels = 0;
    uint64_t total = 0;
    uint32_t frames = 0, min_frame = 0, max_frame = 0;

    ~Encoder() { release(); }
    void release() { if (buf_) kfree(buf_); buf_ = nullptr; }
    bool begin(uint32_t r, uint32_t ch) {
        release();
        if (ch < 1 || ch > 2 || r == 0 || r > 655350) return false;
        rate = r; channels = ch; total = 0; frames = 0; min_frame = 0xFFFFFF; max_frame = 0;
        // 4 canais de trabalho (L, R, M, S) + residuo
        buf_ = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * BLOCK * 5));
        return buf_ != nullptr;
    }
    // Bloco STREAMINFO (com cabecalho de metadado). last: e o ultimo bloco de metadados.
    void streaminfo(kbuf& out, bool last = true) const {
        uint8_t h[4] = {static_cast<uint8_t>(last ? 0x80 : 0x00), 0, 0, 34};
        out.append(h, 4);
        kbuf tmp;
        Bits b;
        b.out = &tmp;
        b.put(BLOCK, 16); b.put(BLOCK, 16);
        b.put(frames ? min_frame : 0, 24); b.put(max_frame, 24);
        b.put(rate, 20); b.put(channels - 1, 3); b.put(15, 5);
        b.put(static_cast<uint32_t>(total >> 32) & 15u, 4); b.put(static_cast<uint32_t>(total), 32);
        for (int i = 0; i < 4; ++i) b.put(0, 32);        // MD5 desconhecido (permitido)
        out.append(tmp.data, tmp.size);
        tmp.release();
    }
    // Arquivo .flac completo de cabecalho (antes dos quadros)
    void file_header(kbuf& out) const { out.append("fLaC", 4); streaminfo(out, true); }
    // Codifica n quadros PCM intercalados (n <= BLOCK) num quadro FLAC
    bool frame(const int16_t* pcm, int n, kbuf& out) {
        if (!buf_ || n <= 0 || n > BLOCK) return false;
        int32_t* L = buf_;
        int32_t* R = buf_ + BLOCK;
        int32_t* M = buf_ + BLOCK * 2;
        int32_t* S = buf_ + BLOCK * 3;
        res_ = buf_ + BLOCK * 4;
        for (int i = 0; i < n; ++i) {
            L[i] = pcm[i * static_cast<int>(channels)];
            R[i] = channels == 2 ? pcm[i * 2 + 1] : 0;
            M[i] = (L[i] + R[i]) >> 1;
            S[i] = L[i] - R[i];
        }
        int assign = 0;                                  // 0..1 canais independentes; 8 L/S; 9 R/S; 10 M/S
        if (channels == 2) {
            uint64_t cl = estimate(L, n), cr = estimate(R, n), cm = estimate(M, n), cs = estimate(S, n);
            uint64_t best = cl + cr;
            assign = 1;
            if (cl + cs < best) { best = cl + cs; assign = 8; }
            if (cr + cs < best) { best = cr + cs; assign = 9; }
            if (cm + cs < best) { best = cm + cs; assign = 10; }
        }
        size_t start = out.size;
        Bits b;
        b.out = &out;
        b.put(0x3FFE, 14); b.put(0, 1); b.put(0, 1);    // sincronia, reservado, bloco fixo
        int bs_code = n == BLOCK ? 12 : 7;
        int sr_code = rate == 44100 ? 9 : rate == 48000 ? 10 : rate == 32000 ? 8 : rate == 96000 ? 11 : rate == 22050 ? 6 : rate == 16000 ? 5 : rate == 8000 ? 4 : 0;
        b.put(static_cast<uint32_t>(bs_code), 4); b.put(static_cast<uint32_t>(sr_code), 4);
        b.put(channels == 1 ? 0u : static_cast<uint32_t>(assign), 4);
        b.put(4, 3); b.put(0, 1);                        // 16 bits, reservado
        utf8(b, frames);
        if (bs_code == 7) b.put(static_cast<uint32_t>(n - 1), 16);
        uint8_t c8 = crc8(reinterpret_cast<const uint8_t*>(out.data) + start, out.size - start);
        b.put(c8, 8);
        if (channels == 1) subframe(b, L, n, 16);
        else if (assign == 1) { subframe(b, L, n, 16); subframe(b, R, n, 16); }
        else if (assign == 8) { subframe(b, L, n, 16); subframe(b, S, n, 17); }
        else if (assign == 9) { subframe(b, S, n, 17); subframe(b, R, n, 16); }
        else { subframe(b, M, n, 16); subframe(b, S, n, 17); }
        b.align();
        uint16_t c16 = crc16(reinterpret_cast<const uint8_t*>(out.data) + start, out.size - start);
        b.put(c16, 16);
        uint32_t fs = static_cast<uint32_t>(out.size - start);
        if (fs < min_frame) min_frame = fs;
        if (fs > max_frame) max_frame = fs;
        total += static_cast<uint64_t>(n);
        ++frames;
        return true;
    }

private:
    int32_t* buf_ = nullptr;
    int32_t* res_ = nullptr;

    static void utf8(Bits& b, uint32_t v) {
        if (v < 0x80) { b.put(v, 8); return; }
        int bytes = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : 6;
        uint32_t lead = (0xFF00u >> bytes) & 0xFF;
        b.put(lead | (v >> (6 * (bytes - 1))), 8);
        for (int i = bytes - 2; i >= 0; --i) b.put(0x80 | ((v >> (6 * i)) & 0x3F), 8);
    }
    static int32_t pred(const int32_t* x, int i, int order) {
        switch (order) {
            case 0: return 0;
            case 1: return x[i - 1];
            case 2: return 2 * x[i - 1] - x[i - 2];
            case 3: return 3 * x[i - 1] - 3 * x[i - 2] + x[i - 3];
            default: return 4 * x[i - 1] - 6 * x[i - 2] + 4 * x[i - 3] - x[i - 4];
        }
    }
    // custo aproximado (soma dos |residuos| do melhor preditor fixo)
    static uint64_t estimate(const int32_t* x, int n) {
        uint64_t best = ~0ull;
        for (int o = 0; o <= 4 && o < n; ++o) {
            uint64_t s = 0;
            for (int i = o; i < n; ++i) { int32_t e = x[i] - pred(x, i, o); s += static_cast<uint64_t>(e < 0 ? -static_cast<int64_t>(e) : e); }
            if (s < best) best = s;
        }
        return best;
    }
    static uint32_t zig(int32_t e) { return (static_cast<uint32_t>(e) << 1) ^ static_cast<uint32_t>(e >> 31); }
    // bits de uma particao com parametro k
    static uint64_t rice_bits(const int32_t* r, int cnt, int k) {
        uint64_t s = 0;
        for (int i = 0; i < cnt; ++i) s += (zig(r[i]) >> k) + 1 + static_cast<uint64_t>(k);
        return s;
    }
    static int best_k(const int32_t* r, int cnt, uint64_t& bits) {
        uint64_t sum = 0;
        for (int i = 0; i < cnt; ++i) sum += zig(r[i]);
        int k = 0;
        while (k < 14 && (static_cast<uint64_t>(cnt) << (k + 1)) < sum) ++k;
        int bk = k;
        bits = rice_bits(r, cnt, k);
        for (int d = -1; d <= 1; d += 2) {
            int kk = k + d;
            if (kk < 0 || kk > 14) continue;
            uint64_t b2 = rice_bits(r, cnt, kk);
            if (b2 < bits) { bits = b2; bk = kk; }
        }
        return bk;
    }
    void subframe(Bits& b, const int32_t* x, int n, int bps) {
        // constante?
        bool constant = true;
        for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
        if (constant) { b.put(0, 1); b.put(0, 6); b.put(0, 1); b.sput(x[0], bps); return; }
        // melhor ordem fixa
        int order = 0;
        uint64_t best = ~0ull;
        for (int o = 0; o <= 4 && o < n; ++o) {
            uint64_t s = 0;
            for (int i = o; i < n; ++i) { int32_t e = x[i] - pred(x, i, o); s += static_cast<uint64_t>(e < 0 ? -static_cast<int64_t>(e) : e); }
            if (s < best) { best = s; order = o; }
        }
        for (int i = order; i < n; ++i) res_[i - order] = x[i] - pred(x, i, order);
        int nr = n - order;
        // melhor ordem de particao (0..8)
        int bpo = 0;
        uint64_t bbits = ~0ull;
        for (int po = 0; po <= 8; ++po) {
            if (n % (1 << po) || (n >> po) <= order) break;
            uint64_t tot = 0;
            int per = n >> po, at = 0;
            for (int p = 0; p < (1 << po); ++p) {
                int cnt = p == 0 ? per - order : per;
                uint64_t bits;
                best_k(res_ + at, cnt, bits);
                tot += bits + 4;
                at += cnt;
            }
            if (tot < bbits) { bbits = tot; bpo = po; }
        }
        uint64_t verbatim = static_cast<uint64_t>(n) * static_cast<uint64_t>(bps);
        if (bbits + static_cast<uint64_t>(order) * static_cast<uint64_t>(bps) + 6 >= verbatim) {
            b.put(0, 1); b.put(1, 6); b.put(0, 1);
            for (int i = 0; i < n; ++i) b.sput(x[i], bps);
            return;
        }
        b.put(0, 1); b.put(static_cast<uint32_t>(8 | order), 6); b.put(0, 1);
        for (int i = 0; i < order; ++i) b.sput(x[i], bps);
        b.put(0, 2);                                     // Rice com parametros de 4 bits
        b.put(static_cast<uint32_t>(bpo), 4);
        int per = n >> bpo, at = 0;
        for (int p = 0; p < (1 << bpo); ++p) {
            int cnt = p == 0 ? per - order : per;
            uint64_t bits;
            int k = best_k(res_ + at, cnt, bits);
            b.put(static_cast<uint32_t>(k), 4);
            for (int i = 0; i < cnt; ++i) {
                uint32_t u = zig(res_[at + i]);
                b.unary(u >> k);
                if (k) b.put(u & ((1u << k) - 1), k);
            }
            at += cnt;
        }
        (void)nr;
    }
};

} // namespace flac

