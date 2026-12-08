#pragma once
// Traduz controles (gamepad) e gestos de toque em eventos do sistema, para
// que TODO o GiraOS seja usavel sem teclado/mouse:
//   controle: direcional/analogico esq. = setas (com repeticao), A = Enter,
//             B = Esc, X = Espaco, Y = Tab, Start = Iniciar, Select = Alt+Tab,
//             analogico dir. = cursor, R1/R2 = clique, L1 = clique direito.
//   toque:    tocar = clique, arrastar = arrastar, toque longo = clique
//             direito, dois dedos na vertical = rolagem, deslizar da borda
//             inferior = Iniciar, da borda superior = Central de Controle.
#include "hal.hpp"
#include "hid.hpp"

namespace inmap {

inline InputEvent key_ev(Key k, uint32_t cp = 0, uint8_t mods = 0) {
    InputEvent e; e.type = InputEvent::Type::KEY; e.key = k; e.cp = cp; e.mods = mods; e.source = 2; return e;
}

class PadMapper {
public:
    // Layout dos botoes: indices (0 = botao 1) para sul/leste/oeste/norte etc.
    struct Layout { uint8_t south, east, west, north, l1, r1, l2, r2, select, start; };
    static constexpr Layout GENERIC = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
    static constexpr Layout SONY = {1, 2, 0, 3, 4, 5, 6, 7, 8, 9};   // Quadrado, X, Circulo, Triangulo...

    void set_layout(const Layout& l) { lay_ = l; }

    void update(const hid::PadState& s, uint64_t now_ms, EventQueue& q) {
        // direcional: hat ou analogico esquerdo (com histerese)
        int dx = s.hat_x, dy = s.hat_y;
        if (!dx && !dy) { dx = stick(s.axis[0], sx_); dy = stick(s.axis[1], sy_); }   // direcional tem prioridade
        dir(dx < 0, Key::LEFT, 0, now_ms, q);
        dir(dx > 0, Key::RIGHT, 1, now_ms, q);
        dir(dy < 0, Key::UP, 2, now_ms, q);
        dir(dy > 0, Key::DOWN, 3, now_ms, q);
        uint32_t b = s.buttons, ch = b ^ prev_;
        auto pressed = [&](uint8_t idx) { return (ch >> idx) & (b >> idx) & 1u; };
        auto changed = [&](uint8_t idx) { return (ch >> idx) & 1u; };
        if (pressed(lay_.south)) q.push(key_ev(Key::ENTER));
        if (pressed(lay_.east)) q.push(key_ev(Key::ESC));
        if (pressed(lay_.west)) q.push(key_ev(Key::CHAR, ' '));
        if (pressed(lay_.north)) q.push(key_ev(Key::TAB));
        if (pressed(lay_.start)) q.push(key_ev(Key::SUPER));
        if (pressed(lay_.select)) q.push(key_ev(Key::TAB, 0, Mod::ALT));
        // cliques: R1/R2 = esquerdo, L1 = direito (estado continuo, permite arrastar)
        uint8_t mb = static_cast<uint8_t>((((b >> lay_.r1) | (b >> lay_.r2)) & 1u) | (((b >> lay_.l1) & 1u) << 1));
        // cursor pelo analogico direito (curva quadratica, zona morta)
        int32_t rx = s.axis[2], ry = s.axis[5];   // Z/Rz na maioria dos controles HID
        if (rx == 0 && ry == 0) { rx = s.axis[3]; ry = s.axis[4]; }
        int32_t mx = curve(rx), my = curve(ry);
        if (mx || my || mb != mbtn_ || changed(lay_.r1) || changed(lay_.l1) || changed(lay_.r2)) {
            InputEvent e; e.type = InputEvent::Type::MOUSE; e.dx = mx; e.dy = my; e.buttons = mb; e.source = 2;
            q.push(e);
            mbtn_ = mb;
        }
        prev_ = b;
    }
    // Chamado periodicamente mesmo sem relatorio novo (repeticao e cursor continuo).
    void idle(const hid::PadState& s, uint64_t now_ms, EventQueue& q) { update(s, now_ms, q); }

private:
    static int stick(int32_t v, int& st) {
        if (st == 0) { if (v < -550) st = -1; else if (v > 550) st = 1; }
        else if (v > -350 && v < 350) st = 0;
        return st;
    }
    static int32_t curve(int32_t v) {
        if (v > -180 && v < 180) return 0;
        int32_t a = v < 0 ? -v : v;
        int32_t o = (a - 180) * (a - 180) / 32000 + 1;   // ate ~22 px por leitura
        return v < 0 ? -o : o;
    }
    void dir(bool on, Key k, int i, uint64_t now, EventQueue& q) {
        if (!on) { held_[i] = 0; return; }
        if (!held_[i]) { held_[i] = now ? now : 1; next_[i] = now + 400; q.push(key_ev(k)); return; }
        if (now >= next_[i]) { next_[i] = now + 110; q.push(key_ev(k)); }
    }
    Layout lay_ = GENERIC;
    uint32_t prev_ = 0;
    uint8_t mbtn_ = 0;
    int sx_ = 0, sy_ = 0;
    uint64_t held_[4] = {0, 0, 0, 0}, next_[4] = {0, 0, 0, 0};
};

class TouchGestures {
public:
    static constexpr uint64_t LONG_MS = 550;
    void update(const hid::TouchState& t, uint64_t now, EventQueue& q) {
        if (t.down && t.down2) { two_finger(t, q); return; }
        if (two_) { if (!t.down && !t.down2) two_ = false; return; }   // espera soltar tudo
        if (t.down && !down_) {
            down_ = true; t0_ = now; x0_ = t.x; y0_ = t.y; moved_ = false; long_fired_ = false; edge_ = 0;
            if (t.y > 65535 - 1600) edge_ = 1;        // borda inferior
            else if (t.y < 1200) edge_ = 2;           // borda superior
            if (!edge_) push_abs(t.x, t.y, 1, q);
            return;
        }
        if (t.down && down_) {
            int32_t ddx = t.x - x0_, ddy = t.y - y0_;
            if (ddx * ddx + ddy * ddy > 1300 * 1300) moved_ = true;
            if (edge_) {
                if (edge_ == 1 && ddy < -8000) { q.push(key_ev(Key::SUPER)); edge_ = 3; }
                else if (edge_ == 2 && ddy > 8000) { q.push(key_ev(Key::F9)); edge_ = 3; }
                return;
            }
            if (!moved_ && !long_fired_ && now - t0_ >= LONG_MS) {
                // toque longo: solta o esquerdo e faz um clique direito
                push_abs(x0_, y0_, 0, q);
                push_abs(x0_, y0_, 2, q);
                push_abs(x0_, y0_, 0, q);
                long_fired_ = true;
                return;
            }
            if (!long_fired_) push_abs(t.x, t.y, 1, q);
            return;
        }
        if (!t.down && down_) {
            down_ = false;
            if (edge_ == 1 || edge_ == 2) { push_abs(x0_, y0_, 1, q); push_abs(x0_, y0_, 0, q); }   // toque curto na borda = clique
            else if (!long_fired_ && edge_ != 3) push_abs(t.x ? t.x : x0_, t.y ? t.y : y0_, 0, q);
        }
    }
    // tick sem relatorio novo (o toque longo dispara mesmo sem movimento)
    void idle(uint64_t now, EventQueue& q) {
        if (down_ && !moved_ && !long_fired_ && !edge_ && now - t0_ >= LONG_MS) {
            push_abs(x0_, y0_, 0, q); push_abs(x0_, y0_, 2, q); push_abs(x0_, y0_, 0, q);
            long_fired_ = true;
        }
    }
private:
    static void push_abs(int32_t x, int32_t y, uint8_t buttons, EventQueue& q) {
        InputEvent e; e.type = InputEvent::Type::MOUSE; e.absolute = 1; e.dx = x; e.dy = y; e.buttons = buttons; e.source = 1;
        q.push(e);
    }
    void two_finger(const hid::TouchState& t, EventQueue& q) {
        int32_t my = (t.y + t.y2) / 2;
        if (!two_) {
            if (down_ && !long_fired_) push_abs(x0_, y0_, 0, q);   // cancela o arrasto do 1o dedo
            two_ = true; down_ = false; acc_y_ = my;
            return;
        }
        int32_t d = my - acc_y_;
        // rolagem "natural": dedos para cima = conteudo sobe (roda para baixo)
        while (d >= 2600) { InputEvent e; e.type = InputEvent::Type::MOUSE; e.wheel = 1; e.source = 1; q.push(e); acc_y_ += 2600; d -= 2600; }
        while (d <= -2600) { InputEvent e; e.type = InputEvent::Type::MOUSE; e.wheel = -1; e.source = 1; q.push(e); acc_y_ -= 2600; d += 2600; }
    }
    bool down_ = false, moved_ = false, long_fired_ = false, two_ = false;
    int edge_ = 0;
    uint64_t t0_ = 0;
    int32_t x0_ = 0, y0_ = 0, acc_y_ = 0;
};

} // namespace inmap

