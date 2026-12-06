#pragma once
// GiraOS Elite v2.1 — shell compartilhada da suite de Editores.
// (modules/editores/ui/apps/app_suite.hpp)
//
// O que este header FAZ (e o que NAO faz):
//  * Estado compartilhado dos dois apps (video + foto): modo, projeto
//    aberto, zoom, antes/depois, paineis visiveis, ultimo comando e
//    historico de acoes da suite. Maquina de estados pura e testavel.
//  * NAO duplica os apps: o Editor de Video continua sendo
//    impl-video/ui/apps/app_video_editor.hpp (veditor::Timeline etc.) e
//    o Editor de Foto continua sendo impl-photo/ui/apps/app_photo_editor.hpp
//    (photoed::Editor etc.). Esta shell e a camada que os une: mesmo
//    layout (edui::compute_suite_layout), mesmos atalhos, mesma forma de
//    abrir projeto (.vedit / .fotoedit) e o mesmo antes/depois.
//  * O desenho da janela (subclasse ui::App + Compositor) e trabalho do
//    merge, como nos dois modulos irmaos — ver INTEGRACAO.md.
//  * Atalhos compartilhados: Espaco = play/pausa (video) ou antes/depois
//    (foto); B = antes/depois; Ctrl+Z / Ctrl+Shift+Z = desfazer/refazer;
//    1/2 = trocar para video/foto; +/- = zoom; 0 = ajustar a tela.
//    Zoom -1 e o sentinela "ajustar a tela": a vista resolve com
//    edui::fit_zoom() quando for desenhar (ela conhece o tamanho da
//    imagem e do visualizador; esta shell nao conhece).
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "../design_system.hpp"

namespace edsuite {

enum class Mode : uint8_t { VIDEO = 0, PHOTO = 1 };
enum class Action : uint8_t {
    NONE = 0,
    PLAY_PAUSE,
    BEFORE_AFTER,
    UNDO,
    REDO,
    SWITCH_VIDEO,
    SWITCH_PHOTO,
    ZOOM_IN,
    ZOOM_OUT,
    ZOOM_FIT,
    TOGGLE_INSPECTOR,
    TOGGLE_FILMSTRIP
};

struct SuiteState {
    Mode mode = Mode::VIDEO;
    char project[256] = {0};  // caminho .vedit ou .fotoedit ("" = vazio)
    int32_t zoom = 100;       // 25..800 (edui::clamp_zoom); -1 = ajustar
    bool before_after = false;
    bool inspector_visible = true;
    bool filmstrip_visible = true;
    int32_t undo_depth = 0;
    int32_t redo_depth = 0;
    Action last_action = Action::NONE;

    bool open_project(const char* path, Mode m) {
        if (!path || !path[0]) return false;
        // Extensao esperada por modo (.vedit para video, .fotoedit para foto).
        const char* ext = m == Mode::VIDEO ? ".vedit" : ".fotoedit";
        int32_t pl = 0;
        while (path[pl]) ++pl;
        int32_t el = 0;
        while (ext[el]) ++el;
        if (pl < el) return false;
        for (int32_t i = 0; i < el; ++i)
            if (path[pl - el + i] != ext[i]) return false;
        int32_t i = 0;
        while (path[i] && i + 1 < 256) {
            project[i] = path[i];
            ++i;
        }
        project[i] = '\0';
        mode = m;
        undo_depth = 0;
        redo_depth = 0;
        return true;
    }
    void switch_mode(Mode m) {
        mode = m;
        last_action = m == Mode::VIDEO ? Action::SWITCH_VIDEO : Action::SWITCH_PHOTO;
    }
    // Aplica uma acao de atalho. Retorna false se a acao nao se aplicar
    // (ex.: desfazer sem nada para desfazer).
    bool apply_action(Action a) {
        last_action = a;
        switch (a) {
            case Action::BEFORE_AFTER:
                before_after = !before_after;
                return true;
            case Action::UNDO:
                if (undo_depth <= 0) return false;
                --undo_depth;
                ++redo_depth;
                return true;
            case Action::REDO:
                if (redo_depth <= 0) return false;
                --redo_depth;
                ++undo_depth;
                return true;
            case Action::SWITCH_VIDEO:
                switch_mode(Mode::VIDEO);
                return true;
            case Action::SWITCH_PHOTO:
                switch_mode(Mode::PHOTO);
                return true;
            case Action::ZOOM_IN:
                zoom = edui::zoom_step(zoom < 0 ? 100 : zoom, +1);
                return true;
            case Action::ZOOM_OUT:
                zoom = edui::zoom_step(zoom < 0 ? 100 : zoom, -1);
                return true;
            case Action::ZOOM_FIT:
                zoom = -1;  // sentinela "ajustar a tela" (ver cabecalho)
                return true;
            case Action::TOGGLE_INSPECTOR:
                inspector_visible = !inspector_visible;
                return true;
            case Action::TOGGLE_FILMSTRIP:
                filmstrip_visible = !filmstrip_visible;
                return true;
            case Action::PLAY_PAUSE:
            case Action::NONE:
                return true;
        }
        return true;
    }
    void record_edit() {
        ++undo_depth;
        redo_depth = 0;
    }
};

// Atalho de teclado -> acao. Tabela compartilhada pelos dois apps.
// Retorna Action::NONE se a tecla nao for um atalho da suite.
inline Action shortcut_for(char key, bool ctrl, bool shift) {
    if (ctrl && !shift && (key == 'z' || key == 'Z')) return Action::UNDO;
    if (ctrl && shift && (key == 'z' || key == 'Z')) return Action::REDO;
    if (ctrl) return Action::NONE;
    switch (key) {
        case ' ':
            return Action::PLAY_PAUSE;
        case 'b':
        case 'B':
            return Action::BEFORE_AFTER;
        case '1':
            return Action::SWITCH_VIDEO;
        case '2':
            return Action::SWITCH_PHOTO;
        case '+':
        case '=':
            return Action::ZOOM_IN;
        case '-':
            return Action::ZOOM_OUT;
        case '0':
            return Action::ZOOM_FIT;
        case 'i':
        case 'I':
            return Action::TOGGLE_INSPECTOR;
        case 'f':
        case 'F':
            return Action::TOGGLE_FILMSTRIP;
        default:
            return Action::NONE;
    }
}

}  // namespace edsuite
