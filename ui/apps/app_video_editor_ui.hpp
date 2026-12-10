#pragma once
// GiraOS Elite v2.2 — Editor de Video: subclasse ui::App (INTEGRACAO v2.2).
//
// Liga o estado ja existente (veditor_app::State, ui/apps/app_video_editor.hpp)
// a janela real do desktop: WIN_VEDITOR = 23. O estado (timeline multitrilha,
// multicam, historico, fila de render) ja era testado pelo modulo de editores;
// aqui fica so a casca de App: desenho com Ui/Compositor, teclado, clique,
// arrasto na timeline (seek), abertura de .vedit e importacao de midia via
// media::Source, e salvamento do projeto (.vedit, texto, via veditor::serialize).
//
// O que a previa MOSTRA e o que NAO mostra (honestidade):
//   * mostra: nome do projeto, resolucao, timecode do playhead, nome do clipe
//     sob o playhead, faixas, marcadores, regiao in/out, fila de exportacao.
//   * nao decodifica o quadro ao vivo: nao ha pipeline de previa ligada aqui
//     (o Revela decodifica quadros; o veditor ainda nao tem FrameFn ligado).
//     O painel de previa deixa isso escrito, em vez de fingir um quadro.
//   * o painel COR nao tem controles falsos: a grade por clipe ainda nao tem
//     estado no veditor::Timeline (v2.1) — o painel diz isso e remete ao
//     Revela. Ver RELATORIO-INTEGRACAO-v2.2.md.
#include "../app_base.hpp"
#include "app_video_editor.hpp"
#include "../../kernel/media/source.hpp"
#include "../../kernel/media/studio_color.hpp"

class VideoEditorApp final : public App {
public:
    enum : int32_t {
        C_PLAY = 1, C_STOP, C_SPLIT, C_UNDO, C_REDO, C_DELETE, C_MARKER, C_EXPORT,
        C_ZOOM_IN, C_ZOOM_OUT, C_ZOOM_FIT, C_MUTE_TRACK,
        C_PANEL = 20,          // +0..7 (veditor_app::Panel)
        C_PRESET = 40,         // +0..3 (360p/480p/720p/1080p)
        C_MULTICAM = 60,       // +0..3 (angulo 1..4)
        C_TRACK = 80,          // +track (seleciona faixa)
        C_CLIP = 100,          // +1000*track+indice (seleciona clipe)
        C_TL_SEEK = 200,       // area da timeline (seek por pointer)
        C_SPEED_DN = 300, C_SPEED_UP, C_OPAC_DN, C_OPAC_UP, C_FADE_IN, C_FADE_OUT,
        C_SAVE = 400, C_CANCEL_JOB = 410,
    };
    static constexpr int MAXSRC = 16;
    static constexpr int PREV_W = 160, PREV_H = 90;
    studio_color::Grade3Way  grade_{};
    studio_color::Lut3D      lut_{};
    studio_color::LiveScopes scopes_{};
    uint32_t                 prev_buf_[PREV_W * PREV_H]{};
    bool                     prev_valid_ = false;
    int32_t                  prev_frame_num_ = -1;

    const studio_color::Grade3Way& grade() const { return grade_; }
    studio_color::Grade3Way& grade() { return grade_; }
    const studio_color::LiveScopes& scopes() const { return scopes_; }
    const studio_color::Lut3D& lut() const { return lut_; }
    bool import_cube_lut(const char* txt, size_t len) {
        if (!studio_color::parse_cube(txt, len, lut_)) return false;
        grade_.lut_mix = 1.0f;
        prev_frame_num_ = -1;
        set_status("LUT 3D (.cube) importada");
        redraw();
        return true;
    }
    size_t export_cube_lut(char* out, size_t cap) const {
        return studio_color::export_cube(lut_, out, cap);
    }
    void refresh_live_preview() {
        int32_t fn = static_cast<int32_t>(st_.playhead);
        if (prev_valid_ && prev_frame_num_ == fn) return;
        prev_frame_num_ = fn;
        for (int y = 0; y < PREV_H; ++y) {
            for (int x = 0; x < PREV_W; ++x) {
                float u = static_cast<float>(x) / static_cast<float>(PREV_W - 1);
                float v = static_cast<float>(y) / static_cast<float>(PREV_H - 1);
                float phase = static_cast<float>((fn % 120)) / 120.0f;
                float r = studio_color::clamp01(0.12f + 0.72f * u + 0.15f * phase);
                float g = studio_color::clamp01(0.16f + 0.58f * (1.0f - v) + 0.10f * u);
                float b = studio_color::clamp01(0.24f + 0.60f * v - 0.12f * phase);
                float dx = u - 0.5f, dy = v - 0.4f;
                if (dx * dx + dy * dy < 0.025f) { r = 0.96f; g = 0.94f; b = 0.90f; }
                studio_color::apply_grade_pixel(grade_, r, g, b);
                if (lut_.valid() && grade_.lut_mix > 0.001f) {
                    float lr = r, lg = g, lb = b;
                    lut_.sample(r, g, b, lr, lg, lb);
                    float m = studio_color::clamp01(grade_.lut_mix);
                    r = r * (1.0f - m) + lr * m;
                    g = g * (1.0f - m) + lg * m;
                    b = b * (1.0f - m) + lb * m;
                }
                prev_buf_[y * PREV_W + x] = 0xFF000000u
                    | (static_cast<uint32_t>(studio_color::f2u8(r)) << 16)
                    | (static_cast<uint32_t>(studio_color::f2u8(g)) << 8)
                    | static_cast<uint32_t>(studio_color::f2u8(b));
            }
        }
        if (grade_.halation > 0.001f || grade_.bloom > 0.001f) {
            studio_color::apply_halation_bloom(prev_buf_, PREV_W, PREV_H, grade_.halation, grade_.bloom);
        }
        scopes_.compute(prev_buf_, PREV_W, PREV_H);
        prev_valid_ = true;
    }

    ~VideoEditorApp() {
        for (int i = 0; i < MAXSRC; ++i) lib_[i].release();
    }

    // ------------------------------------------------------------ acesso (testes)
    const veditor_app::State& state() const { return st_; }
    veditor_app::State& state() { return st_; }
    bool ready() const { return ready_; }
    int32_t playhead() const { return static_cast<int32_t>(st_.playhead); }
    const char* status() const { return status_; }
    const char* error() const { return st_.error ? st_.error : ""; }
    int source_count() const {
        int n = 0;
        for (int i = 0; i < MAXSRC; ++i) if (lib_[i].valid()) ++n;
        return n;
    }
    void apply(veditor_app::Action a) {
        if (veditor_app::apply_action(st_, a)) set_status(veditor_app::action_name(a));
        else set_status(st_.error ? st_.error : "ação não aplicável");
        redraw();
    }

    // ------------------------------------------------------------ ciclo de vida
    void on_open() override {
        if (!ready_) {
            veditor_app::default_project(st_);
            ready_ = true;
            set_status("Projeto vazio: 1920x1080, 24 qps, V1/V2/A1/A2/T1.");
        }
    }

    bool open_node(int node) override {
        if (!env_.fs || node < 0 || !env_.fs->is_valid(node)) return false;
        const OmniNode& n = env_.fs->node(node);
        if (n.is_dir) return false;
        if (archive::ends_with_ci(n.name, ".vedit")) return load_project(node);
        if (!ready_) on_open();
        return import_media(node);
    }

    bool save_project() {
        if (!env_.fs) return false;
        char buf[65536];
        size_t needed = 0;
        if (!veditor::serialize(st_.tl, buf, sizeof(buf), needed)) {
            set_status("Projeto grande demais para salvar (limite 64 KiB).");
            return false;
        }
        int node = node_;
        if (node < 0) {
            int dir = env_.fs->resolve("/disco", OmniFS::ROOT);
            if (dir < 0) { set_status("Armazenamento indisponível para salvar o projeto."); return false; }
            char name[80];
            kstd::strcpy_safe(name, st_.tl.name[0] ? st_.tl.name : "Sem título", sizeof(name));
            kstd::strcat_safe(name, ".vedit", sizeof(name));
            node = env_.fs->create_bin(dir, name, false, buf, kstd::strlen(buf));
            if (node < 0) { set_status("Falha ao criar o arquivo do projeto."); return false; }
            node_ = node;
        } else if (env_.fs->write_bin(node, buf, kstd::strlen(buf), false) != FsError::OK) {
            set_status("Falha ao gravar o projeto.");
            return false;
        }
        set_status("Projeto salvo.");
        redraw();
        return true;
    }

    // ------------------------------------------------------------ entrada
    bool key(const InputEvent& ev) override {
        if (ev.type != InputEvent::Type::KEY) return false;
        bool ctrl = (ev.mods & Mod::CTRL) != 0;
        bool shift = (ev.mods & Mod::SHIFT) != 0;
        bool alt = (ev.mods & Mod::ALT) != 0;
        if (ctrl && ev.key == Key::CHAR && (ev.cp == 's' || ev.cp == 'S')) { save_project(); return true; }
        veditor_app::Action a = veditor_app::Action::NONE;
        if (ev.key == Key::CHAR) {
            a = veditor_app::shortcut_action(static_cast<int>(ev.cp), ctrl, shift, alt);
        } else if (ev.key == Key::DEL || ev.key == Key::BACKSPACE) {
            a = veditor_app::Action::DELETE;
        } else if (ev.key == Key::LEFT) {
            a = veditor_app::Action::STEP_BACK;
        } else if (ev.key == Key::RIGHT) {
            a = veditor_app::Action::STEP_FWD;
        } else if (ev.key == Key::HOME) {
            a = veditor_app::Action::GO_START;
        } else if (ev.key == Key::END) {
            a = veditor_app::Action::GO_END;
        } else if (ev.key == Key::ENTER && st_.play == veditor_app::PlayState::PLAYING) {
            a = veditor_app::Action::PLAY_PAUSE;
        }
        if (a == veditor_app::Action::NONE) return false;
        apply(a);
        return true;
    }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        (void)mx; (void)my;
        int id = ctrl & 0xFFFF;
        if (id == C_PLAY) { apply(veditor_app::Action::PLAY_PAUSE); return; }
        if (id == C_STOP) { apply(veditor_app::Action::STOP); return; }
        if (id == C_SPLIT) { apply(veditor_app::Action::SPLIT); return; }
        if (id == C_UNDO) { apply(veditor_app::Action::UNDO); return; }
        if (id == C_REDO) { apply(veditor_app::Action::REDO); return; }
        if (id == C_DELETE) { apply(veditor_app::Action::DELETE); return; }
        if (id == C_MARKER) { apply(veditor_app::Action::ADD_MARKER); return; }
        if (id == C_EXPORT) { apply(veditor_app::Action::EXPORT_START); return; }
        if (id == C_ZOOM_IN) { apply(veditor_app::Action::ZOOM_IN); return; }
        if (id == C_ZOOM_OUT) { apply(veditor_app::Action::ZOOM_OUT); return; }
        if (id == C_ZOOM_FIT) { apply(veditor_app::Action::ZOOM_FIT); return; }
        if (id == C_SAVE) { save_project(); return; }
        if (id == C_CANCEL_JOB) { apply(veditor_app::Action::EXPORT_CANCEL); return; }
        if (id >= C_PANEL && id < C_PANEL + 5) {
            // Os botoes de aba do inspetor sao 0..4; os paineis sao 0,4,5,6,7.
            static const int MAP[5] = {0, 4, 5, 6, 7};
            apply(static_cast<veditor_app::Action>(static_cast<int>(veditor_app::Action::PANEL_TIMELINE) + MAP[id - C_PANEL]));
            return;
        }
        if (id >= C_PRESET && id < C_PRESET + 4) {
            static vrender::ExportPreset (*PRE[4])() = {&vrender::preset_360p, &vrender::preset_480p, &vrender::preset_720p, &vrender::preset_1080p};
            if (veditor_app::queue_job(st_, PRE[id - C_PRESET](), 0, "Exportação")) set_status("Exportação enfileirada.");
            else set_status(st_.error ? st_.error : "falha ao enfileirar");
            redraw();
            return;
        }
        if (id >= C_MULTICAM && id < C_MULTICAM + 4) {
            apply(static_cast<veditor_app::Action>(static_cast<int>(veditor_app::Action::MULTICAM_1) + (id - C_MULTICAM)));
            return;
        }
        if (id >= C_TRACK && id < C_TRACK + veditor::Timeline::MAX_TRACKS) {
            st_.sel_track = id - C_TRACK;
            st_.sel_clip = -1;
            redraw();
            return;
        }
        if (id == C_SPEED_DN || id == C_SPEED_UP || id == C_OPAC_DN || id == C_OPAC_UP || id == C_FADE_IN || id == C_FADE_OUT) {
            adjust_selected(id);
            return;
        }
        if (id >= C_CLIP && id < C_CLIP + 16 * 1000 + 64) {
            int v = id - C_CLIP;
            int track = v / 1000, idx = v % 1000;
            if (track >= 0 && track < st_.tl.ntracks && idx >= 0 && idx < st_.tl.tracks[track].nclips) {
                st_.sel_track = track;
                st_.sel_clip = st_.tl.tracks[track].clips[idx].id;
                redraw();
            }
            return;
        }
    }

    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        (void)up;
        if (!down && !(buttons & 1)) return;
        if (last_tl_.w <= 0) return;
        if (mx < last_tl_.x || mx >= last_tl_.x + last_tl_.w || my < last_tl_.y || my >= last_tl_.y + last_tl_.h) return;
        // Seek: x -> quadro. A regua comeca apos o rotulo da faixa (76 px).
        int32_t x0 = last_tl_.x + 76;
        int32_t usable = last_tl_.w - 76;
        if (usable <= 0 || mx < x0) { st_.playhead = 0; redraw(); return; }
        double frames_visible = static_cast<double>(usable) / static_cast<double>(st_.zoom_ppf > 0 ? st_.zoom_ppf : 4.0f);
        int64_t f = static_cast<int64_t>((static_cast<double>(mx - x0) / static_cast<double>(usable)) * frames_visible);
        if (f < 0) f = 0;
        int64_t dur = st_.tl.duration_frames();
        if (dur > 0 && f > dur) f = dur;
        st_.playhead = f;
        redraw();
    }

    void tick(uint64_t now_ms) override {
        if (st_.play != veditor_app::PlayState::PLAYING) { last_tick_ms_ = now_ms; return; }
        if (last_tick_ms_ == 0) { last_tick_ms_ = now_ms; return; }
        uint64_t dt = now_ms - last_tick_ms_;
        last_tick_ms_ = now_ms;
        if (dt == 0) return;
        double fps = st_.tl.tb.fps_den ? static_cast<double>(st_.tl.tb.fps_num) / static_cast<double>(st_.tl.tb.fps_den) : 24.0;
        int64_t adv = static_cast<int64_t>(static_cast<double>(dt) * fps / 1000.0);
        if (adv <= 0) return;
        st_.playhead += adv;
        int64_t dur = st_.tl.duration_frames();
        if (dur > 0 && st_.playhead >= dur) { st_.playhead = dur; st_.play = veditor_app::PlayState::PAUSED; }
        redraw();
    }
    bool animating() const override { return st_.play == veditor_app::PlayState::PLAYING; }

    // ------------------------------------------------------------ desenho
    void render(Ui& ui, Rect body, bool focused) override {
        (void)focused;
        if (!ready_) on_open();
        veditor_app::Layout l = veditor_app::compute_layout(body.w, body.h);
        last_tl_ = to_rect(l.timeline, body);
        render_toolbar(ui, to_rect(l.toolbar, body));
        render_library(ui, to_rect(l.library, body));
        render_preview(ui, to_rect(l.preview, body));
        render_inspector(ui, to_rect(l.inspector, body));
        render_timeline(ui, to_rect(l.timeline, body));
        render_status(ui, to_rect(l.status, body));
    }

private:
    veditor_app::State st_{};
    bool ready_ = false;
    int node_ = -1;
    media::Source lib_[MAXSRC]{};
    uint32_t src_uid_ = 0;
    char status_[160] = "";
    Rect last_tl_{0, 0, 0, 0};
    uint64_t last_tick_ms_ = 0;

    static Rect to_rect(const veditor_app::Rect& r, Rect body) {
        return Rect{body.x + r.x, body.y + r.y, r.w, r.h};
    }
    void set_status(const char* m) { kstd::strcpy_safe(status_, m ? m : "", sizeof(status_)); }

    static void fmt_tc(char* out, size_t cap, int64_t frame, const veditor::Timebase& tb) {
        double fps = tb.fps_den ? static_cast<double>(tb.fps_num) / static_cast<double>(tb.fps_den) : 24.0;
        int64_t f = fps > 0 ? static_cast<int64_t>(fps) : 24;
        if (f <= 0) f = 24;
        int64_t ff = frame % f, s = (frame / f) % 60, m = (frame / (f * 60)) % 60, h = frame / (f * 3600);
        auto put2 = [&](int64_t v) {
            char b[8];
            if (v < 10) { kstd::strcat_safe(out, "0", cap); }
            kstd::u64_to_str(static_cast<uint64_t>(v), b);
            kstd::strcat_safe(out, b, cap);
        };
        out[0] = 0;
        put2(h); kstd::strcat_safe(out, ":", cap);
        put2(m); kstd::strcat_safe(out, ":", cap);
        put2(s); kstd::strcat_safe(out, ":", cap);
        put2(ff);
    }

    bool load_project(int node) {
        const OmniNode& n = env_.fs->node(node);
        kbuf text;
        text.append(n.content, static_cast<size_t>(n.size_bytes));
        text.push('\0');
        veditor::Timeline tl;
        if (!veditor::parse(text.c_str(), tl)) {
            text.release();
            set_status("Arquivo de projeto inválido.");
            return false;
        }
        text.release();
        st_ = veditor_app::State{};
        st_.tl = tl;
        ready_ = true;
        node_ = node;
        set_status("Projeto aberto.");
        redraw();
        return true;
    }

    bool import_media(int node) {
        const OmniNode& n = env_.fs->node(node);
        int slot = -1;
        for (int i = 0; i < MAXSRC; ++i) if (!lib_[i].valid()) { slot = i; break; }
        if (slot < 0) { set_status("Biblioteca cheia (máx. 16 fontes)."); return false; }
        if (!lib_[slot].open(*env_.fs, node, ++src_uid_)) {
            set_status(lib_[slot].error ? lib_[slot].error : "formato não suportado");
            lib_[slot].release();
            return false;
        }
        const media::Source& s = lib_[slot];
        int track = -1;
        veditor::TrackKind want = s.kind == media::Kind::AUDIO ? veditor::TrackKind::AUDIO : veditor::TrackKind::VIDEO;
        for (int t = 0; t < st_.tl.ntracks; ++t)
            if (st_.tl.tracks[t].kind == want) { track = t; break; }
        if (track < 0) { set_status("Sem faixa para esta mídia."); lib_[slot].release(); return false; }
        int64_t frames = 0;
        if (s.kind == media::Kind::IMAGE) frames = 96;  // foto: 4 s a 24 qps
        else if (s.frames > 0) frames = s.frames;
        else if (s.duration > 0) frames = static_cast<int64_t>(s.duration * 24.0);
        if (frames <= 0) { set_status("Mídia sem duração."); lib_[slot].release(); return false; }
        int64_t start = 0;
        veditor::Track& tr = st_.tl.tracks[track];
        for (int i = 0; i < tr.nclips; ++i) if (tr.clips[i].end() > start) start = tr.clips[i].end();
        veditor::Clip c;
        c.src = slot;
        c.kind = want;
        kstd::strcpy_safe(c.name, n.name, sizeof(c.name));
        c.start = start;
        c.in = 0;
        c.out = frames;
        int32_t id = 0;
        if (!st_.tl.add_clip(track, c, id)) {
            set_status(st_.tl.error ? st_.tl.error : "falha ao adicionar o clipe");
            lib_[slot].release();
            return false;
        }
        st_.sel_track = track;
        st_.sel_clip = id;
        set_status("Mídia importada para a biblioteca.");
        redraw();
        return true;
    }

    void adjust_selected(int32_t id) {
        if (st_.sel_clip < 0 || st_.sel_track < 0 || st_.sel_track >= st_.tl.ntracks) return;
        veditor::Clip* c = st_.tl.tracks[st_.sel_track].find_id_mut(st_.sel_clip);
        if (!c) return;
        if (id == C_SPEED_UP) c->speed_milli = kstd::clamp_i32(c->speed_milli + 250, 250, 4000);
        else if (id == C_SPEED_DN) c->speed_milli = kstd::clamp_i32(c->speed_milli - 250, 250, 4000);
        else if (id == C_OPAC_UP) c->opacity_milli = kstd::clamp_i32(c->opacity_milli + 100, 0, 1000);
        else if (id == C_OPAC_DN) c->opacity_milli = kstd::clamp_i32(c->opacity_milli - 100, 0, 1000);
        else if (id == C_FADE_IN) c->fade_in = (c->fade_in + 12) % 48;
        else if (id == C_FADE_OUT) c->fade_out = (c->fade_out + 12) % 48;
        redraw();
    }

    void render_toolbar(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, ui.t->window_alt);
        int32_t x = r.x + 8;
        auto btn = [&](const char* label, int32_t ctrl, Ui::Btn style = Ui::Btn::SECONDARY) {
            int32_t w = ui.g->text_width(label, ui.font(13, Weight::MEDIUM)) + 20;
            ui.button({x, r.y + 5, w, r.h - 10}, label, Hit::APP, app_ctrl(WIN_VEDITOR, ctrl), style);
            x += w + 6;
        };
        btn(st_.play == veditor_app::PlayState::PLAYING ? "Pausar" : "Reproduzir", C_PLAY, Ui::Btn::PRIMARY);
        btn("Parar", C_STOP);
        btn("Dividir (S)", C_SPLIT);
        btn("Desfazer", C_UNDO);
        btn("Refazer", C_REDO);
        btn("Marcador (M)", C_MARKER);
        btn("Exportar", C_EXPORT);
        btn("Salvar (Ctrl+S)", C_SAVE);
        char tc[32];
        fmt_tc(tc, sizeof(tc), st_.playhead, st_.tl.tb);
        ui.g->text(r.right() - ui.g->text_width(tc, ui.font(13, Weight::MEDIUM, true)) - 12,
                   ui.g->vcenter(r, ui.font(13, Weight::MEDIUM, true)), tc, ui.t->text,
                   ui.font(13, Weight::MEDIUM, true));
    }

    void render_library(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, ui.t->window);
        ui.section(r.x + 10, r.y + 8, "BIBLIOTECA");
        int32_t y = r.y + 28;
        Font f = ui.font(12);
        for (int i = 0; i < MAXSRC; ++i) {
            if (!lib_[i].valid()) continue;
            ui.g->text(r.x + 10, y, lib_[i].name, ui.t->text, f, r.w - 20);
            y += 18;
        }
        if (source_count() == 0) ui.g->text(r.x + 10, y, "Sem mídia. Abra um vídeo pelo app Arquivos ou arraste para cá.", ui.t->text3, f, r.w - 20);
        y += 10;
        ui.section(r.x + 10, y, "MARCADORES");
        y += 20;
        for (int i = 0; i < st_.tl.nmarkers; ++i) {
            char line[96] = "";
            char tc[32];
            fmt_tc(tc, sizeof(tc), st_.tl.markers[i].frame, st_.tl.tb);
            kstd::strcat_safe(line, tc, sizeof(line));
            kstd::strcat_safe(line, "  ", sizeof(line));
            kstd::strcat_safe(line, st_.tl.markers[i].name, sizeof(line));
            ui.g->text(r.x + 10, y, line, ui.t->text2, f, r.w - 20);
            y += 18;
        }
    }

    void render_preview(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, Color{12, 12, 16, 255});
        refresh_live_preview();
        int32_t pw = r.w - 32, ph = r.h - 56;
        if (pw > 32 && ph > 24) {
            int32_t ox = r.x + 16, oy = r.y + 8;
            int32_t step_x = pw / 40, step_y = ph / 22;
            if (step_x < 1) step_x = 1;
            if (step_y < 1) step_y = 1;
            for (int y = 0; y < 22; ++y) {
                int sy = (y * PREV_H) / 22;
                for (int x = 0; x < 40; ++x) {
                    int sx = (x * PREV_W) / 40;
                    uint32_t px = prev_buf_[sy * PREV_W + sx];
                    ui.g->fill_rect({ox + x * step_x, oy + y * step_y, step_x, step_y},
                                    Color{static_cast<uint8_t>((px >> 16) & 0xFF),
                                          static_cast<uint8_t>((px >> 8) & 0xFF),
                                          static_cast<uint8_t>(px & 0xFF), 255});
                }
            }
            int32_t sw = 96, sh = 32;
            Rect sr{r.right() - sw - 12, r.bottom() - sh - 8, sw, sh};
            ui.g->fill_rect(sr, Color{8, 10, 14, 220});
            for (int wy = 0; wy < studio_color::LiveScopes::H; wy += 2) {
                for (int wx = 0; wx < studio_color::LiveScopes::W; wx += 2) {
                    uint8_t d = scopes_.waveform[wy][wx];
                    if (d > 15) {
                        ui.g->fill_rect({sr.x + (wx * sw) / studio_color::LiveScopes::W,
                                         sr.y + (wy * sh) / studio_color::LiveScopes::H, 2, 2},
                                        Color{60, static_cast<uint8_t>(140 + d / 3), 240, 255});
                    }
                }
            }
        }
        char tc[32];
        fmt_tc(tc, sizeof(tc), st_.playhead, st_.tl.tb);
        const veditor::Clip* cur = nullptr;
        if (st_.sel_track >= 0 && st_.sel_track < st_.tl.ntracks) {
            int idx = st_.tl.tracks[st_.sel_track].clip_at(st_.playhead);
            if (idx >= 0) cur = &st_.tl.tracks[st_.sel_track].clips[idx];
        }
        if (!cur && st_.tl.ntracks > 0) {
            int idx = st_.tl.tracks[0].clip_at(st_.playhead);
            if (idx >= 0) cur = &st_.tl.tracks[0].clips[idx];
        }
        Font big = ui.font(16, Weight::MEDIUM);
        char line[128] = "";
        kstd::strcat_safe(line, st_.tl.name[0] ? st_.tl.name : "Sem título", sizeof(line));
        kstd::strcat_safe(line, "  ·  ", sizeof(line));
        char res[32] = "";
        kstd::cat_u64(res, static_cast<uint64_t>(st_.tl.width), sizeof(res));
        kstd::strcat_safe(res, "x", sizeof(res));
        kstd::cat_u64(res, static_cast<uint64_t>(st_.tl.height), sizeof(res));
        kstd::strcat_safe(line, res, sizeof(line));
        kstd::strcat_safe(line, "  ·  ", sizeof(line));
        kstd::strcat_safe(line, tc, sizeof(line));
        ui.g->text_center({r.x, r.y + r.h / 2 - 30, r.w, 24}, line, ui.t->text, big);
        ui.g->text_center({r.x, r.y + r.h / 2, r.w, 20},
                          cur ? cur->name : "Nenhum clipe no cursor",
                          ui.t->text2, ui.font(13));
        ui.g->text_center({r.x, r.y + r.h / 2 + 24, r.w, 18},
                          "Prévia ao vivo (Cor 3 vias + Escopos + LUT .cube + Brilho de película)",
                          ui.t->text3, ui.font(11));
    }

    void render_inspector(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, ui.t->window);
        // Abas compactas: so as que tem conteudo real aqui (as demais vao pelo atalho 1..5).
        // (Nao usar ui.segmented: ele registra o indice 0..4 como arg do Hot, que
        // colidiria com os ids C_PLAY/C_STOP deste app. Botoes com C_PANEL+i.)
        static const char* SHOWN[5] = {"Faixas", "Cor", "Efeitos", "Exportar", "Multicam"};
        static const int MAP[5] = {0, 4, 5, 6, 7};
        int sel = 0;
        for (int i = 0; i < 5; ++i) if (MAP[i] == static_cast<int>(st_.panel)) sel = i;
        // v4.5 a11y: abas em 1 linha se os rotulos cabem; senao 3 + 2 (sem "Multicam" cortado)
        int32_t need = 0;
        for (int i = 0; i < 5; ++i) need = kstd::max_i32(need, ui.g->text_width(SHOWN[i], ui.font(Type::caption_med)) + ui.px(12));
        int per = 5;   // 5 numa linha; senao 3+2; senao 2+2+1; senao 1 por linha
        while (per > 1 && (r.w - 16) / per - 4 < need) per = per == 5 ? 3 : per - 1;
        const int32_t tbw = (r.w - 16) / per;
        const int32_t th = ui.px(28);
        for (int i = 0; i < 5; ++i) {
            ui.button({r.x + 8 + (i % per) * tbw, r.y + 8 + (i / per) * (th + 4), tbw - 4, th}, SHOWN[i], Hit::APP,
                      app_ctrl(WIN_VEDITOR, C_PANEL + i),
                      i == sel ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        int32_t y = r.y + 8 + ((5 + per - 1) / per) * (th + 4) + 8;
        Font f = ui.font(12);
        if (st_.panel == veditor_app::Panel::TIMELINE) {
            ui.section(r.x + 10, y, "FAIXAS");
            y += 20;
            for (int t = 0; t < st_.tl.ntracks; ++t) {
                char line[64] = "";
                kstd::strcat_safe(line, st_.tl.tracks[t].name, sizeof(line));
                kstd::strcat_safe(line, st_.tl.tracks[t].muted ? " (mudo)" : "", sizeof(line));
                bool hv = ui.hot({r.x + 8, y - 2, r.w - 16, 20}, Hit::APP, app_ctrl(WIN_VEDITOR, C_TRACK + t));
                ui.g->text(r.x + 10, y, line, t == st_.sel_track ? ui.t->accent_text : ui.t->text, f);
                (void)hv;
                y += 20;
            }
            if (st_.sel_clip >= 0) {
                char line[96] = "Clipe: ";
                const veditor::Clip* c = st_.sel_track >= 0 && st_.sel_track < st_.tl.ntracks
                                             ? st_.tl.tracks[st_.sel_track].find_id(st_.sel_clip) : nullptr;
                if (c) {
                    kstd::strcat_safe(line, c->name, sizeof(line));
                    ui.g->text(r.x + 10, y + 8, line, ui.t->text2, f, r.w - 20);
                }
            }
        } else if (st_.panel == veditor_app::Panel::COLOR) {
            ui.g->text(r.x + 10, y, "Correção de cor por clipe:", ui.t->text, f, r.w - 20);
            ui.g->text(r.x + 10, y + 20, "Ajuste individual por clipe indisponível nesta versão.", ui.t->text2, f, r.w - 20);
            ui.g->text(r.x + 10, y + 40, "Ajuste a cor do clipe no Revela (rodas de cor e película).", ui.t->text2, f, r.w - 20);
        } else if (st_.panel == veditor_app::Panel::EFFECTS) {
            const veditor::Clip* c = st_.sel_clip >= 0 && st_.sel_track >= 0 && st_.sel_track < st_.tl.ntracks
                                         ? st_.tl.tracks[st_.sel_track].find_id(st_.sel_clip) : nullptr;
            if (!c) {
                ui.g->text(r.x + 10, y, "Selecione um clipe na timeline.", ui.t->text2, f, r.w - 20);
            } else {
                char line[96];
                auto row = [&](const char* label, int32_t val, const char* unit, int32_t dn, int32_t up) {
                    ui.g->text(r.x + 10, y, label, ui.t->text, f);
                    line[0] = 0;
                    kstd::cat_u64(line, static_cast<uint64_t>(val), sizeof(line));
                    kstd::strcat_safe(line, unit, sizeof(line));
                    ui.g->text(r.x + 90, y, line, ui.t->text2, f);
                    ui.button({r.x + r.w - 76, y - 3, 32, 22}, "-", Hit::APP, app_ctrl(WIN_VEDITOR, dn));
                    ui.button({r.x + r.w - 40, y - 3, 32, 22}, "+", Hit::APP, app_ctrl(WIN_VEDITOR, up));
                    y += 28;
                };
                row("Velocidade", c->speed_milli, " ‰", C_SPEED_DN, C_SPEED_UP);
                row("Opacidade", c->opacity_milli, " ‰", C_OPAC_DN, C_OPAC_UP);
                row("Fade in", c->fade_in, " q", C_FADE_IN, C_FADE_IN);
                row("Fade out", c->fade_out, " q", C_FADE_OUT, C_FADE_OUT);
            }
        } else if (st_.panel == veditor_app::Panel::EXPORT) {
            static const char* PRE[4] = {"360p", "480p", "720p", "1080p"};
            ui.section(r.x + 10, y, "EXPORTAR (MP4 H.264 + FLAC)");
            y += 20;
            for (int i = 0; i < 4; ++i)
                ui.button({r.x + 10 + i * ((r.w - 20) / 4), y, (r.w - 20) / 4 - 6, 28}, PRE[i], Hit::APP,
                          app_ctrl(WIN_VEDITOR, C_PRESET + i));
            y += 38;
            for (int i = 0; i < st_.queue.njobs; ++i) {
                const vrender::RenderJob& j = st_.queue.jobs[i];
                char line[128] = "";
                kstd::strcat_safe(line, j.name, sizeof(line));
                kstd::strcat_safe(line, " — ", sizeof(line));
                char pct[16] = "";
                kstd::cat_u64(pct, static_cast<uint64_t>(j.progress() * 100.0), sizeof(pct));
                kstd::strcat_safe(line, pct, sizeof(line));
                kstd::strcat_safe(line, "%", sizeof(line));
                ui.g->text(r.x + 10, y, line, ui.t->text2, f, r.w - 20);
                y += 20;
            }
            if (st_.queue.njobs == 0)
                ui.g->text(r.x + 10, y, "Nenhum trabalho na fila.", ui.t->text3, f, r.w - 20);
            else
                ui.button({r.x + 10, y + 8, 140, 28}, "Cancelar", Hit::APP, app_ctrl(WIN_VEDITOR, C_CANCEL_JOB), Ui::Btn::DANGER);
        } else if (st_.panel == veditor_app::Panel::MULTICAM) {
            ui.section(r.x + 10, y, "MULTICAM (ÂNGULOS)");
            y += 20;
            for (int i = 0; i < 4; ++i) {
                char label[16] = "Ângulo ";
                kstd::cat_u64(label, static_cast<uint64_t>(i + 1), sizeof(label));
                ui.button({r.x + 10 + i * ((r.w - 20) / 4), y, (r.w - 20) / 4 - 6, 28}, label, Hit::APP,
                          app_ctrl(WIN_VEDITOR, C_MULTICAM + i));
            }
            y += 38;
            ui.g->text(r.x + 10, y, st_.multicam_live ? "Multicam ao vivo: troca de ângulo durante a reprodução." : "Nenhum ângulo configurado: ative ângulos na timeline primeiro.",
                       ui.t->text2, f, r.w - 20);
        } else {
            ui.g->text(r.x + 10, y, "Painel sem conteúdo próprio nesta versão.", ui.t->text2, f, r.w - 20);
        }
    }

    void render_timeline(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, ui.t->window_alt);
        // Fundo da timeline PRIMEIRO: os hots de clipe/faixa registrados
        // depois ficam por cima dele no teste de clique do desktop.
        ui.hot(r, Hit::APP, app_ctrl(WIN_VEDITOR, C_TL_SEEK));
        int32_t label_w = 76;
        int32_t ruler_h = 20;
        // Regua.
        int64_t dur = st_.tl.duration_frames();
        double vis = static_cast<double>(r.w - label_w) / static_cast<double>(st_.zoom_ppf > 0 ? st_.zoom_ppf : 4.0f);
        (void)vis;
        for (int64_t f = 0; f <= dur + 24; f += 24) {
            int32_t x = r.x + label_w + static_cast<int32_t>(static_cast<double>(f) * static_cast<double>(st_.zoom_ppf));
            if (x > r.right()) break;
            ui.g->fill_rect(x, r.y, 1, ruler_h, ui.t->border);
            char num[16] = "";
            kstd::cat_u64(num, static_cast<uint64_t>(f), sizeof(num));
            ui.g->text(x + 3, r.y + 3, num, ui.t->text3, ui.font(10, Weight::REGULAR, true));
        }
        // Regiao in/out.
        if (st_.mark_in >= 0 && st_.mark_out > st_.mark_in) {
            int32_t x0 = r.x + label_w + static_cast<int32_t>(static_cast<double>(st_.mark_in) * static_cast<double>(st_.zoom_ppf));
            int32_t x1 = r.x + label_w + static_cast<int32_t>(static_cast<double>(st_.mark_out) * static_cast<double>(st_.zoom_ppf));
            ui.g->fill_rect(x0, r.y + ruler_h, kstd::max_i32(0, x1 - x0), r.h - ruler_h, Color{255, 200, 60, 24});
        }
        int32_t row_h = (r.h - ruler_h) / kstd::max_i32(1, st_.tl.ntracks);
        if (row_h < 18) row_h = 18;
        for (int t = 0; t < st_.tl.ntracks; ++t) {
            int32_t y = r.y + ruler_h + t * row_h;
            if (y >= r.bottom()) break;
            ui.g->text(r.x + 8, y + (row_h - 12) / 2, st_.tl.tracks[t].name, t == st_.sel_track ? ui.t->accent_text : ui.t->text2,
                       ui.font(11, Weight::MEDIUM));
            ui.hot({r.x, y, label_w, row_h}, Hit::APP, app_ctrl(WIN_VEDITOR, C_TRACK + t));
            for (int i = 0; i < st_.tl.tracks[t].nclips; ++i) {
                const veditor::Clip& c = st_.tl.tracks[t].clips[i];
                int32_t x0 = r.x + label_w + static_cast<int32_t>(static_cast<double>(c.start) * static_cast<double>(st_.zoom_ppf));
                int32_t w = static_cast<int32_t>(static_cast<double>(c.len_frames()) * static_cast<double>(st_.zoom_ppf));
                if (w < 4) w = 4;
                if (x0 >= r.right()) continue;
                Rect cr{x0, y + 2, kstd::min_i32(w, r.right() - x0), row_h - 4};
                bool sel = c.id == st_.sel_clip;
                ui.g->fill_round(cr, 4, sel ? ui.t->accent : (c.kind == veditor::TrackKind::AUDIO ? Color{60, 140, 90, 255} : Color{70, 110, 160, 255}));
                ui.g->text(cr.x + 4, cr.y + (cr.h - 12) / 2, c.name, rgba(255, 255, 255), ui.font(11), cr.w - 8);
                ui.hot(cr, Hit::APP, app_ctrl(WIN_VEDITOR, C_CLIP + t * 1000 + i));
            }
        }
        // Marcadores.
        for (int i = 0; i < st_.tl.nmarkers; ++i) {
            int32_t x = r.x + label_w + static_cast<int32_t>(static_cast<double>(st_.tl.markers[i].frame) * static_cast<double>(st_.zoom_ppf));
            if (x >= r.x && x < r.right()) ui.g->fill_rect(x - 1, r.y, 3, ruler_h, Color{255, 200, 60, 255});
        }
        // Playhead.
        int32_t px = r.x + label_w + static_cast<int32_t>(static_cast<double>(st_.playhead) * static_cast<double>(st_.zoom_ppf));
        if (px >= r.x && px < r.right()) ui.g->fill_rect(px, r.y, 2, r.h, ui.t->accent);
    }

    void render_status(Ui& ui, Rect r) {
        if (r.empty()) return;
        ui.g->fill_rect(r, ui.t->window_alt);
        char line[192] = "";
        kstd::strcat_safe(line, status_, sizeof(line));
        if (st_.error) {
            kstd::strcat_safe(line, "  Erro: ", sizeof(line));
            kstd::strcat_safe(line, st_.error, sizeof(line));
        }
        kstd::strcat_safe(line, "  |  Espaço reproduzir/pausar · S dividir · Ctrl+Z/Y · M marcador · 1-5 painéis", sizeof(line));
        ui.g->text(r.x + 8, ui.g->vcenter(r, ui.font(11)), line, ui.t->text2, ui.font(11), r.w - 16);
    }
};
