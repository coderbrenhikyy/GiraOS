#pragma once
// Calculadora do GiraOS Elite 1.0: teclado numerico, historico, expressoes
// com precedencia (+ - * / % ^, parenteses, raiz, pi) e virgula decimal.
#include "../app_base.hpp"

class CalcApp final : public App {
public:
    enum Mode : uint8_t { MODE_STD = 0, MODE_SCI = 1, MODE_PROG = 2 };

    // ---------------------------------------------------------------- avaliador
    struct Parser {
        const char* p;
        bool deg = true;
        bool ok = true;
        void ws() { while (*p == ' ') ++p; }
        double number() {
            double v = 0; bool any = false;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                p += 2;
                uint64_t h = 0;
                while ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) {
                    char c = *p++;
                    uint64_t d = static_cast<uint64_t>(c <= '9' ? c - '0' : (c <= 'F' ? c - 'A' + 10 : c - 'a' + 10));
                    h = (h << 4) | d;
                    any = true;
                }
                if (!any) ok = false;
                return static_cast<double>(h);
            }
            while (*p >= '0' && *p <= '9') { v = v * 10 + (*p++ - '0'); any = true; }
            if (*p == '.' || *p == ',') {
                ++p;
                double f = 0.1;
                while (*p >= '0' && *p <= '9') { v += (*p++ - '0') * f; f *= 0.1; any = true; }
            }
            if (!any) ok = false;
            return v;
        }
        double primary() {
            ws();
            if (*p == '(') { ++p; double v = expr(); ws(); if (*p == ')') ++p; else ok = false; return v; }
            if (*p == '-') { ++p; return -primary(); }
            if (*p == '+') { ++p; return primary(); }
            if (*p == '~') { ++p; return static_cast<double>(~static_cast<int64_t>(primary())); }
            if (kstd::starts_with(p, "pi")) { p += 2; return kmath::PI; }
            if (kstd::starts_with(p, "sin") || kstd::starts_with(p, "sen")) {
                p += 3; double v = primary();
                return kmath::sin(deg ? v * (kmath::PI / 180.0) : v);
            }
            if (kstd::starts_with(p, "cos")) {
                p += 3; double v = primary();
                return kmath::cos(deg ? v * (kmath::PI / 180.0) : v);
            }
            if (kstd::starts_with(p, "tan")) {
                p += 3; double v = primary();
                double r = deg ? v * (kmath::PI / 180.0) : v;
                double c = kmath::cos(r);
                if (kmath::fabs(c) < 1e-12) { ok = false; return 0; }
                return kmath::sin(r) / c;
            }
            if (kstd::starts_with(p, "log")) {
                p += 3; double v = primary();
                if (v <= 0) { ok = false; return 0; }
                return kmath::log(v) / 2.30258509299404568402;
            }
            if (kstd::starts_with(p, "ln")) {
                p += 2; double v = primary();
                if (v <= 0) { ok = false; return 0; }
                return kmath::log(v);
            }
            if (kstd::starts_with(p, "exp")) { p += 3; return kmath::exp(primary()); }
            if (kstd::starts_with(p, "abs")) { p += 3; return kmath::fabs(primary()); }
            if (kstd::starts_with(p, "sqrt") || kstd::starts_with(p, "raiz")) {
                p += 4; double v = primary();
                if (v < 0) { ok = false; return 0; }
                return kmath::sqrt(v);
            }
            if (static_cast<uint8_t>(p[0]) == 0xE2 && static_cast<uint8_t>(p[1]) == 0x88 && static_cast<uint8_t>(p[2]) == 0x9A) { // √
                p += 3; double v = primary(); if (v < 0) { ok = false; return 0; } return kmath::sqrt(v);
            }
            if (*p == 'e' && !(p[1] >= 'a' && p[1] <= 'z')) { ++p; return 2.71828182845904523536; }
            return number();
        }
        double postfix() {
            double v = primary();
            ws();
            while (*p == '!') {
                ++p;
                if (v < 0 || v > 20 || v != kmath::floor(v)) { ok = false; return 0; }
                double f = 1;
                for (int i = 2; i <= static_cast<int>(v); ++i) f *= i;
                v = f;
                ws();
            }
            return v;
        }
        double power() {
            double b = postfix();
            ws();
            if (*p == '^') { ++p; double e = power(); return kmath::pow(b, e); }
            return b;
        }
        double term() {
            double v = power();
            for (;;) {
                ws();
                if (*p == '*' || *p == 'x' || *p == 'X') { ++p; v *= power(); }
                else if (static_cast<uint8_t>(p[0]) == 0xC3 && static_cast<uint8_t>(p[1]) == 0x97) { p += 2; v *= power(); } // ×
                else if (*p == '/') { ++p; double d = power(); if (d == 0) ok = false; else v /= d; }
                else if (static_cast<uint8_t>(p[0]) == 0xC3 && static_cast<uint8_t>(p[1]) == 0xB7) { p += 2; double d = power(); if (d == 0) ok = false; else v /= d; } // ÷
                else if (*p == '%') { ++p; ws(); if ((*p >= '0' && *p <= '9') || *p == '(') { double d = power(); if (d == 0) ok = false; else v = v - d * static_cast<double>(static_cast<int64_t>(v / d)); } else v /= 100; }
                else break;
            }
            return v;
        }
        double addsub() {
            double v = term();
            for (;;) {
                ws();
                if (*p == '+') { ++p; v += term(); }
                else if (*p == '-') { ++p; v -= term(); }
                else if (static_cast<uint8_t>(p[0]) == 0xE2 && static_cast<uint8_t>(p[1]) == 0x88 && static_cast<uint8_t>(p[2]) == 0x92) { p += 3; v -= term(); } // −
                else break;
            }
            return v;
        }
        double shift_op() {
            double v = addsub();
            for (;;) {
                ws();
                if (p[0] == '<' && p[1] == '<') { p += 2; int s = static_cast<int>(addsub()) & 63; v = static_cast<double>(static_cast<int64_t>(static_cast<uint64_t>(static_cast<int64_t>(v)) << s)); }
                else if (p[0] == '>' && p[1] == '>') { p += 2; int s = static_cast<int>(addsub()) & 63; v = static_cast<double>(static_cast<int64_t>(v) >> s); }
                else break;
            }
            return v;
        }
        double expr() {
            double v = shift_op();
            for (;;) {
                ws();
                if (*p == '&') { ++p; v = static_cast<double>(static_cast<int64_t>(v) & static_cast<int64_t>(shift_op())); }
                else if (*p == '|') { ++p; v = static_cast<double>(static_cast<int64_t>(v) | static_cast<int64_t>(shift_op())); }
                else break;
            }
            return v;
        }
    };

    // true se 's' e uma expressao numerica com ao menos um operador ou funcao.
    static bool eval_expr(const char* s, double& out, bool deg = true) {
        bool digit = false, op = false;
        for (const char* q = s; *q; ++q) {
            char c = *q;
            if (c >= '0' && c <= '9') digit = true;
            else if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '%' || c == '(' || c == 'x' || c == 'X' || c == '!' || c == '&' || c == '|' || c == '~' || c == '<' || c == '>') op = true;
            else if (c == ' ' || c == '.' || c == ',' || c == ')') {}
            else if (static_cast<uint8_t>(c) >= 0x80) op = true;
            else if (kstd::starts_with(q, "sqrt") || kstd::starts_with(q, "raiz")) { op = true; q += 3; }
            else if (kstd::starts_with(q, "sin") || kstd::starts_with(q, "sen") || kstd::starts_with(q, "cos") || kstd::starts_with(q, "tan") || kstd::starts_with(q, "log") || kstd::starts_with(q, "exp") || kstd::starts_with(q, "abs")) { op = true; q += 2; }
            else if (kstd::starts_with(q, "ln")) { op = true; q += 1; }
            else if (kstd::starts_with(q, "pi")) { digit = true; q += 1; }
            else if (c == 'e') { digit = true; }
            else if ((c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) { digit = true; }
            else return false;
        }
        if (!digit || !op) return false;
        Parser ps{s, deg};
        double v = ps.expr();
        ps.ws();
        if (!ps.ok || *ps.p) return false;
        if (v != v || v > 1e300 || v < -1e300) return false;
        out = v;
        return true;
    }

    // Formato pt-BR: 1.234.567,89 (ate 10 casas, sem zeros a direita).
    static void format_number(double v, char* out, size_t n) {
        out[0] = 0;
        if (v != v) { kstd::strcpy_safe(out, "Erro", n); return; }
        bool neg = v < 0;
        if (neg) v = -v;
        if (v >= 1e15) { kstd::strcpy_safe(out, neg ? "-" : "", n); kstd::strcat_safe(out, "muito grande", n); return; }
        uint64_t ip = static_cast<uint64_t>(v);
        double frac = v - static_cast<double>(ip);
        int decs = 10;
        uint64_t scale = 10000000000ULL;
        uint64_t fp = static_cast<uint64_t>(frac * static_cast<double>(scale) + 0.5);
        if (fp >= scale) { ++ip; fp -= scale; }
        while (decs > 0 && fp % 10 == 0) { fp /= 10; --decs; }
        char digits[32];
        kstd::u64_to_str(ip, digits);
        size_t L = kstd::strlen(digits);
        char grp[48];
        size_t k = 0;
        for (size_t i = 0; i < L; ++i) {
            grp[k++] = digits[i];
            size_t rem = L - i - 1;
            if (rem && rem % 3 == 0) grp[k++] = '.';
        }
        grp[k] = 0;
        if (neg && (ip || fp)) kstd::strcat_safe(out, "-", n);
        kstd::strcat_safe(out, grp, n);
        if (decs > 0) {
            kstd::strcat_safe(out, ",", n);
            char f[16];
            kstd::u64_to_str(fp, f);
            for (int z = static_cast<int>(kstd::strlen(f)); z < decs; ++z) kstd::strcat_safe(out, "0", n);
            kstd::strcat_safe(out, f, n);
        }
    }

    // Expressao vinda de fora (busca universal): o proximo digito recomeca, um operador continua.
    void set_expression(const char* s) { kstd::strcpy_safe(expr_, s, sizeof(expr_)); fresh_ = true; }
    const char* expression() const { return expr_; }
    const char* display() { refresh(); return shown_; }
    Mode mode() const { return mode_; }
    void set_mode(Mode m) { mode_ = m; }
    bool deg_mode() const { return deg_; }
    int64_t prog_value() const { return prog_val_; }

    // ---------------------------------------------------------------- App
    bool key(const InputEvent& ev) override {
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        if (ev.key == Key::CHAR && ctrl) {
            uint32_t k = ev.cp | 0x20;
            if (k == 'c') { refresh(); kbuf& cb = clipboard(); cb.clear(); cb.append(shown_); return true; }
            if (k == 'v') {
                const kbuf& cb = clipboard();
                for (size_t i = 0; i < cb.size; ++i) {
                    char c = cb.data[i];
                    if ((c >= '0' && c <= '9') || c == ',' || c == '.' || c == '+' || c == '-' || c == '*' || c == '/' || c == '(' || c == ')') press(c);
                }
                return true;
            }
            return false;
        }
        if (ev.key == Key::ENTER) { press('='); return true; }
        if (ev.key == Key::BACKSPACE) { press('<'); return true; }
        if (ev.key == Key::ESC || ev.key == Key::DEL) { press('C'); return true; }
        if (ev.key != Key::CHAR) return false;
        uint32_t c = ev.cp;
        if (mode_ == MODE_PROG) {
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) { prog_digit(static_cast<char>(c)); return true; }
            if (c == '+' || c == '-' || c == '*' || c == '/' || c == '&' || c == '|' || c == '^' || c == '~') { prog_op(static_cast<char>(c)); return true; }
            if (c == '=') { prog_eval(); return true; }
            return false;
        }
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '^' || c == '(' || c == ')' || c == '.' || c == ',' || c == '!') { press(static_cast<char>(c)); return true; }
        if (c == '=') { press('='); return true; }
        if (c == 'x' || c == 'X') { press('*'); return true; }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl >= 0 && ctrl < 20) press(KEYS[ctrl]);
        else if (ctrl >= 100 && ctrl < 100 + HIST) { int i = ctrl - 100; if (hist_raw_[i][0]) set_expression(hist_raw_[i]); }
        else if (ctrl >= 200 && ctrl <= 202) { mode_ = static_cast<Mode>(ctrl - 200); }
        else if (ctrl >= 300 && ctrl < 312) { sci_press(ctrl - 300); }
        else if (ctrl >= 400 && ctrl < 404) { prog_base_ = ctrl - 400; }
        else if (ctrl >= 410 && ctrl < 438) { prog_btn(ctrl - 410); }
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        refresh();
        bool side = b.w >= ui.px(560);
        Rect main = side ? Rect{b.x, b.y, b.w - ui.px(220), b.h} : b;
        int32_t pad = ui.px(12);
        // seletor de modo (Padrao | Cientifica | Programador)
        Rect mrow = {main.x + pad, main.y + ui.px(8), main.w - 2 * pad, ui.px(28)};
        static constexpr const char* MODES[3] = {"Padrão", "Científica", "Programador"};
        int32_t mw = (mrow.w - ui.px(8)) / 3;
        for (int i = 0; i < 3; ++i) {
            Rect mr = {mrow.x + i * (mw + ui.px(4)), mrow.y, mw, mrow.h};
            bool act = static_cast<int>(mode_) == i;
            bool hv = ui.hot(mr, Hit::APP, app_ctrl(WIN_CALC, 200 + i));
            g.fill_round(mr, ui.px(6), act ? t.accent : (hv ? t.hover : t.card));
            g.text_center(mr, MODES[i], act ? t.on_accent : t.text2, ui.font(Type::caption));
        }
        if (mode_ == MODE_PROG) {
            render_programmer(ui, {main.x + pad, mrow.bottom() + ui.px(8), main.w - 2 * pad, main.bottom() - mrow.bottom() - ui.px(8) - pad});
            if (side) render_history(ui, {main.right(), b.y, b.right() - main.right(), b.h});
            return;
        }
        // visor
        Rect disp = {main.x + pad, mrow.bottom() + ui.px(6), main.w - 2 * pad, ui.px(86)};
        g.text_right(disp.right() - ui.px(6), disp.y + ui.px(4), expr_[0] ? expr_ : " ", t.text2, ui.font(Type::body));
        Font big = ui.font(Font{38, Weight::LIGHT, false});
        int32_t tw = g.text_width(shown_, big);
        if (tw > disp.w - ui.px(10)) big = ui.font(Font{24, Weight::LIGHT, false});
        g.text_right(disp.right() - ui.px(6), disp.y + ui.px(32), shown_, error_ ? t.red : t.text, big);
        int32_t kp_top = disp.bottom() + ui.px(6);
        int32_t gap = ui.px(5);
        // faixa cientifica (2 linhas x 6 funcoes)
        if (mode_ == MODE_SCI) {
            static const char* SCI_L[12] = {"DEG", "sin", "cos", "tan", "sqrt", "x²", "ln", "log", "pi", "(", ")", "n!"};
            int32_t sh = ui.px(32);
            int32_t sw = (main.w - 2 * pad - 5 * gap) / 6;
            for (int i = 0; i < 12; ++i) {
                int r = i / 6, c = i % 6;
                Rect sr = {main.x + pad + c * (sw + gap), kp_top + r * (sh + gap), sw, sh};
                bool hv = ui.hot(sr, Hit::APP, app_ctrl(WIN_CALC, 300 + i));
                Color fill = (i == 0 && !deg_) ? t.accent : (hv ? t.hover : t.card);
                g.fill_round(sr, ui.px(6), fill);
                g.stroke_round(sr, ui.px(6), t.border);
                const char* lb = (i == 0) ? (deg_ ? "DEG" : "RAD") : SCI_L[i];
                g.text_center(sr, lb, (i == 0 && !deg_) ? t.on_accent : t.text, ui.font(Type::caption));
            }
            kp_top += 2 * (sh + gap) + ui.px(4);
        }
        // teclado padrao (preserva IDs 0..19)
        Rect kp = {main.x + pad, kp_top, main.w - 2 * pad, main.bottom() - kp_top - pad};
        int32_t cw = (kp.w - 3 * gap) / 4, ch = (kp.h - 4 * gap) / 5;
        for (int i = 0; i < 20; ++i) {
            if (KEYS[i] == 0) continue;
            int r = i / 4, c = i % 4;
            Rect k = {kp.x + c * (cw + gap), kp.y + r * (ch + gap), cw, ch};
            if (KEYS[i] == '0') k.w = 2 * cw + gap;
            if (i == 17) continue;
            bool op = KEYS[i] == '/' || KEYS[i] == '*' || KEYS[i] == '-' || KEYS[i] == '+';
            bool eq = KEYS[i] == '=';
            bool fn = KEYS[i] == 'C' || KEYS[i] == '<' || KEYS[i] == '%';
            bool hv = ui.hot(k, Hit::APP, app_ctrl(WIN_CALC, i));
            Color fill = eq ? (hv ? t.accent_hover : t.accent) : (op ? (t.dark ? rgba(58, 58, 66) : rgba(232, 232, 238)) : (fn ? (t.dark ? rgba(48, 48, 56) : rgba(238, 238, 243)) : t.card));
            if (hv && !eq) fill = lighten(fill, t.dark ? 20 : 0);
            if (hv && !eq && !t.dark) fill = darken(fill, 10);
            g.fill_round(k, ui.px(8), fill);
            g.stroke_round(k, ui.px(8), t.border);
            Font kf = ui.font(Font{18, op || eq ? Weight::MEDIUM : Weight::REGULAR, false});
            g.text_center(k, LABELS[i], eq ? t.on_accent : (op ? (t.dark ? t.accent_text : t.accent) : t.text), kf);
        }
        if (side) render_history(ui, {main.right(), b.y, b.right() - main.right(), b.h});
    }

private:
    static constexpr int HIST = 10;
    static constexpr char KEYS[20] = {'C', '<', '%', '/', '7', '8', '9', '*', '4', '5', '6', '-', '1', '2', '3', '+', '0', 0, ',', '='};
    static constexpr const char* LABELS[20] = {"C", "←", "%", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "0", "", ",", "="};

    void render_history(Ui& ui, Rect h) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(h, t.window_alt);
        g.vline(h.x, h.y, h.bottom(), t.divider);
        g.text(h.x + ui.px(14), h.y + ui.px(12), "Histórico", t.text, ui.font(Type::body_bold));
        int32_t y = h.y + ui.px(42);
        bool any = false;
        for (int i = 0; i < HIST; ++i) {
            if (!hist_[i][0]) continue;
            any = true;
            Rect row = {h.x + ui.px(6), y, h.w - ui.px(12), ui.px(50)};
            if (row.bottom() > h.bottom()) break;
            bool hv = ui.hot(row, Hit::APP, app_ctrl(WIN_CALC, 100 + i));
            if (hv) g.fill_round(row, ui.px(6), t.hover);
            g.text_right(row.right() - ui.px(8), row.y + ui.px(4), hist_[i], t.text2, ui.font(Type::caption));
            g.text_right(row.right() - ui.px(8), row.y + ui.px(22), hist_res_[i], t.text, ui.font(Font{17, Weight::MEDIUM, false}));
            y += ui.px(54);
        }
        if (!any) g.text(h.x + ui.px(14), y, "Ainda não há histórico", t.text3, ui.font(Type::body));
    }

    static void fmt_base(uint64_t v, int base, char* out, size_t n) {
        static const char DIG[] = "0123456789ABCDEF";
        char tmp[72];
        int k = 0;
        if (v == 0) tmp[k++] = '0';
        else { while (v && k < 64) { tmp[k++] = DIG[v % static_cast<uint64_t>(base)]; v /= static_cast<uint64_t>(base); } }
        size_t o = 0;
        for (int i = k - 1; i >= 0 && o + 1 < n; --i) {
            out[o++] = tmp[i];
            if (base == 2 && i > 0 && i % 4 == 0 && o + 1 < n) out[o++] = ' ';
        }
        out[o] = 0;
    }

    void render_programmer(Ui& ui, Rect r) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        uint64_t u = static_cast<uint64_t>(prog_val_);
        static constexpr const char* BN[4] = {"HEX", "DEC", "OCT", "BIN"};
        static constexpr int BV[4] = {16, 10, 8, 2};
        int32_t y = r.y;
        Font mf = ui.font(Font{13, Weight::MEDIUM, true});
        for (int i = 0; i < 4; ++i) {
            Rect row = {r.x, y, r.w, ui.px(26)};
            bool sel = prog_base_ == i;
            bool hv = ui.hot(row, Hit::APP, app_ctrl(WIN_CALC, 400 + i));
            g.fill_round(row, ui.px(5), sel ? with_alpha(t.accent, 36) : (hv ? t.hover : t.card));
            if (sel) g.fill_rect(row.x, row.y + ui.px(4), ui.px(3), row.h - ui.px(8), t.accent);
            g.text(row.x + ui.px(10), g.vcenter(row, mf), BN[i], sel ? t.accent_text : t.text2, mf);
            char val[80];
            if (i == 1) kstd::i64_to_str(prog_val_, val);
            else fmt_base(u, BV[i], val, sizeof(val));
            g.text_right(row.right() - ui.px(8), g.vcenter(row, mf), val, t.text, mf);
            y += ui.px(29);
        }
        y += ui.px(6);
        static const char* PB[24] = {
            "A", "B", "C", "AND", "OR", "XOR",
            "D", "E", "F", "NOT", "<<", ">>",
            "7", "8", "9", "C", "←", "÷",
            "4", "5", "6", "1", "2", "3"
        };
        int32_t gap = ui.px(5);
        int32_t cw = (r.w - 5 * gap) / 6;
        int32_t bh = kstd::max_i32(ui.px(28), (r.bottom() - y - 4 * gap) / 5);
        for (int i = 0; i < 24; ++i) {
            int rr = i / 6, cc = i % 6;
            Rect k = {r.x + cc * (cw + gap), y + rr * (bh + gap), cw, bh};
            bool hv = ui.hot(k, Hit::APP, app_ctrl(WIN_CALC, 410 + i));
            g.fill_round(k, ui.px(6), hv ? t.hover : t.card);
            g.stroke_round(k, ui.px(6), t.border);
            g.text_center(k, PB[i], t.text, ui.font(Type::caption));
        }
        int32_t by = y + 4 * (bh + gap);
        static const char* B5[4] = {"0", "+", "−", "="};
        int32_t w4 = (r.w - 3 * gap) / 4;
        for (int i = 0; i < 4; ++i) {
            Rect k = {r.x + i * (w4 + gap), by, w4, bh};
            bool eq = i == 3;
            bool hv = ui.hot(k, Hit::APP, app_ctrl(WIN_CALC, 434 + i));
            g.fill_round(k, ui.px(6), eq ? (hv ? t.accent_hover : t.accent) : (hv ? t.hover : t.card));
            g.stroke_round(k, ui.px(6), t.border);
            g.text_center(k, B5[i], eq ? t.on_accent : t.text, ui.font(Type::body_bold));
        }
    }

    void prog_digit(char c) {
        int base = prog_base_ == 0 ? 16 : (prog_base_ == 1 ? 10 : (prog_base_ == 2 ? 8 : 2));
        int d = (c >= '0' && c <= '9') ? (c - '0') : ((c >= 'A' && c <= 'F') ? (c - 'A' + 10) : (c - 'a' + 10));
        if (d < 0 || d >= base) return;
        if (prog_fresh_) { prog_val_ = 0; prog_fresh_ = false; }
        prog_val_ = static_cast<int64_t>(static_cast<uint64_t>(prog_val_) * static_cast<uint64_t>(base) + static_cast<uint64_t>(d));
    }
    void prog_op(char op) {
        if (op == '~') { prog_val_ = ~prog_val_; prog_fresh_ = true; return; }
        if (prog_op_) prog_eval();
        prog_acc_ = prog_val_;
        prog_op_ = op;
        prog_fresh_ = true;
    }
    void prog_eval() {
        if (!prog_op_) return;
        uint64_t a = static_cast<uint64_t>(prog_acc_), b = static_cast<uint64_t>(prog_val_);
        switch (prog_op_) {
            case '+': prog_val_ = static_cast<int64_t>(a + b); break;
            case '-': prog_val_ = static_cast<int64_t>(a - b); break;
            case '*': prog_val_ = static_cast<int64_t>(a * b); break;
            case '/':
                if (prog_val_ == 0) prog_val_ = 0;
                else if (prog_acc_ == (-9223372036854775807LL - 1LL) && prog_val_ == -1) prog_val_ = prog_acc_;
                else prog_val_ = prog_acc_ / prog_val_;
                break;
            case '&': prog_val_ = static_cast<int64_t>(a & b); break;
            case '|': prog_val_ = static_cast<int64_t>(a | b); break;
            case '^': prog_val_ = static_cast<int64_t>(a ^ b); break;
            case '<': prog_val_ = static_cast<int64_t>(a << (b & 63)); break;
            case '>': prog_val_ = static_cast<int64_t>(a >> (b & 63)); break;
            default: break;
        }
        prog_op_ = 0;
        prog_fresh_ = true;
    }
    void prog_btn(int id) {
        if (id >= 0 && id <= 2) { prog_digit(static_cast<char>('A' + id)); return; }
        if (id >= 6 && id <= 8) { prog_digit(static_cast<char>('D' + (id - 6))); return; }
        if (id == 3) { prog_op('&'); return; }
        if (id == 4) { prog_op('|'); return; }
        if (id == 5) { prog_op('^'); return; }
        if (id == 9) { prog_op('~'); return; }
        if (id == 10) { prog_op('<'); return; }
        if (id == 11) { prog_op('>'); return; }
        if (id >= 12 && id <= 14) { prog_digit(static_cast<char>('7' + (id - 12))); return; }
        if (id == 15) { prog_val_ = 0; prog_acc_ = 0; prog_op_ = 0; prog_fresh_ = false; return; }
        if (id == 16) { int b = prog_base_ == 0 ? 16 : (prog_base_ == 1 ? 10 : (prog_base_ == 2 ? 8 : 2)); prog_val_ = static_cast<int64_t>(static_cast<uint64_t>(prog_val_) / static_cast<uint64_t>(b)); return; }
        if (id == 17) { prog_op('/'); return; }
        if (id >= 18 && id <= 20) { prog_digit(static_cast<char>('4' + (id - 18))); return; }
        if (id >= 21 && id <= 23) { prog_digit(static_cast<char>('1' + (id - 21))); return; }
        if (id == 24) { prog_digit('0'); return; }
        if (id == 25) { prog_op('+'); return; }
        if (id == 26) { prog_op('-'); return; }
        if (id == 27) { prog_eval(); return; }
    }

    void append_token(const char* tok) {
        if (fresh_) { expr_[0] = 0; fresh_ = false; }
        kstd::strcat_safe(expr_, tok, sizeof(expr_));
    }
    void sci_press(int id) {
        switch (id) {
            case 0: deg_ = !deg_; break;
            case 1: append_token("sin("); break;
            case 2: append_token("cos("); break;
            case 3: append_token("tan("); break;
            case 4: append_token("sqrt("); break;
            case 5: fresh_ = false; kstd::strcat_safe(expr_, "^2", sizeof(expr_)); break;
            case 6: append_token("ln("); break;
            case 7: append_token("log("); break;
            case 8: append_token("pi"); break;
            case 9: append_token("("); break;
            case 10: fresh_ = false; kstd::strcat_safe(expr_, ")", sizeof(expr_)); break;
            case 11: fresh_ = false; kstd::strcat_safe(expr_, "!", sizeof(expr_)); break;
            default: break;
        }
    }

    void press(char k) {
        if (mode_ == MODE_PROG) {
            if (k == 'C') { prog_val_ = 0; prog_acc_ = 0; prog_op_ = 0; return; }
            if (k == '<') { prog_btn(16); return; }
            if (k == '=') { prog_eval(); return; }
            if (k >= '0' && k <= '9') { prog_digit(k); return; }
            if (k == '+' || k == '-' || k == '*' || k == '/') { prog_op(k); return; }
            return;
        }
        size_t n = kstd::strlen(expr_);
        if (k == 'C') { expr_[0] = 0; fresh_ = false; return; }
        if (k == '<') { if (fresh_) { expr_[0] = 0; fresh_ = false; return; } if (n) expr_[n - 1] = 0; return; }
        if (k == '=') {
            double v;
            if (expr_[0] && eval_expr(expr_, v, deg_)) {
                for (int i = HIST - 1; i > 0; --i) {
                    kstd::strcpy_safe(hist_[i], hist_[i - 1], sizeof(hist_[i]));
                    kstd::strcpy_safe(hist_res_[i], hist_res_[i - 1], sizeof(hist_res_[i]));
                    kstd::strcpy_safe(hist_raw_[i], hist_raw_[i - 1], sizeof(hist_raw_[i]));
                }
                kstd::strcpy_safe(hist_[0], expr_, sizeof(hist_[0]));
                kstd::strcat_safe(hist_[0], " =", sizeof(hist_[0]));
                char num[48];
                format_raw(v, num, sizeof(num));
                format_number(v, hist_res_[0], sizeof(hist_res_[0]));
                kstd::strcpy_safe(hist_raw_[0], num, sizeof(hist_raw_[0]));
                kstd::strcpy_safe(expr_, num, sizeof(expr_));
                fresh_ = true;
            }
            return;
        }
        bool is_op = k == '+' || k == '-' || k == '*' || k == '/' || k == '%' || k == '^' || k == '!';
        if (fresh_ && !is_op) expr_[0] = 0;
        fresh_ = false;
        n = kstd::strlen(expr_);
        if (n + 2 >= sizeof(expr_)) return;
        expr_[n] = k == '.' ? ',' : k;
        expr_[n + 1] = 0;
    }

    // Valor para reedicao (virgula decimal, sem separador de milhar).
    static void format_raw(double v, char* out, size_t n) {
        char tmp[64];
        format_number(v, tmp, sizeof(tmp));
        size_t k = 0;
        for (const char* p = tmp; *p && k + 1 < n; ++p) if (*p != '.') out[k++] = *p;
        out[k] = 0;
    }

    void refresh() {
        error_ = false;
        if (!expr_[0]) { kstd::strcpy_safe(shown_, "0", sizeof(shown_)); return; }
        double v;
        Parser ps{expr_, deg_};
        v = ps.expr();
        ps.ws();
        if (ps.ok && !*ps.p && v == v) format_number(v, shown_, sizeof(shown_));
        else {
            const char* last = expr_;
            for (const char* q = expr_; *q; ++q) if (!((*q >= '0' && *q <= '9') || *q == ',' || *q == '.')) last = q + 1;
            if (*last) kstd::strcpy_safe(shown_, last, sizeof(shown_));
            else { kstd::strcpy_safe(shown_, ps.ok ? "…" : "Erro", sizeof(shown_)); error_ = !ps.ok && last != expr_ && !*last ? false : !ps.ok; }
        }
    }

    Mode mode_ = MODE_STD;
    bool deg_ = true;
    int  prog_base_ = 1; // 0=HEX, 1=DEC, 2=OCT, 3=BIN
    int64_t prog_val_ = 0, prog_acc_ = 0;
    char prog_op_ = 0;
    bool prog_fresh_ = false;
    char expr_[96]{};
    char shown_[64] = "0";
    bool fresh_ = false;
    bool error_ = false;
    char hist_[HIST][96]{};
    char hist_res_[HIST][64]{};
    char hist_raw_[HIST][64]{};
};

