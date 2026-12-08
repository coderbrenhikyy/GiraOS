#pragma once
// Cursor que se esconde sozinho apos inatividade — GiraOS Elite v2.1.
// Freestanding: so "../include/types.hpp". Logica pura (sem desenho):
// o DesktopEnvironment decide se desenha o cursor consultando hidden().
//   - some apos `idle_ms` sem atividade (padrao 3000 ms, configuravel);
//   - reaparece a qualquer movimento de mouse, toque ou tecla;
//   - NUNCA some durante arraste (botao pressionado) nem durante selecao
//     de texto, mesmo que o ponteiro fique parado;
//   - o relogio e injetado (now_ms): testavel com relogio simulado.
// Integracao (ver INTEGRACAO.md): DesktopEnvironment::tick() chama
// tick(now_ms_) a cada quadro e handle_input() chama on_activity() /
// set_dragging() / set_selecting(); frame() usa hidden() junto com a
// regra existente (mouse_seen_ / touch).
#include "../include/types.hpp"

namespace cursoridle {

struct Config {
    uint32_t idle_ms = 3000;   // 0 = nunca esconder sozinho
    bool     enabled = true;
};

enum class State : uint8_t { VISIBLE = 0, HIDDEN = 1 };

class IdleCursor {
public:
    void init(const Config& cfg, uint64_t now_ms) {
        cfg_ = cfg;
        state_ = State::VISIBLE;
        last_activity_ms_ = now_ms;
        dragging_ = false;
        selecting_ = false;
        hidden_since_ms_ = 0;
    }

    void set_config(const Config& cfg, uint64_t now_ms) {
        cfg_ = cfg;
        if (!cfg_.enabled || cfg_.idle_ms == 0) show(now_ms);
        else tick(now_ms);
    }
    const Config& config() const { return cfg_; }

    void set_idle_timeout_ms(uint32_t ms, uint64_t now_ms) {
        cfg_.idle_ms = ms;
        if (ms == 0) show(now_ms);
        else tick(now_ms);
    }

    // Qualquer atividade (mouse, toque, tecla, roda): o cursor volta.
    void on_activity(uint64_t now_ms) {
        last_activity_ms_ = now_ms;
        if (state_ == State::HIDDEN) {
            state_ = State::VISIBLE;
            hidden_since_ms_ = 0;
        }
    }

    // Arraste (botao do mouse pressionado e movendo, mover janela, etc.).
    // Enquanto arrasta, o cursor nunca some; ao soltar, o prazo recomeca.
    void set_dragging(bool dragging, uint64_t now_ms) {
        if (dragging == dragging_) return;
        dragging_ = dragging;
        if (dragging) show(now_ms);
        else last_activity_ms_ = now_ms;   // soltar o botao conta como atividade
    }
    bool dragging() const { return dragging_; }

    // Selecao de texto ativa (ex.: arrastar sobre texto no editor): o
    // cursor (barra de texto) nunca some no meio da selecao.
    void set_selecting(bool selecting, uint64_t now_ms) {
        if (selecting == selecting_) return;
        selecting_ = selecting;
        if (selecting) show(now_ms);
        else last_activity_ms_ = now_ms;
    }
    bool selecting() const { return selecting_; }

    // Chamado a cada quadro (ou a cada tick do desktop). Esconde quando o
    // tempo de inatividade expirou e nada impede (arraste/selecao).
    void tick(uint64_t now_ms) {
        if (!cfg_.enabled || cfg_.idle_ms == 0) { show(now_ms); return; }
        if (state_ == State::HIDDEN || dragging_ || selecting_) return;
        if (now_ms < last_activity_ms_) { last_activity_ms_ = now_ms; return; }  // relogio voltou: nao esconde
        if (now_ms - last_activity_ms_ >= cfg_.idle_ms) {
            state_ = State::HIDDEN;
            hidden_since_ms_ = now_ms;
        }
    }

    // Mostra imediatamente (ex.: mudanca de tela, popup, notificacao).
    void force_show(uint64_t now_ms) { show(now_ms); }

    bool hidden() const { return state_ == State::HIDDEN; }
    State state() const { return state_; }
    uint64_t idle_for_ms(uint64_t now_ms) const {
        return now_ms >= last_activity_ms_ ? now_ms - last_activity_ms_ : 0;
    }
    uint64_t hidden_since_ms() const { return hidden_since_ms_; }

private:
    void show(uint64_t now_ms) {
        state_ = State::VISIBLE;
        hidden_since_ms_ = 0;
        last_activity_ms_ = now_ms;
    }

    Config   cfg_{};
    State    state_ = State::VISIBLE;
    uint64_t last_activity_ms_ = 0;
    uint64_t hidden_since_ms_ = 0;
    bool     dragging_ = false;
    bool     selecting_ = false;
};

} // namespace cursoridle
