#pragma once
// Notas — editor de texto do GiraOS Elite 1.0: quebra de linha real (fonte
// proporcional), selecao por teclado e mouse, desfazer (8 niveis), area de
// transferencia, contagem de palavras e gravacao no OmniFS (e no volume de
// boot, para arquivos sob /disco, quando o firmware permite).
#include "../app_base.hpp"

class NotesApp final : public App {
public:
    bool open_node(int node) override {
        OmniFS& fs = *env_.fs;
        if (!fs.is_valid(node) || fs.node(node).is_dir) return false;
        const OmniNode& n = fs.node(node);
        if (n.size_bytes > MAX_TEXT) return false;
        text_.clear();
        text_.append(n.content, static_cast<size_t>(n.size_bytes));
        node_ = node;
        cursor_ = 0; anchor_ = -1; scroll_ = 0; dirty_ = false; undo_n_ = 0;
        return true;
    }
    void on_open() override { if (node_ < 0 && text_.size == 0) new_doc(); }
    const char* text() const { return text_.data ? text_.data : ""; }
    int node() const { return node_; }
    bool dirty() const { return dirty_; }

    bool key(const InputEvent& ev) override {
        bool ctrl = (ev.mods & Mod::CTRL) != 0, shift = (ev.mods & Mod::SHIFT) != 0;
        if (ev.key == Key::CHAR && ctrl) {
            uint32_t c = ev.cp | 0x20;
            if (c == 's') { save(); return true; }
            if (c == 'n') { new_doc(); return true; }
            if (c == 'a') { anchor_ = 0; cursor_ = static_cast<int32_t>(text_.size); return true; }
            if (c == 'c') { copy(); return true; }
            if (c == 'x') { if (copy()) { snapshot(); erase_sel(); } return true; }
            if (c == 'v') { paste(); return true; }
            if (c == 'z') { undo(); return true; }
            return false;
        }
        switch (ev.key) {
            case Key::CHAR: {
                char enc[5];
                int n = kstd::utf8_encode(ev.cp, enc);
                insert(enc, static_cast<size_t>(n), ev.cp == ' ');
                return true;
            }
            case Key::ENTER: insert("\n", 1, true); return true;
            case Key::TAB: insert("    ", 4, true); return true;
            case Key::BACKSPACE:
                snapshot_if(1);
                if (has_sel()) erase_sel();
                else if (cursor_ > 0) { int32_t p = prev_cp(cursor_); erase(p, cursor_); cursor_ = p; }
                return true;
            case Key::DEL:
                snapshot_if(1);
                if (has_sel()) erase_sel();
                else if (cursor_ < static_cast<int32_t>(text_.size)) erase(cursor_, next_cp(cursor_));
                return true;
            case Key::LEFT: move(shift, ctrl ? word_left(cursor_) : (has_sel() && !shift ? sel_lo() : prev_cp(cursor_))); return true;
            case Key::RIGHT: move(shift, ctrl ? word_right(cursor_) : (has_sel() && !shift ? sel_hi() : next_cp(cursor_))); return true;
            case Key::UP: move(shift, vertical(-1)); return true;
            case Key::DOWN: move(shift, vertical(+1)); return true;
            case Key::PGUP: move(shift, vertical(-kstd::max_i32(1, vis_lines_ - 1))); return true;
            case Key::PGDN: move(shift, vertical(kstd::max_i32(1, vis_lines_ - 1))); return true;
            case Key::HOME: move(shift, ctrl ? 0 : line_start(line_of(cursor_))); return true;
            case Key::END: move(shift, ctrl ? static_cast<int32_t>(text_.size) : line_end(line_of(cursor_))); return true;
            case Key::ESC: anchor_ = -1; return true;
            default: return false;
        }
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 1) new_doc();
        else if (ctrl == 2) save();
        else if (ctrl == 3) { if (copy()) {} }
        else if (ctrl == 4) paste();
        else if (ctrl == 5) undo();
        else if (ctrl == 6) { font_big_ = !font_big_; }
    }

    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        (void)up;
        if (!area_.contains(mx, my) && !(buttons & 1)) return;
        int32_t pos = pos_at(mx, my);
        if (pos < 0) return;
        if (down) { cursor_ = pos; anchor_ = pos; dragging_ = true; return; }
        if (dragging_ && (buttons & 1)) { cursor_ = pos; return; }
        if (!(buttons & 1)) { dragging_ = false; if (anchor_ == cursor_) anchor_ = -1; }
    }

    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 3); keep_scroll_ = true; }

    void render(Ui& ui, Rect b, bool focused) override {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        // barra de ferramentas
        Rect tb = {b.x, b.y, b.w, ui.px(44)};
        g.fill_rect(tb, t.window_alt);
        g.hline(tb.x, tb.right(), tb.bottom() - 1, t.divider);
        int32_t bx = tb.x + ui.px(10), by = tb.y + ui.px(7), bs = ui.px(30);
        static constexpr uint16_t IC[6] = {gfont::ICON_PLUS, gfont::ICON_SAVE, gfont::ICON_COPY, gfont::ICON_DOWNLOAD, gfont::ICON_REFRESH, gfont::ICON_TEXT};
        for (int i = 0; i < 6; ++i) { ui.icon_button({bx, by, bs, bs}, IC[i], Hit::APP, app_ctrl(WIN_NOTES, i + 1), i == 5 && font_big_); bx += bs + ui.px(4); }
        char title[96];
        if (node_ >= 0 && env_.fs->is_valid(node_)) kstd::strcpy_safe(title, env_.fs->node(node_).name, sizeof(title));
        else kstd::strcpy_safe(title, "Sem título", sizeof(title));
        if (dirty_) kstd::strcat_safe(title, "  •", sizeof(title));
        g.text(bx + ui.px(10), g.vcenter(tb, ui.font(Type::body_bold)), title, t.text, ui.font(Type::body_bold), tb.right() - bx - ui.px(200));
        char stats[64] = "";
        kstd::cat_u64(stats, words(), sizeof(stats)); kstd::strcat_safe(stats, " palavras · ", sizeof(stats));
        kstd::cat_u64(stats, kstd::utf8_len(text()), sizeof(stats)); kstd::strcat_safe(stats, " caracteres", sizeof(stats));
        g.text_right(tb.right() - ui.px(14), g.vcenter(tb, ui.font(Type::caption)), stats, t.text3, ui.font(Type::caption));
        // texto
        font_ = ui.font(Font{static_cast<uint16_t>(font_big_ ? 17 : 14), Weight::REGULAR, false});
        lh_ = g.line_height(font_) + ui.px(3);
        area_ = {b.x + ui.px(28), tb.bottom() + ui.px(16), b.w - ui.px(56), b.bottom() - tb.bottom() - ui.px(24)};
        ui.hot(area_.inset(-ui.px(20), -ui.px(8)), Hit::WIN_BODY, WIN_NOTES);
        g_ = &g;
        layout(area_.w);
        vis_lines_ = kstd::max_i32(1, area_.h / lh_);
        int32_t cl = line_of(cursor_);
        if (!keep_scroll_) {
            if (cl < scroll_) scroll_ = cl;
            if (cl >= scroll_ + vis_lines_) scroll_ = cl - vis_lines_ + 1;
        }
        keep_scroll_ = false;
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, nlines_ - vis_lines_));
        Rect saved = g.clip();
        g.set_clip(area_.inset(-ui.px(4), 0).intersect(saved));
        int32_t lo = sel_lo(), hi = sel_hi();
        gfont::Metrics m = g.metrics(font_);
        for (int32_t li = scroll_; li < nlines_ && li < scroll_ + vis_lines_ + 1; ++li) {
            int32_t y = area_.y + (li - scroll_) * lh_;
            int32_t s = starts_[li], e = line_end(li);
            // selecao
            if (has_sel() && hi > s && lo <= e) {
                int32_t a = kstd::max_i32(lo, s), z = kstd::min_i32(hi, e);
                int32_t x0 = area_.x + width_of(s, a), x1 = area_.x + width_of(s, z) + (hi > e && e < static_cast<int32_t>(text_.size) ? ui.px(6) : 0);
                g.fill_rect(x0, y, kstd::max_i32(ui.px(2), x1 - x0), lh_, with_alpha(t.accent, focused ? 90 : 50));
            }
            if (e > s) {
                char tmp[1024];
                int32_t n = kstd::min_i32(e - s, static_cast<int32_t>(sizeof(tmp)) - 1);
                memcpy(tmp, text_.data + s, static_cast<size_t>(n));
                tmp[n] = 0;
                g.text(area_.x, y + (lh_ - m.line) / 2, tmp, t.text, font_);
            }
            if (focused && li == cl && !((ui.now_ms / 530) & 1)) {
                int32_t cx = area_.x + width_of(s, cursor_);
                g.fill_rect(cx, y + ui.px(2), kstd::max_i32(2, ui.px(2)), lh_ - ui.px(4), t.accent);
            }
        }
        g.set_clip(saved);
        ui.scrollbar({b.right() - ui.px(8), area_.y, ui.px(4), area_.h}, nlines_, vis_lines_, scroll_);
        if (text_.size == 0) g.text(area_.x, area_.y + (lh_ - m.line) / 2, "Comece a digitar…", t.text3, font_);
    }

private:
    static constexpr size_t MAX_TEXT = 512 * 1024;
    static constexpr int32_t MAX_LINES = 16384;
    static constexpr int UNDO = 8;

    void new_doc() { text_.clear(); text_.append(""); node_ = -1; cursor_ = 0; anchor_ = -1; scroll_ = 0; dirty_ = false; undo_n_ = 0; }

    void save() {
        OmniFS& fs = *env_.fs;
        if (node_ < 0 || !fs.is_valid(node_)) {
            int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Documentos");
            if (dir < 0) dir = fs.resolve("/usuarios/admin", OmniFS::ROOT);
            char name[64];
            for (uint32_t i = 1; i < 1000; ++i) {
                kstd::strcpy_safe(name, "nota_", sizeof(name));
                kstd::cat_u64(name, i, sizeof(name));
                kstd::strcat_safe(name, ".txt", sizeof(name));
                if (fs.find_child(dir, name) < 0) break;
            }
            int n = fs.create(dir, name, false, "");
            if (n < 0) { if (env_.desk) env_.desk->notify("Notas", "Não foi possível criar o arquivo", Tone::ERR); return; }
            node_ = n;
        }
        FsError e = fs.write_bin(node_, text_.data ? text_.data : "", text_.size, false);
        if (e != FsError::OK) { if (env_.desk) env_.desk->notify("Notas", fs_error_str(e), Tone::ERR); return; }
        dirty_ = false;
        bool disk = persist_to_boot_volume(fs, env_.info, node_);
        char path[160];
        fs.build_path(node_, path, sizeof(path));
        char msg[200];
        kstd::strcpy_safe(msg, path, sizeof(msg));
        if (disk) kstd::strcat_safe(msg, " (gravado também no disco)", sizeof(msg));
        if (env_.desk) env_.desk->notify("Notas: salvo", msg, Tone::OK);
    }

    // ---------------------------------------------------------------- edicao
    bool has_sel() const { return anchor_ >= 0 && anchor_ != cursor_; }
    int32_t sel_lo() const { return has_sel() ? kstd::min_i32(anchor_, cursor_) : cursor_; }
    int32_t sel_hi() const { return has_sel() ? kstd::max_i32(anchor_, cursor_) : cursor_; }

    void move(bool shift, int32_t to) {
        if (shift) { if (anchor_ < 0) anchor_ = cursor_; }
        else anchor_ = -1;
        cursor_ = kstd::clamp_i32(to, 0, static_cast<int32_t>(text_.size));
    }
    int32_t prev_cp(int32_t p) const {
        if (p <= 0) return 0;
        --p;
        while (p > 0 && (static_cast<uint8_t>(text_.data[p]) & 0xC0) == 0x80) --p;
        return p;
    }
    int32_t next_cp(int32_t p) const {
        int32_t n = static_cast<int32_t>(text_.size);
        if (p >= n) return n;
        ++p;
        while (p < n && (static_cast<uint8_t>(text_.data[p]) & 0xC0) == 0x80) ++p;
        return p;
    }
    static bool word_char(char c) { return c != ' ' && c != '\n' && c != '\t' && c != '.' && c != ',' && c != ';' && c != '(' && c != ')'; }
    int32_t word_left(int32_t p) const {
        while (p > 0 && !word_char(text_.data[p - 1])) --p;
        while (p > 0 && word_char(text_.data[p - 1])) --p;
        return p;
    }
    int32_t word_right(int32_t p) const {
        int32_t n = static_cast<int32_t>(text_.size);
        while (p < n && word_char(text_.data[p])) ++p;
        while (p < n && !word_char(text_.data[p])) ++p;
        return p;
    }

    void erase(int32_t a, int32_t b) {
        if (b <= a) return;
        memmove(text_.data + a, text_.data + b, text_.size - static_cast<size_t>(b) + 1);
        text_.size -= static_cast<size_t>(b - a);
        dirty_ = true;
    }
    void erase_sel() { int32_t a = sel_lo(), b = sel_hi(); erase(a, b); cursor_ = a; anchor_ = -1; }
    void insert(const char* s, size_t n, bool boundary) {
        snapshot_if(boundary ? 2 : 0);
        if (has_sel()) erase_sel();
        if (text_.size + n > MAX_TEXT) return;
        if (!text_.reserve(text_.size + n)) return;
        memmove(text_.data + cursor_ + n, text_.data + cursor_, text_.size - static_cast<size_t>(cursor_) + 1);
        memcpy(text_.data + cursor_, s, n);
        text_.size += n;
        cursor_ += static_cast<int32_t>(n);
        anchor_ = -1;
        dirty_ = true;
    }
    bool copy() {
        if (!has_sel()) return false;
        kbuf& c = clipboard();
        c.clear();
        c.append(text_.data + sel_lo(), static_cast<size_t>(sel_hi() - sel_lo()));
        return true;
    }
    void paste() {
        kbuf& c = clipboard();
        if (!c.size) return;
        snapshot();
        insert(c.data, c.size, false);
    }

    // desfazer: retratos do texto a cada grupo de edicao
    void snapshot() {
        if (text_.size > 128 * 1024) return;
        if (undo_n_ == UNDO) { undo_[0].release(); for (int i = 0; i < UNDO - 1; ++i) undo_[i] = undo_[i + 1]; undo_[UNDO - 1] = kbuf{}; --undo_n_; }
        kbuf& u = undo_[undo_n_++];
        u.clear();
        u.append(text_.data ? text_.data : "", text_.size);
        undo_cur_[undo_n_ - 1] = cursor_;
    }
    void snapshot_if(int kind) {
        // agrupa digitacao continua; espaco/enter/backspace inicia um novo grupo
        if (kind != last_kind_ || kind == 2) snapshot();
        last_kind_ = kind;
    }
    void undo() {
        if (!undo_n_) return;
        kbuf& u = undo_[--undo_n_];
        text_.clear();
        text_.append(u.data ? u.data : "", u.size);
        cursor_ = kstd::min_i32(undo_cur_[undo_n_], static_cast<int32_t>(text_.size));
        anchor_ = -1;
        last_kind_ = -1;
        dirty_ = true;
    }

    uint64_t words() const {
        uint64_t w = 0; bool in = false;
        for (size_t i = 0; i < text_.size; ++i) {
            char c = text_.data[i];
            bool ws = c == ' ' || c == '\n' || c == '\t';
            if (!ws && !in) ++w;
            in = !ws;
        }
        return w;
    }

    // ---------------------------------------------------------------- layout com quebra de linha
    int32_t adv(uint32_t cp) const { return gfont::engine().advance(cp, font_); }
    int32_t width_of(int32_t a, int32_t b) const {
        int32_t w = 0;
        const char* p = text_.data + a;
        const char* e = text_.data + b;
        while (p < e && *p) w += adv(kstd::utf8_next(p));
        return w;
    }
    void layout(int32_t width) {
        nlines_ = 0;
        if (!text_.data) { text_.append(""); }
        int32_t n = static_cast<int32_t>(text_.size);
        int32_t i = 0;
        starts_[nlines_++] = 0;
        int32_t w = 0, last_space = -1;
        while (i < n && nlines_ < MAX_LINES) {
            if (text_.data[i] == '\n') { ++i; starts_[nlines_++] = i; w = 0; last_space = -1; continue; }
            const char* p = text_.data + i;
            uint32_t cp = kstd::utf8_next(p);
            int32_t a = adv(cp);
            if (w + a > width && i > starts_[nlines_ - 1]) {
                int32_t brk = (last_space > starts_[nlines_ - 1]) ? last_space + 1 : i;
                starts_[nlines_++] = brk;
                w = width_of(brk, i);
                last_space = -1;
                continue;
            }
            if (cp == ' ') last_space = i;
            w += a;
            i = static_cast<int32_t>(p - text_.data);
        }
    }
    int32_t line_of(int32_t pos) const {
        int32_t lo = 0, hi = nlines_ - 1;
        while (lo < hi) { int32_t mid = (lo + hi + 1) / 2; if (starts_[mid] <= pos) lo = mid; else hi = mid - 1; }
        return lo;
    }
    int32_t line_start(int32_t li) const { return starts_[kstd::clamp_i32(li, 0, nlines_ - 1)]; }
    int32_t line_end(int32_t li) const {
        int32_t e = li + 1 < nlines_ ? starts_[li + 1] : static_cast<int32_t>(text_.size);
        if (e > starts_[li] && e <= static_cast<int32_t>(text_.size) && e > 0 && (text_.data[e - 1] == '\n' || (li + 1 < nlines_ && text_.data[e - 1] == ' '))) --e;
        return e;
    }
    int32_t pos_in_line(int32_t li, int32_t x) const {
        int32_t s = line_start(li), e = line_end(li), w = 0;
        const char* p = text_.data + s;
        while (p < text_.data + e) {
            const char* q = p;
            int32_t a = adv(kstd::utf8_next(q));
            if (w + a / 2 >= x) break;
            w += a;
            p = q;
        }
        return static_cast<int32_t>(p - text_.data);
    }
    int32_t vertical(int32_t d) {
        if (!nlines_) return cursor_;
        int32_t li = line_of(cursor_);
        int32_t x = width_of(line_start(li), cursor_);
        return pos_in_line(kstd::clamp_i32(li + d, 0, nlines_ - 1), x);
    }
    int32_t pos_at(int32_t mx, int32_t my) const {
        if (!nlines_ || lh_ <= 0) return -1;
        int32_t li = scroll_ + (my - area_.y) / lh_;
        li = kstd::clamp_i32(li, 0, nlines_ - 1);
        return pos_in_line(li, mx - area_.x);
    }

    kbuf    text_{};
    int     node_ = -1;
    int32_t cursor_ = 0, anchor_ = -1, scroll_ = 0, vis_lines_ = 20;
    bool    dirty_ = false, dragging_ = false, font_big_ = false, keep_scroll_ = false;
    int     last_kind_ = -1;
    kbuf    undo_[UNDO]{};
    int32_t undo_cur_[UNDO]{};
    int     undo_n_ = 0;
    int32_t starts_[MAX_LINES]{};
    int32_t nlines_ = 1;
    int32_t lh_ = 18;
    Font    font_{14, Weight::REGULAR, false};
    Rect    area_{0, 0, 0, 0};
    Compositor* g_ = nullptr;
};
