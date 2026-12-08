#pragma once
// GiraOS Elite v4.1 — Driver Nativo Precision Touchpad (Synaptics / ELAN PS/2 & I2C-HID)
//
// Recursos nativos do GiraOS Elite:
//   - 1 dedo: ponteiro com curva de aceleracao suave + toque para clicar
//   - 2 dedos: rolagem suave (vertical/horizontal) + clique direito + pinca de zoom
//   - 3 dedos: cima = Visao de Tarefas, esquerda/direita = alternar espacos/janelas,
//              baixo = mostrar area de trabalho
//   - Suporte a roda de rolagem e 5 botoes (esquerdo, direito, meio, voltar, avancar)
//   - Recuperacao imediata de auto-reset PS/2 (0xAA 0x00) com callback de reconfiguracao
//   - Rejeicao de palma automatica durante digitacao (ignora toques acidentais por 350 ms)

#include <stdint.h>
#include <stddef.h>

namespace inspiron_touchpad {

namespace ButtonBit {
inline constexpr uint8_t LEFT    = 0x01u;
inline constexpr uint8_t RIGHT   = 0x02u;
inline constexpr uint8_t MIDDLE  = 0x04u;
inline constexpr uint8_t BACK    = 0x08u; // Botao 4
inline constexpr uint8_t FORWARD = 0x10u; // Botao 5
inline constexpr uint8_t MASK_5  = 0x1Fu;
} // namespace ButtonBit

enum class GestureType : uint8_t {
    NONE = 0,
    MOVE_CURSOR,
    TAP_LEFT_CLICK,
    TWO_FINGER_RIGHT_CLICK,
    TWO_FINGER_SCROLL,
    PINCH_ZOOM,
    THREE_FINGER_OVERVIEW,
    THREE_FINGER_SHOW_DESKTOP,
    THREE_FINGER_SWITCH_LEFT,
    THREE_FINGER_SWITCH_RIGHT,
    WHEEL_SCROLL,
    BUTTON_EVENT
};

struct TouchFrame {
    uint8_t  fingers = 0;       // 0..3 dedos ativos
    int32_t  dx = 0;            // deslocamento X (unidades do sensor)
    int32_t  dy = 0;            // deslocamento Y
    int32_t  pinch_delta = 0;   // variacao de distancia entre 2 dedos (+ zoom in, - zoom out)
    bool     is_tap = false;
    uint32_t timestamp_ms = 0;
    int8_t   wheel_delta = 0;   // roda de rolagem (+ para cima, - para baixo)
    uint8_t  buttons = 0;       // mascara de 5 botoes (ButtonBit::MASK_5)
};

struct GestureEvent {
    GestureType type = GestureType::NONE;
    int32_t     dx = 0;
    int32_t     dy = 0;
    int32_t     zoom_delta = 0;
    int8_t      wheel_delta = 0;
    uint8_t     buttons = 0;
    bool        palm_rejected = false;
};

class PrecisionTouchpad {
public:
    using ReconfigFn = void (*)(void* ctx);

    void set_palm_reject_window_ms(uint32_t ms) { palm_window_ms_ = ms; }
    void set_natural_scroll(bool on) { natural_scroll_ = on; }
    void set_sensitivity(uint32_t pct) {
        if (pct < 25u) pct = 25u;
        if (pct > 250u) pct = 250u;
        sensitivity_pct_ = pct;
    }

    void set_reconfigure_callback(ReconfigFn fn, void* ctx = nullptr) {
        reconfig_fn_ = fn;
        reconfig_ctx_ = ctx;
    }

    // Chamado imediatamente quando o decodificador PS/2 detecta auto-reset (0xAA 0x00).
    // Zera estado transitivo de botoes/gestos e dispara reconfiguracao do controlador.
    void handle_ps2_auto_reset() {
        last_buttons_ = 0u;
        ++auto_reset_count_;
        needs_reconfigure_ = true;
        if (reconfig_fn_) {
            reconfig_fn_(reconfig_ctx_);
            needs_reconfigure_ = false;
        }
    }

    // Chamado pelo driver de teclado a cada tecla pressionada para ativar Palm Rejection
    void notify_key_pressed(uint32_t now_ms) {
        last_key_ms_ = now_ms ? now_ms : 1u;
    }

    GestureEvent process(const TouchFrame& f) {
        GestureEvent ev{};
        const uint8_t btn = static_cast<uint8_t>(f.buttons & ButtonBit::MASK_5);
        ev.buttons = btn;

        // Eventos fisicos de roda de rolagem ou mudanca de qualquer um dos 5 botoes
        if (f.fingers == 0u) {
            if (f.wheel_delta != 0) {
                ev.type = GestureType::WHEEL_SCROLL;
                const int32_t sign = natural_scroll_ ? -1 : 1;
                int32_t w = static_cast<int32_t>(f.wheel_delta) * sign;
                if (w > 127) w = 127;
                if (w < -127) w = -127;
                ev.wheel_delta = static_cast<int8_t>(w);
                ++gestures_handled_;
                return ev;
            }
            if (btn != last_buttons_) {
                last_buttons_ = btn;
                ev.type = GestureType::BUTTON_EVENT;
                ++gestures_handled_;
                return ev;
            }
            return ev;
        }

        last_buttons_ = btn;

        // Rejeicao de palma: ignora toques acidentais logo apos digitar
        if (last_key_ms_ != 0u && f.timestamp_ms >= last_key_ms_ &&
            (f.timestamp_ms - last_key_ms_) < palm_window_ms_) {
            ev.palm_rejected = true;
            ++palm_rejections_;
            return ev;
        }

        if (f.fingers == 1u) {
            if (f.is_tap) {
                ev.type = GestureType::TAP_LEFT_CLICK;
            } else {
                ev.type = GestureType::MOVE_CURSOR;
                ev.dx = (f.dx * static_cast<int32_t>(sensitivity_pct_)) / 100;
                ev.dy = (f.dy * static_cast<int32_t>(sensitivity_pct_)) / 100;
            }
        } else if (f.fingers == 2u) {
            if (f.is_tap) {
                ev.type = GestureType::TWO_FINGER_RIGHT_CLICK;
            } else if (f.pinch_delta > 12 || f.pinch_delta < -12) {
                ev.type = GestureType::PINCH_ZOOM;
                ev.zoom_delta = f.pinch_delta;
            } else {
                ev.type = GestureType::TWO_FINGER_SCROLL;
                const int32_t sign = natural_scroll_ ? -1 : 1;
                ev.dx = f.dx * sign;
                ev.dy = f.dy * sign;
            }
        } else if (f.fingers >= 3u) {
            const int32_t ax = f.dx < 0 ? -f.dx : f.dx;
            const int32_t ay = f.dy < 0 ? -f.dy : f.dy;
            if (ay >= ax && ay >= 20) {
                ev.type = (f.dy < 0) ? GestureType::THREE_FINGER_OVERVIEW : GestureType::THREE_FINGER_SHOW_DESKTOP;
            } else if (ax > ay && ax >= 20) {
                ev.type = (f.dx < 0) ? GestureType::THREE_FINGER_SWITCH_LEFT : GestureType::THREE_FINGER_SWITCH_RIGHT;
            }
        }
        if (ev.type != GestureType::NONE) ++gestures_handled_;
        return ev;
    }

    uint32_t palm_rejections() const { return palm_rejections_; }
    uint32_t gestures_handled() const { return gestures_handled_; }
    uint32_t auto_reset_count() const { return auto_reset_count_; }
    bool     needs_reconfigure() const { return needs_reconfigure_; }
    uint8_t  last_buttons() const { return last_buttons_; }
    bool     natural_scroll() const { return natural_scroll_; }

private:
    uint32_t   palm_window_ms_ = 350u;
    uint32_t   last_key_ms_ = 0u;
    uint32_t   sensitivity_pct_ = 100u;
    bool       natural_scroll_ = true; // rolagem natural padrao do GiraOS Elite
    uint8_t    last_buttons_ = 0u;
    bool       needs_reconfigure_ = false;
    uint32_t   palm_rejections_ = 0u;
    uint32_t   gestures_handled_ = 0u;
    uint32_t   auto_reset_count_ = 0u;
    ReconfigFn reconfig_fn_ = nullptr;
    void*      reconfig_ctx_ = nullptr;
};

inline PrecisionTouchpad& touchpad() {
    static PrecisionTouchpad tp;
    return tp;
}

} // namespace inspiron_touchpad
