#pragma once
// GiraOS Elite v2.1 — efeitos e movimento para video (kernel/media/fx.hpp).
//
// Namespace vfx:: — transformacao com keyframes, modos de mistura (blend),
// chroma key, estabilizacao basica e titulos.
//
// Matematica documentada por funcao. Limites honestos:
//  * Blend modes sao algebra por pixel (Porter-Duff "source over" com
//    opacidade); nao ha aceleracao por GPU aqui — o caminho rapido e CPU.
//  * Chroma key e por distancia de cor, sem segmentacao por aprendizado:
//    cabelos finos, sombras coloridas e fundos irregulares vazam; o
//    parametro `smoothness` controla a borda, nao a resolve.
//  * Estabilizacao estima apenas TRANSLACAO (dx, dy) por casamento de
//    blocos; rotacao, zoom e rolling shutter nao sao corrigidos, e cenas
//    sem textura (ceu limpo) nao tem o que casar — a confianca devolvida
//    diz isso. Nao e um rastreador de camera.
//  * Titulos: este arquivo calcula geometria (quebra de linha, caixa,
//    fade). A rasterizacao de glifos e do compositor (gfont.hpp); nao ha
//    fonte embutida aqui. O avancamento de caractere e estimado (0.55em),
//    nao medido — o layout final pode diferir em alguns pixels.
#include "../../include/types.hpp"
#include "vmath.hpp"
#include "editor.hpp"
#include "color.hpp"

namespace vfx {

// ------------------------------------------------------------------ blend modes
enum class Blend : uint8_t { NORMAL = 0, MULTIPLY, SCREEN, OVERLAY, SOFT_LIGHT, ADD, DARKEN, LIGHTEN, DIFFERENCE };
// Mistura de um canal (b = base, t = topo, ambos 0..1), antes da opacidade.
// Referencia: formulas classicas de Porter-Duff / Photoshop (documentadas
// em https://www.w3.org/TR/compositing-1/ — blending em espaco sRGB, nao
// linear; o editor trabalha em sRGB 8 bits como o Revela).
inline float blend_channel(Blend mode, float b, float t) {
    switch (mode) {
        case Blend::MULTIPLY: return b * t;
        case Blend::SCREEN: return 1.0f - (1.0f - b) * (1.0f - t);
        case Blend::OVERLAY: return b < 0.5f ? 2.0f * b * t : 1.0f - 2.0f * (1.0f - b) * (1.0f - t);
        case Blend::SOFT_LIGHT: {
            // Pegtop (1998): D(b) = ((16b-12)b+4)b para b<=0.25, sqrt(b) caso contrario.
            float d = b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : vmath::sqrtf_(b);
            return t < 0.5f ? b - (1.0f - 2.0f * t) * b * (1.0f - b) : b + (2.0f * t - 1.0f) * (d - b);
        }
        case Blend::ADD: return b + t;
        case Blend::DARKEN: return b < t ? b : t;
        case Blend::LIGHTEN: return b > t ? b : t;
        case Blend::DIFFERENCE: return b > t ? b - t : t - b;
        case Blend::NORMAL:
        default: return t;
    }
}
// "Source over": cor misturada pelo modo, depois opacidade do topo.
// Pixels 0xAARRGGBB; o alfa de saida e o do topo se ele for opaco, senao
// mistura de alfas (o editor usa clipes opacos; alfa parcial so vem do
// chroma key / titulos).
inline uint32_t blend_pixel(uint32_t base, uint32_t top, Blend mode, int32_t opacity_milli) {
    float a = vmath::clampf(static_cast<float>(opacity_milli) / 1000.0f, 0.0f, 1.0f);
    float ta = static_cast<float>((top >> 24) & 0xFFu) / 255.0f;
    a *= ta;
    if (a <= 0.0f) return base;
    uint32_t r = 0, g = 0, b = 0;
    uint32_t ch[3] = {0, 0, 0};
    for (int c = 0; c < 3; ++c) {
        int shift = 16 - 8 * c;  // R=16, G=8, B=0 (0xAARRGGBB)
        float bv = static_cast<float>((base >> shift) & 0xFFu) / 255.0f;
        float tv = static_cast<float>((top >> shift) & 0xFFu) / 255.0f;
        float m = blend_channel(mode, bv, tv);
        ch[c] = static_cast<uint32_t>(vmath::clampf(bv + (m - bv) * a, 0.0f, 1.0f) * 255.0f + 0.5f);
    }
    r = ch[0]; g = ch[1]; b = ch[2];
    uint32_t ba = (base >> 24) & 0xFFu;
    uint32_t oa = static_cast<uint32_t>(vmath::clampf(static_cast<float>(ba) / 255.0f + a * (1.0f - static_cast<float>(ba) / 255.0f), 0.0f, 1.0f) * 255.0f + 0.5f);
    return (oa << 24) | (r << 16) | (g << 8) | b;
}

// ------------------------------------------------------------------ transformacao (movimento)
struct TransformValue {
    float x = 0, y = 0;      // deslocamento em pixels (relativo ao centro)
    float scale = 1.0f;      // 1 = tamanho original
    float rot_deg = 0;       // graus, sentido horario
};
struct Transform {
    veditor::KeyTrack x, y, scale, rot;  // valores em milesimos
    Transform() {
        scale.default_milli = 1000;
    }
    TransformValue eval(int64_t frame) const {
        TransformValue v;
        v.x = x.eval(frame);
        v.y = y.eval(frame);
        v.scale = scale.eval(frame);
        v.rot_deg = rot.eval(frame);
        return v;
    }
};
// Amostra bilinear de um canal RGBA8888 (coordenadas em pixels; fora = borda).
inline uint32_t sample_bilinear(const uint32_t* src, int32_t w, int32_t h, float fx, float fy) {
    if (!src || w <= 0 || h <= 0) return 0xFF000000u;
    fx = vmath::clampf(fx, 0.0f, static_cast<float>(w - 1));
    fy = vmath::clampf(fy, 0.0f, static_cast<float>(h - 1));
    int32_t x0 = static_cast<int32_t>(fx), y0 = static_cast<int32_t>(fy);
    int32_t x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
    float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
    uint32_t out = 0xFF000000u;
    for (int c = 0; c < 4; ++c) {
        int shift = 24 - 8 * c;  // A=24, R=16, G=8, B=0
        auto at = [&](int32_t xx, int32_t yy) -> float {
            return static_cast<float>((src[static_cast<size_t>(yy) * static_cast<size_t>(w) + static_cast<size_t>(xx)] >> shift) & 0xFFu);
        };
        float v = vmath::lerpf(vmath::lerpf(at(x0, y0), at(x1, y0), tx),
                               vmath::lerpf(at(x0, y1), at(x1, y1), tx), ty);
        out |= (static_cast<uint32_t>(vmath::clampf(v, 0.0f, 255.0f) + 0.5f) << shift);
    }
    return out;
}
// Aplica posicao/escala/rotacao: para cada pixel de destino, mapeia de volta
// para a origem (rotacao inversa + escala inversa + translacao), com
// amostragem bilinear. O centro de rotacao/escala e o centro do quadro de
// destino. `opacity_milli` mistura o resultado com o destino existente
// (modo NORMAL). Retorna false se os buffers forem invalidos.
inline bool transform_blit(const uint32_t* src, int32_t sw, int32_t sh,
                           uint32_t* dst, int32_t dw, int32_t dh,
                           const TransformValue& tv, int32_t opacity_milli) {
    if (!src || !dst || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
    float scale = tv.scale <= 0.001f ? 0.001f : tv.scale;
    float rad = tv.rot_deg * 3.14159265358979323846f / 180.0f;
    float cs = vmath::cosf_(rad), sn = vmath::sinf_(rad);
    float cxd = static_cast<float>(dw) / 2.0f, cyd = static_cast<float>(dh) / 2.0f;
    float cxs = static_cast<float>(sw) / 2.0f, cys = static_cast<float>(sh) / 2.0f;
    for (int32_t y = 0; y < dh; ++y) {
        for (int32_t x = 0; x < dw; ++x) {
            // Destino -> origem: tira a translacao, desfaz a rotacao, desfaz a escala.
            float dx = (static_cast<float>(x) + 0.5f - cxd - tv.x) / scale;
            float dy = (static_cast<float>(y) + 0.5f - cyd - tv.y) / scale;
            float sx = cs * dx + sn * dy + cxs - 0.5f;
            float sy = -sn * dx + cs * dy + cys - 0.5f;
            if (sx < 0 || sy < 0 || sx > sw - 1 || sy > sh - 1) continue;
            uint32_t px = sample_bilinear(src, sw, sh, sx, sy);
            dst[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)] =
                blend_pixel(dst[static_cast<size_t>(y) * static_cast<size_t>(dw) + static_cast<size_t>(x)], px,
                            Blend::NORMAL, opacity_milli);
        }
    }
    return true;
}

// ------------------------------------------------------------------ chroma key
struct ChromaKey {
    vcolor::Rgb key = {0.0f, 1.0f, 0.0f};  // verde puro por padrao
    float similarity = 0.35f;   // distancia maxima (0..1) considerada "fundo"
    float smoothness = 0.15f;   // largura da borda suave
    float spill = 0.5f;         // 0..1: quanto do verde vazado remover
};
// Distancia euclidiana em RGB (0..sqrt(3)) normalizada para 0..1.
// Alfa 0 = fundo (some), 1 = assunto (fica). Borda suave entre
// (similarity - smoothness) e similarity.
inline float key_alpha(const vcolor::Rgb& px, const ChromaKey& k) {
    float dr = px.r - k.key.r, dg = px.g - k.key.g, db = px.b - k.key.b;
    float d = vmath::sqrtf_(dr * dr + dg * dg + db * db) / 1.7320508f;
    float lo = k.similarity - k.smoothness;
    if (lo < 0) lo = 0;
    if (d <= lo) return 0.0f;
    if (d >= k.similarity) return 1.0f;
    float t = (d - lo) / (k.similarity - lo);
    return t * t * (3.0f - 2.0f * t);  // smoothstep
}
// Supressao de vazamento ("spill"): reduz o canal da chave em proporcao
// ao quanto ele excede os outros dois (verde refletido na pele/cabelo).
inline vcolor::Rgb spill_suppress(const vcolor::Rgb& px, const ChromaKey& k, float alpha) {
    if (k.spill <= 0.001f || alpha >= 0.999f) return px;
    vcolor::Rgb o = px;
    float spill_amt = k.spill * (1.0f - alpha);
    if (k.key.g >= k.key.r && k.key.g >= k.key.b) {
        float mx = px.r > px.b ? px.r : px.b;
        if (o.g > mx) o.g = vmath::lerpf(o.g, mx, spill_amt);
    } else if (k.key.b >= k.key.r && k.key.b >= k.key.g) {
        float mx = px.r > px.g ? px.r : px.g;
        if (o.b > mx) o.b = vmath::lerpf(o.b, mx, spill_amt);
    } else {
        float mx = px.g > px.b ? px.g : px.b;
        if (o.r > mx) o.r = vmath::lerpf(o.r, mx, spill_amt);
    }
    return o;
}

// ------------------------------------------------------------------ estabilizacao (translacao)
// Estima o deslocamento (dx, dy) inteiro do quadro `cur` em relacao a `prev`
// por casamento de blocos na luminancia: grade de blocos 8x8 a cada 8 pixels,
// busca em +-max_shift, custo = soma das diferencas absolutas (SAD).
// Devolve tambem `confidence` 0..1: 1 = casamento perfeito, ~0 = sem
// textura ou cena mudou demais (corte). O chamador suaviza a trajetoria
// (media movel) e aplica o inverso do deslocamento — ver render.hpp, que
// documenta que so a translacao e corrigida.
inline bool estimate_shift(const uint32_t* prev, const uint32_t* cur, int32_t w, int32_t h,
                           int32_t max_shift, int32_t& dx_out, int32_t& dy_out, float& confidence) {
    dx_out = 0; dy_out = 0; confidence = 0;
    if (!prev || !cur || w < 16 || h < 16 || max_shift < 0) return false;
    auto luma_at = [](const uint32_t* img, int32_t ww, int32_t x, int32_t y) -> float {
        uint32_t px = img[static_cast<size_t>(y) * static_cast<size_t>(ww) + static_cast<size_t>(x)];
        return 0.2126f * static_cast<float>(px & 0xFFu) + 0.7152f * static_cast<float>((px >> 8) & 0xFFu) +
               0.0722f * static_cast<float>((px >> 16) & 0xFFu);
    };
    // A grade precisa de ao menos um bloco 8x8 com margem para o deslocamento.
    if (w < 16 + 2 * max_shift || h < 16 + 2 * max_shift) return false;
    // Custo do deslocamento zero (referencia) e melhor custo.
    auto sad = [&](int32_t dx, int32_t dy) -> double {
        double s = 0;
        int64_t n = 0;
        for (int32_t by = 8; by + 8 < h - 8; by += 8) {
            for (int32_t bx = 8; bx + 8 < w - 8; bx += 8) {
                for (int32_t y = 0; y < 8; y += 2) {
                    for (int32_t x = 0; x < 8; x += 2) {
                        int32_t cx = bx + x + dx, cy = by + y + dy;
                        if (cx < 0 || cy < 0 || cx >= w || cy >= h) continue;
                        float d = luma_at(prev, w, bx + x, by + y) - luma_at(cur, w, cx, cy);
                        s += d < 0 ? -d : d;
                        ++n;
                    }
                }
            }
        }
        return n ? s / static_cast<double>(n) : 1e9;
    };
    double best = sad(0, 0);
    int32_t bdx = 0, bdy = 0;
    for (int32_t dy = -max_shift; dy <= max_shift; ++dy) {
        for (int32_t dx = -max_shift; dx <= max_shift; ++dx) {
            if (dx == 0 && dy == 0) continue;
            double c = sad(dx, dy);
            if (c < best) { best = c; bdx = dx; bdy = dy; }
        }
    }
    // Confianca: quanto o melhor casamento melhora sobre o deslocamento
    // zero, normalizado. Se nem o zero casa (cena mudou), confianca ~0.
    double zero = sad(0, 0);
    float conf = zero > 1e-6 ? static_cast<float>(1.0 - best / (zero + 1e-6)) : 0.0f;
    if (conf < 0) conf = 0;
    if (conf > 1) conf = 1;
    // Sem textura: SAD zero em todo lugar -> nao ha informacao.
    if (zero < 0.5 && best < 0.5) conf = 0;
    dx_out = bdx; dy_out = bdy; confidence = conf;
    return true;
}
// Media movel centrada da trajetoria (suaviza o tremor sem atrasar o
// movimento intencional lento). `window` impar; bordas usam menos amostras.
inline void smooth_path(const int32_t* in_x, const int32_t* in_y, int n, int window,
                        int32_t* out_x, int32_t* out_y) {
    if (!in_x || !in_y || !out_x || !out_y || n <= 0) return;
    if (window < 1) window = 1;
    int half = window / 2;
    for (int i = 0; i < n; ++i) {
        int64_t sx = 0, sy = 0, cnt = 0;
        for (int k = i - half; k <= i + half; ++k) {
            if (k < 0 || k >= n) continue;
            sx += in_x[k]; sy += in_y[k]; ++cnt;
        }
        out_x[i] = static_cast<int32_t>(sx / cnt);
        out_y[i] = static_cast<int32_t>(sy / cnt);
    }
}

// ------------------------------------------------------------------ titulos
struct TitleStyle {
    int32_t font_size = 48;     // px (altura da linha ~1.2x)
    uint32_t color = 0xFFFFFFFF;
    uint32_t bg_color = 0x00000000;  // 0 = sem fundo (alfa 0)
    int32_t align = 1;          // 0 esquerda, 1 centro, 2 direita
    int32_t pos_x = 50;         // % da largura (centro do titulo)
    int32_t pos_y = 85;         // % da altura (base do titulo)
    int32_t outline = 0;        // px de contorno (0 = sem)
};
struct TitleBox {
    int32_t x = 0, y = 0, w = 0, h = 0;
    int32_t lines = 0;
};
// Quebra de linha por palavras, com largura maxima estimada em caracteres:
// avancamento medio 0.55em por caractere (estimativa — ver o cabecalho).
// `lines` recebe ate max_lines linhas; devolve quantas couberam.
inline int title_wrap(const char* text, int32_t max_chars, char lines[][64], int max_lines) {
    if (!text || max_chars <= 0 || !lines || max_lines <= 0) return 0;
    int nlines = 0;
    const char* p = text;
    while (*p && nlines < max_lines) {
        while (*p == ' ') ++p;
        if (!*p) break;
        // Mede a linha: cabem ate max_chars, quebrando na ultima palavra.
        int len = 0, last_space = -1, last_space_len = 0;
        const char* q = p;
        while (*q && len < max_chars) {
            if (*q == '\n') break;
            if (*q == ' ') { last_space = len; last_space_len = len; }
            ++q; ++len;
        }
        int take = len;
        if (*q && *q != '\n' && last_space > 0) take = last_space;
        if (take <= 0) take = len > 0 ? len : 1;
        if (take > 63) take = 63;
        int k = 0;
        for (int i = 0; i < take && p[i]; ++i) lines[nlines][k++] = p[i];
        lines[nlines][k] = 0;
        ++nlines;
        p += take;
        if (*p == '\n') ++p;
        (void)last_space_len;
    }
    return nlines;
}
// Caixa do titulo no quadro (largura = linha mais longa * 0.55em).
inline TitleBox title_box(int32_t frame_w, int32_t frame_h, const TitleStyle& st,
                          const char lines[][64], int nlines) {
    TitleBox b;
    if (frame_w <= 0 || frame_h <= 0 || nlines <= 0) return b;
    int max_len = 0;
    for (int i = 0; i < nlines; ++i) {
        int l = static_cast<int>(kstd::strlen(lines[i]));
        if (l > max_len) max_len = l;
    }
    int32_t char_w = (st.font_size * 55) / 100;
    if (char_w < 1) char_w = 1;
    b.w = max_len * char_w;
    b.h = nlines * (st.font_size * 12 / 10);
    b.lines = nlines;
    int32_t cx = frame_w * st.pos_x / 100;
    if (st.align == 0) b.x = cx;
    else if (st.align == 2) b.x = cx - b.w;
    else b.x = cx - b.w / 2;
    b.y = frame_h * st.pos_y / 100 - b.h;
    if (b.x < 0) b.x = 0;
    if (b.y < 0) b.y = 0;
    return b;
}
// Opacidade do titulo no quadro `frame` (0..total): fade-in, sustentacao,
// fade-out. Fora do intervalo: 0.
inline float title_fade(int64_t frame, int64_t total, int64_t fade_in, int64_t fade_out) {
    if (frame < 0 || frame >= total || total <= 0) return 0.0f;
    float f = 1.0f;
    if (fade_in > 0 && frame < fade_in) f = static_cast<float>(frame) / static_cast<float>(fade_in);
    if (fade_out > 0 && frame > total - fade_out)
        f = static_cast<float>(total - frame) / static_cast<float>(fade_out);
    return vmath::clampf(f, 0.0f, 1.0f);
}

} // namespace vfx
