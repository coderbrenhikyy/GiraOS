#pragma once
// Jogos do GiraOS Elite 1.0 (implementacoes proprias de generos classicos):
//   Serpente — cresce ao comer, velocidade aumenta, recorde da sessao;
//   Memoria  — encontre os 8 pares de icones com o menor numero de jogadas.
#include "../app_base.hpp"

class GameApp final : public App {
public:
    static constexpr int GW = 24, GH = 16;

    void on_open() override { load_scores(); if (!started_) reset_snake(); }
    int score() const { return mode_ == 2 ? score2048_ : score_; }
    bool game_over() const { return mode_ == 2 ? over2048_ : over_; }
    int length() const { return len_; }
    int mode() const { return mode_; }
    int tile_2048(int r, int c) const { return (r >= 0 && r < 4 && c >= 0 && c < 4) ? grid2048_[r][c] : 0; }
    bool wrap_walls() const { return wrap_walls_; }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::TAB) {
            mode_ = (mode_ + 1) % 3;
            if (mode_ == 0) reset_snake();
            else if (mode_ == 1) reset_memory();
            else reset_2048();
            return true;
        }
        uint32_t ch = (ev.key == Key::CHAR) ? (ev.cp | 0x20) : 0;
        if (mode_ == 0) {
            int nd = dir_;
            if (ev.key == Key::UP || ch == 'w') nd = 0;
            else if (ev.key == Key::RIGHT || ch == 'd') nd = 1;
            else if (ev.key == Key::DOWN || ch == 's') nd = 2;
            else if (ev.key == Key::LEFT || ch == 'a') nd = 3;
            else if (ev.key == Key::CHAR && (ev.cp == ' ' || ch == 'p')) { if (over_) reset_snake(); else paused_ = !paused_; return true; }
            else if (ev.key == Key::CHAR && ch == 'b') { wrap_walls_ = !wrap_walls_; return true; }
            else if (ev.key == Key::ENTER && over_) { reset_snake(); return true; }
            else return false;
            if ((nd + 2) % 4 != dir_ || len_ == 1) next_dir_ = nd;
            if (paused_ && !over_) paused_ = false;
            return true;
        }
        if (mode_ == 2) {
            if (ev.key == Key::UP || ch == 'w') { move_2048(0); return true; }
            if (ev.key == Key::RIGHT || ch == 'd') { move_2048(1); return true; }
            if (ev.key == Key::DOWN || ch == 's') { move_2048(2); return true; }
            if (ev.key == Key::LEFT || ch == 'a') { move_2048(3); return true; }
            if (ch == 'n' || (ev.key == Key::ENTER && over2048_)) { reset_2048(); return true; }
            return false;
        }
        if (ch == 'n') { reset_memory(); return true; }
        if (ev.key == Key::LEFT || ch == 'a') { cur_ = (cur_ + 15) % 16; return true; }
        if (ev.key == Key::RIGHT || ch == 'd') { cur_ = (cur_ + 1) % 16; return true; }
        if (ev.key == Key::UP || ch == 'w') { cur_ = (cur_ + 12) % 16; return true; }
        if (ev.key == Key::DOWN || ch == 's') { cur_ = (cur_ + 4) % 16; return true; }
        if (ev.key == Key::ENTER || (ev.key == Key::CHAR && ev.cp == ' ')) { flip(cur_); return true; }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 900) { mode_ = 0; reset_snake(); }
        else if (ctrl == 901) { mode_ = 1; reset_memory(); }
        else if (ctrl == 903) { mode_ = 2; reset_2048(); }
        else if (ctrl == 904) { wrap_walls_ = !wrap_walls_; }
        else if (ctrl == 902) { if (mode_ == 0) reset_snake(); else if (mode_ == 1) reset_memory(); else reset_2048(); }
        else if (ctrl >= 0 && ctrl < 16 && mode_ == 1) { cur_ = ctrl; flip(ctrl); }
    }

    bool animating() const override { return (mode_ == 0 && !paused_ && !over_) || (mode_ == 1 && hide_at_ != 0); }

    void tick(uint64_t now) override {
        now_ = now;
        if (mode_ == 2) return;
        if (mode_ == 1) {
            if (hide_at_ && now >= hide_at_) { cards_[first_].open = cards_[second_].open = false; first_ = second_ = -1; hide_at_ = 0; }
            return;
        }
        if (paused_ || over_) { last_step_ = now; return; }
        uint64_t interval = static_cast<uint64_t>(kstd::max_i32(55, 150 - score_ * 4));
        if (now - last_step_ < interval) return;
        last_step_ = now;
        step();
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        g.fill_rect(b, t.dark ? rgba(16, 18, 24) : rgba(240, 242, 246));
        static constexpr const char* MODES[3] = {"Serpente", "Memória", "2048"};
        static constexpr int32_t MCTRL[3] = {900, 901, 903};
        Rect seg = {b.x + ui.px(16), b.y + ui.px(12), ui.px(320), ui.px(30)};
        for (int i = 0; i < 3; ++i) ui.button({seg.x + i * ui.px(102), seg.y, ui.px(96), seg.h}, MODES[i], Hit::APP, app_ctrl(WIN_GAME, MCTRL[i]), mode_ == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        // v4.5 a11y: janela estreita/escala alta — as acoes descem para a linha de baixo em vez de cobrir os modos
        const bool wrap = ui.px(16 + 3 * 102 + 12 + 252) > b.w;
        Rect act = wrap ? Rect{seg.x, seg.bottom() + ui.px(8), seg.w, seg.h} : seg;
        int32_t ar = wrap ? seg.x + ui.px(252) : b.right();
        if (mode_ == 0) ui.button({ar - ui.px(252), act.y, ui.px(118), act.h}, wrap_walls_ ? "Bordas: livre" : "Bordas: muro", Hit::APP, app_ctrl(WIN_GAME, 904), wrap_walls_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        ui.button({ar - ui.px(126), act.y, ui.px(110), act.h}, "Novo jogo", Hit::APP, app_ctrl(WIN_GAME, 902), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
        Rect area = {b.x + ui.px(16), act.bottom() + ui.px(12), b.w - ui.px(32), b.bottom() - act.bottom() - ui.px(28)};
        if (mode_ == 0) render_snake(ui, area);
        else if (mode_ == 1) render_memory(ui, area);
        else render_2048(ui, area);
    }

private:
    struct Pt { int8_t x, y; };

    void load_scores() {
        if (scores_loaded_ || !env_.fs) return;
        scores_loaded_ = true;
        int f = env_.fs->resolve("/disco/jogos/recordes.txt", OmniFS::ROOT);
        if (f < 0) return;
        const OmniNode& nd = env_.fs->node(f);
        const char* p = nd.content;
        int64_t a = 0, b = 0;
        if (kstd::parse_i64(p, a) && a > 0) best_ = static_cast<int>(a);
        while (*p && *p != '\n') ++p;
        if (*p == '\n') { ++p; if (kstd::parse_i64(p, b) && b > 0) best2048_ = static_cast<int>(b); }
    }
    void save_scores() {
        if (!env_.fs) return;
        int dir = env_.fs->mkdirs(OmniFS::ROOT, "/disco/jogos");
        if (dir < 0) return;
        int f = env_.fs->find_child(dir, "recordes.txt");
        if (f < 0) f = env_.fs->create(dir, "recordes.txt", false, "");
        if (f < 0) return;
        char buf[64] = "";
        kstd::cat_u64(buf, static_cast<uint64_t>(best_), sizeof(buf));
        kstd::strcat_safe(buf, "\n", sizeof(buf));
        kstd::cat_u64(buf, static_cast<uint64_t>(best2048_), sizeof(buf));
        kstd::strcat_safe(buf, "\n", sizeof(buf));
        env_.fs->write(f, buf, false);
        persist_to_boot_volume(*env_.fs, env_.info, f);
    }

    // ---------------------------------------------------------------- serpente
    void reset_snake() {
        started_ = true;
        len_ = 4; dir_ = next_dir_ = 1;
        for (int i = 0; i < len_; ++i) body_[i] = {static_cast<int8_t>(8 - i), static_cast<int8_t>(GH / 2)};
        score_ = 0; over_ = false; paused_ = false;
        place_food();
    }
    uint32_t rnd() { seed_ = seed_ * 1103515245u + 12345u + static_cast<uint32_t>(now_); return (seed_ >> 8) & 0xFFFFFF; }
    void place_food() {
        for (int tries = 0; tries < 500; ++tries) {
            Pt f{static_cast<int8_t>(rnd() % GW), static_cast<int8_t>(rnd() % GH)};
            bool hit = false;
            for (int i = 0; i < len_; ++i) if (body_[i].x == f.x && body_[i].y == f.y) hit = true;
            if (!hit) { food_ = f; return; }
        }
    }
    void step() {
        dir_ = next_dir_;
        static constexpr int DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
        Pt h{static_cast<int8_t>(body_[0].x + DX[dir_]), static_cast<int8_t>(body_[0].y + DY[dir_])};
        if (wrap_walls_) {
            if (h.x < 0) h.x = GW - 1; else if (h.x >= GW) h.x = 0;
            if (h.y < 0) h.y = GH - 1; else if (h.y >= GH) h.y = 0;
        } else if (h.x < 0 || h.y < 0 || h.x >= GW || h.y >= GH) { die(); return; }
        for (int i = 0; i < len_ - 1; ++i) if (body_[i].x == h.x && body_[i].y == h.y) { die(); return; }
        bool eat = h.x == food_.x && h.y == food_.y;
        if (eat && len_ < MAXLEN) ++len_;
        for (int i = len_ - 1; i > 0; --i) body_[i] = body_[i - 1];
        body_[0] = h;
        if (eat) { ++score_; if (score_ > best_) { best_ = score_; save_scores(); } place_food(); }
    }
    void die() { over_ = true; if (env_.desk) { char m[64] = "Pontuação: "; kstd::cat_u64(m, static_cast<uint64_t>(score_), sizeof(m)); env_.desk->notify("Serpente: fim de jogo", m); } }

    void render_snake(Ui& ui, Rect a) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        int32_t cell = kstd::max_i32(4, kstd::min_i32((a.w) / GW, (a.h - ui.px(40)) / GH));
        Rect board = {a.x + (a.w - cell * GW) / 2, a.y + ui.px(36), cell * GW, cell * GH};
        char hud[96] = "Pontos: ";
        kstd::cat_u64(hud, static_cast<uint64_t>(score_), sizeof(hud));
        kstd::strcat_safe(hud, "   Recorde: ", sizeof(hud));
        kstd::cat_u64(hud, static_cast<uint64_t>(best_), sizeof(hud));
        g.text(board.x, a.y + ui.px(6), hud, t.text, ui.font(Type::body_bold));
        g.text_right(board.right(), a.y + ui.px(8), "Setas/WASD movem · Espaço pausa · Tab troca", t.text3, ui.font(Type::caption));
        g.fill_round(board.inset(-ui.px(6)), ui.px(12), t.dark ? rgba(26, 30, 40) : rgba(255, 255, 255));
        for (int y = 0; y < GH; ++y)
            for (int x = 0; x < GW; ++x)
                if ((x + y) & 1) g.fill_rect(board.x + x * cell, board.y + y * cell, cell, cell, t.dark ? rgba(255, 255, 255, 6) : rgba(0, 0, 0, 8));
        float fx = board.x + food_.x * cell + cell * 0.5f, fy = board.y + food_.y * cell + cell * 0.5f;
        g.fill_circle(fx, fy, cell * 0.38f, rgba(255, 69, 58));
        g.fill_circle(fx - cell * 0.12f, fy - cell * 0.12f, cell * 0.1f, rgba(255, 255, 255, 140));
        for (int i = len_ - 1; i >= 0; --i) {
            Rect c = {board.x + body_[i].x * cell + 1, board.y + body_[i].y * cell + 1, cell - 2, cell - 2};
            uint32_t k = static_cast<uint32_t>(i * 255 / kstd::max_i32(1, len_));
            g.fill_round(c, cell / 3, mix(t.accent, darken(t.accent, 90), k));
        }
        if (len_) {
            float hx = board.x + body_[0].x * cell + cell * 0.5f, hy = board.y + body_[0].y * cell + cell * 0.5f;
            static constexpr int DX[4] = {0, 1, 0, -1}, DY[4] = {-1, 0, 1, 0};
            float ex = DY[dir_] * cell * 0.18f, ey = -DX[dir_] * cell * 0.18f;
            g.fill_circle(hx + ex + DX[dir_] * cell * 0.12f, hy + ey + DY[dir_] * cell * 0.12f, cell * 0.1f, rgba(255, 255, 255));
            g.fill_circle(hx - ex + DX[dir_] * cell * 0.12f, hy - ey + DY[dir_] * cell * 0.12f, cell * 0.1f, rgba(255, 255, 255));
        }
        if (over_ || paused_) {
            Rect m = {board.x + board.w / 2 - ui.px(150), board.y + board.h / 2 - ui.px(50), ui.px(300), ui.px(100)};
            g.acrylic(m, ui.px(14), t.menu_tint);
            g.stroke_round(m, ui.px(14), t.border_strong);
            g.text_center({m.x, m.y + ui.px(16), m.w, ui.px(30)}, over_ ? "Fim de jogo" : "Pausado", t.text, ui.font(Type::title));
            g.text_center({m.x, m.y + ui.px(56), m.w, ui.px(20)}, over_ ? "Espaço ou Enter para jogar de novo" : "Espaço continua", t.text2, ui.font(Type::body));
        }
    }

    // ---------------------------------------------------------------- memoria
    struct Card { uint16_t icon; bool open, done; };
    void reset_memory() {
        static constexpr uint16_t ICONS[8] = {gfont::ICON_MUSIC, gfont::ICON_STAR_FILL, gfont::ICON_HEART, gfont::ICON_GLOBE,
                                              gfont::ICON_SUN, gfont::ICON_MOON, gfont::ICON_BELL, gfont::ICON_CODE};
        for (int i = 0; i < 16; ++i) cards_[i] = {ICONS[i / 2], false, false};
        for (int i = 15; i > 0; --i) { int j = static_cast<int>(rnd() % static_cast<uint32_t>(i + 1)); Card c = cards_[i]; cards_[i] = cards_[j]; cards_[j] = c; }
        first_ = second_ = -1; moves_ = 0; pairs_ = 0; hide_at_ = 0; cur_ = 0;
    }
    void flip(int i) {
        if (i < 0 || i >= 16 || cards_[i].open || cards_[i].done || hide_at_) return;
        cards_[i].open = true;
        if (first_ < 0) { first_ = i; return; }
        second_ = i;
        ++moves_;
        if (cards_[first_].icon == cards_[second_].icon) {
            cards_[first_].done = cards_[second_].done = true;
            first_ = second_ = -1;
            if (++pairs_ == 8 && env_.desk) { char m[64] = "Concluído em "; kstd::cat_u64(m, static_cast<uint64_t>(moves_), sizeof(m)); kstd::strcat_safe(m, " jogadas", sizeof(m)); env_.desk->notify("Memória", m, Tone::OK); }
        } else hide_at_ = now_ + 800;
    }
    void render_memory(Ui& ui, Rect a) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        if (cards_[0].icon == 0 && !cards_[1].icon) reset_memory();
        char hud[64] = "Jogadas: ";
        kstd::cat_u64(hud, static_cast<uint64_t>(moves_), sizeof(hud));
        kstd::strcat_safe(hud, "   Pares: ", sizeof(hud));
        kstd::cat_u64(hud, static_cast<uint64_t>(pairs_), sizeof(hud));
        kstd::strcat_safe(hud, "/8", sizeof(hud));
        g.text(a.x, a.y + ui.px(6), hud, t.text, ui.font(Type::body_bold));
        int32_t side = kstd::min_i32((a.w - ui.px(30)) / 4, (a.h - ui.px(60)) / 4);
        Rect grid = {a.x + (a.w - side * 4) / 2, a.y + ui.px(40), side * 4, side * 4};
        for (int i = 0; i < 16; ++i) {
            Rect c = {grid.x + (i % 4) * side + ui.px(5), grid.y + (i / 4) * side + ui.px(5), side - ui.px(10), side - ui.px(10)};
            bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_GAME, i));
            bool face = cards_[i].open || cards_[i].done;
            if (face) {
                g.fill_round(c, ui.px(12), cards_[i].done ? with_alpha(t.green, 60) : t.card);
                g.stroke_round(c, ui.px(12), cards_[i].done ? t.green : t.accent, 2.0f);
                g.icon_center(c, c.w / 2, cards_[i].icon, cards_[i].done ? t.green : t.accent, Weight::MEDIUM);
            } else {
                g.fill_round_vgradient(c, ui.px(12), lighten(t.accent, hv ? 60 : 30), darken(t.accent, 50));
                g.icon_center(c, c.w / 3, gfont::ICON_LOGO, rgba(255, 255, 255, 120));
            }
            if (i == cur_) g.stroke_round(c.inset(-ui.px(3)), ui.px(14), t.text2, 1.5f);
        }
    }

    // ---------------------------------------------------------------- 2048
    void reset_2048() {
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) grid2048_[r][c] = 0;
        score2048_ = 0; over2048_ = false; won2048_ = false;
        spawn_2048();
        spawn_2048();
    }
    void spawn_2048() {
        int emp[16], ne = 0;
        for (int i = 0; i < 16; ++i) if (!grid2048_[i / 4][i % 4]) emp[ne++] = i;
        if (!ne) return;
        int pick = emp[static_cast<int>(rnd() % static_cast<uint32_t>(ne))];
        grid2048_[pick / 4][pick % 4] = (rnd() % 10 == 0) ? 4 : 2;
    }
    bool slide_line(int v[4]) {
        int out[4] = {0, 0, 0, 0}, k = 0;
        for (int i = 0; i < 4; ++i) if (v[i]) out[k++] = v[i];
        for (int i = 0; i < 3; ++i) {
            if (out[i] && out[i] == out[i + 1]) {
                out[i] *= 2;
                score2048_ += out[i];
                if (out[i] >= 2048) won2048_ = true;
                if (score2048_ > best2048_) { best2048_ = score2048_; save_scores(); }
                for (int j = i + 1; j < 3; ++j) out[j] = out[j + 1];
                out[3] = 0;
            }
        }
        bool changed = false;
        for (int i = 0; i < 4; ++i) { if (v[i] != out[i]) changed = true; v[i] = out[i]; }
        return changed;
    }
    void move_2048(int dir) {
        if (over2048_) return;
        bool moved = false;
        for (int i = 0; i < 4; ++i) {
            int line[4];
            for (int j = 0; j < 4; ++j) {
                int r = dir == 0 ? j : dir == 2 ? (3 - j) : i;
                int c = dir == 3 ? j : dir == 1 ? (3 - j) : i;
                line[j] = grid2048_[r][c];
            }
            if (slide_line(line)) moved = true;
            for (int j = 0; j < 4; ++j) {
                int r = dir == 0 ? j : dir == 2 ? (3 - j) : i;
                int c = dir == 3 ? j : dir == 1 ? (3 - j) : i;
                grid2048_[r][c] = line[j];
            }
        }
        if (moved) {
            spawn_2048();
            bool any = false;
            for (int r = 0; r < 4 && !any; ++r)
                for (int c = 0; c < 4 && !any; ++c) {
                    if (!grid2048_[r][c]) any = true;
                    if (r + 1 < 4 && grid2048_[r][c] == grid2048_[r + 1][c]) any = true;
                    if (c + 1 < 4 && grid2048_[r][c] == grid2048_[r][c + 1]) any = true;
                }
            if (!any) over2048_ = true;
        }
    }
    static Color tile_color(int v, bool dark) {
        switch (v) {
            case 2:    return dark ? rgba(62, 66, 78) : rgba(238, 228, 218);
            case 4:    return dark ? rgba(76, 82, 98) : rgba(237, 224, 200);
            case 8:    return rgba(242, 177, 121);
            case 16:   return rgba(245, 149, 99);
            case 32:   return rgba(246, 124, 95);
            case 64:   return rgba(246, 94, 59);
            case 128:  return rgba(237, 207, 114);
            case 256:  return rgba(237, 204, 97);
            case 512:  return rgba(237, 200, 80);
            case 1024: return rgba(237, 197, 63);
            case 2048: return rgba(237, 194, 46);
            default:   return rgba(154, 106, 245);
        }
    }
    void render_2048(Ui& ui, Rect a) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        char hud[96] = "Pontos: ";
        kstd::cat_u64(hud, static_cast<uint64_t>(score2048_), sizeof(hud));
        kstd::strcat_safe(hud, "   Recorde: ", sizeof(hud));
        kstd::cat_u64(hud, static_cast<uint64_t>(best2048_), sizeof(hud));
        g.text(a.x, a.y + ui.px(6), hud, t.text, ui.font(Type::body_bold));
        g.text_right(a.right(), a.y + ui.px(8), "Setas ou WASD deslizam · N reinicia", t.text3, ui.font(Type::caption));
        int32_t side = kstd::min_i32((a.w - ui.px(32)) / 4, (a.h - ui.px(56)) / 4);
        Rect board = {a.x + (a.w - side * 4) / 2, a.y + ui.px(38), side * 4, side * 4};
        g.fill_round(board.inset(-ui.px(6)), ui.px(12), t.dark ? rgba(28, 30, 38) : rgba(187, 173, 160));
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                Rect cell = {board.x + c * side + ui.px(5), board.y + r * side + ui.px(5), side - ui.px(10), side - ui.px(10)};
                int v = grid2048_[r][c];
                g.fill_round(cell, ui.px(10), v ? tile_color(v, t.dark) : (t.dark ? rgba(42, 46, 56) : rgba(205, 193, 180)));
                if (v) {
                    char num[12];
                    kstd::u64_to_str(static_cast<uint64_t>(v), num);
                    uint16_t fsz = v >= 1024 ? 20 : (v >= 128 ? 24 : 28);
                    Color fg = (v <= 4 && !t.dark) ? rgba(60, 56, 50) : rgba(255, 255, 255);
                    g.text_center(cell, num, fg, ui.font(Font{fsz, Weight::BOLD, false}));
                }
            }
        }
        if (over2048_ || won2048_) {
            Rect m = {board.x + board.w / 2 - ui.px(140), board.y + board.h / 2 - ui.px(44), ui.px(280), ui.px(88)};
            g.acrylic(m, ui.px(14), t.menu_tint);
            g.stroke_round(m, ui.px(14), t.border_strong);
            g.text_center({m.x, m.y + ui.px(14), m.w, ui.px(28)}, over2048_ ? "Sem jogadas" : "2048 alcançado!", t.text, ui.font(Type::title));
            g.text_center({m.x, m.y + ui.px(50), m.w, ui.px(20)}, "N ou Enter para novo jogo", t.text2, ui.font(Type::body));
        }
    }

    static constexpr int MAXLEN = GW * GH;
    Pt   body_[MAXLEN]{};
    Pt   food_{0, 0};
    int  len_ = 0, dir_ = 1, next_dir_ = 1, score_ = 0, best_ = 0;
    bool over_ = false, paused_ = false, started_ = false, wrap_walls_ = false, scores_loaded_ = false;
    uint64_t last_step_ = 0, now_ = 0;
    uint32_t seed_ = 0x9E3779B9u;
    int  mode_ = 0;
    Card cards_[16]{};
    int  first_ = -1, second_ = -1, moves_ = 0, pairs_ = 0, cur_ = 0;
    uint64_t hide_at_ = 0;
    int  grid2048_[4][4]{};
    int  score2048_ = 0, best2048_ = 0;
    bool over2048_ = false, won2048_ = false;
};

