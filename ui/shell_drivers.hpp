#pragma once
// GiraOS Elite v2.1 — Extensoes dos comandos do Shell para os drivers
// de conectividade (TV a cabo, radio FM/AM, Wi-Fi, Bluetooth, bateria).
//
// [INTEGRACAO-M1 2026-12-06] Adaptado do modulo drivers
// (work/modules/drivers/ui/shell_drivers.hpp) para as APIs da v2.1
// integrada (ver DECISOES.md): tvcable::Manager::scan() tem 4 argumentos
// (limiar de sinal) e nao armazena EPG; radiofm::Manager::scan() devolve
// Station (deteccao de picos) e Presets usa save(int, Station) /
// recall(int); battery::Reading usa has_battery/State e Manager::saver();
// btdet::Controller usa has_addr. Este arquivo NAO edita ui/shell.hpp:
// ele expoe as funcoes que o Shell deve chamar nos despachos que JA
// existem: "bateria" -> cmd_power, "radio" -> cmd_radio, "tv" -> cmd_tv,
// "wifi"/"bt" -> cmd_wireless, "conectividade" -> OPEN_CONNECT.
// A saida vai por LineSink (uma linha por chamada), para que o Shell real
// use con_->line() e os testes usem um buffer em memoria. Nenhuma
// funcao aqui toca em rede, disco ou hardware: tudo passa pelos gerentes
// injetados. Comandos que exigem hardware real sem backend respondem
// com a mensagem honesta ("sem driver de radio", "sem sintonizador"),
// nunca com sucesso inventado.
//
// Freestanding: "../include/types.hpp" e os headers deste modulo.

#include "../include/types.hpp"
#include "../arch/tv_cable.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/battery.hpp"
#include "../net/wifi_detect.hpp"
#include "../net/bt_detect.hpp"
#include "../net/wifi_assoc.hpp"
#include "../net/bt_hci_transport.hpp"
#include "../net/bt_profiles.hpp"  // [v2.2-DRIVERS] SSP/A2DP/HFP

namespace shelldrv {

// Uma linha de saida do Shell. `tone`: 0 normal, 1 ok, 2 aviso, 3 erro.
struct LineSink {
    void* ctx = nullptr;
    void (*line)(void* ctx, const char* text, int tone) = nullptr;
    void out(const char* text, int tone = 0) const {
        if (line) line(ctx, text, tone);
    }
};

inline bool arg_is(const char* a, const char* b) { return a && b && kstd::streq(a, b); }

// Formata "N unidades" sem printf: usa kstd::u64_to_str.
inline void fmt_u64(char* dst, size_t cap, const char* pre, uint64_t v, const char* suf) {
    kstd::strcpy_safe(dst, pre, cap);
    kstd::cat_u64(dst, v, cap);
    kstd::strcat_safe(dst, suf, cap);
}

// ---- tv cabo ----------------------------------------------------------
// Uso:
//   tv cabo <freq MHz> | tv cabo scan | tv cabo gravar <arquivo> |
//   tv cabo parar | tv epg | tv status
// Forma de chamada (a mesma do cmd_tv original): argv[0]="tv",
// argv[1]="cabo", argv[2]=subcomando, argv[3]=argumento. O subcomando
// "cabo" e novo; "tv <url>", "tv parar", "tv isdbt" e "tv status"
// (IPTV) continuam no cmd_tv original. "tv cabo epg" nao lista eventos:
// o Manager da v2.1 nao armazena EPG (parse sob demanda no app).
inline void cmd_tv_cable(tvcable::Manager& tv, int argc, char** argv, const LineSink& out) {
    if (argc < 2 || !arg_is(argv[1], "cabo")) { out.out("uso: tv cabo <freq MHz> | scan | gravar <arquivo> | parar | epg", 2); return; }
    if (argc < 3) { out.out("uso: tv cabo <freq MHz> | scan | gravar <arquivo> | parar | epg", 2); return; }
    const char* sub = argv[2];
    if (arg_is(sub, "scan")) {
        // [INTEGRACAO v2.2] Sem sintonizador, a varredura devolvia "0
        // canais" — indistinguivel de "sem sinal". Dizer que nao ha tuner.
        if (!tv.present()) { out.out("tv cabo: nenhum sintonizador detectado", 3); return; }
        int n = tv.scan(tvcable::CABLE_MIN_KHZ, tvcable::CABLE_MAX_KHZ, 8000, 50);
        char buf[96] = "";
        fmt_u64(buf, sizeof(buf), "Varredura do cabo: ", static_cast<uint64_t>(n), " canal(is) encontrado(s).");
        out.out(buf, n ? 1 : 2);
        for (int i = 0; i < tv.channels_count(); ++i) {
            const tvcable::Channel* c = tv.channel(i);
            if (!c) continue;
            char line[128] = "";
            fmt_u64(line, sizeof(line), "  canal ", static_cast<uint64_t>(c->number), " — ");
            kstd::cat_u64(line, c->freq_khz / 1000, sizeof(line));
            kstd::strcat_safe(line, " MHz", sizeof(line));
            out.out(line);
        }
        return;
    }
    if (arg_is(sub, "epg")) {
        out.out("EPG: grade nao armazenada no Manager (parse sob demanda no app Conectividade).", 2);
        return;
    }
    if (arg_is(sub, "parar")) {
        tv.recorder().stop(0);
        out.out("Gravacao parada.", 1);
        return;
    }
    if (arg_is(sub, "gravar")) {
        if (argc < 4) { out.out("uso: tv cabo gravar <arquivo.ts>", 2); return; }
        out.out("Gravacao: use o app Conectividade (aba TV) — a gravacao pelo terminal exige o escritor de disco ligado.", 2);
        return;
    }
    // tv cabo <freq MHz>
    int64_t mhz = 0;
    if (!kstd::parse_i64(sub, mhz) || mhz < 47 || mhz > 1002) {
        out.out("uso: tv cabo <freq MHz 47..1002>", 2);
        return;
    }
    if (!tv.present()) { out.out("tv cabo: nenhum sintonizador detectado", 3); return; }
    if (tv.tune_freq(static_cast<uint32_t>(mhz) * 1000)) {
        char buf[96] = "Sintonizado em ";
        kstd::cat_u64(buf, static_cast<uint64_t>(mhz), sizeof(buf));
        kstd::strcat_safe(buf, " MHz (cabo).", sizeof(buf));
        out.out(buf, 1);
    } else {
        out.out("tv cabo: sem sinal nesta frequencia", 3);
    }
}

// ---- radio fm/am ------------------------------------------------------
// Uso:
//   radio fm <MHz> | radio am <kHz> | radio fm scan | radio fm seek |
//   radio fm preset <N> | radio fm salvar <N> | radio rds
// Forma de chamada (a mesma do cmd_radio original): argv[0]="radio",
// argv[1]="fm"|"am"|"rds", argv[2]=valor|subcomando. O "radio <url>" de
// internet continua no cmd_radio original. Frequencia FM em MHz inteiro
// ("89" = 89 MHz); decimal ("88.9") mostra uso. Seek: proxima estacao
// acima da atual na varredura de picos (sem backend de RSSI em dBm).
inline void cmd_radio_fm(radiofm::Manager& fm, int argc, char** argv, const LineSink& out) {
    if (argc < 2) { out.out("uso: radio fm <MHz> | radio am <kHz> | radio fm scan | radio rds", 2); return; }
    if (arg_is(argv[1], "rds")) {
        const radiofm::RdsState& r = fm.rds;
        if (!radiofm::rds_ps_complete(r) && !r.text[0]) { out.out("Sem RDS nesta estacao.", 2); return; }
        if (radiofm::rds_ps_complete(r)) { char buf[96] = "RDS PS: "; kstd::strcat_safe(buf, r.ps, sizeof(buf)); out.out(buf, 1); }
        if (r.text[0]) { char buf[160] = "RDS texto: "; kstd::strcat_safe(buf, r.text, sizeof(buf)); out.out(buf); }
        return;
    }
    if (!arg_is(argv[1], "fm") && !arg_is(argv[1], "am")) {
        out.out("uso: radio fm <MHz> | radio am <kHz> | radio fm scan | radio rds", 2);
        return;
    }
    radiofm::Band b = arg_is(argv[1], "fm") ? radiofm::Band::FM : radiofm::Band::AM;
    if (argc < 3) {
        out.out(b == radiofm::Band::FM ? "uso: radio fm <MHz 76..108>" : "uso: radio am <kHz 530..1700>", 2);
        return;
    }
    const char* sub = argv[2];
    if (arg_is(sub, "scan")) {
        // [INTEGRACAO v2.2] Sem sintonizador, a varredura devolvia "0
        // estacoes" — indistinguivel de "sem sinal". Dizer que nao ha tuner.
        if (!fm.present()) { out.out("radio: nenhum sintonizador FM/AM detectado", 3); return; }
        radiofm::Station found[64];
        int n = fm.scan(b, 50, found, 64);
        char buf[96] = "";
        fmt_u64(buf, sizeof(buf), "Varredura FM: ", static_cast<uint64_t>(n), " estacao(oes).");
        out.out(buf, n ? 1 : 2);
        for (int i = 0; i < n; ++i) {
            char line[64] = "  ";
            kstd::cat_u64(line, found[i].freq_khz / 1000, sizeof(line));
            kstd::strcat_safe(line, ",", sizeof(line));
            kstd::cat_u64(line, (found[i].freq_khz % 1000) / 100, sizeof(line));
            kstd::strcat_safe(line, " MHz", sizeof(line));
            out.out(line);
        }
        return;
    }
    if (arg_is(sub, "seek")) {
        radiofm::Station found[64];
        int n = fm.scan(b, 50, found, 64);
        const radiofm::Station* next = nullptr;
        for (int i = 0; i < n; ++i)
            if (found[i].freq_khz > fm.freq_khz) { next = &found[i]; break; }
        if (!next && n > 0) next = &found[0];
        if (next && fm.tune(next->band, next->freq_khz)) {
            char buf[96] = "Estacao encontrada: ";
            kstd::cat_u64(buf, next->freq_khz / 1000, sizeof(buf));
            kstd::strcat_safe(buf, " MHz", sizeof(buf));
            out.out(buf, 1);
        } else {
            out.out("Nenhuma estacao encontrada.", 2);
        }
        return;
    }
    if (arg_is(sub, "preset") || arg_is(sub, "salvar")) {
        if (argc < 4) { out.out("uso: radio fm preset <N 0..11> | radio fm salvar <N 0..11>", 2); return; }
        int64_t idx = 0;
        if (!kstd::parse_i64(argv[3], idx) || idx < 0 || idx > 11) {
            out.out("uso: radio fm preset <N 0..11> | radio fm salvar <N 0..11>", 2);
            return;
        }
        if (arg_is(sub, "salvar")) {
            if (!fm.tuned()) { out.out("Sintonize uma estacao antes de salvar.", 2); return; }
            if (fm.presets.save(static_cast<int>(idx), fm.current())) out.out("Preset salvo.", 1);
            else out.out("Nao foi possivel salvar o preset.", 3);
        } else {
            const radiofm::Station* s = fm.presets.recall(static_cast<int>(idx));
            if (s && fm.tune(s->band, s->freq_khz)) out.out("Preset sintonizado.", 1);
            else out.out("Preset vazio.", 2);
        }
        return;
    }
    int64_t v = 0;
    if (!kstd::parse_i64(sub, v) || v <= 0) {
        out.out(b == radiofm::Band::FM ? "uso: radio fm <MHz 76..108>" : "uso: radio am <kHz 530..1700>", 2);
        return;
    }
    uint32_t khz = (b == radiofm::Band::FM) ? static_cast<uint32_t>(v) * 1000 : static_cast<uint32_t>(v);
    if (!fm.present()) { out.out("radio: nenhum sintonizador FM/AM detectado", 3); return; }
    if (fm.tune(b, khz)) {
        char buf[96] = "Sintonizado: ";
        kstd::cat_u64(buf, static_cast<uint64_t>(v), sizeof(buf));
        kstd::strcat_safe(buf, b == radiofm::Band::FM ? " MHz FM" : " kHz AM", sizeof(buf));
        out.out(buf, 1);
    } else {
        out.out("radio: frequencia fora da faixa", 3);
    }
}

// ---- wifi / bt --------------------------------------------------------
// Uso:
//   wifi status | wifi scan | wifi conectar <SSID> | wifi pmk <ssid> <senha>
//   bt status | bt scan | bt parear <endereco> | bt confirmar | bt recusar
//   [v2.2-DRIVERS] `bt parear` inicia o SSP (btprof::SspManager) e
//   `bt confirmar`/`bt recusar` respondem a comparacao numerica.
// Os subcomandos de firmware/PMK ja existem no cmd_wireless original;
// aqui entram status/scan/conectar, que dependem dos detectores.
inline void cmd_wifi_status(const wifidet::Device& d, wifiassoc::Associator& a, const LineSink& out) {
    char buf[192] = "Wi-Fi: ";
    kstd::strcat_safe(buf, d.present ? d.name : "sem dispositivo", sizeof(buf));
    kstd::strcat_safe(buf, " — ", sizeof(buf));
    kstd::strcat_safe(buf, wifidet::state_name(d.state), sizeof(buf));
    out.out(buf, d.state == wifidet::State::READY ? 1 : 2);
    if (d.needs_firmware) {
        char f[192] = "Firmware: ";
        kstd::strcat_safe(f, d.firmware, sizeof(f));
        kstd::strcat_safe(f, " — ", sizeof(f));
        kstd::strcat_safe(f, fwverify::reason_name(d.fw_reason), sizeof(f));
        out.out(f, d.fw_reason == fwverify::Reason::OK ? 1 : 2);
    }
    if (a.connected()) out.out("Associado (WPA2).", 1);
    else if (a.state() == wifiassoc::AssocState::FAILED) {
        char e[160] = "Associacao falhou: ";
        kstd::strcat_safe(e, a.last_error(), sizeof(e));
        out.out(e, 3);
    }
}

inline void cmd_bt_status(const btdet::Controller& c, const bthci::Transport& t, const LineSink& out,
                          const btprof::SspManager* ssp = nullptr) {
    char buf[192] = "Bluetooth: ";
    kstd::strcat_safe(buf, c.present ? c.name : "sem controlador", sizeof(buf));
    kstd::strcat_safe(buf, " — ", sizeof(buf));
    kstd::strcat_safe(buf, btdet::state_name(c.state), sizeof(buf));
    out.out(buf, c.state == btdet::State::READY ? 1 : 2);
    if (c.has_addr) {
        char a[96] = "Endereco: ";
        bt::format_bdaddr(c.bd_addr, a + kstd::strlen(a));
        out.out(a);
    }
    if (t.ready()) {
        char p[96] = "";
        fmt_u64(p, sizeof(p), "Dispositivos proximos: ", static_cast<uint64_t>(t.hci().peer_count()), ".");
        out.out(p);
    }
    // [v2.2-DRIVERS] SSP disponivel: o estado vem do gerente ligado.
    if (!ssp) {
        out.out("Pareamento SSP: disponivel (gerente nao ligado).", 2);
        return;
    }
    char s[160] = "Pareamento SSP: ";
    kstd::strcat_safe(s, btprof::ssp_state_name(ssp->state()), sizeof(s));
    if (ssp->state() == btprof::SspState::WAIT_USER_CONFIRM) {
        kstd::strcat_safe(s, " — numero: ", sizeof(s));
        char num[8] = "";
        kstd::u64_to_str(ssp->numeric_value(), num);
        // Numero de 6 digitos com zeros a esquerda.
        for (int i = static_cast<int>(kstd::strlen(num)); i < 6; ++i) kstd::strcat_safe(s, "0", sizeof(s));
        kstd::strcat_safe(s, num, sizeof(s));
        kstd::strcat_safe(s, " (confirme com `bt confirmar`)", sizeof(s));
        out.out(s, 2);
        return;
    }
    if (ssp->state() == btprof::SspState::PAIRED) {
        kstd::strcat_safe(s, " — ", sizeof(s));
        char n[8] = "";
        kstd::u64_to_str(static_cast<uint64_t>(ssp->key_count()), n);
        kstd::strcat_safe(s, n, sizeof(s));
        kstd::strcat_safe(s, ssp->key_count() == 1 ? " chave guardada." : " chaves guardadas.", sizeof(s));
        out.out(s, 1);
        return;
    }
    if (ssp->state() == btprof::SspState::FAILED) {
        kstd::strcat_safe(s, ": ", sizeof(s));
        kstd::strcat_safe(s, ssp->last_error(), sizeof(s));
        out.out(s, 3);
        return;
    }
    out.out(s, 0);
}

// [v2.2-DRIVERS] Responde a comparacao numerica do SSP (`bt confirmar`
// / `bt recusar`). So vale quando o gerente esta em WAIT_USER_CONFIRM.
inline void cmd_bt_confirm(btprof::SspManager& ssp, bool accept, const LineSink& out) {
    if (ssp.confirm_pairing(accept)) {
        out.out(accept ? "Pareamento confirmado." : "Pareamento recusado.", accept ? 1 : 2);
    } else {
        char e[160] = "Pareamento: ";
        kstd::strcat_safe(e, ssp.last_error(), sizeof(e));
        out.out(e, 3);
    }
}

// ---- bateria ----------------------------------------------------------
// Uso: bateria | bateria estimativa | bateria economia on|off
// O "bateria perfil ..." original continua no cmd_power.
inline void cmd_battery(const battery::Manager& m, int argc, char** argv, const LineSink& out) {
    const battery::Reading& r = m.reading();
    if (argc >= 2 && arg_is(argv[1], "estimativa")) {
        if (!r.has_battery || r.minutes_left < 0) { out.out("Autonomia: sem dados suficientes.", 2); return; }
        char buf[128] = "Autonomia estimada: ";
        kstd::cat_u64(buf, static_cast<uint64_t>(r.minutes_left), sizeof(buf));
        kstd::strcat_safe(buf, " min (metodo ", sizeof(buf));
        kstd::strcat_safe(buf, r.estimate_method == 1 ? "potencia" : "tendencia", sizeof(buf));
        kstd::strcat_safe(buf, ").", sizeof(buf));
        out.out(buf, 1);
        return;
    }
    if (argc >= 2 && arg_is(argv[1], "economia")) {
        if (argc < 3) { out.out("uso: bateria economia on|off", 2); return; }
        out.out("Economia: use o app Conectividade (aba Bateria) ou `bateria perfil economia`.", 2);
        return;
    }
    if (!r.has_battery) { out.out("Bateria: nao detectada (alimentacao AC).", 2); return; }
    char buf[192] = "Bateria: ";
    if (r.pct >= 0) { kstd::cat_u64(buf, static_cast<uint64_t>(r.pct), sizeof(buf)); kstd::strcat_safe(buf, "%", sizeof(buf)); }
    else kstd::strcat_safe(buf, "carga desconhecida", sizeof(buf));
    kstd::strcat_safe(buf, r.state == battery::State::CHARGING ? " (carregando)" : " (descarregando)", sizeof(buf));
    kstd::strcat_safe(buf, " — ", sizeof(buf));
    kstd::strcat_safe(buf, battery::source_name(r.source), sizeof(buf));
    out.out(buf, r.alert_level >= 2 ? 3 : (r.alert_level ? 2 : 1));
    if (m.saver()) out.out("Economia de energia ligada.", 2);
}

} // namespace shelldrv
