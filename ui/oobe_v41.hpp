#pragma once
// GiraOS Elite v4.1 — Assistente de Primeiro Uso (OOBE) 100% freestanding em pt-BR.
// 6 passos navegaveis por teclado (Tab / Setas / Enter / Esc), renderizador leve
// em buffer ARGB uint32_t* para 1366x768 e 1920x1080 sem cortes de texto.

#include "../include/types.hpp"

namespace oobe_v41 {

enum class Step : uint8_t {
    WelcomeLanguage = 0,
    KeyboardLayout  = 1,
    UserAccount     = 2,
    Security        = 3,
    Timezone        = 4,
    Appearance      = 5,
    Count           = 6
};

enum class Key : uint8_t {
    None = 0,
    Tab,
    ShiftTab,
    Up,
    Down,
    Left,
    Right,
    Enter,
    Escape,
    Backspace,
    Space
};

enum class AuthMode : uint8_t {
    Password = 0,
    Pin      = 1
};

enum class AccentId : uint8_t {
    AzulGira     = 0, // #3E63DD (Indigo Cata-vento)
    AmbarSolar   = 1, // #E5981C (Ambar Sol)
    VerdeBrisa   = 2, // #2EB872 (Esmeralda)
    VioletaNoite = 3, // #844AD6 (Violeta)
    Count        = 4
};

struct OptionItem {
    const char* code;
    const char* label;
    const char* detail;
};

static constexpr OptionItem LANGUAGES[] = {
    {"pt-BR", "Português (Brasil)", "Padrão do GiraOS Elite"},
    {"pt-PT", "Português (Portugal)", "Variante europeia"},
    {"en-US", "English (United States)", "Idioma inglês"},
    {"es-ES", "Español", "Idioma espanhol"},
};
static constexpr uint8_t LANGUAGE_COUNT = 4;

static constexpr OptionItem KEYBOARDS[] = {
    {"br-abnt2", "Brasil (ABNT2)", "Tecla ç e AltGr"},
    {"br-abnt",  "Brasil (ABNT)", "Layout brasileiro clássico"},
    {"us-intl",  "EUA (Internacional)", "Acentos com teclas mortas"},
    {"us",       "EUA (Padrão)", "Layout americano básico"},
};
static constexpr uint8_t KEYBOARD_COUNT = 4;

static constexpr OptionItem TIMEZONES[] = {
    {"America/Sao_Paulo",  "América/São Paulo (UTC-03:00)", "Horário de Brasília"},
    {"America/Manaus",     "América/Manaus (UTC-04:00)", "Horário do Amazonas"},
    {"America/Rio_Branco", "América/Rio Branco (UTC-05:00)", "Horário do Acre"},
    {"America/Noronha",    "América/Noronha (UTC-02:00)", "Fernando de Noronha"},
    {"UTC",                "UTC (UTC+00:00)", "Tempo Universal Coordenado"},
};
static constexpr uint8_t TIMEZONE_COUNT = 5;

struct AccentSpec {
    const char* name;
    uint32_t    argb;
    uint32_t    on_accent;
};

static constexpr uint8_t ACCENT_COUNT = 8u;
static constexpr AccentSpec ACCENTS[ACCENT_COUNT] = {
    {"Índigo Cata-vento", 0xFF3E63DDu, 0xFFFFFFFFu},
    {"Âmbar Sol",         0xFFE5981Cu, 0xFF0D1117u},
    {"Esmeralda",         0xFF2EB872u, 0xFF0D1117u},
    {"Violeta",           0xFF844AD6u, 0xFFFFFFFFu},
    {"Coral",             0xFFE05263u, 0xFFFFFFFFu},
    {"Turquesa",          0xFF1AA6B7u, 0xFF0D1117u},
    {"Rubi",              0xFFD63B4Au, 0xFFFFFFFFu},
    {"Ardósia",           0xFF5A6B82u, 0xFFFFFFFFu},
};

struct StepMeta {
    const char* short_name;
    const char* title;
    const char* subtitle;
};

static constexpr StepMeta STEP_META[6] = {
    {"Idioma",     "Boas-vindas ao GiraOS Elite", "Escolha o idioma do sistema."},
    {"Teclado",    "Layout de Teclado",           "Selecione o mapa de teclas do seu teclado."},
    {"Conta",      "Conta de Usuário",            "Informe seu nome completo para criar o perfil."},
    {"Segurança",  "Proteção de Acesso",          "Defina uma senha ou PIN com confirmação."},
    {"Fuso",       "Fuso Horário",                "Ajuste o relógio para a sua região."},
    {"Aparência",  "Estilo Cata-vento",           "Escolha o tema e a cor de destaque."},
};

struct OobeConfig {
    uint8_t  language_idx = 0; // pt-BR padrao
    uint8_t  keyboard_idx = 0; // ABNT2 padrao
    uint8_t  timezone_idx = 0; // America/Sao_Paulo padrao
    bool     dark_mode    = true;
    AccentId accent       = AccentId::AzulGira;
    AuthMode auth_mode    = AuthMode::Pin;
    char     full_name[64]{};
    char     username[32]{};
    char     secret[40]{};
    char     secret_confirm[40]{};
};

struct Rect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct LayoutMetrics {
    int32_t screen_w = 1366;
    int32_t screen_h = 768;
    int32_t text_scale = 2; // 10px char width em 5x7 * scale
    Rect    card{};
    Rect    stepper{};
    Rect    content{};
    Rect    footer{};
    Rect    btn_back{};
    Rect    btn_next{};
    int32_t content_inner_w = 0;
};

// Callback opcional para plugar gfont/desktop sem acoplamento obrigatorio.
using TextDrawFn = void(*)(uint32_t* fb, int32_t stride_px, int32_t fb_w, int32_t fb_h,
                           int32_t x, int32_t y, const char* utf8, uint32_t argb, int32_t scale, void* ctx);

namespace detail {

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
                      int32_t x, int32_t y, int32_t rw, int32_t rh, uint32_t argb) {
    if (!fb || rw <= 0 || rh <= 0) return;
    int32_t x0 = kstd::max_i32(0, x);
    int32_t y0 = kstd::max_i32(0, y);
    int32_t x1 = kstd::min_i32(w, x + rw);
    int32_t y1 = kstd::min_i32(h, y + rh);
    if (x0 >= x1 || y0 >= y1) return;
    const uint32_t a = (argb >> 24) & 0xFFu;
    if (a == 0u) return;
    if (a == 255u) {
        const uint32_t solid = argb | 0xFF000000u;
        for (int32_t py = y0; py < y1; ++py) {
            uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
            for (int32_t px = x0; px < x1; ++px) row[px] = solid;
        }
    } else {
        for (int32_t py = y0; py < y1; ++py) {
            uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
            for (int32_t px = x0; px < x1; ++px) row[px] = blend_argb(row[px], argb, a);
        }
    }
}

inline void draw_border(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                        const Rect& r, int32_t thick, uint32_t argb) {
    if (thick <= 0) return;
    fill_rect(fb, stride, w, h, r.x, r.y, r.w, thick, argb);
    fill_rect(fb, stride, w, h, r.x, r.y + r.h - thick, r.w, thick, argb);
    fill_rect(fb, stride, w, h, r.x, r.y, thick, r.h, argb);
    fill_rect(fb, stride, w, h, r.x + r.w - thick, r.y, thick, r.h, argb);
}

// Fonte bitmap 5x7 compacta (ASCII imprimivel) para renderizacao autonoma freestanding.
inline void glyph_5x7(uint32_t cp, uint8_t rows[7]) {
    // Normaliza acentos comuns em pt-BR para glifo base quando usando fallback 5x7.
    switch (cp) {
        case 0xE1: case 0xE0: case 0xE2: case 0xE3: cp = 'a'; break;
        case 0xC1: case 0xC0: case 0xC2: case 0xC3: cp = 'A'; break;
        case 0xE9: case 0xEA: cp = 'e'; break;
        case 0xC9: case 0xCA: cp = 'E'; break;
        case 0xED: cp = 'i'; break;
        case 0xCD: cp = 'I'; break;
        case 0xF3: case 0xF4: case 0xF5: cp = 'o'; break;
        case 0xD3: case 0xD4: case 0xD5: cp = 'O'; break;
        case 0xFA: cp = 'u'; break;
        case 0xDA: cp = 'U'; break;
        case 0xE7: cp = 'c'; break;
        case 0xC7: cp = 'C'; break;
        default: break;
    }
    if (cp >= 'a' && cp <= 'z') cp -= 32; // Caixa alta compacta 5x7 legivel
    for (int i = 0; i < 7; ++i) rows[i] = 0;
    switch (cp) {
        case ' ': break;
        case '-': rows[3] = 0x1F; break;
        case '.': rows[6] = 0x04; break;
        case ':': rows[2] = 0x04; rows[5] = 0x04; break;
        case '/': rows[0]=0x01; rows[1]=0x02; rows[2]=0x02; rows[3]=0x04; rows[4]=0x08; rows[5]=0x08; rows[6]=0x10; break;
        case '(': rows[0]=0x02; rows[1]=0x04; rows[2]=0x08; rows[3]=0x08; rows[4]=0x08; rows[5]=0x04; rows[6]=0x02; break;
        case ')': rows[0]=0x08; rows[1]=0x04; rows[2]=0x02; rows[3]=0x02; rows[4]=0x02; rows[5]=0x04; rows[6]=0x08; break;
        case '+': rows[1]=0x04; rows[2]=0x04; rows[3]=0x1F; rows[4]=0x04; rows[5]=0x04; break;
        case '*': rows[1]=0x15; rows[2]=0x0E; rows[3]=0x1F; rows[4]=0x0E; rows[5]=0x15; break;
        case '!': rows[0]=0x04; rows[1]=0x04; rows[2]=0x04; rows[3]=0x04; rows[4]=0x04; rows[6]=0x04; break;
        case '0': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x13; rows[3]=0x15; rows[4]=0x19; rows[5]=0x11; rows[6]=0x0E; break;
        case '1': rows[0]=0x04; rows[1]=0x0C; rows[2]=0x04; rows[3]=0x04; rows[4]=0x04; rows[5]=0x04; rows[6]=0x0E; break;
        case '2': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x01; rows[3]=0x02; rows[4]=0x04; rows[5]=0x08; rows[6]=0x1F; break;
        case '3': rows[0]=0x1E; rows[1]=0x01; rows[2]=0x01; rows[3]=0x0E; rows[4]=0x01; rows[5]=0x01; rows[6]=0x1E; break;
        case '4': rows[0]=0x02; rows[1]=0x06; rows[2]=0x0A; rows[3]=0x12; rows[4]=0x1F; rows[5]=0x02; rows[6]=0x02; break;
        case '5': rows[0]=0x1F; rows[1]=0x10; rows[2]=0x1E; rows[3]=0x01; rows[4]=0x01; rows[5]=0x11; rows[6]=0x0E; break;
        case '6': rows[0]=0x06; rows[1]=0x08; rows[2]=0x10; rows[3]=0x1E; rows[4]=0x11; rows[5]=0x11; rows[6]=0x0E; break;
        case '7': rows[0]=0x1F; rows[1]=0x01; rows[2]=0x02; rows[3]=0x04; rows[4]=0x08; rows[5]=0x08; rows[6]=0x08; break;
        case '8': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x0E; rows[4]=0x11; rows[5]=0x11; rows[6]=0x0E; break;
        case '9': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x0F; rows[4]=0x01; rows[5]=0x02; rows[6]=0x0C; break;
        case 'A': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x1F; rows[4]=0x11; rows[5]=0x11; rows[6]=0x11; break;
        case 'B': rows[0]=0x1E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x1E; rows[4]=0x11; rows[5]=0x11; rows[6]=0x1E; break;
        case 'C': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x10; rows[3]=0x10; rows[4]=0x10; rows[5]=0x11; rows[6]=0x0E; break;
        case 'D': rows[0]=0x1E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x11; rows[4]=0x11; rows[5]=0x11; rows[6]=0x1E; break;
        case 'E': rows[0]=0x1F; rows[1]=0x10; rows[2]=0x10; rows[3]=0x1E; rows[4]=0x10; rows[5]=0x10; rows[6]=0x1F; break;
        case 'F': rows[0]=0x1F; rows[1]=0x10; rows[2]=0x10; rows[3]=0x1E; rows[4]=0x10; rows[5]=0x10; rows[6]=0x10; break;
        case 'G': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x10; rows[3]=0x17; rows[4]=0x11; rows[5]=0x11; rows[6]=0x0F; break;
        case 'H': rows[0]=0x11; rows[1]=0x11; rows[2]=0x11; rows[3]=0x1F; rows[4]=0x11; rows[5]=0x11; rows[6]=0x11; break;
        case 'I': rows[0]=0x0E; rows[1]=0x04; rows[2]=0x04; rows[3]=0x04; rows[4]=0x04; rows[5]=0x04; rows[6]=0x0E; break;
        case 'J': rows[0]=0x07; rows[1]=0x02; rows[2]=0x02; rows[3]=0x02; rows[4]=0x12; rows[5]=0x12; rows[6]=0x0C; break;
        case 'K': rows[0]=0x11; rows[1]=0x12; rows[2]=0x14; rows[3]=0x18; rows[4]=0x14; rows[5]=0x12; rows[6]=0x11; break;
        case 'L': rows[0]=0x10; rows[1]=0x10; rows[2]=0x10; rows[3]=0x10; rows[4]=0x10; rows[5]=0x10; rows[6]=0x1F; break;
        case 'M': rows[0]=0x11; rows[1]=0x1B; rows[2]=0x15; rows[3]=0x15; rows[4]=0x11; rows[5]=0x11; rows[6]=0x11; break;
        case 'N': rows[0]=0x11; rows[1]=0x19; rows[2]=0x15; rows[3]=0x13; rows[4]=0x11; rows[5]=0x11; rows[6]=0x11; break;
        case 'O': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x11; rows[4]=0x11; rows[5]=0x11; rows[6]=0x0E; break;
        case 'P': rows[0]=0x1E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x1E; rows[4]=0x10; rows[5]=0x10; rows[6]=0x10; break;
        case 'Q': rows[0]=0x0E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x11; rows[4]=0x15; rows[5]=0x12; rows[6]=0x0D; break;
        case 'R': rows[0]=0x1E; rows[1]=0x11; rows[2]=0x11; rows[3]=0x1E; rows[4]=0x14; rows[5]=0x12; rows[6]=0x11; break;
        case 'S': rows[0]=0x0F; rows[1]=0x10; rows[2]=0x10; rows[3]=0x0E; rows[4]=0x01; rows[5]=0x01; rows[6]=0x1E; break;
        case 'T': rows[0]=0x1F; rows[1]=0x04; rows[2]=0x04; rows[3]=0x04; rows[4]=0x04; rows[5]=0x04; rows[6]=0x04; break;
        case 'U': rows[0]=0x11; rows[1]=0x11; rows[2]=0x11; rows[3]=0x11; rows[4]=0x11; rows[5]=0x11; rows[6]=0x0E; break;
        case 'V': rows[0]=0x11; rows[1]=0x11; rows[2]=0x11; rows[3]=0x11; rows[4]=0x11; rows[5]=0x0A; rows[6]=0x04; break;
        case 'W': rows[0]=0x11; rows[1]=0x11; rows[2]=0x11; rows[3]=0x15; rows[4]=0x15; rows[5]=0x1B; rows[6]=0x11; break;
        case 'X': rows[0]=0x11; rows[1]=0x11; rows[2]=0x0A; rows[3]=0x04; rows[4]=0x0A; rows[5]=0x11; rows[6]=0x11; break;
        case 'Y': rows[0]=0x11; rows[1]=0x11; rows[2]=0x0A; rows[3]=0x04; rows[4]=0x04; rows[5]=0x04; rows[6]=0x04; break;
        case 'Z': rows[0]=0x1F; rows[1]=0x01; rows[2]=0x02; rows[3]=0x04; rows[4]=0x08; rows[5]=0x10; rows[6]=0x1F; break;
        default:  rows[0]=0x0E; rows[1]=0x11; rows[2]=0x02; rows[3]=0x04; rows[4]=0x04; rows[6]=0x04; break;
    }
}

inline int32_t measure_text_5x7(const char* utf8, int32_t scale) {
    if (!utf8 || scale <= 0) return 0;
    const size_t n = kstd::utf8_len(utf8);
    if (n == 0) return 0;
    return static_cast<int32_t>(n) * (6 * scale) - scale;
}

inline void draw_text_5x7(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                          int32_t x, int32_t y, const char* utf8, uint32_t argb, int32_t scale) {
    if (!fb || !utf8 || scale <= 0) return;
    const char* p = utf8;
    int32_t cx = x;
    while (*p) {
        const uint32_t cp = kstd::utf8_next(p);
        uint8_t rows[7];
        glyph_5x7(cp, rows);
        for (int r = 0; r < 7; ++r) {
            for (int c = 0; c < 5; ++c) {
                if (rows[r] & (1u << (4 - c))) {
                    fill_rect(fb, stride, w, h, cx + c * scale, y + r * scale, scale, scale, argb);
                }
            }
        }
        cx += 6 * scale;
    }
}

inline bool is_digit(char c) { return c >= '0' && c <= '9'; }
inline bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

inline void append_ascii_or_utf8(char* buf, size_t max_len, uint32_t cp) {
    if (!buf || max_len < 2 || cp < 0x20u || cp == 0x7Fu) return;
    char enc[4];
    const int n = kstd::utf8_encode(cp, enc);
    if (n <= 0) return;
    const size_t cur = kstd::strlen(buf);
    if (cur + static_cast<size_t>(n) >= max_len) return;
    for (int i = 0; i < n; ++i) buf[cur + static_cast<size_t>(i)] = enc[i];
    buf[cur + static_cast<size_t>(n)] = '\0';
}

inline void pop_utf8_char(char* buf) {
    if (!buf) return;
    size_t len = kstd::strlen(buf);
    if (len == 0) return;
    while (len > 0 && (static_cast<uint8_t>(buf[len - 1]) & 0xC0u) == 0x80u) --len;
    if (len > 0) --len;
    buf[len] = '\0';
}

inline void derive_username(const char* full_name, char* out_user, size_t max_len) {
    if (!out_user || max_len == 0) return;
    out_user[0] = '\0';
    if (!full_name) return;
    size_t j = 0;
    bool prev_dot = true;
    const char* p = full_name;
    while (*p && j + 1 < max_len) {
        uint32_t cp = kstd::utf8_next(p);
        char ch = 0;
        if (cp >= 'A' && cp <= 'Z') ch = static_cast<char>(cp + 32);
        else if ((cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9')) ch = static_cast<char>(cp);
        else if (cp == 0xE1 || cp == 0xE0 || cp == 0xE2 || cp == 0xE3 || cp == 0xC1 || cp == 0xC0 || cp == 0xC2 || cp == 0xC3) ch = 'a';
        else if (cp == 0xE9 || cp == 0xEA || cp == 0xC9 || cp == 0xCA) ch = 'e';
        else if (cp == 0xED || cp == 0xCD) ch = 'i';
        else if (cp == 0xF3 || cp == 0xF4 || cp == 0xF5 || cp == 0xD3 || cp == 0xD4 || cp == 0xD5) ch = 'o';
        else if (cp == 0xFA || cp == 0xDA) ch = 'u';
        else if (cp == 0xE7 || cp == 0xC7) ch = 'c';
        else if (cp == ' ' || cp == '-' || cp == '_' || cp == '.') {
            if (!prev_dot && j + 1 < max_len) {
                out_user[j++] = '.';
                prev_dot = true;
            }
            continue;
        }
        if (ch != 0) {
            out_user[j++] = ch;
            prev_dot = false;
        }
    }
    while (j > 0 && out_user[j - 1] == '.') --j;
    out_user[j] = '\0';
}

} // namespace detail

class OobeWizard {
public:
    OobeWizard() { reset(); }
    ~OobeWizard() { wipe_secrets(); }

    void reset() {
        wipe_secrets();
        cfg_ = OobeConfig{};
        step_ = Step::WelcomeLanguage;
        focus_idx_ = 0;
        completed_ = false;
        error_msg_[0] = '\0';
        feedback_msg_[0] = '\0';
    }

    void wipe_secrets() {
        secure_zero(cfg_.secret, sizeof(cfg_.secret));
        secure_zero(cfg_.secret_confirm, sizeof(cfg_.secret_confirm));
    }

    Step current_step() const { return step_; }
    uint8_t step_index() const { return static_cast<uint8_t>(step_); }
    uint8_t focus_index() const { return focus_idx_; }
    bool is_completed() const { return completed_; }
    const OobeConfig& config() const { return cfg_; }
    const char* error_message() const { return error_msg_; }
    const char* feedback_message() const { return feedback_msg_; }

    // Forca de senha (0=vazia, 1=fraca, 2=media, 3=forte)
    uint8_t password_strength() const {
        const size_t len = kstd::strlen(cfg_.secret);
        if (len == 0) return 0;
        if (cfg_.auth_mode == AuthMode::Pin) {
            return (len >= 6) ? 3u : ((len >= 4) ? 2u : 1u);
        }
        bool has_lo = false, has_hi = false, has_num = false, has_sym = false;
        for (size_t i = 0; i < len; ++i) {
            const char c = cfg_.secret[i];
            if (c >= 'a' && c <= 'z') has_lo = true;
            else if (c >= 'A' && c <= 'Z') has_hi = true;
            else if (c >= '0' && c <= '9') has_num = true;
            else has_sym = true;
        }
        uint8_t kinds = static_cast<uint8_t>(has_lo) + static_cast<uint8_t>(has_hi) +
                        static_cast<uint8_t>(has_num) + static_cast<uint8_t>(has_sym);
        if (len >= 10 && kinds >= 3) return 3;
        if (len >= 6 && kinds >= 2) return 2;
        return 1;
    }

    const char* strength_label() const {
        switch (password_strength()) {
            case 3: return "Forte";
            case 2: return "Média";
            case 1: return "Fraca";
            default: return "Não definida";
        }
    }

    void set_full_name(const char* name) {
        kstd::strcpy_safe(cfg_.full_name, name ? name : "", sizeof(cfg_.full_name));
        detail::derive_username(cfg_.full_name, cfg_.username, sizeof(cfg_.username));
        error_msg_[0] = '\0';
    }

    void set_auth_mode(AuthMode mode) {
        if (cfg_.auth_mode != mode) {
            cfg_.auth_mode = mode;
            wipe_secrets();
            error_msg_[0] = '\0';
            update_security_feedback();
        }
    }

    void set_secret(const char* primary, const char* confirm) {
        kstd::strcpy_safe(cfg_.secret, primary ? primary : "", sizeof(cfg_.secret));
        kstd::strcpy_safe(cfg_.secret_confirm, confirm ? confirm : "", sizeof(cfg_.secret_confirm));
        error_msg_[0] = '\0';
        update_security_feedback();
    }

    bool validate_current_step() {
        error_msg_[0] = '\0';
        switch (step_) {
            case Step::WelcomeLanguage:
                if (cfg_.language_idx >= LANGUAGE_COUNT) {
                    kstd::strcpy_safe(error_msg_, "Selecione um idioma válido.", sizeof(error_msg_));
                    return false;
                }
                return true;
            case Step::KeyboardLayout:
                if (cfg_.keyboard_idx >= KEYBOARD_COUNT) {
                    kstd::strcpy_safe(error_msg_, "Selecione um layout de teclado válido.", sizeof(error_msg_));
                    return false;
                }
                return true;
            case Step::UserAccount: {
                size_t visible = 0;
                const char* p = cfg_.full_name;
                while (*p) {
                    const uint32_t cp = kstd::utf8_next(p);
                    if (cp < 0x20u || cp == 0x7Fu) {
                        kstd::strcpy_safe(error_msg_, "O nome contém caracteres inválidos.", sizeof(error_msg_));
                        return false;
                    }
                    if (cp != ' ') ++visible;
                }
                if (visible < 2) {
                    kstd::strcpy_safe(error_msg_, "Informe ao menos 2 letras no nome completo.", sizeof(error_msg_));
                    return false;
                }
                detail::derive_username(cfg_.full_name, cfg_.username, sizeof(cfg_.username));
                if (kstd::strlen(cfg_.username) < 2) {
                    kstd::strcpy_safe(error_msg_, "Use letras ou números no nome de usuário.", sizeof(error_msg_));
                    return false;
                }
                return true;
            }
            case Step::Security: {
                const size_t len = kstd::strlen(cfg_.secret);
                if (cfg_.auth_mode == AuthMode::Pin) {
                    if (len < 4 || len > 8) {
                        kstd::strcpy_safe(error_msg_, "O PIN deve ter entre 4 e 8 dígitos.", sizeof(error_msg_));
                        return false;
                    }
                    for (size_t i = 0; i < len; ++i) {
                        if (!detail::is_digit(cfg_.secret[i])) {
                            kstd::strcpy_safe(error_msg_, "O PIN aceita apenas números (0-9).", sizeof(error_msg_));
                            return false;
                        }
                    }
                } else {
                    if (len < 6 || len > 32) {
                        kstd::strcpy_safe(error_msg_, "A senha deve ter entre 6 e 32 caracteres.", sizeof(error_msg_));
                        return false;
                    }
                }
                if (!kstd::streq(cfg_.secret, cfg_.secret_confirm)) {
                    kstd::strcpy_safe(error_msg_, "A confirmação não coincide.", sizeof(error_msg_));
                    return false;
                }
                return true;
            }
            case Step::Timezone:
                if (cfg_.timezone_idx >= TIMEZONE_COUNT) {
                    kstd::strcpy_safe(error_msg_, "Selecione um fuso horário válido.", sizeof(error_msg_));
                    return false;
                }
                return true;
            case Step::Appearance:
                return static_cast<uint8_t>(cfg_.accent) < static_cast<uint8_t>(AccentId::Count);
            default:
                return false;
        }
    }

    bool next_step() {
        if (completed_) return true;
        if (!validate_current_step()) return false;
        const uint8_t idx = static_cast<uint8_t>(step_);
        if (idx + 1u >= static_cast<uint8_t>(Step::Count)) {
            completed_ = true;
            kstd::strcpy_safe(feedback_msg_, "Configuração concluída. Bem-vindo!", sizeof(feedback_msg_));
            return true;
        }
        step_ = static_cast<Step>(idx + 1u);
        focus_idx_ = 0;
        error_msg_[0] = '\0';
        if (step_ == Step::Security) update_security_feedback();
        else feedback_msg_[0] = '\0';
        return true;
    }

    bool prev_step() {
        if (completed_) completed_ = false;
        const uint8_t idx = static_cast<uint8_t>(step_);
        if (idx == 0) return false;
        step_ = static_cast<Step>(idx - 1u);
        focus_idx_ = 0;
        error_msg_[0] = '\0';
        feedback_msg_[0] = '\0';
        return true;
    }

    bool handle_key(Key key) {
        if (completed_ && key != Key::Escape) return false;
        const uint8_t max_focus = focus_count_for_step(step_);
        switch (key) {
            case Key::Tab:
                focus_idx_ = static_cast<uint8_t>((focus_idx_ + 1u) % max_focus);
                return true;
            case Key::ShiftTab:
                focus_idx_ = static_cast<uint8_t>((focus_idx_ + max_focus - 1u) % max_focus);
                return true;
            case Key::Escape:
                if (error_msg_[0] != '\0') {
                    error_msg_[0] = '\0';
                    return true;
                }
                return prev_step();
            case Key::Enter: {
                // Ultimo foco = botao Voltar (quando disponivel e focado)
                if (step_ != Step::WelcomeLanguage && focus_idx_ == max_focus - 2u) {
                    return prev_step();
                }
                return next_step();
            }
            case Key::Up:
            case Key::Left:
                return handle_direction(-1);
            case Key::Down:
            case Key::Right:
                return handle_direction(+1);
            case Key::Space:
                if (step_ == Step::Security && focus_idx_ == 0) {
                    set_auth_mode(cfg_.auth_mode == AuthMode::Pin ? AuthMode::Password : AuthMode::Pin);
                    return true;
                }
                if (step_ == Step::Appearance && focus_idx_ == 0) {
                    cfg_.dark_mode = !cfg_.dark_mode;
                    return true;
                }
                if (step_ == Step::UserAccount && focus_idx_ == 0) {
                    return handle_char(' ');
                }
                return false;
            case Key::Backspace:
                return handle_backspace();
            default:
                return false;
        }
    }

    bool handle_char(uint32_t cp) {
        if (completed_ || cp < 0x20u || cp == 0x7Fu) return false;
        if (step_ == Step::UserAccount && focus_idx_ == 0) {
            detail::append_ascii_or_utf8(cfg_.full_name, sizeof(cfg_.full_name), cp);
            detail::derive_username(cfg_.full_name, cfg_.username, sizeof(cfg_.username));
            error_msg_[0] = '\0';
            return true;
        }
        if (step_ == Step::Security && (focus_idx_ == 1 || focus_idx_ == 2)) {
            if (cfg_.auth_mode == AuthMode::Pin && (cp < '0' || cp > '9')) {
                kstd::strcpy_safe(error_msg_, "No modo PIN, digite apenas números.", sizeof(error_msg_));
                return false;
            }
            char* target = (focus_idx_ == 1) ? cfg_.secret : cfg_.secret_confirm;
            const size_t limit = (cfg_.auth_mode == AuthMode::Pin) ? 9u : 33u;
            detail::append_ascii_or_utf8(target, limit, cp);
            error_msg_[0] = '\0';
            update_security_feedback();
            return true;
        }
        return false;
    }

    static LayoutMetrics compute_layout(int32_t w, int32_t h) {
        LayoutMetrics m{};
        m.screen_w = kstd::max_i32(800, w);
        m.screen_h = kstd::max_i32(600, h);
        // Escala 2 em 1366x768 e 1920x1080: fonte nitida e confortavel sem cortes.
        m.text_scale = (m.screen_w >= 1800) ? 2 : 2;
        const int32_t card_w = kstd::clamp_i32((m.screen_w * 64) / 100, 760, 1080);
        const int32_t card_h = kstd::clamp_i32((m.screen_h * 78) / 100, 560, 760);
        m.card = {(m.screen_w - card_w) / 2, (m.screen_h - card_h) / 2, card_w, card_h};
        const int32_t pad = 32;
        m.stepper = {m.card.x + pad, m.card.y + 24, m.card.w - 2 * pad, 44};
        m.footer  = {m.card.x + pad, m.card.y + m.card.h - 72, m.card.w - 2 * pad, 48};
        m.content = {m.card.x + pad, m.stepper.y + m.stepper.h + 24,
                     m.card.w - 2 * pad, m.footer.y - (m.stepper.y + m.stepper.h + 40)};
        m.btn_back = {m.footer.x, m.footer.y, 160, 44};
        m.btn_next = {m.footer.x + m.footer.w - 200, m.footer.y, 200, 44};
        m.content_inner_w = m.content.w - 32;
        return m;
    }

    static int32_t measure_text_px(const char* utf8, int32_t scale) {
        return detail::measure_text_5x7(utf8, scale);
    }

    // Verifica que todas as strings estaticas dos 6 passos cabem sem corte na resolucao dada.
    static bool verify_no_text_clipping(int32_t w, int32_t h) {
        const LayoutMetrics m = compute_layout(w, h);
        const int32_t max_w = m.content_inner_w;
        for (int i = 0; i < 6; ++i) {
            if (measure_text_px(STEP_META[i].title, m.text_scale) > max_w) return false;
            if (measure_text_px(STEP_META[i].subtitle, m.text_scale) > max_w) return false;
            const int32_t seg_w = m.stepper.w / 6;
            if (measure_text_px(STEP_META[i].short_name, 1) > seg_w - 8) return false;
        }
        for (uint8_t i = 0; i < LANGUAGE_COUNT; ++i) {
            if (measure_text_px(LANGUAGES[i].label, m.text_scale) > max_w - 32) return false;
        }
        for (uint8_t i = 0; i < KEYBOARD_COUNT; ++i) {
            if (measure_text_px(KEYBOARDS[i].label, m.text_scale) > max_w - 32) return false;
        }
        for (uint8_t i = 0; i < TIMEZONE_COUNT; ++i) {
            if (measure_text_px(TIMEZONES[i].label, m.text_scale) > max_w - 32) return false;
        }
        return true;
    }

    void render(uint32_t* fb, int32_t w, int32_t h, int32_t stride_px = 0,
                TextDrawFn text_fn = nullptr, void* text_ctx = nullptr) const {
        if (!fb || w <= 0 || h <= 0) return;
        const int32_t stride = (stride_px > 0) ? stride_px : w;
        const LayoutMetrics m = compute_layout(w, h);

        const AccentSpec& acc_spec = ACCENTS[static_cast<uint8_t>(cfg_.accent) % ACCENT_COUNT];
        const uint32_t accent    = acc_spec.argb;
        const uint32_t on_accent = acc_spec.on_accent;
        const uint32_t bg        = cfg_.dark_mode ? 0xFF101218u : 0xFFEAECEF;
        const uint32_t card      = cfg_.dark_mode ? 0xFF1A1D26u : 0xFFFFFFFFu;
        const uint32_t panel     = cfg_.dark_mode ? 0xFF232734u : 0xFFF3F5F8u;
        const uint32_t border    = cfg_.dark_mode ? 0xFF343A4Cu : 0xFFD0D5DDu;
        const uint32_t text1     = cfg_.dark_mode ? 0xFFF2F4F8u : 0xFF181B22u;
        const uint32_t text2     = cfg_.dark_mode ? 0xFFA7B0C0u : 0xFF555E6Eu;
        const uint32_t err_c     = 0xFFE05C4Au;

        auto draw_txt = [&](int32_t x, int32_t y, const char* s, uint32_t col, int32_t sc) {
            if (text_fn) text_fn(fb, stride, w, h, x, y, s, col, sc, text_ctx);
            else detail::draw_text_5x7(fb, stride, w, h, x, y, s, col, sc);
        };

        // Fundo e cartao principal
        detail::fill_rect(fb, stride, w, h, 0, 0, w, h, bg);
        detail::fill_rect(fb, stride, w, h, m.card.x, m.card.y, m.card.w, m.card.h, card);
        detail::draw_border(fb, stride, w, h, m.card, 2, border);

        // Barra de progresso dos 6 passos
        const int32_t seg_w = m.stepper.w / 6;
        for (int i = 0; i < 6; ++i) {
            const int32_t sx = m.stepper.x + i * seg_w;
            const bool active = (i == static_cast<int>(step_));
            const bool done   = (i < static_cast<int>(step_)) || completed_;
            const uint32_t bar_col = (active || done) ? accent : border;
            detail::fill_rect(fb, stride, w, h, sx + 4, m.stepper.y + 28, seg_w - 8, 6, bar_col);
            draw_txt(sx + 6, m.stepper.y + 8, STEP_META[i].short_name,
                     active ? text1 : text2, 1);
        }

        // Cabecalho do passo
        const StepMeta& meta = STEP_META[static_cast<uint8_t>(step_)];
        draw_txt(m.content.x, m.content.y, meta.title, text1, m.text_scale);
        draw_txt(m.content.x, m.content.y + 28, meta.subtitle, text2, m.text_scale - 1 > 0 ? m.text_scale - 1 : 1);

        const int32_t body_y = m.content.y + 64;
        const int32_t row_h = 48;

        auto draw_option_list = [&](const OptionItem* items, uint8_t count, uint8_t selected) {
            for (uint8_t i = 0; i < count; ++i) {
                const Rect r{m.content.x, body_y + static_cast<int32_t>(i) * (row_h + 10), m.content.w, row_h};
                const bool sel = (i == selected);
                detail::fill_rect(fb, stride, w, h, r.x, r.y, r.w, r.h, sel ? detail::blend_argb(panel, accent, 56u) : panel);
                detail::draw_border(fb, stride, w, h, r, sel ? 2 : 1, sel ? accent : border);
                draw_txt(r.x + 16, r.y + 16, items[i].label, text1, m.text_scale);
            }
        };

        switch (step_) {
            case Step::WelcomeLanguage:
                draw_option_list(LANGUAGES, LANGUAGE_COUNT, cfg_.language_idx);
                break;
            case Step::KeyboardLayout:
                draw_option_list(KEYBOARDS, KEYBOARD_COUNT, cfg_.keyboard_idx);
                break;
            case Step::UserAccount: {
                draw_txt(m.content.x, body_y, "Nome completo:", text2, 1);
                const Rect box{m.content.x, body_y + 18, m.content.w, 48};
                detail::fill_rect(fb, stride, w, h, box.x, box.y, box.w, box.h, panel);
                detail::draw_border(fb, stride, w, h, box, focus_idx_ == 0 ? 2 : 1, focus_idx_ == 0 ? accent : border);
                draw_txt(box.x + 14, box.y + 16, cfg_.full_name[0] ? cfg_.full_name : "Digite seu nome",
                         cfg_.full_name[0] ? text1 : text2, m.text_scale);
                char user_line[64];
                kstd::strcpy_safe(user_line, "Usuário: ", sizeof(user_line));
                kstd::strcat_safe(user_line, cfg_.username[0] ? cfg_.username : "-", sizeof(user_line));
                draw_txt(m.content.x, body_y + 84, user_line, text2, m.text_scale);
                break;
            }
            case Step::Security: {
                const char* mode_lbl = (cfg_.auth_mode == AuthMode::Pin) ? "Modo: PIN numérico (4-8 dígitos)"
                                                                         : "Modo: Senha (6-32 caracteres)";
                const Rect mbox{m.content.x, body_y, m.content.w, 44};
                detail::fill_rect(fb, stride, w, h, mbox.x, mbox.y, mbox.w, mbox.h, panel);
                detail::draw_border(fb, stride, w, h, mbox, focus_idx_ == 0 ? 2 : 1, focus_idx_ == 0 ? accent : border);
                draw_txt(mbox.x + 14, mbox.y + 14, mode_lbl, text1, m.text_scale);

                char mask1[40]{}, mask2[40]{};
                const size_t n1 = kstd::strlen(cfg_.secret);
                const size_t n2 = kstd::strlen(cfg_.secret_confirm);
                for (size_t i = 0; i < n1 && i + 1 < sizeof(mask1); ++i) mask1[i] = '*';
                for (size_t i = 0; i < n2 && i + 1 < sizeof(mask2); ++i) mask2[i] = '*';

                const Rect b1{m.content.x, body_y + 62, m.content.w, 44};
                detail::fill_rect(fb, stride, w, h, b1.x, b1.y, b1.w, b1.h, panel);
                detail::draw_border(fb, stride, w, h, b1, focus_idx_ == 1 ? 2 : 1, focus_idx_ == 1 ? accent : border);
                draw_txt(b1.x + 14, b1.y + 14, mask1[0] ? mask1 : "Digite a credencial",
                         mask1[0] ? text1 : text2, m.text_scale);

                const Rect b2{m.content.x, body_y + 120, m.content.w, 44};
                detail::fill_rect(fb, stride, w, h, b2.x, b2.y, b2.w, b2.h, panel);
                detail::draw_border(fb, stride, w, h, b2, focus_idx_ == 2 ? 2 : 1, focus_idx_ == 2 ? accent : border);
                draw_txt(b2.x + 14, b2.y + 14, mask2[0] ? mask2 : "Confirme a credencial",
                         mask2[0] ? text1 : text2, m.text_scale);

                if (feedback_msg_[0]) {
                    draw_txt(m.content.x, body_y + 180, feedback_msg_, text2, 1);
                }
                break;
            }
            case Step::Timezone:
                draw_option_list(TIMEZONES, TIMEZONE_COUNT, cfg_.timezone_idx);
                break;
            case Step::Appearance: {
                const Rect theme_box{m.content.x, body_y, m.content.w, 48};
                detail::fill_rect(fb, stride, w, h, theme_box.x, theme_box.y, theme_box.w, theme_box.h, panel);
                detail::draw_border(fb, stride, w, h, theme_box, focus_idx_ == 0 ? 2 : 1, focus_idx_ == 0 ? accent : border);
                draw_txt(theme_box.x + 16, theme_box.y + 16,
                         cfg_.dark_mode ? "Tema: Escuro (Padrão)" : "Tema: Claro", text1, m.text_scale);

                const int32_t sw = (m.content.w - 30) / 4;
                for (uint8_t i = 0; i < ACCENT_COUNT; ++i) {
                    const int32_t col = static_cast<int32_t>(i % 4u);
                    const int32_t row = static_cast<int32_t>(i / 4u);
                    const Rect r{m.content.x + col * (sw + 10), body_y + 64 + row * 66, sw, 58};
                    const bool sel = (static_cast<uint8_t>(cfg_.accent) == i);
                    detail::fill_rect(fb, stride, w, h, r.x, r.y, r.w, r.h, panel);
                    detail::fill_rect(fb, stride, w, h, r.x + 10, r.y + 10, r.w - 20, 20, ACCENTS[i].argb);
                    detail::draw_border(fb, stride, w, h, r, sel ? 2 : 1, sel ? ACCENTS[i].argb : border);
                    draw_txt(r.x + 10, r.y + 38, ACCENTS[i].name, text1, 1);
                }
                break;
            }
            default:
                break;
        }

        // Mensagem de erro se houver
        if (error_msg_[0]) {
            draw_txt(m.content.x, m.footer.y - 24, error_msg_, err_c, 1);
        }

        // Rodape: Voltar / Avancar ou Concluir
        if (step_ != Step::WelcomeLanguage) {
            detail::fill_rect(fb, stride, w, h, m.btn_back.x, m.btn_back.y, m.btn_back.w, m.btn_back.h, panel);
            detail::draw_border(fb, stride, w, h, m.btn_back, 1, border);
            draw_txt(m.btn_back.x + 36, m.btn_back.y + 14, "Voltar", text1, m.text_scale);
        }
        detail::fill_rect(fb, stride, w, h, m.btn_next.x, m.btn_next.y, m.btn_next.w, m.btn_next.h, accent);
        draw_txt(m.btn_next.x + 32, m.btn_next.y + 14,
                 step_ == Step::Appearance ? "Concluir" : "Avançar", on_accent, m.text_scale);
    }

private:
    OobeConfig cfg_{};
    Step       step_ = Step::WelcomeLanguage;
    uint8_t    focus_idx_ = 0;
    bool       completed_ = false;
    char       error_msg_[96]{};
    char       feedback_msg_[96]{};

    static uint8_t focus_count_for_step(Step s) {
        switch (s) {
            case Step::WelcomeLanguage: return 2; // lista + Avancar
            case Step::KeyboardLayout:  return 3; // lista + Voltar + Avancar
            case Step::UserAccount:     return 3; // nome + Voltar + Avancar
            case Step::Security:        return 5; // modo + credencial + confirmacao + Voltar + Avancar
            case Step::Timezone:        return 3; // lista + Voltar + Avancar
            case Step::Appearance:      return 4; // tema + destaque + Voltar + Concluir
            default:                    return 2;
        }
    }

    bool handle_direction(int delta) {
        error_msg_[0] = '\0';
        switch (step_) {
            case Step::WelcomeLanguage:
                cfg_.language_idx = static_cast<uint8_t>((cfg_.language_idx + LANGUAGE_COUNT + delta) % LANGUAGE_COUNT);
                return true;
            case Step::KeyboardLayout:
                cfg_.keyboard_idx = static_cast<uint8_t>((cfg_.keyboard_idx + KEYBOARD_COUNT + delta) % KEYBOARD_COUNT);
                return true;
            case Step::Security:
                if (focus_idx_ == 0) {
                    set_auth_mode(cfg_.auth_mode == AuthMode::Pin ? AuthMode::Password : AuthMode::Pin);
                    return true;
                }
                return false;
            case Step::Timezone:
                cfg_.timezone_idx = static_cast<uint8_t>((cfg_.timezone_idx + TIMEZONE_COUNT + delta) % TIMEZONE_COUNT);
                return true;
            case Step::Appearance:
                if (focus_idx_ == 0) {
                    cfg_.dark_mode = !cfg_.dark_mode;
                } else {
                    const uint8_t cur = static_cast<uint8_t>(cfg_.accent);
                    cfg_.accent = static_cast<AccentId>((cur + 4 + delta) % 4);
                }
                return true;
            default:
                return false;
        }
    }

    bool handle_backspace() {
        if (step_ == Step::UserAccount && focus_idx_ == 0) {
            detail::pop_utf8_char(cfg_.full_name);
            detail::derive_username(cfg_.full_name, cfg_.username, sizeof(cfg_.username));
            return true;
        }
        if (step_ == Step::Security && (focus_idx_ == 1 || focus_idx_ == 2)) {
            char* target = (focus_idx_ == 1) ? cfg_.secret : cfg_.secret_confirm;
            detail::pop_utf8_char(target);
            update_security_feedback();
            return true;
        }
        return false;
    }

    void update_security_feedback() {
        const size_t n1 = kstd::strlen(cfg_.secret);
        const size_t n2 = kstd::strlen(cfg_.secret_confirm);
        if (n1 == 0) {
            kstd::strcpy_safe(feedback_msg_, cfg_.auth_mode == AuthMode::Pin
                                                 ? "Digite um PIN de 4 a 8 dígitos."
                                                 : "Digite uma senha de 6 a 32 caracteres.",
                              sizeof(feedback_msg_));
            return;
        }
        if (n2 > 0 && !kstd::streq(cfg_.secret, cfg_.secret_confirm)) {
            kstd::strcpy_safe(feedback_msg_, "Confirmação diferente da credencial.", sizeof(feedback_msg_));
            return;
        }
        kstd::strcpy_safe(feedback_msg_, "Força: ", sizeof(feedback_msg_));
        kstd::strcat_safe(feedback_msg_, strength_label(), sizeof(feedback_msg_));
        if (n2 > 0 && kstd::streq(cfg_.secret, cfg_.secret_confirm)) {
            kstd::strcat_safe(feedback_msg_, " (confirmado)", sizeof(feedback_msg_));
        }
    }
};

} // namespace oobe_v41
