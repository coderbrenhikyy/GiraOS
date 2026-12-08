#pragma once
// Companheiro de area de trabalho e tempo de uso (v1.2).
//
// Gaspar, o ganso: um bichinho desenhado em vetor que anda por cima das
// janelas, deixa pegadas, dorme quando voce para de mexer no computador,
// foge quando clicado e traz bilhetes sugerindo uma pausa depois de um tempo
// de uso continuo. Ideia inspirada em companheiros de area de trabalho; arte,
// nome e comportamento sao proprios. Desligado por padrao; liga/desliga por
// Shift + tecla configuravel (padrao Shift+F11, livre no sistema) e tudo e
// configuravel no app "Tempo de uso". Ele nunca move o cursor nem bloqueia
// cliques fora do proprio desenho.
//
// Tempo de uso: segundos por app em foco, por dia (7 dias), com sessao
// continua (zera depois de 5 min sem atividade), limite diario opcional e
// pausa da contagem. Gravado em /disco/uso (no volume de boot quando o
// firmware permite).
#include "app_base.hpp"

// ------------------------------------------------------------------ tempo de uso
struct UsageDay {
    int32_t  day = -1;                  // dias desde 1970 (hora local)
    uint32_t secs[WIN_COUNT + 1] = {};  // ultimo = area de trabalho (nenhuma janela)
    uint32_t total = 0;
};

class UsageTracker {
public:
    static constexpr int DAYS = 7;
    static constexpr uint32_t IDLE_BREAK_S = 300;   // 5 min sem entrada = pausa
    UsageDay days[DAYS] = {};
    bool     paused = false;
    uint32_t limit_min = 0;            // 0 = sem limite
    bool     limit_warned = false;
    uint32_t session_secs = 0;
    bool     dirty = false;

    // Uma chamada por segundo de relogio. app = janela em foco (-1 = nenhuma).
    // Retorna true quando o limite diario acabou de ser ultrapassado.
    bool tick(int32_t today, int app, uint64_t idle_ms) {
        roll(today);
        if (idle_ms >= IDLE_BREAK_S * 1000ull) { session_secs = 0; return false; }
        if (paused) return false;
        int slot = (app >= 0 && app < WIN_COUNT) ? app : WIN_COUNT;
        ++days[0].secs[slot];
        ++days[0].total;
        ++session_secs;
        dirty = true;
        if (limit_min && !limit_warned && days[0].total >= limit_min * 60u) { limit_warned = true; return true; }
        return false;
    }
    void roll(int32_t today) {
        if (days[0].day == today) return;
        if (days[0].day >= 0) {
            int32_t gap = today - days[0].day;
            if (gap <= 0) { days[0].day = today; return; }       // relogio voltou: nao apaga nada
            for (int i = DAYS - 1; i >= 0; --i) {
                int src = i - gap;
                days[i] = src >= 0 ? days[src] : UsageDay{};
            }
        }
        days[0] = UsageDay{};
        days[0].day = today;
        limit_warned = false;
        dirty = true;
    }
    uint32_t today_secs(int app) const { int slot = (app >= 0 && app < WIN_COUNT) ? app : WIN_COUNT; return days[0].secs[slot]; }
    void reset() { for (auto& d : days) d = UsageDay{}; session_secs = 0; dirty = true; }

    void serialize(kbuf& b) const {
        b.clear();
        b.append("uso 1\npausado "); b.append_u64(paused ? 1 : 0);
        b.append("\nlimite "); b.append_u64(limit_min); b.push('\n');
        for (const auto& d : days) {
            if (d.day < 0) continue;
            b.append("dia "); b.append_i64(d.day);
            for (int i = 0; i <= WIN_COUNT; ++i) if (d.secs[i]) { b.push(' '); b.append_u64(static_cast<uint64_t>(i)); b.push(':'); b.append_u64(d.secs[i]); }
            b.push('\n');
        }
    }
    bool parse(const char* t, size_t n) {
        if (!t || n < 5 || !kstd::starts_with(t, "uso 1")) return false;
        reset();
        int nd = 0;
        size_t i = 0;
        while (i < n) {
            size_t e = i;
            while (e < n && t[e] != '\n') ++e;
            const char* line = t + i;
            size_t len = e - i;
            i = e + 1;
            auto num = [&](size_t& p, int64_t& v) -> bool {
                bool neg = false;
                if (p < len && line[p] == '-') { neg = true; ++p; }
                if (p >= len || line[p] < '0' || line[p] > '9') return false;
                v = 0;
                while (p < len && line[p] >= '0' && line[p] <= '9') { if (v < 100000000000LL) v = v * 10 + (line[p] - '0'); ++p; }
                if (neg) v = -v;
                return true;
            };
            int64_t v = 0;
            if (len > 8 && kstd::starts_with(line, "pausado ")) { size_t p = 8; if (num(p, v)) paused = v != 0; }
            else if (len > 7 && kstd::starts_with(line, "limite ")) { size_t p = 7; if (num(p, v) && v >= 0 && v <= 24 * 60) limit_min = static_cast<uint32_t>(v); }
            else if (len > 4 && kstd::starts_with(line, "dia ") && nd < DAYS) {
                size_t p = 4;
                if (!num(p, v) || v < 0 || v > 1000000) continue;
                UsageDay d;
                d.day = static_cast<int32_t>(v);
                while (p < len) {
                    while (p < len && line[p] == ' ') ++p;
                    int64_t a = 0, s = 0;
                    if (!num(p, a) || p >= len || line[p] != ':') break;
                    ++p;
                    if (!num(p, s)) break;
                    if (a >= 0 && a <= WIN_COUNT && s >= 0 && s <= 86400) { d.secs[a] = static_cast<uint32_t>(s); d.total += static_cast<uint32_t>(s); }
                }
                if (d.total > 86400) d.total = 86400;
                // o primeiro dia gravado e o mais recente; os outros vao para a posicao pela data
                int idx = nd == 0 ? 0 : days[0].day - d.day;
                if (idx >= 0 && idx < DAYS && (idx > 0 || nd == 0)) days[idx] = d;
                ++nd;
            }
        }
        dirty = false;
        return true;
    }
};

// ------------------------------------------------------------------ companheiro
struct CompanionSettings {
    bool     enabled = false;
    bool     footprints = true, notes = true, chase = false, talk = true;
    uint8_t  speed = 2;            // 1..3
    uint8_t  size = 2;             // 1..3
    uint8_t  hotkey = 0;           // sempre com Shift: 0 F11, 1 F12, 2 F6, 3 F7 (teclas de funcao: nao atrapalha digitar maiusculas)
    uint16_t break_minutes = 50;   // bilhete de pausa depois de tantos minutos de uso continuo
    bool     memes = true;         // v1.8: traz bilhetes/memes interativos divertidos
    bool     playful_nudge = false;// v1.8: modo brincalhao (cutuca o cursor opcionalmente)
    uint8_t  hat = 1;              // v1.8: 0=nenhum, 1=coroa elite, 2=cartola, 3=bone dev
};

class Companion {
public:
    enum State : uint8_t { OFF, WALK, IDLE, SLEEP, FETCH, DELIVER, CHASE, FLEE, HONK_DANCE, FETCH_MEME, PEEK_EDGE };
    static constexpr int MAX_PRINTS = 48;
    static constexpr int MAX_NOTES = 3;
    struct Print { float x, y; uint32_t born; int8_t side; };
    struct Note { bool on; int32_t x, y; char text[120]; };

    CompanionSettings cfg{};
    bool   paused = false;
    State  st = OFF;
    float  x = 0, y = 0, tx = 0, ty = 0;
    int    facing = 1;
    float  phase = 0, travel = 0;
    Print  prints[MAX_PRINTS] = {};
    int    nprints = 0, print_head = 0;
    Note   notes[MAX_NOTES] = {};
    uint64_t now = 0, state_t0 = 0, talk_until = 0, last_note = 0;
    uint32_t rng = 0x9E3779B9u;
    char   talk_text[24] = "";
    bool   carrying = false;
    char   pending[120] = "";
    uint32_t honk_count = 0;
    uint32_t poke_streak = 0;
    uint64_t last_poke_ms = 0;

    // v1.8: Memes e bilhetes interativos do Gaspar (Desktop Goose turbinado)
    void bring_random_meme() {
        static constexpr const char* MEMES[8] = {
            "Qua! Compilou com -Werror de primeira? Nao acredito!",
            "Aviso do Gaspar: salve seu codigo no /disco antes do cafe!",
            "Ring 0 sem pânico: ate o ganso respeita paginas de guarda.",
            "Dica pro: ACEScct + Kodak 2383 no Revela fica cinema puro!",
            "Honk! Voce ja bebeu agua hoje, engenheiro(a)?",
            "Gaspar invadiu a area de trabalho. Pague 1 pao para continuar.",
            "FAT32 nativo em NVMe: agora minhas pegadas sao persistentes!",
            "Modo Turbo: Shift+F11 liga/desliga o ganso a qualquer hora."
        };
        uint32_t idx = rand() % 8u;
        kstd::strcpy_safe(pending, MEMES[idx], sizeof(pending));
        if (active()) { enter(FETCH_MEME); fetch_target(); }
    }
    void celebrate_honk() {
        ++honk_count;
        say("HONK!");
        if (active()) enter(HONK_DANCE);
    }

    static const char* hotkey_name(uint8_t k) { static constexpr const char* N[4] = {"F11", "F12", "F6", "F7"}; return N[k & 3]; }
    bool matches_hotkey(const InputEvent& ev) const {
        if (!(ev.mods & Mod::SHIFT) || (ev.mods & (Mod::CTRL | Mod::ALT | Mod::SUPER))) return false;
        static constexpr Key K[4] = {Key::F11, Key::F12, Key::F6, Key::F7};
        return ev.key == K[cfg.hotkey & 3];
    }
    bool active() const { return cfg.enabled && st != OFF; }

    void set_enabled(bool on, Rect walk) {
        cfg.enabled = on;
        if (!on) { st = OFF; nprints = 0; return; }
        if (st == OFF) {                                   // entra pela esquerda, perto do chao
            x = static_cast<float>(walk.x) - 30.0f; y = static_cast<float>(walk.bottom() - walk.h / 5);
            pick_target(walk);
            enter(WALK);
        }
    }
    void poke() {                                          // clicado: foge ou faz danca do Honk!
        ++honk_count;
        if (now - last_poke_ms < 900) ++poke_streak; else poke_streak = 1;
        last_poke_ms = now;
        if (poke_streak >= 3) { poke_streak = 0; celebrate_honk(); return; }
        say("Quá!");
        enter(FLEE);
        float d = x - tx;
        tx = x + (d >= 0 ? 260.0f : -260.0f);
        ty = y + static_cast<float>(static_cast<int32_t>(rand() % 120) - 60);
    }
    // Pede um bilhete agora (tambem usado pelo lembrete de pausa).
    void bring_note(const char* text) {
        kstd::strcpy_safe(pending, text, sizeof(pending));
        if (active()) { enter(FETCH); fetch_target(); }
    }
    // v2.6: comandos usados pelo ganso do Instalador (travessuras roteirizadas).
    void walk_to(float px_, float py_) { tx = px_; ty = py_; enter(WALK); }
    void hold_at(float px_, float py_) { x = tx = px_; y = ty = py_; if (st != PEEK_EDGE) enter(PEEK_EDGE); }
    void shout(const char* s) { say(s); }
    void dance() { if (active()) enter(HONK_DANCE); }
    void nap_at(float px_, float py_) { tx = px_; ty = py_; if (st != SLEEP) enter(SLEEP); }
    bool at_target() const { return arrived(); }
    void close_note(int i) { if (i >= 0 && i < MAX_NOTES) notes[i].on = false; }
    int notes_open() const { int n = 0; for (const auto& nt : notes) n += nt.on; return n; }

    void update(uint64_t now_ms, Rect walk, int32_t cx, int32_t cy, uint64_t idle_ms, uint32_t session_min, int32_t pct) {
        uint64_t prev = now ? now : now_ms;
        now = now_ms;
        if (!active()) return;
        walk_ = walk;
        float dt = static_cast<float>(now_ms - prev) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        if (paused) return;
        float sc = static_cast<float>(pct) / 100.0f;
        float speed = (40.0f + 30.0f * static_cast<float>(cfg.speed)) * sc;
        // dorme quando ninguem mexe no computador
        if (idle_ms > 60000 && st != SLEEP && st != FETCH && st != DELIVER) { tx = static_cast<float>(walk.x + walk.w / 8); ty = static_cast<float>(walk.bottom() - 10); enter(SLEEP); }
        if (st == SLEEP && idle_ms < 1000) { say("Quá?"); pick_target(walk); enter(WALK); }
        // bilhete de pausa
        if (cfg.notes && cfg.break_minutes && session_min >= cfg.break_minutes && (last_note == 0 || now_ms - last_note > static_cast<uint64_t>(cfg.break_minutes) * 60000ull) &&
            st != FETCH && st != DELIVER && st != SLEEP) {
            char msg[120] = "Você está há ";
            kstd::cat_u64(msg, session_min, sizeof(msg));
            kstd::strcat_safe(msg, " min no computador. Que tal uma pausa para esticar as pernas?", sizeof(msg));
            last_note = now_ms;
            bring_note(msg);
        }
        float mult = 1.0f;
        switch (st) {
            case WALK:
                if (cfg.chase && (rand() % 4000) < 3) enter(CHASE);
                else if (arrived()) { if (rand() % 3 == 0) enter(IDLE); else pick_target(walk); }
                break;
            case IDLE:
                if (now_ms - state_t0 > 1500 + rand() % 2000) { if (cfg.talk && rand() % 4 == 0) say("Quá!"); pick_target(walk); enter(WALK); }
                break;
            case CHASE:
                tx = static_cast<float>(cx); ty = static_cast<float>(cy) + 30.0f * sc;
                mult = 1.6f;
                if (now_ms - state_t0 > 6000 || !cfg.chase) { pick_target(walk); enter(WALK); }
                break;
            case FLEE:
                mult = 3.0f;
                if (arrived() || now_ms - state_t0 > 2500) { pick_target(walk); enter(WALK); }
                break;
            case FETCH_MEME:
            case FETCH:                                    // vai ate a borda buscar o bilhete/meme
                mult = 1.4f;
                if (arrived()) { carrying = true; tx = static_cast<float>(walk.x + walk.w / 2 + static_cast<int32_t>(rand() % 200) - 100); ty = static_cast<float>(walk.y + walk.h / 2); enter(DELIVER); }
                break;
            case DELIVER:
                if (arrived()) {
                    carrying = false;
                    drop_note(pending, sc);
                    pending[0] = 0;
                    if (cfg.talk) say("Quá!");
                    enter(IDLE);
                }
                break;
            case HONK_DANCE:
                phase += dt * 14.0f;
                if ((static_cast<uint32_t>(now_ms / 180) & 1u) == 0) facing = 1; else facing = -1;
                if (now_ms - state_t0 > 2200) { pick_target(walk); enter(WALK); }
                break;
            case PEEK_EDGE:
                if (now_ms - state_t0 > 2600) { pick_target(walk); enter(WALK); }
                break;
            case SLEEP: break;
            default: break;
        }
        if (st == SLEEP && arrived()) { phase = 0; return; }
        // anda ate o alvo
        float dx = tx - x, dy = ty - y;
        float d = __builtin_sqrtf(dx * dx + dy * dy);
        float step = speed * mult * dt;
        if (d > 1.0f && st != IDLE) {
            if (step > d) step = d;
            x += dx / d * step; y += dy / d * step;
            if (dx > 0.5f) facing = 1;
            else if (dx < -0.5f) facing = -1;
            phase += step * 0.18f / sc;
            travel += step;
            if (cfg.footprints && travel > 22.0f * sc) {
                travel = 0;
                Print& p = prints[print_head];
                p.x = x; p.y = y; p.born = static_cast<uint32_t>(now_ms / 100); p.side = (print_head & 1) ? 1 : -1;
                print_head = (print_head + 1) % MAX_PRINTS;
                if (nprints < MAX_PRINTS) ++nprints;
            }
        }
    }

    // Area do desenho (pes em x,y) para clique.
    bool hit(int32_t mx, int32_t my, int32_t pct) const {
        if (!active()) return false;
        float s = scale(pct);
        float cxp = x, cyp = y - 22.0f * s;
        float dx = static_cast<float>(mx) - cxp, dy = static_cast<float>(my) - cyp;
        return dx * dx + dy * dy <= (26.0f * s) * (26.0f * s);
    }
    Rect note_rect(int i, int32_t pct) const { int32_t w = 230 * pct / 100, h = 112 * pct / 100; return {notes[i].x - w / 2, notes[i].y - h / 2, w, h}; }
    Rect note_close(int i, int32_t pct) const { Rect r = note_rect(i, pct); int32_t b = 22 * pct / 100; return {r.right() - b - 6 * pct / 100, r.y + 6 * pct / 100, b, b}; }
    int note_hit(int32_t mx, int32_t my, int32_t pct) const {
        for (int i = MAX_NOTES - 1; i >= 0; --i) if (notes[i].on && note_rect(i, pct).contains(mx, my)) return i;
        return -1;
    }

    void render(Compositor& g, const Theme& t, int32_t pct, const Font& small, const Font& body) {
        if (!cfg.enabled) return;
        float s = scale(pct);
        // pegadas (somem em 12 s)
        uint32_t nowd = static_cast<uint32_t>(now / 100);
        for (int i = 0; i < nprints; ++i) {
            const Print& p = prints[i];
            uint32_t age = nowd - p.born;
            if (age > 120) continue;
            uint8_t a = static_cast<uint8_t>(140 - age * 140 / 120);
            Color c = rgba(214, 120, 40, a);
            float px = p.x + static_cast<float>(p.side) * 4.0f * s, py = p.y;
            g.line(px, py, px - 4 * s, py - 5 * s, 1.5f, c);
            g.line(px, py, px, py - 6 * s, 1.5f, c);
            g.line(px, py, px + 4 * s, py - 5 * s, 1.5f, c);
        }
        // bilhetes
        for (int i = 0; i < MAX_NOTES; ++i) {
            if (!notes[i].on) continue;
            Rect r = note_rect(i, pct);
            g.shadow(r, 6 * pct / 100, 14 * pct / 100, 70, 4 * pct / 100);
            g.fill_round(r, 6 * pct / 100, rgba(255, 236, 140));
            g.text_wrapped({r.x + 12 * pct / 100, r.y + 10 * pct / 100, r.w - 44 * pct / 100, r.h - 16 * pct / 100}, notes[i].text, rgba(70, 56, 20), body);
            Rect cb = note_close(i, pct);
            g.fill_round(cb, cb.w / 2, rgba(0, 0, 0, 30));
            g.text_center(cb, "×", rgba(70, 56, 20), body);
        }
        if (st == OFF) return;
        float bob = (st == WALK || st == CHASE || st == FLEE || st == FETCH || st == DELIVER) ? static_cast<float>(kmath::sin(static_cast<double>(phase))) : 0.0f;
        float fx = static_cast<float>(facing);
        Color white = rgba(250, 250, 246), shade = rgba(214, 214, 206), orange = rgba(240, 138, 36), ink = rgba(40, 40, 46);
        // sombra no chao
        ellipse(g, x, y + 1 * s, 16 * s, 4 * s, rgba(0, 0, 0, 50));
        // patas
        float l1 = bob * 5 * s, l2 = -bob * 5 * s;
        g.line(x - 4 * s * fx, y - 10 * s, x - 4 * s * fx + l1, y, 2.2f * s, orange);
        g.line(x + 4 * s * fx, y - 10 * s, x + 4 * s * fx + l2, y, 2.2f * s, orange);
        // corpo, asa, pescoco e cabeca
        float by = y - 18 * s + (st == SLEEP ? 3 * s : 0);
        ellipse(g, x - 3 * s * fx, by, 16 * s, 10 * s, white);
        ellipse(g, x - 6 * s * fx, by - 1 * s, 9 * s, 5.5f * s, shade);
        float hx = x + 10 * s * fx, hy = by - 16 * s;
        if (st == SLEEP) { hx = x + 4 * s * fx; hy = by - 6 * s; }
        if (st == IDLE && ((now / 400) & 1)) hy += 4 * s;          // bica o chao
        g.line(x + 6 * s * fx, by - 4 * s, hx, hy + 3 * s, 7.0f * s, white);
        g.fill_circle(hx, hy, 6.5f * s, white);
        float bk[6] = {hx + 5 * s * fx, hy - 1.5f * s, hx + 13 * s * fx, hy + 1.0f * s, hx + 5 * s * fx, hy + 3.0f * s};
        g.fill_poly(bk, 3, orange);
        if (st == SLEEP) {
            g.line(hx + 0.5f * s * fx, hy - 1 * s, hx + 3.5f * s * fx, hy - 1 * s, 1.5f, ink);
            uint64_t z = (now / 600) % 3;
            g.text(static_cast<int32_t>(hx + 8 * s * fx), static_cast<int32_t>(hy - 22 * s - static_cast<float>(z) * 4 * s), z == 2 ? "z Z" : "z", rgba(90, 110, 160), body);
        } else {
            g.fill_circle(hx + 2 * s * fx, hy - 1.5f * s, 1.4f * s, ink);
        }
        if (carrying) {                                     // bilhete no bico
            float nx = hx + 12 * s * fx, ny = hy + 2 * s;
            g.fill_round({static_cast<int32_t>(nx - 7 * s), static_cast<int32_t>(ny), static_cast<int32_t>(14 * s), static_cast<int32_t>(10 * s)}, 2, rgba(255, 236, 140));
        }
        if (paused) g.text(static_cast<int32_t>(x - 8 * s), static_cast<int32_t>(by - 40 * s), "II", t.text2, small);
        // balao de fala
        if (cfg.talk && now < talk_until && talk_text[0]) {
            int32_t bw = g.text_width(talk_text, small) + 16 * pct / 100, bh = 22 * pct / 100;
            Rect br = {static_cast<int32_t>(hx) - bw / 2, static_cast<int32_t>(hy - 40 * s), bw, bh};
            g.fill_round(br, bh / 2, rgba(255, 255, 255, 235));
            g.stroke_round(br, bh / 2, rgba(0, 0, 0, 60), 1.0f);
            g.text_center(br, talk_text, ink, small);
        }
    }

    void serialize(kbuf& b) const {
        b.clear();
        b.append("companheiro 1\n");
        const struct { const char* k; int v; } F[] = {{"ativo", cfg.enabled}, {"pegadas", cfg.footprints}, {"bilhetes", cfg.notes}, {"perseguir", cfg.chase},
                                                       {"falar", cfg.talk}, {"velocidade", cfg.speed}, {"tamanho", cfg.size}, {"atalho", cfg.hotkey}, {"pausa_min", cfg.break_minutes}};
        for (const auto& f : F) { b.append(f.k); b.push(' '); b.append_i64(f.v); b.push('\n'); }
    }
    bool parse(const char* t, size_t n) {
        if (!t || n < 13 || !kstd::starts_with(t, "companheiro 1")) return false;
        size_t i = 0;
        while (i < n) {
            size_t e = i;
            while (e < n && t[e] != '\n') ++e;
            char line[64];
            size_t len = e - i < sizeof(line) - 1 ? e - i : sizeof(line) - 1;
            for (size_t k = 0; k < len; ++k) line[k] = t[i + k];
            line[len] = 0;
            i = e + 1;
            const char* sp = line;
            while (*sp && *sp != ' ') ++sp;
            if (!*sp) continue;
            int64_t v = 0;
            if (!kstd::parse_i64(sp + 1, v)) continue;
            auto key = [&](const char* k) { size_t kl = kstd::strlen(k); return static_cast<size_t>(sp - line) == kl && kstd::starts_with(line, k); };
            if (key("ativo")) cfg.enabled = v != 0;
            else if (key("pegadas")) cfg.footprints = v != 0;
            else if (key("bilhetes")) cfg.notes = v != 0;
            else if (key("perseguir")) cfg.chase = v != 0;
            else if (key("falar")) cfg.talk = v != 0;
            else if (key("velocidade")) cfg.speed = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(v), 1, 3));
            else if (key("tamanho")) cfg.size = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(v), 1, 3));
            else if (key("atalho")) cfg.hotkey = static_cast<uint8_t>(kstd::clamp_i32(static_cast<int32_t>(v), 0, 3));
            else if (key("pausa_min")) cfg.break_minutes = static_cast<uint16_t>(kstd::clamp_i32(static_cast<int32_t>(v), 0, 600));
        }
        return true;
    }

private:
    Rect walk_{0, 0, 0, 0};
    uint32_t rand() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
    float scale(int32_t pct) const { return static_cast<float>(pct) / 100.0f * (0.75f + 0.25f * static_cast<float>(cfg.size)); }
    void enter(State s) { st = s; state_t0 = now; }
    bool arrived() const { float dx = tx - x, dy = ty - y; return dx * dx + dy * dy < 9.0f; }
    void say(const char* s) { kstd::strcpy_safe(talk_text, s, sizeof(talk_text)); talk_until = now + 1400; }
    void pick_target(Rect w) {
        if (w.w <= 0 || w.h <= 0) return;
        tx = static_cast<float>(w.x + 30 + static_cast<int32_t>(rand() % static_cast<uint32_t>(kstd::max_i32(1, w.w - 60))));
        ty = static_cast<float>(w.y + w.h / 3 + static_cast<int32_t>(rand() % static_cast<uint32_t>(kstd::max_i32(1, w.h * 2 / 3 - 20))));
    }
    void fetch_target() { tx = static_cast<float>(walk_.x - 40); ty = y; }
    void drop_note(const char* text, float sc) {
        int slot = 0;
        for (int i = 0; i < MAX_NOTES; ++i) if (!notes[i].on) { slot = i; break; }
        Note& n = notes[slot];
        n.on = true;
        n.x = static_cast<int32_t>(x + 60.0f * sc * static_cast<float>(facing));
        n.y = static_cast<int32_t>(y - 90.0f * sc);
        if (walk_.w > 0) {
            n.x = kstd::clamp_i32(n.x, walk_.x + 130, walk_.right() - 130);
            n.y = kstd::clamp_i32(n.y, walk_.y + 70, walk_.bottom() - 70);
        }
        kstd::strcpy_safe(n.text, text && text[0] ? text : "Lembrete: beba um pouco de água.", sizeof(n.text));
    }
    static void ellipse(Compositor& g, float cx, float cy, float rx, float ry, Color c) {
        static constexpr float U[16][2] = {{1, 0}, {0.924f, 0.383f}, {0.707f, 0.707f}, {0.383f, 0.924f}, {0, 1}, {-0.383f, 0.924f}, {-0.707f, 0.707f}, {-0.924f, 0.383f},
                                          {-1, 0}, {-0.924f, -0.383f}, {-0.707f, -0.707f}, {-0.383f, -0.924f}, {0, -1}, {0.383f, -0.924f}, {0.707f, -0.707f}, {0.924f, -0.383f}};
        float pts[32];
        for (int i = 0; i < 16; ++i) { pts[i * 2] = cx + U[i][0] * rx; pts[i * 2 + 1] = cy + U[i][1] * ry; }
        g.fill_poly(pts, 16, c);
    }
};

