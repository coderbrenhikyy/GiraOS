#pragma once
// GiraOS Elite v2.1 — Modelo de dados da Central de Conectividade para
// os drivers (abas Bateria, Wi-Fi, Bluetooth, Radio, TV).
//
// [INTEGRACAO-M1 2026-12-06] Adaptado do modulo drivers
// (work/modules/drivers/ui/app_connect_drivers.hpp) para as APIs da
// v2.1 integrada (ver DECISOES.md): battery::Reading usa has_battery/
// State (nao present/charging), Manager::saver() (nao saver_active()),
// radiofm::Manager expoe campos publicos (band/freq_khz/rds) e sinal
// 0..100 (nao RSSI em dBm), tvcable::Manager nao armazena EPG (a grade
// e parseada sob demanda por parse_eit, nao guardada), btdet usa
// has_addr (nao has_bd_addr). Este arquivo NAO desenha a UI: ele produz
// as LINHAS que cada aba deve mostrar. O app real
// (ui/apps/app_connect.hpp, abas T_BATTERY/T_WIFI/T_BT/T_RADIO/T_TV)
// continua dono do desenho; aqui fica a logica "o que mostrar e em que
// ordem", testavel no host sem o compositor. Cada linha tem um rotulo,
// um valor e um tom (0 normal, 1 ok, 2 aviso, 3 erro), alem de um
// marcador `action` quando a linha e um botao (ex.: "Economia on/off").
//
// Freestanding: "../include/types.hpp" e os headers deste modulo.

#include "../include/types.hpp"
#include "../arch/tv_cable.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/battery.hpp"
#include "../arch/bt_hci.hpp"
#include "../net/wifi_detect.hpp"
#include "../net/bt_detect.hpp"
#include "../net/wifi_bt_combo.hpp"
#include "app_wifi.hpp"

namespace connectui {

struct Line {
    char label[48] = "";
    char value[128] = "";
    int tone = 0;        // 0 normal, 1 ok, 2 aviso, 3 erro
    char action[32] = ""; // "" = so texto; senao, id do botao
};

struct TabModel {
    Line lines[16]{};
    int n = 0;
    void add(const char* label, const char* value, int tone = 0, const char* action = "") {
        if (n >= 16) return;
        kstd::strcpy_safe(lines[n].label, label, sizeof(lines[n].label));
        kstd::strcpy_safe(lines[n].value, value, sizeof(lines[n].value));
        lines[n].tone = tone;
        kstd::strcpy_safe(lines[n].action, action, sizeof(lines[n].action));
        n++;
    }
    void add_u64(const char* label, uint64_t v, const char* suf, int tone = 0) {
        if (n >= 16) return;
        char val[128] = "";
        kstd::cat_u64(val, v, sizeof(val));
        kstd::strcat_safe(val, suf, sizeof(val));
        add(label, val, tone);
    }
};

// ---- Aba Bateria -------------------------------------------------------
// Mostra Reading + estimativa + alerta + economia, ao lado do Snapshot
// do power::Manager que o app ja mostra. Nunca inventa %: sem leitura,
// a linha diz "carga desconhecida".
inline TabModel battery_tab(const battery::Manager& m) {
    TabModel t{};
    const battery::Reading& r = m.reading();
    if (!r.has_battery) {
        t.add("Bateria", "nao detectada", 2);
        t.add("Fonte", "alimentacao AC", 0);
        return t;
    }
    char pct[32] = "";
    if (r.pct >= 0) { kstd::cat_u64(pct, static_cast<uint64_t>(r.pct), sizeof(pct)); kstd::strcat_safe(pct, "%", sizeof(pct)); }
    else kstd::strcpy_safe(pct, "desconhecida", sizeof(pct));
    t.add("Carga", pct, r.alert_level >= 2 ? 3 : (r.alert_level ? 2 : 1));
    t.add("Estado", r.state == battery::State::CHARGING ? "carregando" : "descarregando", 0);
    t.add("Fonte", battery::source_name(r.source), 0);
    if (r.model[0]) t.add("Modelo", r.model, 0);
    if (r.minutes_left >= 0) {
        char est[64] = "";
        kstd::cat_u64(est, static_cast<uint64_t>(r.minutes_left), sizeof(est));
        kstd::strcat_safe(est, " min (", sizeof(est));
        kstd::strcat_safe(est, r.estimate_method == 1 ? "potencia" : "tendencia", sizeof(est));
        kstd::strcat_safe(est, ")", sizeof(est));
        t.add("Autonomia", est, 0);
    } else {
        t.add("Autonomia", "sem dados suficientes", 2);
    }
    t.add("Economia", m.saver() ? "ligada" : "desligada",
          m.saver() ? 1 : 0, "C_PROFILE");
    return t;
}

// ---- Aba Wi-Fi ---------------------------------------------------------
inline TabModel wifi_tab(const wifidet::Device& d, int networks_found, int connected) {
    TabModel t{};
    t.add("Dispositivo", d.present ? d.name : "sem Wi-Fi", d.present ? 0 : 2);
    t.add("Estado", wifidet::state_name(d.state),
          d.state == wifidet::State::READY ? 1 : 2);
    if (d.needs_firmware) {
        t.add("Firmware", d.firmware, 0);
        t.add("Verificacao", fwverify::reason_name(d.fw_reason),
              d.fw_reason == fwverify::Reason::OK ? 1 : 3);
    }
    if (d.state == wifidet::State::NO_RADIO)
        t.add("Aviso", "firmware OK, sem driver de radio 802.11", 2);
    if (networks_found >= 0) t.add_u64("Redes encontradas", static_cast<uint64_t>(networks_found), "", 0);
    t.add("Conexao", connected ? "conectado (WPA2)" : "nao conectado", connected ? 1 : 0, "C_WIFI_SCAN");
    return t;
}

// ---- Aba Wi-Fi com lista de redes (frente Wi-Fi/Bluetooth, 2026-12-08)
// Reaproveita wifi_tab() para as linhas do dispositivo e acrescenta uma
// linha por rede disponivel (SSID, sinal, cadeado, conectada marcada),
// a partir do modelo real appwifi::WifiApp — nunca lista inventada.
// Sem radio ou sem redes, a linha diz o motivo honesto (ver
// WifiApp::empty_message()). O TabModel tem 16 linhas: com as ~6 do
// dispositivo, cabem ate 10 redes; o restante fica para o flyout.
inline TabModel wifi_tab_with_networks(const wifidet::Device& d, const appwifi::WifiApp& app) {
    TabModel t = wifi_tab(d, -1, app.connected() ? 1 : 0);
    if (app.empty_state() != appwifi::EmptyState::OK) {
        t.add("Redes", app.empty_message(), 2);
        return t;
    }
    for (size_t i = 0; i < app.row_count(); ++i) {
        const appwifi::NetRow& r = app.rows()[i];
        char detail[128]{};
        appwifi::row_detail(r, detail, sizeof(detail));
        t.add(r.ssid, detail, r.connected ? 1 : (r.security == wifi_qca95xx::Security::OPEN ? 2 : 0));
    }
    return t;
}

// ---- Aba Bluetooth -----------------------------------------------------
// [v2.2-DRIVERS] `pairing` e o texto do estado SSP (ex.:
// `btprof::ssp_state_name(ssp.state())`); sem ele, a aba mostra que o
// SSP existe mas o gerente nao esta ligado. `pairing_level`: 1 ok,
// 2 aviso (padrao), 3 erro.
inline TabModel bt_tab(const btdet::Controller& c, int peers,
                       const char* pairing = nullptr, int pairing_level = 2) {
    TabModel t{};
    t.add("Controlador", c.present ? c.name : "sem Bluetooth", c.present ? 0 : 2);
    t.add("Estado", btdet::state_name(c.state),
          c.state == btdet::State::READY ? 1 : 2);
    if (c.needs_firmware) {
        t.add("Firmware", c.firmware, 0);
        t.add("Verificacao", fwverify::reason_name(c.fw_reason),
              c.fw_reason == fwverify::Reason::OK ? 1 : 3);
    }
    if (c.has_addr) {
        char addr[18] = "";
        btdet::format_bdaddr(c.bd_addr, addr);
        t.add("Endereco", addr, 0);
    }
    if (c.hci_version) {
        t.add("Versao HCI", btdet::hci_version_name(c.hci_version), 0);
    }
    if (peers >= 0) t.add_u64("Dispositivos proximos", static_cast<uint64_t>(peers), "", 0);
    t.add("Pareamento", pairing ? pairing : "SSP disponivel (gerente nao ligado)",
          pairing ? pairing_level : 2);
    return t;
}

// ---- Aba Radio ---------------------------------------------------------
// Duas fontes: FM/AM (sintonizador) e Internet (RadioPlayer, que o app
// ja mostra). Aqui so a fonte local; o app mantem as duas lado a lado.
// Sinal 0..100 do Manager da v2.1 (nao RSSI em dBm); RDS via ps/text.
inline TabModel radio_tab(const radiofm::Manager& fm) {
    TabModel t{};
    if (!fm.present()) {
        t.add("Sintonizador", "nao detectado", 2);
        t.add("Fonte", "somente Internet", 0);
        return t;
    }
    t.add("Fonte", "FM/AM (sintonizador)", 1);
    char freq[32] = "";
    if (fm.tuned()) {
        kstd::cat_u64(freq, fm.freq_khz / 1000, sizeof(freq));
        kstd::strcat_safe(freq, fm.band == radiofm::Band::FM ? " MHz FM" : " kHz AM", sizeof(freq));
    } else {
        kstd::strcpy_safe(freq, "nao sintonizado", sizeof(freq));
    }
    t.add("Frequencia", freq, fm.tuned() ? 1 : 2);
    if (fm.tuned()) {
        char sig[32] = "";
        kstd::cat_u64(sig, static_cast<uint64_t>(fm.signal() < 0 ? 0 : fm.signal()), sizeof(sig));
        kstd::strcat_safe(sig, " / 100", sizeof(sig));
        t.add("Sinal", sig, fm.signal() >= 50 ? 1 : 2);
        t.add("Estereo", fm.stereo() ? "sim" : "nao", 0);
        const radiofm::RdsState& r = fm.rds;
        if (radiofm::rds_ps_complete(r)) t.add("RDS", r.ps, 0);
        if (r.text[0]) t.add("RDS texto", r.text, 0);
    }
    t.add("Acao", "varrer / buscar estacao", 0, "C_R_SCAN");
    return t;
}

// ---- Aba TV ------------------------------------------------------------
// Duas fontes: Cabo (este modulo) e IPTV (que o app ja mostra).
// O Manager da v2.1 nao armazena EPG: a grade e parseada sob demanda
// (tvcable::parse_eit) e nao aparece como contagem aqui.
inline TabModel tv_tab(const tvcable::Manager& tv) {
    TabModel t{};
    if (!tv.present()) {
        t.add("Sintonizador", "nao detectado", 2);
        t.add("Fonte", "somente IPTV", 0);
        return t;
    }
    t.add("Fonte", "TV a cabo", 1);
    t.add_u64("Canais", static_cast<uint64_t>(tv.channels_count()), "", 0);
    if (tv.tuned()) {
        char f[32] = "";
        kstd::cat_u64(f, tv.freq_khz() / 1000, sizeof(f));
        kstd::strcat_safe(f, " MHz", sizeof(f));
        t.add("Frequencia", f, 1);
    } else {
        t.add("Frequencia", "nao sintonizado", 2);
    }
    t.add("Eventos EPG", "nao armazenados (parse sob demanda)", 0);
    t.add("Gravacao", tv.rec.active ? "gravando" : "parada",
          tv.rec.active ? 1 : 0, "C_T_REC");
    return t;
}

// ---- Combo -------------------------------------------------------------
inline TabModel combo_tab(const combo::Pair& p) {
    TabModel t{};
    if (!p.present) { t.add("Combo", "nao detectado", 2); return t; }
    t.add("Hardware", p.family, 0);
    t.add("Estado", combo::pair_state_name(p), 0);
    t.add("Wi-Fi", wifidet::state_name(p.wifi.state), 0);
    t.add("Bluetooth", btdet::state_name(p.bt.state), 0);
    return t;
}

} // namespace connectui
