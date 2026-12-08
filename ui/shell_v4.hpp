#pragma once
// GiraOS Elite v4.5.0-fase2 — Hub Unificado dos Subsistemas v4.0 no GiraShell e Desktop
// Conecta todos os drivers nativos do Dell Inspiron 5558 + UI/UX High-End sem pontas soltas.

#include "../include/versao.hpp"
#include "../arch/dell_safe_charge.hpp"
#include "../kernel/installer_stream64.hpp"
#include "../kernel/persist_journal.hpp"
#include "../arch/intel_hd5500.hpp"
#include "../arch/gpu.hpp"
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
    // B2/C3: o dono unico da escrita de carga e o ecchg::Manager (ligado ao boot). O
    // SafeChargeController nunca e iniciado em producao, entao ler safe_charger().active()
    // aqui sempre dizia IDLE — texto enganoso. O resumo agora reflete o estado real do ecchg.
    const ecchg::State chg_st = ecchg::manager().state();
    const char* chg_txt = chg_st == ecchg::State::HOLD   ? "DellCarga=ATIVA "
                        : chg_st == ecchg::State::FAILED ? "DellCarga=FALHOU "
                        : (chg_st == ecchg::State::EC_TRY || chg_st == ecchg::State::BQ_TRY) ? "DellCarga=TESTE "
                                                                                             : "DellCarga=IDLE ";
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
    app(chg_txt);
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

// [GPU-HD5500] Diagnostico real do driver (comando `gpu`): dispositivo, modo,
// conector, aceleracao, cursor e contadores — lidos de hd5500() e gpu::info(),
// nunca de texto fixo. Sem driver ligado, mostra o GOP e HD5500=FB.
inline void gpu_status(char* out, size_t max_len) {
    if (!out || max_len < 64u) return;
    size_t k = 0;
    auto app = [&](const char* s) {
        for (size_t i = 0; s[i] && k + 1 < max_len; ++i) out[k++] = s[i];
        out[k] = 0;
    };
    auto num = [&](uint64_t v) {
        char b[24];
        int n = 0;
        if (v == 0) b[n++] = '0';
        else {
            char r[24];
            int m = 0;
            while (v) { r[m++] = static_cast<char>('0' + (v % 10)); v /= 10; }
            while (m) b[n++] = r[--m];
        }
        b[n] = 0;
        app(b);
    };
    auto hex4 = [&](uint16_t v) {
        static constexpr char H[] = "0123456789abcdef";
        char b[5] = {H[(v >> 12) & 15], H[(v >> 8) & 15], H[(v >> 4) & 15], H[v & 15], 0};
        app(b);
    };
    // Coordenada com sinal sem UB: -INT32_MIN em int32_t e indefinido (G-03).
    // O driver ja clampa a +/-32767 em move_hw_cursor(), mas a impressao nao
    // depende disso — a negacao e feita em 64 bits.
    auto snum = [&](int32_t v) {
        const int64_t a = v < 0 ? -static_cast<int64_t>(v) : static_cast<int64_t>(v);
        if (v < 0) app("-");
        num(static_cast<uint64_t>(a));
    };
    const auto& g = intel_gpu::hd5500();
    const gpu::GpuInfo& gi = gpu::info();
    app("GPU: ");
    if (gi.kind != gpu::Kind::NONE) { app(gpu::kind_name(gi.kind)); app(" ("); hex4(gi.vendor); app(":"); hex4(gi.device); app(")"); }
    else app("nenhuma GPU detectada");
    if (g.ready()) {
        app(" — driver HD 5500 ligado: ");
        num(g.mode().width); app("x"); num(g.mode().height); app("@"); num(g.mode().refresh_hz); app("Hz ");
        app(g.mode().connector == intel_gpu::OutputConnector::EDP_INTERNAL ? "eDP" : "HDMI");
        app(g.mode_verified() ? " (modo verificado por leitura)" : " (modo NAO verificado)");
        app(" — aceleracao: ");
        app(gpu::accel_name(gpu::accel_mode()));
        app(" — cursor HW: ");
        app(g.cursor().enabled ? "ativo" : "inativo");
        if (g.cursor().enabled) {
            app(" em (");
            snum(g.cursor().x);
            app(",");
            snum(g.cursor().y);
            app(")");
        }
        app(g.cursor_uploaded() ? " (pixels enviados)" : " (pixels NAO enviados)");
        app(" — blt_fill/copy (CPU): "); num(g.blt_ops());
        app(" ops; uploads p/ tela (CPU): "); num(g.upload_ops());
        if (inspiron_panel::panel().ready()) {
            app(" — brilho PWM: "); num(inspiron_panel::panel().brightness_pct()); app("%");
        } else app(" — brilho PWM: indisponivel");
    } else {
        app(" — driver HD 5500 desligado (HD5500=FB): 2D por GOP, cursor por software");
        app("; aceleracao: "); app(gpu::accel_name(gpu::accel_mode()));
    }
}

} // namespace shell_v4
