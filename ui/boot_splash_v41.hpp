#pragma once
// GiraOS Elite v4.1 — Tela de Abertura Animada (Boot Splash) 100% freestanding.
// 6 etapas reais do boot (Firmware -> Memoria -> Disco -> Hardware -> Seguranca -> Interface),
// logotipo autoral Cata-vento de 4 pas girando suavemente (ponto fixo, zero libc, sem mola),
// transicoes leves de 100-240 ms (cubic ease-out) e zero texto de depuracao.

#include "../include/types.hpp"

namespace boot_splash_v41 {

enum class BootStage : uint8_t {
    Firmware  = 0,
    Memory    = 1,
    Disk      = 2,
    Hardware  = 3,
    Security  = 4,
    Interface = 5,
    Count     = 6
};

struct StageInfo {
    const char* label_ptbr;
    uint16_t    target_progress_q12; // 0..4096
};

// Rotulos limpos em pt-BR (zero texto de depuracao / zero hex / zero logs tecnicos).
static constexpr StageInfo STAGES[6] = {
    {"Iniciando firmware",        682u},
    {"Verificando memória",      1365u},
    {"Preparando armazenamento", 2048u},
    {"Configurando dispositivos",2730u},
    {"Validando segurança",      3413u},
    {"Carregando interface",     4096u},
};

// Paleta autoral Cata-vento das 4 pas (0xAARRGGBB).
static constexpr uint32_t BLADE_COLORS[4] = {
    0xFF3E63DDu, // Pa 0: Indigo Cata-vento
    0xFFE5981Cu, // Pa 1: Ambar Sol
    0xFF2EB872u, // Pa 2: Esmeralda
    0xFF844AD6u, // Pa 3: Violeta
};

struct SplashTheme {
    uint32_t bg_top      = 0xFF0C0E14u;
    uint32_t bg_bottom   = 0xFF141824u;
    uint32_t track_bg    = 0xFF252A38u;
    uint32_t track_fill  = 0xFF3E63DDu;
    uint32_t hub_color   = 0xFFF2F4F8u;
    uint32_t text_color  = 0xFFE6EAF2u;
};

namespace detail {

// Quarto de seno em ponto fixo Q15 (65 entradas para angulos 0..64 -> 0..90 graus).
static constexpr int16_t SIN_Q15_QUARTER[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

// Angulo em [0..255] -> seno Q15 em [-32767..32767].
inline int32_t sin_q15(uint32_t angle256) {
    const uint32_t a = angle256 & 255u;
    if (a < 64u)  return  SIN_Q15_QUARTER[a];
    if (a < 128u) return  SIN_Q15_QUARTER[128u - a];
    if (a < 192u) return -SIN_Q15_QUARTER[a - 128u];
    return -SIN_Q15_QUARTER[256u - a];
}

inline int32_t cos_q15(uint32_t angle256) {
    return sin_q15((angle256 + 64u) & 255u);
}

// Curva cubic ease-out em Q16 (0..65536), estritamente monotonica, zero overshoot/mola.
inline uint32_t cubic_ease_out_q16(uint32_t elapsed_ms, uint32_t duration_ms) {
    if (duration_ms == 0u || elapsed_ms >= duration_ms) return 65536u;
    const uint64_t inv = ((static_cast<uint64_t>(duration_ms - elapsed_ms) << 16) / duration_ms);
    const uint64_t inv2 = (inv * inv) >> 16;
    const uint64_t inv3 = (inv2 * inv) >> 16;
    return static_cast<uint32_t>(65536u - inv3);
}

inline uint32_t blend_argb(uint32_t dst, uint32_t src, uint32_t a) {
    if (a >= 255u) return src | 0xFF000000u;
    if (a == 0u) return dst;
    const uint32_t ia = 255u - a;
    const uint32_t rb = (src & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * ia + 0x00800080u;
    const uint32_t g  = (src & 0x0000FF00u) * a + (dst & 0x0000FF00u) * ia + 0x00008000u;
    const uint32_t rb2 = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    const uint32_t g2  = ((g  + ((g  >> 8) & 0x0000FF00u)) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb2 | g2;
}

inline void fill_rect(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                      int32_t x, int32_t y, int32_t rw, int32_t rh, uint32_t argb, uint32_t alpha) {
    if (!fb || rw <= 0 || rh <= 0 || alpha == 0u) return;
    const int32_t x0 = kstd::max_i32(0, x);
    const int32_t y0 = kstd::max_i32(0, y);
    const int32_t x1 = kstd::min_i32(w, x + rw);
    const int32_t y1 = kstd::min_i32(h, y + rh);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
        if (alpha >= 255u) {
            const uint32_t solid = argb | 0xFF000000u;
            for (int32_t px = x0; px < x1; ++px) row[px] = solid;
        } else {
            for (int32_t px = x0; px < x1; ++px) row[px] = blend_argb(row[px], argb, alpha);
        }
    }
}

inline int64_t edge_fn(int32_t ax, int32_t ay, int32_t bx, int32_t by, int32_t px, int32_t py) {
    return static_cast<int64_t>(px - ax) * static_cast<int64_t>(by - ay) -
           static_cast<int64_t>(py - ay) * static_cast<int64_t>(bx - ax);
}

// Rasterizador inteiro de triangulo convexo (para cada pa do cata-vento).
inline void fill_triangle(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                          int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                          uint32_t argb, uint32_t alpha) {
    if (!fb || alpha == 0u) return;
    int32_t minx = kstd::max_i32(0, kstd::min_i32(x0, kstd::min_i32(x1, x2)));
    int32_t maxx = kstd::min_i32(w - 1, kstd::max_i32(x0, kstd::max_i32(x1, x2)));
    int32_t miny = kstd::max_i32(0, kstd::min_i32(y0, kstd::min_i32(y1, y2)));
    int32_t maxy = kstd::min_i32(h - 1, kstd::max_i32(y0, kstd::max_i32(y1, y2)));
    if (minx > maxx || miny > maxy) return;

    const int64_t area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (area == 0) return;

    for (int32_t py = miny; py <= maxy; ++py) {
        uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
        for (int32_t px = minx; px <= maxx; ++px) {
            const int64_t e0 = edge_fn(x0, y0, x1, y1, px, py);
            const int64_t e1 = edge_fn(x1, y1, x2, y2, px, py);
            const int64_t e2 = edge_fn(x2, y2, x0, y0, px, py);
            const bool inside = (area > 0) ? (e0 >= 0 && e1 >= 0 && e2 >= 0)
                                           : (e0 <= 0 && e1 <= 0 && e2 <= 0);
            if (inside) {
                row[px] = (alpha >= 255u) ? (argb | 0xFF000000u) : blend_argb(row[px], argb, alpha);
            }
        }
    }
}

inline void fill_disc(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                      int32_t cx, int32_t cy, int32_t r, uint32_t argb, uint32_t alpha) {
    if (!fb || r <= 0 || alpha == 0u) return;
    const int32_t x0 = kstd::max_i32(0, cx - r);
    const int32_t x1 = kstd::min_i32(w - 1, cx + r);
    const int32_t y0 = kstd::max_i32(0, cy - r);
    const int32_t y1 = kstd::min_i32(h - 1, cy + r);
    const int32_t r2 = r * r;
    for (int32_t py = y0; py <= y1; ++py) {
        const int32_t dy = py - cy;
        uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
        for (int32_t px = x0; px <= x1; ++px) {
            const int32_t dx = px - cx;
            if (dx * dx + dy * dy <= r2) {
                row[px] = (alpha >= 255u) ? (argb | 0xFF000000u) : blend_argb(row[px], argb, alpha);
            }
        }
    }
}

} // namespace detail

class BootSplash {
public:
    static constexpr uint32_t MIN_TRANSITION_MS = 100u;
    static constexpr uint32_t MAX_TRANSITION_MS = 240u;

    BootSplash(uint32_t transition_ms = 180u, uint32_t fade_in_ms = 200u) {
        reset(transition_ms, fade_in_ms);
    }

    void reset(uint32_t transition_ms = 180u, uint32_t fade_in_ms = 200u) {
        transition_ms_ = clamp_u32(transition_ms, MIN_TRANSITION_MS, MAX_TRANSITION_MS);
        fade_in_ms_    = clamp_u32(fade_in_ms, MIN_TRANSITION_MS, MAX_TRANSITION_MS);
        stage_         = BootStage::Firmware;
        prog_start_q12_ = 0u;
        prog_curr_q12_  = 0u;
        prog_target_q12_ = STAGES[0].target_progress_q12;
        stage_elapsed_ms_ = 0u;
        total_elapsed_ms_ = 0u;
        angle_q8_         = 0u; // 0..(256<<8)-1
        fade_alpha_       = 0u;
        finished_         = false;
    }

    void set_stage(BootStage next_stage) {
        const uint8_t idx = static_cast<uint8_t>(next_stage);
        if (idx >= static_cast<uint8_t>(BootStage::Count)) return;
        stage_ = next_stage;
        prog_start_q12_  = prog_curr_q12_;
        prog_target_q12_ = STAGES[idx].target_progress_q12;
        stage_elapsed_ms_ = 0u;
    }

    bool advance_stage() {
        const uint8_t idx = static_cast<uint8_t>(stage_);
        if (idx + 1u >= static_cast<uint8_t>(BootStage::Count)) {
            finished_ = (prog_curr_q12_ >= 4096u);
            return false;
        }
        set_stage(static_cast<BootStage>(idx + 1u));
        return true;
    }

    // Atualiza animacao com delta_ms (leve para i3-5005U, inteiros puros, sem mola).
    void tick(uint32_t delta_ms) {
        // Limita salto brusco de frame para manter movimento fluido.
        const uint32_t dt = (delta_ms > 100u) ? 100u : delta_ms;
        total_elapsed_ms_ += dt;
        stage_elapsed_ms_ += dt;

        // Rotacao suave e continua do cata-vento: ~0.45 voltas/segundo (~115 unidades/s em 256).
        // Em Q8: (dt * 29440) / 1000 ~ 29.44 por ms.
        angle_q8_ = (angle_q8_ + dt * 29u) & 0xFFFFu;

        // Fade-in suave (cubic ease-out 100-240 ms)
        const uint32_t fade_q16 = detail::cubic_ease_out_q16(total_elapsed_ms_, fade_in_ms_);
        fade_alpha_ = static_cast<uint32_t>((fade_q16 * 255u) >> 16);

        // Interpolacao suave da barra de progresso (cubic ease-out sem overshoot)
        const uint32_t ease_q16 = detail::cubic_ease_out_q16(stage_elapsed_ms_, transition_ms_);
        const int32_t diff = static_cast<int32_t>(prog_target_q12_) - static_cast<int32_t>(prog_start_q12_);
        const int32_t cur = static_cast<int32_t>(prog_start_q12_) +
                            static_cast<int32_t>((static_cast<int64_t>(diff) * static_cast<int64_t>(ease_q16)) >> 16);
        prog_curr_q12_ = static_cast<uint16_t>(kstd::clamp_i32(cur, 0, 4096));

        if (stage_ == BootStage::Interface && prog_curr_q12_ >= 4096u) {
            finished_ = true;
        }
    }

    BootStage current_stage() const { return stage_; }
    const char* current_label() const { return STAGES[static_cast<uint8_t>(stage_)].label_ptbr; }
    uint16_t progress_q12() const { return prog_curr_q12_; }
    uint8_t progress_percent() const { return static_cast<uint8_t>((static_cast<uint32_t>(prog_curr_q12_) * 100u) / 4096u); }
    uint32_t angle_256() const { return (angle_q8_ >> 8) & 255u; }
    uint32_t fade_alpha() const { return fade_alpha_; }
    uint32_t transition_duration_ms() const { return transition_ms_; }
    bool is_complete() const { return finished_; }

    // Renderiza a tela de abertura em buffer ARGB uint32_t* (suporta 1366x768 e 1920x1080).
    void render(uint32_t* fb, int32_t w, int32_t h, int32_t stride_px = 0,
                const SplashTheme& theme = SplashTheme{}) const {
        if (!fb || w <= 0 || h <= 0) return;
        const int32_t stride = (stride_px > 0) ? stride_px : w;

        // Fundo limpo em gradiente vertical sutil (calculado por linha: custo minimo na i3-5005U).
        for (int32_t py = 0; py < h; ++py) {
            const uint32_t t = (h > 1) ? static_cast<uint32_t>((py * 255) / (h - 1)) : 0u;
            const uint32_t row_col = detail::blend_argb(theme.bg_top, theme.bg_bottom, t);
            uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
            for (int32_t px = 0; px < w; ++px) row[px] = row_col;
        }

        const int32_t cx = w / 2;
        const int32_t cy = (h * 44) / 100;
        const int32_t radius = kstd::clamp_i32(h / 12, 48, 84);
        const uint32_t base_angle = angle_256();

        // Logotipo autoral Cata-vento: 4 pas triangulares simetricas a 90 graus.
        for (uint32_t b = 0; b < 4u; ++b) {
            const uint32_t a0 = (base_angle + b * 64u) & 255u;
            const uint32_t a1 = (a0 + 36u) & 255u; // abertura angular da pa
            const uint32_t a2 = (a0 + 18u) & 255u; // dobra interna

            const int32_t p1x = cx + ((radius * detail::cos_q15(a0)) >> 15);
            const int32_t p1y = cy + ((radius * detail::sin_q15(a0)) >> 15);
            const int32_t p2x = cx + ((((radius * 72) / 100) * detail::cos_q15(a1)) >> 15);
            const int32_t p2y = cy + ((((radius * 72) / 100) * detail::sin_q15(a1)) >> 15);
            const int32_t midx = cx + ((((radius * 26) / 100) * detail::cos_q15(a2)) >> 15);
            const int32_t midy = cy + ((((radius * 26) / 100) * detail::sin_q15(a2)) >> 15);

            // Pa principal + faceta de sombra sutil
            detail::fill_triangle(fb, stride, w, h, cx, cy, p1x, p1y, p2x, p2y, BLADE_COLORS[b], fade_alpha_);
            const uint32_t shade = detail::blend_argb(BLADE_COLORS[b], 0xFF000000u, 52u);
            detail::fill_triangle(fb, stride, w, h, cx, cy, midx, midy, p2x, p2y, shade, fade_alpha_);
        }

        // Eixo central do cata-vento
        detail::fill_disc(fb, stride, w, h, cx, cy, radius / 7, theme.hub_color, fade_alpha_);

        // Barra de progresso minimalista (sem texto de depuracao)
        const int32_t bar_w = kstd::clamp_i32((w * 24) / 100, 260, 420);
        const int32_t bar_h = 6;
        const int32_t bar_x = cx - bar_w / 2;
        const int32_t bar_y = cy + radius + 56;
        const int32_t fill_w = static_cast<int32_t>((static_cast<int64_t>(bar_w) * prog_curr_q12_) >> 12);

        detail::fill_rect(fb, stride, w, h, bar_x, bar_y, bar_w, bar_h, theme.track_bg, fade_alpha_);
        if (fill_w > 0) {
            detail::fill_rect(fb, stride, w, h, bar_x, bar_y, fill_w, bar_h, theme.track_fill, fade_alpha_);
        }

        // 6 indicadores discretos das etapas reais do boot
        const int32_t dot_gap = 18;
        const int32_t dots_start = cx - (5 * dot_gap) / 2;
        const int32_t dots_y = bar_y + 24;
        for (uint8_t i = 0; i < 6; ++i) {
            const bool active = (i <= static_cast<uint8_t>(stage_));
            const uint32_t col = active ? BLADE_COLORS[i % 4u] : theme.track_bg;
            detail::fill_disc(fb, stride, w, h, dots_start + static_cast<int32_t>(i) * dot_gap,
                              dots_y, (i == static_cast<uint8_t>(stage_)) ? 4 : 3, col, fade_alpha_);
        }
    }

private:
    static uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
        return (v < lo) ? lo : ((v > hi) ? hi : v);
    }

    uint32_t  transition_ms_    = 180u;
    uint32_t  fade_in_ms_       = 200u;
    BootStage stage_            = BootStage::Firmware;
    uint16_t  prog_start_q12_   = 0u;
    uint16_t  prog_curr_q12_    = 0u;
    uint16_t  prog_target_q12_  = 682u;
    uint32_t  stage_elapsed_ms_ = 0u;
    uint32_t  total_elapsed_ms_ = 0u;
    uint32_t  angle_q8_         = 0u;
    uint32_t  fade_alpha_       = 0u;
    bool      finished_         = false;
};

} // namespace boot_splash_v41
