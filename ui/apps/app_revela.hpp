#pragma once
// Revela — editor de vídeo com correção de cor e emulação de película nativas.
//
//  * Linha do tempo com 4 faixas: V1 (principal, edição "magnética"), V2 (imagem
//    sobre imagem, com opacidade, tamanho e posição), A1 e A2 (áudio).
//  * Mídia: MP4/MOV com H.264 (Baseline, Main e High) e áudio MP3/FLAC/PCM/AAC, vídeo GVQ,
//    fotos PNG/JPEG/BMP/QOI/PPM e áudio WAV/MP3/FLAC/Ogg (kernel/media/source.hpp).
//  * Edição: arrastar para mover, bordas para aparar, dividir no cursor (S),
//    excluir fechando o buraco, duplicar, reorganizar, velocidade 0,25×–4×,
//    desfazer/refazer (Ctrl+Z / Ctrl+Y), projeto salvo em texto (.revela).
//  * Transições no corte (dissolver, pelo preto, cortina, deslizar) usando os
//    quadros além do ponto de corte quando a fonte tem; senão congela a ponta.
//  * Áudio: volume por clipe, entradas/saídas suaves, silenciar faixa/clipe,
//    áudio embutido dos vídeos com transição cruzada, forma de onda; prévia
//    tocada pelo player do sistema.
//  * Cor por clipe (rodas Lift/Gamma/Gain, exposição, temperatura...) e película
//    (modelo físico simplificado, perfis ajustados a olho: NÃO são medições de
//    filmes comerciais) por LUT 3D 33³; escopos de onda, vetor e histograma.
//  * Exporta MP4 (H.264 + FLAC) em 360p, 480p, 720p ou 1080p, GVQ sem perdas,
//    áudio WAV/FLAC, LUT .cube e quadro PNG — em segundo plano, com progresso.
#include "../app_base.hpp"
#include "../../kernel/image.hpp"
#include "../../kernel/kmath.hpp"
#include "../../kernel/media/source.hpp"
#include "../../kernel/media/h264_enc.hpp"
#include "../../kernel/media/fx.hpp"
#include "../../kernel/photo/ciencia26.hpp"
#include "../../kernel/media/mp4.hpp"
#include "../../kernel/audio/flac_enc.hpp"
#include "../../kernel/audio/player.hpp"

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

namespace revela {

// ------------------------------------------------------------------ modelo da edicao
enum Tr : uint8_t { TR_NONE = 0, TR_DISSOLVE, TR_BLACK, TR_WIPE, TR_SLIDE, TR_COUNT };
inline const char* tr_name(int t) {
    static constexpr const char* N[TR_COUNT] = {"Corte seco", "Dissolver", "Pelo preto", "Cortina", "Deslizar"};
    return N[t >= 0 && t < TR_COUNT ? t : 0];
}
enum TrackId : uint8_t { V1 = 0, V2 = 1, A1 = 2, A2 = 3, NTRACKS = 4 };
inline const char* track_name(int t) { static constexpr const char* N[NTRACKS] = {"V1", "V2", "A1", "A2"}; return N[t >= 0 && t < NTRACKS ? t : 0]; }
inline bool is_video_track(int t) { return t == V1 || t == V2; }

// Um clipe na linha do tempo. Tempos em quadros do projeto; 'in' e o deslocamento
// dentro da fonte (tambem em quadros do projeto, ja que a fonte pode ter outra taxa).
struct Clip {
    bool    used = false;
    uint8_t track = V1;
    int8_t  src = -1;
    uint8_t tr = TR_NONE;               // transicao no inicio (V1: com o clipe anterior; V2: entrada e saida)
    int32_t start = 0, len = 0, in = 0;
    int32_t tr_len = 12;                // quadros
    int32_t fade_in = 0, fade_out = 0;  // audio (quadros)
    int16_t speed = 100;                // %, 25..400 (o audio acompanha, com mudanca de tom)
    bool    muted = false;
    bool    estab = false;              // v2.6: estabilizacao (tabela por fonte, RTS)
    float   volume = 1.0f;              // 0..2
    float   opacity = 1.0f, scale = 0.42f, px = 0.80f, py = -0.75f;   // V2: imagem sobre imagem
    Grade   grade{};
    uint32_t uid = 0, gver = 0;         // chave da LUT
    int32_t end() const { return start + len; }
};

struct Res { const char* name; int32_t w, h; };
constexpr Res RES[4] = {{"360p", 640, 360}, {"480p", 854, 480}, {"720p", 1280, 720}, {"1080p", 1920, 1080}};
constexpr int QP[3] = {21, 26, 31};
constexpr const char* QNAME[3] = {"Alta", "Média", "Compacta"};
constexpr int FPS[3] = {24, 25, 30};

inline uint8_t lerp8(uint32_t a, uint32_t b, int32_t t256) { return static_cast<uint8_t>(static_cast<int32_t>(a) + (((static_cast<int32_t>(b) - static_cast<int32_t>(a)) * t256) >> 8)); }
inline uint32_t mix_px(uint32_t a, uint32_t b, int32_t t256) {
    return 0xFF000000u | (static_cast<uint32_t>(lerp8((a >> 16) & 255, (b >> 16) & 255, t256)) << 16) | (static_cast<uint32_t>(lerp8((a >> 8) & 255, (b >> 8) & 255, t256)) << 8) | lerp8(a & 255, b & 255, t256);
}

} // namespace revela

class RevelaApp final : public App {
public:
    enum Page : uint8_t { P_CLIP = 0, P_COLOR = 1, P_FILM = 2, P_EXPORT = 3 };
    enum Scope : uint8_t { S_WAVE = 0, S_VECTOR = 1, S_HIST = 2, S_PARADE = 3 };
    enum Fmt : uint8_t { F_MP4 = 0, F_GVQ = 1, F_WAV = 2, F_FLAC = 3 };
    static constexpr int MAXSRC = 24, MAXCLIPS = 64, UNDO = 32;

    void set_player(audio::Player* p) { pl_ = p; }
    void on_open() override { if (!nclips() && env_.fs) default_project(); dirty_frame_ = true; }

    // ---------------------------------------------------------------- acesso (testes e scripts)
    int nclips() const { int n = 0; for (const auto& c : clip_) n += c.used; return n; }
    int clips() const { return nclips(); }
    int clips_on(int track) const { int n = 0; for (const auto& c : clip_) n += c.used && c.track == track; return n; }
    const revela::Clip* clip(int i) const { return i >= 0 && i < MAXCLIPS && clip_[i].used ? &clip_[i] : nullptr; }
    // i-esimo clipe da faixa, em ordem de tempo
    int nth_on(int track, int k) const {
        int order[MAXCLIPS], n = sorted(track, order);
        return k >= 0 && k < n ? order[k] : -1;
    }
    int32_t total_frames() const { int32_t t = 0; for (const auto& c : clip_) if (c.used && c.end() > t) t = c.end(); return t; }
    int32_t playhead() const { return head_; }
    int fps() const { return revela::FPS[fps_i_]; }
    void seek(int32_t f) { head_ = kstd::clamp_i32(f, 0, kstd::max_i32(0, total_frames() - 1)); dirty_frame_ = true; if (playing_) restart_audio(); redraw(); }
    int selected() const { return sel_; }
    void select(int i) { sel_ = (i >= 0 && i < MAXCLIPS && clip_[i].used) ? i : -1; dirty_frame_ = true; redraw(); }
    revela::Clip* sel_clip() { return sel_ >= 0 && clip_[sel_].used ? &clip_[sel_] : nullptr; }
    void set_page(Page p) { page_ = p; redraw(); }
    void set_scope(Scope s) { scope_ = s; dirty_frame_ = true; redraw(); }
    void set_compare(bool on) { compare_ = on; dirty_frame_ = true; redraw(); }
    revela::Film& film() { ++film_ver_; dirty_frame_ = true; redraw(); return film_; }
    // nota de cor do clipe selecionado (ou do que esta sob o cursor de reproducao)
    revela::Grade* grade() { int c = grade_target(); if (c < 0) return nullptr; ++clip_[c].gver; ++edit_seq_; dirty_frame_ = true; redraw(); return &clip_[c].grade; }
    void set_playing(bool on) { if (on) play(); else stop_play(); }
    bool playing() const { return playing_; }
    uint32_t luma_mean() const { return luma_mean_; }
    const char* last_output() const { return out_path_; }
    const media::Source* source(int i) const { return i >= 0 && i < MAXSRC && lib_[i].valid() ? &lib_[i] : nullptr; }
    int sources() const { int n = 0; for (const auto& s : lib_) n += s.valid(); return n; }
    void set_export(int fmt, int res, int quality) { fmt_ = static_cast<uint8_t>(kstd::clamp_i32(fmt, 0, 3)); res_i_ = static_cast<uint8_t>(kstd::clamp_i32(res, 0, 3)); q_i_ = static_cast<uint8_t>(kstd::clamp_i32(quality, 0, 2)); redraw(); }
    bool exporting() const { return job_ != nullptr; }
    int export_percent() const { return job_ && job_->total ? static_cast<int>(static_cast<int64_t>(job_->done) * 100 / job_->total) : 0; }

    // edicao
    int  add_media(int node, int track = -1, int32_t at = -1);
    bool split_at_playhead();
    int  detectar_cortes();          // v2.6: divide o clipe nos cortes de cena (twin comparison)
    bool alternar_estab();           // v2.6: estabiliza o clipe (estimate_shift + Kalman RTS)
    bool analisar_estab(int src);
    struct Estab { float* cx = nullptr; float* cy = nullptr; int n = 0; float zoom = 1.0f; float tremor = 0, residual = 0;
                   void release() { if (cx) kfree(cx); if (cy) kfree(cy); cx = cy = nullptr; n = 0; } };
    Estab estab_[24]{};
    const Estab* estab_de(int src) const { return src >= 0 && src < 24 && estab_[src].n ? &estab_[src] : nullptr; }
    bool delete_selected(bool ripple = true);
    bool nudge_selected(int dir);                       // troca de lugar com o vizinho (reorganizar)
    bool move_selected_to(int32_t start);
    bool trim_selected(int32_t d_start, int32_t d_end);
    bool set_transition(int type, int32_t len);
    bool set_track(int track);
    bool duplicate_selected();
    bool undo();
    bool redo();
    // audio e quadros (tambem usados pela exportacao)
    bool mix_audio(int64_t from, uint32_t n, int16_t* out);
    bool render_frame(int32_t t, int32_t W, int32_t H, uint32_t* out, bool proxy, bool graded = true);
    // arquivos
    bool export_lut(char* path, size_t n);
    bool export_frame();
    bool start_export();
    void step_export(int frames);
    void cancel_export();
    bool save_project(char* path, size_t n);
    bool load_project(int node);

    // ---------------------------------------------------------------- entrada
    bool key(const InputEvent& ev) override;
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override { (void)mx; (void)my; (void)buttons; (void)down; if (up) end_drag(); }
    void wheel_ctrl(int32_t delta, int32_t ctrl) override;
    bool animating() const override { return playing_ || job_ != nullptr; }
    void tick(uint64_t now_ms) override;
    bool open_node(int node) override;
    void render(Ui& ui, Rect body, bool focused) override;

private:
    // ---------------------------------------------------------------- controles
    enum : int32_t {
        C_PLAY = 1, C_PREV, C_NEXT, C_START, C_END, C_COMPARE, C_RULER, C_PAGE = 10, C_SCOPE = 20,
        C_WHEEL = 100, C_WHEEL_M = 110, C_WHEEL_R = 120, C_PARAM = 130, C_STOCK = 160, C_FPARAM = 170, C_PRINT = 190, C_PANELSW = 195,
        C_EXP_LUT = 200, C_EXP_FRAME, C_EXPORT, C_RESET_ALL, C_COPY_GRADE, C_CANCEL, C_SAVE, C_UNDO, C_REDO,
        C_SPLIT = 220, C_DELETE, C_LEFT, C_RIGHT, C_ZIN, C_ZOUT, C_ZFIT, C_TO_V2, C_TO_V1, C_TO_A, C_DUP, C_MUTE, C_CORTES, C_ESTAB,
        C_TR = 240, C_FMT = 250, C_RES = 260, C_QUAL = 270, C_FPS = 280, C_TMUTE = 290, C_ISL = 300,
        C_TLBG = 400, C_CLIP = 1000, C_TRIM_L = 1100, C_TRIM_R = 1200, C_MEDIA = 1300
    };
    static constexpr int ISL = 9;           // sliders do inspetor
    bool short_ = false, panel_mode_ = false;   // v4.5 a11y: tela baixa — visor e painel de ajustes alternam
    static constexpr int MEDIA_MAX = 48;

    // ---------------------------------------------------------------- biblioteca de midia
    int find_source(int node) const { for (int i = 0; i < MAXSRC; ++i) if (lib_[i].valid() && lib_[i].node == node) return i; return -1; }
    int open_source(int node) {
        int s = find_source(node);
        if (s >= 0 && lib_[s].alive()) return s;
        if (s >= 0) { lib_[s].release(); estab_[s].release(); }
        if (s < 0) for (int i = 0; i < MAXSRC; ++i) if (!lib_[i].valid() && !source_in_use(i)) { s = i; break; }
        if (s < 0) { gc_sources(); for (int i = 0; i < MAXSRC; ++i) if (!lib_[i].valid()) { s = i; break; } }
        if (s < 0) return -1;
        estab_[s].release();
        if (!lib_[s].open(*env_.fs, node, ++src_uid_)) { last_err_ = lib_[s].error; lib_[s].release(); return -1; }
        return s;
    }
    bool source_in_use(int s) const { for (const auto& c : clip_) if (c.used && c.src == s) return true; return false; }
    void gc_sources() { for (int i = 0; i < MAXSRC; ++i) if (lib_[i].valid() && !source_in_use(i)) { lib_[i].release(); estab_[i].release(); } }
    double src_seconds(const revela::Clip& c, int32_t local) const { return (c.in + static_cast<double>(local) * c.speed / 100.0) / fps(); }
    // quantos quadros do projeto a fonte ainda tem a partir de 'in' (velocidade 100%); fotos: sem limite
    int32_t src_room(const revela::Clip& c) const {
        const media::Source& s = lib_[c.src];
        if (s.kind == media::Kind::IMAGE) return 1 << 28;
        double total = s.duration * fps();
        return static_cast<int32_t>((total - c.in) * 100.0 / c.speed);
    }

    // ---------------------------------------------------------------- linha do tempo
    int sorted(int track, int* out) const {
        int n = 0;
        for (int i = 0; i < MAXCLIPS; ++i) if (clip_[i].used && clip_[i].track == track) out[n++] = i;
        for (int i = 1; i < n; ++i) { int v = out[i], j = i - 1; while (j >= 0 && clip_[out[j]].start > clip_[v].start) { out[j + 1] = out[j]; --j; } out[j + 1] = v; }
        return n;
    }
    int clip_at(int track, int32_t t) const {
        for (int i = 0; i < MAXCLIPS; ++i) { const auto& c = clip_[i]; if (c.used && c.track == track && t >= c.start && t < c.end()) return i; }
        return -1;
    }
    int prev_adjacent(int ci) const {
        const auto& c = clip_[ci];
        for (int i = 0; i < MAXCLIPS; ++i) if (i != ci && clip_[i].used && clip_[i].track == c.track && clip_[i].end() == c.start) return i;
        return -1;
    }
    int next_adjacent(int ci) const {
        const auto& c = clip_[ci];
        for (int i = 0; i < MAXCLIPS; ++i) if (i != ci && clip_[i].used && clip_[i].track == c.track && clip_[i].start == c.end()) return i;
        return -1;
    }
    // espaco livre na faixa ao redor do clipe (sem sobrepor)
    void free_span(int ci, int32_t& lo, int32_t& hi) const {
        const auto& c = clip_[ci];
        lo = 0; hi = 1 << 28;
        for (int i = 0; i < MAXCLIPS; ++i) {
            const auto& o = clip_[i];
            if (i == ci || !o.used || o.track != c.track) continue;
            if (o.end() <= c.start && o.end() > lo) lo = o.end();
            if (o.start >= c.end() && o.start < hi) hi = o.start;
        }
    }
    int alloc_clip() { for (int i = 0; i < MAXCLIPS; ++i) if (!clip_[i].used) return i; return -1; }
    int32_t track_end(int track) const { int32_t e = 0; for (const auto& c : clip_) if (c.used && c.track == track && c.end() > e) e = c.end(); return e; }
    bool range_free(int track, int32_t a, int32_t b, int ignore = -1) const {
        for (int i = 0; i < MAXCLIPS; ++i) { const auto& c = clip_[i]; if (i != ignore && c.used && c.track == track && c.start < b && c.end() > a) return false; }
        return true;
    }
    // desloca os clipes da faixa a partir de 'from' (fecha/abre buracos: edicao "magnetica" da V1)
    void ripple(int track, int32_t from, int32_t delta) { for (auto& c : clip_) if (c.used && c.track == track && c.start >= from) c.start += delta; }
    int grade_target() const { if (sel_ >= 0 && clip_[sel_].used && revela::is_video_track(clip_[sel_].track)) return sel_; int c = clip_at(revela::V1, head_); return c; }
    // durante um arrasto a previa de audio so e refeita ao soltar (end_drag)
    void touch() { ++edit_seq_; dirty_frame_ = true; if (playing_ && !held_) restart_audio(); redraw(); }

    // ---------------------------------------------------------------- desfazer (pilhas de estados)
    // Arrastos (mover/aparar clipes, sliders, rodas de cor) guardam o estado ao apertar e so viram
    // um passo de "desfazer" ao soltar, se algo mudou. Botoes empilham o proprio passo.
    struct Snap { revela::Clip c[MAXCLIPS]; int sel; revela::Film film; };
    Snap* ust_ = nullptr;                   // [0, UNDO) anel de desfazer, [UNDO, 2*UNDO) refazer, [2*UNDO] pendente
    int un_ = 0, u0_ = 0, rn_ = 0;
    bool pend_ = false;
    uint32_t edit_seq_ = 0, pend_seq_ = 0;
    bool hist_alloc() { if (!ust_) ust_ = static_cast<Snap*>(kmalloc(sizeof(Snap) * (UNDO * 2 + 1))); return ust_ != nullptr; }
    Snap& ring(int i) { return ust_[(u0_ + i) % UNDO]; }
    void save(Snap& s) const { for (int i = 0; i < MAXCLIPS; ++i) s.c[i] = clip_[i]; s.sel = sel_; s.film = film_; }
    void ring_push() { if (un_ == UNDO) { u0_ = (u0_ + 1) % UNDO; --un_; } }
    void push_undo() { pend_ = false; if (!hist_alloc()) return; ring_push(); save(ring(un_)); ++un_; rn_ = 0; ++edit_seq_; }
    void begin_pending() { if (hist_alloc()) { save(ust_[UNDO * 2]); pend_ = true; pend_seq_ = edit_seq_; } }
    void commit_pending() {
        if (!pend_ || !ust_) return;
        pend_ = false;
        if (pend_seq_ == edit_seq_) return;                 // nada mudou
        ring_push();
        ring(un_) = ust_[UNDO * 2];
        ++un_; rn_ = 0;
    }
    void restore(const Snap& s) {
        for (int i = 0; i < MAXCLIPS; ++i) clip_[i] = s.c[i];
        sel_ = s.sel; film_ = s.film; ++film_ver_;
        for (auto& c : clip_) ++c.gver;
        ++edit_seq_;
        dirty_frame_ = true;
        redraw();
    }

    // ---------------------------------------------------------------- projeto padrao
    void default_project();
    void list_media(kvec<int>& out) const;

    // ---------------------------------------------------------------- quadro
    const revela::Lut* lut_for(const revela::Clip& c);
    const img::Image* frame_of(const revela::Clip& c, int32_t local, bool proxy, img::Image& hold);
    void place(const img::Image& im, uint32_t* dst, int32_t W, int32_t H, const revela::Clip& c, int32_t local, int32_t t, bool fx, int32_t ox, int32_t oy, int32_t bw, int32_t bh, int32_t stride);
    void layer(int ci, int32_t t, int32_t W, int32_t H, uint32_t* dst, bool proxy, bool graded);
    void film_fx(uint32_t* dst, int32_t W, int32_t H, int32_t t, float* tmp);
    void compute_scopes();

    // ---------------------------------------------------------------- reproducao
    void play();
    void stop_play() { playing_ = false; if (pl_ && audio_on_) pl_->stop(); audio_on_ = false; redraw(); }
    void restart_audio();

    // ---------------------------------------------------------------- exportacao
    struct Job {
    uint8_t fmt = F_MP4;
    int32_t W = 0, H = 0, fps = 24, total = 0, done = 0;
    int64_t audio_done = 0, audio_total = 0;
    h264::Encoder* enc = nullptr;
    flac::Encoder* fenc = nullptr;
    mp4::Writer wr{};
    int vt = -1, at = -1;
    kbuf body{};                            // GVQ / WAV / FLAC
    uint32_t* frame = nullptr;
    float* tmp = nullptr;
    int16_t* pcm = nullptr;
    kbuf sample{}, fl{};
    uint64_t t0 = 0;
    bool failed = false;
    const char* why = nullptr;
    void release() {
        if (enc) { enc->~Encoder(); kfree(enc); enc = nullptr; }
        if (fenc) { fenc->~Encoder(); kfree(fenc); fenc = nullptr; }
        wr.release(); body.release(); sample.release(); fl.release();
        if (frame) kfree(frame);
        if (tmp) kfree(tmp);
        if (pcm) kfree(pcm);
        frame = nullptr; tmp = nullptr; pcm = nullptr;
    }
    };
    Job* job_ = nullptr;
    void finish_export(bool ok, const char* why);
    int write_out(const char* dir, const char* base, const char* ext, const void* d, size_t n, char* path_out);

    // ---------------------------------------------------------------- arrasto
    void end_drag() {
        bool was = held_;
        held_ = false;
        drag_ = D_NONE;
        commit_pending();
        if (was) { dirty_frame_ = true; if (playing_) restart_audio(); }
    }
    int32_t frame_at_x(int32_t x) const { return tl_x0_ + static_cast<int32_t>((x - tl_r_.x) / (ppf_ > 0 ? ppf_ : 1.0f)); }

    // ---------------------------------------------------------------- interface
    void render_header(Ui& ui, Rect r);
    void render_viewer(Ui& ui, Rect r);
    void render_scopes(Ui& ui, Rect r);
    void render_media(Ui& ui, Rect r);
    void render_timeline(Ui& ui, Rect r);
    void render_clip_page(Ui& ui, Rect r);
    void render_color(Ui& ui, Rect r);
    void render_film(Ui& ui, Rect r);
    void render_export(Ui& ui, Rect r);
    void wheel_ui(Ui& ui, Rect r, const char* label, int wi);
    void param_row(Ui& ui, Rect r, const char* label, float value, float lo, float hi, int32_t ctrl, const char* fmt_unit, int decimals);
    bool chip(Ui& ui, Rect r, const char* label, bool on, int32_t ctrl);
    static void fmt_num(char* o, size_t n, float v, int decimals, const char* unit);
    void timecode(int32_t f, char* o, size_t n) const;
    void notify(const char* m, Tone t) { if (env_.desk) env_.desk->notify("Revela", m, t); }

    // ---------------------------------------------------------------- estado
    media::Source lib_[MAXSRC]{};
    uint32_t src_uid_ = 0;
    revela::Clip clip_[MAXCLIPS]{};
    uint32_t clip_uid_ = 0;
    int sel_ = -1;
    int32_t head_ = 0;
    uint8_t fps_i_ = 0, fmt_ = F_MP4, res_i_ = 2, q_i_ = 1;
    bool playing_ = false, compare_ = false, audio_on_ = false;
    uint64_t play_t0_ = 0, now_ = 0;
    int32_t play_from_ = 0;
    bool track_mute_[revela::NTRACKS] = {false, false, false, false};
    revela::Film film_{};
    uint32_t film_ver_ = 1;
    struct LutSlot { uint32_t uid = 0, ver = 0; uint64_t stamp = 0; revela::Lut lut{}; };
    LutSlot luts_[6]{};
    uint64_t lut_clock_ = 0;
    bool dirty_frame_ = true;
    Page page_ = P_CLIP;
    Scope scope_ = S_WAVE;
    audio::Player* pl_ = nullptr;
    const char* last_err_ = nullptr;
    // previa
    uint32_t* prev_ = nullptr;
    uint32_t* raw_ = nullptr;
    float* tmp_ = nullptr;
    int32_t pw_ = 0, ph_ = 0;
    uint32_t* scope_px_ = nullptr;
    int32_t sw_ = 0, sh_ = 0;
    uint32_t luma_mean_ = 0;
    // linha do tempo
    Rect tl_r_{0, 0, 0, 0}, ruler_r_{0, 0, 0, 0};
    float ppf_ = 4.0f;                      // pixels por quadro
    bool fit_ = true;
    int32_t tl_x0_ = 0;                     // primeiro quadro visivel
    enum Drag : uint8_t { D_NONE, D_MOVE, D_TRIM_L, D_TRIM_R };
    Drag drag_ = D_NONE;
    int drag_clip_ = -1;
    bool held_ = false;                     // um controle esta apertado (o desktop repete o clique ao arrastar)
    int32_t held_ctrl_ = 0;
    int32_t grab_ = 0;
    // controles com area de arrasto
    Rect wheel_r_[3]{}, wheel_m_r_[3]{}, param_r_[8]{}, fparam_r_[8]{}, isl_r_[ISL]{};
    int32_t media_scroll_ = 0;
    int     shuttle_ = 1;                   // velocidade J/K/L (-2, -1, 1, 2)
    int32_t in_mark_ = -1, out_mark_ = -1;  // marcadores de loop I / O
    char out_path_[128] = "";
};

// ======================================================================= projeto padrao e midia
inline void RevelaApp::default_project() {
    for (auto& c : clip_) c = revela::Clip{};
    sel_ = -1; head_ = 0;
    struct D { const char* path; int track; int32_t len; uint8_t tr; };
    static constexpr D DEF[] = {
        {"/disco/videos/mar_ao_entardecer.mp4", revela::V1, 72, revela::TR_NONE},
        {"/disco/videos/cidade_a_noite.mp4", revela::V1, 72, revela::TR_DISSOLVE},
        {"/disco/videos/por_do_sol.gvq", revela::V1, 48, revela::TR_WIPE},
        {"/disco/fotos/entardecer.png", revela::V1, 72, revela::TR_BLACK},
    };
    for (const D& d : DEF) {
        int n = env_.fs ? env_.fs->resolve(d.path, OmniFS::ROOT) : -1;
        if (n < 0) continue;
        int ci = add_media(n, d.track, -1);
        if (ci < 0) continue;
        revela::Clip& c = clip_[ci];
        if (c.len > d.len) c.len = d.len;
        c.tr = d.tr;
    }
    // trilha sonora em A1, com entrada e saida suaves
    int m = env_.fs ? env_.fs->resolve("/disco/musicas/flac_16_estereo.flac", OmniFS::ROOT) : -1;
    if (m >= 0) {
        int ci = add_media(m, revela::A1, 0);
        if (ci >= 0) { clip_[ci].volume = 0.35f; clip_[ci].fade_in = 24; clip_[ci].fade_out = 36; if (clip_[ci].len > total_frames()) clip_[ci].len = total_frames(); }
    }
    if (int c0 = nth_on(revela::V1, 0); c0 >= 0) { clip_[c0].grade.gain[0] = 0.04f; clip_[c0].grade.lift[2] = 0.015f; }
    sel_ = nth_on(revela::V1, 0);
    un_ = u0_ = rn_ = 0;
    fit_ = true;
}

inline void RevelaApp::list_media(kvec<int>& out) const {
    out.clear();
    if (!env_.fs) return;
    static constexpr const char* DIRS[] = {"/disco/videos", "/usuarios/admin/Videos", "/disco/fotos", "/usuarios/admin/Imagens", "/disco/fotos/camera", "/disco/musicas", "/disco/exportados"};
    for (const char* dp : DIRS) {
        int dir = env_.fs->resolve(dp, OmniFS::ROOT);
        if (dir < 0) continue;
        kvec<int> kids;
        env_.fs->children_of(dir, kids);
        for (size_t i = 0; i < kids.size && out.size < MEDIA_MAX; ++i) {
            const OmniNode& n = env_.fs->node(kids[i]);
            if (n.is_dir || n.name[0] == '.') continue;
            if (media::is_video_name(n.name) || img::is_image_name(n.name) || media::is_audio_name(n.name)) out.push(kids[i]);
        }
        kids.release();
    }
}

// Adiciona um arquivo a linha do tempo. Video/foto: fim da V1 (ou faixa pedida). Audio: A1/A2 no cursor.
inline int RevelaApp::add_media(int node, int track, int32_t at) {
    if (!env_.fs) return -1;
    int s = open_source(node);
    if (s < 0) { notify(last_err_ ? last_err_ : "Formato não suportado", Tone::ERR); return -1; }
    const media::Source& src = lib_[s];
    if (track < 0) track = src.is_visual() ? revela::V1 : revela::A1;
    if (!src.is_visual() && revela::is_video_track(track)) track = revela::A1;
    if (src.is_visual() && !revela::is_video_track(track)) track = revela::V1;
    int ci = alloc_clip();
    if (ci < 0) { notify("Limite de clipes atingido", Tone::WARN); return -1; }
    int32_t len = src.kind == media::Kind::IMAGE ? 5 * fps() : static_cast<int32_t>(src.duration * fps() + 0.5);
    if (len < 1) len = 1;
    if (at < 0) {
        if (track == revela::V1) at = track_end(revela::V1);
        else {
            at = head_;
            if (!range_free(track, at, at + len)) {                  // tenta a outra faixa de audio/video
                int other = track == revela::A1 ? revela::A2 : track == revela::A2 ? revela::A1 : revela::V1;
                if (range_free(other, at, at + len)) track = other;
                else at = track_end(track);
            }
        }
    } else if (!range_free(track, at, at + len)) at = track_end(track);
    push_undo();
    revela::Clip& c = clip_[ci];
    c = revela::Clip{};
    c.used = true; c.track = static_cast<uint8_t>(track); c.src = static_cast<int8_t>(s);
    c.start = at; c.len = len; c.uid = ++clip_uid_;
    if (track == revela::V2) c.tr = revela::TR_DISSOLVE;
    if (src.note) notify(src.note, Tone::WARN);
    dirty_frame_ = true;
    redraw();
    return ci;
}

// ======================================================================= edicao
inline bool RevelaApp::split_at_playhead() {
    int ci = sel_ >= 0 && clip_[sel_].used && head_ > clip_[sel_].start && head_ < clip_[sel_].end() ? sel_ : clip_at(revela::V1, head_);
    if (ci < 0 || head_ <= clip_[ci].start || head_ >= clip_[ci].end()) return false;
    int ni = alloc_clip();
    if (ni < 0) return false;
    push_undo();
    revela::Clip& a = clip_[ci];
    revela::Clip b = a;
    int32_t cut = head_ - a.start;
    b.start = head_; b.len = a.len - cut; b.in = a.in + cut * a.speed / 100; b.tr = revela::TR_NONE; b.uid = ++clip_uid_; b.fade_in = 0;
    a.len = cut; a.fade_out = 0;
    clip_[ni] = b;
    sel_ = ni;
    touch();
    return true;
}
// ======================================================================= v2.6: cortes e estabilizacao
// Corta o clipe selecionado (ou o da agulha em V1) em cada corte seco de cena.
// Analise nos proxies (rapida); dissolves sao relatados, nao cortados.
inline int RevelaApp::detectar_cortes() {
    int ci = sel_ >= 0 && clip_[sel_].used && revela::is_video_track(clip_[sel_].track) ? sel_ : clip_at(revela::V1, head_);
    if (ci < 0 || clip_[ci].src < 0 || lib_[clip_[ci].src].kind == media::Kind::IMAGE) { notify("Selecione um clipe de vídeo", Tone::WARN); return 0; }
    ciencia::DetectorCortes det; det.reset();
    const revela::Clip c0 = clip_[ci];
    for (int32_t l = 0; l <= c0.len; ++l) {
        img::Image hold;
        const img::Image* im = frame_of(c0, l < c0.len ? l : c0.len - 1, true, hold);
        if (im && im->px) det.quadro(ciencia::assinatura(im->px, im->w, im->h));
        hold.release();
    }
    int feitos = 0;
    if (det.ncortes) {
        push_undo();
        int32_t salva_head = head_;
        for (int i = det.ncortes - 1; i >= 0; --i) {        // de tras para frente: os indices continuam validos
            int32_t t = c0.start + det.cortes[i];
            if (t <= c0.start || t >= c0.start + c0.len) continue;
            sel_ = ci; head_ = t;
            int ni = alloc_clip(); if (ni < 0) break;
            revela::Clip& a = clip_[ci]; revela::Clip b = a;
            int32_t cut = t - a.start;
            b.start = t; b.len = a.len - cut; b.in = a.in + cut * a.speed / 100; b.tr = revela::TR_NONE; b.uid = ++clip_uid_; b.fade_in = 0;
            a.len = cut; a.fade_out = 0; clip_[ni] = b;
            ++feitos;
        }
        head_ = salva_head; sel_ = ci;
        touch();
    }
    char m[128] = "";
    kstd::cat_u64(m, static_cast<uint64_t>(feitos), sizeof(m));
    kstd::strcat_safe(m, feitos == 1 ? " corte de cena encontrado" : " cortes de cena encontrados", sizeof(m));
    if (det.ngrad) { kstd::strcat_safe(m, "; ", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(det.ngrad), sizeof(m)); kstd::strcat_safe(m, det.ngrad == 1 ? " transição gradual (mantida)" : " transições graduais (mantidas)", sizeof(m)); }
    notify(m, feitos ? Tone::OK : Tone::NORMAL);
    return feitos;
}
inline bool RevelaApp::analisar_estab(int src) {
    if (src < 0 || src >= MAXSRC || !lib_[src].valid() || lib_[src].kind == media::Kind::IMAGE) return false;
    media::Source& S = lib_[src];
    int n = S.frames; if (n < 2) return false; if (n > 4000) n = 4000;
    Estab& e = estab_[src]; e.release();
    float* zx = static_cast<float*>(kmalloc(sizeof(float) * 4 * static_cast<size_t>(n)));
    uint32_t* prev = nullptr; int32_t pw = 0, ph = 0;
    if (!zx) return false;
    float* zy = zx + n; float* sx = zy + n; float* sy = sx + n;
    float ax = 0, ay = 0, escala = 1.0f, conf_soma = 0;
    for (int f = 0; f < n; ++f) {
        const img::Image* im = S.proxy(f);
        if (!im || !im->px) { zx[f] = ax; zy[f] = ay; continue; }
        if (!prev) { pw = im->w; ph = im->h; prev = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(pw) * ph * 4)); if (!prev) break; escala = static_cast<float>(S.w) / static_cast<float>(pw); }
        else if (im->w == pw && im->h == ph) {
            int32_t dx = 0, dy = 0; float cf = 0;
            int32_t ms = kstd::clamp_i32(pw / 24, 2, 8);
            if (vfx::estimate_shift(prev, im->px, pw, ph, ms, dx, dy, cf) && cf > 0.05f) { ax -= static_cast<float>(dx); ay -= static_cast<float>(dy); conf_soma += cf; }
        }
        if (im->w == pw && im->h == ph) for (size_t i = 0, k = static_cast<size_t>(pw) * ph; i < k; ++i) prev[i] = im->px[i];
        zx[f] = ax; zy[f] = ay;
    }
    if (prev) kfree(prev);
    bool ok = ciencia::suavizar_rts(zx, n, 0.002f, 4.0f, sx) && ciencia::suavizar_rts(zy, n, 0.002f, 4.0f, sy);
    if (ok) {
        e.cx = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(n)));
        e.cy = static_cast<float*>(kmalloc(sizeof(float) * static_cast<size_t>(n)));
        if (!e.cx || !e.cy) { e.release(); ok = false; }
    }
    if (ok) {
        float mgx = 0.05f * pw, mgy = 0.05f * ph;   // margem de recorte: 5% por lado
        double t2 = 0, r2 = 0;
        for (int f = 0; f < n; ++f) {
            float cx = ciencia::cf_clamp(sx[f] - zx[f], -mgx, mgx), cy = ciencia::cf_clamp(sy[f] - zy[f], -mgy, mgy);
            e.cx[f] = cx * escala; e.cy[f] = cy * escala;
            if (f) { float jx = zx[f] - zx[f - 1], jy = zy[f] - zy[f - 1]; float kx = sx[f] - sx[f - 1], ky = sy[f] - sy[f - 1]; t2 += jx * jx + jy * jy; r2 += kx * kx + ky * ky; }
        }
        e.n = n; e.zoom = 1.0f / 0.90f;
        e.tremor = static_cast<float>(kmath::sqrt(t2 / (n - 1)) * escala); e.residual = static_cast<float>(kmath::sqrt(r2 / (n - 1)) * escala);
    }
    kfree(zx);
    (void)conf_soma;
    return ok;
}
inline bool RevelaApp::alternar_estab() {
    revela::Clip* c = sel_clip();
    if (!c || !revela::is_video_track(c->track) || c->src < 0 || lib_[c->src].kind == media::Kind::IMAGE) { notify("Selecione um clipe de vídeo", Tone::WARN); return false; }
    push_undo();
    if (c->estab) { c->estab = false; touch(); notify("Estabilização desligada", Tone::NORMAL); return true; }
    if (!estab_de(c->src) && !analisar_estab(c->src)) { notify("Não foi possível analisar o movimento (memória ou quadros)", Tone::ERR); return false; }
    c->estab = true; touch();
    const Estab* e = estab_de(c->src);
    char m[128] = "Estabilizado: tremor ";
    kstd::cat_u64(m, static_cast<uint64_t>(e->tremor * 10 + 0.5f) / 10, sizeof(m)); kstd::strcat_safe(m, ",", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(e->tremor * 10 + 0.5f) % 10, sizeof(m));
    kstd::strcat_safe(m, " px/quadro -> ", sizeof(m));
    kstd::cat_u64(m, static_cast<uint64_t>(e->residual * 10 + 0.5f) / 10, sizeof(m)); kstd::strcat_safe(m, ",", sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(e->residual * 10 + 0.5f) % 10, sizeof(m));
    kstd::strcat_safe(m, " (Kalman RTS, recorte 5%)", sizeof(m));
    notify(m, Tone::OK);
    return true;
}
inline bool RevelaApp::delete_selected(bool ripple_v1) {
    revela::Clip* c = sel_clip();
    if (!c) return false;
    push_undo();
    int32_t s = c->start, l = c->len;
    int tr = c->track;
    c->used = false;
    if (ripple_v1 && tr == revela::V1) ripple(revela::V1, s + l, -l);
    sel_ = clip_at(tr, s);
    gc_sources();
    touch();
    return true;
}
inline bool RevelaApp::nudge_selected(int dir) {
    revela::Clip* c = sel_clip();
    if (!c) return false;
    int order[MAXCLIPS], n = sorted(c->track, order), k = -1;
    for (int i = 0; i < n; ++i) if (order[i] == sel_) k = i;
    int j = k + (dir < 0 ? -1 : 1);
    if (k < 0 || j < 0 || j >= n) return false;
    push_undo();
    revela::Clip& a = clip_[order[dir < 0 ? j : k]];   // o que vem primeiro
    revela::Clip& b = clip_[order[dir < 0 ? k : j]];
    // troca a ordem mantendo o inicio do primeiro e o espaco entre eles
    int32_t gap = b.start - a.end(), s0 = a.start;
    b.start = s0;
    a.start = b.end() + gap;
    touch();
    return true;
}
inline bool RevelaApp::move_selected_to(int32_t start) {
    revela::Clip* c = sel_clip();
    if (!c) return false;
    int32_t lo, hi;
    free_span(sel_, lo, hi);
    start = kstd::clamp_i32(start, lo, kstd::max_i32(lo, hi - c->len));
    if (start == c->start) return false;
    c->start = start;
    touch();
    return true;
}
inline bool RevelaApp::trim_selected(int32_t ds, int32_t de) {
    revela::Clip* c = sel_clip();
    if (!c) return false;
    int32_t lo, hi;
    free_span(sel_, lo, hi);
    bool changed = false;
    if (ds) {
        int32_t ns = kstd::clamp_i32(c->start + ds, lo, c->end() - 1);
        int32_t d = ns - c->start;
        int32_t nin = c->in + d * c->speed / 100;
        if (nin < 0 && lib_[c->src].kind != media::Kind::IMAGE) { d = -c->in * 100 / c->speed; ns = c->start + d; nin = c->in + d * c->speed / 100; }
        if (nin < 0) nin = 0;
        if (d) { c->start = ns; c->len -= d; c->in = nin; changed = true; }
    }
    if (de) {
        int32_t ne = kstd::clamp_i32(c->end() + de, c->start + 1, hi);
        int32_t nl = ne - c->start;
        if (nl > src_room(*c)) nl = kstd::max_i32(1, src_room(*c));
        if (nl != c->len) { c->len = nl; changed = true; }
    }
    if (changed) touch();
    return changed;
}
inline bool RevelaApp::set_transition(int type, int32_t len) {
    revela::Clip* c = sel_clip();
    if (!c || !revela::is_video_track(c->track)) return false;
    push_undo();
    c->tr = static_cast<uint8_t>(kstd::clamp_i32(type, 0, revela::TR_COUNT - 1));
    if (len > 0) c->tr_len = kstd::clamp_i32(len, 2, 4 * fps());
    touch();
    return true;
}
inline bool RevelaApp::set_track(int track) {
    revela::Clip* c = sel_clip();
    if (!c || track < 0 || track >= revela::NTRACKS || c->track == track) return false;
    bool vis = lib_[c->src].is_visual();
    if (vis != revela::is_video_track(track)) return false;
    push_undo();
    int32_t s = c->start, l = c->len;
    int from = c->track;
    c->track = static_cast<uint8_t>(track);
    if (!range_free(track, c->start, c->end(), sel_)) c->start = track_end(track);
    if (from == revela::V1) ripple(revela::V1, s + l, -l);
    if (track == revela::V2 && c->tr == revela::TR_NONE) c->tr = revela::TR_DISSOLVE;
    touch();
    return true;
}
inline bool RevelaApp::duplicate_selected() {
    revela::Clip* c = sel_clip();
    int ni = alloc_clip();
    if (!c || ni < 0) return false;
    push_undo();
    revela::Clip d = *c;
    d.uid = ++clip_uid_;
    if (d.track == revela::V1) { ripple(revela::V1, c->end(), d.len); d.start = c->end(); }
    else { d.start = c->end(); if (!range_free(d.track, d.start, d.end())) d.start = track_end(d.track); }
    clip_[ni] = d;
    sel_ = ni;
    touch();
    return true;
}
inline bool RevelaApp::undo() {
    if (!ust_ || un_ <= 0) return false;
    if (rn_ < UNDO) save(ust_[UNDO + rn_++]);
    --un_;
    restore(ring(un_));
    if (playing_) restart_audio();
    return true;
}
inline bool RevelaApp::redo() {
    if (!ust_ || rn_ <= 0) return false;
    ring_push();
    save(ring(un_));
    ++un_;
    restore(ust_[UNDO + --rn_]);
    if (playing_) restart_audio();
    return true;
}

// ======================================================================= quadro
inline const revela::Lut* RevelaApp::lut_for(const revela::Clip& c) {
    uint32_t ver = c.gver * 4096u + film_ver_;
    for (auto& s : luts_) if (s.lut.data && s.uid == c.uid && s.ver == ver) { s.stamp = ++lut_clock_; return &s.lut; }
    LutSlot* slot = nullptr;
    for (auto& s : luts_) if (!slot || s.stamp < slot->stamp) slot = &s;
    slot->lut.build(c.grade, film_);
    if (!slot->lut.data) return nullptr;
    slot->uid = c.uid; slot->ver = ver; slot->stamp = ++lut_clock_;
    return &slot->lut;
}
inline const img::Image* RevelaApp::frame_of(const revela::Clip& c, int32_t local, bool proxy, img::Image& hold) {
    if (c.src < 0 || !lib_[c.src].valid()) return nullptr;
    media::Source& s = lib_[c.src];
    int32_t f = s.frame_at(src_seconds(c, local));
    if (proxy) return s.proxy(f);
    if (!s.decode(f, hold)) return nullptr;
    return &hold;
}
// Coloca a imagem (enquadramento "cobrir") no retangulo (ox, oy, bw, bh) de dst; fotos
// ganham um movimento lento de camera; a pelicula acrescenta trepidacao e respiracao.
inline void RevelaApp::place(const img::Image& im, uint32_t* dst, int32_t W, int32_t H, const revela::Clip& c, int32_t local, int32_t t, bool fx, int32_t ox, int32_t oy, int32_t bw, int32_t bh, int32_t stride) {
    float sx = static_cast<float>(im.w) / bw, sy = static_cast<float>(im.h) / bh;
    float s = sx < sy ? sx : sy;
    float cx = im.w * 0.5f, cy = im.h * 0.5f;
    if (lib_[c.src].kind == media::Kind::IMAGE) {
        float tt = c.len > 1 ? revela::clampf(static_cast<float>(local) / (c.len - 1), 0, 1) : 0;
        s /= 1.0f + 0.10f * tt;
        cx += im.w * 0.04f * (tt - 0.5f);
    }
    if (c.estab && lib_[c.src].kind != media::Kind::IMAGE) {
        if (const Estab* e = estab_de(c.src)) {
            int32_t f = lib_[c.src].frame_at(src_seconds(c, local));
            if (f >= 0 && f < e->n) { cx += e->cx[f]; cy += e->cy[f]; s /= e->zoom; }
        }
    }
    float wx = 0, wy = 0, br = 1.0f;
    if (fx && film_.amount > 0) {
        uint32_t hs = revela::hash3(static_cast<uint32_t>(t), 77u, 13u);
        wx = ((hs & 255) / 255.0f - 0.5f) * film_.weave * 1.6f * bw / 480.0f;
        wy = (((hs >> 8) & 255) / 255.0f - 0.5f) * film_.weave * 2.4f * bh / 270.0f;
        br = 1.0f + (((hs >> 16) & 255) / 255.0f - 0.5f) * film_.breath * 0.06f;
    }
    int32_t ibr = static_cast<int32_t>(br * 256.0f + 0.5f);
    for (int32_t y = 0; y < bh; ++y) {
        int32_t yy = oy + y;
        if (yy < 0 || yy >= H) continue;
        float fy = cy + ((y + 0.5f) - bh * 0.5f + wy) * s - 0.5f;
        int32_t y0 = static_cast<int32_t>(fy < 0 ? -1 : fy);
        int32_t ty = static_cast<int32_t>((fy - y0) * 256.0f);
        int32_t ya = kstd::clamp_i32(y0, 0, im.h - 1), yb = kstd::clamp_i32(y0 + 1, 0, im.h - 1);
        const uint32_t* ra = im.px + static_cast<size_t>(ya) * static_cast<size_t>(im.w);
        const uint32_t* rb = im.px + static_cast<size_t>(yb) * static_cast<size_t>(im.w);
        uint32_t* out = dst + static_cast<size_t>(yy) * static_cast<size_t>(stride);
        for (int32_t x = 0; x < bw; ++x) {
            int32_t xx = ox + x;
            if (xx < 0 || xx >= W) continue;
            float fxx = cx + ((x + 0.5f) - bw * 0.5f + wx) * s - 0.5f;
            int32_t x0 = static_cast<int32_t>(fxx < 0 ? -1 : fxx);
            int32_t tx = static_cast<int32_t>((fxx - x0) * 256.0f);
            int32_t xa = kstd::clamp_i32(x0, 0, im.w - 1), xb = kstd::clamp_i32(x0 + 1, 0, im.w - 1);
            uint32_t p00 = ra[xa], p01 = ra[xb], p10 = rb[xa], p11 = rb[xb];
            uint32_t o = 0xFF000000u;
            for (int sh = 16; sh >= 0; sh -= 8) {
                int32_t a = static_cast<int32_t>((p00 >> sh) & 255), b = static_cast<int32_t>((p01 >> sh) & 255);
                int32_t c2 = static_cast<int32_t>((p10 >> sh) & 255), d = static_cast<int32_t>((p11 >> sh) & 255);
                int32_t top = a * 256 + (b - a) * tx, bot = c2 * 256 + (d - c2) * tx;
                int32_t v = ((top * 256 + (bot - top) * ty) >> 16) * ibr >> 8;
                o |= static_cast<uint32_t>(kstd::clamp_i32(v, 0, 255)) << sh;
            }
            out[xx] = o;
        }
    }
}
// Uma camada de video (clipe ci no instante t do projeto) com sua nota de cor, em tela cheia.
inline void RevelaApp::layer(int ci, int32_t t, int32_t W, int32_t H, uint32_t* dst, bool proxy, bool graded) {
    const revela::Clip& c = clip_[ci];
    img::Image hold;
    int32_t local = t - c.start;
    const img::Image* im = frame_of(c, local, proxy, hold);
    if (!im || !im->px) { for (int32_t i = 0; i < W * H; ++i) dst[i] = 0xFF101014u; hold.release(); return; }
    place(*im, dst, W, H, c, local, t, graded, 0, 0, W, H, W);
    hold.release();
    if (!graded) return;
    if (const revela::Lut* l = lut_for(c)) for (int32_t i = 0; i < W * H; ++i) dst[i] = l->apply(dst[i]);
}

// Quadro completo: V1 (com transicao), V2 por cima, depois a pelicula.
inline bool RevelaApp::render_frame(int32_t t, int32_t W, int32_t H, uint32_t* out, bool proxy, bool graded) {
    if (!out || W <= 0 || H <= 0) return false;
    size_t n = static_cast<size_t>(W) * static_cast<size_t>(H);
    for (size_t i = 0; i < n; ++i) out[i] = 0xFF000000u;
    // ---- V1: procura uma transicao ativa centrada num corte
    int in_c = -1, out_c = -1;
    int32_t p256 = 0;
    for (int i = 0; i < MAXCLIPS; ++i) {
        const revela::Clip& b = clip_[i];
        if (!b.used || b.track != revela::V1 || b.tr == revela::TR_NONE) continue;
        int32_t L = kstd::clamp_i32(b.tr_len, 2, b.len);
        int32_t a0 = b.start - L / 2;
        if (t < a0 || t >= a0 + L) continue;
        in_c = i;
        out_c = prev_adjacent(i);
        if (out_c >= 0) L = kstd::min_i32(L, clip_[out_c].len);
        p256 = static_cast<int32_t>((static_cast<int64_t>(t - a0) * 256 + 128) / L);
        p256 = kstd::clamp_i32(p256, 0, 256);
        break;
    }
    bool ok = true;
    if (in_c >= 0) {
        uint8_t ty = clip_[in_c].tr;
        uint32_t* A = out;
        uint32_t* B = static_cast<uint32_t*>(kmalloc(n * 4));
        if (!B) return false;
        if (out_c >= 0 && !(ty == revela::TR_BLACK && p256 >= 128)) layer(out_c, t, W, H, A, proxy, graded);
        if (!(ty == revela::TR_BLACK && p256 < 128)) layer(in_c, t, W, H, B, proxy, graded);
        else for (size_t i = 0; i < n; ++i) B[i] = 0xFF000000u;
        if (ty == revela::TR_DISSOLVE) for (size_t i = 0; i < n; ++i) A[i] = revela::mix_px(A[i], B[i], p256);
        else if (ty == revela::TR_BLACK) {
            int32_t k = p256 < 128 ? 256 - p256 * 2 : (p256 - 128) * 2;
            const uint32_t* S = p256 < 128 ? A : B;
            for (size_t i = 0; i < n; ++i) A[i] = revela::mix_px(0xFF000000u, S[i], k);
        } else if (ty == revela::TR_WIPE) {
            int32_t band = kstd::max_i32(2, W / 24);
            int32_t edge = static_cast<int32_t>(static_cast<int64_t>(W + band) * p256 / 256) - band;
            for (int32_t y = 0; y < H; ++y)
                for (int32_t x = 0; x < W; ++x) {
                    int32_t k = kstd::clamp_i32((edge + band - x) * 256 / band, 0, 256);
                    size_t i = static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x);
                    A[i] = revela::mix_px(A[i], B[i], k);
                }
        } else {                                           // deslizar: B empurra A para a esquerda
            int32_t o = static_cast<int32_t>(static_cast<int64_t>(W) * p256 / 256);
            for (int32_t y = 0; y < H; ++y) {
                uint32_t* row = A + static_cast<size_t>(y) * static_cast<size_t>(W);
                const uint32_t* rb = B + static_cast<size_t>(y) * static_cast<size_t>(W);
                for (int32_t x = 0; x < W - o; ++x) row[x] = row[x + o];
                for (int32_t x = W - o; x < W; ++x) row[x] = rb[x - (W - o)];
            }
        }
        kfree(B);
    } else {
        int ci = clip_at(revela::V1, t);
        if (ci >= 0) layer(ci, t, W, H, out, proxy, graded);
    }
    // ---- V2: imagem sobre imagem
    int vi = clip_at(revela::V2, t);
    if (vi >= 0 && !track_mute_[revela::V2]) {
        const revela::Clip& c = clip_[vi];
        int32_t local = t - c.start;
        int32_t bw = kstd::max_i32(8, static_cast<int32_t>(W * c.scale)), bh = kstd::max_i32(8, static_cast<int32_t>(H * c.scale));
        int32_t ox = static_cast<int32_t>((W - bw) * 0.5f * (1.0f + c.px)), oy = static_cast<int32_t>((H - bh) * 0.5f * (1.0f + c.py));
        float a = c.opacity;
        if (c.tr != revela::TR_NONE && c.tr_len > 0) {
            float ramp_in = revela::clampf((local + 0.5f) / c.tr_len, 0, 1), ramp_out = revela::clampf((c.len - local - 0.5f) / c.tr_len, 0, 1);
            a *= ramp_in < ramp_out ? ramp_in : ramp_out;
        }
        img::Image hold;
        const img::Image* im = frame_of(c, local, proxy, hold);
        uint32_t* L = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(bw) * static_cast<size_t>(bh) * 4));
        if (im && im->px && L && a > 0.003f) {
            place(*im, L, bw, bh, c, local, t, false, 0, 0, bw, bh, bw);
            const revela::Lut* lut = graded ? lut_for(c) : nullptr;
            int32_t k = static_cast<int32_t>(a * 256.0f + 0.5f);
            for (int32_t y = 0; y < bh; ++y) {
                int32_t yy = oy + y;
                if (yy < 0 || yy >= H) continue;
                for (int32_t x = 0; x < bw; ++x) {
                    int32_t xx = ox + x;
                    if (xx < 0 || xx >= W) continue;
                    uint32_t p = L[static_cast<size_t>(y) * static_cast<size_t>(bw) + static_cast<size_t>(x)];
                    if (lut) p = lut->apply(p);
                    if (x == 0 || y == 0 || x == bw - 1 || y == bh - 1) p = 0xFF000000u | (p & 0x00FFFFFFu);   // contorno fino
                    uint32_t& o = out[static_cast<size_t>(yy) * static_cast<size_t>(W) + static_cast<size_t>(xx)];
                    o = revela::mix_px(o, p, k);
                }
            }
        }
        if (L) kfree(L);
        hold.release();
        if (!im) ok = false;
    }
    return ok;
}

// Halacao/bloom, grao e vinheta sobre o quadro composto (uma vez, depois das camadas).
inline void RevelaApp::film_fx(uint32_t* dst, int32_t W, int32_t H, int32_t frame, float* tmp) {
    if (film_.amount <= 0.001f) return;
    const revela::Stock& st = revela::stock(film_.stock);
    int32_t qw = (W + 3) / 4, qh = (H + 3) / 4;
    if (tmp && (film_.halation > 0 || film_.bloom > 0)) {
        float* m = tmp;
        float* t2 = tmp + qw * qh;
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
            for (int32_t y = 0; y < qh; ++y) {
                float run = 0;
                for (int32_t x = -rad; x <= rad; ++x) run += m[y * qw + kstd::clamp_i32(x, 0, qw - 1)];
                for (int32_t x = 0; x < qw; ++x) {
                    t2[y * qw + x] = run / (2 * rad + 1);
                    run += m[y * qw + kstd::clamp_i32(x + rad + 1, 0, qw - 1)] - m[y * qw + kstd::clamp_i32(x - rad, 0, qw - 1)];
                }
            }
            for (int32_t x = 0; x < qw; ++x) {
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
                    cv = 1.0f - (1.0f - cv) * (1.0f - revela::clampf(add[c], 0, 1));
                    o |= static_cast<uint32_t>(cv * 255.0f + 0.5f) << (16 - c * 8);
                }
                dst[y * W + x] = o;
            }
        }
    }
    float gamt = film_.grain * st.grain * 0.16f;
    float gs = revela::clampf(film_.grain_size, 1.0f, 4.0f) * W / 960.0f;
    if (gs < 1.0f) gs = 1.0f;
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
                    return (((h & 0xFFFF) + ((h >> 16) & 0xFFFF)) / 65535.0f) - 1.0f;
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
                float k = revela::clampf(1.0f - vig * d2 * d2 * 5.0f, 0.0f, 1.0f);
                r *= k; g *= k; b *= k;
            }
            dst[y * W + x] = 0xFF000000u | (static_cast<uint32_t>(revela::clampf(r, 0, 1) * 255.0f + 0.5f) << 16) |
                             (static_cast<uint32_t>(revela::clampf(g, 0, 1) * 255.0f + 0.5f) << 8) | static_cast<uint32_t>(revela::clampf(b, 0, 1) * 255.0f + 0.5f);
        }
    }
}

// ======================================================================= audio
// Mistura [from, from+n) amostras (48 kHz estereo) de todas as faixas: clipes de audio,
// audio embutido dos videos, volume, entradas/saidas suaves, transicoes cruzadas na V1.
inline bool RevelaApp::mix_audio(int64_t from, uint32_t n, int16_t* out) {
    int32_t* acc = static_cast<int32_t*>(kmalloc(static_cast<size_t>(n) * 8));
    if (!acc) return false;
    memset(acc, 0, static_cast<size_t>(n) * 8);
    const double spf = static_cast<double>(media::RATE) / fps();       // amostras por quadro
    for (int ci = 0; ci < MAXCLIPS; ++ci) {
        const revela::Clip& c = clip_[ci];
        if (!c.used || c.muted || c.volume <= 0.0f || track_mute_[c.track] || c.src < 0) continue;
        media::Source& s = lib_[c.src];
        if (!s.has_audio || !s.load_audio() || !s.pcm.d) continue;
        // extensoes de transicao (so audio embutido da V1)
        int32_t ext_before = 0, ext_after = 0, nxt = -1;
        if (c.track == revela::V1) {
            if (c.tr == revela::TR_DISSOLVE || c.tr == revela::TR_WIPE || c.tr == revela::TR_SLIDE) ext_before = kstd::clamp_i32(c.tr_len, 2, c.len) / 2;
            nxt = next_adjacent(ci);
            if (nxt >= 0 && clip_[nxt].tr != revela::TR_NONE && clip_[nxt].tr != revela::TR_BLACK) { int32_t L = kstd::clamp_i32(clip_[nxt].tr_len, 2, clip_[nxt].len); ext_after = L - L / 2; }
        }
        int64_t cs = static_cast<int64_t>(c.start * spf), ce = static_cast<int64_t>(c.end() * spf);
        int64_t a = cs - static_cast<int64_t>(ext_before * spf), b = ce + static_cast<int64_t>(ext_after * spf);
        if (b <= from || a >= from + n) continue;
        int64_t i0 = a > from ? a : from, i1 = b < from + static_cast<int64_t>(n) ? b : from + static_cast<int64_t>(n);
        double sp = c.speed / 100.0;
        double src0 = c.in * spf;                              // amostra da fonte no inicio do clipe
        double fin = c.fade_in * spf, fout = c.fade_out * spf;
        double tr_in_a = static_cast<double>(cs) - ext_before * spf, tr_in_len = ext_before * 2 * spf;
        double tr_out_a = static_cast<double>(ce) - (ext_after ? (kstd::clamp_i32(clip_[nxt].tr_len, 2, clip_[nxt].len) / 2) * spf : 0), tr_out_len = ext_after ? kstd::clamp_i32(clip_[nxt].tr_len, 2, clip_[nxt].len) * spf : 0;
        float vol = c.volume;
        for (int64_t i = i0; i < i1; ++i) {
            double local = static_cast<double>(i - cs);
            double sx = src0 + local * sp;
            if (sx < 0) continue;
            int64_t k = static_cast<int64_t>(sx);
            if (k + 1 >= static_cast<int64_t>(s.pcm.frames)) continue;
            double fr = sx - static_cast<double>(k);
            const int16_t* p = s.pcm.d + k * 2;
            float g = vol;
            if (fin > 0 && local < fin) g *= static_cast<float>(local / fin);
            if (fout > 0 && static_cast<double>(ce - i) < fout) g *= static_cast<float>((ce - i) / fout);
            if (tr_in_len > 0 && i < static_cast<int64_t>(tr_in_a + tr_in_len)) g *= static_cast<float>(revela::clampf(static_cast<float>((i - tr_in_a) / tr_in_len), 0, 1));
            if (tr_out_len > 0 && i >= static_cast<int64_t>(tr_out_a)) g *= static_cast<float>(revela::clampf(static_cast<float>(1.0 - (i - tr_out_a) / tr_out_len), 0, 1));
            if (g <= 0) continue;
            float l = static_cast<float>(p[0] + (p[2] - p[0]) * fr), r = static_cast<float>(p[1] + (p[3] - p[1]) * fr);
            size_t o = static_cast<size_t>(i - from) * 2;
            acc[o] += static_cast<int32_t>(l * g);
            acc[o + 1] += static_cast<int32_t>(r * g);
        }
    }
    for (uint32_t i = 0; i < n * 2; ++i) out[i] = static_cast<int16_t>(kstd::clamp_i32(acc[i], -32768, 32767));
    kfree(acc);
    return true;
}

// ======================================================================= reproducao
inline void RevelaApp::play() {
    if (playing_) return;
    if (head_ >= total_frames() - 1) head_ = 0;
    playing_ = true;
    play_t0_ = 0;
    play_from_ = head_;
    restart_audio();
    redraw();
}
// Previa do audio: mistura do cursor ate o fim (no maximo 2 min) e toca no player do sistema.
inline void RevelaApp::restart_audio() {
    if (!pl_ || !env_.fs) return;
    if (audio_on_) { pl_->stop(); audio_on_ = false; }
    play_from_ = head_;
    play_t0_ = 0;
    int32_t frames = total_frames() - head_;
    if (frames <= 0) return;
    int64_t from = static_cast<int64_t>(head_) * media::RATE / fps();
    uint32_t n = static_cast<uint32_t>(kstd::min_u64(static_cast<uint64_t>(frames) * media::RATE / static_cast<uint64_t>(fps()), 120ull * media::RATE));
    bool any = false;
    for (const auto& c : clip_) if (c.used && c.src >= 0 && lib_[c.src].has_audio && !c.muted && !track_mute_[c.track]) any = true;
    if (!any || n == 0) return;
    kbuf w;
    if (!w.reserve(44 + static_cast<size_t>(n) * 4)) return;
    uint8_t h[44];
    auto put32 = [&](int at, uint32_t v) { h[at] = static_cast<uint8_t>(v); h[at + 1] = static_cast<uint8_t>(v >> 8); h[at + 2] = static_cast<uint8_t>(v >> 16); h[at + 3] = static_cast<uint8_t>(v >> 24); };
    memcpy(h, "RIFF", 4); put32(4, 36 + n * 4); memcpy(h + 8, "WAVEfmt ", 8); put32(16, 16);
    h[20] = 1; h[21] = 0; h[22] = 2; h[23] = 0; put32(24, media::RATE); put32(28, media::RATE * 4); h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); put32(40, n * 4);
    w.append(h, 44);
    w.size = 44 + static_cast<size_t>(n) * 4;
    if (!mix_audio(from, n, reinterpret_cast<int16_t*>(w.data + 44))) { w.release(); return; }
    int dir = env_.fs->mkdirs(OmniFS::ROOT, "/usuarios/admin/Videos");
    int f = dir >= 0 ? env_.fs->find_child(dir, ".revela_previa.wav") : -1;
    if (dir >= 0 && f < 0) f = env_.fs->create(dir, ".revela_previa.wav", false, "");
    bool ok = f >= 0 && env_.fs->write_bin(f, w.data, w.size, false) == FsError::OK;
    w.release();
    if (!ok) return;
    pl_->set_volume(env_.settings ? env_.settings->volume : 80);
    audio_on_ = pl_->play_node(f);
}
inline void RevelaApp::tick(uint64_t now_ms) {
    now_ = now_ms;
    if (job_) { step_export(job_->W >= 1280 ? 1 : 3); return; }   // poucos quadros por tique: a interface segue respondendo
    if (!playing_) return;
    if (!play_t0_) { play_t0_ = now_ms; return; }
    int32_t sp = shuttle_ == 0 ? 1 : shuttle_;
    int64_t delta = static_cast<int64_t>((now_ms - play_t0_) * static_cast<uint64_t>(fps()) / 1000) * sp;
    int32_t f = play_from_ + static_cast<int32_t>(delta);
    int32_t total = total_frames();
    if (in_mark_ >= 0 && out_mark_ > in_mark_ && out_mark_ < total) {
        if (sp > 0 && f > out_mark_) {
            head_ = in_mark_; play_from_ = head_; play_t0_ = now_ms; dirty_frame_ = true;
            if (sp == 1) { restart_audio(); play_t0_ = now_ms; }
            return;
        }
        if (sp < 0 && f < in_mark_) {
            head_ = out_mark_; play_from_ = head_; play_t0_ = now_ms; dirty_frame_ = true;
            return;
        }
    }
    if (sp > 0 && f >= total) { head_ = kstd::max_i32(0, total - 1); stop_play(); shuttle_ = 1; dirty_frame_ = true; return; }
    if (sp < 0 && f <= 0) { head_ = 0; stop_play(); shuttle_ = 1; dirty_frame_ = true; return; }
    if (f != head_) { head_ = f; dirty_frame_ = true; }
}

// ======================================================================= exportacao
inline int RevelaApp::write_out(const char* dirp, const char* base, const char* ext, const void* d, size_t n, char* path_out) {
    OmniFS& fs = *env_.fs;
    int dir = fs.mkdirs(OmniFS::ROOT, dirp);
    if (dir < 0) return -1;
    char name[64];
    for (uint32_t i = 1; i < 1000; ++i) {
        kstd::strcpy_safe(name, base, sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ext, sizeof(name));
        if (fs.find_child(dir, name) < 0) break;
    }
    int f = fs.create_bin(dir, name, false, d, n);
    if (f < 0) return -1;
    if (path_out) { kstd::strcpy_safe(path_out, dirp, sizeof(out_path_)); kstd::strcat_safe(path_out, "/", sizeof(out_path_)); kstd::strcat_safe(path_out, name, sizeof(out_path_)); }
    persist_to_boot_volume(fs, env_.info, f);
    return f;
}
inline bool RevelaApp::start_export() {
    if (job_ || !env_.fs) return false;
    int32_t total = total_frames();
    if (total <= 0) { notify("A linha do tempo está vazia", Tone::WARN); return false; }
    if (playing_) stop_play();
    void* mem = kmalloc(sizeof(Job));
    if (!mem) { notify("Memória insuficiente para exportar", Tone::ERR); return false; }
    Job* j = new (mem) Job();
    j->fmt = fmt_;
    j->W = revela::RES[res_i_].w; j->H = revela::RES[res_i_].h;
    if (fmt_ == F_GVQ) { j->W = kstd::min_i32(j->W, 854); j->H = kstd::min_i32(j->H, 480); }   // sem perdas: limite de memoria
    j->fps = fps(); j->total = total;
    j->audio_total = static_cast<int64_t>(total) * media::RATE / fps();
    bool audio_only = fmt_ == F_WAV || fmt_ == F_FLAC;
    // estimativa de memoria: quadro + codificador + saida
    uint64_t px = static_cast<uint64_t>(j->W) * static_cast<uint64_t>(j->H);
    uint64_t need = audio_only ? static_cast<uint64_t>(j->audio_total) * 4 + (8u << 20)
                  : px * 4 * 2 + px * 6 + (fmt_ == F_GVQ ? px * 2 * static_cast<uint64_t>(total) : px * static_cast<uint64_t>(total) / 6) + static_cast<uint64_t>(j->audio_total) * 3 + (16u << 20);
    uint64_t free = kheap().capacity() - kheap().used();
    if (need > free) { j->~Job(); kfree(mem); notify("Memória insuficiente para essa exportação: reduza a resolução ou a duração", Tone::ERR); return false; }
    j->pcm = static_cast<int16_t*>(kmalloc(flac::Encoder::BLOCK * 4));
    if (!audio_only) {
        j->frame = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(px) * 4));
        j->tmp = static_cast<float*>(kmalloc(static_cast<size_t>((j->W + 3) / 4) * static_cast<size_t>((j->H + 3) / 4) * 2 * 4));
    }
    bool ok = j->pcm && (audio_only || (j->frame && j->tmp));
    if (ok && fmt_ == F_MP4) {
        void* em = kmalloc(sizeof(h264::Encoder));
        void* fm = kmalloc(sizeof(flac::Encoder));
        if (em) j->enc = new (em) h264::Encoder();
        if (fm) j->fenc = new (fm) flac::Encoder();
        h264::Encoder::Config cfg;
        cfg.width = j->W; cfg.height = j->H; cfg.fps_num = j->fps; cfg.fps_den = 1; cfg.qp = revela::QP[q_i_]; cfg.gop = j->fps * 2;
        ok = j->enc && j->fenc && j->enc->begin(cfg) && j->fenc->begin(media::RATE, 2);
        if (ok) {
            kbuf av;
            j->enc->avcc(av);
            j->vt = j->wr.add_video(static_cast<uint16_t>(j->W), static_cast<uint16_t>(j->H), 90000, reinterpret_cast<const uint8_t*>(av.data), av.size);
            av.release();
            kbuf si;
            j->fenc->streaminfo(si, true);
            j->at = j->wr.add_flac(media::RATE, 2, reinterpret_cast<const uint8_t*>(si.data), si.size);
            si.release();
        }
    } else if (ok && fmt_ == F_GVQ) {
        char hdr[12] = {'G', 'V', 'Q', '1', static_cast<char>(j->W & 255), static_cast<char>(j->W >> 8), static_cast<char>(j->H & 255), static_cast<char>(j->H >> 8),
                        static_cast<char>(j->fps), 0, static_cast<char>(total & 255), static_cast<char>((total >> 8) & 255)};
        ok = total < 65536 && j->body.append(hdr, 12);
        char zero[4] = {0, 0, 0, 0};
        for (int32_t i = 0; i <= total && ok; ++i) ok = j->body.append(zero, 4);
    } else if (ok && fmt_ == F_FLAC) {
        void* fm = kmalloc(sizeof(flac::Encoder));
        if (fm) j->fenc = new (fm) flac::Encoder();
        ok = j->fenc && j->fenc->begin(media::RATE, 2);
    } else if (ok && fmt_ == F_WAV) {
        ok = j->body.reserve(44 + static_cast<size_t>(j->audio_total) * 4);
        if (ok) { char z[44] = {}; j->body.append(z, 44); }
    }
    if (!ok) { j->release(); j->~Job(); kfree(mem); notify("Não foi possível iniciar a exportação", Tone::ERR); return false; }
    j->t0 = now_;
    job_ = j;
    redraw();
    return true;
}
inline void RevelaApp::step_export(int frames) {
    Job* j = job_;
    if (!j) return;
    bool audio_only = j->fmt == F_WAV || j->fmt == F_FLAC;
    // audio ate o tempo 'until' (amostras), em blocos FLAC de 4096
    auto audio_upto = [&](int64_t until, bool last) -> bool {
        if (j->fmt == F_GVQ) return true;
        while (j->audio_done < until) {
            int64_t left = j->audio_total - j->audio_done;
            if (left <= 0) break;
            uint32_t blk = static_cast<uint32_t>(left < flac::Encoder::BLOCK ? left : flac::Encoder::BLOCK);
            if (blk < flac::Encoder::BLOCK && !last && j->audio_done + blk < until) break;
            if (!last && j->audio_done + blk > until && blk == static_cast<uint32_t>(flac::Encoder::BLOCK)) break;
            if (!mix_audio(j->audio_done, blk, j->pcm)) return false;
            if (j->fmt == F_WAV) { if (!j->body.append(j->pcm, static_cast<size_t>(blk) * 4)) return false; }
            else {
                j->fl.clear();
                if (!j->fenc->frame(j->pcm, static_cast<int>(blk), j->fl)) return false;
                if (j->fmt == F_FLAC) { if (!j->body.append(j->fl.data, j->fl.size)) return false; }
                else if (!j->wr.add_sample(j->at, j->fl.data, j->fl.size, blk, true)) return false;
            }
            j->audio_done += blk;
        }
        return true;
    };
    if (audio_only) {
        int64_t until = kstd::min_u64(static_cast<uint64_t>(j->audio_total), static_cast<uint64_t>(j->audio_done) + static_cast<uint64_t>(frames) * 48000u);
        if (!audio_upto(until, true)) { finish_export(false, "memória insuficiente"); return; }
        j->done = static_cast<int32_t>(j->audio_done * j->fps / media::RATE);
        if (j->audio_done >= j->audio_total) { j->done = j->total; finish_export(true, nullptr); }
        return;
    }
    for (int k = 0; k < frames && j->done < j->total; ++k) {
        int32_t t = j->done;
        if (!render_frame(t, j->W, j->H, j->frame, false, true)) { /* fonte ausente: quadro preto, segue */ }
        film_fx(j->frame, j->W, j->H, t, j->tmp);
        if (j->fmt == F_MP4) {
            bool key;
            if (!j->enc->encode_rgb(j->frame, j->W, j->sample, key)) { finish_export(false, j->enc->error); return; }
            if (!j->wr.add_sample(j->vt, j->sample.data, j->sample.size, static_cast<uint32_t>(90000 / j->fps), key)) { finish_export(false, "memória insuficiente"); return; }
            int64_t until = static_cast<int64_t>(t + 1) * media::RATE / j->fps;
            if (!audio_upto(until, false)) { finish_export(false, "memória insuficiente no áudio"); return; }
        } else {
            size_t at = 12 + static_cast<size_t>(t) * 4;
            uint32_t off = static_cast<uint32_t>(j->body.size);
            for (int b = 0; b < 4; ++b) j->body.data[at + static_cast<size_t>(b)] = static_cast<char>(off >> (8 * b));
            if (!revela::qoi_encode(j->frame, j->W, j->H, j->body)) { finish_export(false, "memória insuficiente"); return; }
        }
        ++j->done;
    }
    if (j->done >= j->total) {
        if (j->fmt == F_MP4 && !audio_upto(j->audio_total, true)) { finish_export(false, "memória insuficiente no áudio"); return; }
        finish_export(true, nullptr);
    }
    redraw();
}
inline void RevelaApp::cancel_export() { if (job_) finish_export(false, "cancelada"); }
inline void RevelaApp::finish_export(bool ok, const char* why) {
    Job* j = job_;
    if (!j) return;
    job_ = nullptr;
    kbuf file;
    const char* ext = ".mp4";
    const kbuf* outb = &file;
    if (ok) {
        if (j->fmt == F_MP4) {
            // STREAMINFO final (totais) dentro do dfLa
            j->wr.tracks[j->at].cfg.clear();
            j->fenc->streaminfo(j->wr.tracks[j->at].cfg, true);
            ok = j->wr.finish(file);
            j->wr.release();
        } else if (j->fmt == F_GVQ) {
            size_t at = 12 + static_cast<size_t>(j->total) * 4;
            uint32_t off = static_cast<uint32_t>(j->body.size);
            for (int b = 0; b < 4; ++b) j->body.data[at + static_cast<size_t>(b)] = static_cast<char>(off >> (8 * b));
            outb = &j->body; ext = ".gvq";
        } else if (j->fmt == F_WAV) {
            uint8_t* h = reinterpret_cast<uint8_t*>(j->body.data);
            uint32_t data = static_cast<uint32_t>(j->body.size - 44);
            auto put32 = [&](int at, uint32_t v) { h[at] = static_cast<uint8_t>(v); h[at + 1] = static_cast<uint8_t>(v >> 8); h[at + 2] = static_cast<uint8_t>(v >> 16); h[at + 3] = static_cast<uint8_t>(v >> 24); };
            memcpy(h, "RIFF", 4); put32(4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8); put32(16, 16);
            h[20] = 1; h[21] = 0; h[22] = 2; h[23] = 0; put32(24, media::RATE); put32(28, media::RATE * 4); h[32] = 4; h[33] = 0; h[34] = 16; h[35] = 0;
            memcpy(h + 36, "data", 4); put32(40, data);
            outb = &j->body; ext = ".wav";
        } else {
            j->fenc->file_header(file);
            ok = file.append(j->body.data, j->body.size);
            ext = ".flac";
        }
    }
    if (ok) ok = write_out("/usuarios/admin/Videos", j->fmt == F_WAV || j->fmt == F_FLAC ? "trilha_" : "filme_", ext, outb->data, outb->size, out_path_) >= 0;
    file.release();
    j->release();
    j->~Job();
    kfree(j);
    if (ok) {
        char m[160] = "Exportado: ";
        kstd::strcat_safe(m, out_path_, sizeof(m));
        notify(m, Tone::OK);
    } else {
        char m[120] = "Exportação falhou: ";
        kstd::strcat_safe(m, why ? why : "erro ao gravar", sizeof(m));
        notify(m, why && kstd::streq(why, "cancelada") ? Tone::WARN : Tone::ERR);
    }
    redraw();
}

inline bool RevelaApp::export_lut(char* path, size_t pn) {
    if (!env_.fs) return false;
    int ci = grade_target();
    revela::Grade g = ci >= 0 ? clip_[ci].grade : revela::Grade{};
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
                    int32_t v = static_cast<int32_t>(revela::clampf(o[c], 0, 1) * 1000000.0f + 0.5f);
                    char t[16];
                    t[0] = static_cast<char>('0' + v / 1000000);
                    t[1] = '.';
                    int32_t f = v % 1000000;
                    for (int k = 7; k >= 2; --k) { t[k] = static_cast<char>('0' + f % 10); f /= 10; }
                    t[8] = c < 2 ? ' ' : '\n';
                    out.append(t, 9);
                }
            }
    bool ok = write_out("/usuarios/admin/Videos", "revela_", ".cube", out.data, out.size, out_path_) >= 0;
    out.release();
    if (path && pn) kstd::strcpy_safe(path, out_path_, pn);
    notify(ok ? "LUT .cube exportada em /usuarios/admin/Videos" : "Falha ao exportar a LUT", ok ? Tone::OK : Tone::ERR);
    return ok;
}
inline bool RevelaApp::export_frame() {
    if (!env_.fs) return false;
    int32_t W = revela::RES[res_i_].w, H = revela::RES[res_i_].h;
    auto* buf = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
    auto* t = static_cast<float*>(kmalloc(static_cast<size_t>((W + 3) / 4) * ((H + 3) / 4) * 2 * 4));
    if (!buf || !t) { if (buf) kfree(buf); if (t) kfree(t); return false; }
    render_frame(head_, W, H, buf, false, true);
    film_fx(buf, W, H, head_, t);
    kfree(t);
    kbuf out;
    bool ok = img::encode_png(buf, W, H, out) && write_out("/usuarios/admin/Imagens", "quadro_", ".png", out.data, out.size, out_path_) >= 0;
    out.release();
    kfree(buf);
    notify(ok ? "Quadro salvo em /usuarios/admin/Imagens (PNG)" : "Falha ao salvar o quadro", ok ? Tone::OK : Tone::ERR);
    return ok;
}

// ======================================================================= projeto (.revela, texto)
inline bool RevelaApp::save_project(char* path, size_t pn) {
    if (!env_.fs) return false;
    kbuf b;
    auto num = [&](int64_t v) { b.append_i64(v); b.push(' '); };
    auto fx = [&](float v) { num(static_cast<int64_t>(v * 1000.0f + (v < 0 ? -0.5f : 0.5f))); };
    b.append("revela 1\n");
    b.append("fps "); num(fps_i_); b.append("\nsaida "); num(fmt_); num(res_i_); num(q_i_); b.push('\n');
    b.append("pelicula "); num(film_.stock); fx(film_.amount); num(film_.print); fx(film_.halation); fx(film_.bloom); fx(film_.grain); fx(film_.grain_size); fx(film_.vignette); fx(film_.weave); fx(film_.breath); b.push('\n');
    for (int i = 0; i < MAXSRC; ++i) {
        if (!lib_[i].valid() || !source_in_use(i)) continue;
        char p[256];
        env_.fs->build_path(lib_[i].node, p, sizeof(p));
        b.append("fonte "); num(i); b.append(p); b.push('\n');
    }
    for (const auto& c : clip_) {
        if (!c.used) continue;
        b.append("clipe "); num(c.track); num(c.src); num(c.start); num(c.len); num(c.in); num(c.speed); num(c.tr); num(c.tr_len); num(c.fade_in); num(c.fade_out); num(c.muted);
        fx(c.volume); fx(c.opacity); fx(c.scale); fx(c.px); fx(c.py);
        const revela::Grade& g = c.grade;
        for (int k = 0; k < 3; ++k) { fx(g.lift[k]); fx(g.gamma[k]); fx(g.gain[k]); }
        fx(g.lift_m); fx(g.gamma_m); fx(g.gain_m); fx(g.exposure); fx(g.temp); fx(g.tint); fx(g.contrast); fx(g.pivot); fx(g.sat); num(c.estab);
        b.push('\n');
    }
    bool ok = write_out("/usuarios/admin/Videos", "projeto_", ".revela", b.data, b.size, out_path_) >= 0;
    b.release();
    if (path && pn) kstd::strcpy_safe(path, out_path_, pn);
    notify(ok ? "Projeto salvo em /usuarios/admin/Videos" : "Falha ao salvar o projeto", ok ? Tone::OK : Tone::ERR);
    return ok;
}
inline bool RevelaApp::load_project(int node) {
    if (!env_.fs || !env_.fs->is_valid(node)) return false;
    const OmniNode& n = env_.fs->node(node);
    const char* p = n.content;
    const char* end = p + n.size_bytes;
    if (!kstd::starts_with(p, "revela 1")) return false;
    if (playing_) stop_play();
    for (auto& c : clip_) c = revela::Clip{};
    int remap[MAXSRC];
    for (int& r : remap) r = -1;
    auto skip_ws = [&]() { while (p < end && *p == ' ') ++p; };
    auto rd = [&]() -> int64_t {
        skip_ws();
        bool neg = p < end && *p == '-';
        if (neg) ++p;
        int64_t v = 0;
        while (p < end && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); ++p; }
        return neg ? -v : v;
    };
    auto rf = [&]() { return static_cast<float>(rd()) / 1000.0f; };
    auto word = [&](const char* w) { size_t l = kstd::strlen(w); if (static_cast<size_t>(end - p) >= l && memcmp(p, w, l) == 0) { p += l; return true; } return false; };
    int loaded = 0;
    while (p < end) {
        if (word("fps ")) fps_i_ = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, 2));
        else if (word("saida ")) { fmt_ = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, 3)); res_i_ = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, 3)); q_i_ = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, 2)); }
        else if (word("pelicula ")) {
            film_.stock = kstd::clamp_i32(static_cast<int32_t>(rd()), 0, revela::STOCKS - 1); film_.amount = rf(); film_.print = rd() != 0; film_.halation = rf(); film_.bloom = rf();
            film_.grain = rf(); film_.grain_size = rf(); film_.vignette = rf(); film_.weave = rf(); film_.breath = rf(); ++film_ver_;
        } else if (word("fonte ")) {
            int id = static_cast<int>(rd());
            skip_ws();
            char path[256];
            size_t k = 0;
            while (p < end && *p != '\n' && k + 1 < sizeof(path)) path[k++] = *p++;
            path[k] = 0;
            int nd = env_.fs->resolve(path, OmniFS::ROOT);
            if (id >= 0 && id < MAXSRC && nd >= 0) remap[id] = open_source(nd);
        } else if (word("clipe ")) {
            int ci = alloc_clip();
            revela::Clip c;
            c.used = true;
            c.track = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, 3));
            int src = static_cast<int>(rd());
            c.start = static_cast<int32_t>(rd()); c.len = static_cast<int32_t>(rd()); c.in = static_cast<int32_t>(rd());
            c.speed = static_cast<int16_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 25, 400));
            c.tr = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(rd()), 0, revela::TR_COUNT - 1));
            c.tr_len = static_cast<int32_t>(rd()); c.fade_in = static_cast<int32_t>(rd()); c.fade_out = static_cast<int32_t>(rd()); c.muted = rd() != 0;
            c.volume = rf(); c.opacity = rf(); c.scale = rf(); c.px = rf(); c.py = rf();
            for (int k = 0; k < 3; ++k) { c.grade.lift[k] = rf(); c.grade.gamma[k] = rf(); c.grade.gain[k] = rf(); }
            c.grade.lift_m = rf(); c.grade.gamma_m = rf(); c.grade.gain_m = rf(); c.grade.exposure = rf(); c.grade.temp = rf(); c.grade.tint = rf();
            c.grade.contrast = rf(); c.grade.pivot = rf(); c.grade.sat = rf();
            c.estab = rd() != 0;
            c.uid = ++clip_uid_;
            if (ci >= 0 && src >= 0 && src < MAXSRC && remap[src] >= 0 && c.len > 0 && c.start >= 0) { c.src = static_cast<int8_t>(remap[src]); clip_[ci] = c; ++loaded; }
        }
        while (p < end && *p != '\n') ++p;
        if (p < end) ++p;
    }
    sel_ = nth_on(revela::V1, 0);
    head_ = 0;
    un_ = u0_ = rn_ = 0;
    fit_ = true;
    dirty_frame_ = true;
    redraw();
    for (int i = 0; i < MAXCLIPS; ++i) if (clip_[i].used && clip_[i].estab && clip_[i].src >= 0 && !estab_de(clip_[i].src)) analisar_estab(clip_[i].src);
    return loaded > 0;
}
inline bool RevelaApp::open_node(int node) {
    if (!env_.fs || node < 0 || !env_.fs->is_valid(node)) return false;
    if (archive::ends_with_ci(env_.fs->node(node).name, ".revela")) return load_project(node);
    if (!nclips()) on_open();
    int ci = add_media(node, -1, -1);
    if (ci < 0) return false;
    sel_ = ci;
    if (revela::is_video_track(clip_[ci].track)) seek(clip_[ci].start);
    return true;
}

// ======================================================================= entrada
inline bool RevelaApp::key(const InputEvent& ev) {
    if (ev.type != InputEvent::Type::KEY) return false;
    bool ctrl = ev.mods & Mod::CTRL, shift = ev.mods & Mod::SHIFT;
    if (ev.key == Key::CHAR) {
        uint32_t c = ev.cp | 0x20;
        if (ctrl && c == 'z') { if (shift) redo(); else undo(); return true; }
        if (ctrl && c == 'y') { redo(); return true; }
        if (ctrl && c == 's') { save_project(nullptr, 0); return true; }
        if (ctrl && c == 'd') { duplicate_selected(); return true; }
        if (ctrl) return false;
        if (ev.cp == ' ') { shuttle_ = 1; set_playing(!playing_); return true; }
        if (c == 's' || c == 'b') { split_at_playhead(); return true; }
        if (c == 'c') { set_compare(!compare_); return true; }
        if (c == 'i') { in_mark_ = head_; if (out_mark_ >= 0 && out_mark_ <= in_mark_) out_mark_ = -1; redraw(); return true; }
        if (c == 'o') { out_mark_ = head_; if (in_mark_ < 0 || in_mark_ >= out_mark_) in_mark_ = 0; redraw(); return true; }
        if (c == 'x' && shift) { in_mark_ = out_mark_ = -1; redraw(); return true; }
        if (c == 'k') { shuttle_ = 1; stop_play(); return true; }
        if (c == 'j') {
            if (!playing_) { shuttle_ = -1; play(); if (audio_on_ && pl_) { pl_->stop(); audio_on_ = false; } }
            else {
                shuttle_ = shuttle_ > 1 ? 1 : (shuttle_ == 1 ? -1 : -2);
                play_from_ = head_; play_t0_ = now_;
                if (audio_on_ && pl_) { pl_->stop(); audio_on_ = false; }
            }
            redraw(); return true;
        }
        if (c == 'l') {
            if (!playing_) { shuttle_ = 1; play(); }
            else {
                shuttle_ = shuttle_ < -1 ? -1 : (shuttle_ == -1 ? 1 : 2);
                play_from_ = head_; play_t0_ = now_;
                if (shuttle_ != 1 && audio_on_ && pl_) { pl_->stop(); audio_on_ = false; }
            }
            redraw(); return true;
        }
        return false;
    }
    int32_t step = shift ? fps() : 1;
    if (ev.key == Key::LEFT) { if (playing_) stop_play(); seek(head_ - step); return true; }
    if (ev.key == Key::RIGHT) { if (playing_) stop_play(); seek(head_ + step); return true; }
    if (ev.key == Key::HOME) { seek(0); return true; }
    if (ev.key == Key::END) { seek(total_frames() - 1); return true; }
    if (ev.key == Key::DEL || ev.key == Key::BACKSPACE) { delete_selected(!shift); return true; }
    if (ev.key == Key::ESC) { if (job_) cancel_export(); else select(-1); return true; }
    return false;
}
inline void RevelaApp::wheel_ctrl(int32_t delta, int32_t ctrl) {
    if (ctrl == C_TLBG || ctrl == C_RULER || (ctrl >= C_CLIP && ctrl < C_MEDIA)) {
        fit_ = false;
        tl_x0_ = kstd::max_i32(0, tl_x0_ - static_cast<int32_t>(delta * 24 / ppf_));
        redraw();
        return;
    }
    if (ctrl >= C_MEDIA && ctrl < C_MEDIA + MEDIA_MAX) { media_scroll_ = kstd::max_i32(0, media_scroll_ - delta); redraw(); }
}
inline void RevelaApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    // primeiro clique da interacao: guarda o estado (desfazer); repeticoes so para o controle apertado
    bool first = !held_;
    if (first) { held_ = true; held_ctrl_ = ctrl; begin_pending(); }
    else if (ctrl != held_ctrl_) return;
    int gi = grade_target();
    revela::Grade* g = gi >= 0 ? &clip_[gi].grade : nullptr;
    auto mark = [this, gi]() { if (gi >= 0) ++clip_[gi].gver; ++edit_seq_; dirty_frame_ = true; };
    revela::Clip* sc = sel_clip();
    switch (ctrl) {
        case C_PLAY: shuttle_ = 1; set_playing(!playing_); return;
        case C_PREV: if (playing_) stop_play(); seek(head_ - 1); return;
        case C_NEXT: if (playing_) stop_play(); seek(head_ + 1); return;
        case C_START: seek(0); return;
        case C_END: seek(total_frames() - 1); return;
        case C_COMPARE: set_compare(!compare_); return;
        case C_PANELSW: panel_mode_ = !panel_mode_; return;
        case C_RULER: case C_TLBG:
            if (tl_r_.w > 0) seek(frame_at_x(mx));
            if (ctrl == C_TLBG && first) sel_ = -1;
            return;
        case C_EXP_LUT: export_lut(nullptr, 0); return;
        case C_EXP_FRAME: export_frame(); return;
        case C_EXPORT: if (first) { start_export(); } return;
        case C_CANCEL: cancel_export(); return;
        case C_SAVE: if (first) { save_project(nullptr, 0); } return;
        case C_UNDO: if (first) { undo(); } return;
        case C_REDO: if (first) { redo(); } return;
        case C_SPLIT: if (first) { split_at_playhead(); } return;
        case C_DELETE: if (first) { delete_selected(true); } return;
        case C_LEFT: if (first) { nudge_selected(-1); } return;
        case C_RIGHT: if (first) { nudge_selected(1); } return;
        case C_DUP: if (first) { duplicate_selected(); } return;
        case C_ZIN: if (first) { fit_ = false; ppf_ = revela::clampf(ppf_ * 1.5f, 0.05f, 64.0f); } return;
        case C_ZOUT: if (first) { fit_ = false; ppf_ = revela::clampf(ppf_ / 1.5f, 0.05f, 64.0f); } return;
        case C_ZFIT: fit_ = true; tl_x0_ = 0; return;
        case C_TO_V2: if (first) { set_track(revela::V2); } return;
        case C_TO_V1: if (first) { set_track(revela::V1); } return;
        case C_TO_A: if (first && sc) { set_track(sc->track == revela::A1 ? revela::A2 : revela::A1); } return;
        case C_MUTE: if (first && sc) { push_undo(); sc->muted = !sc->muted; touch(); } return;
        case C_CORTES: if (first) detectar_cortes(); return;
        case C_ESTAB: if (first) alternar_estab(); return;
        case C_PRINT: if (first) { film_.print = !film_.print; ++film_ver_; ++edit_seq_; dirty_frame_ = true; } return;
        case C_RESET_ALL: if (first && g) { *g = revela::Grade{}; mark(); } return;
        case C_COPY_GRADE: if (first && g) { for (auto& c : clip_) if (c.used && revela::is_video_track(c.track)) { c.grade = *g; ++c.gver; } ++edit_seq_; dirty_frame_ = true; } return;
        default: break;
    }
    if (ctrl >= C_PAGE && ctrl < C_PAGE + 4) { page_ = static_cast<Page>(ctrl - C_PAGE); return; }
    if (ctrl >= C_SCOPE && ctrl < C_SCOPE + 4) { scope_ = static_cast<Scope>(ctrl - C_SCOPE); dirty_frame_ = true; return; }
    if (ctrl >= C_TR && ctrl < C_TR + static_cast<int32_t>(revela::TR_COUNT)) { if (first) { set_transition(ctrl - C_TR, 0); } return; }
    if (ctrl >= C_FMT && ctrl < C_FMT + 4) { fmt_ = static_cast<uint8_t>(ctrl - C_FMT); return; }
    if (ctrl >= C_RES && ctrl < C_RES + 4) { res_i_ = static_cast<uint8_t>(ctrl - C_RES); return; }
    if (ctrl >= C_QUAL && ctrl < C_QUAL + 3) { q_i_ = static_cast<uint8_t>(ctrl - C_QUAL); return; }
    if (ctrl >= C_FPS && ctrl < C_FPS + 3) {
        // muda a taxa do projeto mantendo o tempo real dos clipes
        int nf = revela::FPS[ctrl - C_FPS], of = fps();
        if (nf == of || !first) return;
        push_undo();
        for (auto& c : clip_) if (c.used) { c.start = c.start * nf / of; c.len = kstd::max_i32(1, c.len * nf / of); c.in = c.in * nf / of; c.tr_len = kstd::max_i32(2, c.tr_len * nf / of); c.fade_in = c.fade_in * nf / of; c.fade_out = c.fade_out * nf / of; }
        head_ = head_ * nf / of;
        fps_i_ = static_cast<uint8_t>(ctrl - C_FPS);
        touch();
        return;
    }
    if (ctrl >= C_TMUTE && ctrl < C_TMUTE + static_cast<int32_t>(revela::NTRACKS)) { if (first) { track_mute_[ctrl - C_TMUTE] = !track_mute_[ctrl - C_TMUTE]; touch(); } return; }
    // clipes: selecionar, mover (arrastar) e aparar pelas bordas
    if (ctrl >= C_CLIP && ctrl < C_TRIM_R + MAXCLIPS) {
        int kind = (ctrl - C_CLIP) / 100, ci = (ctrl - C_CLIP) % 100;
        if (ci >= MAXCLIPS || !clip_[ci].used) return;
        int32_t f = frame_at_x(mx);
        if (first) {
            sel_ = ci;
            drag_ = kind == 0 ? D_MOVE : kind == 1 ? D_TRIM_L : D_TRIM_R;
            drag_clip_ = ci;
            grab_ = f - clip_[ci].start;
            dirty_frame_ = true;
            return;
        }
        if (drag_clip_ != ci) return;
        if (drag_ == D_MOVE) {
            int32_t ns = f - grab_;
            // ima: cursor, inicio e bordas dos outros clipes (8 px)
            int32_t snap = static_cast<int32_t>(8 / (ppf_ > 0 ? ppf_ : 1)) + 1;
            int32_t cand[2 + MAXCLIPS * 2], nc = 0;
            cand[nc++] = 0; cand[nc++] = head_;
            for (const auto& o : clip_) if (o.used && &o != &clip_[ci]) { cand[nc++] = o.end(); cand[nc++] = o.start - clip_[ci].len; }
            for (int k = 0; k < nc; ++k) { int32_t d = ns - cand[k]; if ((d < 0 ? -d : d) <= snap) { ns = cand[k]; break; } }
            move_selected_to(ns);
        } else if (drag_ == D_TRIM_L) trim_selected(f - clip_[ci].start, 0);
        else trim_selected(0, f - clip_[ci].end());
        return;
    }
    if (ctrl >= C_MEDIA && ctrl < C_MEDIA + MEDIA_MAX) {
        if (!first) return;
        kvec<int> media;
        list_media(media);
        int k = ctrl - C_MEDIA;
        if (k >= 0 && static_cast<size_t>(k) < media.size) { int ci = add_media(media[static_cast<size_t>(k)], -1, -1); if (ci >= 0) sel_ = ci; }
        media.release();
        return;
    }
    if (ctrl >= C_ISL && ctrl < C_ISL + ISL) {
        int k = ctrl - C_ISL;
        Rect r = isl_r_[k];
        if (r.w <= 0 || !sc) return;
        float t = revela::clampf(static_cast<float>(mx - r.x) / r.w, 0, 1);
        switch (k) {
            case 0: {                                     // velocidade 25%..400% (escala logaritmica)
                static constexpr int16_t SP[9] = {25, 50, 75, 100, 125, 150, 200, 300, 400};
                int16_t ns = SP[kstd::clamp_i32(static_cast<int32_t>(t * 8 + 0.5f), 0, 8)];
                if (ns != sc->speed) {
                    int32_t room_after = static_cast<int32_t>((lib_[sc->src].kind == media::Kind::IMAGE ? 1e9 : (lib_[sc->src].duration * fps() - sc->in)) * 100.0 / ns);
                    int32_t nl = sc->len * sc->speed / ns;
                    int32_t lo, hi;
                    free_span(sel_, lo, hi);
                    nl = kstd::clamp_i32(nl, 1, kstd::min_i32(room_after, hi - sc->start));
                    if (sc->track == revela::V1) ripple(revela::V1, sc->end(), nl - sc->len);
                    sc->len = nl; sc->speed = ns;
                }
                break;
            }
            case 1: sc->volume = 2 * t; break;
            case 2: sc->fade_in = static_cast<int32_t>(t * 3 * fps()); break;
            case 3: sc->fade_out = static_cast<int32_t>(t * 3 * fps()); break;
            case 4: sc->tr_len = kstd::max_i32(2, static_cast<int32_t>(t * 3 * fps())); break;
            case 5: sc->opacity = t; break;
            case 6: sc->scale = 0.15f + 0.85f * t; break;
            case 7: sc->px = t * 2 - 1; break;
            default: sc->py = t * 2 - 1; break;
        }
        ++edit_seq_;
        dirty_frame_ = true;
        if (k == 0 || k == 1 || k == 2 || k == 3) { /* audio: a previa recomeca ao soltar */ }
        return;
    }
    if (ctrl >= C_STOCK && ctrl < C_STOCK + revela::STOCKS) { if (first) { film_.stock = ctrl - C_STOCK; ++film_ver_; ++edit_seq_; dirty_frame_ = true; } return; }
    if (ctrl >= C_FPARAM && ctrl < C_FPARAM + 8) {
        int p = ctrl - C_FPARAM;
        Rect r = fparam_r_[p];
        if (r.w <= 0) return;
        float t = revela::clampf(static_cast<float>(mx - r.x) / r.w, 0, 1);
        float* fv[8] = {&film_.amount, &film_.halation, &film_.bloom, &film_.grain, &film_.grain_size, &film_.vignette, &film_.weave, &film_.breath};
        *fv[p] = p == 4 ? 1.0f + 3.0f * t : t;
        ++film_ver_;
        ++edit_seq_;
        dirty_frame_ = true;
        return;
    }
    if (!g) return;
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
        if (!first) return;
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
inline void RevelaApp::timecode(int32_t f, char* o, size_t n) const {
    int32_t r = fps();
    if (f < 0) f = 0;
    int32_t ff = f % r, ss = (f / r) % 60, mm = (f / (r * 60)) % 60, hh = f / (r * 3600);
    o[0] = 0;
    auto two = [&](int32_t v) { if (v < 10) kstd::strcat_safe(o, "0", n); kstd::cat_u64(o, static_cast<uint64_t>(v), n); };
    two(hh); kstd::strcat_safe(o, ":", n); two(mm); kstd::strcat_safe(o, ":", n); two(ss); kstd::strcat_safe(o, ":", n); two(ff);
}
inline bool RevelaApp::chip(Ui& ui, Rect r, const char* label, bool on, int32_t ctrl) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_REVELA, ctrl));
    g.fill_round(r, r.h / 2, on ? with_alpha(t.accent, 90) : (hv ? rgba(255, 255, 255, 26) : rgba(255, 255, 255, 12)));
    if (on) g.stroke_round(r, r.h / 2, t.accent, 1.5f);
    g.text_center(r, label, on ? rgba(250, 250, 252) : rgba(185, 185, 195), ui.font(on ? Type::body_bold : Type::caption));
    return hv;
}

inline void RevelaApp::render(Ui& ui, Rect body, bool focused) {
    (void)focused;
    Compositor& g = *ui.g;
    if (!nclips() && env_.fs && !un_) default_project();
    g.fill_rect(body, rgba(22, 22, 26));
    Rect head = {body.x, body.y, body.w, ui.px(46)};
    int32_t avail = body.bottom() - head.bottom();
    // v4.5 a11y: altura curta (640x480): visor+linha do tempo OU ajustes+linha do tempo (botao no cabecalho)
    short_ = avail < ui.px(140 + 150 + 170);
    render_header(ui, head);
    // divisao vertical: o visor fica com pelo menos ~42% da altura
    int32_t tl_h = kstd::clamp_i32(avail * 27 / 100, ui.px(140), ui.px(214));
    int32_t bottom_h = kstd::clamp_i32(avail * 30 / 100, ui.px(150), ui.px(262));
    if (short_) { tl_h = ui.px(140); bottom_h = panel_mode_ ? avail - tl_h : 0; }
    else if (avail - tl_h - bottom_h < avail * 42 / 100) {
        int32_t over = avail * 42 / 100 - (avail - tl_h - bottom_h);
        int32_t cut_b = kstd::min_i32(over / 2 + over % 2, bottom_h - ui.px(150));
        bottom_h -= kstd::max_i32(0, cut_b);
        over -= kstd::max_i32(0, cut_b);
        tl_h -= kstd::clamp_i32(over, 0, tl_h - ui.px(140));
    }
    Rect top = {body.x, head.bottom(), body.w, avail - tl_h - bottom_h};
    int32_t mw = body.w >= ui.px(1100) ? ui.px(210) : 0;
    int32_t scw = body.w >= ui.px(900) ? ui.px(280) : 0;
    if (top.h > 0) {
        if (mw) render_media(ui, {top.x, top.y, mw, top.h});
        render_viewer(ui, {top.x + mw, top.y, top.w - mw - scw, top.h});
        if (scw) render_scopes(ui, {top.right() - scw, top.y, scw, top.h});
    }
    render_timeline(ui, {body.x, top.bottom(), body.w, tl_h});
    Rect bp = {body.x, top.bottom() + tl_h, body.w, bottom_h};
    g.fill_rect(bp, rgba(28, 28, 33));
    g.hline(bp.x, bp.right(), bp.y, rgba(255, 255, 255, 18));
    static constexpr const char* PG[4] = {"Clipe", "Cor primária", "Película", "Exportar"};
    int32_t x = bp.x + ui.px(14);
    for (int i = 0; i < 4; ++i) {
        int32_t w = g.text_width(PG[i], ui.font(Type::body_bold)) + ui.px(26);
        Rect c = {x, bp.y + ui.px(6), w, ui.px(26)};
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_PAGE + i));
        if (page_ == i) g.fill_round(c, ui.px(13), rgba(255, 255, 255, 30));
        else if (hv) g.fill_round(c, ui.px(13), rgba(255, 255, 255, 14));
        g.text_center(c, PG[i], page_ == i ? rgba(245, 245, 248) : rgba(160, 160, 170), ui.font(page_ == i ? Type::body_bold : Type::body));
        x += w + ui.px(4);
    }
    if (page_ == P_COLOR && grade_target() >= 0) {   // acoes da nota de cor na propria barra de abas
        int32_t bw = ui.px(150);
        ui.button({bp.right() - ui.px(14) - bw, bp.y + ui.px(5), bw, ui.px(28)}, "Aplicar a todos", Hit::APP, app_ctrl(WIN_REVELA, C_COPY_GRADE), Ui::Btn::SUBTLE, gfont::ICON_COPY);
        ui.button({bp.right() - ui.px(22) - 2 * bw, bp.y + ui.px(5), bw, ui.px(28)}, "Zerar nota", Hit::APP, app_ctrl(WIN_REVELA, C_RESET_ALL), Ui::Btn::SUBTLE, gfont::ICON_REFRESH);
    }
    Rect pc = {bp.x + ui.px(14), bp.y + ui.px(40), bp.w - ui.px(28), bp.h - ui.px(44)};
    if (page_ == P_CLIP) render_clip_page(ui, pc);
    else if (page_ == P_COLOR) render_color(ui, pc);
    else if (page_ == P_FILM) render_film(ui, pc);
    else render_export(ui, pc);
}

inline void RevelaApp::render_header(Ui& ui, Rect head) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(head, rgba(30, 30, 35));
    g.hline(head.x, head.right(), head.bottom() - 1, rgba(255, 255, 255, 18));
    g.icon(head.x + ui.px(14), head.y + (head.h - ui.px(20)) / 2, ui.px(20), gfont::ICON_FILM, rgba(255, 196, 80));
    Font tf = ui.font(Type::subtitle);
    g.text(head.x + ui.px(42), g.vcenter(head, tf), "Projeto", rgba(236, 236, 240), tf);
    char info[128] = "";
    kstd::cat_u64(info, static_cast<uint64_t>(nclips()), sizeof(info)); kstd::strcat_safe(info, " clipes · ", sizeof(info));
    kstd::cat_u64(info, static_cast<uint64_t>(fps()), sizeof(info)); kstd::strcat_safe(info, " qps · ", sizeof(info));
    char tc[24];
    timecode(total_frames(), tc, sizeof(tc));
    kstd::strcat_safe(info, tc, sizeof(info));
    int32_t ix = head.x + ui.px(42) + g.text_width("Projeto", tf) + ui.px(14);
    int32_t rx = head.right() - ui.px(10);
    Rect bv = {rx - ui.px(170), head.y + ui.px(8), ui.px(170), head.h - ui.px(16)};
    if (job_) {
        Rect bc = {bv.x, bv.y, ui.px(34), bv.h};
        ui.icon_button(bc, gfont::ICON_CLOSE, Hit::APP, app_ctrl(WIN_REVELA, C_CANCEL), false, rgba(230, 230, 236));
        Rect pb = {bc.right() + ui.px(6), bv.y, bv.right() - bc.right() - ui.px(6), bv.h};
        g.fill_round(pb, ui.px(6), rgba(255, 255, 255, 20));
        int pct = export_percent();
        g.fill_round({pb.x, pb.y, pb.w * pct / 100, pb.h}, ui.px(6), with_alpha(t.accent, 200));
        char pr[48] = "Exportando ";
        kstd::cat_u64(pr, static_cast<uint64_t>(pct), sizeof(pr));
        kstd::strcat_safe(pr, "%", sizeof(pr));
        g.text_center(pb, pr, rgba(255, 255, 255), ui.font(Type::body_med));
    } else ui.button(bv, "Exportar vídeo", Hit::APP, app_ctrl(WIN_REVELA, C_EXPORT), Ui::Btn::PRIMARY, gfont::ICON_DOWNLOAD);
    rx = bv.x - ui.px(8);
    Rect bs = {rx - ui.px(96), bv.y, ui.px(96), bv.h};
    ui.button(bs, "Salvar", Hit::APP, app_ctrl(WIN_REVELA, C_SAVE), Ui::Btn::SECONDARY, gfont::ICON_SAVE);
    rx = bs.x - ui.px(8);
    Rect br = {rx - ui.px(34), bv.y, ui.px(34), bv.h};
    ui.icon_button(br, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_REVELA, C_REDO), false, rn_ > 0 ? rgba(220, 220, 228) : rgba(110, 110, 118));
    Rect bu = {br.x - ui.px(38), bv.y, ui.px(34), bv.h};
    ui.icon_button(bu, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_REVELA, C_UNDO), false, un_ > 0 ? rgba(220, 220, 228) : rgba(110, 110, 118));
    if (short_) {
        Rect bp = {bu.x - ui.px(90), bv.y, ui.px(84), bv.h};
        ui.button(bp, panel_mode_ ? "Visor" : "Ajustes", Hit::APP, app_ctrl(WIN_REVELA, C_PANELSW), panel_mode_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        bu = bp;
    }
    g.text(ix, g.vcenter(head, ui.font(Type::caption)), info, rgba(150, 150, 160), ui.font(Type::caption), kstd::max_i32(ui.px(40), bu.x - ix - ui.px(10)));
}

inline void RevelaApp::render_media(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    g.fill_rect(r, rgba(26, 26, 31));
    g.vline(r.right() - 1, r.y, r.bottom(), rgba(255, 255, 255, 14));
    g.text(r.x + ui.px(14), r.y + ui.px(12), "MÍDIA", rgba(140, 140, 150), ui.font(Font{11, Weight::SEMIBOLD, false}));
    kvec<int> media;
    list_media(media);
    int32_t rh = ui.px(42);
    bool hint = r.h >= ui.px(300);
    int32_t list_h = r.h - ui.px(34) - (hint ? ui.px(40) : ui.px(4));
    int32_t vis = kstd::max_i32(1, list_h / rh);
    media_scroll_ = kstd::clamp_i32(media_scroll_, 0, kstd::max_i32(0, static_cast<int32_t>(media.size) - vis));
    int32_t y = r.y + ui.px(34);
    for (size_t i = static_cast<size_t>(media_scroll_); i < media.size && y + rh <= r.y + ui.px(34) + list_h; ++i) {
        const OmniNode& n = env_.fs->node(media[i]);
        Rect row = {r.x + ui.px(6), y, r.w - ui.px(12), rh - ui.px(4)};
        bool hv = ui.hot(row, Hit::APP, app_ctrl(WIN_REVELA, C_MEDIA + static_cast<int32_t>(i)));
        if (hv) g.fill_round(row, ui.px(6), rgba(255, 255, 255, 16));
        bool aud = media::is_audio_name(n.name), pic = img::is_image_name(n.name);
        Color c0 = aud ? rgba(60, 190, 170) : pic ? rgba(90, 160, 255) : rgba(255, 150, 70);
        Color c1 = aud ? rgba(20, 90, 110) : pic ? rgba(40, 70, 160) : rgba(150, 50, 90);
        Rect th = {row.x + ui.px(6), row.y + ui.px(5), ui.px(44), row.h - ui.px(10)};
        g.fill_round_vgradient(th, ui.px(4), c0, c1);
        g.icon_center(th, ui.px(15), aud ? gfont::ICON_MUSIC : pic ? gfont::ICON_IMAGE : gfont::ICON_FILM, rgba(255, 255, 255, 230));
        g.text(th.right() + ui.px(8), row.y + ui.px(4), n.name, rgba(230, 230, 236), ui.font(Type::caption), row.right() - th.right() - ui.px(12));
        const char* kind = aud ? "Áudio" : pic ? "Foto" : archive::ends_with_ci(n.name, ".gvq") ? "Vídeo GVQ" : "Vídeo MP4";
        g.text(th.right() + ui.px(8), row.y + ui.px(20), kind, rgba(130, 130, 140), ui.font(Type::caption));
        y += rh;
    }
    if (media.size > static_cast<size_t>(vis)) {
        char m[32] = "";
        kstd::cat_u64(m, static_cast<uint64_t>(media_scroll_ + 1), sizeof(m)); kstd::strcat_safe(m, "–", sizeof(m));
        kstd::cat_u64(m, static_cast<uint64_t>(kstd::min_i32(static_cast<int32_t>(media.size), media_scroll_ + vis)), sizeof(m)); kstd::strcat_safe(m, " de ", sizeof(m));
        kstd::cat_u64(m, media.size, sizeof(m));
        g.text_right(r.right() - ui.px(12), r.y + ui.px(12), m, rgba(110, 110, 120), ui.font(Type::caption));
    }
    media.release();
    if (hint) g.text_wrapped({r.x + ui.px(14), r.bottom() - ui.px(38), r.w - ui.px(28), ui.px(34)}, "Clique para pôr na linha do tempo (vídeo/foto na V1, áudio na A1)", rgba(110, 110, 120), ui.font(Type::caption));
}

inline void RevelaApp::render_viewer(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, rgba(14, 14, 17));
    int32_t avail_w = r.w - ui.px(24), avail_h = r.h - ui.px(58);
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
    if (dirty_frame_) {
        render_frame(head_, W, H, prev_, true, true);
        if (!playing_) film_fx(prev_, W, H, head_, tmp_);      // reproduzindo: pelicula espacial fica para a exportacao (previa leve)
        if (compare_) {
            render_frame(head_, W, H, raw_, true, false);
            for (int32_t y = 0; y < H; ++y) for (int32_t x = 0; x < W / 2; ++x) prev_[y * W + x] = raw_[y * W + x];
        }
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
    if (total_frames() == 0) g.text_center(vr, "Linha do tempo vazia: escolha mídia à esquerda", rgba(170, 170, 180), ui.font(Type::body));
    int32_t ty = vr.bottom() + ui.px(10);
    char tc[24];
    timecode(head_, tc, sizeof(tc));
    int32_t bs = ui.px(34);
    int32_t cx = r.x + r.w / 2 - (bs * 5 + ui.px(8) * 4) / 2;
    Font tf = ui.font(Font{static_cast<uint16_t>(r.w >= ui.px(620) ? 15 : 12), Weight::SEMIBOLD, true});
    if (g.text_width(tc, tf) + ui.px(24) <= cx - r.x) g.text(r.x + ui.px(14), ty + ui.px(7), tc, rgba(255, 196, 80), tf);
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
    int32_t right0 = cx + 5 * (bs + ui.px(8));
    bool roomy = r.right() - ui.px(12) - right0 >= ui.px(160);
    int32_t cbw = roomy ? ui.px(150) : ui.px(34);
    Rect cb = {r.right() - ui.px(12) - cbw, ty + ui.px(2), cbw, ui.px(30)};
    if (cb.x < right0) cb.x = right0;
    ui.button(cb, roomy ? (compare_ ? "Comparando" : "Antes/depois") : "", Hit::APP, app_ctrl(WIN_REVELA, C_COMPARE), compare_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, gfont::ICON_SPLIT);
}

inline void RevelaApp::render_scopes(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    g.fill_rect(r, rgba(26, 26, 31));
    g.vline(r.x, r.y, r.bottom(), rgba(255, 255, 255, 14));
    static constexpr const char* SC[4] = {"Onda", "Vetor", "Hist.", "Parade"};
    Rect seg = {r.x + ui.px(10), r.y + ui.px(10), r.w - ui.px(20), ui.px(28)};
    g.fill_round(seg, ui.px(7), rgba(255, 255, 255, 14));
    int32_t w4 = seg.w / 4;
    for (int i = 0; i < 4; ++i) {
        Rect c = {seg.x + i * w4 + ui.px(2), seg.y + ui.px(2), w4 - ui.px(4), seg.h - ui.px(4)};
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
    int32_t aw = kstd::min_i32(sw_, 512), ah = kstd::min_i32(sh_, 320);
    if (scope_ == S_WAVE || scope_ == S_PARADE) {
        for (int k = 0; k <= 4; ++k) {
            int32_t y = sr.y + (ah - 1) * k / 4;
            g.hline(sr.x, sr.x + aw, y, rgba(255, 255, 255, 30));
            char lb[8] = ""; kstd::cat_u64(lb, static_cast<uint64_t>(100 - k * 25), sizeof(lb));
            g.text(sr.x + ui.px(2), y - ui.px(6), lb, rgba(255, 255, 255, 90), ui.font(Font{9, Weight::REGULAR, false}));
        }
        if (scope_ == S_PARADE) {
            int32_t cw = aw / 3;
            g.vline(sr.x + cw, sr.y, sr.y + ah, rgba(255, 255, 255, 28));
            g.vline(sr.x + cw * 2, sr.y, sr.y + ah, rgba(255, 255, 255, 28));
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
        float sn, cs;
        gfont::sincos_deg(123.0f, sn, cs);
        g.line(cx, cy, cx + cs * R, cy - sn * R, 1.0f, rgba(255, 200, 150, 60));
    }
    char lm[80] = "Luma média ";
    kstd::cat_u64(lm, luma_mean_ * 100 / 255, sizeof(lm));
    kstd::strcat_safe(lm, " IRE", sizeof(lm));
    if (in_mark_ >= 0 && out_mark_ > in_mark_) kstd::strcat_safe(lm, " · Loop I/O", sizeof(lm));
    g.text(sr.x, r.bottom() - ui.px(22), lm, rgba(150, 150, 160), ui.font(Type::caption));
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
    int32_t cw = kstd::max_i32(1, aw / 3);
    for (int32_t i = 0; i < pw_ * ph_; i += step) {
        uint32_t p = prev_[i];
        int32_t r = (p >> 16) & 255, gg = (p >> 8) & 255, b = p & 255;
        int32_t l = (54 * r + 183 * gg + 19 * b) >> 8;
        lsum += static_cast<uint64_t>(l);
        hist[0][r]++; hist[1][gg]++; hist[2][b]++;
        if (scope_ == S_WAVE) {
            int32_t x = (i % pw_) * aw / pw_;
            int32_t y = (255 - l) * (ah - 1) / 255;
            acc[y * aw + x]++;
        } else if (scope_ == S_PARADE) {
            int32_t cx = (i % pw_) * cw / pw_;
            if (cx >= cw) cx = cw - 1;
            int32_t yr = (255 - r) * (ah - 1) / 255;
            int32_t yg = (255 - gg) * (ah - 1) / 255;
            int32_t yb = (255 - b) * (ah - 1) / 255;
            acc[yr * aw + cx]++;
            if (cw + cx < aw) acc[yg * aw + cw + cx]++;
            if (cw * 2 + cx < aw) acc[yb * aw + cw * 2 + cx]++;
        } else if (scope_ == S_VECTOR) {
            int32_t cb = (-43 * r - 85 * gg + 128 * b) >> 8, cr = (128 * r - 107 * gg - 21 * b) >> 8;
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
                    uint32_t g2 = kstd::min_i32(255, static_cast<int32_t>(((o >> 8) & 255) + ((add >> 8) & 255)));
                    uint32_t bb = kstd::min_i32(255, static_cast<int32_t>((o & 255) + (add & 255)));
                    o = 0xFF000000u | (rr << 16) | (g2 << 8) | bb;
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
            float v = revela::clampf(0.25f + 0.75f * gfont::fsqrt(static_cast<float>(a) / mx), 0, 1);
            if (scope_ == S_PARADE) {
                uint32_t hi = static_cast<uint32_t>(v * 245.0f), lo = static_cast<uint32_t>(v * 56.0f);
                if (x < cw) scope_px_[y * sw_ + x] = 0xFF000000u | (hi << 16) | (lo << 8) | lo;
                else if (x < cw * 2) scope_px_[y * sw_ + x] = 0xFF000000u | (lo << 16) | (hi << 8) | lo;
                else scope_px_[y * sw_ + x] = 0xFF000000u | (lo << 16) | (lo << 8) | hi;
            } else {
                uint32_t gch = static_cast<uint32_t>(v * 235.0f), rb = static_cast<uint32_t>(v * 150.0f);
                scope_px_[y * sw_ + x] = 0xFF000000u | (rb << 16) | (gch << 8) | (rb + 20 > 255 ? 255 : rb + 20);
            }
        }
}

inline void RevelaApp::render_timeline(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, rgba(19, 19, 23));
    g.hline(r.x, r.right(), r.y, rgba(255, 255, 255, 18));
    // ---- barra de ferramentas
    int32_t bh = ui.px(28), by = r.y + ui.px(6), bx = r.x + ui.px(10);
    struct B { const char* l; int32_t c; uint16_t ic; };
    revela::Clip* sc = sel_clip();
    const B tools[] = {{"Dividir", C_SPLIT, gfont::ICON_SPLIT}, {"Excluir", C_DELETE, gfont::ICON_TRASH}, {"Duplicar", C_DUP, gfont::ICON_COPY},
                       {"Cortes de cena", C_CORTES, gfont::ICON_FILM}, {sc && sc->estab ? "Estabilizado" : "Estabilizar", C_ESTAB, gfont::ICON_APERTURE}};
    // v4.5 a11y: se ferramentas + setas + "Para V2" + zoom nao cabem, as ferramentas ficam so com icone
    // (o nome continua na arvore de acessibilidade e no Narrador).
    int32_t need = 0;
    for (const B& b : tools) need += g.text_width(b.l, ui.font(Type::caption)) + ui.px(44);
    need += 2 * bh + ui.px(10) + ui.px(100) + bh * 3 + ui.px(30);
    const bool icons = need > r.w;
    for (const B& b : tools) {
        int32_t w = icons ? bh + ui.px(4) : g.text_width(b.l, ui.font(Type::caption)) + ui.px(40);
        ui.next_label = b.l;
        ui.button({bx, by, w, bh}, icons ? "" : b.l, Hit::APP, app_ctrl(WIN_REVELA, b.c), Ui::Btn::SUBTLE, b.ic);
        bx += w + ui.px(4);
    }
    ui.icon_button({bx, by, bh, bh}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_REVELA, C_LEFT), false, rgba(210, 210, 218));
    bx += bh + ui.px(2);
    ui.icon_button({bx, by, bh, bh}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_REVELA, C_RIGHT), false, rgba(210, 210, 218));
    bx += bh + ui.px(8);
    if (sc && revela::is_video_track(sc->track)) {
        const char* l = sc->track == revela::V1 ? "Para V2" : "Para V1";
        int32_t w = g.text_width(l, ui.font(Type::caption)) + ui.px(40);
        ui.button({bx, by, w, bh}, l, Hit::APP, app_ctrl(WIN_REVELA, sc->track == revela::V1 ? C_TO_V2 : C_TO_V1), Ui::Btn::SUBTLE, gfont::ICON_LAYERS);
        bx += w + ui.px(4);
    } else if (sc) {
        const char* l = sc->track == revela::A1 ? "Para A2" : "Para A1";
        int32_t w = g.text_width(l, ui.font(Type::caption)) + ui.px(40);
        ui.button({bx, by, w, bh}, l, Hit::APP, app_ctrl(WIN_REVELA, C_TO_A), Ui::Btn::SUBTLE, gfont::ICON_LAYERS);
        bx += w + ui.px(4);
    }
    // zoom (a direita)
    int32_t zx = r.right() - ui.px(10) - bh * 3 - ui.px(8);
    ui.icon_button({zx, by, bh, bh}, gfont::ICON_MINIMIZE, Hit::APP, app_ctrl(WIN_REVELA, C_ZOUT), false, rgba(210, 210, 218));
    ui.icon_button({zx + bh + ui.px(4), by, bh, bh}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_REVELA, C_ZIN), false, rgba(210, 210, 218));
    ui.icon_button({zx + 2 * (bh + ui.px(4)), by, bh, bh}, gfont::ICON_FULLSCREEN, Hit::APP, app_ctrl(WIN_REVELA, C_ZFIT), fit_, rgba(210, 210, 218));
    // ---- area das faixas
    int32_t hw = ui.px(62);
    Rect area = {r.x + hw, by + bh + ui.px(6), r.w - hw - ui.px(12), r.bottom() - (by + bh + ui.px(6)) - ui.px(4)};
    int32_t tf = kstd::max_i32(1, total_frames());
    if (fit_) { ppf_ = static_cast<float>(area.w) / (tf + fps()); tl_x0_ = 0; }
    if (ppf_ <= 0) ppf_ = 1;
    // reproducao: mantem o cursor visivel
    int32_t vis_frames = static_cast<int32_t>(area.w / ppf_);
    if (!fit_ && (head_ < tl_x0_ || head_ > tl_x0_ + vis_frames - 2)) tl_x0_ = kstd::max_i32(0, head_ - vis_frames / 4);
    tl_r_ = area;
    ruler_r_ = {area.x, area.y, area.w, ui.px(18)};
    ui.hot(ruler_r_, Hit::APP, app_ctrl(WIN_REVELA, C_RULER));
    auto fx = [&](int32_t f) { return area.x + static_cast<int32_t>((f - tl_x0_) * ppf_); };
    // regua: marcas em segundos (espacamento adaptado ao zoom)
    int32_t sec_px = static_cast<int32_t>(fps() * ppf_);
    int32_t every = sec_px >= ui.px(60) ? 1 : sec_px >= ui.px(24) ? 2 : sec_px >= ui.px(10) ? 5 : sec_px >= ui.px(4) ? 10 : 30;
    const Rect oc = g.clip();
    g.set_clip(area.intersect(oc));
    for (int32_t s = (tl_x0_ / fps()) / every * every; ; s += every) {
        int32_t x = fx(s * fps());
        if (x > area.right()) break;
        g.vline(x, ruler_r_.y + ui.px(10), ruler_r_.bottom(), rgba(255, 255, 255, 60));
        char lb[12] = "";
        kstd::cat_u64(lb, static_cast<uint64_t>(s), sizeof(lb));
        kstd::strcat_safe(lb, "s", sizeof(lb));
        g.text(x + ui.px(3), ruler_r_.y, lb, rgba(150, 150, 160), ui.font(Font{9, Weight::REGULAR, false}));
    }
    g.set_clip(oc);
    int32_t lane_y = ruler_r_.bottom() + ui.px(4);
    int32_t lane_h = (area.bottom() - lane_y) / revela::NTRACKS;
    static constexpr uint8_t ORDER[revela::NTRACKS] = {revela::V2, revela::V1, revela::A1, revela::A2};
    Rect bg = {area.x, lane_y, area.w, lane_h * revela::NTRACKS};
    ui.hot(bg, Hit::APP, app_ctrl(WIN_REVELA, C_TLBG));
    for (int li = 0; li < revela::NTRACKS; ++li) {
        int tr = ORDER[li];
        Rect lane = {area.x, lane_y + li * lane_h, area.w, lane_h - ui.px(3)};
        g.fill_rect(lane, li % 2 ? rgba(24, 24, 29) : rgba(27, 27, 33));
        // cabecalho da faixa
        Rect hd = {r.x + ui.px(8), lane.y, hw - ui.px(14), lane.h};
        g.text(hd.x + ui.px(2), g.vcenter(hd, ui.font(Type::body_bold)), revela::track_name(tr), track_mute_[tr] ? rgba(110, 110, 118) : rgba(200, 200, 210), ui.font(Type::body_bold));
        const int32_t mbs = kstd::max_i32(ui.px(12), kstd::min_i32(ui.px(20), hd.h - ui.px(2)));   // v4.5: cabe na faixa (sem sobrepor a vizinha)
        Rect mb = {hd.right() - ui.px(2) - mbs, hd.y + (hd.h - mbs) / 2, mbs, mbs};
        ui.icon_button(mb, revela::is_video_track(tr) ? gfont::ICON_MONITOR : gfont::ICON_VOLUME, Hit::APP, app_ctrl(WIN_REVELA, C_TMUTE + tr), false, track_mute_[tr] ? rgba(240, 90, 90) : rgba(150, 150, 160));
        g.set_clip(lane.intersect(oc));
        for (int ci = 0; ci < MAXCLIPS; ++ci) {
            const revela::Clip& c = clip_[ci];
            if (!c.used || c.track != tr) continue;
            int32_t x0 = fx(c.start), x1 = fx(c.end());
            if (x1 < lane.x || x0 > lane.right()) continue;
            Rect cr = {x0 + 1, lane.y + ui.px(2), kstd::max_i32(ui.px(6), x1 - x0 - 2), lane.h - ui.px(4)};
            const media::Source& s = lib_[c.src];
            Color base = !revela::is_video_track(tr) ? rgba(40, 140, 130) : tr == revela::V2 ? rgba(130, 90, 200) : s.kind == media::Kind::IMAGE ? rgba(60, 150, 110) : rgba(70, 110, 200);
            if (c.muted) base = darken(base, 60);
            bool hv = ui.hot(cr, Hit::APP, app_ctrl(WIN_REVELA, C_CLIP + ci));
            g.fill_round(cr, ui.px(4), hv ? lighten(base, 18) : base);
            // miniatura (video/foto) ou forma de onda (audio); o marcador de transicao nao cobre o nome
            int32_t lab = 0;
            if (revela::is_video_track(tr) && c.tr != revela::TR_NONE) {
                int32_t L = kstd::clamp_i32(c.tr_len, 2, c.len);
                lab = kstd::max_i32(0, fx(c.start + (tr == revela::V1 ? L - L / 2 : L)) - cr.x);
            }
            if (revela::is_video_track(tr) && cr.w > ui.px(30)) {
                const img::Image* th = lib_[c.src].valid() ? lib_[c.src].proxy(lib_[c.src].frame_at(src_seconds(c, 0))) : nullptr;
                int32_t lx = cr.x + lab;
                if (th && th->px && cr.h >= ui.px(16)) {
                    int32_t thh = cr.h - ui.px(6), thw = kstd::min_i32(cr.w - lab - ui.px(6), thh * 16 / 9);
                    if (thw > ui.px(8)) { g.blit_scaled({lx + ui.px(3), cr.y + ui.px(3), thw, thh}, th->px, th->w, th->h, th->w); lx += thw + ui.px(3); }
                }
                if (cr.right() - lx > ui.px(36)) g.text(lx + ui.px(5), cr.y + (cr.h - ui.px(13)) / 2, s.name, rgba(255, 255, 255, 230), ui.font(Font{10, Weight::SEMIBOLD, false}), cr.right() - lx - ui.px(24));
                if (s.has_audio && cr.w > ui.px(40) && cr.h >= ui.px(14)) {
                    int32_t isz = kstd::min_i32(ui.px(12), cr.h - ui.px(4));
                    g.icon(cr.right() - isz - ui.px(5), cr.y + (cr.h - isz) / 2, isz, c.muted ? gfont::ICON_CLOSE : gfont::ICON_VOLUME, rgba(255, 255, 255, 170));
                }
            } else if (s.pcm.peaks) {
                int32_t mid = cr.y + cr.h / 2 + ui.px(4), amp = (cr.h - ui.px(16)) / 2;
                for (int32_t x = kstd::max_i32(cr.x, lane.x); x < kstd::min_i32(cr.right(), lane.right()); ++x) {
                    int32_t local = static_cast<int32_t>((x - x0) / ppf_);
                    float pk = s.pcm.peak_at(src_seconds(c, local));
                    float gain = c.volume;
                    if (c.fade_in > 0 && local < c.fade_in) gain *= static_cast<float>(local) / c.fade_in;
                    if (c.fade_out > 0 && c.len - local < c.fade_out) gain *= static_cast<float>(c.len - local) / c.fade_out;
                    int32_t a = static_cast<int32_t>(revela::clampf(pk * gain, 0, 1) * amp);
                    if (a > 0) g.vline(x, mid - a, mid + a, rgba(220, 255, 245, 150));
                }
                g.text(cr.x + ui.px(6), cr.y + ui.px(1), s.name, rgba(255, 255, 255, 230), ui.font(Font{10, Weight::SEMIBOLD, false}), cr.w - ui.px(10));
            }
            // transicao: marcador centrado no corte
            if (revela::is_video_track(tr) && c.tr != revela::TR_NONE) {
                int32_t L = kstd::clamp_i32(c.tr_len, 2, c.len);
                int32_t tx0 = tr == revela::V1 ? fx(c.start - L / 2) : x0, tw = kstd::max_i32(ui.px(10), static_cast<int32_t>(L * ppf_));
                Rect tm = {tx0, cr.y, tw, ui.px(12)};
                g.fill_round(tm, ui.px(3), rgba(255, 196, 80, 210));
                float tri[6] = {static_cast<float>(tm.x), static_cast<float>(tm.y), static_cast<float>(tm.x + tm.w / 2), static_cast<float>(tm.bottom()), static_cast<float>(tm.right()), static_cast<float>(tm.y)};
                g.fill_poly(tri, 3, rgba(120, 70, 0, 160));
            }
            if (ci == sel_) g.stroke_round(cr, ui.px(4), rgba(255, 196, 80), 2.0f);
            // bordas para aparar (tambem arrastaveis)
            int32_t ew = kstd::min_i32(ui.px(7), cr.w / 3);
            Rect el = {cr.x, cr.y, ew, cr.h}, er = {cr.right() - ew, cr.y, ew, cr.h};
            bool hl = ui.hot(el, Hit::APP, app_ctrl(WIN_REVELA, C_TRIM_L + ci));
            bool hr = ui.hot(er, Hit::APP, app_ctrl(WIN_REVELA, C_TRIM_R + ci));
            if (hl || (ci == sel_ && drag_ == D_TRIM_L)) g.fill_round(el, ui.px(3), rgba(255, 255, 255, 120));
            if (hr || (ci == sel_ && drag_ == D_TRIM_R)) g.fill_round(er, ui.px(3), rgba(255, 255, 255, 120));
        }
        g.set_clip(oc);
    }
    // cursor de reproducao
    int32_t px = fx(head_);
    if (px >= area.x && px <= area.right()) {
        g.vline(px, ruler_r_.y, area.bottom(), t.red);
        float tri[6] = {static_cast<float>(px - ui.px(6)), static_cast<float>(ruler_r_.y), static_cast<float>(px + ui.px(6)), static_cast<float>(ruler_r_.y), static_cast<float>(px), static_cast<float>(ruler_r_.y + ui.px(8))};
        g.fill_poly(tri, 3, t.red);
    }
}

inline void RevelaApp::param_row(Ui& ui, Rect r, const char* label, float value, float lo, float hi, int32_t ctrl, const char* unit, int decimals) {
    Compositor& g = *ui.g;
    g.text(r.x, r.y, label, rgba(200, 200, 208), ui.font(Type::caption));
    char v[24];
    fmt_num(v, sizeof(v), value, decimals, unit);
    g.text_right(r.right(), r.y, v, rgba(255, 196, 80), ui.font(Font{11, Weight::SEMIBOLD, false, gfont::Family::UI, true}));
    Rect s = {r.x, r.y + ui.px(16), r.w, ui.px(20)};
    ui.slider(s, static_cast<int32_t>(revela::clampf((value - lo) / (hi - lo), 0, 1) * 1000), Hit::APP, app_ctrl(WIN_REVELA, ctrl));
    if (ctrl >= C_ISL && ctrl < C_ISL + ISL) isl_r_[ctrl - C_ISL] = s;
    else if (ctrl >= C_FPARAM && ctrl < C_FPARAM + 8) fparam_r_[ctrl - C_FPARAM] = s;
    else if (ctrl >= C_PARAM && ctrl < C_PARAM + 8) param_r_[ctrl - C_PARAM] = s;
}

inline void RevelaApp::render_clip_page(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    for (auto& q : isl_r_) q = {0, 0, 0, 0};
    revela::Clip* c = sel_clip();
    if (!c) {
        g.text_wrapped({r.x, r.y + ui.px(6), r.w, ui.px(60)},
                       "Selecione um clipe na linha do tempo. Arraste o meio para mover, as bordas para aparar; S divide no cursor, Delete exclui (fechando o buraco na V1), Ctrl+Z desfaz.",
                       rgba(150, 150, 160), ui.font(Type::body));
        return;
    }
    const media::Source& s = lib_[c->src];
    // ---- coluna de informacao
    int32_t iw = kstd::clamp_i32(r.w * 26 / 100, ui.px(220), ui.px(320));
    Rect c1 = {r.x, r.y, iw, r.h};
    int32_t ib = ui.px(28);
    ui.icon_button({c1.right() - ib, c1.y - ui.px(4), ib, ib}, gfont::ICON_SPLIT, Hit::APP, app_ctrl(WIN_REVELA, C_SPLIT), false, rgba(210, 210, 218));
    ui.icon_button({c1.right() - 2 * ib - ui.px(4), c1.y - ui.px(4), ib, ib}, c->muted ? gfont::ICON_CLOSE : gfont::ICON_VOLUME, Hit::APP, app_ctrl(WIN_REVELA, C_MUTE), c->muted,
                   c->muted ? rgba(240, 110, 110) : rgba(210, 210, 218));
    g.text(c1.x, c1.y, s.name, rgba(240, 240, 244), ui.font(Type::body_bold), c1.w - 2 * ib - ui.px(10));
    char d[96];
    s.describe(d, sizeof(d));
    g.text(c1.x, c1.y + ui.px(20), d, rgba(150, 150, 160), ui.font(Type::caption), c1.w);
    char tc[24], line[96];
    kstd::strcpy_safe(line, "Faixa ", sizeof(line)); kstd::strcat_safe(line, revela::track_name(c->track), sizeof(line));
    kstd::strcat_safe(line, " · início ", sizeof(line)); timecode(c->start, tc, sizeof(tc)); kstd::strcat_safe(line, tc, sizeof(line));
    g.text(c1.x, c1.y + ui.px(38), line, rgba(190, 190, 200), ui.font(Type::caption), c1.w);
    kstd::strcpy_safe(line, "Duração ", sizeof(line)); timecode(c->len, tc, sizeof(tc)); kstd::strcat_safe(line, tc, sizeof(line));
    kstd::strcat_safe(line, " · fonte ", sizeof(line)); timecode(c->in, tc, sizeof(tc)); kstd::strcat_safe(line, tc, sizeof(line));
    g.text(c1.x, c1.y + ui.px(54), line, rgba(190, 190, 200), ui.font(Type::caption), c1.w);
    if (s.note && c1.h >= ui.px(96)) g.text_wrapped({c1.x, c1.y + ui.px(72), c1.w, kstd::min_i32(ui.px(34), c1.h - ui.px(72))}, s.note, rgba(255, 190, 90), ui.font(Type::caption));
    // ---- controles em colunas que fluem (cabem em qualquer altura)
    int32_t gx = c1.right() + ui.px(20), gw = r.right() - gx;
    int32_t cols = kstd::max_i32(1, gw / ui.px(220));
    int32_t cw = (gw - (cols - 1) * ui.px(16)) / cols;
    int32_t col = 0, y = r.y;
    auto place = [&](int32_t h) -> Rect {
        if (y + h > r.bottom() + ui.px(4) && y > r.y) { ++col; y = r.y; }
        Rect q = {gx + col * (cw + ui.px(16)), y, cw, h};
        y += h + ui.px(4);
        return q;
    };
    auto visible = [&](const Rect& q) { return col < cols && q.right() <= r.right() + 1; };
    {   // velocidade (degraus)
        Rect q = place(ui.px(40));
        if (visible(q)) {
            static constexpr int16_t SP[9] = {25, 50, 75, 100, 125, 150, 200, 300, 400};
            int k = 3;
            for (int i = 0; i < 9; ++i) if (SP[i] == c->speed) k = i;
            g.text(q.x, q.y, "Velocidade", rgba(200, 200, 208), ui.font(Type::caption));
            char v[24];
            fmt_num(v, sizeof(v), c->speed / 100.0f, 2, "×");
            g.text_right(q.right(), q.y, v, rgba(255, 196, 80), ui.font(Font{11, Weight::SEMIBOLD, false, gfont::Family::UI, true}));
            Rect sl = {q.x, q.y + ui.px(16), q.w, ui.px(20)};
            ui.slider(sl, k * 125, Hit::APP, app_ctrl(WIN_REVELA, C_ISL + 0));
            isl_r_[0] = sl;
        }
    }
    auto slider = [&](const char* label, float v, float lo, float hi, int k, const char* unit, int dec) {
        Rect q = place(ui.px(40));
        if (visible(q)) param_row(ui, q, label, v, lo, hi, C_ISL + k, unit, dec);
    };
    // dois controles lado a lado numa celula (imagem sobre imagem)
    auto pair = [&](const char* l1, float v1, float lo1, float hi1, int k1, const char* u1, int d1, const char* l2, float v2, float lo2, float hi2, int k2, const char* u2, int d2) {
        Rect q = place(ui.px(40));
        if (!visible(q)) return;
        int32_t hw = (q.w - ui.px(12)) / 2;
        param_row(ui, {q.x, q.y, hw, q.h}, l1, v1, lo1, hi1, C_ISL + k1, u1, d1);
        param_row(ui, {q.x + hw + ui.px(12), q.y, hw, q.h}, l2, v2, lo2, hi2, C_ISL + k2, u2, d2);
    };
    if (c->track == revela::V2) {
        pair("Opacidade", c->opacity * 100, 0, 100, 5, "%", 0, "Tamanho", c->scale * 100, 15, 100, 6, "%", 0);
        pair("Posição X", c->px, -1, 1, 7, "", 2, "Posição Y", c->py, -1, 1, 8, "", 2);
    }
    if (s.has_audio || !revela::is_video_track(c->track)) {    // controles de audio so quando ha audio
        slider("Volume", c->volume * 100.0f, 0, 200, 1, "%", 0);
        slider("Entrada suave (áudio)", c->fade_in / static_cast<float>(fps()), 0, 3, 2, " s", 1);
        slider("Saída suave (áudio)", c->fade_out / static_cast<float>(fps()), 0, 3, 3, " s", 1);
    }
    if (revela::is_video_track(c->track)) {
        // transicao: rotulo + chips (quantas linhas a largura pedir)
        int32_t rows = 1, x = 0;
        for (int k = 0; k < revela::TR_COUNT; ++k) {
            int32_t w = g.text_width(revela::tr_name(k), ui.font(Type::caption)) + ui.px(20);
            if (x + w > cw && x > 0) { ++rows; x = 0; }
            x += w + ui.px(4);
        }
        Rect q = place(ui.px(18) + rows * ui.px(28));
        if (visible(q)) {
            g.text(q.x, q.y, c->track == revela::V1 ? "Transição de entrada" : "Entrada e saída", rgba(200, 200, 208), ui.font(Type::caption));
            int32_t cx = q.x, cy = q.y + ui.px(18);
            for (int k = 0; k < revela::TR_COUNT; ++k) {
                int32_t w = g.text_width(revela::tr_name(k), ui.font(Type::caption)) + ui.px(20);
                if (cx + w > q.right() && cx > q.x) { cx = q.x; cy += ui.px(28); }
                chip(ui, {cx, cy, w, ui.px(24)}, revela::tr_name(k), c->tr == k, C_TR + k);
                cx += w + ui.px(4);
            }
        }
        slider("Duração da transição", c->tr_len / static_cast<float>(fps()), 0, 3, 4, " s", 1);
    }
}

inline void RevelaApp::wheel_ui(Ui& ui, Rect r, const char* label, int wi) {
    Compositor& g = *ui.g;
    int gi = grade_target();
    revela::Grade gr = gi >= 0 ? clip_[gi].grade : revela::Grade{};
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
    Rect ms = {r.x, wr.bottom() + ui.px(10), r.w, ui.px(20)};
    wheel_m_r_[wi] = ms;
    float m = wi == 0 ? gr.lift_m / 0.4f + 0.5f : (wi == 1 ? gr.gamma_m - 0.5f : gr.gain_m - 0.5f);
    ui.slider(ms, static_cast<int32_t>(revela::clampf(m, 0, 1) * 1000), Hit::APP, app_ctrl(WIN_REVELA, C_WHEEL_M + wi));
}

inline void RevelaApp::render_color(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    int gi = grade_target();
    if (gi < 0) { g.text(r.x, r.y + ui.px(10), "Sem clipe de vídeo sob o cursor", rgba(150, 150, 160), ui.font(Type::body)); return; }
    int32_t prow = kstd::clamp_i32((r.h + ui.px(6)) / ui.px(46), 1, 3), pcols = (6 + prow - 1) / prow;
    int32_t sliders_w = kstd::min_i32(r.w * 50 / 100, pcols * ui.px(172));
    int32_t ww = (r.w - sliders_w - ui.px(40)) / 3;
    static constexpr const char* WN[3] = {"Lift (sombras)", "Gamma (meios-tons)", "Gain (realces)"};
    for (int i = 0; i < 3; ++i) wheel_ui(ui, {r.x + i * (ww + ui.px(10)), r.y, ww, r.h}, WN[i], i);
    revela::Grade gr = clip_[gi].grade;
    Rect sr = {r.right() - sliders_w, r.y, sliders_w, r.h};
    int32_t colw = (sliders_w - (pcols - 1) * ui.px(16)) / pcols;
    struct P { const char* n; float v, lo, hi; const char* u; int d; };
    const P ps[6] = {{"Exposição", gr.exposure, -3, 3, " EV", 2}, {"Temperatura", gr.temp, -1, 1, "", 2}, {"Matiz", gr.tint, -1, 1, "", 2},
                     {"Contraste", gr.contrast, 0.5f, 1.5f, "", 2}, {"Pivô", gr.pivot, 0.2f, 0.7f, "", 2}, {"Saturação", gr.sat, 0, 2, "", 2}};
    for (int i = 0; i < 6; ++i) {
        int col = i / prow, row = i % prow;
        param_row(ui, {sr.x + col * (colw + ui.px(16)), sr.y + row * ui.px(46), colw, ui.px(40)}, ps[i].n, ps[i].v, ps[i].lo, ps[i].hi, C_PARAM + i, ps[i].u, ps[i].d);
    }
}

inline void RevelaApp::render_film(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    int32_t lw = r.w * 46 / 100;
    int32_t cy = r.y;
    bool shortp = r.h < ui.px(200);
    if (shortp) {
        int32_t x = r.x;
        for (int i = 0; i < revela::STOCKS; ++i) {
            const char* nm = revela::stock(i).name;
            int32_t w = g.text_width(nm, ui.font(Type::caption)) + ui.px(26);
            if (x + w > r.x + lw && x > r.x) { x = r.x; cy += ui.px(30); }
            chip(ui, {x, cy, w, ui.px(26)}, nm, film_.stock == i, C_STOCK + i);
            x += w + ui.px(6);
        }
        cy += ui.px(32);
        if (cy + ui.px(20) <= r.bottom()) g.text(r.x, cy, revela::stock(film_.stock).desc, rgba(150, 150, 160), ui.font(Type::caption), lw);
    }
    for (int i = 0; i < revela::STOCKS && !shortp; ++i) {
        const revela::Stock& s = revela::stock(i);
        Rect c = {r.x, cy, lw, ui.px(33)};
        if (c.bottom() > r.bottom() - ui.px(34)) break;
        bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_REVELA, C_STOCK + i));
        bool on = film_.stock == i;
        g.fill_round(c, ui.px(8), on ? with_alpha(t.accent, 70) : (hv ? rgba(255, 255, 255, 20) : rgba(255, 255, 255, 8)));
        if (on) g.stroke_round(c, ui.px(8), t.accent, 1.5f);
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
    if (shortp && pr.y < cy + ui.px(18)) pr.y = r.bottom() + ui.px(400);   // sem espaco: fica so no modo alto
    g.text(pr.x, g.vcenter(pr, ui.font(Type::body)), "Cópia em positivo (desligado: varredura do negativo)", rgba(210, 210, 218), ui.font(Type::caption), lw - ui.px(60));
    ui.toggle({pr.right() - ui.px(44), pr.y, ui.px(44), pr.h}, film_.print, Hit::APP, app_ctrl(WIN_REVELA, C_PRINT), "Cópia em positivo");
    Rect pa = {r.x + lw + ui.px(24), r.y, r.w - lw - ui.px(24), r.h};
    int32_t prow = kstd::clamp_i32((r.h + ui.px(4)) / ui.px(44), 1, 4), pcols = (8 + prow - 1) / prow;
    int32_t colw = (pa.w - (pcols - 1) * ui.px(16)) / pcols;
    struct P { const char* n; float v, lo, hi; };
    const P ps[8] = {{"Intensidade", film_.amount, 0, 1}, {"Halação", film_.halation, 0, 1}, {"Bloom", film_.bloom, 0, 1}, {"Grão", film_.grain, 0, 1},
                     {"Tamanho do grão", film_.grain_size, 1, 4}, {"Vinheta", film_.vignette, 0, 1}, {"Trepidação do quadro", film_.weave, 0, 1}, {"Respiração", film_.breath, 0, 1}};
    for (int i = 0; i < 8; ++i) {
        int col = i / prow, row = i % prow;
        param_row(ui, {pa.x + col * (colw + ui.px(16)), pa.y + row * ui.px(44), colw, ui.px(40)}, ps[i].n, ps[i].v, ps[i].lo, ps[i].hi, C_FPARAM + i, i == 4 ? " px" : "", i == 4 ? 1 : 2);
    }
    if (pa.y + ui.px(182) + ui.px(30) <= r.bottom()) g.text_wrapped({pa.x, pa.y + ui.px(182), pa.w, ui.px(40)},
                   "Modelo físico simplificado (negativo → cópia, acoplamento entre camadas, halação, grão). Perfis ajustados a olho: não são medições de filmes comerciais.",
                   rgba(120, 120, 130), ui.font(Font{10, Weight::REGULAR, false}));
}

inline void RevelaApp::render_export(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    int32_t lw = r.w * 58 / 100;
    struct Row { const char* label; int n; int32_t ctrl; int sel; };
    static constexpr const char* FMT[4] = {"MP4 (H.264 + FLAC)", "GVQ sem perdas", "WAV (só áudio)", "FLAC (só áudio)"};
    static constexpr const char* FPSN[3] = {"24 qps", "25 qps", "30 qps"};
    bool audio_only = fmt_ == F_WAV || fmt_ == F_FLAC;
    int32_t y = r.y;
    int32_t rowh = kstd::clamp_i32(r.h / 4, ui.px(27), ui.px(34)), chiph = rowh - ui.px(5);
    auto row = [&](const char* label, int n, int32_t ctrl, int sel, auto name_of, bool enabled) {
        g.text(r.x, y + (chiph - ui.px(13)) / 2, label, enabled ? rgba(200, 200, 208) : rgba(110, 110, 118), ui.font(Type::caption));
        int32_t x = r.x + ui.px(96);
        for (int i = 0; i < n; ++i) {
            const char* l = name_of(i);
            int32_t w = g.text_width(l, ui.font(Type::caption)) + ui.px(22);
            if (x + w > r.x + lw) break;
            if (enabled) chip(ui, {x, y, w, chiph}, l, sel == i, ctrl + i);
            else { Rect cr = {x, y, w, chiph}; g.fill_round(cr, cr.h / 2, rgba(255, 255, 255, 6)); g.text_center(cr, l, rgba(100, 100, 108), ui.font(Type::caption)); }
            x += w + ui.px(6);
        }
        y += rowh;
    };
    row("Formato", 4, C_FMT, fmt_, [](int i) { return FMT[i]; }, true);
    row("Resolução", 4, C_RES, res_i_, [](int i) { return revela::RES[i].name; }, !audio_only);
    row("Qualidade", 3, C_QUAL, q_i_, [](int i) { return revela::QNAME[i]; }, fmt_ == F_MP4);
    row("Projeto", 3, C_FPS, fps_i_, [](int i) { return FPSN[i]; }, true);
    // resumo e acao
    Rect card = {r.x + lw + ui.px(16), r.y, r.w - lw - ui.px(16), kstd::min_i32(r.h, ui.px(170))};
    bool tight = card.h < ui.px(140);
    g.fill_round(card, ui.px(10), rgba(255, 255, 255, 10));
    g.stroke_round(card, ui.px(10), rgba(255, 255, 255, 20));
    char line[160] = "";
    int32_t W = revela::RES[res_i_].w, H = revela::RES[res_i_].h;
    if (fmt_ == F_GVQ) { W = kstd::min_i32(W, 854); H = kstd::min_i32(H, 480); }
    double secs = static_cast<double>(total_frames()) / fps();
    if (audio_only) kstd::strcpy_safe(line, fmt_ == F_WAV ? "Áudio 48 kHz estéreo, 16 bits (PCM)" : "Áudio 48 kHz estéreo, sem perdas (FLAC)", sizeof(line));
    else {
        kstd::cat_u64(line, static_cast<uint64_t>(W), sizeof(line)); kstd::strcat_safe(line, "×", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>(H), sizeof(line));
        kstd::strcat_safe(line, " · ", sizeof(line)); kstd::cat_u64(line, static_cast<uint64_t>(fps()), sizeof(line)); kstd::strcat_safe(line, " qps · ", sizeof(line));
        kstd::strcat_safe(line, fmt_ == F_MP4 ? "H.264 Baseline + áudio FLAC" : "quadros QOI sem perdas", sizeof(line));
    }
    g.text(card.x + ui.px(14), card.y + ui.px(12), line, rgba(240, 240, 244), ui.font(Type::body_bold), card.w - ui.px(28));
    // estimativa de tamanho (aproximada)
    double mb;
    if (fmt_ == F_WAV) mb = secs * 48000.0 * 4 / 1e6;
    else if (fmt_ == F_FLAC) mb = secs * 48000.0 * 4 * 0.55 / 1e6;
    else if (fmt_ == F_GVQ) mb = secs * fps() * W * H * 1.6 / 1e6;
    else mb = (secs * static_cast<double>(W) * H * fps() * (q_i_ == 0 ? 0.11 : q_i_ == 1 ? 0.06 : 0.035) / 8.0 + secs * 48000.0 * 4 * 0.55) / 1e6;
    char est[96] = "Duração ";
    char tc[24];
    timecode(total_frames(), tc, sizeof(tc));
    kstd::strcat_safe(est, tc, sizeof(est));
    kstd::strcat_safe(est, " · cerca de ", sizeof(est));
    fmt_num(est + kstd::strlen(est), sizeof(est) - kstd::strlen(est), static_cast<float>(mb), 1, " MB");
    g.text(card.x + ui.px(14), card.y + ui.px(34), est, rgba(160, 160, 170), ui.font(Type::caption), card.w - ui.px(28));
    if (!tight && !out_path_[0]) g.text_wrapped({card.x + ui.px(14), card.y + ui.px(54), card.w - ui.px(28), ui.px(44)},
                   fmt_ == F_MP4 ? "Toca em navegadores, VLC e celulares (perfil Baseline, sem quadros B). Áudio FLAC dentro do MP4: Chrome, Firefox, Safari e VLC."
                                 : fmt_ == F_GVQ ? "Formato do GiraOS: cada quadro em QOI, sem perdas. Limitado a 480p pela memória."
                                                 : "Mistura de todas as faixas de áudio (trilhas e áudio dos vídeos).",
                   rgba(130, 130, 140), ui.font(Type::caption));
    Rect eb = {card.x + ui.px(14), card.bottom() - ui.px(42), ui.px(140), ui.px(30)};
    if (job_) ui.button(eb, "Cancelar", Hit::APP, app_ctrl(WIN_REVELA, C_CANCEL), Ui::Btn::DANGER, gfont::ICON_CLOSE);
    else ui.button(eb, "Exportar", Hit::APP, app_ctrl(WIN_REVELA, C_EXPORT), Ui::Btn::PRIMARY, gfont::ICON_DOWNLOAD);
    if (eb.right() + ui.px(250) <= card.right()) {
        ui.button({eb.right() + ui.px(8), eb.y, ui.px(116), eb.h}, "LUT .cube", Hit::APP, app_ctrl(WIN_REVELA, C_EXP_LUT), Ui::Btn::SECONDARY, gfont::ICON_PALETTE);
        ui.button({eb.right() + ui.px(132), eb.y, ui.px(116), eb.h}, "Quadro PNG", Hit::APP, app_ctrl(WIN_REVELA, C_EXP_FRAME), Ui::Btn::SECONDARY, gfont::ICON_IMAGE);
    }
    if (out_path_[0]) {
        char m[160] = "Último: ";
        kstd::strcat_safe(m, out_path_, sizeof(m));
        g.text(card.x + ui.px(14), card.y + ui.px(54), m, rgba(150, 200, 150), ui.font(Type::caption), card.w - ui.px(28));
    }
}

