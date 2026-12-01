#pragma once
// Calculadora do GiraOS Elite 1.0: teclado numerico, historico, expressoes
// com precedencia (+ - * / % ^, parenteses, raiz, pi) e virgula decimal.
#include "../app_base.hpp"

class CalcApp final : public App {
public:
    // ---------------------------------------------------------------- avaliador
    struct Parser {
        const char* p;
        bool ok = true;
        void ws() { while (*p == ' ') ++p; }
        double number() {
            double v = 0; bool any = false;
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
            if (kstd::starts_with(p, "pi")) { p += 2; return 3.14159265358979323846; }
            if (kstd::starts_with(p, "sqrt") || kstd::starts_with(p, "raiz")) {
                p += 4; double v = primary();
                if (v < 0) { ok = false; return 0; }
                return kmath::sqrt(v);
            }
            if (static_cast<uint8_t>(p[0]) == 0xE2 && static_cast<uint8_t>(p[1]) == 0x88 && static_cast<uint8_t>(p[2]) == 0x9A) { // √
                p += 3; double v = primary(); if (v < 0) { ok = false; return 0; } return kmath::sqrt(v);
            }
            return number();
        }
        double power() {
            double b = primary();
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
        double expr() {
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
    };

    // true se 's' e uma expressao numerica com ao menos um operador.
    static bool eval_expr(const char* s, double& out) {
        bool digit = false, op = false;
        for (const char* q = s; *q; ++q) {
            char c = *q;
            if (c >= '0' && c <= '9') digit = true;
            else if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '%' || c == '(' || c == 'x' || c == 'X') op = true;
            else if (c == ' ' || c == '.' || c == ',' || c == ')' || c == 'p' || c == 'i') {}
            else if (static_cast<uint8_t>(c) >= 0x80) op = true; // × ÷ − √
            else if (kstd::starts_with(q, "sqrt") || kstd::starts_with(q, "raiz")) { op = true; q += 3; }
            else return false;
        }
        if (!digit || !op) return false;
        Parser ps{s};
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

    // ---------------------------------------------------------------- App
    bool key(const InputEvent& ev) override {
        if (ev.key == Key::ENTER) { press('='); return true; }
        if (ev.key == Key::BACKSPACE) { press('<'); return true; }
        if (ev.key == Key::ESC || ev.key == Key::DEL) { press('C'); return true; }
        if (ev.key != Key::CHAR || (ev.mods & Mod::CTRL)) return false;
        uint32_t c = ev.cp;
        if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '^' || c == '(' || c == ')' || c == '.' || c == ',') { press(static_cast<char>(c)); return true; }
        if (c == '=') { press('='); return true; }
        if (c == 'x' || c == 'X') { press('*'); return true; }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl >= 0 && ctrl < 20) press(KEYS[ctrl]);
        else if (ctrl >= 100 && ctrl < 100 + HIST) { int i = ctrl - 100; if (hist_[i][0]) { const char* eq = hist_res_[i]; set_expression(eq); } }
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
        // visor
        Rect disp = {main.x + pad, main.y + pad, main.w - 2 * pad, ui.px(104)};
        g.text_right(disp.right() - ui.px(6), disp.y + ui.px(6), expr_[0] ? expr_ : " ", t.text2, ui.font(Type::body));
        Font big = ui.font(Font{40, Weight::LIGHT, false});
        int32_t tw = g.text_width(shown_, big);
        if (tw > disp.w - ui.px(10)) big = ui.font(Font{26, Weight::LIGHT, false});
        g.text_right(disp.right() - ui.px(6), disp.y + ui.px(38), shown_, error_ ? t.red : t.text, big);
        // teclado
        Rect kp = {main.x + pad, disp.bottom() + ui.px(8), main.w - 2 * pad, main.bottom() - disp.bottom() - ui.px(8) - pad};
        int32_t gap = ui.px(6);
        int32_t cw = (kp.w - 3 * gap) / 4, ch = (kp.h - 4 * gap) / 5;
        for (int i = 0; i < 20; ++i) {
            if (KEYS[i] == 0) continue;
            int r = i / 4, c = i % 4;
            Rect k = {kp.x + c * (cw + gap), kp.y + r * (ch + gap), cw, ch};
            if (KEYS[i] == '0') k.w = 2 * cw + gap;
            if (i == 17) continue; // ocupado pelo 0 largo
            bool op = KEYS[i] == '/' || KEYS[i] == '*' || KEYS[i] == '-' || KEYS[i] == '+';
            bool eq = KEYS[i] == '=';
            bool fn = KEYS[i] == 'C' || KEYS[i] == '<' || KEYS[i] == '%';
            bool hv = ui.hot(k, Hit::APP, app_ctrl(WIN_CALC, i));
            Color fill = eq ? (hv ? t.accent_hover : t.accent) : (op ? (t.dark ? rgba(58, 58, 66) : rgba(232, 232, 238)) : (fn ? (t.dark ? rgba(48, 48, 56) : rgba(238, 238, 243)) : t.card));
            if (hv && !eq) fill = lighten(fill, t.dark ? 20 : 0);
            if (hv && !eq && !t.dark) fill = darken(fill, 10);
            g.fill_round(k, ui.px(8), fill);
            g.stroke_round(k, ui.px(8), t.border);
            Font kf = ui.font(Font{20, op || eq ? Weight::MEDIUM : Weight::REGULAR, false});
            g.text_center(k, LABELS[i], eq ? t.on_accent : (op ? (t.dark ? t.accent_text : t.accent) : t.text), kf);
        }
        // historico
        if (side) {
            Rect h = {main.right(), b.y, b.right() - main.right(), b.h};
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
    }

private:
    static constexpr int HIST = 10;
    static constexpr char KEYS[20] = {'C', '<', '%', '/', '7', '8', '9', '*', '4', '5', '6', '-', '1', '2', '3', '+', '0', 0, ',', '='};
    static constexpr const char* LABELS[20] = {"C", "⌫", "%", "÷", "7", "8", "9", "×", "4", "5", "6", "−", "1", "2", "3", "+", "0", "", ",", "="};

    void press(char k) {
        size_t n = kstd::strlen(expr_);
        if (k == 'C') { expr_[0] = 0; fresh_ = false; return; }
        if (k == '<') { if (fresh_) { expr_[0] = 0; fresh_ = false; return; } if (n) expr_[n - 1] = 0; return; }
        if (k == '=') {
            double v;
            if (expr_[0] && eval_expr(expr_, v)) {
                for (int i = HIST - 1; i > 0; --i) { kstd::strcpy_safe(hist_[i], hist_[i - 1], sizeof(hist_[i])); kstd::strcpy_safe(hist_res_[i], hist_res_[i - 1], sizeof(hist_res_[i])); }
                kstd::strcpy_safe(hist_[0], expr_, sizeof(hist_[0]));
                kstd::strcat_safe(hist_[0], " =", sizeof(hist_[0]));
                char num[48];
                format_raw(v, num, sizeof(num));
                format_number(v, hist_res_[0], sizeof(hist_res_[0]));
                kstd::strcpy_safe(expr_, num, sizeof(expr_));
                fresh_ = true;
            }
            return;
        }
        bool is_op = k == '+' || k == '-' || k == '*' || k == '/' || k == '%' || k == '^';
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
        Parser ps{expr_};
        v = ps.expr();
        ps.ws();
        if (ps.ok && !*ps.p && v == v) format_number(v, shown_, sizeof(shown_));
        else {
            // expressao incompleta: mostra o ultimo numero digitado
            const char* last = expr_;
            for (const char* q = expr_; *q; ++q) if (!((*q >= '0' && *q <= '9') || *q == ',' || *q == '.')) last = q + 1;
            if (*last) kstd::strcpy_safe(shown_, last, sizeof(shown_));
            else { kstd::strcpy_safe(shown_, ps.ok ? "…" : "Erro", sizeof(shown_)); error_ = !ps.ok && last != expr_ && !*last ? false : !ps.ok; }
        }
    }

    char expr_[96]{};
    char shown_[64] = "0";
    bool fresh_ = false;
    bool error_ = false;
    char hist_[HIST][96]{};
    char hist_res_[HIST][64]{};
};
