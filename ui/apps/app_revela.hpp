#pragma once
// Revela — edição de vídeo e correção de cor com emulação de película nativa.
//
//  * Linha do tempo com clipes de vídeo GVQ (quadros QOI, formato do GiraOS)
//    e fotos (PNG/BMP/QOI/PPM, com movimento lento de câmera).
//  * Correção primária por clipe: rodas Lift/Gamma/Gain, exposição,
//    temperatura, matiz, contraste com pivô e saturação.
//  * Película (modelo físico simplificado, aplicado na linha do tempo):
//    curva característica do negativo por camada (R, G, B), acoplamento
//    entre camadas, cópia em filme positivo com equilíbrio automático de
//    cinza, divisão de tons do estoque, halação (vermelha) e bloom nos
//    realces, grão dependente da densidade, vinheta, trepidação do
//    quadro (gate weave) e respiração de exposição.
//    Os perfis são modelados e ajustados a olho: NÃO são medições de
//    filmes comerciais.
//  * Cor por LUT 3D 33³ (trilinear) reconstruída a cada ajuste; efeitos
//    espaciais por quadro. Escopos: forma de onda, vetorscópio, histograma.
//  * Exporta LUT .cube (para outros programas), quadro BMP e vídeo GVQ.
#include "../app_base.hpp"
#include "../../kernel/image.hpp"
#include "../../kernel/kmath.hpp"

namespace revela {

struct Grade {
    float lift[3] = {0, 0, 0}, gamma[3] = {0, 0, 0}, gain[3] = {0, 0, 0};   // deslocamentos de cor das rodas
    float lift_m = 0, gamma_m = 1, gain_m = 1;                                // mestre de cada roda
    float exposure = 0, temp = 0, tint = 0, contrast = 1, pivot = 0.435f, sat = 1;
};

struct Stock {
    const char* name;
    const char* desc;
    float gamma[3];     // contraste do negativo por camada
    float speed[3];     // deslocamento de sensibilidade por camada (stops)
    float cross;        // acoplamento entre camadas (saturacao/matiz)
    float print;        // contraste da copia
    float sat;          // saturacao final
    float split_lo[3];  // tom das sombras
    float split_hi[3];  // tom dos realces
    float grain;        // grao base
    float halation;     // halacao base
    bool  bw, reversal;
};

inline const Stock& stock(int i) {
    static constexpr Stock S[] = {
        {"Cinema 50D", "Negativo de luz do dia, grão muito fino, cores limpas",
         {0.62f, 0.60f, 0.58f}, {0.00f, 0.00f, 0.05f}, 0.12f, 1.00f, 1.04f, {-0.010f, 0.000f, 0.012f}, {0.016f, 0.006f, -0.012f}, 0.45f, 0.9f, false, false},
        {"Cinema 250D", "Negativo diurno equilibrado, latitude ampla",
         {0.60f, 0.60f, 0.60f}, {0.00f, 0.00f, 0.00f}, 0.14f, 1.00f, 1.00f, {-0.008f, 0.004f, 0.010f}, {0.020f, 0.008f, -0.016f}, 0.75f, 1.0f, false, false},
        {"Cinema 500T", "Negativo de tungstênio, alta sensibilidade: grão e halação marcantes",
         {0.58f, 0.60f, 0.62f}, {0.05f, 0.00f, -0.08f}, 0.16f, 0.94f, 0.95f, {-0.020f, 0.008f, 0.020f}, {0.028f, 0.010f, -0.020f}, 1.15f, 1.5f, false, false},
        {"Cromo 100", "Filme reversível (cromo): contraste e saturação altos, pretos profundos",
         {0.95f, 0.95f, 0.95f}, {0.00f, 0.00f, 0.00f}, 0.20f, 1.18f, 1.22f, {-0.006f, -0.004f, 0.016f}, {0.004f, 0.006f, -0.004f}, 0.55f, 0.6f, false, true},
        {"P&B 400", "Preto e branco pancromático, grão visível",
         {0.65f, 0.65f, 0.65f}, {0.00f, 0.00f, 0.00f}, 0.00f, 1.04f, 0.00f, {0, 0, 0}, {0, 0, 0}, 1.35f, 0.7f, true, false},
    };
    constexpr int N = static_cast<int>(sizeof(S) / sizeof(S[0]));
    return S[(i >= 0 && i < N) ? i : 1];
}
constexpr int STOCKS = 5;

struct Film {
    int   stock = 1;
    float amount = 1.0f;     // mistura com a imagem sem pelicula
    bool  print = true;      // copia em positivo (false = varredura do negativo, visual "log")
    float halation = 0.40f, bloom = 0.18f, grain = 0.25f, grain_size = 1.3f, vignette = 0.22f, weave = 0.25f, breath = 0.15f;
};

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float powf_(float b, float e) { return b <= 0 ? 0.0f : static_cast<float>(kmath::pow(static_cast<double>(b), static_cast<double>(e))); }
inline float expf_(float x) { return static_cast<float>(kmath::exp(static_cast<double>(x))); }
inline float sig(float x) { return 1.0f / (1.0f + expf_(-x)); }
inline float srgb_dec(float c) { return c <= 0.04045f ? c / 12.92f : powf_((c + 0.055f) / 1.055f, 2.4f); }
inline float srgb_enc(float c) { c = clampf(c, 0, 1); return c <= 0.0031308f ? c * 12.92f : 1.055f * powf_(c, 1.0f / 2.4f) - 0.055f; }

// Eixos do vetorscopio (graus) usados pelas rodas de cor: R, G, B.
constexpr float WHEEL_AXIS[3] = {104.0f, 241.0f, 347.0f};

// Correcao primaria + pelicula para uma cor (sRGB 0..1). Retorna sRGB 0..1.
inline void process(const Grade& gr, const Film& fm, const float in[3], float out[3]) {
    // 1. linear + exposicao + balanco de branco
    float lin[3];
    float ev = powf_(2.0f, gr.exposure);
    for (int c = 0; c < 3; ++c) lin[c] = srgb_dec(in[c]) * ev;
    lin[0] *= 1.0f + 0.30f * gr.temp; lin[2] *= 1.0f - 0.30f * gr.temp;
    lin[1] *= 1.0f - 0.22f * gr.tint;
    // 2. primaria em espaco perceptual (gama ~2.2)
    float v[3];
    for (int c = 0; c < 3; ++c) {
        float x = powf_(lin[c] > 0 ? lin[c] : 0, 1.0f / 2.2f);
        x *= gr.gain_m * (1.0f + gr.gain[c]);
        float lf = gr.lift_m + gr.lift[c];
        x = x + lf * (1.0f - x);
        float gm = gr.gamma_m * (1.0f + gr.gamma[c]);
        if (gm < 0.1f) gm = 0.1f;
        x = x > 0 ? powf_(x, 1.0f / gm) : x;
        x = (x - gr.pivot) * gr.contrast + gr.pivot;
        v[c] = x;
    }
    float y = 0.2126f * v[0] + 0.7152f * v[1] + 0.0722f * v[2];
    for (int c = 0; c < 3; ++c) v[c] = y + (v[c] - y) * gr.sat;
    float graded[3];
    for (int c = 0; c < 3; ++c) graded[c] = clampf(v[c], 0, 1);
    if (fm.amount <= 0.001f) { for (int c = 0; c < 3; ++c) out[c] = graded[c]; return; }
    // 3. pelicula: exposicao da cena em stops relativos ao cinza 18%
    const Stock& s = stock(fm.stock);
    float E[3];
    for (int c = 0; c < 3; ++c) { float g = graded[c]; E[c] = powf_(g > 1e-5f ? g : 1e-5f, 2.2f); }
    if (s.bw) { float l = 0.30f * E[0] + 0.59f * E[1] + 0.11f * E[2]; E[0] = E[1] = E[2] = l; }
    float d[3], d0[3];
    const float LOG2_18 = -2.4739f;   // log2(0.18)
    for (int c = 0; c < 3; ++c) {
        float x = static_cast<float>(kmath::log(static_cast<double>(E[c])) / 0.69314718) - LOG2_18;   // stops
        d[c] = sig(s.gamma[c] * x * 0.55f + s.speed[c]);
        d0[c] = sig(s.speed[c]);
    }
    // acoplamento entre camadas: cada camada inibe as outras (satura e desloca matizes)
    float dm = (d[0] + d[1] + d[2]) / 3.0f, d0m = (d0[0] + d0[1] + d0[2]) / 3.0f;
    float dc[3], d0c[3];
    for (int c = 0; c < 3; ++c) { dc[c] = d[c] + s.cross * (d[c] - dm); d0c[c] = d0[c] + s.cross * (d0[c] - d0m); }
    float f[3];
    for (int c = 0; c < 3; ++c) {
        if (s.reversal) f[c] = sig(s.print * 6.2f * (dc[c] - d0c[c]) ) * 0.95f + 0.015f;
        else if (fm.print) f[c] = sig(s.print * 7.8f * (dc[c] - d0c[c])) * 0.93f + 0.025f;   // copia: cinza neutro automatico
        else f[c] = clampf(0.08f + (dc[c] - d0c[c]) * 1.35f + 0.38f, 0, 1);                  // varredura do negativo (log)
    }
    // divisao de tons do estoque
    float fy = 0.2126f * f[0] + 0.7152f * f[1] + 0.0722f * f[2];
    for (int c = 0; c < 3; ++c) f[c] += s.split_lo[c] * (1.0f - fy) * (1.0f - fy) * 2.0f + s.split_hi[c] * fy * fy * 2.0f;
    if (!s.bw) { fy = 0.2126f * f[0] + 0.7152f * f[1] + 0.0722f * f[2]; for (int c = 0; c < 3; ++c) f[c] = fy + (f[c] - fy) * s.sat; }
    for (int c = 0; c < 3; ++c) out[c] = clampf(graded[c] + (clampf(f[c], 0, 1) - graded[c]) * fm.amount, 0, 1);
}

// LUT 3D 33^3 (uint16) com aplicacao trilinear.
class Lut {
public:
    static constexpr int N = 33;
    uint16_t* data = nullptr;
    void build(const Grade& g, const Film& f) {
        if (!data) data = static_cast<uint16_t*>(kmalloc(static_cast<size_t>(N) * N * N * 3 * 2));
        if (!data) return;
        for (int b = 0; b < N; ++b)
            for (int gg = 0; gg < N; ++gg)
                for (int r = 0; r < N; ++r) {
                    float in[3] = {r / 32.0f, gg / 32.0f, b / 32.0f}, out[3];
                    process(g, f, in, out);
                    uint16_t* p = data + ((static_cast<size_t>(b) * N + gg) * N + r) * 3;
                    for (int c = 0; c < 3; ++c) p[c] = static_cast<uint16_t>(clampf(out[c], 0, 1) * 65535.0f + 0.5f);
                }
    }
    // aplica a um pixel 0xAARRGGBB
    uint32_t apply(uint32_t px) const {
        int32_t r = (px >> 16) & 255, g = (px >> 8) & 255, b = px & 255;
        // posicao na grade em 1/256 de celula
        int32_t fr = r * 32 * 256 / 255, fg = g * 32 * 256 / 255, fb = b * 32 * 256 / 255;
        int32_t r0 = fr >> 8, g0 = fg >> 8, b0 = fb >> 8;
        int32_t tr = fr & 255, tg = fg & 255, tb = fb & 255;
        int32_t r1 = r0 < 32 ? r0 + 1 : 32, g1 = g0 < 32 ? g0 + 1 : 32, b1 = b0 < 32 ? b0 + 1 : 32;
        uint32_t o = 0xFF000000u;
        for (int c = 0; c < 3; ++c) {
            auto at = [&](int32_t rr, int32_t ggi, int32_t bb) { return static_cast<int32_t>(data[((static_cast<size_t>(bb) * N + ggi) * N + rr) * 3 + c]); };
            int32_t c00 = at(r0, g0, b0) + (((at(r1, g0, b0) - at(r0, g0, b0)) * tr) >> 8);
            int32_t c10 = at(r0, g1, b0) + (((at(r1, g1, b0) - at(r0, g1, b0)) * tr) >> 8);
            int32_t c01 = at(r0, g0, b1) + (((at(r1, g0, b1) - at(r0, g0, b1)) * tr) >> 8);
            int32_t c11 = at(r0, g1, b1) + (((at(r1, g1, b1) - at(r0, g1, b1)) * tr) >> 8);
            int32_t c0 = c00 + (((c10 - c00) * tg) >> 8);
            int32_t c1 = c01 + (((c11 - c01) * tg) >> 8);
            int32_t v = c0 + (((c1 - c0) * tb) >> 8);
            o |= static_cast<uint32_t>(v >> 8) << (16 - c * 8);
        }
        return o;
    }
};

// Video GVQ1: cabecalho + tabela de deslocamentos + quadros QOI.
struct Gvq {
    const uint8_t* d = nullptr;
    size_t n = 0;
    int32_t w = 0, h = 0, fps = 24, frames = 0;
    bool open(const uint8_t* data, size_t len) {
        d = data; n = len;
        if (!d || n < 12 || memcmp(d, "GVQ1", 4) != 0) return false;
        w = img::le16(d + 4); h = img::le16(d + 6); fps = img::le16(d + 8); frames = img::le16(d + 10);
        if (w <= 0 || h <= 0 || frames <= 0 || fps <= 0 || fps > 120) return false;
        if (12 + static_cast<size_t>(frames + 1) * 4 > n) return false;
        for (int32_t i = 0; i <= frames; ++i) if (off(i) > n || (i && off(i) < off(i - 1))) return false;
        return true;
    }
    size_t off(int32_t i) const { return img::le32(d + 12 + static_cast<size_t>(i) * 4); }
    bool frame(int32_t i, img::Image& out) const {
        if (i < 0 || i >= frames) return false;
        size_t a = off(i), b = off(i + 1);
        const char* err = nullptr;
        return img::decode_qoi(d + a, b - a, out, &err);
    }
};

// Codificador QOI (para exportar video).
inline bool qoi_encode(const uint32_t* px, int32_t w, int32_t h, kbuf& out) {
    size_t start = out.size;
    if (!out.reserve(out.size + static_cast<size_t>(w) * h * 4 + 32)) return false;
    uint8_t hdr[14] = {'q', 'o', 'i', 'f', 0, 0, 0, 0, 0, 0, 0, 0, 3, 0};
    hdr[4] = static_cast<uint8_t>(w >> 24); hdr[5] = static_cast<uint8_t>(w >> 16); hdr[6] = static_cast<uint8_t>(w >> 8); hdr[7] = static_cast<uint8_t>(w);
    hdr[8] = static_cast<uint8_t>(h >> 24); hdr[9] = static_cast<uint8_t>(h >> 16); hdr[10] = static_cast<uint8_t>(h >> 8); hdr[11] = static_cast<uint8_t>(h);
    out.append(hdr, 14);
    uint32_t idx[64]{};
    uint8_t pr = 0, pg = 0, pb = 0;
    int run = 0;
    int64_t total = static_cast<int64_t>(w) * h;
    for (int64_t i = 0; i < total; ++i) {
        uint32_t p = px[i];
        uint8_t r = static_cast<uint8_t>(p >> 16), g = static_cast<uint8_t>(p >> 8), b = static_cast<uint8_t>(p);
        if (r == pr && g == pg && b == pb) {
            if (++run == 62 || i == total - 1) { out.push(static_cast<char>(0xC0 | (run - 1))); run = 0; }
            continue;
        }
        if (run) { out.push(static_cast<char>(0xC0 | (run - 1))); run = 0; }
        uint32_t c = 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
        int h6 = (r * 3 + g * 5 + b * 7 + 255 * 11) % 64;
        if (idx[h6] == c) out.push(static_cast<char>(h6));
        else {
            idx[h6] = c;
            int dr = static_cast<int8_t>(r - pr), dg = static_cast<int8_t>(g - pg), db = static_cast<int8_t>(b - pb);
            int drg = dr - dg, dbg = db - dg;
            if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) out.push(static_cast<char>(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2)));
            else if (dg >= -32 && dg <= 31 && drg >= -8 && drg <= 7 && dbg >= -8 && dbg <= 7) { out.push(static_cast<char>(0x80 | (dg + 32))); out.push(static_cast<char>(((drg + 8) << 4) | (dbg + 8))); }
            else { char q[4] = {static_cast<char>(0xFE), static_cast<char>(r), static_cast<char>(g), static_cast<char>(b)}; out.append(q, 4); }
        }
        pr = r; pg = g; pb = b;
    }
    char end[8] = {0, 0, 0, 0, 0, 0, 0, 1};
    return out.append(end, 8) && out.size > start;
}

inline uint32_t hash3(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 0x8DA6B343u ^ y * 0xD8163841u ^ z * 0xCB1AB31Fu;
    h ^= h >> 13; h *= 0x5BD1E995u; h ^= h >> 15;
    return h;
}

} // namespace revela

class RevelaApp final : public App {
public:
    enum Page : uint8_t { P_COLOR = 0, P_FILM = 1, P_EXPORT = 2 };
    enum Scope : uint8_t { S_WAVE = 0, S_VECTOR = 1, S_HIST = 2 };

    void on_open() override { if (!nclips_) default_timeline(); dirty_lut_ = true; dirty_frame_ = true; }

    // ---- acesso para testes ----
    int clips() const { return nclips_; }
    int32_t total_frames() const { int32_t t = 0; for (int i = 0; i < nclips_; ++i) t += clip_[i].frames; return t; }
    int32_t playhead() const { return head_; }
    void seek(int32_t f) { head_ = kstd::clamp_i32(f, 0, kstd::max_i32(0, total_frames() - 1)); dirty_frame_ = true; redraw(); }
    void set_page(Page p) { page_ = p; redraw(); }
    void set_scope(Scope s) { scope_ = s; dirty_frame_ = true; redraw(); }
    void set_compare(bool on) { compare_ = on; dirty_frame_ = true; redraw(); }
    revela::Film& film() { dirty_lut_ = true; dirty_frame_ = true; redraw(); return film_; }
    revela::Grade* grade() { int c = clip_at(head_); if (c < 0) return nullptr; dirty_lut_ = true; dirty_frame_ = true; redraw(); return &clip_[c].grade; }
    void set_playing(bool on) { playing_ = on; last_tick_ = 0; }
    bool export_lut(char* path, size_t n);
    bool export_frame();
    void start_render();
    bool rendering() const { return render_job_ >= 0; }
    void step_render(int frames);
    const char* last_output() const { return out_path_; }
    uint32_t luma_mean() const { return luma_mean_; }

    // ---- entrada ----
    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY) return false;
        if (ev.key == Key::CHAR && ev.cp == ' ') { playing_ = !playing_; last_tick_ = 0; return true; }
        if (ev.key == Key::LEFT) { seek(head_ - 1); return true; }
        if (ev.key == Key::RIGHT) { seek(head_ + 1); return true; }
        if (ev.key == Key::HOME) { seek(0); return true; }
        if (ev.key == Key::END) { seek(total_frames() - 1); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'c') { set_compare(!compare_); return true; }
        return false;
    }
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void wheel(int32_t delta) override { (void)delta; }
    bool animating() const override { return playing_ || render_job_ >= 0; }
    void tick(uint64_t now_ms) override {
        if (render_job_ >= 0) { step_render(3); return; }
        if (!playing_) { last_tick_ = 0; return; }
        if (!last_tick_) { last_tick_ = now_ms; return; }
        uint64_t el = now_ms - last_tick_;
        int32_t adv = static_cast<int32_t>(el * 24 / 1000);
        if (adv <= 0) return;
        last_tick_ += static_cast<uint64_t>(adv) * 1000 / 24;
        int32_t tf = total_frames();
        head_ = tf ? (head_ + adv) % tf : 0;
        dirty_frame_ = true;
    }
    bool open_node(int node) override {
        if (!env_.fs || node < 0) return false;
        if (nclips_ == 0) on_open();
        if (!append_clip(node)) return false;
        int32_t start = 0;
        for (int i = 0; i + 1 < nclips_; ++i) start += clip_[i].frames;
        seek(start);
        return true;
    }
    void render(Ui& ui, Rect body, bool focused) override;

private:
    struct Clip { int node; bool video; int32_t frames; revela::Grade grade; char name[40]; };
    static constexpr int MAXCLIPS = 16;
    enum : int32_t {
        C_PLAY = 1, C_PREV, C_NEXT, C_START, C_END, C_COMPARE, C_RULER, C_PAGE = 10, C_SCOPE = 20, C_CLIP = 30, C_MEDIA = 60,
        C_WHEEL = 100, C_WHEEL_M = 110, C_WHEEL_R = 120, C_PARAM = 130, C_STOCK = 160, C_FPARAM = 170, C_PRINT = 190,
        C_EXP_LUT = 200, C_EXP_FRAME, C_EXP_VIDEO, C_RESET_ALL, C_COPY_GRADE
    };

    void default_timeline() {
        nclips_ = 0;
        static constexpr const char* DEF[] = {"/disco/videos/por_do_sol.gvq", "/disco/videos/luzes_da_cidade.gvq", "/disco/fotos/entardecer.png"};
        for (const char* p : DEF) { int n = env_.fs ? env_.fs->resolve(p, OmniFS::ROOT) : -1; if (n >= 0) append_clip(n); }
        // um ponto de partida com carater: realces quentes, sombras levemente frias
        if (nclips_ > 0) { clip_[0].grade.gain[0] = 0.04f; clip_[0].grade.lift[2] = 0.015f; }
        head_ = 0;
    }
    bool append_clip(int node) {
        if (nclips_ >= MAXCLIPS || !env_.fs->is_valid(node)) return false;
        const OmniNode& n = env_.fs->node(node);
        if (n.is_dir) return false;
        const uint8_t* d = reinterpret_cast<const uint8_t*>(n.content);
        Clip& c = clip_[nclips_];
        c = Clip{};
        c.node = node;
        revela::Gvq v;
        if (v.open(d, static_cast<size_t>(n.size_bytes))) { c.video = true; c.frames = v.frames; }
        else if (img::sniff(d, static_cast<size_t>(n.size_bytes))) { c.video = false; c.frames = 72; }
        else return false;
        kstd::strcpy_safe(c.name, n.name, sizeof(c.name));
        ++nclips_;
        dirty_frame_ = true;
        return true;
    }
    int clip_at(int32_t f, int32_t* local = nullptr) const {
        for (int i = 0; i < nclips_; ++i) {
            if (f < clip_[i].frames) { if (local) *local = f; return i; }
            f -= clip_[i].frames;
        }
        return -1;
    }

    // ---- quadro: fonte -> preview (escala, movimento, trepidacao) ----
    bool source_frame(int ci, int32_t local, img::Image& im) {
        const OmniNode& n = env_.fs->node(clip_[ci].node);
        const uint8_t* d = reinterpret_cast<const uint8_t*>(n.content);
        if (clip_[ci].video) { revela::Gvq v; return v.open(d, static_cast<size_t>(n.size_bytes)) && v.frame(local, im); }
        if (still_node_ == clip_[ci].node && still_.px) {
            // copia rasa: quem chama nao libera (ver flag)
            im = still_;
            return true;
        }
        still_.release();
        const char* err = nullptr;
        if (!img::decode(d, static_cast<size_t>(n.size_bytes), still_, &err)) return false;
        still_node_ = clip_[ci].node;
        im = still_;
        return true;
    }
    void build_frame(uint32_t* dst, int32_t W, int32_t H, int32_t frame, bool graded, uint32_t* raw_out);
    void compute_scopes();
    void ensure_lut() { if (dirty_lut_) { revela::Grade g = cur_grade(); lut_.build(g, film_); dirty_lut_ = false; lut_clip_ = clip_at(head_); } }
    revela::Grade cur_grade() const { int c = clip_at(head_); return c >= 0 ? clip_[c].grade : revela::Grade{}; }

    // midia: videos GVQ e imagens das pastas conhecidas
    void list_media(kvec<int>& out) const {
        out.clear();
        if (!env_.fs) return;
        static constexpr const char* DIRS[] = {"/disco/videos", "/usuarios/admin/Videos", "/disco/fotos", "/usuarios/admin/Imagens"};
        for (const char* dp : DIRS) {
            int dir = env_.fs->resolve(dp, OmniFS::ROOT);
            if (dir < 0) continue;
            kvec<int> kids;
            env_.fs->children_of(dir, kids);
            for (size_t i = 0; i < kids.size && out.size < 32; ++i) {
                const OmniNode& n = env_.fs->node(kids[i]);
                if (n.is_dir) continue;
                const char* dot = nullptr;
                for (const char* q = n.name; *q; ++q) if (*q == '.') dot = q;
                bool gvq = dot && (kstd::streq(dot, ".gvq") || kstd::streq(dot, ".GVQ"));
                if (gvq || img::is_image_name(n.name)) out.push(kids[i]);
            }
            kids.release();
        }
    }

    // ---- interface ----
    void render_viewer(Ui& ui, Rect r);
    void render_scopes(Ui& ui, Rect r);
    void render_media(Ui& ui, Rect r);
    void render_timeline(Ui& ui, Rect r);
    void render_color(Ui& ui, Rect r);
    void render_film(Ui& ui, Rect r);
    void render_export(Ui& ui, Rect r);
    void wheel_ui(Ui& ui, Rect r, const char* label, int wi);
    void param_row(Ui& ui, Rect r, const char* label, float value, float lo, float hi, int32_t ctrl, const char* fmt_unit, int decimals);
    static void fmt_num(char* o, size_t n, float v, int decimals, const char* unit);
    static void timecode(int32_t f, char* o, size_t n);

    // estado
    Clip clip_[MAXCLIPS]{};
    int nclips_ = 0;
    int32_t head_ = 0;
    bool playing_ = false, compare_ = false;
    uint64_t last_tick_ = 0;
    revela::Film film_{};
    revela::Lut lut_{};
    bool dirty_lut_ = true, dirty_frame_ = true;
    int lut_clip_ = -1;
    Page page_ = P_COLOR;
    Scope scope_ = S_WAVE;
    img::Image still_{};
    int still_node_ = -1;
    // preview
    uint32_t* prev_ = nullptr;
    uint32_t* raw_ = nullptr;
    float* tmp_ = nullptr;
    int32_t pw_ = 0, ph_ = 0;
    // escopos
    uint32_t* scope_px_ = nullptr;
    int32_t sw_ = 0, sh_ = 0;
    uint32_t luma_mean_ = 0;
    // controles com area de arrasto
    Rect wheel_r_[3]{}, wheel_m_r_[3]{}, param_r_[8]{}, fparam_r_[8]{}, ruler_r_{0, 0, 0, 0};
    // exportacao de video em andamento
    int32_t render_job_ = -1, render_total_ = 0;
    kbuf render_buf_{};
    bool render_fail_ = false;
    static constexpr int32_t RENDER_W = 480, RENDER_H = 270;
    void put_le32(size_t at, uint32_t v) {
        if (at + 4 > render_buf_.size) return;
        render_buf_.data[at] = static_cast<char>(v & 255); render_buf_.data[at + 1] = static_cast<char>((v >> 8) & 255);
        render_buf_.data[at + 2] = static_cast<char>((v >> 16) & 255); render_buf_.data[at + 3] = static_cast<char>(v >> 24);
    }
    char out_path_[96] = "";
};

// ======================================================================= quadro
inline void RevelaApp::build_frame(uint32_t* dst, int32_t W, int32_t H, int32_t frame, bool graded, uint32_t* raw_out) {
    int32_t local = 0;
    int ci = clip_at(frame, &local);
    if (ci < 0) { for (int32_t i = 0; i < W * H; ++i) dst[i] = 0xFF000000u; return; }
    img::Image im;
    bool owned = clip_[ci].video;
    if (!source_frame(ci, local, im)) { for (int32_t i = 0; i < W * H; ++i) dst[i] = 0xFF101014u; return; }
    // enquadramento "cobrir" 16:9 + movimento lento nas fotos + trepidacao do quadro
    float sx = static_cast<float>(im.w) / W, sy = static_cast<float>(im.h) / H;
    float s = sx < sy ? sx : sy;
    float cx = im.w * 0.5f, cy = im.h * 0.5f;
    if (!clip_[ci].video) {
        float t = clip_[ci].frames > 1 ? static_cast<float>(local) / (clip_[ci].frames - 1) : 0;
        s /= 1.0f + 0.10f * t;
        cx += im.w * 0.04f * (t - 0.5f);
    }
    float wx = 0, wy = 0, br = 1.0f;
    if (graded && film_.amount > 0) {
        uint32_t hseed = revela::hash3(static_cast<uint32_t>(frame), 77u, 13u);
        wx = ((hseed & 255) / 255.0f - 0.5f) * film_.weave * 1.6f;
        wy = (((hseed >> 8) & 255) / 255.0f - 0.5f) * film_.weave * 2.4f;
        br = 1.0f + (((hseed >> 16) & 255) / 255.0f - 0.5f) * film_.breath * 0.06f;
    }
    for (int32_t y = 0; y < H; ++y) {
        float fy = cy + ((y + 0.5f) - H * 0.5f + wy) * s - 0.5f;
        int32_t y0 = static_cast<int32_t>(fy < 0 ? -1 : fy);
        float ty = fy - y0;
        int32_t ya = kstd::clamp_i32(y0, 0, im.h - 1), yb = kstd::clamp_i32(y0 + 1, 0, im.h - 1);
        for (int32_t x = 0; x < W; ++x) {
            float fx = cx + ((x + 0.5f) - W * 0.5f + wx) * s - 0.5f;
            int32_t x0 = static_cast<int32_t>(fx < 0 ? -1 : fx);
            float tx = fx - x0;
            int32_t xa = kstd::clamp_i32(x0, 0, im.w - 1), xb = kstd::clamp_i32(x0 + 1, 0, im.w - 1);
            uint32_t p00 = im.px[ya * im.w + xa], p01 = im.px[ya * im.w + xb], p10 = im.px[yb * im.w + xa], p11 = im.px[yb * im.w + xb];
            uint32_t o = 0xFF000000u;
            for (int c = 16; c >= 0; c -= 8) {
                float a = ((p00 >> c) & 255) + (static_cast<float>((p01 >> c) & 255) - ((p00 >> c) & 255)) * tx;
                float b = ((p10 >> c) & 255) + (static_cast<float>((p11 >> c) & 255) - ((p10 >> c) & 255)) * tx;
                int32_t v = static_cast<int32_t>((a + (b - a) * ty) * br + 0.5f);
                o |= static_cast<uint32_t>(kstd::clamp_i32(v, 0, 255)) << c;
            }
            dst[y * W + x] = o;
        }
    }
    if (owned) im.release();
    if (raw_out) for (int32_t i = 0; i < W * H; ++i) raw_out[i] = dst[i];
    if (!graded) return;
    // cor: LUT 3D
    for (int32_t i = 0; i < W * H; ++i) dst[i] = lut_.apply(dst[i]);
    if (film_.amount <= 0.001f) return;
    const revela::Stock& st = revela::stock(film_.stock);
    // halacao + bloom: mascara dos realces em 1/4 da resolucao, desfoque de caixa (3 passadas), soma
    int32_t qw = (W + 3) / 4, qh = (H + 3) / 4;
    if (tmp_ && (film_.halation > 0 || film_.bloom > 0)) {
        float* m = tmp_;
        float* t2 = tmp_ + qw * qh;
        for (int32_t y = 0; y < qh; ++y)
            for (int32_t x = 0; x < qw; ++x) {
                float acc = 0;
                int cnt = 0;
                for (int32_t yy = y * 4; yy < y * 4 + 4 && yy < H; ++yy)
                    for (int32_t xx = x * 4; xx < x * 4 + 4 && xx < W; ++xx) {
                        uint32_t p = dst[yy * W + xx];
                        float l = (0.2126f * ((p >> 16) & 255) + 0.7152f * ((p >> 8) & 255) + 0.0722f * (p & 255)) / 255.0f;
                        acc += l > 0.72f ? (l - 0.72f) / 0.28f : 0.0f;
                        ++cnt;
                    }
                m[y * qw + x] = cnt ? acc / cnt : 0;
            }
        int32_t rad = kstd::max_i32(1, qw / 48);
        for (int pass = 0; pass < 3; ++pass) {
            for (int32_t y = 0; y < qh; ++y) {   // horizontal
                float run = 0;
                for (int32_t x = -rad; x <= rad; ++x) run += m[y * qw + kstd::clamp_i32(x, 0, qw - 1)];
                for (int32_t x = 0; x < qw; ++x) {
                    t2[y * qw + x] = run / (2 * rad + 1);
                    run += m[y * qw + kstd::clamp_i32(x + rad + 1, 0, qw - 1)] - m[y * qw + kstd::clamp_i32(x - rad, 0, qw - 1)];
                }
            }
            for (int32_t x = 0; x < qw; ++x) {   // vertical
                float run = 0;
                for (int32_t y = -rad; y <= rad; ++y) run += t2[kstd::clamp_i32(y, 0, qh - 1) * qw + x];
                for (int32_t y = 0; y < qh; ++y) {
                    m[y * qw + x] = run / (2 * rad + 1);
                    run += t2[kstd::clamp_i32(y + rad + 1, 0, qh - 1) * qw + x] - t2[kstd::clamp_i32(y - rad, 0, qh - 1) * qw + x];
                }
            }
        }
        float hal = film_.halation * st.halation * 1.6f, blo = film_.bloom * 0.9f;
        for (int32_t y = 0; y < H; ++y) {
            float fy = (y + 0.5f) / 4.0f - 0.5f;
            int32_t y0 = kstd::clamp_i32(static_cast<int32_t>(fy), 0, qh - 1), y1 = kstd::clamp_i32(y0 + 1, 0, qh - 1);
            float ty = revela::clampf(fy - y0, 0, 1);
            for (int32_t x = 0; x < W; ++x) {
                float fx = (x + 0.5f) / 4.0f - 0.5f;
                int32_t x0 = kstd::clamp_i32(static_cast<int32_t>(fx), 0, qw - 1), x1 = kstd::clamp_i32(x0 + 1, 0, qw - 1);
                float tx = revela::clampf(fx - x0, 0, 1);
                float a = m[y0 * qw + x0] + (m[y0 * qw + x1] - m[y0 * qw + x0]) * tx;
                float b = m[y1 * qw + x0] + (m[y1 * qw + x1] - m[y1 * qw + x0]) * tx;
                float v = a + (b - a) * ty;
                if (v <= 0.002f) continue;
                uint32_t p = dst[y * W + x];
                float add[3] = {v * (hal * 1.00f + blo), v * (hal * 0.34f + blo), v * (hal * 0.10f + blo * 0.95f)};
                uint32_t o = 0xFF000000u;
                for (int c = 0; c < 3; ++c) {
                    float cv = ((p >> (16 - c * 8)) & 255) / 255.0f;
                    cv = 1.0f - (1.0f - cv) * (1.0f - revela::clampf(add[c], 0, 1));   // "screen"
                    o |= static_cast<uint32_t>(cv * 255.0f + 0.5f) << (16 - c * 8);
                }
                dst[y * W + x] = o;
            }
        }
    }
    // grao (dependente da densidade) + vinheta
    float gamt = film_.grain * st.grain * 0.16f;
    float gs = revela::clampf(film_.grain_size, 1.0f, 4.0f);
    float vig = film_.vignette;
    for (int32_t y = 0; y < H; ++y) {
        float ny = (y + 0.5f) / H - 0.5f;
        for (int32_t x = 0; x < W; ++x) {
            uint32_t p = dst[y * W + x];
            float r = ((p >> 16) & 255) / 255.0f, g = ((p >> 8) & 255) / 255.0f, b = (p & 255) / 255.0f;
            if (gamt > 0) {
                float gx = x / gs, gy = y / gs;
                int32_t ix = static_cast<int32_t>(gx), iy = static_cast<int32_t>(gy);
                float tx = gx - ix, ty = gy - iy;
                auto nz = [&](int32_t a, int32_t bb, uint32_t ch) {
                    uint32_t h = revela::hash3(static_cast<uint32_t>(a), static_cast<uint32_t>(bb), static_cast<uint32_t>(frame) * 3u + ch);
                    return (((h & 0xFFFF) + ((h >> 16) & 0xFFFF)) / 65535.0f) - 1.0f;   // ~triangular
                };
                float l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                float amp = gamt * (0.35f + 2.6f * l * (1.0f - l));
                float n0 = (nz(ix, iy, 0) * (1 - tx) + nz(ix + 1, iy, 0) * tx) * (1 - ty) + (nz(ix, iy + 1, 0) * (1 - tx) + nz(ix + 1, iy + 1, 0) * tx) * ty;
                float nb = nz(ix, iy, 1) * 0.35f;
                if (st.bw) { r += n0 * amp; g += n0 * amp; b += n0 * amp; }
                else { r += n0 * amp * 0.95f; g += n0 * amp; b += (n0 * 0.8f + nb) * amp * 1.2f; }
            }
            if (vig > 0) {
                float nx = (x + 0.5f) / W - 0.5f;
                float d2 = (nx * nx * 1.2f + ny * ny * 1.6f);
                float k = 1.0f - vig * d2 * d2 * 5.0f;
                k = revela::clampf(k, 0.0f, 1.0f);
                r *= k; g *= k; b *= k;
            }
            dst[y * W + x] = 0xFF000000u | (static_cast<uint32_t>(revela::clampf(r, 0, 1) * 255.0f + 0.5f) << 16) |
                             (static_cast<uint32_t>(revela::clampf(g, 0, 1) * 255.0f + 0.5f) << 8) | static_cast<uint32_t>(revela::clampf(b, 0, 1) * 255.0f + 0.5f);
        }
    }
}

inline void RevelaApp::compute_scopes() {
    if (!prev_ || !scope_px_ || sw_ <= 0 || sh_ <= 0) return;
    for (int32_t i = 0; i < sw_ * sh_; ++i) scope_px_[i] = 0xFF0B0C0Fu;
    static constinit uint32_t acc[512 * 320];
    int32_t aw = kstd::min_i32(sw_, 512), ah = kstd::min_i32(sh_, 320);
    for (int32_t i = 0; i < aw * ah; ++i) acc[i] = 0;
    uint64_t lsum = 0;
    int32_t step = kstd::max_i32(1, (pw_ * ph_) / 60000);
    uint32_t hist[3][256]{};
    for (int32_t i = 0; i < pw_ * ph_; i += step) {
        uint32_t p = prev_[i];
        int32_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        int32_t l = (54 * r + 183 * g + 19 * b) >> 8;
        lsum += static_cast<uint64_t>(l);
        hist[0][r]++; hist[1][g]++; hist[2][b]++;
        if (scope_ == S_WAVE) {
            int32_t x = (i % pw_) * aw / pw_;
            int32_t y = (255 - l) * (ah - 1) / 255;
            acc[y * aw + x]++;
        } else if (scope_ == S_VECTOR) {
            int32_t cb = (-43 * r - 85 * g + 128 * b) >> 8, cr = (128 * r - 107 * g - 21 * b) >> 8;   // -128..127
            int32_t sz = kstd::min_i32(aw, ah);
            int32_t x = aw / 2 + cb * (sz / 2 - 2) / 128, y = ah / 2 - cr * (sz / 2 - 2) / 128;
            if (x >= 0 && y >= 0 && x < aw && y < ah) acc[y * aw + x]++;
        }
    }
    int32_t samples = (pw_ * ph_ + step - 1) / step;
    luma_mean_ = samples ? static_cast<uint32_t>(lsum / static_cast<uint64_t>(samples)) : 0;
    if (scope_ == S_HIST) {
        uint32_t mx = 1;
        for (int c = 0; c < 3; ++c) for (int i = 1; i < 255; ++i) if (hist[c][i] > mx) mx = hist[c][i];
        for (int32_t x = 0; x < aw; ++x) {
            int bin = x * 255 / kstd::max_i32(1, aw - 1);
            for (int c = 0; c < 3; ++c) {
                int32_t hgt = static_cast<int32_t>(static_cast<uint64_t>(hist[c][bin]) * static_cast<uint64_t>(ah - 4) / mx);
                if (hgt > ah - 4) hgt = ah - 4;
                for (int32_t y = ah - 1; y >= ah - 1 - hgt && y >= 0; --y) {
                    uint32_t& o = scope_px_[y * sw_ + x];
                    uint32_t add = c == 0 ? 0x00701818u : (c == 1 ? 0x00187018u : 0x00182070u);
                    uint32_t rr = kstd::min_i32(255, static_cast<int32_t>(((o >> 16) & 255) + ((add >> 16) & 255)));
                    uint32_t gg = kstd::min_i32(255, static_cast<int32_t>(((o >> 8) & 255) + ((add >> 8) & 255)));
                    uint32_t bb = kstd::min_i32(255, static_cast<int32_t>((o & 255) + (add & 255)));
                    o = 0xFF000000u | (rr << 16) | (gg << 8) | bb;
                }
            }
        }
        return;
    }
    uint32_t mx = 1;
    for (int32_t i = 0; i < aw * ah; ++i) if (acc[i] > mx) mx = acc[i];
    for (int32_t y = 0; y < ah; ++y)
        for (int32_t x = 0; x < aw; ++x) {
            uint32_t a = acc[y * aw + x];
            if (!a) continue;
            // intensidade logaritmica aproximada
            float v = revela::clampf(0.25f + 0.75f * gfont::fsqrt(static_cast<float>(a) / mx), 0, 1);
            uint32_t gch = static_cast<uint32_t>(v * 235.0f), rb = static_cast<uint32_t>(v * 150.0f);
            scope_px_[y * sw_ + x] = 0xFF000000u | (rb << 16) | (gch << 8) | (rb + 20 > 255 ? 255 : rb + 20);
        }
}

// ======================================================================= exportacao
inline bool RevelaApp::export_lut(char* path, size_t pn) {
    if (!env_.fs) return false;
    revela::Grade g = cur_grade();
    kbuf out;
    out.append("TITLE \"Revela - "); out.append(revela::stock(film_.stock).name); out.append("\"\n");
    out.append("# GiraOS Revela: correcao primaria + emulacao de pelicula (sem efeitos espaciais)\n");
    out.append("LUT_3D_SIZE 33\nDOMAIN_MIN 0.0 0.0 0.0\nDOMAIN_MAX 1.0 1.0 1.0\n");
    for (int b = 0; b < 33; ++b)
        for (int gg = 0; gg < 33; ++gg)
            for (int r = 0; r < 33; ++r) {
                float in[3] = {r / 32.0f, gg / 32.0f, b / 32.0f}, o[3];
                revela::process(g, film_, in, o);
                for (int c = 0; c < 3; ++c) {
                    int32_t v = static_cast<int32_t>(o[c] * 1000000.0f + 0.5f);
                    char t[16];
                    t[0] = static_cast<char>('0' + v / 1000000);
                    t[1] = '.';
                    int32_t f = v % 1000000;
                    for (int k = 7; k >= 2; --k) { t[k] = static_cast<char>('0' + f % 10); f /= 10; }
                    t[8] = c < 2 ? ' ' : '\n';
                    out.append(t, 9);
                }
            }
    OmniFS& fs = *env_.fs;
    int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Videos");
    bool ok = false;
    char name[64];
    if (dir >= 0) {
        for (uint32_t i = 1; i < 1000; ++i) {
            kstd::strcpy_safe(name, "revela_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ".cube", sizeof(name));
            if (fs.find_child(dir, name) < 0) break;
        }
        ok = fs.create_bin(dir, name, false, out.data, out.size) >= 0;
    }
    out.release();
    if (ok) { kstd::strcpy_safe(out_path_, "/usuarios/admin/Videos/", sizeof(out_path_)); kstd::strcat_safe(out_path_, name, sizeof(out_path_)); }
    if (path && pn) kstd::strcpy_safe(path, out_path_, pn);
    if (env_.desk) env_.desk->notify("Revela", ok ? "LUT .cube exportada em /usuarios/admin/Videos" : "Falha ao exportar a LUT", ok ? Tone::OK : Tone::ERR);
    return ok;
}

inline bool RevelaApp::export_frame() {
    if (!prev_ || !env_.fs) return false;
    OmniFS& fs = *env_.fs;
    int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
    if (dir < 0) return false;
    // quadro em 1280x720 com o tratamento completo
    int32_t W = 1280, H = 720;
    auto* buf = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
    auto* t = static_cast<float*>(kmalloc(static_cast<size_t>((W + 3) / 4) * ((H + 3) / 4) * 2 * 4));
    if (!buf || !t) { if (buf) kfree(buf); if (t) kfree(t); return false; }
    float* saved = tmp_;
    tmp_ = t;
    ensure_lut();
    build_frame(buf, W, H, head_, true, nullptr);
    tmp_ = saved;
    kfree(t);
    char name[48];
    for (uint32_t i = 1; i < 1000; ++i) {
        kstd::strcpy_safe(name, "quadro_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ".bmp", sizeof(name));
        if (fs.find_child(dir, name) < 0) break;
    }
    kbuf out;
    bool ok = img::encode_bmp(buf, W, H, out) && fs.create_bin(dir, name, false, out.data, out.size) >= 0;
    out.release();
    kfree(buf);
    if (ok) { kstd::strcpy_safe(out_path_, "/usuarios/admin/Imagens/", sizeof(out_path_)); kstd::strcat_safe(out_path_, name, sizeof(out_path_)); }
    if (env_.desk) env_.desk->notify("Revela", ok ? "Quadro 1280×720 salvo em /usuarios/admin/Imagens" : "Falha ao salvar o quadro", ok ? Tone::OK : Tone::ERR);
    return ok;
}

inline void RevelaApp::start_render() {
    if (render_job_ >= 0 || !nclips_) return;
    render_buf_.release();
    render_total_ = total_frames();
    // cabecalho GVQ1 + tabela de deslocamentos (preenchida durante o render)
    const int32_t W = RENDER_W, H = RENDER_H;
    char hdr[12] = {'G', 'V', 'Q', '1', static_cast<char>(W & 255), static_cast<char>(W >> 8), static_cast<char>(H & 255), static_cast<char>(H >> 8), 24, 0,
                    static_cast<char>(render_total_ & 255), static_cast<char>(render_total_ >> 8)};
    render_fail_ = !render_buf_.append(hdr, 12);
    char zero[4] = {0, 0, 0, 0};
    for (int32_t i = 0; i <= render_total_ && !render_fail_; ++i) render_fail_ = !render_buf_.append(zero, 4);
    render_job_ = 0;
    playing_ = false;
}

inline void RevelaApp::step_render(int frames) {
    if (render_job_ < 0) return;
    const int32_t W = RENDER_W, H = RENDER_H;
    auto* buf = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
    auto* t = static_cast<float*>(kmalloc(static_cast<size_t>((W + 3) / 4) * ((H + 3) / 4) * 2 * 4));
    if (!buf || !t) { if (buf) kfree(buf); if (t) kfree(t); render_job_ = -1; return; }
    float* saved = tmp_;
    tmp_ = t;
    int32_t saved_head = head_;
    for (int k = 0; k < frames && render_job_ < render_total_; ++k) {
        // a LUT segue a nota de cor de cada clipe
        head_ = render_job_;
        int c = clip_at(head_);
        if (c != lut_clip_) dirty_lut_ = true;
        ensure_lut();
        build_frame(buf, W, H, render_job_, true, nullptr);
        put_le32(12 + static_cast<size_t>(render_job_) * 4, static_cast<uint32_t>(render_buf_.size));
        if (!render_fail_ && !revela::qoi_encode(buf, W, H, render_buf_)) render_fail_ = true;
        ++render_job_;
    }
    head_ = saved_head;
    if (clip_at(head_) != lut_clip_) dirty_lut_ = true;
    tmp_ = saved;
    kfree(t);
    kfree(buf);
    if (render_job_ < render_total_) return;
    put_le32(12 + static_cast<size_t>(render_total_) * 4, static_cast<uint32_t>(render_buf_.size));
    kbuf& file = render_buf_;
    bool ok = false;
    if (env_.fs) {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Videos");
        char name[48];
        if (dir >= 0) {
            for (uint32_t i = 1; i < 1000; ++i) {
                kstd::strcpy_safe(name, "filme_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ".gvq", sizeof(name));
                if (fs.find_child(dir, name) < 0) break;
            }
            ok = !render_fail_ && fs.create_bin(dir, name, false, file.data, file.size) >= 0;
            if (ok) { kstd::strcpy_safe(out_path_, "/usuarios/admin/Videos/", sizeof(out_path_)); kstd::strcat_safe(out_path_, name, sizeof(out_path_)); }
        }
    }
    render_buf_.release();
    render_job_ = -1;
    if (env_.desk) env_.desk->notify("Revela", ok ? "Vídeo 480×270 exportado em /usuarios/admin/Videos" : (render_fail_ ? "Memória insuficiente para o vídeo" : "Falha ao exportar o vídeo"), ok ? Tone::OK : Tone::ERR);
}

// ======================================================================= entrada
inline void RevelaApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    int ci = clip_at(head_);
    revela::Grade* g = ci >= 0 ? &clip_[ci].grade : nullptr;
    auto mark = [this]() { dirty_lut_ = true; dirty_frame_ = true; };
    switch (ctrl) {
        case C_PLAY: playing_ = !playing_; last_tick_ = 0; return;
        case C_PREV: seek(head_ - 1); return;
        case C_NEXT: seek(head_ + 1); return;
        case C_START: seek(0); return;
        case C_END: seek(total_frames() - 1); return;
        case C_COMPARE: set_compare(!compare_); return;
        case C_RULER: if (ruler_r_.w > 0) seek((mx - ruler_r_.x) * total_frames() / ruler_r_.w); return;
        case C_EXP_LUT: export_lut(nullptr, 0); return;
        case C_EXP_FRAME: export_frame(); return;
        case C_EXP_VIDEO: start_render(); return;
        case C_PRINT: film_.print = !film_.print; mark(); return;
        case C_RESET_ALL: if (g) { *g = revela::Grade{}; mark(); } return;
        case C_COPY_GRADE: if (g) { for (int i = 0; i < nclips_; ++i) clip_[i].grade = *g; mark(); } return;
        default: break;
    }
    if (ctrl >= C_PAGE && ctrl < C_PAGE + 3) { page_ = static_cast<Page>(ctrl - C_PAGE); return; }
    if (ctrl >= C_SCOPE && ctrl < C_SCOPE + 3) { scope_ = static_cast<Scope>(ctrl - C_SCOPE); dirty_frame_ = true; return; }
    if (ctrl >= C_CLIP && ctrl < C_CLIP + MAXCLIPS) {
        int32_t start = 0;
        for (int i = 0; i < ctrl - C_CLIP && i < nclips_; ++i) start += clip_[i].frames;
        seek(start); dirty_lut_ = true;
        return;
    }
    if (ctrl >= C_MEDIA && ctrl < C_MEDIA + 32) {
        kvec<int> media;
        list_media(media);
        int k = ctrl - C_MEDIA;
        if (k >= 0 && static_cast<size_t>(k) < media.size) open_node(media[static_cast<size_t>(k)]);
        media.release();
        return;
    }
    if (ctrl >= C_STOCK && ctrl < C_STOCK + revela::STOCKS) { film_.stock = ctrl - C_STOCK; mark(); return; }
    if (!g && ctrl < C_STOCK) return;
    if (ctrl >= C_WHEEL && ctrl < C_WHEEL + 3) {
        int w = ctrl - C_WHEEL;
        Rect r = wheel_r_[w];
        if (r.w <= 0) return;
        float R = r.w * 0.5f;
        float x = (mx - (r.x + R)) / R, y = -(my - (r.y + R)) / R;
        float l2 = x * x + y * y;
        if (l2 > 1) { float l = gfont::fsqrt(l2); x /= l; y /= l; }
        float* dst = w == 0 ? g->lift : (w == 1 ? g->gamma : g->gain);
        float k = w == 0 ? 0.10f : (w == 1 ? 0.18f : 0.25f);
        for (int c = 0; c < 3; ++c) {
            float sn, cs;
            gfont::sincos_deg(revela::WHEEL_AXIS[c], sn, cs);
            dst[c] = (x * cs + y * sn) * k;
        }
        mark();
        return;
    }
    if (ctrl >= C_WHEEL_M && ctrl < C_WHEEL_M + 3) {
        int w = ctrl - C_WHEEL_M;
        Rect r = wheel_m_r_[w];
        if (r.w <= 0) return;
        float t = revela::clampf(static_cast<float>(mx - r.x) / r.w, 0, 1);
        if (w == 0) g->lift_m = (t - 0.5f) * 0.4f;
        else if (w == 1) g->gamma_m = 0.5f + t;
        else g->gain_m = 0.5f + t;
        mark();
        return;
    }
    if (ctrl >= C_WHEEL_R && ctrl < C_WHEEL_R + 3) {
        int w = ctrl - C_WHEEL_R;
        float* dst = w == 0 ? g->lift : (w == 1 ? g->gamma : g->gain);
        dst[0] = dst[1] = dst[2] = 0;
        if (w == 0) g->lift_m = 0; else if (w == 1) g->gamma_m = 1; else g->gain_m = 1;
        mark();
        return;
    }
    if (ctrl >= C_PARAM && ctrl < C_PARAM + 6) {
        int p = ctrl - C_PARAM;
        Rect r = param_r_[p];
        if (r.w <= 0) return;
        float t = revela::clampf(static_cast<float>(mx - r.x) / r.w, 0, 1);
        switch (p) {
            case 0: g->exposure = -3 + 6 * t; break;
            case 1: g->temp = -1 + 2 * t; break;
            case 2: g->tint = -1 + 2 * t; break;
            case 3: g->contrast = 0.5f + 1.0f * t; break;
            case 4: g->pivot = 0.2f + 0.5f * t; break;
            default: g->sat = 2 * t; break;
        }
        mark();
        return;
    }
    if (ctrl >= C_FPARAM && ctrl < C_FPARAM + 8) {
        int p = ctrl - C_FPARAM;
        Rect r = fparam_r_[p];
        if (r.w <= 0) return;
        float t = revela::clampf(static_cast<float>(mx - r.x) / r.w, 0, 1);
        float* fv[8] = {&film_.amount, &film_.halation, &film_.bloom, &film_.grain, &film_.grain_size, &film_.vignette, &film_.weave, &film_.breath};
        *fv[p] = p == 4 ? 1.0f + 3.0f * t : t;
        mark();
        return;
    }
    (void)my;
}

// ======================================================================= interface
inline void RevelaApp::fmt_num(char* o, size_t n, float v, int decimals, const char* unit) {
    o[0] = 0;
    if (v < 0) { kstd::strcat_safe(o, "−", n); v = -v; }
    int32_t mul = decimals == 2 ? 100 : (decimals == 1 ? 10 : 1);
    int32_t iv = static_cast<int32_t>(v * mul + 0.5f);
    kstd::cat_u64(o, static_cast<uint64_t>(iv / mul), n);
    if (decimals) {
        kstd::strcat_safe(o, ",", n);
        int32_t f = iv % mul;
        if (decimals == 2 && f < 10) kstd::strcat_safe(o, "0", n);
        kstd::cat_u64(o, static_cast<uint64_t>(f), n);
    }
    kstd::strcat_safe(o, unit, n);
}

inline void RevelaApp::timecode(int32_t f, char* o, size_t n) {
    int32_t ff = f % 24, ss = (f / 24) % 60, mm = (f / 1440) % 60, hh = f / 86400;
    o[0] = 0;
    auto two = [&](int32_t v) { if (v < 10) kstd::strcat_safe(o, "0", n); kstd::cat_u64(o, static_cast<uint64_t>(v), n); };
    two(hh); kstd::strcat_safe(o, ":", n); two(mm); kstd::strcat_safe(o, ":", n); two(ss); kstd::strcat_safe(o, ":", n); two(ff);
}

inline void RevelaApp::render(Ui& ui, Rect body, bool focused) {
    (void)focused;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    if (!nclips_ && env_.fs) default_timeline();
    g.fill_rect(body, rgba(22, 22, 26));
    // cabecalho
    Rect head = {body.x, body.y, body.w, ui.px(46)};
    g.fill_rect(head, rgba(30, 30, 35));
    g.hline(head.x, head.right(), head.bottom() - 1, rgba(255, 255, 255, 18));
    g.icon(head.x + ui.px(14), head.y + (head.h - ui.px(20)) / 2, ui.px(20), gfont::ICON_FILM, rgba(255, 196, 80));
    g.text(head.x + ui.px(42), g.vcenter(head, ui.font(Type::subtitle)), "Linha do tempo 1", rgba(236, 236, 240), ui.font(Type::subtitle));
    char info[96] = "";
    kstd::cat_u64(info, static_cast<uint64_t>(nclips_), sizeof(info)); kstd::strcat_safe(info, " clipes · 24 qps · ", sizeof(info));
    char tc[24];
    timecode(total_frames(), tc, sizeof(tc));
    kstd::strcat_safe(info, tc, sizeof(info));
    g.text(head.x + ui.px(42) + g.text_width("Linha do tempo 1", ui.font(Type::subtitle)) + ui.px(14), g.vcenter(head, ui.font(Type::caption)), info, rgba(150, 150, 160), ui.font(Type::caption));
    int32_t rx = head.right() - ui.px(10);
    Rect bv = {rx - ui.px(160), head.y + ui.px(8), ui.px(160), head.h - ui.px(16)};
    if (render_job_ >= 0) {
        g.fill_round(bv, ui.px(6), rgba(255, 255, 255, 20));
        g.fill_round({bv.x, bv.y, bv.w * render_job_ / kstd::max_i32(1, render_total_), bv.h}, ui.px(6), with_alpha(t.accent, 200));
        char pr[40] = "Renderizando ";
        kstd::cat_u64(pr, static_cast<uint64_t>(render_job_ * 100 / kstd::max_i32(1, render_total_)), sizeof(pr));
        kstd::strcat_safe(pr, "%", sizeof(pr));
        g.text_center(bv, pr, rgba(255, 255, 255), ui.font(Type::body_med));
    } else ui.button(bv, "Renderizar vídeo", Hit::APP, app_ctrl(WIN_REVELA, C_EXP_VIDEO), Ui::Btn::PRIMARY, gfont::ICON_PLAY);
    rx = bv.x - ui.px(8);
    Rect bf = {rx - ui.px(110), bv.y, ui.px(110), bv.h};
    ui.button(bf, "Quadro", Hit::APP, app_ctrl(WIN_REVELA, C_EXP_FRAME), Ui::Btn::SECONDARY, gfont::ICON_IMAGE);
    rx = bf.x - ui.px(8);
    Rect bl = {rx - ui.px(134), bv.y, ui.px(134), bv.h};
    ui.button(bl, "Exportar LUT", Hit::APP, app_ctrl(WIN_REVELA, C_EXP_LUT), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);

    int32_t bottom_h = kstd::clamp_i32(body.h * 36 / 100, ui.px(220), ui.px(300));
    int32_t tl_h = ui.px(92);
    Rect top = {body.x, head.bottom(), body.w, body.bottom() - head.bottom() - bottom_h - tl_h};
    int32_t mw = body.w >= ui.px(1100) ? ui.px(210) : 0;
    int32_t scw = body.w >= ui.px(900) ? ui.px(300) : 0;
    if (mw) render_media(ui, {top.x, top.y, mw, top.h});
    render_viewer(ui, {top.x + mw, top.y, top.w - mw - scw, top.h});
    if (scw) render_scopes(ui, {top.right() - scw, top.y, scw, top.h});
    render_timeline(ui, {body.x, top.bottom(), body.w, tl_h});
    Rect bp = {body.x, top.bottom() + tl_h, body.w, bottom_h};
    g.fill_rect(bp, rgba(28, 28, 33));
    g.hline(bp.x, bp.right(), bp.y, rgba(255, 255, 255, 18));
    // abas da pagina inferior
    static constexpr const char* PG[3] = {"Cor primária", "Película", "Exportar"};
    int32_t x = bp.x + ui.px(14);
    for (int i = 0; i < 3; ++i) {
        int32_t w = g.text_width(PG[i], ui.font(Type::body_bold)) + ui.px(26);
        Rect c = {x, bp.y + ui.px(8), w, ui.px(28)};
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_PAGE + i));
        if (page_ == i) g.fill_round(c, ui.px(14), rgba(255, 255, 255, 30));
        else if (hv) g.fill_round(c, ui.px(14), rgba(255, 255, 255, 14));
        g.text_center(c, PG[i], page_ == i ? rgba(245, 245, 248) : rgba(160, 160, 170), ui.font(page_ == i ? Type::body_bold : Type::body));
        x += w + ui.px(4);
    }
    Rect pc = {bp.x + ui.px(14), bp.y + ui.px(44), bp.w - ui.px(28), bp.h - ui.px(52)};
    if (page_ == P_COLOR) render_color(ui, pc);
    else if (page_ == P_FILM) render_film(ui, pc);
    else render_export(ui, pc);
}

inline void RevelaApp::render_media(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    g.fill_rect(r, rgba(26, 26, 31));
    g.vline(r.right() - 1, r.y, r.bottom(), rgba(255, 255, 255, 14));
    g.text(r.x + ui.px(14), r.y + ui.px(12), "MÍDIA", rgba(140, 140, 150), ui.font(Font{11, Weight::SEMIBOLD, false}));
    kvec<int> media;
    list_media(media);
    int32_t y = r.y + ui.px(34), rh = ui.px(44);
    for (size_t i = 0; i < media.size && y + rh <= r.bottom(); ++i) {
        const OmniNode& n = env_.fs->node(media[i]);
        Rect row = {r.x + ui.px(6), y, r.w - ui.px(12), rh - ui.px(4)};
        bool hv = ui.hot(row, Hit::APP, app_ctrl(WIN_REVELA, C_MEDIA + static_cast<int32_t>(i)));
        if (hv) g.fill_round(row, ui.px(6), rgba(255, 255, 255, 16));
        bool vid = !img::is_image_name(n.name);
        Rect th = {row.x + ui.px(6), row.y + ui.px(5), ui.px(46), row.h - ui.px(10)};
        g.fill_round_vgradient(th, ui.px(4), vid ? rgba(255, 150, 70) : rgba(90, 160, 255), vid ? rgba(150, 50, 90) : rgba(40, 70, 160));
        g.icon_center(th, ui.px(16), vid ? gfont::ICON_FILM : gfont::ICON_IMAGE, rgba(255, 255, 255, 230));
        g.text(th.right() + ui.px(8), row.y + ui.px(5), n.name, rgba(230, 230, 236), ui.font(Type::caption), row.right() - th.right() - ui.px(12));
        g.text(th.right() + ui.px(8), row.y + ui.px(21), vid ? "Vídeo GVQ" : "Foto", rgba(130, 130, 140), ui.font(Type::caption));
        y += rh;
    }
    media.release();
    g.text_wrapped({r.x + ui.px(14), r.bottom() - ui.px(40), r.w - ui.px(28), ui.px(36)}, "Clique para adicionar à linha do tempo", rgba(110, 110, 120), ui.font(Type::caption));
}

inline void RevelaApp::render_viewer(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, rgba(14, 14, 17));
    int32_t avail_w = r.w - ui.px(24), avail_h = r.h - ui.px(64);
    int32_t W = avail_w, H = W * 9 / 16;
    if (H > avail_h) { H = avail_h; W = H * 16 / 9; }
    W = kstd::max_i32(W, 64); H = kstd::max_i32(H, 36);
    if (W != pw_ || H != ph_ || !prev_) {
        if (prev_) kfree(prev_);
        if (raw_) kfree(raw_);
        if (tmp_) kfree(tmp_);
        prev_ = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
        raw_ = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
        tmp_ = static_cast<float*>(kmalloc(static_cast<size_t>((W + 3) / 4) * ((H + 3) / 4) * 2 * 4));
        pw_ = W; ph_ = H;
        dirty_frame_ = true;
    }
    Rect vr = {r.x + (r.w - W) / 2, r.y + ui.px(12) + (avail_h - H) / 2, W, H};
    if (!prev_ || !raw_) { g.text_center(vr, "Memória insuficiente", t.text3, ui.font(Type::body)); return; }
    if (clip_at(head_) != lut_clip_) dirty_lut_ = true;
    if (dirty_lut_) { ensure_lut(); dirty_frame_ = true; }
    if (dirty_frame_) {
        build_frame(prev_, W, H, head_, true, raw_);
        if (compare_) for (int32_t y = 0; y < H; ++y) for (int32_t x = 0; x < W / 2; ++x) prev_[y * W + x] = raw_[y * W + x];
        compute_scopes();
        dirty_frame_ = false;
    }
    g.shadow(vr, 0, ui.px(16), 120, 0);
    g.blit(vr.x, vr.y, prev_, W, H, W);
    if (compare_) {
        g.vline(vr.x + W / 2, vr.y, vr.bottom(), rgba(255, 255, 255, 200));
        Font cf = ui.font(Font{11, Weight::SEMIBOLD, false});
        g.text(vr.x + ui.px(10), vr.y + ui.px(8), "ANTES", rgba(255, 255, 255, 210), cf);
        g.text_right(vr.right() - ui.px(10), vr.y + ui.px(8), "DEPOIS", rgba(255, 255, 255, 210), cf);
    }
    // transporte
    int32_t ty = vr.bottom() + ui.px(12);
    char tc[24];
    timecode(head_, tc, sizeof(tc));
    int32_t bs = ui.px(34);
    Font tf = ui.font(Font{static_cast<uint16_t>(vr.w >= ui.px(560) ? 15 : 12), Weight::SEMIBOLD, true});
    g.text(vr.x, ty + ui.px(6), tc, rgba(255, 196, 80), tf, kstd::max_i32(ui.px(40), vr.w / 2 - (bs * 5 + ui.px(8) * 4) / 2 - ui.px(8)));
    int32_t cx = vr.x + vr.w / 2 - (bs * 5 + ui.px(8) * 4) / 2;
    static constexpr uint16_t IC[4] = {gfont::ICON_CHEV_LEFT, gfont::ICON_PREV, gfont::ICON_NEXT, gfont::ICON_CHEV_RIGHT};
    static constexpr int32_t CT[4] = {C_START, C_PREV, C_NEXT, C_END};
    for (int i = 0, k = 0; i < 5; ++i) {
        Rect b = {cx + i * (bs + ui.px(8)), ty, bs, bs};
        if (i == 2) {
            bool hv = ui.hot(b, Hit::APP, app_ctrl(WIN_REVELA, C_PLAY));
            g.fill_circle(b.x + bs * 0.5f, b.y + bs * 0.5f, bs * 0.5f, hv ? lighten(t.accent, 30) : t.accent);
            g.icon_center(b, bs * 46 / 100, playing_ ? static_cast<uint16_t>(gfont::ICON_PAUSE) : static_cast<uint16_t>(gfont::ICON_PLAY), rgba(255, 255, 255), Weight::BOLD);
            continue;
        }
        ui.icon_button(b, IC[k], Hit::APP, app_ctrl(WIN_REVELA, CT[k]), false, rgba(220, 220, 228));
        ++k;
    }
    // largura estreita: o botao de comparar vira so icone, a direita dos controles
    bool roomy = vr.w >= ui.px(560);
    int32_t cbw = roomy ? ui.px(150) : ui.px(34);
    Rect cb = {vr.right() - cbw, ty + ui.px(2), cbw, ui.px(30)};
    if (!roomy && cb.x < cx + 5 * (bs + ui.px(8))) cb.x = cx + 5 * (bs + ui.px(8));
    ui.button(cb, roomy ? (compare_ ? "Comparando" : "Antes/depois") : "", Hit::APP, app_ctrl(WIN_REVELA, C_COMPARE), compare_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, gfont::ICON_SPLIT);
}

inline void RevelaApp::render_scopes(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    g.fill_rect(r, rgba(26, 26, 31));
    g.vline(r.x, r.y, r.bottom(), rgba(255, 255, 255, 14));
    static constexpr const char* SC[3] = {"Onda", "Vetor", "Histog."};
    Rect seg = {r.x + ui.px(12), r.y + ui.px(10), r.w - ui.px(24), ui.px(28)};
    g.fill_round(seg, ui.px(7), rgba(255, 255, 255, 14));
    int32_t w3 = seg.w / 3;
    for (int i = 0; i < 3; ++i) {
        Rect c = {seg.x + i * w3 + ui.px(2), seg.y + ui.px(2), w3 - ui.px(4), seg.h - ui.px(4)};
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_SCOPE + i));
        if (scope_ == i) g.fill_round(c, ui.px(5), rgba(255, 255, 255, 38));
        else if (hv) g.fill_round(c, ui.px(5), rgba(255, 255, 255, 14));
        g.text_center(c, SC[i], scope_ == i ? rgba(245, 245, 248) : rgba(160, 160, 170), ui.font(Type::caption));
    }
    Rect sr = {r.x + ui.px(12), seg.bottom() + ui.px(10), r.w - ui.px(24), r.h - ui.px(60)};
    if (sr.w != sw_ || sr.h != sh_ || !scope_px_) {
        if (scope_px_) kfree(scope_px_);
        scope_px_ = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(kstd::max_i32(1, sr.w)) * kstd::max_i32(1, sr.h) * 4));
        sw_ = sr.w; sh_ = sr.h;
        compute_scopes();
    }
    if (!scope_px_) return;
    g.blit(sr.x, sr.y, scope_px_, sw_, sh_, sw_);
    // graticula
    int32_t aw = kstd::min_i32(sw_, 512), ah = kstd::min_i32(sh_, 320);
    if (scope_ == S_WAVE) {
        for (int k = 0; k <= 4; ++k) {
            int32_t y = sr.y + (ah - 1) * k / 4;
            g.hline(sr.x, sr.x + aw, y, rgba(255, 255, 255, 30));
            char lb[8] = ""; kstd::cat_u64(lb, static_cast<uint64_t>(100 - k * 25), sizeof(lb));
            g.text(sr.x + aw + ui.px(2) > sr.right() - ui.px(20) ? sr.x + ui.px(2) : sr.x + aw + ui.px(2), y - ui.px(6), lb, rgba(255, 255, 255, 90), ui.font(Font{9, Weight::REGULAR, false}));
        }
    } else if (scope_ == S_VECTOR) {
        int32_t sz = kstd::min_i32(aw, ah);
        float cx = sr.x + aw * 0.5f, cy = sr.y + ah * 0.5f, R = sz * 0.5f - 2;
        g.stroke_circle(cx, cy, R, 1.0f, rgba(255, 255, 255, 40));
        g.stroke_circle(cx, cy, R * 0.5f, 1.0f, rgba(255, 255, 255, 22));
        g.line(cx - R, cy, cx + R, cy, 1.0f, rgba(255, 255, 255, 22));
        g.line(cx, cy - R, cx, cy + R, 1.0f, rgba(255, 255, 255, 22));
        static constexpr float ANG[6] = {104, 167, 241, 284, 347, 61};
        static constexpr const char* NM[6] = {"R", "Am", "G", "Ci", "B", "Mg"};
        for (int k = 0; k < 6; ++k) {
            float sn, cs;
            gfont::sincos_deg(ANG[k], sn, cs);
            float x = cx + cs * R * 0.75f, y = cy - sn * R * 0.75f;
            g.stroke_round({static_cast<int32_t>(x) - ui.px(5), static_cast<int32_t>(y) - ui.px(5), ui.px(10), ui.px(10)}, ui.px(2), rgba(255, 255, 255, 70));
            g.text(static_cast<int32_t>(x) + ui.px(7), static_cast<int32_t>(y) - ui.px(6), NM[k], rgba(255, 255, 255, 110), ui.font(Font{9, Weight::SEMIBOLD, false}));
        }
        // linha de tom de pele
        float sn, cs;
        gfont::sincos_deg(123.0f, sn, cs);
        g.line(cx, cy, cx + cs * R, cy - sn * R, 1.0f, rgba(255, 200, 150, 60));
    }
    char lm[48] = "Luma média ";
    kstd::cat_u64(lm, luma_mean_ * 100 / 255, sizeof(lm));
    kstd::strcat_safe(lm, " IRE", sizeof(lm));
    g.text(sr.x, r.bottom() - ui.px(22), lm, rgba(150, 150, 160), ui.font(Type::caption));
}

inline void RevelaApp::render_timeline(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, rgba(19, 19, 23));
    g.hline(r.x, r.right(), r.y, rgba(255, 255, 255, 18));
    int32_t tf = kstd::max_i32(1, total_frames());
    ruler_r_ = {r.x + ui.px(56), r.y + ui.px(4), r.w - ui.px(70), ui.px(18)};
    ui.hot(ruler_r_, Hit::APP, app_ctrl(WIN_REVELA, C_RULER));
    // regua com marcas por segundo
    for (int32_t f = 0; f <= tf; f += 24) {
        int32_t x = ruler_r_.x + static_cast<int32_t>(static_cast<int64_t>(ruler_r_.w) * f / tf);
        g.vline(x, ruler_r_.y + ui.px(10), ruler_r_.bottom(), rgba(255, 255, 255, 60));
        if ((f / 24) % 2 == 0) { char s[8] = ""; kstd::cat_u64(s, static_cast<uint64_t>(f / 24), sizeof(s)); kstd::strcat_safe(s, "s", sizeof(s)); g.text(x + ui.px(3), ruler_r_.y, s, rgba(150, 150, 160), ui.font(Font{9, Weight::REGULAR, false})); }
    }
    g.text(r.x + ui.px(14), r.y + ui.px(40), "V1", rgba(170, 170, 180), ui.font(Type::body_bold));
    Rect track = {ruler_r_.x, ruler_r_.bottom() + ui.px(6), ruler_r_.w, r.h - ui.px(36)};
    int32_t x0 = track.x;
    int cur = clip_at(head_);
    for (int i = 0; i < nclips_; ++i) {
        int32_t w = static_cast<int32_t>(static_cast<int64_t>(track.w) * clip_[i].frames / tf);
        Rect c = {x0 + 1, track.y, kstd::max_i32(4, w - 2), track.h};
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_CLIP + i));
        Color a = clip_[i].video ? rgba(70, 110, 200) : rgba(60, 150, 120);
        g.fill_round(c, ui.px(5), hv ? lighten(a, 25) : a);
        g.fill_round({c.x, c.y, c.w, ui.px(16)}, ui.px(5), darken(a, 50), corner::TOP);
        g.text(c.x + ui.px(6), c.y + ui.px(2), clip_[i].name, rgba(255, 255, 255, 230), ui.font(Font{10, Weight::SEMIBOLD, false}), c.w - ui.px(10));
        // tira de "quadros"
        for (int32_t fx = c.x + ui.px(4); fx + ui.px(22) < c.right(); fx += ui.px(26)) g.fill_round({fx, c.y + ui.px(20), ui.px(22), c.h - ui.px(26)}, ui.px(2), with_alpha(rgba(255, 255, 255), 28));
        if (i == cur) g.stroke_round(c, ui.px(5), rgba(255, 196, 80), 2.0f);
        x0 += w;
    }
    // cursor de reproducao
    int32_t px = ruler_r_.x + static_cast<int32_t>(static_cast<int64_t>(ruler_r_.w) * head_ / tf);
    g.vline(px, ruler_r_.y, r.bottom() - ui.px(4), t.red);
    float tri[6] = {static_cast<float>(px - ui.px(6)), static_cast<float>(ruler_r_.y), static_cast<float>(px + ui.px(6)), static_cast<float>(ruler_r_.y), static_cast<float>(px), static_cast<float>(ruler_r_.y + ui.px(8))};
    g.fill_poly(tri, 3, t.red);
}

inline void RevelaApp::wheel_ui(Ui& ui, Rect r, const char* label, int wi) {
    Compositor& g = *ui.g;
    revela::Grade gr = cur_grade();
    const float* off = wi == 0 ? gr.lift : (wi == 1 ? gr.gamma : gr.gain);
    float k = wi == 0 ? 0.10f : (wi == 1 ? 0.18f : 0.25f);
    g.text(r.x, r.y, label, rgba(220, 220, 228), ui.font(Type::body_bold));
    Rect rs = {r.right() - ui.px(22), r.y - ui.px(2), ui.px(22), ui.px(22)};
    ui.icon_button(rs, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_REVELA, C_WHEEL_R + wi), false, rgba(160, 160, 170));
    int32_t D = kstd::min_i32(r.w, r.h - ui.px(56));
    Rect wr = {r.x + (r.w - D) / 2, r.y + ui.px(24), D, D};
    wheel_r_[wi] = wr;
    ui.hot(wr, Hit::APP, app_ctrl(WIN_REVELA, C_WHEEL + wi));
    float cx = wr.x + D * 0.5f, cy = wr.y + D * 0.5f, R = D * 0.5f;
    // anel de matizes (pontos sobrepostos: barato e suave)
    float rr_ring = R - ui.px(4);
    float dot = static_cast<float>(ui.px(3));
    for (int a = 0; a < 360; a += 3) {
        float sn, cs;
        gfont::sincos_deg(static_cast<float>(a), sn, cs);
        float ch[3];
        for (int c = 0; c < 3; ++c) {
            float s2, c2;
            gfont::sincos_deg(revela::WHEEL_AXIS[c], s2, c2);
            ch[c] = revela::clampf(0.55f + 0.6f * (cs * c2 + sn * s2), 0, 1);
        }
        g.fill_circle(cx + cs * rr_ring, cy - sn * rr_ring, dot, rgba(static_cast<uint8_t>(ch[0] * 255), static_cast<uint8_t>(ch[1] * 255), static_cast<uint8_t>(ch[2] * 255)));
    }
    g.fill_circle(cx, cy, R - ui.px(7), rgba(34, 34, 40));
    g.line(cx - R + ui.px(10), cy, cx + R - ui.px(10), cy, 1.0f, rgba(255, 255, 255, 25));
    g.line(cx, cy - R + ui.px(10), cx, cy + R - ui.px(10), 1.0f, rgba(255, 255, 255, 25));
    // posicao atual (inversa da projecao nos eixos)
    float x = 0, y = 0;
    for (int c = 0; c < 3; ++c) {
        float sn, cs;
        gfont::sincos_deg(revela::WHEEL_AXIS[c], sn, cs);
        x += off[c] / k * cs * (2.0f / 3.0f);
        y += off[c] / k * sn * (2.0f / 3.0f);
    }
    float px = cx + x * (R - ui.px(8)), py = cy - y * (R - ui.px(8));
    g.fill_circle(px, py, static_cast<float>(ui.px(6)), rgba(255, 255, 255));
    g.stroke_circle(px, py, static_cast<float>(ui.px(6)), 1.5f, rgba(0, 0, 0, 120));
    // mestre
    Rect ms = {r.x, wr.bottom() + ui.px(10), r.w, ui.px(20)};
    wheel_m_r_[wi] = ms;
    float m = wi == 0 ? gr.lift_m / 0.4f + 0.5f : (wi == 1 ? gr.gamma_m - 0.5f : gr.gain_m - 0.5f);
    ui.slider(ms, static_cast<int32_t>(revela::clampf(m, 0, 1) * 1000), Hit::APP, app_ctrl(WIN_REVELA, C_WHEEL_M + wi));
}

inline void RevelaApp::param_row(Ui& ui, Rect r, const char* label, float value, float lo, float hi, int32_t ctrl, const char* unit, int decimals) {
    Compositor& g = *ui.g;
    g.text(r.x, r.y, label, rgba(200, 200, 208), ui.font(Type::caption));
    char v[24];
    fmt_num(v, sizeof(v), value, decimals, unit);
    g.text_right(r.right(), r.y, v, rgba(255, 196, 80), ui.font(Font{11, Weight::SEMIBOLD, false, gfont::Family::UI, true}));
    Rect s = {r.x, r.y + ui.px(16), r.w, ui.px(20)};
    ui.slider(s, static_cast<int32_t>(revela::clampf((value - lo) / (hi - lo), 0, 1) * 1000), Hit::APP, app_ctrl(WIN_REVELA, ctrl));
    int idx = ctrl >= C_FPARAM ? ctrl - C_FPARAM : ctrl - C_PARAM;
    if (ctrl >= C_FPARAM) { if (idx >= 0 && idx < 8) fparam_r_[idx] = s; }
    else if (idx >= 0 && idx < 8) param_r_[idx] = s;
}

inline void RevelaApp::render_color(Ui& ui, Rect r) {
    int32_t sliders_w = kstd::min_i32(ui.px(360), r.w * 34 / 100);
    int32_t ww = (r.w - sliders_w - ui.px(40)) / 3;
    static constexpr const char* WN[3] = {"Lift (sombras)", "Gamma (meios-tons)", "Gain (realces)"};
    for (int i = 0; i < 3; ++i) wheel_ui(ui, {r.x + i * (ww + ui.px(10)), r.y, ww, r.h}, WN[i], i);
    revela::Grade gr = cur_grade();
    Rect sr = {r.right() - sliders_w, r.y, sliders_w, r.h};
    int32_t colw = (sliders_w - ui.px(16)) / 2;
    struct P { const char* n; float v, lo, hi; const char* u; int d; };
    const P ps[6] = {{"Exposição", gr.exposure, -3, 3, " EV", 2}, {"Temperatura", gr.temp, -1, 1, "", 2}, {"Matiz", gr.tint, -1, 1, "", 2},
                     {"Contraste", gr.contrast, 0.5f, 1.5f, "", 2}, {"Pivô", gr.pivot, 0.2f, 0.7f, "", 2}, {"Saturação", gr.sat, 0, 2, "", 2}};
    for (int i = 0; i < 6; ++i) {
        int col = i / 3, row = i % 3;
        param_row(ui, {sr.x + col * (colw + ui.px(16)), sr.y + row * ui.px(46), colw, ui.px(40)}, ps[i].n, ps[i].v, ps[i].lo, ps[i].hi, C_PARAM + i, ps[i].u, ps[i].d);
    }
    int32_t by = sr.y + ui.px(146);
    if (by + ui.px(30) <= r.bottom()) {
        ui.button({sr.x, by, colw, ui.px(30)}, "Zerar nota", Hit::APP, app_ctrl(WIN_REVELA, C_RESET_ALL), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
        ui.button({sr.x + colw + ui.px(16), by, colw, ui.px(30)}, "Aplicar a todos", Hit::APP, app_ctrl(WIN_REVELA, C_COPY_GRADE), Ui::Btn::SECONDARY, gfont::ICON_COPY);
    }
}

inline void RevelaApp::render_film(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    int32_t lw = r.w * 46 / 100;
    // estoques
    int32_t cy = r.y;
    for (int i = 0; i < revela::STOCKS; ++i) {
        const revela::Stock& s = revela::stock(i);
        Rect c = {r.x, cy, lw, ui.px(33)};
        if (c.bottom() > r.bottom() - ui.px(34)) break;
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_STOCK + i));
        bool on = film_.stock == i;
        g.fill_round(c, ui.px(8), on ? with_alpha(t.accent, 70) : (hv ? rgba(255, 255, 255, 20) : rgba(255, 255, 255, 8)));
        if (on) g.stroke_round(c, ui.px(8), t.accent, 1.5f);
        // amostra de cor do estoque: degradê processado pelo modelo
        Rect sw = {c.x + ui.px(8), c.y + ui.px(7), ui.px(44), c.h - ui.px(14)};
        for (int k = 0; k < 4; ++k) {
            float in[3] = {0.25f + 0.2f * k, 0.18f + 0.18f * k, 0.12f + 0.15f * k}, out[3];
            revela::Film f = film_; f.stock = i; f.amount = 1;
            revela::Grade gr{};
            revela::process(gr, f, in, out);
            g.fill_rect({sw.x + k * sw.w / 4, sw.y, sw.w / 4 + 1, sw.h}, rgba(static_cast<uint8_t>(out[0] * 255), static_cast<uint8_t>(out[1] * 255), static_cast<uint8_t>(out[2] * 255)));
        }
        g.text(sw.right() + ui.px(10), c.y + ui.px(1), s.name, rgba(240, 240, 244), ui.font(Type::body_bold), c.w / 3);
        g.text(sw.right() + ui.px(10), c.y + ui.px(17), s.desc, rgba(150, 150, 160), ui.font(Font{10, Weight::REGULAR, false}), c.right() - sw.right() - ui.px(20));
        cy += c.h + ui.px(3);
    }
    Rect pr = {r.x, r.bottom() - ui.px(28), lw, ui.px(26)};
    g.text(pr.x, g.vcenter(pr, ui.font(Type::body)), "Cópia em positivo (desligado: varredura do negativo)", rgba(210, 210, 218), ui.font(Type::caption), lw - ui.px(60));
    ui.toggle({pr.right() - ui.px(44), pr.y, ui.px(44), pr.h}, film_.print, Hit::APP, app_ctrl(WIN_REVELA, C_PRINT));
    // parametros
    Rect pa = {r.x + lw + ui.px(24), r.y, r.w - lw - ui.px(24), r.h};
    int32_t colw = (pa.w - ui.px(20)) / 2;
    struct P { const char* n; float v, lo, hi; };
    const P ps[8] = {{"Intensidade", film_.amount, 0, 1}, {"Halação", film_.halation, 0, 1}, {"Bloom", film_.bloom, 0, 1}, {"Grão", film_.grain, 0, 1},
                     {"Tamanho do grão", film_.grain_size, 1, 4}, {"Vinheta", film_.vignette, 0, 1}, {"Trepidação do quadro", film_.weave, 0, 1}, {"Respiração", film_.breath, 0, 1}};
    for (int i = 0; i < 8; ++i) {
        int col = i / 4, row = i % 4;
        param_row(ui, {pa.x + col * (colw + ui.px(20)), pa.y + row * ui.px(44), colw, ui.px(40)}, ps[i].n, ps[i].v, ps[i].lo, ps[i].hi, C_FPARAM + i, i == 4 ? " px" : "", i == 4 ? 1 : 2);
    }
    g.text_wrapped({pa.x, pa.y + ui.px(182), pa.w, ui.px(40)},
                   "Modelo físico simplificado (negativo → cópia, acoplamento entre camadas, halação, grão). Perfis ajustados a olho: não são medições de filmes comerciais.",
                   rgba(120, 120, 130), ui.font(Font{10, Weight::REGULAR, false}));
}

inline void RevelaApp::render_export(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    struct Item { const char* t; const char* d; int32_t ctrl; uint16_t ic; };
    const Item it[3] = {
        {"LUT 3D (.cube, 33³)", "Correção primária + película do clipe atual, para usar em outros editores", C_EXP_LUT, gfont::ICON_DOWNLOAD},
        {"Quadro 1280×720 (BMP)", "O quadro sob o cursor, com todos os efeitos", C_EXP_FRAME, gfont::ICON_IMAGE},
        {"Vídeo 480×270 (GVQ, 24 qps)", "Toda a linha do tempo, quadros QOI sem perdas", C_EXP_VIDEO, gfont::ICON_FILM},
    };
    int32_t cw = (r.w - ui.px(24)) / 3;
    for (int i = 0; i < 3; ++i) {
        Rect c = {r.x + i * (cw + ui.px(12)), r.y, cw, kstd::min_i32(r.h, ui.px(150))};
        g.fill_round(c, ui.px(10), rgba(255, 255, 255, 10));
        g.stroke_round(c, ui.px(10), rgba(255, 255, 255, 20));
        g.icon(c.x + ui.px(16), c.y + ui.px(16), ui.px(24), it[i].ic, rgba(255, 196, 80));
        g.text(c.x + ui.px(16), c.y + ui.px(50), it[i].t, rgba(240, 240, 244), ui.font(Type::body_bold), c.w - ui.px(32));
        g.text_wrapped({c.x + ui.px(16), c.y + ui.px(72), c.w - ui.px(32), ui.px(40)}, it[i].d, rgba(150, 150, 160), ui.font(Type::caption));
        ui.button({c.x + ui.px(16), c.bottom() - ui.px(42), ui.px(120), ui.px(30)}, "Exportar", Hit::APP, app_ctrl(WIN_REVELA, it[i].ctrl), Ui::Btn::PRIMARY);
    }
    if (out_path_[0]) {
        char m[140] = "Último arquivo: ";
        kstd::strcat_safe(m, out_path_, sizeof(m));
        g.text(r.x, r.y + ui.px(164), m, rgba(150, 200, 150), ui.font(Type::caption), r.w);
    }
}
