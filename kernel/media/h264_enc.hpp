#pragma once
// Codificador H.264 do GiraOS (perfil Constrained Baseline, CAVLC).
//
// Ferramentas: macroblocos I16x16 (4 modos de luma, 4 de croma), P16x16 com
// vetor de 1/4 de pixel e P_Skip; uma fatia por quadro; um quadro de referencia;
// QP constante por qualidade; filtro de desbloqueio ligado.
// Garantia de consistencia: a reconstrucao usa as MESMAS rotinas do decodificador
// (h264.hpp) e a referencia de cada quadro P e o proprio decodificador do GiraOS
// decodificando o quadro anterior; um erro no codificador vira erro de decodificacao
// aqui mesmo, nunca um arquivo que so o GiraOS le.
// Busca de movimento: candidatos (zero, preditor, vizinhos) + busca em passos
// 8/4/2/1 + refinamento de meio e quarto de pixel em planos interpolados.
// Cor: BT.601 faixa limitada, sinalizada no VUI (players nao adivinham).
#include "h264.hpp"

namespace h264 {

// ------------------------------------------------------------------ escrita de bits
struct BitWriter {
    kbuf     buf;
    uint64_t acc = 0;
    int      nb = 0;
    void put(uint32_t v, int n) {
        if (n <= 0) return;
        uint64_t mask = n >= 32 ? 0xFFFFFFFFull : ((1ull << n) - 1);
        acc = (acc << n) | (v & mask);
        nb += n;
        while (nb >= 8) { nb -= 8; uint8_t b = static_cast<uint8_t>(acc >> nb); buf.append(&b, 1); }
        acc &= nb ? ((1ull << nb) - 1) : 0;
    }
    void ue(uint32_t v) {
        uint64_t x = static_cast<uint64_t>(v) + 1;
        int len = 0;
        while ((x >> len) > 1) ++len;
        put(0, len);
        put(static_cast<uint32_t>(x), len + 1);
    }
    void se(int32_t v) { ue(v <= 0 ? static_cast<uint32_t>(-2 * static_cast<int64_t>(v)) : static_cast<uint32_t>(2 * static_cast<int64_t>(v) - 1)); }
    void trailing() { put(1, 1); if (nb) put(0, 8 - nb); }
    void clear() { buf.clear(); acc = 0; nb = 0; }
};
inline int ue_bits(uint32_t v) { uint64_t x = static_cast<uint64_t>(v) + 1; int len = 0; while ((x >> len) > 1) ++len; return 2 * len + 1; }
inline int se_bits(int v) { return ue_bits(v <= 0 ? static_cast<uint32_t>(-2 * v) : static_cast<uint32_t>(2 * v - 1)); }

// NAL com prefixo de 4 bytes (formato MP4) e bytes de prevencao de emulacao
inline bool nal_append(kbuf& out, uint8_t header, const kbuf& rbsp) {
    size_t at = out.size;
    uint8_t len[4] = {0, 0, 0, 0};
    if (!out.append(len, 4) || !out.append(&header, 1)) return false;
    int zeros = 0;
    for (size_t i = 0; i < rbsp.size; ++i) {
        uint8_t b = static_cast<uint8_t>(rbsp.data[i]);
        if (zeros >= 2 && b <= 3) { uint8_t e = 3; if (!out.append(&e, 1)) return false; zeros = 0; }
        if (!out.append(&b, 1)) return false;
        zeros = b == 0 ? zeros + 1 : 0;
    }
    uint32_t n = static_cast<uint32_t>(out.size - at - 4);
    uint8_t* p = reinterpret_cast<uint8_t*>(out.data) + at;
    p[0] = static_cast<uint8_t>(n >> 24); p[1] = static_cast<uint8_t>(n >> 16); p[2] = static_cast<uint8_t>(n >> 8); p[3] = static_cast<uint8_t>(n);
    return true;
}

// Escrita de um bloco residual CAVLC (inverso exato de Decoder::residual). coef em varredura.
inline int cavlc_block(BitWriter& bw, const int16_t* coef, int start, int max_coeff, int nc) {
    int lv[16], pos[16], tc = 0;
    for (int i = start + max_coeff - 1; i >= start; --i)
        if (coef[i]) { lv[tc] = coef[i]; pos[tc] = i - start; ++tc; }       // da maior frequencia para a menor
    int t1 = 0;
    while (t1 < tc && t1 < 3 && (lv[t1] == 1 || lv[t1] == -1)) ++t1;
    if (nc == -1) bw.put(CDC_BITS[tc * 4 + t1], CDC_LEN[tc * 4 + t1]);
    else {
        int t = nc < 2 ? 0 : nc < 4 ? 1 : nc < 8 ? 2 : 3;
        bw.put(CT_BITS[t][tc * 4 + t1], CT_LEN[t][tc * 4 + t1]);
    }
    if (tc == 0) return 0;
    for (int i = 0; i < t1; ++i) bw.put(lv[i] < 0 ? 1u : 0u, 1);
    int sl = tc > 10 && t1 < 3 ? 1 : 0;
    for (int i = t1; i < tc; ++i) {
        int l = lv[i];
        int code = l > 0 ? 2 * l - 2 : -2 * l - 1;
        if (i == t1 && t1 < 3) code -= 2;
        if (sl == 0) {
            if (code < 14) bw.put(1, code + 1);
            else if (code < 30) { bw.put(1, 15); bw.put(static_cast<uint32_t>(code - 14), 4); }
            else { bw.put(1, 16); bw.put(static_cast<uint32_t>(code - 30), 12); }
        } else {
            if (code < (15 << sl)) { bw.put(1, (code >> sl) + 1); bw.put(static_cast<uint32_t>(code & ((1 << sl) - 1)), sl); }
            else { bw.put(1, 16); bw.put(static_cast<uint32_t>(code - (15 << sl)), 12); }
        }
        if (sl == 0) sl = 1;
        if (iabs(l) > (3 << (sl - 1)) && sl < 6) ++sl;
    }
    if (tc < max_coeff) {
        int tz = pos[0] + 1 - tc;                                         // zeros abaixo do ultimo coeficiente
        if (max_coeff == 4) bw.put(CTZ_BITS[tc - 1][tz], CTZ_LEN[tc - 1][tz]);
        else bw.put(TZ_BITS[tc - 1][tz], TZ_LEN[tc - 1][tz]);
        int left = tz;
        for (int i = 0; i < tc - 1 && left > 0; ++i) {
            int run = pos[i] - pos[i + 1] - 1;
            int row = left > 6 ? 6 : left - 1;
            bw.put(RUN_BITS[row][run], RUN_LEN[row][run]);
            left -= run;
        }
    }
    return tc;
}

// ------------------------------------------------------------------ transformada e quantizacao diretas
constexpr int MF[6][3] = {{13107, 5243, 8066}, {11916, 4660, 7490}, {10082, 4194, 6554}, {9362, 3647, 5825}, {8192, 3355, 5243}, {7282, 2893, 4559}};
constexpr int LEVEL_MAX = 2000;                                           // limite seguro do CAVLC no Baseline

inline void fdct4(const int* x, int* w) {
    int t[16];
    for (int i = 0; i < 4; ++i) {
        const int* r = x + i * 4;
        int s03 = r[0] + r[3], d03 = r[0] - r[3], s12 = r[1] + r[2], d12 = r[1] - r[2];
        t[i * 4 + 0] = s03 + s12; t[i * 4 + 1] = 2 * d03 + d12; t[i * 4 + 2] = s03 - s12; t[i * 4 + 3] = d03 - 2 * d12;
    }
    for (int j = 0; j < 4; ++j) {
        int s03 = t[j] + t[12 + j], d03 = t[j] - t[12 + j], s12 = t[4 + j] + t[8 + j], d12 = t[4 + j] - t[8 + j];
        w[j] = s03 + s12; w[4 + j] = 2 * d03 + d12; w[8 + j] = s03 - s12; w[12 + j] = d03 - 2 * d12;
    }
}
inline int qclass(int r) { int i = r >> 2, j = r & 3; return (i % 2 == 0 && j % 2 == 0) ? 0 : (i % 2 == 1 && j % 2 == 1) ? 1 : 2; }
inline int16_t qlevel(int v, int mf, int f, int bits) {
    int a = v < 0 ? -v : v;
    int l = static_cast<int>((static_cast<int64_t>(a) * mf + f) >> bits);
    if (l > LEVEL_MAX) l = LEVEL_MAX;
    return static_cast<int16_t>(v < 0 ? -l : l);
}
// quantiza w (raster) para zz (varredura); retorna quantos nao nulos (a partir de 'from')
inline int quant4(const int* w, int qp, bool intra, int16_t* zz, int from) {
    int bits = 15 + qp / 6, f = (1 << bits) / (intra ? 3 : 6), n = 0;
    for (int k = 0; k < 16; ++k) zz[k] = 0;
    for (int k = from; k < 16; ++k) {
        int r = ZZ4[k];
        zz[k] = qlevel(w[r], MF[qp % 6][qclass(r)], f, bits);
        n += zz[k] != 0;
    }
    return n;
}

// ------------------------------------------------------------------ codificador
class Encoder {
public:
    struct Config {
        int width = 0, height = 0;          // pares
        int fps_num = 24, fps_den = 1;
        int qp = 26;                         // 18 (alta) .. 38 (baixa)
        int gop = 48;                        // quadro-chave a cada N
        int range = 32;                      // busca de movimento (pixels)
    };
    const char* error = nullptr;
    int  frames = 0;
    uint64_t bytes = 0;
    int  last_intra = 0, last_skip = 0;     // estatisticas do ultimo quadro (macroblocos)

    ~Encoder() { release(); }
    void release() {
        src_.release(); rec_.release();
        if (hp_) kfree(hp_);
        if (mbs_) kfree(mbs_);
        hp_ = nullptr; mbs_ = nullptr;
        dec_.release();
        sps_.release(); pps_.release();
    }
    bool begin(const Config& c) {
        release();
        cfg_ = c;
        if (c.width < 16 || c.height < 16 || (c.width & 1) || (c.height & 1) || c.width > 4096 || c.height > 2304) return fail("tamanho de video invalido");
        if (c.fps_num <= 0 || c.fps_den <= 0) return fail("taxa de quadros invalida");
        cfg_.qp = clip3(10, 45, c.qp);
        if (cfg_.gop < 1) cfg_.gop = 1;
        if (cfg_.range < 4) cfg_.range = 4;
        if (cfg_.range > 64) cfg_.range = 64;
        mbw_ = (c.width + 15) / 16; mbh_ = (c.height + 15) / 16;
        W_ = mbw_ * 16; H_ = mbh_ * 16;
        if (!src_.alloc(W_, H_) || !rec_.alloc(W_, H_)) return fail("memoria insuficiente");
        hp_ = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(W_) * static_cast<size_t>(H_) * 3));
        mbs_ = static_cast<MbS*>(kmalloc(sizeof(MbS) * static_cast<size_t>(mbw_ * mbh_)));
        if (!hp_ || !mbs_) return fail("memoria insuficiente");
        // lambda de movimento ~ 0.92 * 2^((qp-12)/6)
        static constexpr int L2[6] = {92, 103, 116, 130, 146, 164};      // 0.92 * 2^(k/6) * 100
        int e = cfg_.qp - 12;
        lambda_ = e < 0 ? 1 : (L2[e % 6] << (e / 6)) / 100;
        if (lambda_ < 1) lambda_ = 1;
        write_sps();
        write_pps();
        kbuf av;
        avcc(av);
        bool ok = dec_.set_avcc(reinterpret_cast<const uint8_t*>(av.data), av.size);
        av.release();
        if (!ok) return fail("configuracao H.264 recusada pelo proprio decodificador");
        frames = 0; bytes = 0; frame_num_ = 0; idr_id_ = 0;
        return true;
    }
    // AVCDecoderConfigurationRecord (caixa avcC do MP4)
    void avcc(kbuf& out) const {
        uint8_t h[6] = {1, 66, 0xC0, static_cast<uint8_t>(level_), 0xFF, 0xE1};
        out.append(h, 6);
        put_ps(out, sps_);
        uint8_t n = 1;
        out.append(&n, 1);
        put_ps(out, pps_);
    }
    int level() const { return level_; }
    // Codifica um quadro RGB (0xAARRGGBB, linhas de 'stride' pixels). sample: NALs com prefixo de tamanho.
    bool encode_rgb(const uint32_t* rgb, int stride, kbuf& sample, bool& key) {
        if (!mbs_) return fail("codificador nao iniciado");
        load_rgb(rgb, stride);
        return encode_frame(sample, key);
    }
    // Codifica um quadro ja em YUV 4:2:0 (planos com largura/altura da configuracao)
    bool encode_yuv(const uint8_t* y, const uint8_t* u, const uint8_t* v, kbuf& sample, bool& key) {
        if (!mbs_) return fail("codificador nao iniciado");
        load_yuv(y, u, v);
        return encode_frame(sample, key);
    }
    // Ultimo quadro reconstruido (o que qualquer decodificador vai mostrar)
    const Decoder& decoder() const { return dec_; }

private:
    struct MbS { uint8_t intra, skip, nz[16], nzc[2][4]; int16_t mv[2]; };
    Config  cfg_;
    int     mbw_ = 0, mbh_ = 0, W_ = 0, H_ = 0, level_ = 30, lambda_ = 4;
    Picture src_, rec_;
    uint8_t* hp_ = nullptr;                 // planos de meio pixel: b (horizontal), h (vertical), j (centro)
    MbS*    mbs_ = nullptr;
    Decoder dec_;
    kbuf    sps_, pps_;                     // RBSP com o byte de cabecalho NAL
    int     frame_num_ = 0, idr_id_ = 0;
    const Picture* ref_ = nullptr;

    bool fail(const char* e) { error = e; return false; }
    static void put_ps(kbuf& out, const kbuf& ps) {
        // parametros com prevencao de emulacao (o avcC guarda a NAL, nao o RBSP)
        kbuf esc;
        int zeros = 0;
        for (size_t i = 0; i < ps.size; ++i) {
            uint8_t b = static_cast<uint8_t>(ps.data[i]);
            if (i > 0 && zeros >= 2 && b <= 3) { uint8_t e = 3; esc.append(&e, 1); zeros = 0; }
            esc.append(&b, 1);
            zeros = b == 0 ? zeros + 1 : 0;
        }
        uint8_t l[2] = {static_cast<uint8_t>(esc.size >> 8), static_cast<uint8_t>(esc.size)};
        out.append(l, 2);
        out.append(esc.data, esc.size);
        esc.release();
    }
    int pick_level() const {
        struct L { int lvl, fs; int64_t mbps; };
        static constexpr L T[] = {{21, 792, 20250}, {22, 1620, 20250}, {30, 1620, 40500}, {31, 3600, 108000}, {32, 5120, 216000},
                                  {40, 8192, 245760}, {42, 8704, 522240}, {50, 22080, 589824}, {51, 36864, 983040}};
        int64_t fs = static_cast<int64_t>(mbw_) * mbh_;
        int64_t mbps = fs * cfg_.fps_num / cfg_.fps_den;
        for (const L& l : T) if (fs <= l.fs && mbps <= l.mbps) return l.lvl;
        return 51;
    }
    void write_sps() {
        level_ = pick_level();
        BitWriter b;
        b.put(66, 8); b.put(0xC0, 8); b.put(static_cast<uint32_t>(level_), 8);
        b.ue(0);                         // seq_parameter_set_id
        b.ue(4);                         // log2_max_frame_num - 4 (frame_num de 8 bits)
        b.ue(2);                         // pic_order_cnt_type 2 (sem quadros B)
        b.ue(1);                         // max_num_ref_frames
        b.put(0, 1);
        b.ue(static_cast<uint32_t>(mbw_ - 1)); b.ue(static_cast<uint32_t>(mbh_ - 1));
        b.put(1, 1);                     // frame_mbs_only
        b.put(1, 1);                     // direct_8x8_inference
        int cr = (W_ - cfg_.width) / 2, cb = (H_ - cfg_.height) / 2;
        if (cr || cb) { b.put(1, 1); b.ue(0); b.ue(static_cast<uint32_t>(cr)); b.ue(0); b.ue(static_cast<uint32_t>(cb)); }
        else b.put(0, 1);
        b.put(1, 1);                     // VUI
        b.put(0, 1); b.put(0, 1);        // aspecto, overscan
        b.put(1, 1); b.put(5, 3); b.put(0, 1); b.put(1, 1); b.put(6, 8); b.put(6, 8); b.put(6, 8);   // BT.601, faixa limitada
        b.put(0, 1);                     // chroma_loc
        b.put(1, 1); b.put(static_cast<uint32_t>(cfg_.fps_den), 32); b.put(static_cast<uint32_t>(cfg_.fps_num) * 2, 32); b.put(1, 1);
        b.put(0, 1); b.put(0, 1); b.put(0, 1);   // HRD nal/vcl, pic_struct
        b.put(1, 1); b.put(1, 1); b.ue(0); b.ue(0); b.ue(16); b.ue(16); b.ue(0); b.ue(1);   // sem reordenacao
        b.trailing();
        sps_.clear();
        uint8_t h = 0x67;
        sps_.append(&h, 1);
        sps_.append(b.buf.data, b.buf.size);
        b.buf.release();
    }
    void write_pps() {
        BitWriter b;
        b.ue(0); b.ue(0); b.put(0, 1); b.put(0, 1); b.ue(0); b.ue(0); b.ue(0); b.put(0, 1); b.put(0, 2);
        b.se(cfg_.qp - 26); b.se(0); b.se(0);
        b.put(0, 1);                     // deblocking_filter_control_present: filtro padrao
        b.put(0, 1); b.put(0, 1);
        b.trailing();
        pps_.clear();
        uint8_t h = 0x68;
        pps_.append(&h, 1);
        pps_.append(b.buf.data, b.buf.size);
        b.buf.release();
    }

    // ---------------------------------------------------------------- entrada
    void pad_planes() {
        // replica a ultima coluna/linha ate o multiplo de 16 (compressao melhor que preto)
        for (int p = 0; p < 3; ++p) {
            uint8_t* pl = p == 0 ? src_.y : p == 1 ? src_.u : src_.v;
            int w = p ? cfg_.width / 2 : cfg_.width, h = p ? cfg_.height / 2 : cfg_.height, S = p ? W_ / 2 : W_, HH = p ? H_ / 2 : H_;
            for (int y = 0; y < h; ++y) for (int x = w; x < S; ++x) pl[static_cast<size_t>(y) * static_cast<size_t>(S) + static_cast<size_t>(x)] = pl[static_cast<size_t>(y) * static_cast<size_t>(S) + static_cast<size_t>(w - 1)];
            for (int y = h; y < HH; ++y) memcpy(pl + static_cast<size_t>(y) * static_cast<size_t>(S), pl + static_cast<size_t>(h - 1) * static_cast<size_t>(S), static_cast<size_t>(S));
        }
    }
    void load_rgb(const uint32_t* rgb, int stride) {
        int w = cfg_.width, h = cfg_.height;
        for (int y = 0; y < h; ++y) {
            const uint32_t* row = rgb + static_cast<size_t>(y) * static_cast<size_t>(stride);
            uint8_t* Y = src_.y + static_cast<size_t>(y) * static_cast<size_t>(W_);
            for (int x = 0; x < w; ++x) {
                uint32_t p = row[x];
                int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                Y[x] = static_cast<uint8_t>(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16);
            }
        }
        for (int y = 0; y < h / 2; ++y) {
            const uint32_t* r0 = rgb + static_cast<size_t>(2 * y) * static_cast<size_t>(stride);
            const uint32_t* r1 = r0 + stride;
            uint8_t* U = src_.u + static_cast<size_t>(y) * static_cast<size_t>(W_ / 2);
            uint8_t* V = src_.v + static_cast<size_t>(y) * static_cast<size_t>(W_ / 2);
            for (int x = 0; x < w / 2; ++x) {
                int R = 0, G = 0, B = 0;
                uint32_t q[4] = {r0[2 * x], r0[2 * x + 1], r1[2 * x], r1[2 * x + 1]};
                for (uint32_t p : q) { R += (p >> 16) & 255; G += (p >> 8) & 255; B += p & 255; }
                U[x] = static_cast<uint8_t>(clip1((((-38 * R - 74 * G + 112 * B) / 4 + 128) >> 8) + 128));
                V[x] = static_cast<uint8_t>(clip1((((112 * R - 94 * G - 18 * B) / 4 + 128) >> 8) + 128));
            }
        }
        pad_planes();
    }
    void load_yuv(const uint8_t* y, const uint8_t* u, const uint8_t* v) {
        int w = cfg_.width, h = cfg_.height;
        for (int r = 0; r < h; ++r) memcpy(src_.y + static_cast<size_t>(r) * static_cast<size_t>(W_), y + static_cast<size_t>(r) * static_cast<size_t>(w), static_cast<size_t>(w));
        for (int r = 0; r < h / 2; ++r) {
            memcpy(src_.u + static_cast<size_t>(r) * static_cast<size_t>(W_ / 2), u + static_cast<size_t>(r) * static_cast<size_t>(w / 2), static_cast<size_t>(w / 2));
            memcpy(src_.v + static_cast<size_t>(r) * static_cast<size_t>(W_ / 2), v + static_cast<size_t>(r) * static_cast<size_t>(w / 2), static_cast<size_t>(w / 2));
        }
        pad_planes();
    }

    // ---------------------------------------------------------------- quadro
    bool encode_frame(kbuf& sample, bool& key) {
        key = frames % cfg_.gop == 0;
        ref_ = key ? nullptr : &dec_.output();
        if (!key && (!ref_->buf || ref_->w != W_ || ref_->h != H_)) { key = true; ref_ = nullptr; }
        frame_num_ = key ? 0 : (frame_num_ + 1) & 255;
        if (!key) build_halfpel();
        BitWriter b;
        b.ue(0);                                         // first_mb_in_slice
        b.ue(key ? 7 : 5);                               // I ou P (todas as fatias iguais)
        b.ue(0);                                         // pps
        b.put(static_cast<uint32_t>(frame_num_), 8);
        if (key) b.ue(static_cast<uint32_t>(idr_id_++ & 1));
        if (!key) { b.put(0, 1); b.put(0, 1); }          // sem override de refs, sem reordenacao
        if (key) { b.put(0, 1); b.put(0, 1); } else b.put(0, 1);   // marcacao padrao
        b.se(0);                                         // slice_qp_delta (QP do PPS)
        int skip_run = 0;
        last_intra = last_skip = 0;
        for (int mb = 0; mb < mbw_ * mbh_; ++mb) {
            if (key) { encode_intra(b, mb, false); ++last_intra; continue; }
            int kind = encode_p(b, mb, skip_run);
            if (kind == 0) ++last_skip; else if (kind == 2) ++last_intra;
        }
        if (!key && skip_run > 0) b.ue(static_cast<uint32_t>(skip_run));
        b.trailing();
        sample.clear();
        bool ok = nal_append(sample, key ? 0x65 : 0x41, b.buf);
        b.buf.release();
        if (!ok) return fail("memoria insuficiente");
        // referencia do proximo quadro: o proprio decodificador (e checagem de consistencia)
        if (!dec_.decode_sample(reinterpret_cast<const uint8_t*>(sample.data), sample.size) || dec_.corrupt)
            return fail(dec_.error ? dec_.error : "o quadro gerado nao decodificou");
        ++frames;
        bytes += sample.size;
        return true;
    }

    // ---------------------------------------------------------------- vizinhanca (igual ao decodificador)
    const MbS* nb(int mb, int dx, int dy) const {
        int x = mb % mbw_ + dx, y = mb / mbw_ + dy;
        if (x < 0 || y < 0 || x >= mbw_ || y >= mbh_) return nullptr;
        return &mbs_[y * mbw_ + x];
    }
    int nc_luma(int mb, int bx, int by) const {
        const MbS& m = mbs_[mb];
        int na = -1, nbv = -1;
        if (bx > 0) na = m.nz[by * 4 + bx - 1]; else if (const MbS* l = nb(mb, -1, 0)) na = l->nz[by * 4 + 3];
        if (by > 0) nbv = m.nz[(by - 1) * 4 + bx]; else if (const MbS* t = nb(mb, 0, -1)) nbv = t->nz[12 + bx];
        if (na >= 0 && nbv >= 0) return (na + nbv + 1) >> 1;
        return na >= 0 ? na : nbv >= 0 ? nbv : 0;
    }
    int nc_chroma(int mb, int c, int bx, int by) const {
        const MbS& m = mbs_[mb];
        int na = -1, nbv = -1;
        if (bx > 0) na = m.nzc[c][by * 2 + bx - 1]; else if (const MbS* l = nb(mb, -1, 0)) na = l->nzc[c][by * 2 + 1];
        if (by > 0) nbv = m.nzc[c][(by - 1) * 2 + bx]; else if (const MbS* t = nb(mb, 0, -1)) nbv = t->nzc[c][2 + bx];
        if (na >= 0 && nbv >= 0) return (na + nbv + 1) >> 1;
        return na >= 0 ? na : nbv >= 0 ? nbv : 0;
    }
    // preditor de vetor 16x16 (8.4.1.3) e vetor do P_Skip (8.4.1.1)
    void mv_neighbors(int mb, const MbS*& A, const MbS*& B, const MbS*& C) const {
        A = nb(mb, -1, 0); B = nb(mb, 0, -1); C = nb(mb, 1, -1);
        if (!C) C = nb(mb, -1, -1);
    }
    void mvp16(int mb, int& px, int& py) const {
        const MbS *A, *B, *C;
        mv_neighbors(mb, A, B, C);
        if (!B && !C && A) { px = A->intra ? 0 : A->mv[0]; py = A->intra ? 0 : A->mv[1]; return; }
        int ra = A && !A->intra ? 0 : -1, rb = B && !B->intra ? 0 : -1, rc = C && !C->intra ? 0 : -1;
        int ax = ra == 0 ? A->mv[0] : 0, ay = ra == 0 ? A->mv[1] : 0;
        int bx = rb == 0 ? B->mv[0] : 0, by = rb == 0 ? B->mv[1] : 0;
        int cx = rc == 0 ? C->mv[0] : 0, cy = rc == 0 ? C->mv[1] : 0;
        int match = (ra == 0) + (rb == 0) + (rc == 0);
        if (match == 1) {
            if (ra == 0) { px = ax; py = ay; } else if (rb == 0) { px = bx; py = by; } else { px = cx; py = cy; }
            return;
        }
        px = median3(ax, bx, cx); py = median3(ay, by, cy);
    }
    void mv_skip(int mb, int& px, int& py) const {
        const MbS* A = nb(mb, -1, 0);
        const MbS* B = nb(mb, 0, -1);
        if (!A || !B || (!A->intra && A->mv[0] == 0 && A->mv[1] == 0) || (!B->intra && B->mv[0] == 0 && B->mv[1] == 0)) { px = py = 0; return; }
        mvp16(mb, px, py);
    }

    // ---------------------------------------------------------------- planos de meio pixel (para a busca)
    // b (meio horizontal), h (meio vertical), j (centro) para cada posicao inteira, exatamente
    // como em 8.4.2.2.1 (bordas repetidas); a predicao final usa mc_luma (a mesma do decodificador).
    void build_halfpel() {
        const Picture& r = *ref_;
        const int W = W_, H = H_;
        uint8_t* pb = hp_;
        uint8_t* ph = hp_ + static_cast<size_t>(W) * static_cast<size_t>(H);
        uint8_t* pj = ph + static_cast<size_t>(W) * static_cast<size_t>(H);
        int* ring = static_cast<int*>(kmalloc(sizeof(int) * static_cast<size_t>(W) * 6));
        if (!ring) { memset(hp_, 128, static_cast<size_t>(W) * static_cast<size_t>(H) * 3); return; }
        auto rowp = [&](int yy) { return r.y + static_cast<size_t>(clip3(0, H - 1, yy)) * static_cast<size_t>(W); };
        auto hrow = [&](int yy, int* dst) {
            const uint8_t* q = rowp(yy);
            for (int x = 0; x < W; ++x) {
                if (x >= 2 && x + 3 < W) dst[x] = q[x - 2] - 5 * q[x - 1] + 20 * q[x] + 20 * q[x + 1] - 5 * q[x + 2] + q[x + 3];
                else {
                    auto F = [&](int k) { return static_cast<int>(q[clip3(0, W - 1, k)]); };
                    dst[x] = F(x - 2) - 5 * F(x - 1) + 20 * F(x) + 20 * F(x + 1) - 5 * F(x + 2) + F(x + 3);
                }
            }
        };
        for (int k = 0; k < 6; ++k) hrow(k - 2, ring + static_cast<size_t>(k) * static_cast<size_t>(W));
        for (int y = 0; y < H; ++y) {
            const int* R[6];
            for (int k = 0; k < 6; ++k) R[k] = ring + static_cast<size_t>((y + k) % 6) * static_cast<size_t>(W);
            const uint8_t* F0 = rowp(y - 2); const uint8_t* F1 = rowp(y - 1); const uint8_t* F2 = rowp(y);
            const uint8_t* F3 = rowp(y + 1); const uint8_t* F4 = rowp(y + 2); const uint8_t* F5 = rowp(y + 3);
            size_t o = static_cast<size_t>(y) * static_cast<size_t>(W);
            for (int x = 0; x < W; ++x) {
                pb[o + static_cast<size_t>(x)] = clip1((R[2][x] + 16) >> 5);
                int hv = F0[x] - 5 * F1[x] + 20 * F2[x] + 20 * F3[x] - 5 * F4[x] + F5[x];
                ph[o + static_cast<size_t>(x)] = clip1((hv + 16) >> 5);
                int jv = R[0][x] - 5 * R[1][x] + 20 * R[2][x] + 20 * R[3][x] - 5 * R[4][x] + R[5][x];
                pj[o + static_cast<size_t>(x)] = clip1((jv + 512) >> 10);
            }
            hrow(y + 4, ring + static_cast<size_t>(y % 6) * static_cast<size_t>(W));   // a linha y-2 sai, entra y+4
        }
        kfree(ring);
    }
    // SAD 16x16 de luma na posicao de 1/4 de pixel. Cada caso de 1/4 e a media de duas
    // amostras dos planos (inteiro, b, h, j); perto da borda usa a predicao exata.
    int sad_q(int x0, int y0, int mvx, int mvy, int limit) const {
        const int W = W_;
        int bx = x0 + (mvx >> 2), by = y0 + (mvy >> 2), fx = mvx & 3, fy = mvy & 3;
        if (bx < 3 || by < 3 || bx + 19 > W_ || by + 19 > H_) {
            uint8_t tmp[256];
            mc_luma(*ref_, x0, y0, 16, 16, mvx, mvy, tmp, 16);
            int sad = 0;
            for (int j = 0; j < 16; ++j) {
                const uint8_t* s = src_.y + static_cast<size_t>(y0 + j) * static_cast<size_t>(W) + static_cast<size_t>(x0);
                for (int i = 0; i < 16; ++i) { int d = s[i] - tmp[j * 16 + i]; sad += d < 0 ? -d : d; }
            }
            return sad;
        }
        const uint8_t* F = ref_->y;
        const uint8_t* pb = hp_;
        const uint8_t* ph = hp_ + static_cast<size_t>(W) * static_cast<size_t>(H_);
        const uint8_t* pj = ph + static_cast<size_t>(W) * static_cast<size_t>(H_);
        const uint8_t* A = F;
        const uint8_t* B = F;
        size_t oa = 0, ob = 0, Ws = static_cast<size_t>(W);
        switch (fy * 4 + fx) {
            case 0: break;
            case 1: B = pb; break;
            case 2: A = B = pb; break;
            case 3: A = pb; ob = 1; break;
            case 4: B = ph; break;
            case 5: A = pb; B = ph; break;
            case 6: A = pb; B = pj; break;
            case 7: A = pb; B = ph; ob = 1; break;
            case 8: A = B = ph; break;
            case 9: A = ph; B = pj; break;
            case 10: A = B = pj; break;
            case 11: A = pj; B = ph; ob = 1; break;
            case 12: oa = Ws; B = ph; break;
            case 13: A = ph; B = pb; ob = Ws; break;
            case 14: A = pj; B = pb; ob = Ws; break;
            default: A = ph; oa = 1; B = pb; ob = Ws; break;
        }
        int sad = 0;
        for (int j = 0; j < 16; ++j) {
            const uint8_t* s = src_.y + static_cast<size_t>(y0 + j) * Ws + static_cast<size_t>(x0);
            size_t o = static_cast<size_t>(by + j) * Ws + static_cast<size_t>(bx);
            const uint8_t* a = A + o + oa;
            const uint8_t* bb = B + o + ob;
            for (int i = 0; i < 16; ++i) {
                int d = s[i] - ((a[i] + bb[i] + 1) >> 1);
                sad += d < 0 ? -d : d;
            }
            if (sad >= limit) return sad;
        }
        return sad;
    }
    bool mv_ok(int, int, int mvx, int mvy) const { return iabs(mvx) <= cfg_.range * 4 && iabs(mvy) <= cfg_.range * 4; }
    int mv_cost(int mvx, int mvy, int px, int py) const { return lambda_ * (se_bits(mvx - px) + se_bits(mvy - py)); }
    // busca: candidatos, passos 8/4/2/1 em pixels inteiros, depois 1/2 e 1/4
    int motion_search(int mb, int px, int py, int& bmx, int& bmy) {
        int x0 = (mb % mbw_) * 16, y0 = (mb / mbw_) * 16;
        int best = 0x7FFFFFFF;
        bmx = 0; bmy = 0;
        auto test = [&](int mx, int my) {
            if (!mv_ok(x0, y0, mx, my)) return;
            int c = mv_cost(mx, my, px, py);
            if (c >= best) return;
            int s = sad_q(x0, y0, mx, my, best - c);
            if (s + c < best) { best = s + c; bmx = mx; bmy = my; }
        };
        test(0, 0);
        test((px + 2) & ~3, (py + 2) & ~3);
        const MbS *A, *B, *C;
        mv_neighbors(mb, A, B, C);
        if (A && !A->intra) test((A->mv[0] + 2) & ~3, (A->mv[1] + 2) & ~3);
        if (B && !B->intra) test((B->mv[0] + 2) & ~3, (B->mv[1] + 2) & ~3);
        if (C && !C->intra) test((C->mv[0] + 2) & ~3, (C->mv[1] + 2) & ~3);
        static constexpr int DX[8] = {-1, 0, 1, -1, 1, -1, 0, 1}, DY[8] = {-1, -1, -1, 0, 0, 1, 1, 1};
        for (int step = 8; step >= 1; step >>= 1) {
            bool moved = true;
            for (int guard = 0; moved && guard < 8; ++guard) {
                moved = false;
                int cx = bmx, cy = bmy;
                for (int k = 0; k < 8; ++k) test(cx + DX[k] * step * 4, cy + DY[k] * step * 4);
                moved = bmx != cx || bmy != cy;
                if (step > 1) break;                           // passos grandes: uma volta so
            }
        }
        for (int sub = 2; sub >= 1; sub >>= 1) {
            int cx = bmx, cy = bmy;
            for (int k = 0; k < 8; ++k) test(cx + DX[k] * sub, cy + DY[k] * sub);
        }
        return best;
    }

    // ---------------------------------------------------------------- residuo e reconstrucao
    struct Res {
        int16_t dc[16];                                  // Intra16x16: DC de luma (varredura)
        int16_t ac[16][16];                              // por bloco (ordem de decodificacao), varredura
        int16_t cdc[2][4];
        int16_t cac[2][4][16];
        int cbp_l = 0, cbp_c = 0;
    };
    // croma: residuo, quantizacao e reconstrucao (pred ja esta em rec_)
    void chroma(int mb, bool intra, Res& r) {
        int mx = mb % mbw_, my = mb / mbw_, S = W_ / 2;
        int qpc = QPC[clip3(0, 51, cfg_.qp)];
        int bits = 15 + qpc / 6, f = (1 << bits) / (intra ? 3 : 6);
        bool any_dc = false, any_ac = false;
        for (int c = 0; c < 2; ++c) {
            uint8_t* rp = (c ? rec_.v : rec_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
            const uint8_t* sp = (c ? src_.v : src_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
            int w[4][16], dcv[4];
            for (int k = 0; k < 4; ++k) {
                int x[16];
                int ox = (k % 2) * 4, oy = (k / 2) * 4;
                for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) x[i * 4 + j] = sp[(oy + i) * S + ox + j] - rp[(oy + i) * S + ox + j];
                fdct4(x, w[k]);
                dcv[k] = w[k][0];
                quant4(w[k], qpc, intra, r.cac[c][k], 1);
                for (int q = 1; q < 16; ++q) any_ac |= r.cac[c][k][q] != 0;
            }
            int hd[4] = {dcv[0] + dcv[1] + dcv[2] + dcv[3], dcv[0] - dcv[1] + dcv[2] - dcv[3], dcv[0] + dcv[1] - dcv[2] - dcv[3], dcv[0] - dcv[1] - dcv[2] + dcv[3]};
            for (int k = 0; k < 4; ++k) { r.cdc[c][k] = qlevel(hd[k], MF[qpc % 6][0], 2 * f, bits + 1); any_dc |= r.cdc[c][k] != 0; }
        }
        r.cbp_c = any_ac ? 2 : any_dc ? 1 : 0;
        if (r.cbp_c < 2) for (int c = 0; c < 2; ++c) for (int k = 0; k < 4; ++k) for (int q = 0; q < 16; ++q) r.cac[c][k][q] = 0;
        MbS& m = mbs_[mb];
        for (int c = 0; c < 2; ++c) for (int k = 0; k < 4; ++k) {
            int n = 0;
            for (int q = 1; q < 16; ++q) n += r.cac[c][k][q] != 0;
            m.nzc[c][k] = static_cast<uint8_t>(n);
        }
        if (r.cbp_c == 0) return;
        for (int c = 0; c < 2; ++c) {
            uint8_t* rp = (c ? rec_.v : rec_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(S) + static_cast<size_t>(mx * 8);
            int d0[4];
            chroma_dc_dequant(r.cdc[c], qpc, d0);
            for (int k = 0; k < 4; ++k) {
                int d[16] = {};
                if (r.cbp_c == 2) dequant4(r.cac[c][k], qpc, d, true);
                d[0] = d0[k];
                idct4_add(d, rp + static_cast<size_t>((k / 2) * 4) * static_cast<size_t>(S) + static_cast<size_t>((k % 2) * 4), S);
            }
        }
    }
    void write_chroma(BitWriter& b, int mb, const Res& r) {
        if (r.cbp_c == 0) return;
        for (int c = 0; c < 2; ++c) cavlc_block(b, r.cdc[c], 0, 4, -1);
        if (r.cbp_c == 2)
            for (int c = 0; c < 2; ++c)
                for (int k = 0; k < 4; ++k) cavlc_block(b, r.cac[c][k], 1, 15, nc_chroma(mb, c, k % 2, k / 2));
    }
    static int sad16(const uint8_t* a, const uint8_t* b, int S) {
        int s = 0;
        for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) { int d = a[y * S + x] - b[y * S + x]; s += d < 0 ? -d : d; }
        return s;
    }
    // melhor modo Intra16x16 (deixa a predicao escolhida em rec_); retorna o SAD
    int best_i16(int mb, int& mode, int& cmode) {
        int mx = mb % mbw_, my = mb / mbw_, S = W_;
        bool left = mx > 0, top = my > 0, tl = left && top;
        uint8_t* rp = rec_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        const uint8_t* sp = src_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        int best = 0x7FFFFFFF;
        mode = 2;
        for (int m = 0; m < 4; ++m) {
            if ((m == 0 && !top) || (m == 1 && !left) || (m == 3 && !(top && left && tl))) continue;
            pred16(rp, S, left, top, tl, m);
            int s = sad16(rp, sp, S);
            if (s < best) { best = s; mode = m; }
        }
        pred16(rp, S, left, top, tl, mode);
        // croma: DC, horizontal, vertical, plano
        int SC = W_ / 2;
        size_t oc = static_cast<size_t>(my * 8) * static_cast<size_t>(SC) + static_cast<size_t>(mx * 8);
        int cb = 0x7FFFFFFF;
        cmode = 0;
        for (int m = 0; m < 4; ++m) {
            if ((m == 1 && !left) || (m == 2 && !top) || (m == 3 && !(top && left && tl))) continue;
            int s = 0;
            for (int c = 0; c < 2; ++c) {
                uint8_t* r = (c ? rec_.v : rec_.u) + oc;
                const uint8_t* q = (c ? src_.v : src_.u) + oc;
                predc(r, SC, left, top, tl, m);
                for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) { int d = r[y * SC + x] - q[y * SC + x]; s += d < 0 ? -d : d; }
            }
            if (s < cb) { cb = s; cmode = m; }
        }
        predc(rec_.u + oc, SC, left, top, tl, cmode);
        predc(rec_.v + oc, SC, left, top, tl, cmode);
        return best;
    }
    // Intra16x16 completo (predicao ja escolhida ou escolhe agora)
    void encode_intra(BitWriter& b, int mb, bool in_p, int mode = -1, int cmode = -1) {
        int mx = mb % mbw_, my = mb / mbw_, S = W_, qp = cfg_.qp;
        if (mode < 0) best_i16(mb, mode, cmode);
        MbS& m = mbs_[mb];
        m.intra = 1; m.skip = 0; m.mv[0] = m.mv[1] = 0;
        Res r;
        uint8_t* rp = rec_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        const uint8_t* sp = src_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        int w[16][16], dcm[16];
        bool any_ac = false;
        for (int k = 0; k < 16; ++k) {
            int bx = BLK_X[k], by = BLK_Y[k], x[16];
            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) x[i * 4 + j] = sp[(by * 4 + i) * S + bx * 4 + j] - rp[(by * 4 + i) * S + bx * 4 + j];
            fdct4(x, w[k]);
            dcm[by * 4 + bx] = w[k][0];
            quant4(w[k], qp, true, r.ac[k], 1);
            for (int q = 1; q < 16; ++q) any_ac |= r.ac[k][q] != 0;
        }
        // Hadamard dos DC + quantizacao
        int t[16], hd[16];
        for (int i = 0; i < 4; ++i) {
            int a0 = dcm[i * 4], a1 = dcm[i * 4 + 1], a2 = dcm[i * 4 + 2], a3 = dcm[i * 4 + 3];
            t[i * 4] = a0 + a1 + a2 + a3; t[i * 4 + 1] = a0 + a1 - a2 - a3; t[i * 4 + 2] = a0 - a1 - a2 + a3; t[i * 4 + 3] = a0 - a1 + a2 - a3;
        }
        for (int j = 0; j < 4; ++j) {
            int a0 = t[j], a1 = t[4 + j], a2 = t[8 + j], a3 = t[12 + j];
            hd[j] = (a0 + a1 + a2 + a3) >> 1; hd[4 + j] = (a0 + a1 - a2 - a3) >> 1; hd[8 + j] = (a0 - a1 - a2 + a3) >> 1; hd[12 + j] = (a0 - a1 + a2 - a3) >> 1;
        }
        int bits = 15 + qp / 6, f = (1 << bits) / 3;
        for (int k = 0; k < 16; ++k) r.dc[k] = qlevel(hd[ZZ4[k]], MF[qp % 6][0], 2 * f, bits + 1);
        r.cbp_l = any_ac ? 15 : 0;
        for (int k = 0; k < 16; ++k) {
            int n = 0;
            if (!r.cbp_l) for (int q = 0; q < 16; ++q) r.ac[k][q] = 0;
            for (int q = 1; q < 16; ++q) n += r.ac[k][q] != 0;
            m.nz[BLK_Y[k] * 4 + BLK_X[k]] = static_cast<uint8_t>(n);
        }
        // reconstrucao (rotinas do decodificador)
        int dc[16];
        luma_dc_dequant(r.dc, qp, dc);
        for (int k = 0; k < 16; ++k) {
            int bx = BLK_X[k], by = BLK_Y[k];
            int d[16] = {};
            if (r.cbp_l) dequant4(r.ac[k], qp, d, true);
            d[0] = dc[by * 4 + bx];
            idct4_add(d, rp + static_cast<size_t>(by * 4) * static_cast<size_t>(S) + static_cast<size_t>(bx * 4), S);
        }
        chroma(mb, true, r);
        // sintaxe
        int mbt = 1 + mode + 4 * r.cbp_c + (r.cbp_l ? 12 : 0);
        b.ue(static_cast<uint32_t>(in_p ? mbt + 5 : mbt));
        b.ue(static_cast<uint32_t>(cmode));
        b.se(0);                                         // mb_qp_delta
        cavlc_block(b, r.dc, 0, 16, nc_luma(mb, 0, 0));
        if (r.cbp_l)
            for (int k = 0; k < 16; ++k) cavlc_block(b, r.ac[k], 1, 15, nc_luma(mb, BLK_X[k], BLK_Y[k]));
        write_chroma(b, mb, r);
    }
    // residuo inter de luma; retorna cbp de luma (predicao ja em rec_)
    int inter_luma(int mb, Res& r) {
        int mx = mb % mbw_, my = mb / mbw_, S = W_, qp = cfg_.qp;
        uint8_t* rp = rec_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        const uint8_t* sp = src_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        int cbp = 0;
        int score8[4] = {0, 0, 0, 0};
        for (int k = 0; k < 16; ++k) {
            int bx = BLK_X[k], by = BLK_Y[k], x[16], w[16];
            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) x[i * 4 + j] = sp[(by * 4 + i) * S + bx * 4 + j] - rp[(by * 4 + i) * S + bx * 4 + j];
            fdct4(x, w);
            quant4(w, qp, false, r.ac[k], 0);
            for (int q = 0; q < 16; ++q) { int a = iabs(r.ac[k][q]); score8[k / 4] += a > 1 ? 9 : a; }
        }
        // decimacao: 8x8 com so alguns +-1 isolados nao compensa os bits
        for (int k8 = 0; k8 < 4; ++k8) {
            if (score8[k8] == 0) continue;
            if (score8[k8] <= 3) { for (int k = k8 * 4; k < k8 * 4 + 4; ++k) for (int q = 0; q < 16; ++q) r.ac[k][q] = 0; continue; }
            cbp |= 1 << k8;
        }
        MbS& m = mbs_[mb];
        for (int k = 0; k < 16; ++k) {
            int n = 0;
            for (int q = 0; q < 16; ++q) n += r.ac[k][q] != 0;
            m.nz[BLK_Y[k] * 4 + BLK_X[k]] = static_cast<uint8_t>((cbp >> (k / 4)) & 1 ? n : 0);
        }
        for (int k = 0; k < 16; ++k) {
            if (!((cbp >> (k / 4)) & 1)) continue;
            int bx = BLK_X[k], by = BLK_Y[k], d[16];
            dequant4(r.ac[k], qp, d, false);
            idct4_add(d, rp + static_cast<size_t>(by * 4) * static_cast<size_t>(S) + static_cast<size_t>(bx * 4), S);
        }
        return cbp;
    }
    void predict_inter(int mb, int mvx, int mvy) {
        int mx = mb % mbw_, my = mb / mbw_;
        size_t oy = static_cast<size_t>(my * 16) * static_cast<size_t>(W_) + static_cast<size_t>(mx * 16);
        size_t oc = static_cast<size_t>(my * 8) * static_cast<size_t>(W_ / 2) + static_cast<size_t>(mx * 8);
        mc_luma(*ref_, mx * 16, my * 16, 16, 16, mvx, mvy, rec_.y + oy, W_);
        mc_chroma(*ref_, mx * 16, my * 16, 16, 16, mvx, mvy, rec_.u + oc, rec_.v + oc, W_ / 2);
    }
    // macrobloco de quadro P: 0 = pulado, 1 = inter, 2 = intra
    int encode_p(BitWriter& b, int mb, int& skip_run) {
        MbS& m = mbs_[mb];
        int mx = mb % mbw_, my = mb / mbw_;
        int px, py, sx, sy;
        mvp16(mb, px, py);
        mv_skip(mb, sx, sy);
        Res r;
        // 1) P_Skip: predicao com o vetor do skip e residuo todo nulo
        bool skip_mv_ok = mv_ok(mx * 16, my * 16, sx, sy);
        int skip_sad = skip_mv_ok ? sad_q(mx * 16, my * 16, sx, sy, 0x7FFFFFFF) : 0x7FFFFFFF;
        int qstep = 1 << (cfg_.qp / 6);
        if (skip_sad < 64 * qstep + 256) {
            predict_inter(mb, sx, sy);
            m.intra = 0; m.skip = 1; m.mv[0] = static_cast<int16_t>(sx); m.mv[1] = static_cast<int16_t>(sy);
            if (try_skip(mb, r)) { ++skip_run; return 0; }
        }
        // 2) melhor vetor
        int bmx, bmy;
        int cost = motion_search(mb, px, py, bmx, bmy);
        // 3) intra (predicao vai para rec_; se perder, a predicao inter sobrescreve)
        int mode, cmode;
        int isad = best_i16(mb, mode, cmode);
        if (isad + lambda_ * 8 < cost) {
            b.ue(static_cast<uint32_t>(skip_run)); skip_run = 0;
            encode_intra(b, mb, true, mode, cmode);
            return 2;
        }
        predict_inter(mb, bmx, bmy);
        m.intra = 0; m.skip = 0; m.mv[0] = static_cast<int16_t>(bmx); m.mv[1] = static_cast<int16_t>(bmy);
        int cbp = inter_luma(mb, r);
        chroma(mb, false, r);
        if (bmx == sx && bmy == sy && cbp == 0 && r.cbp_c == 0) { m.skip = 1; ++skip_run; return 0; }
        b.ue(static_cast<uint32_t>(skip_run)); skip_run = 0;
        b.ue(0);                                         // P_L0_16x16
        b.se(bmx - px); b.se(bmy - py);
        int full = cbp | (r.cbp_c << 4);
        b.ue(inter_cbp_code(full));
        if (full) b.se(0);                               // mb_qp_delta
        for (int k = 0; k < 16; ++k)
            if ((cbp >> (k / 4)) & 1) cavlc_block(b, r.ac[k], 0, 16, nc_luma(mb, BLK_X[k], BLK_Y[k]));
        write_chroma(b, mb, r);
        return 1;
    }
    // residuo do skip quantiza para zero? (predicao ja em rec_; nao altera rec_ se sim)
    bool try_skip(int mb, Res& r) {
        int mx = mb % mbw_, my = mb / mbw_, S = W_, qp = cfg_.qp;
        const uint8_t* rp = rec_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        const uint8_t* sp = src_.y + static_cast<size_t>(my * 16) * static_cast<size_t>(S) + static_cast<size_t>(mx * 16);
        int score8[4] = {0, 0, 0, 0};
        for (int k = 0; k < 16; ++k) {
            int bx = BLK_X[k], by = BLK_Y[k], x[16], w[16];
            for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) x[i * 4 + j] = sp[(by * 4 + i) * S + bx * 4 + j] - rp[(by * 4 + i) * S + bx * 4 + j];
            fdct4(x, w);
            quant4(w, qp, false, r.ac[k], 0);
            for (int q = 0; q < 16; ++q) { int a = iabs(r.ac[k][q]); score8[k / 4] += a > 1 ? 9 : a; }
        }
        for (int k8 = 0; k8 < 4; ++k8) if (score8[k8] > 3) return false;
        // croma sem tocar em rec_
        int qpc = QPC[clip3(0, 51, qp)], bits = 15 + qpc / 6, f = (1 << bits) / 6, SC = W_ / 2;
        for (int c = 0; c < 2; ++c) {
            const uint8_t* rc = (c ? rec_.v : rec_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(SC) + static_cast<size_t>(mx * 8);
            const uint8_t* sc = (c ? src_.v : src_.u) + static_cast<size_t>(my * 8) * static_cast<size_t>(SC) + static_cast<size_t>(mx * 8);
            int dcv[4];
            for (int k = 0; k < 4; ++k) {
                int x[16], w[16];
                int ox = (k % 2) * 4, oy = (k / 2) * 4;
                for (int i = 0; i < 4; ++i) for (int j = 0; j < 4; ++j) x[i * 4 + j] = sc[(oy + i) * SC + ox + j] - rc[(oy + i) * SC + ox + j];
                fdct4(x, w);
                dcv[k] = w[0];
                int16_t zz[16];
                if (quant4(w, qpc, false, zz, 1)) return false;
            }
            int hd[4] = {dcv[0] + dcv[1] + dcv[2] + dcv[3], dcv[0] - dcv[1] + dcv[2] - dcv[3], dcv[0] + dcv[1] - dcv[2] - dcv[3], dcv[0] - dcv[1] - dcv[2] + dcv[3]};
            for (int k = 0; k < 4; ++k) if (qlevel(hd[k], MF[qpc % 6][0], 2 * f, bits + 1)) return false;
        }
        MbS& m = mbs_[mb];
        for (auto& v : m.nz) v = 0;
        for (auto& c : m.nzc) for (auto& v : c) v = 0;
        return true;
    }
    static uint32_t inter_cbp_code(int cbp) {
        for (uint32_t i = 0; i < 48; ++i) if (CBP_INTER[i] == cbp) return i;
        return 0;
    }
};

} // namespace h264

