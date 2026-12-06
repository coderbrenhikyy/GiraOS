#pragma once
// GiraOS Elite v2.1 — Editor de Video (app) (ui/apps/app_video_editor.hpp).
//
// App "Editor de Video" (comando `veditor`, alias `video`): o editor
// high-end do GiraOS, acima do Revela. O Revela (ui/apps/app_revela.hpp)
// continua existindo como editor rapido de 4 faixas; este app e o editor
// completo: timeline multitrilha (veditor::Timeline), multicam, keyframes,
// correcao de cor estilo filme (vcolor), efeitos/motion (vfx) e fila de
// render (vrender).
//
// O QUE ESTE ARQUIVO CONTEM (compilavel standalone, sem o desktop):
//  * estado do app (projeto, playhead, selecao, paineis, reproducao),
//  * geometria do layout (preview / biblioteca / inspetor / timeline),
//    como funcao pura — testavel sem janela,
//  * mapa de atalhos de teclado -> acao, como funcao pura,
//  * aplicacao das acoes de edicao sobre a timeline (com historico),
//  * projeto padrao e ajuda do Shell.
// O QUE FICA PARA A INTEGRACAO (ver INTEGRACAO.md, com os pontos exatos):
//  * herdar de ui::App e desenhar com o Compositor (o desenho real, com
//    widgets do GiraOS, nao cabe num header standalone e depende de
//    ui/app_base.hpp, ui/widgets.hpp e do desktop);
//  * registrar WIN_VEDITOR em ui/app_base.hpp e ui/desktop.hpp;
//  * registrar o comando `veditor`/`video` em ui/shell.hpp.
// A UI aqui e propositalmente sobria e profissional (paleta escura
// neutra, sem gradientes chamativos): o visual final segue o tema do
// sistema (ui/theme.hpp) na hora da integracao.
//
// Freestanding: so "../include/types.hpp" (via kernel/media/*) e kstd.
#include "../../kernel/media/editor.hpp"
#include "../../kernel/media/color.hpp"
#include "../../kernel/media/fx.hpp"
#include "../../kernel/media/render.hpp"

namespace veditor_app {

// Identificador da janela: WIN_VEDITOR = 23, do enum WinId em ui/app_base.hpp
// (WIN_COUNT = 25). Nao redefinir aqui: o enum e a fonte unica da verdade.
// (Antes: `constexpr int WIN_VEDITOR = 23;` local, removido na integracao
// v2.1 para nao duplicar o id — ver DECISOES.md.)
constexpr const char* SHELL_CMD = "veditor";
constexpr const char* SHELL_ALIAS = "video";

enum class Panel : uint8_t { TIMELINE = 0, PREVIEW, INSPECTOR, LIBRARY, COLOR, EFFECTS, EXPORT, MULTICAM };
enum class PlayState : uint8_t { STOPPED = 0, PLAYING, PAUSED };

struct Rect {
    int32_t x = 0, y = 0, w = 0, h = 0;
    bool contains(int32_t px, int32_t py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    bool empty() const { return w <= 0 || h <= 0; }
};

struct Layout {
    Rect toolbar;    // topo: transporte, tempo, zoom
    Rect library;    // esquerda: midia / multicam / marcadores
    Rect preview;    // centro-superior: quadro + escopos
    Rect inspector;  // direita: clipe / cor / efeitos / exportacao
    Rect timeline;   // inferior: faixas, regua, playhead
    Rect status;     // rodape: progresso de render, dicas de atalho
};
// Geometria do layout para uma janela de (win_w x win_h). Proporcoes
// fixas e sobrias: biblioteca 18%, inspetor 24%, timeline 34% da altura,
// resto para o preview. Janelas menores que 900x560 degradam com
// graca (paineis laterais somem abaixo de 700 px de largura — o app
// continua usavel so com preview + timeline).
inline Layout compute_layout(int32_t win_w, int32_t win_h) {
    Layout l;
    if (win_w < 320 || win_h < 240) return l;
    int32_t tb_h = 36;
    int32_t st_h = 24;
    int32_t tl_h = win_h * 34 / 100;
    if (tl_h < 140) tl_h = 140;
    if (tl_h > win_h - 200) tl_h = win_h - 200;
    l.toolbar = {0, 0, win_w, tb_h};
    l.status = {0, win_h - st_h, win_w, st_h};
    l.timeline = {0, win_h - st_h - tl_h, win_w, tl_h};
    int32_t mid_y = tb_h;
    int32_t mid_h = win_h - st_h - tl_h - tb_h;
    if (mid_h < 80) mid_h = 80;
    bool wide = win_w >= 700;
    int32_t lib_w = wide ? win_w * 18 / 100 : 0;
    int32_t insp_w = wide ? win_w * 24 / 100 : 0;
    if (lib_w < 140 && wide) lib_w = 140;
    if (insp_w < 200 && wide) insp_w = 200;
    l.library = {0, mid_y, lib_w, mid_h};
    l.inspector = {win_w - insp_w, mid_y, insp_w, mid_h};
    l.preview = {lib_w, mid_y, win_w - lib_w - insp_w, mid_h};
    return l;
}

// ------------------------------------------------------------------ atalhos
enum class Action : uint8_t {
    NONE = 0, PLAY_PAUSE, STOP, SPLIT, UNDO, REDO, DELETE, RIPPLE_DELETE,
    MARK_IN, MARK_OUT, ADD_MARKER, NEXT_MARKER, PREV_MARKER,
    ZOOM_IN, ZOOM_OUT, ZOOM_FIT,
    GO_START, GO_END, STEP_BACK, STEP_FWD,
    MULTICAM_1, MULTICAM_2, MULTICAM_3, MULTICAM_4,
    TOGGLE_MUTE_TRACK, SELECT_ALL, DUPLICATE,
    PANEL_TIMELINE, PANEL_COLOR, PANEL_EFFECTS, PANEL_EXPORT, PANEL_MULTICAM,
    EXPORT_START, EXPORT_CANCEL
};
// Teclas como codigos ASCII (letras) ou especiais: 32 = espaco.
// `ctrl`/`shift`/`alt` sao modificadores. A tabela e a documentacao de
// atalhos do app (ver INTEGRACAO.md para a lista completa ao usuario).
inline Action shortcut_action(int key, bool ctrl, bool shift, bool alt) {
    if (alt) return Action::NONE;
    if (ctrl && !shift) {
        switch (key) {
            case 'z': case 'Z': return Action::UNDO;
            case 'y': case 'Y': return Action::REDO;
            case 'a': case 'A': return Action::SELECT_ALL;
            case 'd': case 'D': return Action::DUPLICATE;
            case 'e': case 'E': return Action::EXPORT_START;
            default: return Action::NONE;
        }
    }
    if (ctrl && shift) {
        if (key == 'z' || key == 'Z') return Action::REDO;
        return Action::NONE;
    }
    if (shift) {
        switch (key) {
            case '1': return Action::MULTICAM_1;
            case '2': return Action::MULTICAM_2;
            case '3': return Action::MULTICAM_3;
            case '4': return Action::MULTICAM_4;
            default: return Action::NONE;
        }
    }
    switch (key) {
        case 32: return Action::PLAY_PAUSE;
        case 's': case 'S': return Action::SPLIT;
        case 'x': case 'X': return Action::RIPPLE_DELETE;
        case 127: return Action::DELETE;  // Delete
        case 8: return Action::DELETE;    // Backspace
        case 'i': case 'I': return Action::MARK_IN;
        case 'o': case 'O': return Action::MARK_OUT;
        case 'm': case 'M': return Action::ADD_MARKER;
        case 'n': case 'N': return Action::NEXT_MARKER;
        case 'p': case 'P': return Action::PREV_MARKER;
        case '+': case '=': return Action::ZOOM_IN;
        case '-': case '_': return Action::ZOOM_OUT;
        case '0': return Action::ZOOM_FIT;
        case '1': return Action::PANEL_TIMELINE;
        case '2': return Action::PANEL_COLOR;
        case '3': return Action::PANEL_EFFECTS;
        case '4': return Action::PANEL_EXPORT;
        case '5': return Action::PANEL_MULTICAM;
        default: return Action::NONE;
    }
}
inline const char* action_name(Action a) {
    switch (a) {
        case Action::PLAY_PAUSE: return "reproduzir/pausar";
        case Action::STOP: return "parar";
        case Action::SPLIT: return "dividir no cursor (S)";
        case Action::UNDO: return "desfazer";
        case Action::REDO: return "refazer";
        case Action::DELETE: return "excluir";
        case Action::RIPPLE_DELETE: return "excluir e fechar o buraco";
        case Action::ADD_MARKER: return "adicionar marcador";
        case Action::EXPORT_START: return "exportar";
        case Action::EXPORT_CANCEL: return "cancelar exportacao";
        default: return "";
    }
}

// ------------------------------------------------------------------ estado do app
struct State {
    veditor::Timeline tl;
    veditor::History hist;
    vrender::RenderQueue queue;
    int64_t playhead = 0;
    int64_t mark_in = -1, mark_out = -1;  // regiao de exportacao (-1 = tudo)
    float zoom_ppf = 4.0f;                // pixels por quadro na timeline
    int32_t sel_track = 0, sel_clip = -1; // id do clipe selecionado
    Panel panel = Panel::TIMELINE;
    PlayState play = PlayState::STOPPED;
    bool multicam_live = false;           // troca de angulo durante a reproducao
    const char* error = nullptr;
    void reset_error() { error = nullptr; }
};

// Projeto padrao: 1920x1080, 24 qps, faixas V1/V2/A1/A2/T1 (texto) —
// espelha a organizacao do Revela e deixa o app usavel sem importar nada.
inline void default_project(State& s) {
    s = State{};
    s.tl.tb.fps_num = 24;
    s.tl.tb.fps_den = 1;
    s.tl.width = 1920;
    s.tl.height = 1080;
    kstd::strcpy_safe(s.tl.name, "Sem titulo", sizeof(s.tl.name));
    s.tl.add_track(veditor::TrackKind::VIDEO, "V1");
    s.tl.add_track(veditor::TrackKind::VIDEO, "V2");
    s.tl.add_track(veditor::TrackKind::AUDIO, "A1");
    s.tl.add_track(veditor::TrackKind::AUDIO, "A2");
    s.tl.add_track(veditor::TrackKind::TEXT, "T1");
}

// Aplica uma acao de edicao ao estado. Devolve false + `error` se a acao
// nao se aplicar (ex.: dividir sem clipe no cursor). Acoes de transporte
// e de painel nunca falham. O historico e registrado ANTES de mutar.
inline bool apply_action(State& s, Action a) {
    s.reset_error();
    switch (a) {
        case Action::PLAY_PAUSE:
            s.play = s.play == PlayState::PLAYING ? PlayState::PAUSED : PlayState::PLAYING;
            return true;
        case Action::STOP:
            s.play = PlayState::STOPPED;
            s.playhead = 0;
            return true;
        case Action::GO_START: s.playhead = 0; return true;
        case Action::GO_END: s.playhead = s.tl.duration_frames(); return true;
        case Action::STEP_BACK: if (s.playhead > 0) --s.playhead; return true;
        case Action::STEP_FWD: ++s.playhead; return true;
        case Action::ZOOM_IN: s.zoom_ppf = s.zoom_ppf * 1.25f; if (s.zoom_ppf > 64) s.zoom_ppf = 64; return true;
        case Action::ZOOM_OUT: s.zoom_ppf = s.zoom_ppf / 1.25f; if (s.zoom_ppf < 0.25f) s.zoom_ppf = 0.25f; return true;
        case Action::ZOOM_FIT: s.zoom_ppf = 4.0f; return true;
        case Action::PANEL_TIMELINE: s.panel = Panel::TIMELINE; return true;
        case Action::PANEL_COLOR: s.panel = Panel::COLOR; return true;
        case Action::PANEL_EFFECTS: s.panel = Panel::EFFECTS; return true;
        case Action::PANEL_EXPORT: s.panel = Panel::EXPORT; return true;
        case Action::PANEL_MULTICAM: s.panel = Panel::MULTICAM; return true;
        case Action::MARK_IN: s.mark_in = s.playhead; return true;
        case Action::MARK_OUT: s.mark_out = s.playhead; return true;
        case Action::ADD_MARKER:
            if (!s.tl.add_marker(s.playhead, "Marcador")) { s.error = s.tl.error; return false; }
            return true;
        case Action::NEXT_MARKER: {
            int64_t n = s.tl.next_marker(s.playhead);
            if (n >= 0) s.playhead = n;
            return true;
        }
        case Action::PREV_MARKER: {
            int64_t n = s.tl.prev_marker(s.playhead);
            if (n >= 0) s.playhead = n;
            return true;
        }
        case Action::SPLIT: {
            if (s.sel_track < 0 || s.sel_track >= s.tl.ntracks) { s.error = "nenhuma faixa selecionada"; return false; }
            // Registra o estado pre-corte para o desfazer.
            int idx = s.tl.tracks[s.sel_track].clip_at(s.playhead);
            if (idx < 0) { s.error = "nenhum clipe no cursor"; return false; }
            veditor::EditOp op;
            op.kind = veditor::EditOp::Kind::SPLIT;
            op.track = s.sel_track;
            op.clip = s.tl.tracks[s.sel_track].clips[idx];
            op.old_out = op.clip.out;
            int32_t nid = 0;
            if (!s.tl.split_clip(s.sel_track, s.playhead, nid)) { s.error = s.tl.error; return false; }
            op.second = *s.tl.tracks[s.sel_track].find_id(nid);
            op.has_second = true;
            s.hist.record(op);
            return true;
        }
        case Action::DELETE:
        case Action::RIPPLE_DELETE: {
            if (s.sel_clip < 0 || s.sel_track < 0 || s.sel_track >= s.tl.ntracks) { s.error = "nenhum clipe selecionado"; return false; }
            veditor::EditOp op;
            op.kind = veditor::EditOp::Kind::DELETE;
            op.track = s.sel_track;
            const veditor::Clip* c = s.tl.tracks[s.sel_track].find_id(s.sel_clip);
            if (!c) { s.error = "clipe selecionado nao existe"; return false; }
            op.clip = *c;
            veditor::Clip removed;
            bool ok = (a == Action::RIPPLE_DELETE) ? s.tl.ripple_delete(s.sel_track, s.sel_clip, &removed)
                                                   : s.tl.remove_clip(s.sel_track, s.sel_clip, &removed);
            if (!ok) { s.error = s.tl.error; return false; }
            s.hist.record(op);
            s.sel_clip = -1;
            return true;
        }
        case Action::UNDO:
            if (!s.tl.undo(s.hist)) { s.error = s.tl.error; return false; }
            return true;
        case Action::REDO:
            if (!s.tl.redo(s.hist)) { s.error = s.tl.error; return false; }
            return true;
        case Action::MULTICAM_1: case Action::MULTICAM_2:
        case Action::MULTICAM_3: case Action::MULTICAM_4: {
            int angle = static_cast<int>(a) - static_cast<int>(Action::MULTICAM_1);
            if (!s.tl.multicam.set_active(angle)) { s.error = "angulo de multicam inexistente"; return false; }
            s.multicam_live = true;
            return true;
        }
        case Action::EXPORT_START: {
            s.panel = Panel::EXPORT;
            return true;  // a exportacao em si e configurada no painel e enfileirada via queue_job()
        }
        case Action::EXPORT_CANCEL: {
            for (int i = 0; i < s.queue.njobs; ++i)
                if (s.queue.jobs[i].state == vrender::JobState::RUNNING) s.queue.jobs[i].request_cancel();
            return true;
        }
        case Action::TOGGLE_MUTE_TRACK:
            if (s.sel_track >= 0 && s.sel_track < s.tl.ntracks) {
                s.tl.tracks[s.sel_track].muted = !s.tl.tracks[s.sel_track].muted;
                return true;
            }
            s.error = "nenhuma faixa selecionada";
            return false;
        case Action::NONE:
        case Action::SELECT_ALL:
        case Action::DUPLICATE:
        default:
            return true;  // sem efeito (DUPLICATE/SELECT_ALL: ver INTEGRACAO.md)
    }
}

// Enfileira a exportacao da regiao marcada (ou do projeto inteiro).
// `total_frames` ja vem calculado pelo chamador a partir da timeline.
inline bool queue_job(State& s, const vrender::ExportPreset& preset, int64_t total_frames, const char* name) {
    s.reset_error();
    vrender::RenderJob job;
    job.preset = preset;
    job.total_frames = total_frames > 0 ? total_frames : s.tl.duration_frames();
    kstd::strcpy_safe(job.name, name ? name : "Exportacao", sizeof(job.name));
    if (!s.queue.add(job)) { s.error = s.queue.error; return false; }
    return true;
}

// Texto de ajuda do comando de Shell (`veditor` / `video`).
inline const char* shell_help() {
    return "veditor [arquivo.vedit|video.mp4]\n"
           "  Editor de video high-end do GiraOS.\n"
           "  Sem argumento: abre um projeto vazio (1920x1080, 24 qps).\n"
           "  Com .vedit: abre o projeto. Com .mp4/.mov: importa a midia\n"
           "  para a biblioteca (H.264, via Revela/media::Source).\n"
           "  Atalhos: Espaco reproduzir/pausar, S dividir, Ctrl+Z/Y\n"
           "  desfazer/refazer, X excluir e fechar o buraco, M marcador,\n"
           "  I/O marcar regiao, 1-5 paineis, Shift+1..4 angulo multicam.";
}

// Extensao -> o que o Shell deve fazer ao abrir o arquivo no app.
inline const char* open_file_action(const char* ext) {
    if (!ext) return nullptr;
    if (kstd::streq(ext, "vedit")) return "abrir-projeto";
    if (kstd::streq(ext, "mp4") || kstd::streq(ext, "mov") || kstd::streq(ext, "mkv")) return "importar-midia";
    if (kstd::streq(ext, "png") || kstd::streq(ext, "jpg") || kstd::streq(ext, "jpeg")) return "importar-imagem";
    if (kstd::streq(ext, "wav") || kstd::streq(ext, "mp3") || kstd::streq(ext, "flac")) return "importar-audio";
    return nullptr;
}

} // namespace veditor_app
