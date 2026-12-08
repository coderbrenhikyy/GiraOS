#pragma once
// Pipo e o Vale dos Ventos — jogo de plataforma 2.5D original (v1.2).
//
// Personagem, fases, arte e nomes proprios (inspirado no genero, sem copiar
// nenhum jogo). Pipo, uma sementinha com uma folha na cabeca, atravessa 3
// fases: corre, pula (altura variavel), pisa em besouros, pega sementes,
// abre blocos-surpresa, usa molas, plataformas de mao unica, lanternas de
// salvamento e a folha planadora. Fisica em passo fixo de 120 Hz, com "tempo
// de coiote" e pulo antecipado. Visual 2.5D: blocos com face frontal, topo e
// lateral em projecao obliqua e fundo em camadas com paralaxe.
//
// Controles: setas ou A/D andam, Espaco/Z/W/Seta para cima pulam, X corre,
// Esc pausa, Enter comeca. O teclado PS/2 informa quando a tecla e solta; no
// modo firmware (UEFI) isso nao existe e a tecla segura e estimada pela
// repeticao automatica.
#include "../app_base.hpp"

namespace plat {

constexpr int ROWS = 16, TILE = 16, MAX_W = 160, MAX_ENEMY = 24;
constexpr float DT = 1.0f / 120.0f;
constexpr float GRAV = 1500, JUMP_V = 520, JUMP_CUT = 220, WALK = 110, RUN = 175, ACC = 1100, AIR_ACC = 700, FRICTION = 1400;
constexpr float MAX_FALL = 560, GLIDE_FALL = 110, SPRING_V = 760, STOMP_V = 300, COYOTE = 0.10f, BUFFER = 0.12f;
constexpr float PW = 12, PH = 14;

struct LevelDef { const char* name; int w; const char* rows[ROWS]; };
inline const LevelDef& level_def(int i);
constexpr int LEVELS = 3;

struct Input { bool left = false, right = false, jump = false, run = false; };
struct Enemy { bool alive = false; float x = 0, y = 0, vx = -36, vy = 0; float dead_t = 0; };

class World {
public:
    enum Result : uint8_t { NONE, CLEAR, DIED, GAME_OVER };
    int   level = 0, w = 0, seeds = 0, lives = 3;
    char  map[ROWS][MAX_W] = {};
    float px = 0, py = 0, vx = 0, vy = 0;            // posicao = pes (centro embaixo)
    bool  on_ground = false, leaf = false, facing_right = true;
    float coyote = 0, buffer = 0, invuln = 0, time = 0, squash = 0;
    float cp_x = 0, cp_y = 0;
    Enemy enemies[MAX_ENEMY] = {};
    int   nenemies = 0, stomps = 0, bonus_hits = 0;
    bool  jump_held = false;
    Result result = NONE;

    bool load(int idx) {
        if (idx < 0 || idx >= LEVELS) return false;
        const LevelDef& L = level_def(idx);
        level = idx; w = L.w > MAX_W ? MAX_W : L.w;
        nenemies = 0;
        for (int y = 0; y < ROWS; ++y)
            for (int x = 0; x < w; ++x) {
                char c = L.rows[y][x];
                if (c == 'P') { cp_x = (static_cast<float>(x) + 0.5f) * TILE; cp_y = static_cast<float>(y + 1) * TILE; c = '.'; }
                if (c == 'B') { if (nenemies < MAX_ENEMY) { Enemy& e = enemies[nenemies++]; e = Enemy{}; e.alive = true; e.x = (static_cast<float>(x) + 0.5f) * TILE; e.y = static_cast<float>(y + 1) * TILE; } c = '.'; }
                map[y][x] = c;
            }
        time = 0; result = NONE;
        respawn();
        return true;
    }
    void respawn() { px = cp_x; py = cp_y; vx = vy = 0; on_ground = false; coyote = buffer = 0; invuln = 1.0f; }
    char tile(int tx, int ty) const { if (tx < 0 || tx >= w) return '#'; if (ty < 0) return '.'; if (ty >= ROWS) return '.'; return map[ty][tx]; }
    static bool solid(char c) { return c == '#' || c == '=' || c == '?' || c == 'u'; }

    void step(const Input& in, float dt = DT) {
        if (result != NONE) return;
        time += dt;
        if (invuln > 0) invuln -= dt;
        if (squash > 0) squash -= dt * 4;
        // horizontal
        float target = (in.right ? 1.0f : 0.0f) - (in.left ? 1.0f : 0.0f);
        float maxv = in.run ? RUN : WALK;
        float acc = on_ground ? ACC : AIR_ACC;
        if (target != 0) {
            vx += target * acc * dt;
            if (vx > maxv) vx = vx - FRICTION * dt < maxv ? maxv : vx - FRICTION * dt;
            if (vx < -maxv) vx = vx + FRICTION * dt > -maxv ? -maxv : vx + FRICTION * dt;
            facing_right = target > 0;
        } else if (on_ground) {
            if (vx > 0) vx = vx - FRICTION * dt < 0 ? 0 : vx - FRICTION * dt;
            else if (vx < 0) vx = vx + FRICTION * dt > 0 ? 0 : vx + FRICTION * dt;
        }
        // pulo: antecipado (buffer) + tempo de coiote + altura variavel
        if (in.jump && !jump_held) buffer = BUFFER;
        jump_held = in.jump;
        if (buffer > 0) buffer -= dt;
        if (on_ground) coyote = COYOTE; else if (coyote > 0) coyote -= dt;
        if (buffer > 0 && coyote > 0) { vy = -JUMP_V; buffer = 0; coyote = 0; on_ground = false; squash = 0.6f; }
        if (!in.jump && vy < -JUMP_CUT) vy = -JUMP_CUT;
        vy += GRAV * dt;
        float maxfall = (leaf && in.jump && vy > 0) ? GLIDE_FALL : MAX_FALL;
        if (vy > maxfall) vy = maxfall;
        move_x(vx * dt);
        move_y(vy * dt);
        // objetos
        int tx0 = static_cast<int>((px - PW / 2) / TILE), tx1 = static_cast<int>((px + PW / 2 - 0.01f) / TILE);
        int ty0 = static_cast<int>((py - PH) / TILE), ty1 = static_cast<int>((py - 0.01f) / TILE);
        for (int ty = ty0; ty <= ty1; ++ty)
            for (int tx = tx0; tx <= tx1; ++tx) {
                if (tx < 0 || tx >= w || ty < 0 || ty >= ROWS) continue;
                char& c = map[ty][tx];
                if (c == 'o') { c = '.'; add_seed(); }
                else if (c == 'L') { c = '.'; leaf = true; }
                else if (c == 'C') { cp_x = (static_cast<float>(tx) + 0.5f) * TILE; cp_y = static_cast<float>(ty + 1) * TILE; c = 'c'; }
                else if (c == 'G') { result = CLEAR; return; }
                else if (c == '^' && invuln <= 0) { hurt(true); return; }
                else if (c == 'S' && vy >= 0) { vy = -SPRING_V; squash = 0.8f; }
            }
        if (py > (ROWS + 2) * TILE) { hurt(true); return; }
        // inimigos
        for (int i = 0; i < nenemies; ++i) {
            Enemy& e = enemies[i];
            if (!e.alive) { if (e.dead_t > 0) e.dead_t -= dt; continue; }
            float ex = e.x + e.vx * dt;
            int ftx = static_cast<int>((ex + (e.vx > 0 ? 7 : -7)) / TILE), fty = static_cast<int>((e.y - 4) / TILE);
            int gtx = static_cast<int>((ex + (e.vx > 0 ? 7 : -7)) / TILE), gty = static_cast<int>((e.y + 2) / TILE);
            if (solid(tile(ftx, fty)) || !solid(tile(gtx, gty))) e.vx = -e.vx; else e.x = ex;
            bool overlap = px + PW / 2 > e.x - 7 && px - PW / 2 < e.x + 7 && py > e.y - 10 && py - PH < e.y;
            if (!overlap) continue;
            if (vy > 0 && py - e.y < 7) { e.alive = false; e.dead_t = 0.5f; vy = -STOMP_V; ++stomps; squash = 0.5f; }
            else if (invuln <= 0) { hurt(false); return; }
        }
    }

    void hurt(bool fatal) {
        if (leaf && !fatal) { leaf = false; invuln = 1.2f; vy = -260; return; }
        leaf = false;
        if (--lives <= 0) { result = GAME_OVER; return; }
        result = DIED;
    }
    void add_seed() { if (++seeds >= 50) { seeds -= 50; ++lives; } }

private:
    void move_x(float d) {
        px += d;
        float top = py - PH + 0.5f, bot = py - 0.5f;
        int ty0 = static_cast<int>(top / TILE), ty1 = static_cast<int>(bot / TILE);
        if (d > 0) {
            int tx = static_cast<int>((px + PW / 2) / TILE);
            for (int ty = ty0; ty <= ty1; ++ty) if (solid(tile(tx, ty))) { px = static_cast<float>(tx) * TILE - PW / 2 - 0.001f; vx = 0; break; }
        } else if (d < 0) {
            float left = px - PW / 2;
            int tx = left < 0 ? -1 : static_cast<int>(left / TILE);
            for (int ty = ty0; ty <= ty1; ++ty) if (solid(tile(tx, ty))) { px = static_cast<float>(tx + 1) * TILE + PW / 2 + 0.001f; vx = 0; break; }
        }
    }
    void move_y(float d) {
        float old = py;
        py += d;
        int tx0 = static_cast<int>((px - PW / 2 + 0.5f) / TILE), tx1 = static_cast<int>((px + PW / 2 - 0.5f) / TILE);
        on_ground = false;
        if (d >= 0) {
            int ty = static_cast<int>(py / TILE);
            for (int tx = tx0; tx <= tx1; ++tx) {
                char c = tile(tx, ty);
                bool oneway = c == '-' && old <= static_cast<float>(ty) * TILE + 0.01f;
                if (solid(c) || oneway) {
                    py = static_cast<float>(ty) * TILE;
                    if (vy > 120) squash = 0.4f;
                    vy = 0; on_ground = true;
                    break;
                }
            }
        } else {
            float head = py - PH;
            int ty = head < 0 ? -1 : static_cast<int>(head / TILE);
            for (int tx = tx0; tx <= tx1; ++tx) {
                char c = tile(tx, ty);
                if (!solid(c)) continue;
                py = static_cast<float>(ty + 1) * TILE + PH;
                vy = 0;
                if (c == '?' && ty >= 0) { map[ty][tx] = 'u'; add_seed(); ++bonus_hits; }
                break;
            }
        }
    }
};

// ------------------------------------------------------------------ fases
inline const LevelDef& level_def(int i) {
    static constexpr LevelDef L[LEVELS] = {
        {"Campos do Amanhecer", 120, {
            "........................................................................................................................",
            "........................................................................................................................",
            "........................................................................................................................",
            "........................................................................................................................",
            ".....................................................................oooo...............................................",
            "........................................................................................................................",
            "........................................................................................................................",
            "........................................................................................................................",
            "........................................................................................................................",
            "..............................ooooo....................................................L................................",
            "........ooooo...?=?...........-----........................=..........................----..............................",
            "..........................................................==....................................ooooo...................",
            ".........................................................===........................................................G...",
            "..P.......................B.......................^^....====....C.....S....B................B...........^...........G...",
            "#########################################...#####################################..#####################################",
            "#########################################...#####################################..#####################################",
        }},
        {"Ruínas Flutuantes", 140, {
            "............................................................................................................................................",
            "............................................................................................................................................",
            "............................................................................................................................................",
            ".......................................................ooo..................................................................................",
            "............................................................................................................................................",
            "............................................................................................................................................",
            "............................................................................................................................................",
            "................................................................................................................ooooo.......................",
            ".............................................................................................................#..-----.......................",
            "...............................................oooo.........................................................##..............................",
            "............==?==.......oo....................------....................==?=?=.............................###..............................",
            ".......................----..................................-----...........................L............####..............................",
            "...........................................................................................-----.........#####..........................G...",
            "..P..............................B......B...............S.C...........^^......^^....B...B...........C...######..........B.....S.........G...",
            "#######################....###################......#########.....#########################.....############################################",
            "#######################....###################......#########.....#########################.....############################################",
        }},
        {"Vale dos Ventos", 150, {
            "......................................................................................................................................................",
            "......................................................................................................................................................",
            ".................................................ooo..................................................................................................",
            "......................................................................................................................................................",
            "......................................................................................................................................................",
            "......................................................................................................................................................",
            "......................................................................................................................................................",
            "......................................................................................................................................................",
            "............................................................ooooooooo......................................................=..........................",
            "......................ooooo................................-----------....................................................==......????................",
            "...........................................o.......................................---------..............ooooo..........===..........................",
            ".........................................-----...........................................................-------........====..........................",
            ".......................................................................................................................=====......................G...",
            "..P.....L..........................B..............S...C.................^^..B..^^...............B...B.C...............======....B.....B...........G...",
            "###################...........###########.....#############...........#############.........#############.......######################################",
            "###################...........###########.....#############...........#############.........#############.......######################################",
        }},
    };
    return L[(i >= 0 && i < LEVELS) ? i : 0];
}

} // namespace plat

class PlatformApp final : public App {
public:
    enum Screen : uint8_t { TITLE, PLAY, PAUSE, CLEAR, OVER, WIN };
    plat::World& world() { return w_; }
    Screen screen() const { return scr_; }
    int unlocked() const { return unlocked_; }
    bool release_seen() const { return release_seen_; }
    float best_time(int level) const { return (level >= 0 && level < plat::LEVELS) ? best_[level] : 0.0f; }
    void start(int level) { w_.lives = 3; w_.seeds = 0; w_.load(level); scr_ = PLAY; last_ = 0; acc_ = 0; }
    void click(int32_t ctrl, int32_t, int32_t) override {
        if (ctrl >= 10 && ctrl < 10 + plat::LEVELS) {
            int lv = ctrl - 10;
            if (lv == 0 || lv <= unlocked_) { start(lv); if (env_.desk) env_.desk->request_redraw(); }
        }
    }

    bool wants_key_up() const override { return true; }
    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY) return false;
        int k = -1;
        if (ev.key == Key::LEFT || (ev.key == Key::CHAR && (ev.cp | 0x20) == 'a')) k = 0;
        else if (ev.key == Key::RIGHT || (ev.key == Key::CHAR && (ev.cp | 0x20) == 'd')) k = 1;
        else if (ev.key == Key::UP || (ev.key == Key::CHAR && (ev.cp == ' ' || (ev.cp | 0x20) == 'z' || (ev.cp | 0x20) == 'w'))) k = 2;
        else if (ev.key == Key::CHAR && (ev.cp | 0x20) == 'x') k = 3;
        if (ev.released) {
            release_seen_ = true;
            if (k >= 0) held_[k] = false;
            return true;
        }
        if (k >= 0) {
            bool repeat = held_[k];
            held_[k] = true;
            pressed_ms_[k] = now_;
            repeat_[k] = repeat;
            if (scr_ != PLAY) return true;
            return true;
        }
        if (scr_ == TITLE && ev.key == Key::CHAR && ev.cp >= '1' && ev.cp <= '0' + plat::LEVELS) {
            int lv = static_cast<int>(ev.cp - '1');
            if (lv == 0 || lv <= unlocked_) { start(lv); return true; }
        }
        if (ev.key == Key::ESC) { if (scr_ == PLAY) scr_ = PAUSE; else if (scr_ == PAUSE) { scr_ = PLAY; last_ = 0; } return true; }
        if (ev.key == Key::ENTER) {
            if (scr_ == TITLE || scr_ == OVER) start(0);
            else if (scr_ == WIN) scr_ = TITLE;
            else if (scr_ == PAUSE) { scr_ = PLAY; last_ = 0; }
            else if (scr_ == CLEAR) { if (w_.level + 1 < plat::LEVELS) { int keep_l = w_.lives, keep_s = w_.seeds; w_.load(w_.level + 1); w_.lives = keep_l; w_.seeds = keep_s; scr_ = PLAY; last_ = 0; } else scr_ = WIN; }
            return true;
        }
        return false;
    }
    bool animating() const override { return scr_ == PLAY || scr_ == TITLE; }
    void tick(uint64_t now_ms) override {
        now_ = now_ms;
        if (scr_ == TITLE) { anim_ = static_cast<float>(now_ms % 100000) / 1000.0f; return; }
        if (scr_ != PLAY) { last_ = 0; return; }
        if (!last_) { last_ = now_ms; return; }
        float el = static_cast<float>(now_ms - last_) / 1000.0f;
        last_ = now_ms;
        if (el > 0.1f) el = 0.1f;
        acc_ += el;
        plat::Input in = input();
        int steps = 0;
        while (acc_ >= plat::DT && steps < 12) { w_.step(in); acc_ -= plat::DT; ++steps; if (w_.result != plat::World::NONE) break; }
        anim_ += el;
        if (w_.result == plat::World::CLEAR) {
            scr_ = CLEAR;
            if (w_.level + 1 > unlocked_) unlocked_ = w_.level + 1;
            if (best_[w_.level] == 0 || w_.time < best_[w_.level]) best_[w_.level] = w_.time;
            save();
        } else if (w_.result == plat::World::DIED) { w_.result = plat::World::NONE; w_.respawn(); }
        else if (w_.result == plat::World::GAME_OVER) scr_ = OVER;
    }
    // Estado das teclas: com "soltar" real (PS/2, simulador) e exato; sem ele, estimado pela repeticao.
    plat::Input input() const {
        plat::Input in;
        bool h[4];
        for (int k = 0; k < 4; ++k) {
            if (release_seen_) h[k] = held_[k];
            else h[k] = held_[k] && now_ - pressed_ms_[k] < (repeat_[k] ? 140u : 520u);
        }
        in.left = h[0]; in.right = h[1]; in.jump = h[2]; in.run = h[3];
        return in;
    }
    void render(Ui& ui, Rect body, bool focused) override;

private:
    plat::World w_{};
    Screen   scr_ = TITLE;
    bool     held_[4] = {}, repeat_[4] = {}, release_seen_ = false;
    uint64_t pressed_ms_[4] = {}, now_ = 0, last_ = 0;
    float    acc_ = 0, anim_ = 0, best_[plat::LEVELS] = {};
    int      unlocked_ = 0;
    bool     loaded_ = false;

    static void fmt_clock(char* out, size_t n, float sec) {
        out[0] = 0;
        if (sec < 0) sec = 0;
        uint64_t cs = static_cast<uint64_t>(sec * 100.0f + 0.5f);
        uint64_t m = cs / 6000, s = (cs / 100) % 60, c = cs % 100;
        if (m < 10) kstd::strcat_safe(out, "0", n);
        kstd::cat_u64(out, m, n); kstd::strcat_safe(out, ":", n);
        if (s < 10) kstd::strcat_safe(out, "0", n);
        kstd::cat_u64(out, s, n); kstd::strcat_safe(out, ".", n);
        if (c < 10) kstd::strcat_safe(out, "0", n);
        kstd::cat_u64(out, c, n);
    }

    void save() {
        if (!env_.fs) return;
        kbuf b;
        b.append("pipo 1\nliberadas "); b.append_i64(unlocked_); b.push('\n');
        for (int i = 0; i < plat::LEVELS; ++i) { b.append("recorde "); b.append_i64(i); b.push(' '); b.append_i64(static_cast<int64_t>(best_[i] * 1000)); b.push('\n'); }
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/jogos");
        if (dir >= 0) {
            int f = fs.find_child(dir, "pipo.txt");
            if (f < 0) f = fs.create(dir, "pipo.txt", false, "");
            if (f >= 0 && fs.write_bin(f, b.data, b.size, false) == FsError::OK) persist_to_boot_volume(fs, env_.info, f);
        }
        b.release();
    }
    void load_save() {
        loaded_ = true;
        if (!env_.fs) return;
        int f = env_.fs->resolve("/disco/jogos/pipo.txt", OmniFS::ROOT);
        if (f < 0) return;
        const char* q = env_.fs->node(f).content;
        while (*q) {
            const char* eol = q;
            while (*eol && *eol != '\n') ++eol;
            if (kstd::starts_with(q, "liberadas ")) {
                int64_t v = 0;
                if (kstd::parse_i64(q + 10, v)) unlocked_ = kstd::clamp_i32(static_cast<int32_t>(v), 0, plat::LEVELS);
            } else if (kstd::starts_with(q, "recorde ")) {
                const char* p = q + 8;
                int64_t idx = -1, ms = 0;
                while (*p == ' ') ++p;
                if (*p >= '0' && *p <= '9') {
                    idx = *p - '0';
                    ++p;
                    while (*p == ' ') ++p;
                    if (idx >= 0 && idx < plat::LEVELS && kstd::parse_i64(p, ms) && ms > 0)
                        best_[idx] = static_cast<float>(ms) / 1000.0f;
                }
            }
            q = *eol ? eol + 1 : eol;
        }
    }
    void draw_block(Compositor& g, float x, float y, float s, char c, bool top_open, bool right_open, int tx);
    void draw_pipo(Compositor& g, float x, float y, float s);
};

// ====================================================================== desenho
inline void PlatformApp::draw_block(Compositor& g, float x, float y, float s, char c, bool top_open, bool right_open, int tx) {
    float t = plat::TILE * s, d = 5 * s;
    Color front, top, side;
    if (c == '#') { front = rgba(150, 98, 60); top = rgba(116, 196, 84); side = rgba(110, 70, 42); }
    else if (c == '=') { front = rgba(196, 104, 70); top = rgba(226, 146, 104); side = rgba(150, 74, 50); }
    else if (c == '?') { front = rgba(240, 186, 60); top = rgba(255, 220, 120); side = rgba(190, 136, 30); }
    else if (c == 'u') { front = rgba(150, 140, 120); top = rgba(180, 170, 150); side = rgba(110, 100, 86); }
    else { front = rgba(170, 150, 110); top = rgba(200, 184, 140); side = rgba(130, 112, 80); }   // '-'
    if (c == '-') {
        float p[8] = {x, y, x + t, y, x + t + d, y - d, x + d, y - d};
        g.fill_poly(p, 4, top);
        g.fill_rect(static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(t + 1), static_cast<int32_t>(4 * s), front);
        return;
    }
    if (right_open) { float p[8] = {x + t, y, x + t + d, y - d, x + t + d, y + t - d, x + t, y + t}; g.fill_poly(p, 4, side); }
    if (top_open) { float p[8] = {x, y, x + t, y, x + t + d, y - d, x + d, y - d}; g.fill_poly(p, 4, top); }
    g.fill_rect(static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(t + 1), static_cast<int32_t>(t + 1), front);
    if (c == '#' && top_open) g.fill_rect(static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(t + 1), static_cast<int32_t>(4 * s), top);
    if (c == '=') { g.hline(static_cast<int32_t>(x), static_cast<int32_t>(x + t), static_cast<int32_t>(y + t / 2), side); g.vline(static_cast<int32_t>(x + ((tx & 1) ? t / 2 : t / 4)), static_cast<int32_t>(y), static_cast<int32_t>(y + t / 2), side); }
    if (c == '?') { Font f{static_cast<uint16_t>(11 * s), Weight::BOLD, false}; g.text_center({static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(t), static_cast<int32_t>(t)}, "?", rgba(150, 90, 20), f); }
}

inline void PlatformApp::draw_pipo(Compositor& g, float x, float y, float s) {
    float sq = w_.squash > 0 ? w_.squash : 0;
    float rx = 8 * s * (1 + 0.25f * sq), ry = 8 * s * (1 - 0.2f * sq);
    float cy = y - ry;
    bool blink = w_.invuln > 0 && (static_cast<int>(w_.invuln * 12) & 1);
    if (blink) return;
    float pts[32];
    for (int i = 0; i < 16; ++i) {
        float a = static_cast<float>(i) * 0.3926991f;
        pts[i * 2] = x + rx * static_cast<float>(kmath::cos(a)); pts[i * 2 + 1] = cy + ry * static_cast<float>(kmath::sin(a));
    }
    g.fill_poly(pts, 16, rgba(250, 186, 70));
    float f = w_.facing_right ? 1.0f : -1.0f;
    g.fill_circle(x + 3 * s * f, cy - 2 * s, 1.6f * s, rgba(40, 30, 30));
    g.fill_circle(x - 1 * s * f, cy - 2 * s, 1.6f * s, rgba(40, 30, 30));
    g.line(x, cy - ry, x + 2 * s, cy - ry - 5 * s, 1.5f * s, rgba(60, 130, 60));
    float leafp[8] = {x + 2 * s, cy - ry - 5 * s, x + 9 * s, cy - ry - 9 * s, x + 12 * s, cy - ry - 4 * s, x + 4 * s, cy - ry - 3 * s};
    g.fill_poly(leafp, 4, w_.leaf ? rgba(120, 230, 90) : rgba(80, 170, 70));
    if (w_.leaf) g.stroke_circle(x, cy, 11 * s, 1.0f, rgba(140, 240, 120, 120));
}

inline void PlatformApp::render(Ui& ui, Rect b, bool focused) {
    (void)focused;
    if (!loaded_) load_save();
    Compositor& g = *ui.g;
    // area de jogo: a fase tem 16 linhas; a escala encaixa a altura
    float s = static_cast<float>(b.h) / static_cast<float>(plat::ROWS * plat::TILE);
    float vw = static_cast<float>(b.w) / s;                     // largura visivel em unidades do mundo
    float camx = w_.px - vw * 0.4f;
    float maxcam = static_cast<float>(w_.w * plat::TILE) - vw;
    if (camx > maxcam) camx = maxcam;
    if (camx < 0) camx = 0;
    // ceu e paralaxe
    static constexpr Color SKY[plat::LEVELS][2] = {{{120, 190, 255, 255}, {255, 220, 170, 255}}, {{70, 90, 170, 255}, {200, 160, 220, 255}}, {{40, 60, 110, 255}, {120, 200, 210, 255}}};
    int li = w_.level % plat::LEVELS;
    g.vgradient(b, SKY[li][0], SKY[li][1]);
    for (int layer = 0; layer < 2; ++layer) {
        float par = layer == 0 ? 0.15f : 0.4f;
        Color c = layer == 0 ? rgba(150, 140, 200, 150) : rgba(90, 150, 110, 170);
        float base = static_cast<float>(b.bottom()) - static_cast<float>(b.h) * (layer == 0 ? 0.35f : 0.22f);
        float pts[64];
        int n = 0;
        float x0 = static_cast<float>(b.x);
        for (int i = 0; i < 30 && n < 60; ++i) {
            float wx = x0 + static_cast<float>(i) * static_cast<float>(b.w) / 27.0f;
            float world = (wx - x0) / s + camx * par;
            float hgt = static_cast<float>(kmath::sin(world * (layer ? 0.031 : 0.017))) * 0.5f + static_cast<float>(kmath::sin(world * 0.07 + layer)) * 0.25f;
            pts[n++] = wx; pts[n++] = base - hgt * static_cast<float>(b.h) * (layer ? 0.08f : 0.15f);
        }
        pts[n++] = static_cast<float>(b.right()); pts[n++] = static_cast<float>(b.bottom());
        pts[n++] = x0; pts[n++] = static_cast<float>(b.bottom());
        g.fill_poly(pts, n / 2, c);
    }
    for (int i = 0; i < 5; ++i) {                                 // nuvens
        float cxw = static_cast<float>(i) * 260.0f + anim_ * 6.0f - camx * 0.25f;
        float cx = static_cast<float>(b.x) + (cxw - static_cast<float>(static_cast<int>(cxw / (vw + 200)) ) * (vw + 200)) * s;
        float cy = static_cast<float>(b.y) + (20.0f + static_cast<float>(i % 3) * 18.0f) * s;
        g.fill_circle(cx, cy, 10 * s, rgba(255, 255, 255, 200)); g.fill_circle(cx + 10 * s, cy - 4 * s, 12 * s, rgba(255, 255, 255, 200)); g.fill_circle(cx + 22 * s, cy, 9 * s, rgba(255, 255, 255, 200));
    }
    Rect saved = g.clip();
    g.set_clip(b.intersect(saved));
    auto sx = [&](float wx) { return static_cast<float>(b.x) + (wx - camx) * s; };
    auto sy = [&](float wy) { return static_cast<float>(b.y) + wy * s; };
    int tx0 = static_cast<int>(camx / plat::TILE) - 1, tx1 = static_cast<int>((camx + vw) / plat::TILE) + 1;
    for (int ty = plat::ROWS - 1; ty >= 0; --ty)
        for (int tx = tx0; tx <= tx1; ++tx) {
            if (tx < 0 || tx >= w_.w) continue;
            char c = w_.map[ty][tx];
            float x = sx(static_cast<float>(tx * plat::TILE)), y = sy(static_cast<float>(ty * plat::TILE));
            float t = plat::TILE * s;
            if (plat::World::solid(c) || c == '-') draw_block(g, x, y, s, c, ty == 0 || !plat::World::solid(w_.map[ty - 1][tx]), tx + 1 >= w_.w || !plat::World::solid(w_.map[ty][tx + 1]), tx);
            else if (c == 'o') { float bob = static_cast<float>(kmath::sin(anim_ * 4 + tx)) * 1.5f * s; g.fill_circle(x + t / 2, y + t / 2 + bob, 4 * s, rgba(255, 210, 60)); g.fill_circle(x + t / 2 - 1 * s, y + t / 2 - 1.5f * s + bob, 1.4f * s, rgba(255, 250, 200)); }
            else if (c == '^') { for (int k = 0; k < 3; ++k) { float p[6] = {x + static_cast<float>(k) * t / 3, y + t, x + (static_cast<float>(k) + 0.5f) * t / 3, y + t * 0.35f, x + static_cast<float>(k + 1) * t / 3, y + t}; g.fill_poly(p, 3, rgba(200, 200, 215)); } }
            else if (c == 'S') { g.fill_rect(static_cast<int32_t>(x + 2 * s), static_cast<int32_t>(y + t * 0.55f), static_cast<int32_t>(t - 4 * s), static_cast<int32_t>(3 * s), rgba(220, 60, 60)); for (int k = 0; k < 3; ++k) g.line(x + 3 * s, y + t * (0.65f + 0.1f * k), x + t - 3 * s, y + t * (0.7f + 0.1f * k), 1.5f * s, rgba(160, 160, 170)); }
            else if (c == 'L') { float bob = static_cast<float>(kmath::sin(anim_ * 3)) * 2 * s; float p[8] = {x + 2 * s, y + t / 2 + bob, x + t / 2, y + 2 * s + bob, x + t - 2 * s, y + t / 2 + bob, x + t / 2, y + t - 2 * s + bob}; g.fill_poly(p, 4, rgba(110, 220, 90)); }
            else if (c == 'C' || c == 'c') { g.fill_rect(static_cast<int32_t>(x + t / 2 - 1 * s), static_cast<int32_t>(y + 3 * s), static_cast<int32_t>(2 * s), static_cast<int32_t>(t - 3 * s), rgba(90, 70, 50)); g.fill_circle(x + t / 2, y + 4 * s, 3.5f * s, c == 'c' ? rgba(255, 220, 90) : rgba(120, 120, 130)); }
            else if (c == 'G') { for (int k = 0; k < 3; ++k) g.arc(x + t / 2, y + t / 2, (4.0f + 3.0f * static_cast<float>(k)) * s, 2.0f * s, anim_ * 200.0f + static_cast<float>(k) * 60.0f, 240, rgba(120, 220, 255, static_cast<uint8_t>(220 - k * 50))); }
        }
    for (int i = 0; i < w_.nenemies; ++i) {
        const plat::Enemy& e = w_.enemies[i];
        if (!e.alive && e.dead_t <= 0) continue;
        float x = sx(e.x), y = sy(e.y);
        if (!e.alive) { g.fill_rect(static_cast<int32_t>(x - 7 * s), static_cast<int32_t>(y - 3 * s), static_cast<int32_t>(14 * s), static_cast<int32_t>(3 * s), rgba(70, 50, 90)); continue; }
        float leg = static_cast<float>(kmath::sin(anim_ * 14 + i)) * 2 * s;
        g.line(x - 5 * s, y - 2 * s, x - 7 * s + leg, y, 1.5f * s, rgba(40, 30, 50));
        g.line(x + 5 * s, y - 2 * s, x + 7 * s - leg, y, 1.5f * s, rgba(40, 30, 50));
        g.fill_circle(x, y - 6 * s, 7 * s, rgba(110, 70, 150));
        g.fill_circle(x + (e.vx > 0 ? 4 : -4) * s, y - 8 * s, 1.5f * s, rgba(255, 255, 255));
    }
    draw_pipo(g, sx(w_.px), sy(w_.py), s);
    g.set_clip(saved);
    // painel + cronometro speedrun
    Font hud = ui.font(Font{14, Weight::BOLD, false});
    char t[128] = "Sementes ";
    kstd::cat_u64(t, static_cast<uint64_t>(w_.seeds), sizeof(t));
    kstd::strcat_safe(t, "   Vidas ", sizeof(t));
    kstd::cat_u64(t, static_cast<uint64_t>(w_.lives > 0 ? w_.lives : 0), sizeof(t));
    kstd::strcat_safe(t, "   ", sizeof(t));
    kstd::strcat_safe(t, plat::level_def(w_.level).name, sizeof(t));
    if (scr_ != TITLE) {
        g.fill_round({b.x + ui.px(10), b.y + ui.px(10), g.text_width(t, hud) + ui.px(24), ui.px(30)}, ui.px(8), rgba(0, 0, 0, 120));
        g.text(b.x + ui.px(22), b.y + ui.px(16), t, rgba(255, 255, 255), hud);
        char clk[32];
        fmt_clock(clk, sizeof(clk), w_.time);
        Font cf = ui.font(Font{14, Weight::BOLD, true, gfont::Family::UI, true});
        int32_t cw = g.text_width(clk, cf) + ui.px(24);
        g.fill_round({b.right() - cw - ui.px(10), b.y + ui.px(10), cw, ui.px(30)}, ui.px(8), rgba(0, 0, 0, 130));
        g.text_center({b.right() - cw - ui.px(10), b.y + ui.px(10), cw, ui.px(30)}, clk, rgba(255, 230, 120), cf);
    }
    auto banner = [&](const char* title, const char* sub) {
        Rect r = {b.x + b.w / 2 - ui.px(260), b.y + b.h / 2 - ui.px(84), ui.px(520), ui.px(168)};
        g.fill_round(r, ui.px(16), rgba(0, 0, 0, 170));
        g.text_center({r.x, r.y + ui.px(16), r.w, ui.px(42)}, title, rgba(255, 255, 255), ui.font(Font{28, Weight::BOLD, false}));
        g.text_center({r.x, r.y + ui.px(64), r.w, ui.px(30)}, sub, rgba(235, 235, 245), ui.font(Type::body));
        return r;
    };
    if (scr_ == TITLE) {
        Rect r = banner("Pipo e o Vale dos Ventos", "Enter: começar   ←→ andar   Espaço pular   X correr   Esc pausa");
        int32_t bw = ui.px(154), gap = ui.px(10), bx0 = r.x + (r.w - (bw * plat::LEVELS + gap * (plat::LEVELS - 1))) / 2;
        for (int i = 0; i < plat::LEVELS; ++i) {
            bool open = i == 0 || i <= unlocked_;
            Rect br = {bx0 + i * (bw + gap), r.y + ui.px(106), bw, ui.px(44)};
            bool hv = open && ui.hot(br, Hit::APP, app_ctrl(WIN_PLATFORM, 10 + i));
            g.fill_round(br, ui.px(8), open ? (hv ? rgba(255, 255, 255, 55) : rgba(255, 255, 255, 28)) : rgba(255, 255, 255, 12));
            char lb[48] = "Fase "; kstd::cat_u64(lb, static_cast<uint64_t>(i + 1), sizeof(lb));
            if (!open) kstd::strcat_safe(lb, " (bloq.)", sizeof(lb));
            g.text_center({br.x, br.y + ui.px(4), br.w, ui.px(18)}, lb, open ? rgba(255, 255, 255) : rgba(160, 160, 175), ui.font(Type::body_bold));
            char rec[32] = "—";
            if (best_[i] > 0) fmt_clock(rec, sizeof(rec), best_[i]);
            g.text_center({br.x, br.y + ui.px(23), br.w, ui.px(16)}, rec, open ? rgba(255, 224, 120) : rgba(130, 130, 145), ui.font(Type::caption));
        }
    } else if (scr_ == PAUSE) banner("Pausa", "Enter ou Esc para continuar");
    else if (scr_ == CLEAR) {
        char clk[32]; fmt_clock(clk, sizeof(clk), w_.time);
        char sub[96] = "Tempo ";
        kstd::strcat_safe(sub, clk, sizeof(sub));
        kstd::strcat_safe(sub, " · Enter: próxima fase", sizeof(sub));
        banner("Fase concluída!", sub);
    } else if (scr_ == OVER) banner("Fim de jogo", "Enter: tentar de novo");
    else if (scr_ == WIN) banner("Você atravessou o Vale dos Ventos!", "Enter: voltar ao início");
}

