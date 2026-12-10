#pragma once
// Lanterna (v2.6).
//  * Luz de tela: a janela vira um painel uniforme com brilho e temperatura de
//    cor (2700 K–6500 K, aproximacao de Planck por Tanner Helland) — a fonte de
//    luz que todo notebook/tablet tem.
//  * LED fisico: os LEDs Caps/Num/Scroll do teclado PS/2 piscam junto
//    (hal::kbd_leds). O flash LED da camera de celulares exige driver do
//    controlador de flash (I2C/GPIO) — sem esse hardware no PC, o backend
//    devolve "indisponivel" em vez de fingir.
//  * Modos: continuo, SOS e Morse de texto livre (temporizacao ITU-R M.1677:
//    ponto = 1 unidade, traco = 3, intervalo entre simbolos 1, entre letras 3,
//    entre palavras 7) e estroboscopio limitado a 3 Hz por padrao (diretriz
//    WCAG 2.3.1 contra crises fotossensiveis); acima disso pede confirmacao.
#include "../app_base.hpp"
#include "../line_edit.hpp"

namespace lanterna {
// Temperatura de cor -> RGB (ajuste de Tanner Helland, erro < 2% em 1000–40000 K).
inline Color kelvin(float k) {
    float t = k / 100.0f; float r, g, b;
    if (t <= 66) { r = 255; g = 99.4708025861f * static_cast<float>(kmath::log(t)) - 161.1195681661f; }
    else { r = 329.698727446f * static_cast<float>(kmath::pow(t - 60, -0.1332047592)); g = 288.1221695283f * static_cast<float>(kmath::pow(t - 60, -0.0755148492)); }
    if (t >= 66) b = 255; else if (t <= 19) b = 0; else b = 138.5177312231f * static_cast<float>(kmath::log(t - 10)) - 305.0447927307f;
    auto cl = [](float v) { return static_cast<uint8_t>(v < 0 ? 0 : v > 255 ? 255 : v); };
    return rgba(cl(r), cl(g), cl(b));
}
// Morse: sequencia de duracoes em unidades; positivo = aceso, negativo = apagado.
inline const char* morse_de(char c) {
    static constexpr const char* L[26] = {".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.."};
    static constexpr const char* D[10] = {"-----", ".----", "..---", "...--", "....-", ".....", "-....", "--...", "---..", "----."};
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    if (c >= 'A' && c <= 'Z') return L[c - 'A'];
    if (c >= '0' && c <= '9') return D[c - '0'];
    return nullptr;
}
inline int compilar(const char* txt, int8_t* out, int max) {
    int n = 0; bool letra_antes = false;
    for (const char* p = txt; *p && n < max - 8; ++p) {
        if (*p == ' ') { if (letra_antes) { out[n - 1] = -7; } letra_antes = false; continue; }
        const char* m = morse_de(*p); if (!m) continue;
        if (letra_antes) out[n - 1] = -3;
        for (const char* s = m; *s && n < max - 2; ++s) { out[n++] = *s == '.' ? 1 : 3; out[n++] = -1; }
        letra_antes = true;
    }
    if (n) out[n - 1] = -7;   // pausa antes de repetir
    return n;
}
// Estado aceso no instante t (ms) — funcao pura, testavel.
inline bool aceso(const int8_t* seq, int n, uint32_t unidade_ms, uint64_t t) {
    if (!n || !unidade_ms) return false;
    uint64_t tot = 0; for (int i = 0; i < n; ++i) tot += static_cast<uint64_t>(seq[i] < 0 ? -seq[i] : seq[i]);
    uint64_t u = (t / unidade_ms) % tot;
    for (int i = 0; i < n; ++i) { uint64_t d = static_cast<uint64_t>(seq[i] < 0 ? -seq[i] : seq[i]); if (u < d) return seq[i] > 0; u -= d; }
    return false;
}
} // namespace lanterna

class LanternaApp final : public App {
public:
    enum Ctrl : int32_t { C_LIGAR = 1, C_MODO = 10, C_BRILHO = 20, C_TEMP = 21, C_HZ = 22, C_TEXTO = 23, C_LIBERAR = 24, C_LED = 25 };
    enum Modo : int { CONTINUO, SOS, MORSE, ESTROBO };

    bool animating() const override { return ligada_ && modo_ != CONTINUO; }
    void tick(uint64_t now) override {
        now_ = now;
        bool on = estado(now);
        if (on != ultimo_) { ultimo_ = on; if (led_) hal::kbd_leds(on ? 7 : 0); redraw(); }
    }
    bool key(const InputEvent& ev) override {
        if (modo_ == MORSE && txt_.focus) { int r = txt_.key(ev); if (r == 1 || r == 2) recompilar(); if (r) { redraw(); return true; } }
        if (ev.key == Key::CHAR && ev.cp == ' ') { alternar(); return true; }
        return false;
    }
    void pointer(int32_t mx, int32_t, uint8_t buttons, bool down, bool) override {
        if (!(buttons & 1) && !down) { arrasto_ = -1; return; }
        if (arrasto_ < 0) return;
        float v = static_cast<float>(mx - sl_x_) / static_cast<float>(sl_w_ ? sl_w_ : 1); v = v < 0 ? 0 : v > 1 ? 1 : v;
        if (arrasto_ == 0) brilho_ = 0.05f + 0.95f * v;
        else if (arrasto_ == 1) kelvin_ = 2700 + v * 3800;
        else { hz_ = 1 + v * (estrobo_livre_ ? 19 : 2); recompilar(); }
        redraw();
    }
    void click(int32_t c, int32_t mx, int32_t) override {
        txt_.focus = false;
        if (c == C_LIGAR) alternar();
        else if (c >= C_MODO && c < C_MODO + 4) { modo_ = c - C_MODO; recompilar(); if (modo_ == MORSE) txt_.focus = true; }
        else if (c >= C_BRILHO && c <= C_HZ) { arrasto_ = c - C_BRILHO; pointer(mx, 0, 1, true, false); }
        else if (c == C_TEXTO) txt_.focus = true;
        else if (c == C_LIBERAR) { estrobo_livre_ = !estrobo_livre_; if (!estrobo_livre_ && hz_ > 3) hz_ = 3; recompilar(); }
        else if (c == C_LED) { led_ = !led_; if (!led_) hal::kbd_leds(0); }
        redraw();
    }
    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        bool on = estado(now_);
        Color luz = lanterna::kelvin(kelvin_);
        Color fundo = on ? mix(rgba(0, 0, 0), luz, static_cast<uint32_t>(brilho_ * 255)) : rgba(14, 14, 18);
        g.fill_rect(b, fundo);
        bool claro = on && brilho_ > 0.45f;
        Color tx = claro ? rgba(30, 30, 30) : rgba(235, 235, 240), tx2 = claro ? rgba(70, 70, 70) : rgba(160, 160, 170);
        // botao central
        float cx = static_cast<float>(b.cx()), cy = static_cast<float>(b.y + ui.px(130));
        Rect bt{static_cast<int32_t>(cx) - ui.px(60), static_cast<int32_t>(cy) - ui.px(60), ui.px(120), ui.px(120)};
        bool hv = ui.hot(bt, Hit::APP, app_ctrl(WIN_LANTERNA, C_LIGAR));
        if (ligada_) for (int i = 3; i > 0; --i) g.fill_circle(cx, cy, static_cast<float>(ui.px(60 + i * 14)), rgba(luz.r, luz.g, luz.b, static_cast<uint8_t>(on ? 26 : 8)));
        g.fill_circle(cx, cy, static_cast<float>(ui.px(60)), ligada_ ? rgba(255, 255, 255) : (hv ? rgba(60, 60, 70) : rgba(40, 40, 48)));
        g.icon_center(bt, ui.px(56), gfont::ICON_FLASHLIGHT, ligada_ ? rgba(30, 30, 30) : rgba(220, 220, 230));
        g.text_center({b.x, bt.bottom() + ui.px(10), b.w, ui.px(20)}, ligada_ ? "Ligada · Espaço desliga" : "Desligada · Espaço liga", tx, ui.font(Type::body_med));
        // modos
        static constexpr const char* M[4] = {"Contínua", "SOS", "Morse", "Estroboscópio"};
        Rect sg{b.cx() - kstd::min_i32(ui.px(220), b.w / 2 - ui.px(16)), bt.bottom() + ui.px(42), kstd::min_i32(ui.px(440), b.w - ui.px(32)), ui.px(30)};
        // v4.5 a11y: se algum modo nao cabe na sua guia (escala alta), as guias vao em 2 linhas de 2
        bool fit4 = true;
        for (int i = 0; i < 4; ++i) if (g.text_width(M[i], ui.font(Type::caption_med)) > sg.w / 4 - ui.px(8)) fit4 = false;
        if (fit4) ui.segmented(sg, M, 4, modo_, Hit::APP, app_ctrl(WIN_LANTERNA, C_MODO));
        else {
            ui.segmented(sg, M, 2, modo_ < 2 ? modo_ : -1, Hit::APP, app_ctrl(WIN_LANTERNA, C_MODO));
            sg.y += sg.h + ui.px(6);
            ui.segmented(sg, M + 2, 2, modo_ >= 2 ? modo_ - 2 : -1, Hit::APP, app_ctrl(WIN_LANTERNA, C_MODO + 2));
        }
        int32_t y = sg.bottom() + ui.px(20);
        y = slider(ui, b, y, 0, "Brilho", brilho_ * 100, "%", (brilho_ - 0.05f) / 0.95f, tx, tx2);
        y = slider(ui, b, y, 1, "Temperatura", kelvin_, " K", (kelvin_ - 2700) / 3800, tx, tx2);
        if (modo_ == ESTROBO) {
            y = slider(ui, b, y, 2, "Frequência", hz_, " Hz", (hz_ - 1) / (estrobo_livre_ ? 19.0f : 2.0f), tx, tx2);
            ui.button({sl_x_, y, ui.px(260), ui.px(28)}, estrobo_livre_ ? "Voltar ao limite seguro (3 Hz)" : "Liberar até 20 Hz (risco fotossensível)", Hit::APP, app_ctrl(WIN_LANTERNA, C_LIBERAR), estrobo_livre_ ? Ui::Btn::SECONDARY : Ui::Btn::DANGER);
            y += ui.px(38);
        } else if (modo_ == MORSE) {
            Rect tf{sl_x_, y, sl_w_, ui.px(30)};
            ui.text_field(tf, txt_.buf, "Texto em Morse (ex.: SOCORRO)", txt_.focus);
            ui.hot(tf, Hit::APP, app_ctrl(WIN_LANTERNA, C_TEXTO));
            y += ui.px(40);
        }
        if (modo_ == SOS || modo_ == MORSE) {
            char d[96] = "Morse ITU: ponto "; kstd::cat_u64(d, unidade_ms(), sizeof(d)); kstd::strcat_safe(d, " ms, traço ", sizeof(d)); kstd::cat_u64(d, 3 * unidade_ms(), sizeof(d)); kstd::strcat_safe(d, " ms", sizeof(d));
            g.text(sl_x_, y, d, tx2, ui.font(Type::caption)); y += ui.px(20);
        }
        ui.button({sl_x_, y, ui.px(260), ui.px(28)}, led_ ? "LEDs do teclado: piscando junto" : "Piscar LEDs do teclado também", Hit::APP, app_ctrl(WIN_LANTERNA, C_LED), led_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        (void)t;
    }

private:
    uint32_t unidade_ms() const { return 200; }
    void alternar() { ligada_ = !ligada_; if (!ligada_ && led_) hal::kbd_leds(0); ultimo_ = !estado(now_); redraw(); }
    void recompilar() {
        if (modo_ == SOS) n_ = lanterna::compilar("SOS", seq_, 128);
        else if (modo_ == MORSE) n_ = lanterna::compilar(txt_.len ? txt_.buf : "SOS", seq_, 128);
        else if (modo_ == ESTROBO) { seq_[0] = 1; seq_[1] = -1; n_ = 2; }
    }
    bool estado(uint64_t now) const {
        if (!ligada_) return false;
        if (modo_ == CONTINUO) return true;
        if (modo_ == ESTROBO) { uint32_t per = static_cast<uint32_t>(1000.0f / hz_); return (now % per) < per / 2; }
        return lanterna::aceso(seq_, n_, unidade_ms(), now);
    }
    int32_t slider(Ui& ui, Rect b, int32_t y, int id, const char* rot, float val, const char* un, float frac, Color tx, Color tx2) {
        Compositor& g = *ui.g;
        sl_w_ = kstd::min_i32(ui.px(420), b.w - ui.px(48)); sl_x_ = b.cx() - sl_w_ / 2;
        char v[32] = ""; kstd::cat_u64(v, static_cast<uint64_t>(val + 0.5f), sizeof(v)); kstd::strcat_safe(v, un, sizeof(v));
        g.text(sl_x_, y, rot, tx, ui.font(Type::body_med)); g.text_right(sl_x_ + sl_w_, y, v, tx2, ui.font(Type::body));
        Rect tr{sl_x_, y + ui.px(24), sl_w_, ui.px(6)};
        ui.hot({tr.x, tr.y - ui.px(10), tr.w, tr.h + ui.px(20)}, Hit::APP, app_ctrl(WIN_LANTERNA, C_BRILHO + id));
        g.fill_round(tr, ui.px(3), rgba(128, 128, 128, 90));
        frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
        g.fill_round({tr.x, tr.y, static_cast<int32_t>(tr.w * frac), tr.h}, ui.px(3), ui.t->accent);
        g.fill_circle(static_cast<float>(tr.x + tr.w * frac), static_cast<float>(tr.cy()), static_cast<float>(ui.px(9)), rgba(255, 255, 255));
        return y + ui.px(48);
    }

    bool ligada_ = false, ultimo_ = false, estrobo_livre_ = false, led_ = false;
    int modo_ = CONTINUO, n_ = 0, arrasto_ = -1;
    int8_t seq_[128]{};
    float brilho_ = 1.0f, kelvin_ = 5600, hz_ = 2;
    int32_t sl_x_ = 0, sl_w_ = 1;
    uint64_t now_ = 0;
    LineEdit<48> txt_{};
};
