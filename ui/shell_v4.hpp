#pragma once
// GiraOS Elite v4.5.0-fase2 — Hub Unificado dos Subsistemas v4.0 no GiraShell e Desktop
// Conecta todos os drivers nativos do Dell Inspiron 5558 + UI/UX High-End sem pontas soltas.

#include "../include/versao.hpp"
#include "../arch/dell_safe_charge.hpp"
#include "../kernel/installer_stream64.hpp"
#include "../kernel/persist_journal.hpp"
#include "../arch/intel_hd5500.hpp"
#include "../arch/inspiron5558_audio_hda.hpp"
#include "../arch/inspiron5558_touchpad_gestures.hpp"
#include "../arch/inspiron5558_backlight_hotkeys.hpp"
#include "../arch/inspiron5558_sd_webcam.hpp"
#include "../net/wifi_ath9k_pcie.hpp"
#include "../net/rtl8168.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "../arch/usb_universal.hpp"
#include "../net/usb_tethering.hpp"
#include "flyouts_v4.hpp"
#include "high_end_ux.hpp"

namespace shell_v4 {

// Inicializa persistencia silenciosa RW, vincula flyouts e Central de Controle High-End.
inline void init_subsystems() {
    auto& st = persist::store();
    if (!st.is_mounted_rw()) st.mount_rw(2000u);
    auto& bar = ui_v4::system_bar();
    bar.wifi.bind(&wifi_ath9k::qca9565(), &st);
    bar.bluetooth.bind(&bt_stack::stack(), &st);
    high_end_ux::control_center().bind(
        &bar,
        &wifi_ath9k::qca9565(),
        &bt_stack::stack(),
        &inspiron_audio::hda(),
        &inspiron_panel::panel(),
        &st
    );
}

// Formata um resumo objetivo dos subsistemas v4.1 para o comando `v4` / `inspiron` no GiraShell.
inline void status_summary(char* out, size_t max_len) {
    if (!out || max_len < 64u) return;
    init_subsystems();
    const bool rw       = persist::store().is_mounted_rw();
    const bool gpu_ok   = intel_gpu::hd5500().ready();
    const bool wifi_on  = wifi_ath9k::qca9565().radio_enabled();
    const bool bt_on    = bt_stack::stack().powered();
    const bool eth_up   = rtl8168::nic().link_up();
    const bool tether   = usb_tether::driver().connected();
    const bool chg_on   = dell_power::safe_charger().active();
    const bool hda_ok   = inspiron_audio::hda().ready();
    const bool pwm_ok   = inspiron_panel::panel().ready();
    const bool sd_ok    = inspiron_peripherals::sd_reader().ready();
    const bool cam_ok   = inspiron_peripherals::webcam().ready();

    size_t k = 0;
    auto app = [&](const char* s) {
        for (size_t i = 0; s[i] && k + 1 < max_len; ++i) out[k++] = s[i];
        out[k] = 0;
    };
    app("GiraOS v" GIRAOS_VERSAO ": ");
    app(rw ? "Persist=RW " : "Persist=OFF ");
    app(chg_on ? "DellCarga=ATIVA " : "DellCarga=IDLE ");
    app(gpu_ok ? "HD5500=OK " : "HD5500=FB ");
    app(hda_ok ? "ALC3234=OK " : "ALC3234=IDLE ");
    app(pwm_ok ? "PWM=OK " : "PWM=IDLE ");
    app(wifi_on ? "WiFi=ON " : "WiFi=OFF ");
    app(bt_on ? "BT=ON " : "BT=OFF ");
    app(eth_up ? "RTL8168=UP " : "RTL8168=DOWN ");
    app(tether ? "Tether=ON " : "Tether=OFF ");
    app(sd_ok ? "SD=OK " : "SD=IDLE ");
    app(cam_ok ? "UVC=OK" : "UVC=IDLE");
}

} // namespace shell_v4
