#pragma once
#include "decoder.hpp"
#include "aac_tables.hpp"

// GiraAudio — AAC-LC (ISO/IEC 14496-3 e 13818-7) escrito do zero.
//
// Fluxo ADTS (.aac) e AAC cru vindo de MP4/M4A (o contêiner embrulha cada amostra num
// cabecalho ADTS a partir do AudioSpecificConfig). Elementos SCE, CPE, LFE, DSE, PCE,
// FIL e CCE (lido e descartado). Huffman dos fatores de escala e dos 11 livros
// espectrais (com escape), pulsos, TNS, M/S, estereo de intensidade, PNS (o ruido usa
// o mesmo gerador congruente do ffmpeg, entao a saida bate com a referencia),
// quantizacao inversa |q|^(4/3), IMDCT 2048/256 via FFT com tabelas, janelas seno e
// KBD (alfa 4 e 6), sequencias longa/inicio/8 curtas/parada com sobreposicao, e
// downmix de 3 a 8 canais (5.1, 7.1) para estereo.
// Limites honestos: AAC Main (predicao), LTP e SSR sao recusados com mensagem; em
// HE-AAC (SBR/PS) so a camada AAC-LC base e decodificada (meia banda, sem SBR);
// quadros de 960 amostras (DAB+) nao sao suportados.
namespace audio {
namespace aacd {

constexpr int MAX_CH = 8;
constexpr int ONLY_LONG = 0, LONG_START = 1, EIGHT_SHORT = 2, LONG_STOP = 3;
constexpr int NOISE_HCB = 13, INTENSITY_HCB2 = 14, INTENSITY_HCB = 15;
constexpr uint32_t RATES[13] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
constexpr uint8_t TNS_MAX_LONG[13] = {31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39, 39};
constexpr uint8_t TNS_MAX_SHORT[13] = {9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14};
constexpr int POW43_N = 8192 + 64;

inline const uint16_t* swb_long(int sr, int& n) {
    switch (sr) {
        case 0: case 1: n = 41; return aac_tab::SWB_L96;
        case 2: n = 47; return aac_tab::SWB_L64;
        case 3: case 4: n = 49; return aac_tab::SWB_L48;
        case 5: n = 51; return aac_tab::SWB_L32;
        case 6: case 7: n = 47; return aac_tab::SWB_L24;
        case 8: case 9: case 10: n = 43; return aac_tab::SWB_L16;
        default: n = 40; return aac_tab::SWB_L8;
    }
}
inline const uint16_t* swb_short(int sr, int& n) {
    switch (sr) {
        case 0: case 1: case 2: n = 12; return aac_tab::SWB_S96;
        case 3: case 4: case 5: n = 14; return aac_tab::SWB_S48;
        case 6: case 7: n = 15; return aac_tab::SWB_S24;
        case 8: case 9: case 10: n = 15; return aac_tab::SWB_S16;
        default: n = 15; return aac_tab::SWB_S8;
    }
}

// Leitor de bits MSB-primeiro com espiada de ate 32 bits; ler alem do fim marca `over`.
struct Bits {
    const uint8_t* d = nullptr;
    size_t n = 0, pos = 0;
    bool over = false;
    void init(const uint8_t* p, size_t len) { d = p; n = len; pos = 0; over = false; }
    uint32_t peek(int k) const {
        size_t b = pos >> 3;
        uint64_t v = 0;
        if (b + 8 <= n) { memcpy(&v, d + b, 8); v = __builtin_bswap64(v); }
        else for (int i = 0; i < 8; ++i) v = (v << 8) | (b + static_cast<size_t>(i) < n ? d[b + static_cast<size_t>(i)] : 0);
        return static_cast<uint32_t>((v << (pos & 7)) >> (64 - k));
    }
    void skip(size_t k) { pos += k; if (pos > n * 8) over = true; }
    uint32_t get(int k) { if (k <= 0) return 0; uint32_t v = peek(k); skip(static_cast<size_t>(k)); return v; }
    uint32_t get1() { return get(1); }
    void align() { pos = (pos + 7) & ~static_cast<size_t>(7); if (pos > n * 8) over = true; }
};

// ---------------------------------------------------------------- IMDCT
// DCT-IV de M pontos via FFT complexa de M/2 (pre/pos-rotacao com tabelas), depois o
// desdobramento da IMDCT: y[n] = escala * soma X[k] cos(2pi/N (n + N/4 + 1/2)(k + 1/2)).
struct Mdct {
    int M, h, logh;
    float pre_c[512], pre_s[512], post_c[512], post_s[512], wr[256], wi[256];
    uint16_t rev[512];
    void init(int m, double scale) {
        M = m; h = m / 2; logh = 0;
        while ((1 << logh) < h) ++logh;
        for (int n = 0; n < h; ++n) {
            double a = -kmath::PI * (n + 0.25) / M;
            pre_c[n] = static_cast<float>(kmath::cos(a) * scale);
            pre_s[n] = static_cast<float>(kmath::sin(a) * scale);
            double b = -kmath::PI * n / M;
            post_c[n] = static_cast<float>(kmath::cos(b));
            post_s[n] = static_cast<float>(kmath::sin(b));
            int r = 0;
            for (int i = 0; i < logh; ++i) if (n & (1 << i)) r |= 1 << (logh - 1 - i);
            rev[n] = static_cast<uint16_t>(r);
        }
        for (int j = 0; j < h / 2; ++j) {
            wr[j] = static_cast<float>(kmath::cos(-2 * kmath::PI * j / h));
            wi[j] = static_cast<float>(kmath::sin(-2 * kmath::PI * j / h));
        }
    }
    // X: M coeficientes; y: 2M amostras; tmp: 2M floats de rascunho
    void run(const float* X, float* y, float* tmp) const {
        float* re = tmp;
        float* im = tmp + h;
        for (int n = 0; n < h; ++n) {
            float xr = X[2 * n], xi = X[M - 1 - 2 * n];
            int r = rev[n];
            re[r] = xr * pre_c[n] - xi * pre_s[n];
            im[r] = xr * pre_s[n] + xi * pre_c[n];
        }
        for (int len = 2, step = h / 2; len <= h; len <<= 1, step >>= 1) {
            int half = len / 2;
            for (int i = 0; i < h; i += len)
                for (int k = 0; k < half; ++k) {
                    float cr = wr[k * step], ci = wi[k * step];
                    int a = i + k, b = a + half;
                    float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr; im[a] += ti;
                }
        }
        float* c = y + M;   // DCT-IV na metade final de y (livre ate o desdobramento)
        for (int k = 0; k < h; ++k) {
            float yr = re[k] * post_c[k] - im[k] * post_s[k], yi = re[k] * post_s[k] + im[k] * post_c[k];
            c[2 * k] = yr;
            c[M - 1 - 2 * k] = -yi;
        }
        // desdobramento: y[i] = c[i + M/2] (i < M/2), -c[3M/2 - 1 - i] (M/2 <= i < 3M/2), -c[i - 3M/2],
        // montado no rascunho (re/im ja consumidos) para nao sobrescrever c durante a leitura
        float* o = tmp;
        int q = M / 2;
        for (int i = 0; i < q; ++i) o[i] = c[i + q];
        for (int i = q; i < 3 * q; ++i) o[i] = -c[3 * q - 1 - i];
        for (int i = 3 * q; i < 4 * q; ++i) o[i] = -c[i - 3 * q];
        memcpy(y, o, static_cast<size_t>(2 * M) * sizeof(float));
    }
};

// ---------------------------------------------------------------- tabelas derivadas
// Montadas uma vez; armazenamento estatico zerado (sem construtor nem destrutor).
struct Tables {
    bool ready;
    int used;
    uint32_t pool[6400];
    const uint32_t* book[12];      // 0 = fatores de escala, 1..11 espectrais
    float pow43[POW43_N];
    float pow2q[256];              // 2^(e/4), e = i - 100
    float sine_long[1024], sine_short[128], kbd_long[1024], kbd_short[128];
    float tns3[16], tns4[16];      // seno dos coeficientes TNS (resolucao 3 e 4 bits), indice = valor + 8
    Mdct mdct_long, mdct_short;
};
inline Tables g_tab;

// Tabela de Huffman em dois niveis: 8 bits diretos + subtabelas para codigos longos.
// Entrada folha = (simbolo << 8) | comprimento; subtabela = 0x80000000 | (deslocamento << 8) | bits.
inline const uint32_t* build_vlc(const uint8_t* lens, const uint16_t* c16, const uint32_t* c32, int n) {
    constexpr int P = 8;
    Tables& T = g_tab;
    uint32_t* t = T.pool + T.used;
    int base = T.used;
    if (base + (1 << P) > static_cast<int>(sizeof(T.pool) / 4)) return nullptr;
    T.used += 1 << P;
    for (int i = 0; i < (1 << P); ++i) t[i] = 0;
    uint8_t sub[1 << P] = {0};
    for (int s = 0; s < n; ++s) {
        uint32_t code = c16 ? c16[s] : c32[s];
        int l = lens[s];
        if (l <= P) {
            uint32_t a = code << (P - l), e = (code + 1) << (P - l);
            for (uint32_t i = a; i < e; ++i) t[i] = (static_cast<uint32_t>(s) << 8) | static_cast<uint32_t>(l);
        } else {
            uint32_t pre = code >> (l - P);
            if (l - P > sub[pre]) sub[pre] = static_cast<uint8_t>(l - P);
        }
    }
    for (int p = 0; p < (1 << P); ++p) {
        if (!sub[p]) continue;
        int sz = 1 << sub[p];
        if (T.used + sz > static_cast<int>(sizeof(T.pool) / 4)) return nullptr;
        t[p] = 0x80000000u | (static_cast<uint32_t>(T.used - base) << 8) | sub[p];
        for (int i = 0; i < sz; ++i) T.pool[T.used + i] = 0;
        T.used += sz;
    }
    for (int s = 0; s < n; ++s) {
        uint32_t code = c16 ? c16[s] : c32[s];
        int l = lens[s];
        if (l <= P) continue;
        uint32_t pre = code >> (l - P);
        int sl = sub[pre], rl = l - P;
        uint32_t rest = code & ((1u << rl) - 1);
        uint32_t* st = t + ((t[pre] >> 8) & 0x7FFFFF);
        uint32_t a = rest << (sl - rl), e = (rest + 1) << (sl - rl);
        for (uint32_t i = a; i < e; ++i) st[i] = (static_cast<uint32_t>(s) << 8) | static_cast<uint32_t>(l);
    }
    return t;
}

inline int vlc(Bits& b, const uint32_t* t) {
    uint32_t e = t[b.peek(8)];
    if (e & 0x80000000u) {
        int sl = static_cast<int>(e & 0xFF);
        e = t[((e >> 8) & 0x7FFFFF) + (b.peek(8 + sl) & ((1u << sl) - 1))];
    }
    int l = static_cast<int>(e & 0xFF);
    if (!l) { b.over = true; return 0; }
    b.skip(static_cast<size_t>(l));
    return static_cast<int>(e >> 8);
}

inline void kbd_window(float* w, double alpha, int n) {
    double a2 = (alpha * kmath::PI / n) * (alpha * kmath::PI / n), total = 0;
    auto bessel = [&](int i) {
        double tmp = static_cast<double>(i) * (n - i) * a2, b = 1.0;
        for (int j = 50; j > 0; --j) b = b * tmp / (static_cast<double>(j) * j) + 1;
        return b;
    };
    for (int i = 0; i < n; ++i) total += bessel(i);
    total += 1;
    double acc = 0;
    for (int i = 0; i < n; ++i) { acc += bessel(i); w[i] = static_cast<float>(kmath::sqrt(acc / total)); }
}

inline bool init_tables() {
    Tables& T = g_tab;
    if (T.ready) return T.used > 0;
    T.used = 0;
    using namespace aac_tab;
    T.book[0] = build_vlc(SF_BITS, nullptr, SF_CODES, 121);
    const uint8_t* bl[11] = {BITS1, BITS2, BITS3, BITS4, BITS5, BITS6, BITS7, BITS8, BITS9, BITS10, BITS11};
    const uint16_t* cl[11] = {CODES1, CODES2, CODES3, CODES4, CODES5, CODES6, CODES7, CODES8, CODES9, CODES10, CODES11};
    const int sz[11] = {81, 81, 81, 81, 81, 81, 64, 64, 169, 169, 289};
    for (int i = 0; i < 11; ++i) T.book[i + 1] = build_vlc(bl[i], cl[i], nullptr, sz[i]);
    for (int i = 0; i < 12; ++i) if (!T.book[i]) { T.used = 0; T.ready = true; return false; }
    for (int i = 0; i < POW43_N; ++i) T.pow43[i] = static_cast<float>(i * kmath::pow(i, 1.0 / 3.0));
    for (int i = 0; i < 256; ++i) T.pow2q[i] = static_cast<float>(kmath::pow(2.0, (i - 100) / 4.0));
    for (int i = 0; i < 1024; ++i) T.sine_long[i] = static_cast<float>(kmath::sin(kmath::PI / 2048 * (i + 0.5)));
    for (int i = 0; i < 128; ++i) T.sine_short[i] = static_cast<float>(kmath::sin(kmath::PI / 256 * (i + 0.5)));
    kbd_window(T.kbd_long, 4.0, 1024);
    kbd_window(T.kbd_short, 6.0, 128);
    for (int res = 3; res <= 4; ++res) {
        float* t = res == 3 ? T.tns3 : T.tns4;
        double iq = ((1 << (res - 1)) - 0.5) / (kmath::PI / 2), iqm = ((1 << (res - 1)) + 0.5) / (kmath::PI / 2);
        for (int v = -8; v < 8; ++v) t[v + 8] = static_cast<float>(kmath::sin(v / (v >= 0 ? iq : iqm)));
    }
    T.mdct_long.init(1024, 1.0 / (1024.0 * 32768.0));
    T.mdct_short.init(128, 1.0 / (128.0 * 32768.0));
    T.ready = true;
    return true;
}

struct Ics {
    int seq = 0, shape = 0, max_sfb = 0, num_windows = 1, num_groups = 1, num_swb = 0, tns_max = 0;
    int group_len[8] = {1};
    const uint16_t* swb = nullptr;
};

struct Tns {
    bool present;
    int n_filt[8], length[8][4], order[8][4], dir[8][4];
    float coef[8][4][12];
};

struct Ch {
    float spec[1024];
    float overlap[1024];
    float pcm[1024];       // saida do banco de filtros deste bloco
    int32_t q[1024];
    Ics ics;
    uint8_t cb[512];       // [grupo * 64 + banda]
    float gain[512];
    Tns tns;
    int prev_shape;
};

struct AdtsHdr { int prot_absent, profile, sr, ch, len, rdb, hdr; };
inline bool adts_parse(const uint8_t* p, size_t avail, AdtsHdr& h) {
    if (avail < 7 || p[0] != 0xFF || (p[1] & 0xF6) != 0xF0) return false;
    h.prot_absent = p[1] & 1;
    h.profile = p[2] >> 6;
    h.sr = (p[2] >> 2) & 0xF;
    h.ch = ((p[2] & 1) << 2) | (p[3] >> 6);
    h.len = ((p[3] & 3) << 11) | (p[4] << 3) | (p[5] >> 5);
    h.rdb = p[6] & 3;
    h.hdr = 7 + (h.prot_absent ? 0 : 2 + 2 * h.rdb);
    return h.sr < 13 && h.len >= h.hdr && static_cast<size_t>(h.len) <= avail;
}

// AudioSpecificConfig (esds do MP4): perfil, taxa e canais da camada AAC-LC.
struct Asc { int aot = 0, sr = -1, ch = 0; bool sbr = false; const char* err = nullptr; };
inline Asc parse_asc(const uint8_t* p, size_t n) {
    Asc a;
    Bits b;
    b.init(p, n);
    auto aot = [&]() { int t = static_cast<int>(b.get(5)); return t == 31 ? 32 + static_cast<int>(b.get(6)) : t; };
    auto rate = [&]() { int i = static_cast<int>(b.get(4)); if (i == 15) { uint32_t r = b.get(24); i = -1; for (int k = 0; k < 13; ++k) if (RATES[k] == r) i = k; } return i; };
    a.aot = aot();
    a.sr = rate();
    a.ch = static_cast<int>(b.get(4));
    if (a.aot == 5 || a.aot == 29) { a.sbr = true; rate(); a.aot = aot(); }
    if (b.over || n < 2) a.err = "configuracao AAC (esds) truncada";
    else if (a.aot == 1) a.err = "AAC Main (predicao) nao suportado";
    else if (a.aot == 3) a.err = "AAC SSR nao suportado";
    else if (a.aot == 4) a.err = "AAC LTP nao suportado";
    else if (a.aot != 2) a.err = "perfil de audio MPEG-4 nao suportado (so AAC-LC e a camada base do HE-AAC)";
    else if (a.sr < 0 || a.sr > 12) a.err = "taxa de amostragem AAC fora da tabela";
    else if (b.get1()) a.err = "quadros AAC de 960 amostras nao suportados";
    else if (a.ch < 1 || a.ch > 7) a.err = "configuracao de canais AAC (PCE) nao suportada no MP4";
    return a;
}

// Configuracao de uma faixa de MP4: o esds quando existe; AAC-LC MPEG-2 sem esds usa taxa/canais.
inline Asc asc_for(const uint8_t* cfg, size_t cfg_len, uint32_t rate, uint32_t channels) {
    if (cfg && cfg_len >= 2) return parse_asc(cfg, cfg_len);
    Asc a;
    a.aot = 2;
    for (int k = 0; k < 13; ++k) if (RATES[k] == rate) a.sr = k;
    a.ch = static_cast<int>(channels);
    if (a.sr < 0) a.err = "taxa de amostragem AAC fora da tabela";
    else if (a.ch < 1 || a.ch > 6) a.err = "configuracao de canais AAC nao suportada";
    return a;
}

// Embrulha um quadro AAC cru (amostra de MP4) num cabecalho ADTS de 7 bytes.
inline bool adts_wrap(kbuf& es, const Asc& a, const uint8_t* s, size_t len) {
    size_t fl = len + 7;
    if (fl > 8191) return false;
    uint8_t h[7] = {0xFF, 0xF1, static_cast<uint8_t>(((a.aot - 1) << 6) | (a.sr << 2) | (a.ch >> 2)),
                    static_cast<uint8_t>(((a.ch & 3) << 6) | (fl >> 11)), static_cast<uint8_t>((fl >> 3) & 0xFF),
                    static_cast<uint8_t>(((fl & 7) << 5) | 0x1F), 0xFC};
    return es.append(h, 7) && es.append(s, len);
}

} // namespace aacd

class AacDecoder : public Decoder {
public:
    // Contadores de ferramentas usadas (os testes provam que cada uma foi exercitada).
    struct Stats { uint32_t blocks, short_win, tns, pns_bands, is_bands, ms_bands, pulses, cce, kbd; };
    Stats stats{};
    bool open(const uint8_t* d, size_t n) override {
        if (!aacd::init_tables()) return fail("tabelas AAC");
        d_ = d; n_ = n;
        size_t p = 0;
        if (n >= 10 && !memcmp(d, "ID3", 3)) {
            size_t sz = (static_cast<size_t>(d[6] & 0x7F) << 21) | (static_cast<size_t>(d[7] & 0x7F) << 14) | (static_cast<size_t>(d[8] & 0x7F) << 7) | (d[9] & 0x7F);
            id3v2_parse(meta_, d, kstd::min_u64(n, 10 + sz), d[3]);
            p = 10 + sz + ((d[5] & 0x10) ? 10 : 0);
        }
        aacd::AdtsHdr h0{};
        bool found = false;
        for (; p + 7 <= n; ++p) {
            aacd::AdtsHdr h;
            if (!aacd::adts_parse(d + p, n - p, h)) continue;
            size_t q = p + static_cast<size_t>(h.len);
            aacd::AdtsHdr h2;
            if (q + 7 <= n && !(aacd::adts_parse(d + q, n - q, h2) && same(h, h2))) continue;
            h0 = h; found = true;
            break;
        }
        if (!found) return fail("nenhum quadro ADTS (AAC) encontrado");
        if (h0.profile != 1) return fail(h0.profile == 0 ? "AAC Main (predicao) nao suportado" : h0.profile == 2 ? "AAC SSR nao suportado" : "AAC LTP nao suportado");
        idx_.clear();
        uint32_t blocks = 0;
        while (p + 7 <= n) {
            aacd::AdtsHdr h;
            if (aacd::adts_parse(d + p, n - p, h) && same(h, h0) && p <= 0xFFFFFFFFu) {
                if (!idx_.push(Frm{static_cast<uint32_t>(p), blocks})) return fail("sem memoria");
                blocks += static_cast<uint32_t>(h.rdb + 1);
                p += static_cast<size_t>(h.len);
            } else ++p;   // lixo entre quadros: ressincroniza no proximo cabecalho
        }
        sr_ = h0.sr;
        rate_ = aacd::RATES[sr_];
        cfg_ = h0.ch;
        static constexpr uint8_t CH_OF_CFG[8] = {2, 1, 2, 3, 4, 5, 6, 8};   // 0 = PCE no fluxo (assume estereo)
        src_ch_ = CH_OF_CFG[cfg_];
        out_ch_ = src_ch_ == 1 ? 1 : 2;
        bits_ = 16;
        total_ = static_cast<uint64_t>(blocks) * 1024;
        kbps_ = total_ ? static_cast<uint32_t>(static_cast<uint64_t>(n) * 8 * rate_ / total_ / 1000) : 0;
        if (!ch_) {
            ch_ = static_cast<aacd::Ch*>(kmalloc(sizeof(aacd::Ch) * (aacd::MAX_CH + 1)));
            if (!ch_) return fail("sem memoria");
        }
        if (!outp_[0]) {
            for (int c = 0; c < 2; ++c) { outp_[c] = static_cast<float*>(kmalloc(4096 * sizeof(float))); if (!outp_[c]) return fail("sem memoria"); }
            tmp_ = static_cast<float*>(kmalloc(2048 * 2 * sizeof(float)));
            if (!tmp_) return fail("sem memoria");
        }
        rewind();
        // primeiros quadros como prova: erros de perfil/sintaxe aparecem ja na abertura
        bad_frames_ = 0;
        size_t trial = kstd::min_u64(idx_.size, 4);
        for (size_t i = 0; i < trial; ++i) next_block();
        if (trial && bad_frames_ == trial) return fail(frame_err_ ? frame_err_ : "quadro AAC invalido");
        bad_frames_ = 0;
        frame_err_ = nullptr;
        stats = Stats{};
        rewind();
        return true;
    }
    bool rewind() override {
        next_ = 0;
        rnd_ = 0x1f2e3d4c;
        reset_state();
        reset_pending();
        return true;
    }
    // Fluxo continuo (radio/TV ao vivo): abre o proximo bloco ADTS mantendo a sobreposicao
    // MDCT (overlap + forma da janela) e o gerador de ruido do PNS do bloco anterior. Com open() comum, a primeira metade
    // de janela de cada bloco saia sem a soma de sobreposicao (clique a cada bloco).
    // A memoria d/n tem de continuar valida enquanto o bloco toca (como em open()).
    bool open_next(const uint8_t* d, size_t n) {
        if (!ch_ || !outp_[0] || !tmp_) return open(d, n);
        const int MAXC = aacd::MAX_CH + 1;
        float* ov = static_cast<float*>(kmalloc(sizeof(float) * 1024 * static_cast<size_t>(MAXC)));
        int shp[aacd::MAX_CH + 1];
        if (ov) for (int c = 0; c < MAXC; ++c) { memcpy(ov + c * 1024, ch_[c].overlap, sizeof(float) * 1024); shp[c] = ch_[c].prev_shape; }
        int psr = sr_, pcfg = cfg_;
        uint32_t prnd = rnd_;                                    // gerador do PNS (ruido perceptual) continua
        bool ok = open(d, n);
        if (ok && ov && psr == sr_ && pcfg == cfg_) {
            for (int c = 0; c < MAXC; ++c) { memcpy(ch_[c].overlap, ov + c * 1024, sizeof(float) * 1024); ch_[c].prev_shape = shp[c]; }
            rnd_ = prnd;
            ++continued_;
        }
        if (ov) kfree(ov);
        return ok;
    }
    uint32_t continued_blocks() const { return continued_; }

    void release() override {
        continued_ = 0;
        if (ch_) { kfree(ch_); ch_ = nullptr; }
        for (int c = 0; c < 2; ++c) if (outp_[c]) { kfree(outp_[c]); outp_[c] = nullptr; }
        if (tmp_) { kfree(tmp_); tmp_ = nullptr; }
        idx_.release();
        Decoder::release();
    }
    const char* codec_name() const override { return sbr_ ? "AAC-LC (camada base de HE-AAC, sem SBR)" : "AAC-LC"; }
    uint32_t bad_frames() const { return bad_frames_; }
    const char* frame_error() const { return frame_err_; }

protected:
    bool next_block() override {
        if (next_ >= idx_.size) return false;
        const uint8_t* f = d_ + idx_[next_].off;
        aacd::AdtsHdr h;
        if (!aacd::adts_parse(f, n_ - idx_[next_].off, h)) { ++next_; return false; }
        ++next_;
        int blocks = h.rdb + 1;
        aacd::Bits b;
        b.init(f + h.hdr, static_cast<size_t>(h.len - h.hdr));
        int k = 0;
        for (; k < blocks; ++k) {
            float* o[2] = {outp_[0] + k * 1024, outp_[1] + k * 1024};
            if (!raw_block(b, o)) {
                ++bad_frames_;
                reset_state();             // quadro perdido: silencio e sobreposicao recomecada
                break;
            }
            if (!h.prot_absent && h.rdb) b.skip(16);
        }
        for (int j = k; j < blocks; ++j) for (int c = 0; c < 2; ++c) memset(outp_[c] + j * 1024, 0, 1024 * sizeof(float));
        return push_planar_float(outp_, blocks * 1024);
    }
    // Busca: reposiciona no bloco anterior ao alvo (aquecimento da sobreposicao).
    bool rewind_fast(uint64_t frame) override {
        if (!idx_.size) return false;
        uint64_t blk = frame / 1024;
        size_t lo = 0, hi = idx_.size;
        while (hi - lo > 1) { size_t m = (lo + hi) / 2; if (idx_[m].blk <= blk) lo = m; else hi = m; }
        if (lo > 0) --lo;
        next_ = lo;
        reset_state();
        pend_pos_ = pend_frames_ = 0;
        decoded_frames_ = static_cast<uint64_t>(idx_[lo].blk) * 1024;
        return true;
    }

private:
    struct Frm { uint32_t off, blk; };
    static bool same(const aacd::AdtsHdr& a, const aacd::AdtsHdr& b) { return a.profile == b.profile && a.sr == b.sr && a.ch == b.ch; }

    void reset_state() {
        if (!ch_) return;
        for (int c = 0; c <= aacd::MAX_CH; ++c) { memset(ch_[c].overlap, 0, sizeof(ch_[c].overlap)); ch_[c].prev_shape = 0; }
    }
    bool err(const char* e) { frame_err_ = e; return false; }

    // ------------------------------------------------------------ sintaxe
    bool ics_info(aacd::Bits& b, aacd::Ics& s) {
        b.get1();                                   // reservado
        s.seq = static_cast<int>(b.get(2));
        s.shape = static_cast<int>(b.get1());
        s.num_groups = 1;
        s.group_len[0] = 1;
        if (s.seq == aacd::EIGHT_SHORT) {
            s.max_sfb = static_cast<int>(b.get(4));
            int grouping = static_cast<int>(b.get(7));
            s.num_windows = 8;
            for (int i = 0; i < 7; ++i) {
                if (grouping & (1 << (6 - i))) ++s.group_len[s.num_groups - 1];
                else s.group_len[s.num_groups++] = 1;
            }
            s.swb = aacd::swb_short(sr_, s.num_swb);
            s.tns_max = aacd::TNS_MAX_SHORT[sr_];
            ++stats.short_win;
        } else {
            s.max_sfb = static_cast<int>(b.get(6));
            s.num_windows = 1;
            s.swb = aacd::swb_long(sr_, s.num_swb);
            s.tns_max = aacd::TNS_MAX_LONG[sr_];
            if (b.get1()) return err("predicao (AAC Main/LTP) nao suportada");
        }
        if (s.max_sfb > s.num_swb) return err("max_sfb maior que o numero de bandas");
        if (s.shape) ++stats.kbd;
        return !b.over || err("quadro truncado");
    }

    bool section_data(aacd::Bits& b, aacd::Ch& c) {
        const aacd::Ics& s = c.ics;
        int bits = s.seq == aacd::EIGHT_SHORT ? 3 : 5, esc = (1 << bits) - 1;
        for (int g = 0; g < s.num_groups; ++g) {
            int k = 0;
            while (k < s.max_sfb) {
                int cb = static_cast<int>(b.get(4));
                if (cb == 12) return err("livro de Huffman 12 (reservado)");
                int len = 0, inc;
                do { inc = static_cast<int>(b.get(bits)); len += inc; } while (inc == esc && !b.over);
                if (b.over) return err("quadro truncado");
                if (k + len > s.max_sfb) return err("secoes alem de max_sfb");
                for (int i = 0; i < len; ++i) c.cb[g * 64 + k + i] = static_cast<uint8_t>(cb);
                k += len;
            }
        }
        return true;
    }

    bool scalefactors(aacd::Bits& b, aacd::Ch& c, int global_gain) {
        const aacd::Ics& s = c.ics;
        const uint32_t* sfb = aacd::g_tab.book[0];
        int off0 = global_gain, off1 = global_gain - 90, off2 = 0;
        bool first_noise = true;
        for (int g = 0; g < s.num_groups; ++g)
            for (int i = 0; i < s.max_sfb; ++i) {
                int idx = g * 64 + i, cb = c.cb[idx];
                if (cb == 0) c.gain[idx] = 0;
                else if (cb == aacd::INTENSITY_HCB || cb == aacd::INTENSITY_HCB2) {
                    ++stats.is_bands;
                    off2 += aacd::vlc(b, sfb) - 60;
                    int e = kstd::clamp_i32(off2, -155, 100);
                    c.gain[idx] = aacd::g_tab.pow2q[-e + 100];
                } else if (cb == aacd::NOISE_HCB) {
                    ++stats.pns_bands;
                    if (first_noise) { off1 += static_cast<int>(b.get(9)) - 256; first_noise = false; }
                    else off1 += aacd::vlc(b, sfb) - 60;
                    int e = kstd::clamp_i32(off1, -100, 155);
                    c.gain[idx] = aacd::g_tab.pow2q[e + 100];
                } else {
                    off0 += aacd::vlc(b, sfb) - 60;
                    if (off0 < 0 || off0 > 255) return err("fator de escala fora da faixa");
                    c.gain[idx] = aacd::g_tab.pow2q[off0];   // 2^((sf - 100)/4)
                }
            }
        return !b.over || err("quadro truncado");
    }

    bool tns_data(aacd::Bits& b, aacd::Ch& c) {
        const aacd::Ics& s = c.ics;
        bool is8 = s.seq == aacd::EIGHT_SHORT;
        int max_order = is8 ? 7 : 12;
        aacd::Tns& t = c.tns;
        for (int w = 0; w < s.num_windows; ++w) {
            t.n_filt[w] = static_cast<int>(b.get(is8 ? 1 : 2));
            if (!t.n_filt[w]) continue;
            int res = static_cast<int>(b.get1()) + 3;
            for (int f = 0; f < t.n_filt[w]; ++f) {
                t.length[w][f] = static_cast<int>(b.get(is8 ? 4 : 6));
                t.order[w][f] = static_cast<int>(b.get(is8 ? 3 : 5));
                if (t.order[w][f] > max_order) return err("ordem de filtro TNS acima do maximo");
                if (!t.order[w][f]) continue;
                t.dir[w][f] = static_cast<int>(b.get1());
                int compress = static_cast<int>(b.get1());
                int bits = res - compress;
                const float* map = res == 3 ? aacd::g_tab.tns3 : aacd::g_tab.tns4;
                for (int i = 0; i < t.order[w][f]; ++i) {
                    int v = static_cast<int>(b.get(bits));
                    if (v & (1 << (bits - 1))) v -= 1 << bits;      // complemento de dois
                    t.coef[w][f][i] = map[v + 8];
                }
            }
        }
        return !b.over || err("quadro truncado");
    }

    bool spectral(aacd::Bits& b, aacd::Ch& c) {
        const aacd::Ics& s = c.ics;
        memset(c.q, 0, sizeof(c.q));
        int win = 0;
        for (int g = 0; g < s.num_groups; ++g) {
            int glen = s.group_len[g];
            for (int i = 0; i < s.max_sfb; ++i) {
                int cb = c.cb[g * 64 + i];
                if (cb == 0 || cb >= aacd::NOISE_HCB) continue;
                const uint32_t* t = aacd::g_tab.book[cb];
                int lo = s.swb[i], hi = s.swb[i + 1];
                for (int w = 0; w < glen; ++w) {
                    int32_t* q = c.q + (win + w) * 128;
                    if (cb <= 4) {
                        for (int k = lo; k < hi; k += 4) {
                            int idx = aacd::vlc(b, t);
                            int v[4] = {idx / 27, (idx / 9) % 3, (idx / 3) % 3, idx % 3};
                            for (int j = 0; j < 4; ++j) {
                                if (cb <= 2) v[j] -= 1;
                                else if (v[j] && b.get1()) v[j] = -v[j];
                                q[k + j] = v[j];
                            }
                        }
                    } else {
                        int mod = cb <= 6 ? 9 : cb <= 8 ? 8 : cb <= 10 ? 13 : 17;
                        for (int k = lo; k < hi; k += 2) {
                            int idx = aacd::vlc(b, t);
                            int y = idx / mod, z = idx % mod;
                            if (cb <= 6) { y -= 4; z -= 4; }
                            else {
                                bool sy = y && b.get1();
                                bool sz = z && b.get1();
                                if (cb == 11) {
                                    if (y == 16 && !escape(b, y)) return err("escape espectral invalido");
                                    if (z == 16 && !escape(b, z)) return err("escape espectral invalido");
                                }
                                if (sy) y = -y;
                                if (sz) z = -z;
                            }
                            q[k] = y;
                            q[k + 1] = z;
                        }
                    }
                    if (b.over) return err("quadro truncado");
                }
            }
            win += glen;
        }
        return true;
    }
    static bool escape(aacd::Bits& b, int& v) {
        int n = 0;
        while (b.get1()) { if (++n > 8 || b.over) return false; }
        v = (1 << (n + 4)) + static_cast<int>(b.get(n + 4));
        return true;
    }

    // Um canal: ganho global, [ics_info], secoes, fatores, pulsos, TNS, espectro, inversa.
    bool ics(aacd::Bits& b, aacd::Ch& c, bool common) {
        int gg = static_cast<int>(b.get(8));
        if (!common && !ics_info(b, c.ics)) return false;
        if (!section_data(b, c) || !scalefactors(b, c, gg)) return false;
        const aacd::Ics& s = c.ics;
        int npulse = 0, ppos[4] = {0}, pamp[4] = {0};
        if (b.get1()) {
            if (s.seq == aacd::EIGHT_SHORT) return err("pulsos em janela curta");
            npulse = static_cast<int>(b.get(2)) + 1;
            ++stats.pulses;
            int start = static_cast<int>(b.get(6));
            if (start >= s.num_swb) return err("pulso fora das bandas");
            int k = s.swb[start];
            for (int i = 0; i < npulse; ++i) {
                k += static_cast<int>(b.get(5));
                if (k >= s.swb[s.num_swb]) return err("pulso fora do espectro");
                ppos[i] = k;
                pamp[i] = static_cast<int>(b.get(4));
            }
        }
        c.tns.present = b.get1();
        if (c.tns.present) ++stats.tns;
        if (c.tns.present && !tns_data(b, c)) return false;
        if (b.get1()) return err("controle de ganho (AAC SSR) nao suportado");
        if (!spectral(b, c)) return false;
        for (int i = 0; i < npulse; ++i) {
            int band = 0;
            while (s.swb[band + 1] <= ppos[i]) ++band;
            if (band >= s.max_sfb) continue;
            int cb = c.cb[band];
            if (cb == 0 || cb >= aacd::NOISE_HCB) continue;
            int32_t& q = c.q[ppos[i]];
            q = q > 0 ? q + pamp[i] : q - pamp[i];
        }
        // quantizacao inversa e ruido (PNS)
        memset(c.spec, 0, sizeof(c.spec));
        const float* p43 = aacd::g_tab.pow43;
        int win = 0;
        for (int g = 0; g < s.num_groups; ++g) {
            int glen = s.group_len[g];
            for (int i = 0; i < s.max_sfb; ++i) {
                int idx = g * 64 + i, cb = c.cb[idx];
                if (cb == 0 || cb == aacd::INTENSITY_HCB || cb == aacd::INTENSITY_HCB2) continue;
                int lo = s.swb[i], hi = s.swb[i + 1];
                float gain = c.gain[idx];
                for (int w = 0; w < glen; ++w) {
                    float* o = c.spec + (win + w) * 128;
                    if (cb == aacd::NOISE_HCB) {
                        float e = 0;
                        for (int k = lo; k < hi; ++k) {
                            rnd_ = rnd_ * 1664525u + 1013904223u;
                            o[k] = static_cast<float>(static_cast<int32_t>(rnd_));
                            e += o[k] * o[k];
                        }
                        float sc = e > 0 ? gain / static_cast<float>(kmath::sqrt(e)) : 0.0f;
                        for (int k = lo; k < hi; ++k) o[k] *= sc;
                    } else {
                        const int32_t* q = c.q + (win + w) * 128;
                        for (int k = lo; k < hi; ++k) {
                            int32_t v = q[k];
                            if (!v) continue;
                            int a = v < 0 ? -v : v;
                            if (a >= aacd::POW43_N) a = aacd::POW43_N - 1;
                            o[k] = v < 0 ? -p43[a] * gain : p43[a] * gain;
                        }
                    }
                }
            }
            win += glen;
        }
        return !b.over || err("quadro truncado");
    }

    bool cpe(aacd::Bits& b, aacd::Ch& L, aacd::Ch& R) {
        bool common = b.get1();
        int ms = 0;
        memset(ms_used_, 0, sizeof(ms_used_));
        if (common) {
            if (!ics_info(b, L.ics)) return false;
            R.ics = L.ics;
            ms = static_cast<int>(b.get(2));
            if (ms == 3) return err("ms_mask_present = 3 (reservado)");
            for (int g = 0; g < L.ics.num_groups; ++g)
                for (int i = 0; i < L.ics.max_sfb; ++i) ms_used_[g * 64 + i] = static_cast<uint8_t>(ms == 2 ? 1 : (ms == 1 ? b.get1() : 0));
        }
        if (!ics(b, L, common) || !ics(b, R, common)) return false;
        if (common && ms) {
            const aacd::Ics& s = L.ics;
            int win = 0;
            for (int g = 0; g < s.num_groups; ++g) {
                for (int i = 0; i < s.max_sfb; ++i) {
                    int idx = g * 64 + i;
                    if (!ms_used_[idx] || L.cb[idx] >= aacd::NOISE_HCB || R.cb[idx] >= aacd::NOISE_HCB) continue;
                    ++stats.ms_bands;
                    for (int w = 0; w < s.group_len[g]; ++w)
                        for (int k = s.swb[i]; k < s.swb[i + 1]; ++k) {
                            float* l = &L.spec[(win + w) * 128 + k];
                            float* r = &R.spec[(win + w) * 128 + k];
                            float m = *l, sd = *r;
                            *l = m + sd;
                            *r = m - sd;
                        }
                }
                win += s.group_len[g];
            }
        }
        // estereo de intensidade: direito = esquerdo * 2^(-pos/4) * sinal
        const aacd::Ics& s = R.ics;
        int win = 0;
        for (int g = 0; g < s.num_groups; ++g) {
            for (int i = 0; i < s.max_sfb; ++i) {
                int idx = g * 64 + i, cb = R.cb[idx];
                if (cb != aacd::INTENSITY_HCB && cb != aacd::INTENSITY_HCB2) continue;
                float sc = R.gain[idx] * (cb == aacd::INTENSITY_HCB ? 1.0f : -1.0f);
                if (ms == 1 && ms_used_[idx]) sc = -sc;
                for (int w = 0; w < s.group_len[g]; ++w)
                    for (int k = s.swb[i]; k < s.swb[i + 1]; ++k) R.spec[(win + w) * 128 + k] = L.spec[(win + w) * 128 + k] * sc;
            }
            win += s.group_len[g];
        }
        return true;
    }

    // CCE (acoplamento): lido por completo para manter o fluxo de bits e o gerador de
    // ruido em sincronia, mas o sinal acoplado nao e aplicado (raro em AAC-LC real).
    bool cce(aacd::Bits& b) {
        ++stats.cce;
        int point = 2 * static_cast<int>(b.get1());
        int ncoupled = static_cast<int>(b.get(3)), ngain = 0;
        for (int c = 0; c <= ncoupled; ++c) {
            ++ngain;
            bool is_cpe = b.get1();
            b.get(4);
            if (is_cpe && b.get(2) == 3) ++ngain;
        }
        point += (b.get1() || (point >> 1)) ? 1 : 0;
        b.get(3);                                    // sinal + escala do ganho
        aacd::Ch& c = ch_[aacd::MAX_CH];
        if (!ics(b, c, false)) return false;
        for (int k = 1; k < ngain; ++k) {
            bool cge = point == 3 ? true : b.get1();
            if (cge) aacd::vlc(b, aacd::g_tab.book[0]);
            if (point == 3) continue;
            for (int g = 0; g < c.ics.num_groups; ++g)
                for (int i = 0; i < c.ics.max_sfb; ++i)
                    if (c.cb[g * 64 + i] && !cge) aacd::vlc(b, aacd::g_tab.book[0]);
        }
        return !b.over || err("quadro truncado");
    }

    bool pce(aacd::Bits& b) {
        b.get(4); b.get(2); b.get(4);
        int nf = static_cast<int>(b.get(4)), ns = static_cast<int>(b.get(4)), nb = static_cast<int>(b.get(4));
        int nl = static_cast<int>(b.get(2)), na = static_cast<int>(b.get(3)), nc = static_cast<int>(b.get(4));
        if (b.get1()) b.get(4);
        if (b.get1()) b.get(4);
        if (b.get1()) b.get(3);
        for (int i = 0; i < nf + ns + nb; ++i) { b.get1(); b.get(4); }
        b.skip(static_cast<size_t>(4 * nl + 4 * na + 5 * nc));
        b.align();
        b.skip(8 * static_cast<size_t>(b.get(8)));
        return !b.over || err("PCE truncado");
    }

    // TNS: filtro todo-polos sobre os coeficientes (direcao e faixa por filtro).
    void apply_tns(aacd::Ch& c) {
        const aacd::Ics& s = c.ics;
        int mmm = kstd::min_i32(s.tns_max, s.max_sfb);
        if (!mmm) return;
        for (int w = 0; w < s.num_windows; ++w) {
            int bottom = s.num_swb;
            for (int f = 0; f < c.tns.n_filt[w]; ++f) {
                int top = bottom;
                bottom = kstd::max_i32(0, top - c.tns.length[w][f]);
                int order = c.tns.order[w][f];
                if (!order) continue;
                float lpc[13], tmp[13];
                lpc[0] = 1;
                for (int m = 1; m <= order; ++m) {
                    float k = c.tns.coef[w][f][m - 1];
                    for (int i = 1; i < m; ++i) tmp[i] = lpc[i] + k * lpc[m - i];
                    for (int i = 1; i < m; ++i) lpc[i] = tmp[i];
                    lpc[m] = k;
                }
                int start = s.swb[kstd::min_i32(bottom, mmm)], end = s.swb[kstd::min_i32(top, mmm)];
                int size = end - start;
                if (size <= 0) continue;
                int inc = 1;
                if (c.tns.dir[w][f]) { inc = -1; start = end - 1; }
                float* x = c.spec + w * 128;
                for (int m = 0, p = start; m < size; ++m, p += inc) {
                    float y = x[p];
                    int lim = m < order ? m : order;
                    for (int i = 1; i <= lim; ++i) y -= x[p - i * inc] * lpc[i];
                    x[p] = y;
                }
            }
        }
    }

    // IMDCT + janelas + sobreposicao: 1024 amostras novas por canal.
    void filterbank(aacd::Ch& c, float* out) {
        const aacd::Tables& T = aacd::g_tab;
        const aacd::Ics& s = c.ics;
        const float* lw_prev = c.prev_shape ? T.kbd_long : T.sine_long;
        const float* lw_cur = s.shape ? T.kbd_long : T.sine_long;
        const float* sw_prev = c.prev_shape ? T.kbd_short : T.sine_short;
        const float* sw_cur = s.shape ? T.kbd_short : T.sine_short;
        float* z = tmp_;            // 2048
        float* scratch = tmp_ + 2048;
        if (s.seq != aacd::EIGHT_SHORT) {
            T.mdct_long.run(c.spec, z, scratch);
            if (s.seq == aacd::LONG_STOP) {
                for (int n = 0; n < 448; ++n) z[n] = 0;
                for (int n = 0; n < 128; ++n) z[448 + n] *= sw_prev[n];
            } else for (int n = 0; n < 1024; ++n) z[n] *= lw_prev[n];
            if (s.seq == aacd::LONG_START) {
                for (int n = 0; n < 128; ++n) z[1472 + n] *= sw_cur[127 - n];
                for (int n = 1600; n < 2048; ++n) z[n] = 0;
            } else for (int n = 0; n < 1024; ++n) z[1024 + n] *= lw_cur[1023 - n];
        } else {
            float sh[256];
            memset(z, 0, 2048 * sizeof(float));
            for (int w = 0; w < 8; ++w) {
                T.mdct_short.run(c.spec + w * 128, sh, scratch);
                const float* rise = w == 0 ? sw_prev : sw_cur;
                float* zz = z + 448 + w * 128;
                for (int n = 0; n < 128; ++n) zz[n] += sh[n] * rise[n];
                for (int n = 0; n < 128; ++n) zz[128 + n] += sh[128 + n] * sw_cur[127 - n];
            }
        }
        for (int n = 0; n < 1024; ++n) out[n] = z[n] + c.overlap[n];
        memcpy(c.overlap, z + 1024, 1024 * sizeof(float));
        c.prev_shape = s.shape;
    }

    // Um raw_data_block: elementos ate ID_END, depois banco de filtros e mistura.
    bool raw_block(aacd::Bits& b, float* const* out) {
        int nch = 0;
        int8_t kind[aacd::MAX_CH];   // 0 SCE, 1 CPE-esq, 2 CPE-dir, 3 LFE
        for (int guard = 0; guard < 64; ++guard) {
            if (b.over) return err("quadro truncado");
            int id = static_cast<int>(b.get(3));
            if (id == 7) {
                b.align();
                if (!nch) return err("quadro sem canais");
                for (int c = 0; c < nch; ++c) {
                    if (ch_[c].tns.present) apply_tns(ch_[c]);
                    filterbank(ch_[c], ch_[c].pcm);
                }
                mix(nch, kind, out);
                ++stats.blocks;
                return true;
            }
            switch (id) {
                case 0: case 3: {
                    b.get(4);
                    if (nch >= aacd::MAX_CH) return err("canais demais");
                    if (!ics(b, ch_[nch], false)) return false;
                    kind[nch++] = static_cast<int8_t>(id == 3 ? 3 : 0);
                    break;
                }
                case 1: {
                    b.get(4);
                    if (nch + 2 > aacd::MAX_CH) return err("canais demais");
                    if (!cpe(b, ch_[nch], ch_[nch + 1])) return false;
                    kind[nch] = 1; kind[nch + 1] = 2;
                    nch += 2;
                    break;
                }
                case 2: if (!cce(b)) return false; break;
                case 4: {
                    b.get(4);
                    bool align = b.get1();
                    size_t cnt = b.get(8);
                    if (cnt == 255) cnt += b.get(8);
                    if (align) b.align();
                    b.skip(8 * cnt);
                    break;
                }
                case 5: if (!pce(b)) return false; break;
                case 6: {
                    size_t cnt = b.get(4);
                    if (cnt == 15) cnt += b.get(8) - 1;
                    if (cnt && (b.peek(4) == 0xD || b.peek(4) == 0xE)) sbr_ = true;   // EXT_SBR_DATA(_CRC)
                    b.skip(8 * cnt);
                    break;
                }
            }
        }
        return err("elementos demais no quadro");
    }

    // Saida: mono/estereo direto; 3 a 8 canais -> estereo (centro e surround a -3 dB).
    void mix(int nch, const int8_t* kind, float* const* out) {
        float* src[aacd::MAX_CH];
        for (int c = 0; c < nch; ++c) src[c] = ch_[c].pcm;
        if (out_ch_ == 1) { memcpy(out[0], src[0], 1024 * sizeof(float)); return; }
        int fl = -1, cen = -1, nsce = 0, ncpe = 0;
        for (int c = 0; c < nch; ++c) {
            if (kind[c] == 1) { if (fl < 0) fl = c; ++ncpe; }
            if (kind[c] == 0) { if (cen < 0) cen = c; ++nsce; }
        }
        if (fl >= 0 && nch == 2) {
            memcpy(out[0], src[fl], 1024 * sizeof(float));
            memcpy(out[1], src[fl + 1], 1024 * sizeof(float));
            return;
        }
        if (fl < 0) {                                  // so SCEs: mono duplicado ou par de monos
            int r = nsce >= 2 ? cen + 1 : cen;
            while (r < nch && kind[r] != 0) ++r;
            if (r >= nch) r = cen;
            memcpy(out[0], src[cen], 1024 * sizeof(float));
            memcpy(out[1], src[r], 1024 * sizeof(float));
            return;
        }
        constexpr float C = 0.70710678f;
        // soma dos pesos de todos os canais mixados (7.1 tem dois pares alem do frontal): sem estouro
        float wsum = 1.0f + (cen >= 0 ? C : 0.0f) + (ncpe > 1 ? C * static_cast<float>(ncpe - 1) : 0.0f) + (nsce > 1 ? 0.5f * static_cast<float>(nsce - 1) : 0.0f);
        float norm = 1.0f / wsum;
        for (int n = 0; n < 1024; ++n) {
            float l = src[fl][n], r = src[fl + 1][n];
            if (cen >= 0) { l += C * src[cen][n]; r += C * src[cen][n]; }
            for (int c = 0; c < nch; ++c) {
                if (kind[c] == 1 && c != fl) { l += C * src[c][n]; r += C * src[c + 1][n]; }
                else if (kind[c] == 0 && c != cen) { l += 0.5f * src[c][n]; r += 0.5f * src[c][n]; }
            }
            out[0][n] = l * norm;
            out[1][n] = r * norm;
        }
    }

    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    kvec<Frm> idx_{};
    size_t next_ = 0;
    int sr_ = 4, cfg_ = 2;
    uint32_t continued_ = 0;
    aacd::Ch* ch_ = nullptr;
    float* outp_[2] = {nullptr, nullptr};
    float* tmp_ = nullptr;
    uint8_t ms_used_[512] = {0};
    uint32_t rnd_ = 0x1f2e3d4c;
    uint32_t bad_frames_ = 0;
    const char* frame_err_ = nullptr;
    bool sbr_ = false;
};

} // namespace audio

