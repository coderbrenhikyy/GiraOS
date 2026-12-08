#pragma once
// GiraOS Elite v4.0 — Camada UI/UX High-End (macOS / Windows 11 / iPadOS / One UI / Linux)
//
// 100% aderente ao Design System (escala 4/8/12/16/24/32, alvos >= 44px, blur=off para 60 FPS):
//   1) ControlCenter: Central de Controle unificada com toggles reais (Wi-Fi, Bluetooth, Modo Aviao
//      com restauracao de radios, Nao Perturbe, Luz Noturna, Perfil de Ventoinha) e sliders reais
//      de Brilho (Intel PWM Backlight) e Volume (Realtek ALC3234 HDA) com persistencia silenciosa.
//   2) GlobalSearch (Spotlight): busca instantanea case-insensitive em apps, arquivos e acoes.
//   3) SnapLayoutEngine: encaixe magnetico de janelas (metades, quadrantes, maximizado) com
//      interpolacao suave ease-out cubic a 60 FPS em inteiros.

#include <stdint.h>
#include <stddef.h>
#include "../arch/inspiron5558_audio_hda.hpp"
#include "../arch/inspiron5558_backlight_hotkeys.hpp"
#include "../arch/inspiron5558_touchpad_gestures.hpp"
#include "../arch/inspiron5558_sd_webcam.hpp"
#include "flyouts_v4.hpp"

namespace high_end_ux {

// ---------- 1. Central de Controle Unificada ----------
class ControlCenter {
public:
    void bind(ui_v4::SystemBarCoordinator* bar,
              wifi_ath9k::Ath9kPcieDriver* wifi,
              bt_stack::Ar3012BluetoothStack* bt,
              inspiron_audio::RealtekAlc3234Driver* audio,
              inspiron_panel::BroadwellBacklightAndThermal* panel,
              persist::SilentPersistStore* store) {
        bar_ = bar;
        wifi_ = wifi;
        bt_ = bt;
        audio_ = audio;
        panel_ = panel;
        store_ = store;
    }

    void toggle_open() {
        open_ = !open_;
        if (open_ && bar_) bar_->close_all(); // Exclusividade mutua com flyouts da barra
    }
    void close() { open_ = false; }
    bool is_open() const { return open_; }

    // Modo Aviao real: salva estado dos radios, desliga ambos e restaura ao desativar
    void set_airplane_mode(bool on, uint32_t now_ms) {
        if (airplane_ == on) return;
        airplane_ = on;
        if (on) {
            prev_wifi_on_ = wifi_ ? wifi_->radio_enabled() : false;
            prev_bt_on_   = bt_ ? bt_->powered() : false;
            if (wifi_) wifi_->set_radio_enabled(false);
            if (bt_)   bt_->set_powered(false);
        } else {
            if (wifi_ && prev_wifi_on_) wifi_->set_radio_enabled(true);
            if (bt_ && prev_bt_on_)     bt_->set_powered(true);
        }
        if (store_ && store_->is_mounted_rw()) {
            store_->put_string_silent("ux.airplane", on ? "1" : "0", now_ms);
        }
    }

    void set_do_not_disturb(bool on, uint32_t now_ms) {
        dnd_ = on;
        if (store_ && store_->is_mounted_rw()) store_->put_string_silent("ux.dnd", on ? "1" : "0", now_ms);
    }

    void set_night_light(bool on, uint32_t now_ms) {
        night_light_ = on;
        if (store_ && store_->is_mounted_rw()) store_->put_string_silent("ux.night_light", on ? "1" : "0", now_ms);
    }

    void set_fan_profile(inspiron_panel::FanProfile p, uint32_t now_ms) {
        fan_profile_ = p;
        if (store_ && store_->is_mounted_rw()) {
            const char* s = (p == inspiron_panel::FanProfile::QUIET) ? "quiet"
                            : (p == inspiron_panel::FanProfile::PERFORMANCE ? "perf" : "balanced");
            store_->put_string_silent("ux.fan_profile", s, now_ms);
        }
    }

    // Sliders continuos ligados ao hardware real + persistencia silenciosa
    bool set_brightness(uint8_t pct, uint32_t now_ms) {
        if (!panel_ || !panel_->set_brightness_pct(pct)) return false;
        if (store_ && store_->is_mounted_rw()) {
            const uint8_t v = panel_->brightness_pct();
            store_->put_silent("ux.brightness", &v, 1u, now_ms);
        }
        return true;
    }

    bool set_volume(uint8_t pct, uint32_t now_ms) {
        if (!audio_ || !audio_->set_volume(pct)) return false;
        if (store_ && store_->is_mounted_rw()) {
            const uint8_t v = audio_->volume();
            store_->put_silent("ux.volume", &v, 1u, now_ms);
        }
        return true;
    }

    bool airplane_mode() const { return airplane_; }
    bool do_not_disturb() const { return dnd_; }
    bool night_light() const { return night_light_; }
    inspiron_panel::FanProfile fan_profile() const { return fan_profile_; }

private:
    ui_v4::SystemBarCoordinator* bar_ = nullptr;
    wifi_ath9k::Ath9kPcieDriver* wifi_ = nullptr;
    bt_stack::Ar3012BluetoothStack* bt_ = nullptr;
    inspiron_audio::RealtekAlc3234Driver* audio_ = nullptr;
    inspiron_panel::BroadwellBacklightAndThermal* panel_ = nullptr;
    persist::SilentPersistStore* store_ = nullptr;

    bool open_ = false;
    bool airplane_ = false;
    bool prev_wifi_on_ = false;
    bool prev_bt_on_ = false;
    bool dnd_ = false;
    bool night_light_ = false;
    inspiron_panel::FanProfile fan_profile_ = inspiron_panel::FanProfile::BALANCED;
};

// ---------- 2. Busca Global Instantanea (Spotlight) ----------
enum class SearchKind : uint8_t { APP = 0, SETTING = 1, FILE = 2, ACTION = 3 };

struct SearchItem {
    bool       used = false;
    SearchKind kind = SearchKind::APP;
    char       title[48]{};
    char       target[64]{};
};

class GlobalSearch {
public:
    static constexpr size_t MAX_ITEMS = 64u;

    bool index_item(SearchKind kind, const char* title, const char* target) {
        if (!title || !title[0] || !target) return false;
        for (size_t i = 0; i < MAX_ITEMS; ++i) {
            if (!items_[i].used) {
                items_[i].used = true;
                items_[i].kind = kind;
                copy_str(items_[i].title, title, sizeof(items_[i].title));
                copy_str(items_[i].target, target, sizeof(items_[i].target));
                return true;
            }
        }
        return false;
    }

    // Busca substring case-insensitive instantanea
    size_t query(const char* needle, const SearchItem** out_results, size_t max_out) const {
        if (!needle || !needle[0] || !out_results || max_out == 0) return 0u;
        size_t found = 0u;
        for (size_t i = 0; i < MAX_ITEMS && found < max_out; ++i) {
            if (items_[i].used && contains_ci(items_[i].title, needle)) {
                out_results[found++] = &items_[i];
            }
        }
        return found;
    }

private:
    SearchItem items_[MAX_ITEMS]{};

    static char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }
    static size_t str_len(const char* s) {
        size_t n = 0;
        while (s && s[n]) ++n;
        return n;
    }
    static bool contains_ci(const char* hay, const char* needle) {
        const size_t nlen = str_len(needle);
        const size_t hlen = str_len(hay);
        if (nlen > hlen) return false;
        for (size_t i = 0; i + nlen <= hlen; ++i) {
            bool match = true;
            for (size_t j = 0; j < nlen; ++j) {
                if (lower_ascii(hay[i + j]) != lower_ascii(needle[j])) { match = false; break; }
            }
            if (match) return true;
        }
        return false;
    }
    static void copy_str(char* dst, const char* src, size_t max_len) {
        size_t i = 0;
        for (; src[i] && i + 1 < max_len; ++i) dst[i] = src[i];
        dst[i] = 0;
    }
};

// ---------- 3. Snap Layouts & Animacao Ease-Out Cubic (60 FPS) ----------
enum class SnapZone : uint8_t {
    MAXIMIZED = 0,
    LEFT_HALF,
    RIGHT_HALF,
    TOP_LEFT,
    TOP_RIGHT,
    BOTTOM_LEFT,
    BOTTOM_RIGHT
};

struct Rect {
    int32_t x = 0, y = 0, w = 0, h = 0;
};

class SnapLayoutEngine {
public:
    static constexpr int32_t GAP_PX = 8; // Token SP_8 do Design System

    static Rect compute_zone(SnapZone zone, int32_t work_x, int32_t work_y, int32_t work_w, int32_t work_h) {
        if (work_w < 64 || work_h < 64) return Rect{work_x, work_y, work_w, work_h};
        const int32_t half_w = (work_w - 3 * GAP_PX) / 2;
        const int32_t half_h = (work_h - 3 * GAP_PX) / 2;
        switch (zone) {
            case SnapZone::LEFT_HALF:    return Rect{work_x + GAP_PX, work_y + GAP_PX, half_w, work_h - 2 * GAP_PX};
            case SnapZone::RIGHT_HALF:   return Rect{work_x + 2 * GAP_PX + half_w, work_y + GAP_PX, half_w, work_h - 2 * GAP_PX};
            case SnapZone::TOP_LEFT:     return Rect{work_x + GAP_PX, work_y + GAP_PX, half_w, half_h};
            case SnapZone::TOP_RIGHT:    return Rect{work_x + 2 * GAP_PX + half_w, work_y + GAP_PX, half_w, half_h};
            case SnapZone::BOTTOM_LEFT:  return Rect{work_x + GAP_PX, work_y + 2 * GAP_PX + half_h, half_w, half_h};
            case SnapZone::BOTTOM_RIGHT: return Rect{work_x + 2 * GAP_PX + half_w, work_y + 2 * GAP_PX + half_h, half_w, half_h};
            default:                     return Rect{work_x + GAP_PX, work_y + GAP_PX, work_w - 2 * GAP_PX, work_h - 2 * GAP_PX};
        }
    }

    // Ease-out cubic em ponto fixo (t em 0..1000 -> resultado em 0..1000)
    static int32_t ease_out_cubic_1000(int32_t t) {
        if (t <= 0) return 0;
        if (t >= 1000) return 1000;
        const int64_t inv = 1000LL - static_cast<int64_t>(t);
        const int64_t inv3 = (inv * inv * inv) / 1000000LL;
        return static_cast<int32_t>(1000LL - inv3);
    }

    static Rect lerp_rect(const Rect& a, const Rect& b, int32_t t_1000) {
        const int32_t e = ease_out_cubic_1000(t_1000);
        auto mix = [&](int32_t u, int32_t v) -> int32_t {
            return static_cast<int32_t>(u + ((static_cast<int64_t>(v - u) * e) / 1000LL));
        };
        return Rect{mix(a.x, b.x), mix(a.y, b.y), mix(a.w, b.w), mix(a.h, b.h)};
    }
};

inline ControlCenter& control_center() { static ControlCenter cc; return cc; }
inline GlobalSearch& spotlight()       { static GlobalSearch gs;  return gs; }

} // namespace high_end_ux
