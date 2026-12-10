#pragma once
// GiraOS Elite v1.9 — Central de Conectividade: Bateria, Wi-Fi e rede, Bluetooth,
// Rádio (Internet) e TV (IPTV). Tudo detectado automaticamente:
//  - Bateria: power::Manager (SMBIOS/ACPI/UEFI), estimativa por I x V ou regressao.
//  - Wi-Fi / Bluetooth / sintonizadores: hw::Inventory (PCI + USB via xHCI e UEFI USB_IO,
//    classificados por wdb::classify_pci/usb e pela tabela de chips com driver/firmware).
//  - Rede: net::Stack (placa, enlace, DHCP, DNS) e teste de latencia por ICMP.
//  - Radio: media::hub().radio() (Icecast/SHOUTcast MP3 e AAC com metadados ICY), diretorio de
//    estacoes do radio-browser.info (lista M3U), URL livre e gravacao em .mp3/.aac.
//  - TV: media::hub().tv() (HLS/MPEG-TS, H.264 + AAC), lista de canais iptv-org (M3U com
//    grupos), URL livre e foto do quadro atual em .ppm.
#include "../app_base.hpp"
#include "../app_connect_drivers.hpp"  // [INTEGRACAO v2.2] modelos de aba (radio/TV)
#include "../../kernel/media/hub.hpp"
#include "../../arch/hw_detect.hpp"
#include "../../arch/power.hpp"
#include "../../net/net.hpp"
#include "../../net/http.hpp"
#include "../../net/wpa2.hpp"
#include "../../arch/bt_hci.hpp"

class ConnectApp final : public App {
public:
    enum Tab : uint8_t { T_BATTERY = 0, T_WIFI, T_BT, T_RADIO, T_TV, TABS };
    enum : int32_t {
        C_TAB = 1, C_PROFILE = 10, C_PING = 20, C_RESCAN = 21, C_OPEN_WIFI = 22, C_OPEN_BT = 23,
        C_R_PLAY = 30, C_R_STOP, C_R_REC, C_R_VOL, C_R_DIR, C_R_URL, C_R_GO,
        C_T_PLAY = 50, C_T_STOP, C_T_VOL, C_T_DIR, C_T_URL, C_T_GO, C_T_SNAP, C_T_GROUP_ALL,
        C_T_GROUP = 100,       // +grupo (ate 32)
        C_R_ITEM = 200,        // +indice visivel
        C_T_ITEM = 600
    };

    struct Preset { const char* name; const char* url; const char* info; };
    static constexpr Preset RADIO_PRESETS[] = {
        {"Radio Paradise (128k MP3)", "http://stream.radioparadise.com/mp3-128", "Eclética · EUA · ICY"},
        {"Radio Paradise Mellow",     "http://stream.radioparadise.com/mellow-192", "Suave · EUA · MP3"},
        {"Radio Paradise Rock (AAC)", "http://stream.radioparadise.com/rock-128", "Rock · EUA · AAC"},
        {"Máquina do Tempo (MPB)",    "http://servidor28.brlogic.com:8032/live", "MPB · Brasil"},
    };
    static constexpr Preset TV_PRESETS[] = {
        {"Big Buck Bunny (HLS 720p)", "https://test-streams.mux.dev/x36xhzz/x36xhzz.m3u8", "Teste público Mux · H.264 + AAC"},
        {"Fluxo de Teste HLS (BipBop)", "https://devstreaming-cdn.apple.com/videos/streaming/examples/bipbop_4x3/bipbop_4x3_variant.m3u8", "Fluxo público HLS"},
    };
    static constexpr const char* RADIO_DIR_URL = "https://de1.api.radio-browser.info/m3u/stations/search?countrycode=BR&order=clickcount&reverse=true&hidebroken=true&limit=120";
    static constexpr const char* TV_DIR_URL = "https://iptv-org.github.io/iptv/countries/br.m3u";

    // Sem destrutor: a instancia vive no desktop global (kernel sem atexit).

    void set_tab(Tab t) { tab_ = t; url_focus_ = false; scroll_ = 0; redraw(); }
    Tab  tab() const { return tab_; }
    // [INTEGRACAO v2.2] Liga os gerentes de sintonizador do Shell (dono
    // deles) a Central. Sem bind, as abas Radio/TV mostram so Internet/
    // IPTV, como antes. Com bind, o cartao "Sintonizador" do
    // connectui::TabModel aparece no fim de cada aba (radio_tab/tv_tab).
    void bind_drivers(tvcable::Manager* tv, radiofm::Manager* fm) { tv_cable_ = tv; radio_fm_ = fm; }
    // Modelo connectui da aba (vazio quando o gerente nao esta ligado).
    connectui::TabModel driver_tab_model(Tab t) const {
        if (t == T_RADIO && radio_fm_) return connectui::radio_tab(*radio_fm_);
        if (t == T_TV && tv_cable_) return connectui::tv_tab(*tv_cable_);
        return connectui::TabModel{};
    }
    const bcast::Playlist& radio_directory() const { return dir_; }
    const bcast::Playlist& tv_channels() const { return chan_; }
    // Carrega um diretorio a partir de texto ja baixado (tambem usado pelos testes).
    bool load_directory_text(bool tv, const char* text, size_t n, const char* base) {
        bcast::Playlist& pl = tv ? chan_ : dir_;
        pl.release();
        bool ok = pl.parse(text, n, base) && pl.count() > 0;
        if (tv) { ngroups_ = ok ? pl.groups(groups_, MAX_GROUPS) : 0; group_ = -1; }
        scroll_ = 0;
        return ok;
    }
    int visible_channel(int k) const {                // k-esimo canal do filtro de grupo atual
        int seen = 0;
        for (int i = 0; i < chan_.count(); ++i) {
            if (group_ >= 0 && !kstd::streq(chan_.at(i).group, groups_[group_])) continue;
            if (seen++ == k) return i;
        }
        return -1;
    }
    int channel_filter_count() const { int n = 0; while (visible_channel(n) >= 0) ++n; return n; }
    void set_group(int g) { group_ = g < ngroups_ ? g : -1; scroll_ = 0; }
    int  group_count() const { return ngroups_; }
    const char* group_name(int g) const { return g >= 0 && g < ngroups_ ? groups_[g] : ""; }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        (void)my;
        bool slider = ctrl == C_R_VOL || ctrl == C_T_VOL;
        if (ctrl == held_ && !slider) return;
        held_ = ctrl;
        net::Stack& s = net::stack();
        media::Hub& h = media::hub();
        if (ctrl >= C_TAB && ctrl < C_TAB + static_cast<int32_t>(TABS)) set_tab(static_cast<Tab>(ctrl - C_TAB));
        else if (ctrl >= C_PROFILE && ctrl < C_PROFILE + 3) power::manager().set_profile(static_cast<power::Profile>(ctrl - C_PROFILE), env_.settings);
        else if (ctrl == C_PING) start_ping(s);
        else if (ctrl == C_OPEN_WIFI || ctrl == C_OPEN_BT) { if (env_.desk) env_.desk->open_net_page(ctrl == C_OPEN_BT ? 1 : 0); }
        else if (ctrl == C_RESCAN && env_.info) hw::inventory().scan(*env_.info, env_.info->boot_mode == BootMode::FIRMWARE && env_.info->efi_system_table != 0);
        // radio
        else if (ctrl == C_R_STOP) h.radio().stop(s);
        else if (ctrl == C_R_PLAY) { if (h.radio().state() == audio::RadioState::STOPPED || h.radio().state() == audio::RadioState::FAILED) h.play_radio(s, last_radio_url_[0] ? last_radio_url_ : RADIO_PRESETS[0].url, last_radio_name_); }
        else if (ctrl == C_R_REC) toggle_record();
        else if (ctrl == C_R_VOL && vol_r_.w > 0) { int v = Ui::slider_value(vol_r_, mx, true, pct_) / 10; h.radio().set_volume(v); h.tv().set_volume(v); }
        else if (ctrl == C_R_DIR) fetch_dir(s, false);
        else if (ctrl == C_R_URL || ctrl == C_T_URL) url_focus_ = true;
        else if (ctrl == C_R_GO || ctrl == C_T_GO) go_url();
        else if (ctrl >= C_R_ITEM && ctrl < C_R_ITEM + 400) play_radio_index(ctrl - C_R_ITEM);
        // tv
        else if (ctrl == C_T_STOP) h.tv().stop(s);
        else if (ctrl == C_T_PLAY) { if (h.tv().state() == iptv::TvState::STOPPED || h.tv().state() == iptv::TvState::FAILED) h.play_tv(s, last_tv_url_[0] ? last_tv_url_ : TV_PRESETS[0].url, last_tv_name_); }
        else if (ctrl == C_T_VOL && vol_t_.w > 0) { int v = Ui::slider_value(vol_t_, mx, true, pct_) / 10; h.tv().set_volume(v); h.radio().set_volume(v); }
        else if (ctrl == C_T_DIR) fetch_dir(s, true);
        else if (ctrl == C_T_SNAP) snapshot_frame();
        else if (ctrl == C_T_GROUP_ALL) set_group(-1);
        else if (ctrl >= C_T_GROUP && ctrl < C_T_GROUP + MAX_GROUPS) set_group(ctrl - C_T_GROUP);
        else if (ctrl >= C_T_ITEM && ctrl < C_T_ITEM + 4000) play_tv_index(ctrl - C_T_ITEM);
        if (ctrl != C_R_URL && ctrl != C_T_URL && ctrl != C_R_GO && ctrl != C_T_GO) url_focus_ = false;
        redraw();
    }
    void pointer(int32_t, int32_t, uint8_t, bool, bool up) override { if (up) held_ = -1; }
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 3); redraw(); }

    bool key(const InputEvent& ev) override {
        if (!url_focus_) return false;
        if (ev.key == Key::ESC) { url_focus_ = false; return true; }
        if (ev.key == Key::ENTER) { go_url(); return true; }
        if (ev.key == Key::BACKSPACE) { size_t n = kstd::strlen(url_); while (n > 0) { --n; bool cont = (static_cast<uint8_t>(url_[n]) & 0xC0) == 0x80; url_[n] = 0; if (!cont) break; } return true; }
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && (ev.cp | 0x20) == 'v') {
            const kbuf& cb = clipboard();
            for (size_t i = 0; i < cb.size && cb.data[i] != '\n' && cb.data[i] != '\r'; ++i) { char c[2] = {cb.data[i], 0}; kstd::strcat_safe(url_, c, sizeof(url_)); }
            return true;
        }
        if (ev.key == Key::CHAR && ev.cp >= 32 && !(ev.mods & Mod::CTRL)) {
            char u[5] = {}; int n = kstd::utf8_encode(ev.cp, u); u[n] = 0;
            kstd::strcat_safe(url_, u, sizeof(url_));
            return true;
        }
        return false;
    }

    bool animating() const override {
        media::Hub& h = media::hub();
        return dir_busy_ || ping_busy_ || h.active() || tab_ == T_BATTERY;
    }
    void tick(uint64_t now_ms) override {
        now_ms_ = now_ms;
        net::Stack& s = net::stack();
        if (dir_busy_) poll_dir(s);
        if (ping_busy_) poll_ping(s);
        media::Hub& h = media::hub();
        if (tab_ == T_TV && h.tv().frame_serial() != shown_serial_) { shown_serial_ = h.tv().frame_serial(); redraw(); }
        else if ((tab_ == T_RADIO || tab_ == T_BATTERY || tab_ == T_WIFI) && now_ms / 500 != last_half_) { last_half_ = now_ms / 500; redraw(); }
    }

    void render(Ui& ui, Rect b, bool focused) override;

    // ---- acoes publicas (tambem usadas pelos testes)
    bool play_radio_index(int i) {
        int np = static_cast<int>(sizeof(RADIO_PRESETS) / sizeof(RADIO_PRESETS[0]));
        const char* u = nullptr; const char* n = nullptr;
        if (i < np) { u = RADIO_PRESETS[i].url; n = RADIO_PRESETS[i].name; }
        else if (i - np < dir_.count()) { u = dir_.at(i - np).url; n = dir_.at(i - np).name; }
        if (!u) return false;
        kstd::strcpy_safe(last_radio_url_, u, sizeof(last_radio_url_));
        kstd::strcpy_safe(last_radio_name_, n, sizeof(last_radio_name_));
        media::hub().play_radio(net::stack(), u, n);
        return true;
    }
    bool play_tv_index(int k) {
        int np = static_cast<int>(sizeof(TV_PRESETS) / sizeof(TV_PRESETS[0]));
        const char* u = nullptr; const char* n = nullptr;
        if (k < np) { u = TV_PRESETS[k].url; n = TV_PRESETS[k].name; }
        else { int i = visible_channel(k - np); if (i >= 0) { u = chan_.at(i).url; n = chan_.at(i).name; } }
        if (!u) return false;
        kstd::strcpy_safe(last_tv_url_, u, sizeof(last_tv_url_));
        kstd::strcpy_safe(last_tv_name_, n, sizeof(last_tv_name_));
        media::hub().play_tv(net::stack(), u, n);
        return true;
    }
    // Grava o quadro atual da TV em /usuarios/admin/Imagens/tv_N.ppm (P6, sem perdas).
    int snapshot_frame() {
        iptv::TvPlayer& tv = media::hub().tv();
        if (!env_.fs || !tv.has_frame()) { notify("TV", "Nenhum quadro para salvar ainda", Tone::WARN); return -1; }
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
        if (dir < 0) return -1;
        int w = tv.frame_w(), hh = tv.frame_h();
        kbuf out;
        out.append("P6\n"); out.append_u64(static_cast<uint64_t>(w)); out.push(' '); out.append_u64(static_cast<uint64_t>(hh)); out.append("\n255\n");
        if (!out.reserve(out.size + static_cast<size_t>(w) * hh * 3)) { out.release(); return -1; }
        const uint32_t* px = tv.frame();
        for (int i = 0; i < w * hh; ++i) { uint32_t c = px[i]; out.data[out.size++] = static_cast<char>((c >> 16) & 255); out.data[out.size++] = static_cast<char>((c >> 8) & 255); out.data[out.size++] = static_cast<char>(c & 255); }
        char name[32];
        int nd = -1;
        for (int k = 1; k < 1000 && nd < 0; ++k) {
            name[0] = 0; kstd::strcat_safe(name, "tv_", sizeof(name)); kstd::cat_u64(name, static_cast<uint64_t>(k), sizeof(name)); kstd::strcat_safe(name, ".ppm", sizeof(name));
            if (fs.find_child(dir, name) >= 0) continue;
            nd = fs.create_bin(dir, name, false, out.data, out.size);
            if (nd < 0) break;
        }
        out.release();
        notify("TV", nd >= 0 ? "Quadro salvo em Imagens" : "Falha ao salvar o quadro", nd >= 0 ? Tone::OK : Tone::ERR);
        return nd;
    }
    bool toggle_record() {
        audio::RadioPlayer& r = media::hub().radio();
        if (r.recording()) {
            int nd = r.finish_recording();
            notify("Rádio", nd >= 0 ? "Gravação salva em Músicas" : "Nada gravado", nd >= 0 ? Tone::OK : Tone::WARN);
            return nd >= 0;
        }
        if (!env_.fs || r.state() == audio::RadioState::STOPPED || r.state() == audio::RadioState::FAILED) return false;
        int dir = env_.fs->mkdirs(OmniFS::ROOT, "/usuarios/admin/Músicas");
        if (dir < 0) return false;
        char name[48];
        for (int k = 1; k < 1000; ++k) {
            name[0] = 0; kstd::strcat_safe(name, "radio_", sizeof(name)); kstd::cat_u64(name, static_cast<uint64_t>(k), sizeof(name)); kstd::strcat_safe(name, ".mp3", sizeof(name));
            if (env_.fs->find_child(dir, name) < 0) break;
        }
        return r.start_recording(env_.fs, dir, name);
    }

private:
    static constexpr int MAX_GROUPS = 32;
    tvcable::Manager* tv_cable_ = nullptr;  // [INTEGRACAO v2.2] dono: Shell
    radiofm::Manager* radio_fm_ = nullptr;  // [INTEGRACAO v2.2] dono: Shell
    Tab      tab_ = T_BATTERY;
    int32_t  held_ = -1, pct_ = 100, scroll_ = 0;
    bool     url_focus_ = false;
    char     url_[net::http::URL_MAX] = "";
    char     last_radio_url_[net::http::URL_MAX] = "", last_radio_name_[96] = "";
    char     last_tv_url_[net::http::URL_MAX] = "", last_tv_name_[96] = "";
    Rect     vol_r_{}, vol_t_{};
    uint64_t now_ms_ = 0, last_half_ = 0, shown_serial_ = 0;
    // diretorios
    net::http::Client dir_http_{};
    bool     dir_busy_ = false, dir_tv_ = false;
    char     dir_msg_[128] = "";
    bcast::Playlist dir_{}, chan_{};
    const char* groups_[MAX_GROUPS] = {};
    int      ngroups_ = 0, group_ = -1;
    // ping
    bool     ping_busy_ = false;
    uint16_t ping_seq_ = 0;
    int      ping_sent_ = 0, ping_ok_ = 0;
    uint32_t ping_rtt_sum_ = 0, ping_rtt_min_ = 0xFFFFFFFFu, ping_rtt_max_ = 0;
    uint64_t ping_next_ms_ = 0, ping_deadline_ms_ = 0;
    char     ping_msg_[128] = "";

    void notify(const char* t, const char* m, Tone tone) { if (env_.desk) env_.desk->notify(t, m, tone); }

    void go_url() {
        if (!url_[0]) return;
        net::Stack& s = net::stack();
        if (tab_ == T_TV) { kstd::strcpy_safe(last_tv_url_, url_, sizeof(last_tv_url_)); last_tv_name_[0] = 0; media::hub().play_tv(s, url_); }
        else { kstd::strcpy_safe(last_radio_url_, url_, sizeof(last_radio_url_)); last_radio_name_[0] = 0; media::hub().play_radio(s, url_); }
        url_focus_ = false;
    }
    void fetch_dir(net::Stack& s, bool tv) {
        if (dir_busy_) dir_http_.cancel(s);
        dir_tv_ = tv;
        dir_http_.set_streaming(false, false);
        dir_http_.start(s, tv ? TV_DIR_URL : RADIO_DIR_URL);
        dir_busy_ = true;
        kstd::strcpy_safe(dir_msg_, tv ? "Baixando a lista de canais (iptv-org)…" : "Baixando estações do Brasil (radio-browser.info)…", sizeof(dir_msg_));
    }
    void poll_dir(net::Stack& s) {
        dir_http_.poll(s);
        auto st = dir_http_.state();
        if (st == net::http::Client::State::FAILED) { dir_busy_ = false; kstd::strcpy_safe(dir_msg_, "Falhou: ", sizeof(dir_msg_)); kstd::strcat_safe(dir_msg_, dir_http_.error(), sizeof(dir_msg_)); redraw(); return; }
        if (st != net::http::Client::State::DONE) return;
        dir_busy_ = false;
        const kbuf& b = dir_http_.body();
        bool ok = dir_http_.status() == 200 && load_directory_text(dir_tv_, b.data ? b.data : "", b.size, dir_http_.url());
        dir_msg_[0] = 0;
        if (ok) { kstd::cat_u64(dir_msg_, static_cast<uint64_t>(dir_tv_ ? chan_.count() : dir_.count()), sizeof(dir_msg_)); kstd::strcat_safe(dir_msg_, dir_tv_ ? " canais carregados" : " estações carregadas", sizeof(dir_msg_)); }
        else { kstd::strcpy_safe(dir_msg_, "Lista inválida (HTTP ", sizeof(dir_msg_)); kstd::cat_u64(dir_msg_, static_cast<uint64_t>(dir_http_.status()), sizeof(dir_msg_)); kstd::strcat_safe(dir_msg_, ")", sizeof(dir_msg_)); }
        dir_http_.release();
        redraw();
    }
    void start_ping(net::Stack& s) {
        if (!s.up()) { kstd::strcpy_safe(ping_msg_, "Sem rede: nenhuma placa com enlace e endereço IP", sizeof(ping_msg_)); return; }
        ping_busy_ = true; ping_sent_ = ping_ok_ = 0; ping_rtt_sum_ = 0; ping_rtt_min_ = 0xFFFFFFFFu; ping_rtt_max_ = 0;
        ping_next_ms_ = now_ms_; ping_deadline_ms_ = now_ms_ + 5000;
        kstd::strcpy_safe(ping_msg_, "Medindo latência até o roteador…", sizeof(ping_msg_));
    }
    void poll_ping(net::Stack& s) {
        if (ping_sent_ < 4 && now_ms_ >= ping_next_ms_) {
            ++ping_seq_; s.ping_send(s.gateway(), ping_seq_); ++ping_sent_;
            ping_next_ms_ = now_ms_ + 500;
        }
        ping_ok_ = 0; ping_rtt_sum_ = 0; ping_rtt_min_ = 0xFFFFFFFFu; ping_rtt_max_ = 0;
        int waiting = 0;
        for (int k = 0; k < ping_sent_; ++k) {
            uint32_t rtt = 0;
            auto ps = s.ping_state(static_cast<uint16_t>(ping_seq_ - k), &rtt);
            if (ps == net::PingState::REPLIED) { ++ping_ok_; ping_rtt_sum_ += rtt; if (rtt < ping_rtt_min_) ping_rtt_min_ = rtt; if (rtt > ping_rtt_max_) ping_rtt_max_ = rtt; }
            else if (ps == net::PingState::WAITING) ++waiting;
        }
        if ((ping_sent_ == 4 && !waiting) || now_ms_ >= ping_deadline_ms_) {
            ping_busy_ = false;
            ping_msg_[0] = 0;
            kstd::cat_u64(ping_msg_, static_cast<uint64_t>(ping_ok_), sizeof(ping_msg_)); kstd::strcat_safe(ping_msg_, "/4 respostas", sizeof(ping_msg_));
            if (ping_ok_) {
                kstd::strcat_safe(ping_msg_, " · média ", sizeof(ping_msg_)); fmt_ms(ping_msg_, ping_rtt_sum_ / static_cast<uint32_t>(ping_ok_));
                kstd::strcat_safe(ping_msg_, " (mín ", sizeof(ping_msg_)); fmt_ms(ping_msg_, ping_rtt_min_);
                kstd::strcat_safe(ping_msg_, ", máx ", sizeof(ping_msg_)); fmt_ms(ping_msg_, ping_rtt_max_); kstd::strcat_safe(ping_msg_, ")", sizeof(ping_msg_));
            }
            redraw();
        }
    }
    void fmt_ms(char* o, uint32_t us) {
        kstd::cat_u64(o, us / 1000, sizeof(ping_msg_)); kstd::strcat_safe(o, ",", sizeof(ping_msg_));
        kstd::cat_u64(o, (us / 100) % 10, sizeof(ping_msg_)); kstd::strcat_safe(o, " ms", sizeof(ping_msg_));
    }
    static void ip_text(char* o, size_t n, uint32_t ip) {
        o[0] = 0;
        for (int i = 3; i >= 0; --i) { kstd::cat_u64(o, (ip >> (i * 8)) & 255, n); if (i) kstd::strcat_safe(o, ".", n); }
    }
    static void fmt_bytes(char* o, size_t n, uint64_t v) {
        o[0] = 0;
        if (v >= (1ULL << 20)) { kstd::cat_u64(o, v >> 20, n); kstd::strcat_safe(o, ",", n); kstd::cat_u64(o, ((v & 0xFFFFF) * 10) >> 20, n); kstd::strcat_safe(o, " MiB", n); }
        else { kstd::cat_u64(o, v >> 10, n); kstd::strcat_safe(o, " KiB", n); }
    }

    // ---------------------------------------------------------------- desenho
    void kv(Ui& ui, int32_t x, int32_t& y, int32_t w, const char* k, const char* v, Color vc) {
        Compositor& g = *ui.g;
        g.text(x, y, k, ui.t->text3, ui.font(Type::caption), w / 2);
        g.text(x + w * 42 / 100, y, v, vc, ui.font(Type::body), w * 58 / 100);
        y += ui.px(22);
    }
    // [INTEGRACAO v2.2] Desenha o cartao do connectui::TabModel (linhas
    // rotulo/valor/tom) dentro de `r`; devolve a altura usada (0 se nao
    // couber nem o titulo, ou se o modelo estiver vazio). Tom: 0 normal,
    // 1 ok, 2 aviso, 3 erro.
    int32_t draw_driver_model(Ui& ui, Rect r, const char* title, const connectui::TabModel& m) {
        if (m.n <= 0) return 0;
        int32_t need = ui.px(30) + m.n * ui.px(22) + ui.px(8);
        if (r.h < need) return 0;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        ui.card({r.x, r.y, r.w, need}, ui.px(10));
        g.text(r.x + ui.px(14), r.y + ui.px(8), title, t.text, ui.font(Type::body_bold), r.w - ui.px(28));
        int32_t y = r.y + ui.px(30);
        for (int i = 0; i < m.n; ++i) {
            Color vc = m.lines[i].tone == 1 ? t.green : (m.lines[i].tone == 2 ? t.orange : (m.lines[i].tone == 3 ? t.red : t.text));
            kv(ui, r.x + ui.px(14), y, r.w - ui.px(28), m.lines[i].label, m.lines[i].value, vc);
        }
        return need;
    }
    void render_devices(Ui& ui, int32_t x, int32_t& y, int32_t w, int32_t bottom, bool (*pred)(wdb::Kind), const char* none_msg);
    void render_battery(Ui& ui, Rect b);
    void render_wifi(Ui& ui, Rect b);
    void render_bt(Ui& ui, Rect b);
    void render_radio(Ui& ui, Rect b, bool focused);
    void render_tv(Ui& ui, Rect b, bool focused);
};

inline void ConnectApp::render(Ui& ui, Rect b, bool focused) {
    pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(b, t.window);
    vol_r_ = vol_t_ = {0, 0, 0, 0};
    static constexpr const char* TN[TABS] = {"Bateria", "Wi-Fi e rede", "Bluetooth", "Rádio", "TV"};
    static constexpr uint16_t TI[TABS] = {gfont::ICON_BATTERY, gfont::ICON_WIFI, gfont::ICON_BLUETOOTH, gfont::ICON_MUSIC, gfont::ICON_MONITOR};
    int32_t tw = (b.w - ui.px(40)) / TABS;
    for (int i = 0; i < TABS; ++i) {
        Rect r = {b.x + ui.px(20) + i * tw, b.y + ui.px(14), tw - ui.px(6), ui.px(32)};
        bool hv = ui.hot(r, Hit::APP, app_ctrl(WIN_CONNECT, C_TAB + i));
        g.fill_round(r, ui.px(8), i == tab_ ? t.accent : (hv ? t.hover : t.card));
        Color fg = i == tab_ ? t.on_accent : t.text;
        Font f = ui.font(Type::body_med);
        int32_t tx = g.text_width(TN[i], f) + ui.px(22);
        int32_t x0 = r.x + (r.w - tx) / 2;
        g.icon(x0, r.y + (r.h - ui.px(16)) / 2, ui.px(16), TI[i], fg);
        g.text(x0 + ui.px(22), r.y + (r.h - f.size) / 2 - ui.px(1), TN[i], fg, f, r.w - ui.px(28));
    }
    Rect body = {b.x + ui.px(20), b.y + ui.px(58), b.w - ui.px(40), b.h - ui.px(70)};
    switch (tab_) {
        case T_BATTERY: render_battery(ui, body); break;
        case T_WIFI:    render_wifi(ui, body); break;
        case T_BT:      render_bt(ui, body); break;
        case T_RADIO:   render_radio(ui, body, focused); break;
        default:        render_tv(ui, body, focused); break;
    }
}

inline void ConnectApp::render_battery(Ui& ui, Rect b) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    const power::Snapshot& p = power::manager().snapshot();
    Rect hero = {b.x, b.y, b.w, ui.px(118)};
    ui.card(hero, ui.px(12));
    // icone de bateria desenhado com o nivel real
    Rect cell = {hero.x + ui.px(20), hero.y + ui.px(30), ui.px(110), ui.px(56)};
    g.panel(cell, ui.px(8), t.window_alt, t.border_strong);
    g.fill_rect({cell.right(), cell.y + ui.px(18), ui.px(6), ui.px(20)}, t.border_strong);
    int pct = p.pct >= 0 ? p.pct : 0;
    Color lvl = p.alert_level >= 2 ? t.red : (p.alert_level == 1 ? t.orange : t.green);
    if (p.pct >= 0) g.fill_round({cell.x + ui.px(4), cell.y + ui.px(4), (cell.w - ui.px(8)) * pct / 100, cell.h - ui.px(8)}, ui.px(5), lvl);
    char big[32] = "";
    if (p.pct >= 0) { kstd::cat_u64(big, static_cast<uint64_t>(pct), sizeof(big)); kstd::strcat_safe(big, "%", sizeof(big)); }
    else kstd::strcpy_safe(big, p.has_battery ? "—" : "AC", sizeof(big));
    int32_t tx = cell.right() + ui.px(28);
    g.text(tx, hero.y + ui.px(18), big, t.text, ui.font(Type::title_lg));
    g.text(tx, hero.y + ui.px(62), p.status_text, t.text2, ui.font(Type::body), hero.right() - tx - ui.px(16));
    char est[96] = "";
    if (p.minutes_left >= 0) {
        kstd::cat_u64(est, static_cast<uint64_t>(p.minutes_left / 60), sizeof(est)); kstd::strcat_safe(est, " h ", sizeof(est));
        if (p.minutes_left % 60 < 10) kstd::strcat_safe(est, "0", sizeof(est));
        kstd::cat_u64(est, static_cast<uint64_t>(p.minutes_left % 60), sizeof(est));
        kstd::strcat_safe(est, p.state == power::State::CHARGING ? " min para encher" : " min restantes", sizeof(est));
        kstd::strcat_safe(est, p.estimate_method == 1 ? " (potência medida)" : " (tendência da carga)", sizeof(est));
    } else kstd::strcpy_safe(est, p.has_battery ? "Estimativa: coletando amostras…" : "Sem bateria: alimentação pela tomada", sizeof(est));
    g.text(tx, hero.y + ui.px(86), est, p.minutes_left >= 0 ? t.accent : t.text3, ui.font(Type::caption), hero.right() - tx - ui.px(16));

    int32_t y = hero.bottom() + ui.px(14);
    // perfis
    g.text(b.x, y, "Modo de energia", t.text, ui.font(Type::body_bold));
    y += ui.px(24);
    int32_t bw = (b.w - ui.px(16)) / 3;
    for (int i = 0; i < 3; ++i) {
        auto pr = static_cast<power::Profile>(i);
        ui.button({b.x + i * (bw + ui.px(8)), y, bw, ui.px(32)}, power::profile_name(pr), Hit::APP, app_ctrl(WIN_CONNECT, C_PROFILE + i),
                  p.profile == pr ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
    }
    y += ui.px(44);
    if (p.auto_saver_active) { g.text(b.x, y, "Economia automática ligada (bateria em 15% ou menos). Desliga sozinha ao conectar o carregador.", t.orange, ui.font(Type::caption), b.w); y += ui.px(22); }
    Rect det = {b.x, y, b.w, b.bottom() - y};
    if (det.h < ui.px(60)) return;
    ui.card(det, ui.px(10));
    int32_t x = det.x + ui.px(16), w = det.w - ui.px(32);
    y = det.y + ui.px(12);
    char v[96];
    kv(ui, x, y, w, "Origem dos dados", p.source_desc, t.text);
    kv(ui, x, y, w, "Fabricante / modelo", p.maker[0] || p.model[0] ? (kstd::strcpy_safe(v, p.maker, sizeof(v)), kstd::strcat_safe(v, " ", sizeof(v)), kstd::strcat_safe(v, p.model, sizeof(v)), v) : "—", t.text);
    v[0] = 0;
    if (p.design_cap_mwh) { kstd::cat_u64(v, p.design_cap_mwh, sizeof(v)); kstd::strcat_safe(v, " mWh", sizeof(v)); } else kstd::strcpy_safe(v, "—", sizeof(v));
    kv(ui, x, y, w, "Capacidade de projeto", v, t.text);
    v[0] = 0;
    if (p.design_volt_mv) { kstd::cat_u64(v, p.design_volt_mv / 1000, sizeof(v)); kstd::strcat_safe(v, ",", sizeof(v)); kstd::cat_u64(v, (p.design_volt_mv / 100) % 10, sizeof(v)); kstd::strcat_safe(v, " V", sizeof(v)); } else kstd::strcpy_safe(v, "—", sizeof(v));
    kv(ui, x, y, w, "Tensão nominal", v, t.text);
    v[0] = 0;
    if (p.current_ma) { if (p.current_ma < 0) kstd::strcat_safe(v, "−", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(p.current_ma < 0 ? -p.current_ma : p.current_ma), sizeof(v)); kstd::strcat_safe(v, " mA", sizeof(v)); } else kstd::strcpy_safe(v, "—", sizeof(v));
    kv(ui, x, y, w, "Corrente", v, t.text);
    kv(ui, x, y, w, "Química", power::chemistry_name(p.chemistry), t.text);
    v[0] = 0;
    if (p.cpu_temp_c >= 0) { kstd::cat_u64(v, static_cast<uint64_t>(p.cpu_temp_c), sizeof(v)); kstd::strcat_safe(v, " °C", sizeof(v)); } else kstd::strcpy_safe(v, "sensor indisponível", sizeof(v));
    kv(ui, x, y, w, "Temperatura da CPU", v, t.text);
    static constexpr const char* AL[] = {"normal", "baixa (≤ 20%)", "crítica (≤ 10%)", "reserva (≤ 5%)"};
    kv(ui, x, y, w, "Alerta", AL[p.alert_level & 3], p.alert_level ? t.orange : t.green);
}

inline void ConnectApp::render_devices(Ui& ui, int32_t x, int32_t& y, int32_t w, int32_t bottom, bool (*pred)(wdb::Kind), const char* none_msg) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    hw::Inventory& inv = hw::inventory();
    int shown = 0;
    for (int i = 0; i < inv.radio_count() && y + ui.px(76) < bottom; ++i) {
        const hw::RadioDev& d = inv.radio(i);
        if (!pred(d.kind)) continue;
        ++shown;
        Rect r = {x, y, w, ui.px(70)};
        ui.card(r, ui.px(8));
        g.text(r.x + ui.px(14), r.y + ui.px(8), d.name, t.text, ui.font(Type::body_med), r.w - ui.px(200));
        char sub[160];
        kstd::strcpy_safe(sub, wdb::kind_name(d.kind), sizeof(sub));
        kstd::strcat_safe(sub, d.usb ? " · USB " : " · PCIe ", sizeof(sub));
        kstd::strcat_safe(sub, d.hw_id, sizeof(sub));
        if (d.chip && d.chip->standard) { kstd::strcat_safe(sub, " · ", sizeof(sub)); kstd::strcat_safe(sub, d.chip->standard, sizeof(sub)); }
        g.text(r.x + ui.px(14), r.y + ui.px(28), sub, t.text2, ui.font(Type::caption), r.w - ui.px(28));
        char drv[200];
        if (d.chip) {
            kstd::strcpy_safe(drv, "Driver de referência: ", sizeof(drv)); kstd::strcat_safe(drv, d.chip->driver, sizeof(drv));
            if (d.chip->firmware[0]) { kstd::strcat_safe(drv, " · exige firmware ", sizeof(drv)); kstd::strcat_safe(drv, d.chip->firmware, sizeof(drv)); }
        } else kstd::strcpy_safe(drv, "Reconhecido pela classe do dispositivo (modelo fora da tabela)", sizeof(drv));
        g.text(r.x + ui.px(14), r.y + ui.px(46), drv, t.text3, ui.font(Type::caption), r.w - ui.px(28));
        g.text_right(r.right() - ui.px(14), r.y + ui.px(8), "detectado", t.green, ui.font(Type::caption));
        y += ui.px(78);
    }
    if (!shown) { g.text(x, y, none_msg, t.text3, ui.font(Type::body), w); y += ui.px(26); }
}

inline void ConnectApp::render_wifi(Ui& ui, Rect b) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    net::Stack& s = net::stack();
    int32_t y = b.y;
    // atalho para a tela dedicada de Wi-Fi (tela cheia); mesmo alvo de Ajustes > Rede
    ui.button({b.right() - ui.px(230), y, ui.px(230), ui.px(28)}, "Abrir Wi-Fi em tela cheia", Hit::APP, app_ctrl(WIN_CONNECT, C_OPEN_WIFI), Ui::Btn::SECONDARY, gfont::ICON_FULLSCREEN);
    y += ui.px(36);
    // rede ativa
    Rect nc = {b.x, y, b.w, ui.px(150)};
    ui.card(nc, ui.px(10));
    int32_t x = nc.x + ui.px(16), w = nc.w - ui.px(32), yy = nc.y + ui.px(12);
    g.text(x, yy, "Conexão ativa", t.text, ui.font(Type::body_bold));
    ui.button({nc.right() - ui.px(170), nc.y + ui.px(10), ui.px(154), ui.px(28)}, ping_busy_ ? "Medindo…" : "Testar latência", Hit::APP, app_ctrl(WIN_CONNECT, C_PING), Ui::Btn::SECONDARY, gfont::ICON_NETWORK, !ping_busy_);
    yy += ui.px(30);
    char v[96];
    kv(ui, x, yy, w, "Placa", s.nic_name(), s.has_nic() ? t.text : t.text3);
    kv(ui, x, yy, w, "Estado", s.up() ? "Conectado" : (s.link() ? "Enlace ativo, aguardando DHCP" : "Desconectado"), s.up() ? t.green : t.orange);
    if (s.up()) {
        char a[24], m[24];
        ip_text(a, sizeof(a), s.ip()); ip_text(m, sizeof(m), s.gateway());
        kstd::strcpy_safe(v, a, sizeof(v)); kstd::strcat_safe(v, " · roteador ", sizeof(v)); kstd::strcat_safe(v, m, sizeof(v));
        kv(ui, x, yy, w, "Endereço", v, t.text);
        ip_text(a, sizeof(a), s.dns());
        kstd::strcpy_safe(v, a, sizeof(v)); kstd::strcat_safe(v, " · concessão ", sizeof(v)); kstd::cat_u64(v, s.lease_remaining_s() / 60, sizeof(v)); kstd::strcat_safe(v, " min", sizeof(v));
        kv(ui, x, yy, w, "DNS", v, t.text);
    }
    if (ping_msg_[0]) g.text(x, yy, ping_msg_, ping_busy_ ? t.text2 : (ping_ok_ ? t.green : t.orange), ui.font(Type::caption), w);
    y = nc.bottom() + ui.px(16);
    g.text(b.x, y, "Adaptadores Wi-Fi detectados", t.text, ui.font(Type::body_bold));
    ui.button({b.right() - ui.px(130), y - ui.px(4), ui.px(130), ui.px(28)}, "Redetectar", Hit::APP, app_ctrl(WIN_CONNECT, C_RESCAN), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
    y += ui.px(30);
    render_devices(ui, b.x, y, b.w, b.bottom() - ui.px(48), wdb::is_wifi, "Nenhum adaptador Wi-Fi encontrado (PCIe nem USB).");
    if (hw::inventory().has_wifi())
        g.text(b.x, y + ui.px(4), "Motor WPA2-PSK (PBKDF2/4-Way/CCMP-AES) pronto. Coloque o firmware do fabricante em /disco/firmware/ (verifique com wifi fw).",
               t.text3, ui.font(Type::caption), b.w);
}

inline void ConnectApp::render_bt(Ui& ui, Rect b) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    int32_t y = b.y;
    char v[96] = "";
    kstd::cat_u64(v, static_cast<uint64_t>(hw::inventory().usb_seen()), sizeof(v)); kstd::strcat_safe(v, " dispositivos USB inspecionados (xHCI + firmware UEFI)", sizeof(v));
    g.text(b.x, y, v, t.text2, ui.font(Type::caption), b.w - ui.px(140));
    ui.button({b.right() - ui.px(130), y - ui.px(6), ui.px(130), ui.px(28)}, "Redetectar", Hit::APP, app_ctrl(WIN_CONNECT, C_RESCAN), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
    y += ui.px(30);
    ui.button({b.x, y, ui.px(230), ui.px(28)}, "Abrir Bluetooth em tela cheia", Hit::APP, app_ctrl(WIN_CONNECT, C_OPEN_BT), Ui::Btn::SECONDARY, gfont::ICON_FULLSCREEN);
    y += ui.px(36);
    render_devices(ui, b.x, y, b.w, b.bottom() - ui.px(60), wdb::is_bt, "Nenhum adaptador Bluetooth encontrado. Adaptadores USB aparecem com a classe E0/01/01 (HCI).");
    if (hw::inventory().has_bt())
        g.text(b.x, y + ui.px(4), "Adaptador HCI identificado pela classe USB E0/01/01. O pareamento depende do patch de firmware do fabricante (Intel/Realtek/MediaTek).",
               t.text3, ui.font(Type::caption), b.w);
}

inline void ConnectApp::render_radio(Ui& ui, Rect b, bool focused) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    audio::RadioPlayer& r = media::hub().radio();
    // cartao "tocando agora"
    Rect np = {b.x, b.y, b.w, ui.px(132)};
    ui.card(np, ui.px(12));
    int32_t x = np.x + ui.px(18);
    bool on = r.state() != audio::RadioState::STOPPED && r.state() != audio::RadioState::FAILED;
    g.text(x, np.y + ui.px(12), r.station()[0] ? r.station() : "Rádio pela Internet", t.text, ui.font(Type::title), np.w - ui.px(360));
    g.text(x, np.y + ui.px(44), r.title()[0] ? r.title() : (r.state() == audio::RadioState::FAILED ? r.error() : audio::radio_state_name(r.state())),
           r.state() == audio::RadioState::FAILED ? t.red : t.text2, ui.font(Type::body), np.w - ui.px(360));
    char inf[160] = "";
    if (on) {
        if (r.codec()[0]) { kstd::strcat_safe(inf, r.codec(), sizeof(inf)); kstd::strcat_safe(inf, " · ", sizeof(inf)); }
        if (r.bitrate()) { kstd::cat_u64(inf, r.bitrate(), sizeof(inf)); kstd::strcat_safe(inf, " kbit/s · ", sizeof(inf)); }
        if (r.sample_rate()) { kstd::cat_u64(inf, r.sample_rate(), sizeof(inf)); kstd::strcat_safe(inf, r.channels() > 1 ? " Hz estéreo · " : " Hz mono · ", sizeof(inf)); }
        char by[24]; fmt_bytes(by, sizeof(by), r.bytes_in()); kstd::strcat_safe(inf, by, sizeof(inf)); kstd::strcat_safe(inf, " recebidos", sizeof(inf));
        if (r.secure()) kstd::strcat_safe(inf, " · TLS", sizeof(inf));
        if (r.genre()[0]) { kstd::strcat_safe(inf, " · ", sizeof(inf)); kstd::strcat_safe(inf, r.genre(), sizeof(inf)); }
    }
    g.text(x, np.y + ui.px(70), inf, t.text3, ui.font(Type::caption), np.w - ui.px(360));
    // barra de buffer
    Rect bar = {x, np.y + ui.px(96), np.w - ui.px(380), ui.px(6)};
    g.fill_round(bar, ui.px(3), t.window_alt);
    if (on) { size_t bf = r.buffered(); int32_t bw = static_cast<int32_t>(static_cast<uint64_t>(bar.w) * (bf > audio::Mp3Decoder::STREAM_CAP ? audio::Mp3Decoder::STREAM_CAP : bf) / audio::Mp3Decoder::STREAM_CAP); g.fill_round({bar.x, bar.y, bw, bar.h}, ui.px(3), t.accent); }
    g.text(x, bar.bottom() + ui.px(4), "buffer", t.text3, ui.font(Type::caption));
    // controles
    int32_t cx = np.right() - ui.px(340);
    ui.button({cx, np.y + ui.px(14), ui.px(100), ui.px(32)}, on ? "Tocando" : "Tocar", Hit::APP, app_ctrl(WIN_CONNECT, C_R_PLAY), on ? Ui::Btn::SECONDARY : Ui::Btn::PRIMARY, gfont::ICON_PLAY);
    ui.button({cx + ui.px(108), np.y + ui.px(14), ui.px(100), ui.px(32)}, "Parar", Hit::APP, app_ctrl(WIN_CONNECT, C_R_STOP), Ui::Btn::SECONDARY, gfont::ICON_STOP, on);
    ui.button({cx + ui.px(216), np.y + ui.px(14), ui.px(110), ui.px(32)}, r.recording() ? "Salvar" : "Gravar", Hit::APP, app_ctrl(WIN_CONNECT, C_R_REC), r.recording() ? Ui::Btn::DANGER : Ui::Btn::SECONDARY, gfont::ICON_SAVE, on || r.recording());
    vol_r_ = {cx, np.y + ui.px(64), ui.px(326), ui.px(20)};
    ui.slider(vol_r_, r.volume() * 10, Hit::APP, app_ctrl(WIN_CONNECT, C_R_VOL), gfont::ICON_VOLUME);
    if (r.recording()) { char rb[48] = "gravando "; char by[24]; fmt_bytes(by, sizeof(by), r.recorded_bytes()); kstd::strcat_safe(rb, by, sizeof(rb)); g.text(cx, np.y + ui.px(96), rb, t.red, ui.font(Type::caption)); }
    // URL livre
    int32_t y = np.bottom() + ui.px(12);
    Rect uf = {b.x, y, b.w - ui.px(240), ui.px(32)};
    ui.hot(uf, Hit::APP, app_ctrl(WIN_CONNECT, C_R_URL));
    ui.text_field(uf, url_, "Endereço da estação (http/https, .m3u, .pls)", url_focus_ && focused, gfont::ICON_GLOBE, !((ui.now_ms / 530) & 1));
    ui.button({uf.right() + ui.px(8), y, ui.px(70), ui.px(32)}, "Tocar", Hit::APP, app_ctrl(WIN_CONNECT, C_R_GO), Ui::Btn::PRIMARY);
    ui.button({uf.right() + ui.px(86), y, ui.px(154), ui.px(32)}, dir_busy_ && !dir_tv_ ? "Baixando…" : "Estações do Brasil", Hit::APP, app_ctrl(WIN_CONNECT, C_R_DIR), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);
    y += ui.px(40);
    if (dir_msg_[0] && !dir_tv_) { g.text(b.x, y, dir_msg_, t.text3, ui.font(Type::caption), b.w); y += ui.px(20); }
    // lista: predefinidas + diretorio
    int np_n = static_cast<int>(sizeof(RADIO_PRESETS) / sizeof(RADIO_PRESETS[0]));
    int total = np_n + dir_.count();
    int32_t rh = ui.px(40);
    int rows = kstd::max_i32(1, (b.bottom() - y) / rh);
    if (scroll_ > kstd::max_i32(0, total - rows)) scroll_ = kstd::max_i32(0, total - rows);
    for (int k = 0; k < rows && scroll_ + k < total; ++k) {
        int i = scroll_ + k;
        const char* nm = i < np_n ? RADIO_PRESETS[i].name : dir_.at(i - np_n).name;
        const char* sub = i < np_n ? RADIO_PRESETS[i].info : dir_.at(i - np_n).url;
        Rect rr = {b.x, y + k * rh, b.w, rh - ui.px(4)};
        bool hv = ui.hot(rr, Hit::APP, app_ctrl(WIN_CONNECT, C_R_ITEM + i));
        bool cur = last_radio_url_[0] && kstd::streq(last_radio_url_, i < np_n ? RADIO_PRESETS[i].url : dir_.at(i - np_n).url);
        g.fill_round(rr, ui.px(6), cur ? t.accent_soft : (hv ? t.hover : t.card));
        g.icon(rr.x + ui.px(10), rr.y + (rr.h - ui.px(16)) / 2, ui.px(16), cur && on ? gfont::ICON_VOLUME : gfont::ICON_MUSIC, cur ? t.accent : t.text2);
        g.text(rr.x + ui.px(36), rr.y + ui.px(3), nm[0] ? nm : "(sem nome)", t.text, ui.font(Type::body_med), rr.w / 2);
        g.text(rr.x + ui.px(36), rr.y + ui.px(19), sub, t.text3, ui.font(Type::caption), rr.w - ui.px(50));
    }
    // [INTEGRACAO v2.2] Sintonizador FM/AM (connectui) no espaco restante
    // abaixo da lista de estacoes.
    if (radio_fm_) {
        int32_t ey = y + rows * rh + ui.px(8);
        draw_driver_model(ui, {b.x, ey, b.w, b.bottom() - ey}, "Sintonizador FM/AM", connectui::radio_tab(*radio_fm_));
    }
}

inline void ConnectApp::render_tv(Ui& ui, Rect b, bool focused) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    iptv::TvPlayer& tv = media::hub().tv();
    int32_t list_w = kstd::max_i32(ui.px(260), b.w * 36 / 100);
    Rect vid = {b.x, b.y, b.w - list_w - ui.px(14), 0};
    vid.h = kstd::min_i32(vid.w * 9 / 16, b.h - ui.px(170));
    g.fill_round(vid, ui.px(10), {0, 0, 0, 255});
    if (tv.has_frame()) {
        int fw = tv.frame_w(), fh = tv.frame_h();
        int32_t dw = vid.w, dh = static_cast<int32_t>(static_cast<int64_t>(vid.w) * fh / fw);
        if (dh > vid.h) { dh = vid.h; dw = static_cast<int32_t>(static_cast<int64_t>(vid.h) * fw / fh); }
        g.blit_scaled({vid.x + (vid.w - dw) / 2, vid.y + (vid.h - dh) / 2, dw, dh}, tv.frame(), fw, fh, fw);
    } else {
        const char* m = tv.state() == iptv::TvState::FAILED ? tv.error() : (tv.state() == iptv::TvState::STOPPED ? "Escolha um canal na lista" : iptv::tv_state_name(tv.state()));
        g.text_center(vid, m, tv.state() == iptv::TvState::FAILED ? t.red : Color{200, 200, 210, 255}, ui.font(Type::body));
    }
    int32_t y = vid.bottom() + ui.px(10);
    bool on = tv.state() != iptv::TvState::STOPPED && tv.state() != iptv::TvState::FAILED;
    g.text(b.x, y, tv.name()[0] ? tv.name() : "TV pela Internet (IPTV)", t.text, ui.font(Type::body_bold), vid.w - ui.px(330));
    char inf[192] = "";
    if (on) {
        kstd::strcat_safe(inf, iptv::tv_state_name(tv.state()), sizeof(inf));
        if (tv.has_frame()) { kstd::strcat_safe(inf, " · ", sizeof(inf)); kstd::cat_u64(inf, static_cast<uint64_t>(tv.frame_w()), sizeof(inf)); kstd::strcat_safe(inf, "×", sizeof(inf)); kstd::cat_u64(inf, static_cast<uint64_t>(tv.frame_h()), sizeof(inf)); }
        kstd::strcat_safe(inf, " · H.264 + ", sizeof(inf)); kstd::strcat_safe(inf, tv.audio_codec(), sizeof(inf));
        if (tv.alt_audio() && tv.alt_audio_name()[0]) { kstd::strcat_safe(inf, " (", sizeof(inf)); kstd::strcat_safe(inf, tv.alt_audio_name(), sizeof(inf)); kstd::strcat_safe(inf, ")", sizeof(inf)); }
        if (tv.encrypted()) kstd::strcat_safe(inf, " · cifrado AES-128", sizeof(inf));
        if (tv.variant_bw()) { kstd::strcat_safe(inf, " · ", sizeof(inf)); kstd::cat_u64(inf, tv.variant_bw() / 1000, sizeof(inf)); kstd::strcat_safe(inf, " kbit/s", sizeof(inf)); }
        kstd::strcat_safe(inf, " · ", sizeof(inf)); kstd::cat_u64(inf, tv.frames(), sizeof(inf)); kstd::strcat_safe(inf, " quadros", sizeof(inf));
        if (tv.ts_stats().cc_errors) { kstd::strcat_safe(inf, " · ", sizeof(inf)); kstd::cat_u64(inf, tv.ts_stats().cc_errors, sizeof(inf)); kstd::strcat_safe(inf, " perdas", sizeof(inf)); }
    }
    g.text(b.x, y + ui.px(22), inf, t.text3, ui.font(Type::caption), vid.w);
    int32_t cx = vid.right() - ui.px(322);
    ui.button({cx, y - ui.px(4), ui.px(100), ui.px(30)}, "Assistir", Hit::APP, app_ctrl(WIN_CONNECT, C_T_PLAY), on ? Ui::Btn::SECONDARY : Ui::Btn::PRIMARY, gfont::ICON_PLAY);
    ui.button({cx + ui.px(108), y - ui.px(4), ui.px(100), ui.px(30)}, "Parar", Hit::APP, app_ctrl(WIN_CONNECT, C_T_STOP), Ui::Btn::SECONDARY, gfont::ICON_STOP, on);
    ui.button({cx + ui.px(216), y - ui.px(4), ui.px(106), ui.px(30)}, "Foto", Hit::APP, app_ctrl(WIN_CONNECT, C_T_SNAP), Ui::Btn::SECONDARY, gfont::ICON_CAMERA, tv.has_frame());
    y += ui.px(46);
    vol_t_ = {b.x, y, kstd::min_i32(vid.w, ui.px(320)), ui.px(20)};
    ui.slider(vol_t_, media::hub().radio().volume() * 10, Hit::APP, app_ctrl(WIN_CONNECT, C_T_VOL), gfont::ICON_VOLUME);
    y += ui.px(30);
    Rect uf = {b.x, y, vid.w - ui.px(80), ui.px(32)};
    ui.hot(uf, Hit::APP, app_ctrl(WIN_CONNECT, C_T_URL));
    ui.text_field(uf, url_, "Endereço do canal (.m3u8 HLS, .ts ou lista .m3u)", url_focus_ && focused, gfont::ICON_GLOBE, !((ui.now_ms / 530) & 1));
    ui.button({uf.right() + ui.px(8), y, ui.px(72), ui.px(32)}, "Abrir", Hit::APP, app_ctrl(WIN_CONNECT, C_T_GO), Ui::Btn::PRIMARY);
    y += ui.px(40);
    // sintonizadores fisicos detectados
    int ntv = hw::inventory().radio_count_of(wdb::is_tv) + hw::inventory().radio_count_of(wdb::is_radio);
    char hwl[160] = "";
    if (ntv) { kstd::cat_u64(hwl, static_cast<uint64_t>(ntv), sizeof(hwl)); kstd::strcat_safe(hwl, " sintonizador(es) de TV/rádio USB detectado(s) — veja a aba Bluetooth/Wi-Fi para o modelo", sizeof(hwl)); }
    else kstd::strcpy_safe(hwl, "Nenhum sintonizador DVB/ISDB/SDR conectado; usando TV pela Internet.", sizeof(hwl));
    if (y + ui.px(18) < b.bottom()) g.text(b.x, y, hwl, t.text3, ui.font(Type::caption), vid.w);
    // [INTEGRACAO v2.2] TV a cabo (connectui) abaixo da linha de hardware;
    // a lista de canais fica na coluna da direita, entao a coluna da
    // esquerda abaixo daqui esta livre.
    if (tv_cable_ && y + ui.px(24) < b.bottom())
        draw_driver_model(ui, {b.x, y + ui.px(24), vid.w, b.bottom() - (y + ui.px(24))}, "TV a cabo", connectui::tv_tab(*tv_cable_));
    // lista de canais
    Rect lr = {vid.right() + ui.px(14), b.y, list_w, b.h};
    ui.card(lr, ui.px(10));
    int32_t ly = lr.y + ui.px(10);
    ui.button({lr.x + ui.px(10), ly, lr.w - ui.px(20), ui.px(30)}, dir_busy_ && dir_tv_ ? "Baixando…" : "Canais do Brasil (iptv-org)", Hit::APP, app_ctrl(WIN_CONNECT, C_T_DIR), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);
    ly += ui.px(36);
    if (dir_msg_[0] && dir_tv_) { g.text(lr.x + ui.px(12), ly, dir_msg_, t.text3, ui.font(Type::caption), lr.w - ui.px(24)); ly += ui.px(18); }
    if (ngroups_) {
        int32_t gx = lr.x + ui.px(10);
        Font cf = ui.font(Type::caption);
        auto chip = [&](const char* nm, int32_t ctrl, bool sel) {
            int32_t cw = g.text_width(nm, cf) + ui.px(16);
            if (gx + cw > lr.right() - ui.px(10)) { gx = lr.x + ui.px(10); ly += ui.px(24); }
            if (ly + ui.px(22) > lr.bottom()) return;
            Rect c = {gx, ly, cw, ui.px(20)};
            bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_CONNECT, ctrl));
            g.fill_round(c, ui.px(10), sel ? t.accent : (hv ? t.hover : t.window_alt));
            g.text_center(c, nm, sel ? t.on_accent : t.text2, cf);
            gx += cw + ui.px(6);
        };
        chip("Todos", C_T_GROUP_ALL, group_ < 0);
        for (int gi = 0; gi < ngroups_ && gi < 12; ++gi) chip(groups_[gi], C_T_GROUP + gi, gi == group_);
        ly += ui.px(28);
    }
    int npre = static_cast<int>(sizeof(TV_PRESETS) / sizeof(TV_PRESETS[0]));
    int total = npre + channel_filter_count();
    int32_t rh = ui.px(38);
    int rows = kstd::max_i32(1, (lr.bottom() - ui.px(8) - ly) / rh);
    if (scroll_ > kstd::max_i32(0, total - rows)) scroll_ = kstd::max_i32(0, total - rows);
    for (int k = 0; k < rows && scroll_ + k < total; ++k) {
        int i = scroll_ + k;
        const char* nm; const char* sub; const char* url;
        if (i < npre) { nm = TV_PRESETS[i].name; sub = TV_PRESETS[i].info; url = TV_PRESETS[i].url; }
        else { const bcast::Entry& e = chan_.at(visible_channel(i - npre)); nm = e.name; sub = e.group[0] ? e.group : e.url; url = e.url; }
        Rect rr = {lr.x + ui.px(8), ly + k * rh, lr.w - ui.px(16), rh - ui.px(4)};
        bool hv = ui.hot(rr, Hit::APP, app_ctrl(WIN_CONNECT, C_T_ITEM + i));
        bool cur = last_tv_url_[0] && kstd::streq(last_tv_url_, url);
        g.fill_round(rr, ui.px(6), cur ? t.accent_soft : (hv ? t.hover : t.card));
        g.text(rr.x + ui.px(10), rr.y + ui.px(2), nm, t.text, ui.font(Type::body_med), rr.w - ui.px(20));
        g.text(rr.x + ui.px(10), rr.y + ui.px(18), sub, t.text3, ui.font(Type::caption), rr.w - ui.px(20));
    }
}

