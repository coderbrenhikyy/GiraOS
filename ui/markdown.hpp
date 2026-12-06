#pragma once
#include "compositor.hpp"

// Renderizador Markdown rico: titulos (#..###), negrito, italico, `codigo`,
// blocos ``` com fundo, listas (-, *, 1.), citacoes (>), regras (---) e links.
// Layout com quebra de palavra respeitando estilos; rolagem por linhas.
namespace md {

enum Style : uint8_t { ST_NORMAL = 0, ST_BOLD = 1, ST_ITALIC = 2, ST_CODE = 4, ST_LINK = 8 };

struct Theme { Color text, accent, dim, code_bg, code_fg, link; };

class Renderer {
public:
    // Renderiza (ou apenas mede se draw=false). Retorna altura total em pixels.
    int32_t render(Compositor& g, Rect r, const char* src, size_t n, int32_t scroll_px, const Theme& th, int32_t s, bool draw = true) {
        g_ = &g; r_ = r; th_ = th; s_ = s; draw_ = draw;
        y_ = r.y - scroll_px;
        const char* p = src;
        const char* e = src + n;
        bool in_code = false;
        while (p < e) {
            const char* l = p;
            while (p < e && *p != '\n') ++p;
            const char* le = p;
            if (p < e) ++p;
            if (le > l && le[-1] == '\r') --le;
            // cerca de codigo
            const char* t = l;
            while (t < le && *t == ' ') ++t;
            if (le - t >= 3 && t[0] == '`' && t[1] == '`' && t[2] == '`') {
                in_code = !in_code;
                if (in_code) { code_lang(t + 3, le); y_ += 4 * s; }
                else y_ += 6 * s;
                continue;
            }
            if (in_code) { code_line(l, le); continue; }
            if (t == le) { y_ += 7 * s; continue; }
            int hashes = 0;
            while (t + hashes < le && t[hashes] == '#') ++hashes;
            if (hashes >= 1 && hashes <= 6 && t + hashes < le && t[hashes] == ' ') { heading(hashes, t + hashes + 1, le); continue; }
            if (le - t >= 3 && ((t[0] == '-' && t[1] == '-' && t[2] == '-') || (t[0] == '*' && t[1] == '*' && t[2] == '*') || (t[0] == '_' && t[1] == '_' && t[2] == '_'))) {
                bool only = true;
                for (const char* q = t; q < le; ++q) if (*q != t[0] && *q != ' ') only = false;
                if (only) { if (draw_) g_->hline(r.x, r.right(), y_ + 6 * s, th_.dim); y_ += 14 * s; continue; }
            }
            int indent = static_cast<int>(t - l) / 2;
            if ((t[0] == '-' || t[0] == '*' || t[0] == '+') && t + 1 < le && t[1] == ' ') { bullet(indent, nullptr, t + 2, le); continue; }
            const char* d = t;
            while (d < le && *d >= '0' && *d <= '9') ++d;
            if (d > t && d + 1 < le && (*d == '.' || *d == ')') && d[1] == ' ') {
                char num[8];
                size_t nl = static_cast<size_t>(d - t + 1) < 7 ? static_cast<size_t>(d - t + 1) : 6;
                memcpy(num, t, nl); num[nl] = 0;
                bullet(indent, num, d + 2, le);
                continue;
            }
            if (t[0] == '>') {
                const char* q = t + 1;
                if (q < le && *q == ' ') ++q;
                int32_t top = y_;
                paragraph(q, le, r.x + 14 * s, ST_ITALIC, th_.dim);
                if (draw_) g_->fill_rect(r.x + 3 * s, top - 2 * s, 3 * s, y_ - top, th_.accent);
                y_ += 3 * s;
                continue;
            }
            paragraph(t, le, r.x, ST_NORMAL, th_.text);
            y_ += 3 * s;
        }
        return y_ - (r.y - scroll_px);
    }

    uint32_t headings = 0, bullets = 0, code_lines = 0, bold_runs = 0, links = 0;

private:
    Compositor* g_ = nullptr;
    Rect r_{};
    Theme th_{};
    int32_t s_ = 1;
    bool draw_ = true;
    int32_t y_ = 0;

    bool visible(int32_t h) const { return y_ + h >= r_.y && y_ < r_.bottom(); }

    void code_lang(const char* b, const char* e) {
        if (b >= e) return;
        char lang[24];
        size_t n = static_cast<size_t>(e - b) < 23 ? static_cast<size_t>(e - b) : 23;
        memcpy(lang, b, n); lang[n] = 0;
        if (draw_ && visible(10 * s_)) g_->text(r_.right() - g_->text_width(lang, s_) - 8 * s_, y_ + 6 * s_, lang, th_.dim, s_);
    }

    void code_line(const char* b, const char* e) {
        int32_t h = 13 * s_;
        if (draw_ && visible(h)) {
            g_->fill_rect(r_.x, y_, r_.w, h, th_.code_bg);
            char buf[256];
            size_t n = 0;
            for (const char* q = b; q < e && n < sizeof(buf) - 4; ++q) {
                if (*q == '\t') { for (int k = 0; k < 4 && n < sizeof(buf) - 4; ++k) buf[n++] = ' '; continue; }
                buf[n++] = *q;
            }
            buf[n] = 0;
            g_->text(r_.x + 8 * s_, y_ + 3 * s_, buf, th_.code_fg, s_, r_.w - 16 * s_);
        }
        ++code_lines;
        y_ += h;
    }

    void heading(int level, const char* b, const char* e) {
        ++headings;
        int32_t sc = level == 1 ? 2 * s_ : s_;
        int32_t h = level == 1 ? 24 * s_ : 16 * s_;
        y_ += level == 1 ? 6 * s_ : 4 * s_;
        Color c = level <= 2 ? th_.accent : th_.text;
        // titulos: quebra simples por largura com escala propria
        char buf[256];
        size_t n = 0;
        for (const char* q = b; q < e && n < sizeof(buf) - 1; ++q) if (*q != '*' && *q != '`') buf[n++] = *q;
        buf[n] = 0;
        if (draw_ && visible(h)) {
            g_->text(r_.x, y_, buf, c, sc, r_.w);
            if (level <= 3) g_->text(r_.x + 1, y_, buf, c, sc, r_.w); // peso extra
        }
        y_ += h;
        if (level <= 2 && draw_ && visible(4 * s_)) g_->hline(r_.x, r_.right(), y_ - 4 * s_, with_alpha(th_.accent, 120));
        y_ += 2 * s_;
    }

    void bullet(int indent, const char* num, const char* b, const char* e) {
        ++bullets;
        int32_t x = r_.x + (6 + indent * 14) * s_;
        if (draw_ && visible(12 * s_)) {
            if (num) g_->text(x, y_, num, th_.accent, s_);
            else g_->fill_round({x + 2 * s_, y_ + 2 * s_, 5 * s_, 5 * s_}, 2 * s_, th_.accent);
        }
        int32_t tx = x + (num ? static_cast<int32_t>(kstd::strlen(num)) * 9 + 6 : 14) * s_;
        paragraph(b, e, tx, ST_NORMAL, th_.text);
        y_ += 2 * s_;
    }

    // paragrafo com estilos inline e quebra por palavra
    void paragraph(const char* b, const char* e, int32_t x0, uint8_t base, Color base_color) {
        int32_t cw = 9 * s_;
        int32_t lh = 13 * s_;
        int32_t x = x0;
        uint8_t st = base;
        const char* p = b;
        char word[128];
        while (p < e) {
            // marcadores de estilo
            if (p + 1 < e && p[0] == '*' && p[1] == '*') { st ^= ST_BOLD; if (st & ST_BOLD) ++bold_runs; p += 2; continue; }
            if (p + 1 < e && p[0] == '_' && p[1] == '_' && (p == b || p[-1] == ' ' || (st & ST_BOLD))) { st ^= ST_BOLD; p += 2; continue; }
            if (*p == '`') { st ^= ST_CODE; ++p; continue; }
            if ((*p == '*' || (*p == '_' && (p == b || p[-1] == ' ' || (st & ST_ITALIC)))) && !(st & ST_CODE) && (p + 1 < e && p[1] != ' ')) { st ^= ST_ITALIC; ++p; continue; }
            if (*p == '*' && (st & ST_ITALIC)) { st ^= ST_ITALIC; ++p; continue; }
            if (*p == '[' && !(st & ST_CODE)) {
                const char* close = p + 1;
                while (close < e && *close != ']') ++close;
                if (close + 1 < e && close[1] == '(') {
                    const char* rp = close + 2;
                    while (rp < e && *rp != ')') ++rp;
                    if (rp < e) {
                        ++links;
                        // desenha o texto do link palavra a palavra
                        const char* q = p + 1;
                        while (q < close) {
                            size_t n = 0;
                            while (q < close && *q != ' ' && n < sizeof(word) - 1) word[n++] = *q++;
                            word[n] = 0;
                            if (n) place(word, n, x, x0, lh, cw, st | ST_LINK, base_color);
                            while (q < close && *q == ' ') { x += cw; ++q; }
                        }
                        p = rp + 1;
                        continue;
                    }
                }
            }
            if (*p == ' ') { x += cw; ++p; continue; }
            size_t n = 0;
            while (p < e && *p != ' ' && n < sizeof(word) - 1) {
                if (p + 1 < e && p[0] == '*' && p[1] == '*') break;
                if (p + 1 < e && p[0] == '_' && p[1] == '_' && (st & ST_BOLD)) break;
                if (*p == '`' || *p == '[') break;
                if (*p == '*' && (st & ST_ITALIC)) break;
                if (static_cast<uint8_t>(*p) >= 0x80) { // copia o caractere UTF-8 inteiro
                    const char* q = p;
                    kstd::utf8_next(q);
                    while (p < q && n < sizeof(word) - 1) word[n++] = *p++;
                    continue;
                }
                word[n++] = *p++;
            }
            word[n] = 0;
            if (n) place(word, n, x, x0, lh, cw, st, base_color);
            else if (p < e && *p != ' ' && *p != '*' && *p != '_' && *p != '`' && *p != '[') ++p; // seguranca contra laco
            else if (p < e && *p == '[') { word[0] = '['; word[1] = 0; place(word, 1, x, x0, lh, cw, st, base_color); ++p; }
        }
        y_ += lh;
    }

    void place(const char* w, size_t n, int32_t& x, int32_t x0, int32_t lh, int32_t cw, uint8_t st, Color base_color) {
        (void)n; (void)cw;
        int32_t ww = g_->text_width(w, s_) + ((st & ST_CODE) ? 6 * s_ : 0);
        if (x + ww > r_.right() && x > x0) { y_ += lh; x = x0; }
        if (draw_ && visible(lh)) {
            Color c = (st & ST_LINK) ? th_.link : (st & ST_CODE) ? th_.code_fg : (st & ST_BOLD) ? Palette::TEXT_PRIMARY : (st & ST_ITALIC) ? with_alpha(th_.text, 210) : base_color;
            if (st & ST_CODE) g_->fill_round({x, y_ - 2 * s_, ww, 12 * s_}, 3 * s_, th_.code_bg);
            int32_t tx = x + ((st & ST_CODE) ? 3 * s_ : 0);
            g_->text(tx, y_, w, c, s_);
            if (st & ST_BOLD) g_->text(tx + 1, y_, w, c, s_);
            if (st & ST_LINK) g_->hline(tx, tx + ww, y_ + 9 * s_, c);
            if (st & ST_ITALIC) g_->hline(tx, tx + ww, y_ + 9 * s_, with_alpha(c, 60));
        }
        x += ww;
    }
};
} // namespace md

