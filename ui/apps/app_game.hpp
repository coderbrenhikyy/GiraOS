#pragma once
// Jogos do GiraOS Elite 1.0 (implementacoes proprias de generos classicos):
//   Serpente — cresce ao comer, velocidade aumenta, recorde da sessao;
//   Memoria  — encontre os 8 pares de icones com o menor numero de jogadas.
#include "../app_base.hpp"

class GameApp final : public App {
public:
    static constexpr int GW = 24, GH = 16;

    void on_open() override { if (!started_) reset_snake(); }
    int score() const { return score_; }
    bool game_over() const { return over_; }
    int length() const { return len_; }
    int mode() const { return mode_; }

    bool key(const InputEvent& ev) override {
        if (mode_ == 0) {
            int nd = dir_;
            if (ev.key == Key::UP) nd = 0; else if (ev.key == Key::RIGHT) nd = 1; else if (ev.key == Key::DOWN) nd = 2; else if (ev.key == Key::LEFT) nd = 3;
            else if (ev.key == Key::CHAR && (ev.cp == ' ' || (ev.cp | 0x20) == 'p')) { if (over_) reset_snake(); else paused_ = !paused_; return true; }
            else if (ev.key == Key::ENTER && over_) { reset_snake(); return true; }
            else if (ev.key == Key::TAB) { mode_ = 1; reset_memory(); return true; }
            else return false;
            if ((nd + 2) % 4 != dir_ || len_ == 1) next_dir_ = nd;
            if (paused_ && !over_) paused_ = false;
            return true;
        }
        if (ev.key == Key::TAB) { mode_ = 0; reset_snake(); return true; }
        if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'n') { reset_memory(); return true; }
        if (ev.key == Key::LEFT) { cur_ = (cur_ + 15) % 16; return true; }
        if (ev.key == Key::RIGHT) { cur_ = (cur_ + 1) % 16; return true; }
        if (ev.key == Key::UP) { cur_ = (cur_ + 12) % 16; return true; }
        if (ev.key == Key::DOWN) { cur_ = (cur_ + 4) % 16; return true; }
        if (ev.key == Key::ENTER || (ev.key == Key::CHAR && ev.cp == ' ')) { flip(cur_); return true; }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl == 900) { mode_ = 0; reset_snake(); }
        else if (ctrl == 901) { mode_ = 1; reset_memory(); }
        else if (ctrl == 902) { if (mode_ == 0) reset_snake(); else reset_memory(); }
        else if (ctrl >= 0 && ctrl < 16 && mode_ == 1) { cur_ = ctrl; flip(ctrl); }
    }

    bool animating() const override { return (mode_ == 0 && !paused_ && !over_) || (mode_ == 1 && hide_at_ != 0); }

    void tick(uint64_t now) override {
        now_ = now;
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
        static constexpr const char* MODES[2] = {"Serpente", "Memória"};
        Rect seg = {b.x + ui.px(16), b.y + ui.px(12), ui.px(220), ui.px(30)};
        for (int i = 0; i < 2; ++i) ui.button({seg.x + i * ui.px(112), seg.y, ui.px(106), seg.h}, MODES[i], Hit::APP, app_ctrl(WIN_GAME, 900 + i), mode_ == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        ui.button({b.right() - ui.px(126), seg.y, ui.px(110), seg.h}, "Novo jogo", Hit::APP, app_ctrl(WIN_GAME, 902), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
        Rect area = {b.x + ui.px(16), seg.bottom() + ui.px(12), b.w - ui.px(32), b.bottom() - seg.bottom() - ui.px(28)};
        if (mode_ == 0) render_snake(ui, area); else render_memory(ui, area);
    }

private:
    struct Pt { int8_t x, y; };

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
        if (h.x < 0 || h.y < 0 || h.x >= GW || h.y >= GH) { die(); return; }
        for (int i = 0; i < len_ - 1; ++i) if (body_[i].x == h.x && body_[i].y == h.y) { die(); return; }
        bool eat = h.x == food_.x && h.y == food_.y;
        if (eat && len_ < MAXLEN) ++len_;
        for (int i = len_ - 1; i > 0; --i) body_[i] = body_[i - 1];
        body_[0] = h;
        if (eat) { ++score_; if (score_ > best_) best_ = score_; place_food(); }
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
        g.text_right(board.right(), a.y + ui.px(8), "Setas movem · Espaço pausa · Tab troca de jogo", t.text3, ui.font(Type::caption));
        g.fill_round(board.inset(-ui.px(6)), ui.px(12), t.dark ? rgba(26, 30, 40) : rgba(255, 255, 255));
        for (int y = 0; y < GH; ++y)
            for (int x = 0; x < GW; ++x)
                if ((x + y) & 1) g.fill_rect(board.x + x * cell, board.y + y * cell, cell, cell, t.dark ? rgba(255, 255, 255, 6) : rgba(0, 0, 0, 8));
        // comida
        float fx = board.x + food_.x * cell + cell * 0.5f, fy = board.y + food_.y * cell + cell * 0.5f;
        g.fill_circle(fx, fy, cell * 0.38f, rgba(255, 69, 58));
        g.fill_circle(fx - cell * 0.12f, fy - cell * 0.12f, cell * 0.1f, rgba(255, 255, 255, 140));
        // corpo com degrade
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

    static constexpr int MAXLEN = GW * GH;
    Pt   body_[MAXLEN]{};
    Pt   food_{0, 0};
    int  len_ = 0, dir_ = 1, next_dir_ = 1, score_ = 0, best_ = 0;
    bool over_ = false, paused_ = false, started_ = false;
    uint64_t last_step_ = 0, now_ = 0;
    uint32_t seed_ = 0x9E3779B9u;
    int  mode_ = 0;
    Card cards_[16]{};
    int  first_ = -1, second_ = -1, moves_ = 0, pairs_ = 0, cur_ = 0;
    uint64_t hide_at_ = 0;
};
