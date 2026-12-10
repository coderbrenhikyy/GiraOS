#pragma once
// Configuracoes do GiraOS Elite v1.4: navegacao lateral e 10 paginas com cartoes —
// Personalizacao, Sistema, Teclado e mouse, Rede (IPv4 + IPv6), Som, Data e hora,
// Armazenamento (limite de 48 MiB), Sobre, Conta (foto estatica, GIF animado na
// tela de bloqueio e conversor nativo de Video -> GIF) e Dispositivos e Drivers
// (deteccao automatica de hardware, download/instalacao de drivers .gdrv verificados
// por SHA-256 e otimizacao automatica para cada tipo de dispositivo).
#include "../app_base.hpp"
#include "../profile.hpp"
#include "../line_edit.hpp"
#include "../display_fx.hpp"
#include "../high_end_ux.hpp"
#include "../../net/net.hpp"
#include "../../kernel/media/source.hpp"
#include "../../kernel/driver_mgr.hpp"
#include "../../arch/power.hpp"
#include "../../arch/intel_pm.hpp"
#include "../../arch/dell_safe_charge.hpp"
#include "../../arch/inspiron5558_backlight_hotkeys.hpp"
#include "../../arch/intel_hd5500.hpp"  // [GPU-HD5500] linha de video do driver

class SettingsApp final : public App {
public:
    static constexpr int PAGES = 15;
    static constexpr int PAGE_ACCOUNT       = 8;
    static constexpr int PAGE_DRIVERS       = 9;
    static constexpr int PAGE_POWER         = 10;
    static constexpr int PAGE_DISPLAY       = 11;
    static constexpr int PAGE_ACCESSIBILITY = 12;
    static constexpr int PAGE_NOTIFICATIONS = 13;
    static constexpr int PAGE_DEVELOPER     = 14;
    static constexpr int32_t C_SEARCH       = 550;
    static constexpr int32_t C_SEARCH_CLEAR = 551;
    static constexpr int32_t C_POWER_ADV    = 710;
    static constexpr uint64_t MAX_MEDIA_BYTES = OmniFS::MAX_FILE_BYTES; // 48 MiB

    void go_page(int p) { page_ = kstd::clamp_i32(p, 0, PAGES - 1); scroll_ = 0; if (env_.desk) env_.desk->request_redraw(); }
    int page() const { return page_; }
    void set_search(const char* q) { search_.set(q ? q : ""); if (env_.desk) env_.desk->request_redraw(); }
    const char* search_query() const { return search_.buf; }
    bool power_advanced_open() const { return power_adv_; }
    bool page_matches_search(int idx) const {
        if (idx < 0 || idx >= PAGES) return false;
        if (!search_.len) return true;
        return ci_has(PAGE_NAME[idx], search_.buf) || ci_has(PAGE_KEYWORDS[idx], search_.buf);
    }

    bool animating() const override {
        return drvmgr::manager().busy() || (page_ == PAGE_ACCOUNT && user_profile().is_animated());
    }

    void tick(uint64_t now_ms) override {
        now_ms_ = now_ms;
        if (drvmgr::manager().poll()) {
            if (env_.desk) {
                env_.desk->apply_appearance();
                env_.desk->request_redraw();
            }
        }
    }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && (ev.cp | 0x20) == 'f') {
            search_.focus = true;
            if (env_.desk) env_.desk->request_redraw();
            return true;
        }
        if (search_.focus) {
            int r = search_.key(ev);
            if (r == 2) {
                for (int i = 0; i < PAGES; ++i) {
                    if (page_matches_search(i)) { go_page(i); break; }
                }
                search_.focus = false;
                if (env_.desk) env_.desk->request_redraw();
                return true;
            }
            if (r == 3) {
                if (search_.len) search_.clear();
                else search_.focus = false;
                if (env_.desk) env_.desk->request_redraw();
                return true;
            }
            if (r) { if (env_.desk) env_.desk->request_redraw(); return true; }
        }
        // setas rolam o conteudo da secao (antes trocavam de pagina); a troca de pagina e pela lista lateral (Tab/clique)
        if (ev.key == Key::UP) { scroll_ = kstd::max_i32(0, scroll_ - 40); if (env_.desk) env_.desk->request_redraw(); return true; }
        if (ev.key == Key::DOWN) { scroll_ += 40; if (env_.desk) env_.desk->request_redraw(); return true; }
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && (ev.cp | 0x20) == 's') { save(); return true; }
        return false;
    }
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 40); }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        Settings& s = *env_.settings;
        if (ctrl == C_SEARCH) { search_.focus = true; if (env_.desk) env_.desk->request_redraw(); return; }
        if (ctrl == C_SEARCH_CLEAR) { search_.clear(); search_.focus = false; if (env_.desk) env_.desk->request_redraw(); return; }
        search_.focus = false;
        if (ctrl >= 0 && ctrl < PAGES) { go_page(ctrl); return; }
        if (ctrl >= 300 && ctrl < 500 + MAX_PICS) { account_click(ctrl, mx, my); if (env_.desk) env_.desk->request_redraw(); return; }
        if (ctrl >= 600 && ctrl < 650) { drivers_click(ctrl); if (env_.desk) env_.desk->request_redraw(); return; }
        if (ctrl >= 700 && ctrl <= 702) {
            power::Profile p = static_cast<power::Profile>(ctrl - 700);
            power::manager().set_profile(p, env_.settings);
            if (env_.desk) {
                env_.desk->notify("Energia", power::profile_name(p), Tone::OK);
                env_.desk->request_redraw();
            }
            return;
        }
        if (ctrl == C_POWER_ADV) { power_adv_ = !power_adv_; if (env_.desk) env_.desk->request_redraw(); return; }
        bool appearance = false;
        switch (ctrl) {
            case 100: case 101: s.theme = static_cast<uint8_t>(ctrl - 100); appearance = true; break;
            case 110: case 111: case 112: case 113: case 114: s.ui_scale = static_cast<uint8_t>(ctrl - 110); appearance = true; break;
            case 116: case 117: s.ui_font = static_cast<uint8_t>(ctrl - 116); appearance = true; break;
            case 190: case 191: case 192: case 193:      // rotacao da tela (v1.3)
                if (env_.desk && !env_.desk->rotate_screen(ctrl - 190))
                    env_.desk->notify("Tela", "Rotação indisponível: sem memória para o quadro girado", Tone::ERR);
                return;
            case 120: s.transparency = !s.transparency; break;
            case 121: s.animations = !s.animations; break;
            case 122: s.dock_magnify = !s.dock_magnify; break;
            case 123: s.show_fps = !s.show_fps; break;
            case 124: s.night_light = s.night_light ? 0 : 50; appearance = true; break;
            case 125: s.zoom_smooth = !s.zoom_smooth; appearance = true; break;
            case 126: s.color_filter = (s.color_filter == dfx::CONTRAST) ? dfx::NONE : dfx::CONTRAST; appearance = true; break;
            case 127: high_end_ux::control_center().set_do_not_disturb(!high_end_ux::control_center().do_not_disturb(), static_cast<uint32_t>(now_ms_)); break;
            case 128: power::manager().set_auto_saver(!power::manager().auto_saver()); break;
            case 129: s.goose_enabled = !s.goose_enabled; break;
            case 135: s.console_wrap = !s.console_wrap; break;
            case 136: s.ram_wipe_lock = !s.ram_wipe_lock; break;
            case 137: s.animations = !s.animations; break;   // v4.5: "Reduzir movimento" (inverso de Animacoes)
            case 130: case 131: s.kb_layout = static_cast<uint8_t>(ctrl - 130); hal::set_keyboard_layout(s.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2); break;
            case 140: if (s.tz_offset_min > -720) s.tz_offset_min = static_cast<int16_t>(s.tz_offset_min - 60); break;
            case 141: if (s.tz_offset_min < 840) s.tz_offset_min = static_cast<int16_t>(s.tz_offset_min + 60); break;
            case 142: s.tz_offset_min = -180; break;
            case 150: save(); return;
            case 160: net::stack().request_dhcp(); if (env_.desk) env_.desk->notify("Rede", "Solicitando endereço por DHCP…"); break;
            case 161: if (env_.desk) env_.desk->open_net_page(0); return;
            case 162: if (env_.desk) env_.desk->open_net_page(1); return;
            case 170: sync_disk(); return;
            case 180: { // volume (slider)
                Rect r = vol_rect_;
                s.volume = static_cast<uint8_t>(Ui::slider_value(r, mx, true, pct_) / 10);
                inspiron_audio::hda().set_volume(s.volume);
                appearance = true;
                break;
            }
            case 181: {
                Rect r = mouse_rect_;
                s.mouse_speed = static_cast<uint8_t>(kstd::clamp_i32(1 + Ui::slider_value(r, mx, true, pct_) * 9 / 1000, 1, 10));
                break;
            }
            case 182: {
                if (inspiron_panel::panel().ready()) {
                    uint8_t pct_b = static_cast<uint8_t>(kstd::clamp_i32(5 + Ui::slider_value(bright_rect_, mx, true, pct_) * 95 / 1000, 5, 100));
                    inspiron_panel::panel().set_brightness_pct(pct_b);
                    high_end_ux::control_center().set_brightness(pct_b, static_cast<uint32_t>(now_ms_));
                }
                break;
            }
            case 183: {
                s.night_light = static_cast<uint8_t>(kstd::clamp_i32(Ui::slider_value(night_rect_, mx, true, pct_) / 10, 0, 100));
                appearance = true;
                break;
            }
            default:
                if (ctrl >= 200 && ctrl < 208) { s.accent = static_cast<uint8_t>(ctrl - 200); appearance = true; }
                else if (ctrl >= 210 && ctrl < 216) { s.wallpaper = static_cast<uint8_t>(ctrl - 210); appearance = true; }
                else if (ctrl >= 220 && ctrl < 220 + dfx::FILTER_COUNT) { s.color_filter = static_cast<uint8_t>(ctrl - 220); appearance = true; }
                break;
        }
        if (appearance && env_.desk) env_.desk->apply_appearance();
        if (env_.desk) env_.desk->request_redraw();
    }

    void render(Ui& ui, Rect b, bool focused) override {
        (void)focused;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        pct_ = ui.pct;
        g.fill_rect(b, t.window_alt);
        // navegacao
        int32_t nav_w = b.w >= ui.px(640) ? ui.px(220) : ui.px(60);
        bool icons_only = nav_w < ui.px(100);
        Rect nav = {b.x, b.y, nav_w, b.h};
        // perfil (clicar abre a pagina Conta)
        int32_t y = nav.y + ui.px(10);
        if (!icons_only) {
            Rect head = {nav.x + ui.px(8), y - ui.px(4), nav_w - ui.px(16), ui.px(48)};
            // v4.5 a11y: o Narrador le "Conta: <nome>" (antes lia so as iniciais do avatar, ex.: "AD")
            char acc[64] = "Conta: "; kstd::strcat_safe(acc, user_profile().name, sizeof(acc));
            ui.next_label = acc;
            if (ui.hot(head, Hit::APP, app_ctrl(WIN_SETTINGS, PAGE_ACCOUNT))) g.fill_round(head, ui.px(8), t.hover);
            Rect av = {nav.x + ui.px(14), y, ui.px(38), ui.px(38)};
            draw_avatar(g, av, t.accent, ui.font(Font{14, Weight::SEMIBOLD, false}));
            g.text(av.right() + ui.px(10), av.y + ui.px(2), user_profile().name, t.text, ui.font(Type::body_bold), nav_w - ui.px(74));
            g.text(av.right() + ui.px(10), av.y + ui.px(20), user_profile().is_animated() ? "Perfil animado" : "Conta local", t.text3, ui.font(Type::caption), nav_w - ui.px(74));
            y = av.bottom() + ui.px(10);
            // campo de busca nas Configuracoes
            Rect sf = {nav.x + ui.px(8), y, nav_w - ui.px(16) - (search_.len ? ui.px(28) : 0), ui.px(28)};
            ui.hot(sf, Hit::APP, app_ctrl(WIN_SETTINGS, C_SEARCH));
            ui.text_field(sf, search_.buf, "Buscar configurações…", search_.focus && focused, gfont::ICON_SEARCH, !((ui.now_ms / 530) & 1));
            if (search_.len) ui.icon_button({sf.right() + ui.px(2), y, ui.px(26), ui.px(28)}, gfont::ICON_CLOSE, Hit::APP, app_ctrl(WIN_SETTINGS, C_SEARCH_CLEAR));
            y = sf.bottom() + ui.px(8);
        }
        int vis_n = 0;
        for (int i = 0; i < PAGES; ++i) if (page_matches_search(i)) ++vis_n;
        int32_t pitch = kstd::clamp_i32((nav.bottom() - y - ui.px(8)) / kstd::max_i32(1, vis_n), ui.px(22), ui.px(34));
        for (int i = 0; i < PAGES; ++i) {
            if (!page_matches_search(i)) continue;
            Rect it = {nav.x + ui.px(8), y, nav_w - ui.px(16), pitch - ui.px(3)};
            ui.next_label = PAGE_NAME[i]; ui.next_role = ROLE_TAB; ui.next_state = i == page_ ? HSTATE_SELECTED : 0;   // v4.5: so icones (compacto) tambem tem nome
            bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_SETTINGS, i));
            if (i == page_) g.fill_round(it, ui.px(6), t.dark ? rgba(255, 255, 255, 18) : rgba(0, 0, 0, 10));
            else if (hv) g.fill_round(it, ui.px(6), t.hover);
            if (i == page_) g.fill_round({it.x, it.y + (it.h - ui.px(14)) / 2, ui.px(3), ui.px(14)}, ui.px(2), t.accent);
            g.icon(it.x + ui.px(10), it.y + (it.h - ui.px(16)) / 2, ui.px(16), PAGE_ICON[i], i == page_ ? t.accent : t.text2);
            if (!icons_only) g.text(it.x + ui.px(36), g.vcenter(it, ui.font(Type::body)), PAGE_NAME[i], t.text, ui.font(Type::body), it.w - ui.px(40));
            y += pitch;
        }
        if (!vis_n && !icons_only) {
            g.text_wrapped({nav.x + ui.px(14), y + ui.px(8), nav_w - ui.px(28), ui.px(44)}, "Nenhuma configuração encontrada.", t.text3, ui.font(Type::caption));
        }
        // conteudo
        Rect c = {nav.right(), b.y, b.w - nav_w, b.h};
        g.fill_rect(c, t.window);
        Rect saved = g.clip();
        g.set_clip(c.intersect(saved));
        int32_t pad = ui.px(28);
        cx_ = c.x + pad; cw_ = c.w - 2 * pad;
        cy_ = c.y + ui.px(20) - scroll_;
        cbot_ = c.bottom();
        g.text(cx_, cy_, PAGE_NAME[page_], t.text, ui.font(Type::title_lg));
        cy_ += ui.px(52);
        switch (page_) {
            case 0: page_personalize(ui); break;
            case 1: page_system(ui); break;
            case 2: page_input(ui); break;
            case 3: page_network(ui); break;
            case 4: page_sound(ui); break;
            case 5: page_time(ui); break;
            case 6: page_storage(ui); break;
            case 7: page_about(ui); break;
            case 8: page_account(ui); break;
            case 9: page_drivers(ui); break;
            case 10: page_power(ui); break;
            case PAGE_DISPLAY: page_display(ui); break;
            case PAGE_ACCESSIBILITY: page_accessibility(ui); break;
            case PAGE_NOTIFICATIONS: page_notifications(ui); break;
            default: page_developer(ui); break;
        }
        int32_t content_h = cy_ + scroll_ - c.y;
        if (content_h < c.h) scroll_ = 0;
        else scroll_ = kstd::min_i32(scroll_, content_h - c.h + ui.px(20));
        g.set_clip(saved);
    }

private:
    static constexpr const char* PAGE_NAME[PAGES] = {
        "Personalização", "Sistema", "Teclado e mouse", "Rede", "Som",
        "Data e hora", "Armazenamento", "Sobre", "Conta", "Dispositivos e Drivers",
        "Energia e Bateria", "Tela", "Acessibilidade", "Notificações", "Desenvolvedor"
    };
    static constexpr const char* PAGE_KEYWORDS[PAGES] = {
        "tema escuro claro cor destaque papel de parede fonte translucida animacoes",
        "hardware processador memoria firmware inicializacao dispositivo",
        "teclado abnt2 us mouse ponteiro velocidade entrada",
        "wifi internet ip ipv4 ipv6 dhcp dns gateway conexao",
        "volume audio saida alto-falante som",
        "relogio fuso horario brasilia data hora",
        "disco armazenamento arquivos sincronizar espaco",
        "versao giraOS elite sobre especificacoes",
        "foto perfil avatar gif video conta usuario",
        "drivers dispositivos hardware otimizacao pacotes",
        "bateria energia desempenho economia temperatura prochot avancado",
        "brilho tela resolucao rotacao escala luz noturna monitor",
        "lupa ampliador alto contraste filtro cor daltonismo leitura acessibilidade",
        "nao perturbe avisos alertas notificacoes silencio pausa gaspar",
        "fps cpu barra dock ampliar compositor diagnosticos console ram desenvolvedor"
    };
    static constexpr uint16_t PAGE_ICON[PAGES] = {
        gfont::ICON_PALETTE, gfont::ICON_CHIP, gfont::ICON_KEYBOARD, gfont::ICON_NETWORK,
        gfont::ICON_VOLUME, gfont::ICON_CLOCK, gfont::ICON_DISK, gfont::ICON_INFO,
        gfont::ICON_USER, gfont::ICON_PACKAGE, gfont::ICON_POWER,
        gfont::ICON_MONITOR, gfont::ICON_SEARCH, gfont::ICON_BELL, gfont::ICON_CODE
    };
    static bool ci_has(const char* hay, const char* needle) {
        if (!hay || !needle || !needle[0]) return true;
        size_t nl = kstd::strlen(needle);
        for (const char* p = hay; *p; ++p) {
            size_t i = 0;
            while (i < nl && p[i] && kstd::to_lower(p[i]) == kstd::to_lower(needle[i])) ++i;
            if (i == nl) return true;
        }
        return false;
    }

public:
    // ---------------------------------------------------------------- Conta: foto, GIF e Video -> GIF
    enum class AcctMode : uint8_t { VIEW, PICK, CROP, PICK_VIDEO, VIDEO_GIF };
    static constexpr int MAX_PICS = 48;
    AcctMode account_mode() const { return acct_; }
    int  picture_count() const { return static_cast<int>(pics_.size); }
    int  picture_node(int i) const { return i >= 0 && i < picture_count() ? pics_[static_cast<size_t>(i)] : -1; }
    int32_t crop_zoom() const { return zoom_; }
    void crop_center(int32_t& x, int32_t& y) const { x = crop_cx_; y = crop_cy_; }
    // Mesmo efeito dos botoes (para testes e atalhos).
    void account_action(int32_t ctrl, int32_t mx = 0, int32_t my = 0) { account_click(ctrl, mx, my); }

    // API direta para converter um no de video em GIF animado de perfil (usada pelo botao e testes).
    bool convert_video_node_to_profile_gif(int node, int start_sec = 0, int dur_sec = 3, int fps = 10, int32_t out_dim = UserProfile::ANIM_SIZE) {
        if (!env_.fs || !env_.fs->is_valid(node)) return false;
        const OmniNode& nd = env_.fs->node(node);
        if (nd.is_dir || nd.size_bytes == 0 || nd.size_bytes > MAX_MEDIA_BYTES) return false;
        media::Source ms;
        if (!ms.open(*env_.fs, node, 99101)) { ms.release(); return false; }
        if (ms.kind != media::Kind::MP4 && ms.kind != media::Kind::GVQ) { ms.release(); return false; }
        bool ok = encode_video_source_to_profile(ms, start_sec, dur_sec, fps, out_dim, -1, -1, -1);
        ms.release();
        return ok;
    }

    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override {
        (void)buttons; (void)down;
        if (!dragging_) return;
        drag_to(mx, my);
        if (up) dragging_ = false;
        if (env_.desk) env_.desk->request_redraw();
    }

private:
    AcctMode   acct_ = AcctMode::VIEW;
    kvec<int>  pics_{};
    img::Image src_{};
    int        src_node_ = -1;
    bool       src_is_gif_ = false;
    media::Source vsrc_{};
    int        vid_start_s_ = 0;
    int        vid_dur_s_ = 3;
    int        vid_fps_ = 10;
    int32_t    crop_cx_ = 0, crop_cy_ = 0, zoom_ = 100;   // zoom: 100% = maior quadrado que cabe
    Rect       crop_box_{0, 0, 0, 0}, img_rect_{0, 0, 0, 0}, zoom_rect_{0, 0, 0, 0};
    bool       dragging_ = false;
    int32_t    drag_mx_ = 0, drag_my_ = 0, drag_cx_ = 0, drag_cy_ = 0;
    uint32_t*  preview_ = nullptr;
    int32_t    preview_key_[3] = {-1, -1, -1};
    int32_t    cbot_ = 0;                                     // fim visivel da area de conteudo

    int32_t crop_side() const { return kstd::max_i32(16, kstd::min_i32(src_.w, src_.h) * 100 / kstd::max_i32(100, zoom_)); }
    void clamp_crop() {
        int32_t half = crop_side() / 2;
        crop_cx_ = kstd::clamp_i32(crop_cx_, half, kstd::max_i32(half, src_.w - half));
        crop_cy_ = kstd::clamp_i32(crop_cy_, half, kstd::max_i32(half, src_.h - half));
    }
    void drag_to(int32_t mx, int32_t my) {
        if (img_rect_.w <= 0 || !src_.px) return;
        crop_cx_ = drag_cx_ - static_cast<int32_t>(static_cast<int64_t>(mx - drag_mx_) * src_.w / img_rect_.w);
        crop_cy_ = drag_cy_ - static_cast<int32_t>(static_cast<int64_t>(my - drag_my_) * src_.h / img_rect_.h);
        clamp_crop();
    }
    void scan_pictures(int dir, int depth) {
        if (depth > 4 || pics_.size >= MAX_PICS || dir < 0) return;
        OmniFS& fs = *env_.fs;
        kvec<int> kids;
        fs.children_of(dir, kids);
        for (size_t i = 0; i < kids.size && pics_.size < MAX_PICS; ++i) {
            const OmniNode& n = fs.node(kids[i]);
            if (n.is_dir) scan_pictures(kids[i], depth + 1);
            else if (img::is_image_name(n.name) && n.size_bytes && n.size_bytes <= MAX_MEDIA_BYTES) pics_.push(kids[i]);
        }
        kids.release();
    }
    void scan_videos(int dir, int depth) {
        if (depth > 4 || pics_.size >= MAX_PICS || dir < 0) return;
        OmniFS& fs = *env_.fs;
        kvec<int> kids;
        fs.children_of(dir, kids);
        for (size_t i = 0; i < kids.size && pics_.size < MAX_PICS; ++i) {
            const OmniNode& n = fs.node(kids[i]);
            if (n.is_dir) scan_videos(kids[i], depth + 1);
            else if (media::is_video_name(n.name) && n.size_bytes && n.size_bytes <= MAX_MEDIA_BYTES) pics_.push(kids[i]);
        }
        kids.release();
    }
    void close_editor() {
        src_.release();
        vsrc_.release();
        src_node_ = -1;
        src_is_gif_ = false;
        if (preview_) kfree(preview_);
        preview_ = nullptr;
        preview_key_[0] = preview_key_[1] = preview_key_[2] = -1;
        acct_ = AcctMode::VIEW; dragging_ = false; pics_.clear();
    }

    bool load_video_preview_frame(int start_s = -1) {
        int s = start_s >= 0 ? start_s : vid_start_s_;
        double rf = vsrc_.fps() > 0.5 ? vsrc_.fps() : 24.0;
        int32_t fidx = static_cast<int32_t>(s * rf);
        if (fidx >= vsrc_.frames) fidx = vsrc_.frames > 0 ? vsrc_.frames - 1 : 0;
        const img::Image* fr = vsrc_.proxy(fidx);
        if (!fr || !fr->px || fr->w < 16 || fr->h < 16) return false;
        img::Image tmp{};
        if (!img::alloc(tmp, fr->w, fr->h, nullptr)) return false;
        memcpy(tmp.px, fr->px, static_cast<size_t>(fr->w) * static_cast<size_t>(fr->h) * 4);
        src_.release();
        src_ = tmp;
        vid_start_s_ = s;
        preview_key_[0] = preview_key_[1] = preview_key_[2] = -1;
        return true;
    }

    bool encode_video_source_to_profile(media::Source& ms, int start_s, int dur_s, int fps, int32_t dim,
                                        int32_t cx, int32_t cy, int32_t side) {
        if (fps < 4) fps = 4;
        if (fps > 15) fps = 15;
        if (dur_s < 1) dur_s = 1;
        if (dur_s > 5) dur_s = 5;
        double src_fps = ms.fps() > 0.5 ? ms.fps() : 24.0;
        double total_s = ms.frames > 0 ? static_cast<double>(ms.frames) / src_fps : 0.0;
        if (total_s <= 0.0) return false;
        double s0 = static_cast<double>(start_s);
        if (s0 >= total_s) s0 = 0.0;
        double dur = static_cast<double>(dur_s);
        if (s0 + dur > total_s) dur = total_s - s0;
        if (dur < 0.1) dur = total_s;

        int nframes = static_cast<int>(dur * fps + 0.5);
        if (nframes < 2) nframes = kstd::min_i32(ms.frames, 2);
        if (nframes > 48) nframes = 48;
        int32_t delay_ms = nframes > 0 ? static_cast<int32_t>((dur * 1000.0) / static_cast<double>(nframes) + 0.5) : (1000 / fps);
        if (delay_ms < 20) delay_ms = 20;

        uint32_t* frames[48]{};
        int32_t   delays[48]{};
        int got = 0;

        img::GifEncoder enc;
        if (!enc.begin(dim, dim, 0)) return false;

        for (int i = 0; i < nframes; ++i) {
            double t = s0 + (nframes > 1 ? dur * static_cast<double>(i) / static_cast<double>(nframes - 1) : 0.0);
            int32_t fi = static_cast<int32_t>(t * src_fps);
            if (fi >= ms.frames) fi = ms.frames - 1;
            const img::Image* fr = ms.proxy(fi);
            if (!fr || !fr->px || fr->w < 16 || fr->h < 16) continue;
            uint32_t* sq = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(dim) * static_cast<size_t>(dim)));
            if (!sq) break;
            int32_t ccx = cx > 0 ? cx : fr->w / 2;
            int32_t ccy = cy > 0 ? cy : fr->h / 2;
            int32_t cs  = side > 0 ? side : kstd::min_i32(fr->w, fr->h);
            UserProfile::crop_square_dim(*fr, ccx, ccy, cs, sq, dim);
            if (!enc.add_frame(sq, delay_ms)) { kfree(sq); break; }
            frames[got] = sq;
            delays[got] = delay_ms;
            ++got;
        }

        kbuf gif_bytes;
        bool ok = got >= 1 && enc.finish(gif_bytes);
        enc.release();
        if (ok) {
            // Salva tambem uma copia acessivel em /usuarios/admin/perfil_video.gif
            int home = env_.fs->resolve("/usuarios/admin", OmniFS::ROOT);
            if (home >= 0) {
                int fn = env_.fs->find_child(home, "perfil_video.gif");
                if (fn < 0) env_.fs->create_bin(home, "perfil_video.gif", false, gif_bytes.data, gif_bytes.size);
                else env_.fs->write_bin(fn, gif_bytes.data, gif_bytes.size, false);
            }
            UserProfile& up = user_profile();
            ok = up.set_animated_frames(frames, delays, got, dim, gif_bytes) && up.save(*env_.fs, env_.info);
        }
        gif_bytes.release();
        for (int i = 0; i < got; ++i) kfree(frames[i]);
        return ok;
    }

    void account_click(int32_t ctrl, int32_t mx, int32_t my) {
        UserProfile& up = user_profile();
        if (ctrl == 300) {                                            // escolher foto ou GIF
            pics_.clear();
            scan_pictures(env_.fs->resolve("/usuarios/admin", OmniFS::ROOT), 0);
            scan_pictures(env_.fs->resolve("/disco", OmniFS::ROOT), 0);
            acct_ = AcctMode::PICK;
            scroll_ = 0;
        } else if (ctrl == 303) {                                     // escolher video -> GIF
            pics_.clear();
            scan_videos(env_.fs->resolve("/usuarios/admin", OmniFS::ROOT), 0);
            scan_videos(env_.fs->resolve("/disco", OmniFS::ROOT), 0);
            acct_ = AcctMode::PICK_VIDEO;
            scroll_ = 0;
        } else if (ctrl == 301) {                                     // remover
            if (!up.has_photo()) return;
            up.clear_photo();
            up.save(*env_.fs, env_.info);
            if (env_.desk) env_.desk->notify("Conta", "Foto de perfil removida");
        } else if (ctrl == 302) {
            close_editor();
        } else if (ctrl >= 400 && ctrl < 400 + MAX_PICS && static_cast<size_t>(ctrl - 400) < pics_.size) {
            int nid = pics_[static_cast<size_t>(ctrl - 400)];
            const OmniNode& n = env_.fs->node(nid);
            const char* err = nullptr;
            if (acct_ == AcctMode::PICK_VIDEO) {
                vsrc_.release();
                if (!vsrc_.open(*env_.fs, nid, 99100) || (vsrc_.kind != media::Kind::MP4 && vsrc_.kind != media::Kind::GVQ)) {
                    vsrc_.release();
                    if (env_.desk) env_.desk->notify("Conta", "Não foi possível abrir o vídeo (MP4 H.264 ou GVQ).", Tone::ERR);
                    return;
                }
                src_node_ = nid;
                vid_start_s_ = 0;
                vid_dur_s_ = 3;
                vid_fps_ = 10;
                if (!load_video_preview_frame()) {
                    vsrc_.release();
                    if (env_.desk) env_.desk->notify("Conta", "Vídeo sem quadros decodificáveis.", Tone::ERR);
                    return;
                }
                acct_ = AcctMode::VIDEO_GIF;
                zoom_ = 100;
                crop_cx_ = src_.w / 2; crop_cy_ = src_.h / 2;
                clamp_crop();
                return;
            }
            src_.release();
            if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), src_, &err) || src_.w < 16 || src_.h < 16) {
                src_.release();
                if (env_.desk) env_.desk->notify("Conta", err ? err : "Imagem pequena demais (mínimo 16 × 16)", Tone::ERR);
                return;
            }
            src_node_ = nid;
            src_is_gif_ = n.size_bytes >= 6 && (memcmp(n.content, "GIF89a", 6) == 0 || memcmp(n.content, "GIF87a", 6) == 0);
            acct_ = AcctMode::CROP;
            zoom_ = 100;
            crop_cx_ = src_.w / 2; crop_cy_ = src_.h / 2;
            clamp_crop();
        } else if (acct_ == AcctMode::CROP || acct_ == AcctMode::VIDEO_GIF) {
            int32_t step = kstd::max_i32(1, crop_side() / 10);
            switch (ctrl) {
                case 310: zoom_ = 100 + Ui::slider_value(zoom_rect_, mx, false, pct_) * 300 / 1000; break;
                case 311: crop_cx_ -= step; break;
                case 312: crop_cx_ += step; break;
                case 313: crop_cy_ -= step; break;
                case 314: crop_cy_ += step; break;
                case 315: zoom_ = kstd::max_i32(100, zoom_ - 25); break;
                case 316: zoom_ = kstd::min_i32(400, zoom_ + 25); break;
                case 340:
                    if (vid_start_s_ > 0) {
                        if (load_video_preview_frame(vid_start_s_ - 1)) clamp_crop();
                        else if (env_.desk) env_.desk->notify("Conta", "Não foi possível carregar o quadro anterior", Tone::WARN);
                    }
                    break;
                case 341: {
                    int max_s = vsrc_.fps() > 0.5 ? static_cast<int>(vsrc_.frames / vsrc_.fps()) - 1 : 0;
                    if (vid_start_s_ < max_s) {
                        if (load_video_preview_frame(vid_start_s_ + 1)) clamp_crop();
                        else if (env_.desk) env_.desk->notify("Conta", "Não foi possível carregar o próximo quadro", Tone::WARN);
                    }
                    break;
                }
                case 342: vid_dur_s_ = kstd::max_i32(1, vid_dur_s_ - 1); break;
                case 343: vid_dur_s_ = kstd::min_i32(5, vid_dur_s_ + 1); break;
                case 344: vid_fps_ = 8; break;
                case 345: vid_fps_ = 10; break;
                case 346: vid_fps_ = 12; break;
                case 347: vid_fps_ = 15; break;
                case 320: {                                           // salvar foto / GIF / converter video
                    if (acct_ == AcctMode::VIDEO_GIF) {
                        bool ok = encode_video_source_to_profile(vsrc_, vid_start_s_, vid_dur_s_, vid_fps_, UserProfile::ANIM_SIZE, crop_cx_, crop_cy_, crop_side());
                        if (env_.desk) {
                            char msg[96] = "";
                            if (ok) {
                                kstd::strcpy_safe(msg, "GIF criado (", sizeof(msg));
                                kstd::cat_u64(msg, static_cast<uint64_t>(up.frame_count()), sizeof(msg));
                                kstd::strcat_safe(msg, " quadros, ", sizeof(msg));
                                kstd::cat_u64(msg, static_cast<uint64_t>(up.gif_size_bytes() / 1024), sizeof(msg));
                                kstd::strcat_safe(msg, " KiB) e aplicado na tela de bloqueio!", sizeof(msg));
                            } else {
                                kstd::strcpy_safe(msg, "Falha ao converter vídeo em GIF", sizeof(msg));
                            }
                            env_.desk->notify("Conta · Vídeo → GIF", msg, ok ? Tone::OK : Tone::ERR);
                        }
                        close_editor();
                        return;
                    }
                    if (src_is_gif_ && env_.fs->is_valid(src_node_)) {
                        const OmniNode& n = env_.fs->node(src_node_);
                        bool ok = up.set_gif(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), crop_cx_, crop_cy_, crop_side())
                                  && up.save(*env_.fs, env_.info);
                        if (env_.desk) env_.desk->notify("Conta", ok ? "GIF animado aplicado ao perfil e tela de bloqueio" : "Não foi possível gravar o GIF", ok ? Tone::OK : Tone::ERR);
                        close_editor();
                        return;
                    }
                    uint32_t* out = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * UserProfile::SIZE * UserProfile::SIZE));
                    if (!out) { if (env_.desk) env_.desk->notify("Conta", "Memória insuficiente", Tone::ERR); return; }
                    UserProfile::crop_square(src_, crop_cx_, crop_cy_, crop_side(), out);
                    bool ok = up.set_photo(out) && up.save(*env_.fs, env_.info);
                    kfree(out);
                    if (env_.desk) env_.desk->notify("Conta", ok ? "Foto de perfil atualizada" : "Não foi possível gravar a foto", ok ? Tone::OK : Tone::ERR);
                    close_editor();
                    return;
                }
                case 330:                                             // arrastar o recorte
                    if (!dragging_) { dragging_ = true; drag_mx_ = mx; drag_my_ = my; drag_cx_ = crop_cx_; drag_cy_ = crop_cy_; }
                    else drag_to(mx, my);
                    break;
                default: break;
            }
            zoom_ = kstd::clamp_i32(zoom_, 100, 400);
            clamp_crop();
        }
    }

    void page_account(Ui& ui) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        UserProfile& up = user_profile();
        if (acct_ == AcctMode::VIEW) {
            Rect card = {cx_, cy_, cw_, ui.px(120)};
            ui.card(card, ui.px(8));
            Rect av = {card.x + ui.px(20), card.y + ui.px(16), ui.px(88), ui.px(88)};
            draw_avatar(g, av, t.accent, ui.font(Font{30, Weight::SEMIBOLD, false}));
            g.text(av.right() + ui.px(20), card.y + ui.px(26), up.name, t.text, ui.font(Type::title), card.w - ui.px(140));
            char sub[112];
            if (up.is_animated()) {
                kstd::strcpy_safe(sub, "GIF animado ativo · ", sizeof(sub));
                kstd::cat_u64(sub, static_cast<uint64_t>(up.frame_count()), sizeof(sub));
                kstd::strcat_safe(sub, " quadros · ", sizeof(sub));
                kstd::cat_u64(sub, static_cast<uint64_t>(up.gif_size_bytes() / 1024), sizeof(sub));
                kstd::strcat_safe(sub, " KiB (tela de bloqueio + perfil)", sizeof(sub));
            } else {
                kstd::strcpy_safe(sub, up.has_photo() ? "Conta local · administrador · com foto" : "Conta local · administrador · sem foto (iniciais)", sizeof(sub));
            }
            g.text(av.right() + ui.px(20), card.y + ui.px(60), sub, t.text3, ui.font(Type::caption), card.w - ui.px(140));
            cy_ += card.h + ui.px(12);

            Rect r = row(ui, "Foto ou GIF de perfil", "Tela de bloqueio, Iniciar e Configurações", gfont::ICON_IMAGE);
            ui.button({r.right() - ui.px(292), r.y + (r.h - ui.px(32)) / 2, ui.px(164), ui.px(32)}, "Escolher foto/GIF…", Hit::APP, app_ctrl(WIN_SETTINGS, 300), Ui::Btn::PRIMARY, gfont::ICON_IMAGE);
            ui.button({r.right() - ui.px(118), r.y + (r.h - ui.px(32)) / 2, ui.px(102), ui.px(32)}, "Remover", Hit::APP, app_ctrl(WIN_SETTINGS, 301), Ui::Btn::SECONDARY, 0xFFFF, up.has_photo());

            r = row(ui, "Transformar vídeo em GIF", "Converte MP4 (H.264) ou GVQ (até 48 MiB) em GIF animado de perfil", gfont::ICON_FILM);
            ui.button({r.right() - ui.px(200), r.y + (r.h - ui.px(32)) / 2, ui.px(180), ui.px(32)}, "Escolher vídeo…", Hit::APP, app_ctrl(WIN_SETTINGS, 303), Ui::Btn::PRIMARY, gfont::ICON_FILM);

            g.text(cx_, cy_ + ui.px(4), "Salvo em /disco/usuario/foto.gif (animado) ou foto.bmp (estático), com limite de arquivo de até 48 MiB.", t.text3, ui.font(Type::caption), cw_);
            cy_ += ui.px(28);
            return;
        }
        // Escolher/recortar/video: cabecalho leva o Cancelar, sempre visivel.
        cy_ += ui.px(8);
        const char* hdr = "Arraste a imagem, use as setas ou o zoom";
        if (acct_ == AcctMode::PICK) hdr = "Escolha uma imagem ou GIF animado (PNG, JPEG, GIF, BMP, PPM, QOI · até 48 MiB)";
        else if (acct_ == AcctMode::PICK_VIDEO) hdr = "Escolha um vídeo para transformar em GIF de perfil (MP4 H.264 ou GVQ · até 48 MiB)";
        else if (acct_ == AcctMode::VIDEO_GIF) hdr = "Ajuste o recorte, trecho e FPS para converter o vídeo em GIF";
        g.text(cx_, cy_ + ui.px(6), hdr, t.text, ui.font(Type::body_bold), cw_ - ui.px(140));
        ui.button({cx_ + cw_ - ui.px(120), cy_, ui.px(120), ui.px(32)}, "Cancelar", Hit::APP, app_ctrl(WIN_SETTINGS, 302));
        cy_ += ui.px(44);

        if (acct_ == AcctMode::PICK || acct_ == AcctMode::PICK_VIDEO) {
            if (!pics_.size) {
                g.text(cx_, cy_, acct_ == AcctMode::PICK_VIDEO
                    ? "Nenhum vídeo (.mp4, .mov, .m4v, .gvq) em /usuarios/admin nem em /disco."
                    : "Nenhuma imagem ou GIF em /usuarios/admin nem em /disco.", t.text2, ui.font(Type::body));
                cy_ += ui.px(30);
            }
            for (size_t i = 0; i < pics_.size; ++i) {
                const OmniNode& n = env_.fs->node(pics_[i]);
                char p[160];
                env_.fs->build_path(pics_[i], p, sizeof(p));
                Rect it = {cx_, cy_, cw_, ui.px(34)};
                bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + static_cast<int32_t>(i)));
                g.fill_round(it, ui.px(6), hv ? t.hover : t.card);
                g.icon(it.x + ui.px(12), it.y + (it.h - ui.px(16)) / 2, ui.px(16),
                       acct_ == AcctMode::PICK_VIDEO ? gfont::ICON_FILM : gfont::ICON_IMAGE, t.accent);
                g.text(it.x + ui.px(40), g.vcenter(it, ui.font(Type::body)), n.name, t.text, ui.font(Type::body), it.w / 3);
                g.text(it.x + it.w / 3 + ui.px(56), g.vcenter(it, ui.font(Type::caption)), p, t.text3, ui.font(Type::caption), it.w - it.w / 3 - ui.px(66));
                cy_ += ui.px(38);
            }
            cy_ += ui.px(12);
            return;
        }

        // Editor de recorte (foto, GIF ou quadro do video)
        int32_t box = kstd::min_i32(ui.px(340), kstd::min_i32(cw_ - ui.px(250), cbot_ - cy_ - ui.px(16)));
        box = kstd::max_i32(box, ui.px(140));
        Rect area = {cx_, cy_, box, box};
        g.fill_round(area, ui.px(8), t.dark ? rgba(0, 0, 0, 120) : rgba(0, 0, 0, 30));
        int32_t iw = src_.w >= src_.h ? box : static_cast<int32_t>(static_cast<int64_t>(box) * src_.w / src_.h);
        int32_t ih = src_.h >= src_.w ? box : static_cast<int32_t>(static_cast<int64_t>(box) * src_.h / src_.w);
        img_rect_ = {area.x + (box - iw) / 2, area.y + (box - ih) / 2, iw, ih};
        g.blit_scaled(img_rect_, src_.px, src_.w, src_.h, src_.w, src_.has_alpha);
        int32_t side = crop_side();
        int32_t sx = img_rect_.x + static_cast<int32_t>(static_cast<int64_t>(crop_cx_ - side / 2) * iw / src_.w);
        int32_t sy = img_rect_.y + static_cast<int32_t>(static_cast<int64_t>(crop_cy_ - side / 2) * ih / src_.h);
        int32_t ss = static_cast<int32_t>(static_cast<int64_t>(side) * iw / src_.w);
        crop_box_ = {sx, sy, ss, ss};
        Color shade = rgba(0, 0, 0, 140);
        g.fill_rect(img_rect_.x, img_rect_.y, img_rect_.w, kstd::max_i32(0, sy - img_rect_.y), shade);
        g.fill_rect(img_rect_.x, crop_box_.bottom(), img_rect_.w, kstd::max_i32(0, img_rect_.bottom() - crop_box_.bottom()), shade);
        g.fill_rect(img_rect_.x, sy, kstd::max_i32(0, sx - img_rect_.x), ss, shade);
        g.fill_rect(crop_box_.right(), sy, kstd::max_i32(0, img_rect_.right() - crop_box_.right()), ss, shade);
        g.stroke_round(crop_box_, ss / 2, rgba(255, 255, 255, 230));
        g.stroke_round(crop_box_, ui.px(2), rgba(255, 255, 255, 90));
        ui.hot(img_rect_, Hit::APP, app_ctrl(WIN_SETTINGS, 330));

        // Coluna da direita: pre-visualizacao, setas, zoom, controles de video e salvar
        int32_t px0 = area.right() + ui.px(24);
        int32_t colw = kstd::max_i32(ui.px(180), cx_ + cw_ - px0);
        if (!preview_) preview_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * UserProfile::SIZE * UserProfile::SIZE));
        if (preview_ && (preview_key_[0] != crop_cx_ || preview_key_[1] != crop_cy_ || preview_key_[2] != side)) {
            UserProfile::crop_square(src_, crop_cx_, crop_cy_, side, preview_);
            preview_key_[0] = crop_cx_; preview_key_[1] = crop_cy_; preview_key_[2] = side;
        }
        g.text(px0, cy_, src_is_gif_ ? "Pré-visualização (GIF animado)" : (acct_ == AcctMode::VIDEO_GIF ? "Pré-visualização (Vídeo → GIF)" : "Pré-visualização"),
               t.text2, ui.font(Type::caption));
        if (preview_) {
            draw_preview(g, {px0, cy_ + ui.px(22), ui.px(88), ui.px(88)});
            draw_preview(g, {px0 + ui.px(102), cy_ + ui.px(22 + 44), ui.px(44), ui.px(44)});
        }
        int32_t by = cy_ + ui.px(122);
        int32_t bs = ui.px(32);
        ui.icon_button({px0, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_SETTINGS, 311));
        ui.icon_button({px0 + bs + ui.px(4), by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_SETTINGS, 312));
        ui.icon_button({px0 + 2 * (bs + ui.px(4)), by, bs, bs}, gfont::ICON_CHEV_UP, Hit::APP, app_ctrl(WIN_SETTINGS, 313));
        ui.icon_button({px0 + 3 * (bs + ui.px(4)), by, bs, bs}, gfont::ICON_CHEV_DOWN, Hit::APP, app_ctrl(WIN_SETTINGS, 314));

        int32_t zy = by + bs + ui.px(10);
        char z[24] = "Zoom ";
        kstd::cat_u64(z, static_cast<uint64_t>(zoom_), sizeof(z));
        kstd::strcat_safe(z, "%", sizeof(z));
        g.text(px0, zy, z, t.text2, ui.font(Type::caption));
        ui.icon_button({px0, zy + ui.px(18), bs, bs}, gfont::ICON_MINIMIZE, Hit::APP, app_ctrl(WIN_SETTINGS, 315));
        zoom_rect_ = {px0 + bs + ui.px(8), zy + ui.px(23), kstd::min_i32(ui.px(200), colw - 2 * bs - ui.px(16)), ui.px(22)};
        ui.slider(zoom_rect_, (zoom_ - 100) * 1000 / 300, Hit::APP, app_ctrl(WIN_SETTINGS, 310));
        ui.icon_button({zoom_rect_.right() + ui.px(8), zy + ui.px(18), bs, bs}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_SETTINGS, 316));

        int32_t sy_btn = zy + ui.px(60);
        if (acct_ == AcctMode::VIDEO_GIF) {
            char vinfo[64] = "Início ";
            kstd::cat_u64(vinfo, static_cast<uint64_t>(vid_start_s_), sizeof(vinfo));
            kstd::strcat_safe(vinfo, "s · Duração ", sizeof(vinfo));
            kstd::cat_u64(vinfo, static_cast<uint64_t>(vid_dur_s_), sizeof(vinfo));
            kstd::strcat_safe(vinfo, "s", sizeof(vinfo));
            g.text(px0, sy_btn, vinfo, t.text2, ui.font(Type::caption));
            sy_btn += ui.px(20);
            ui.button({px0, sy_btn, ui.px(52), ui.px(28)}, "-1s", Hit::APP, app_ctrl(WIN_SETTINGS, 340));
            ui.button({px0 + ui.px(56), sy_btn, ui.px(52), ui.px(28)}, "+1s", Hit::APP, app_ctrl(WIN_SETTINGS, 341));
            ui.button({px0 + ui.px(116), sy_btn, ui.px(52), ui.px(28)}, "Dur−", Hit::APP, app_ctrl(WIN_SETTINGS, 342));
            ui.button({px0 + ui.px(172), sy_btn, ui.px(52), ui.px(28)}, "Dur+", Hit::APP, app_ctrl(WIN_SETTINGS, 343));
            sy_btn += ui.px(36);
            static constexpr int FPSV[4] = {8, 10, 12, 15};
            static constexpr const char* FPSL[4] = {"8 FPS", "10 FPS", "12 FPS", "15 FPS"};
            for (int i = 0; i < 4; ++i) {
                ui.button({px0 + i * ui.px(58), sy_btn, ui.px(54), ui.px(26)}, FPSL[i], Hit::APP, app_ctrl(WIN_SETTINGS, 344 + i),
                          vid_fps_ == FPSV[i] ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            }
            sy_btn += ui.px(38);
        }
        const char* save_lbl = acct_ == AcctMode::VIDEO_GIF ? "Converter para GIF" : (src_is_gif_ ? "Salvar GIF" : "Salvar foto");
        ui.button({px0, sy_btn, ui.px(180), ui.px(34)}, save_lbl, Hit::APP, app_ctrl(WIN_SETTINGS, 320), Ui::Btn::PRIMARY, gfont::ICON_CHECK);
        cy_ += kstd::max_i32(box, sy_btn - cy_ + ui.px(42)) + ui.px(16);
    }

    // ---------------------------------------------------------------- Dispositivos e Drivers (v1.4)
    void drivers_click(int32_t ctrl) {
        drvmgr::Manager& dm = drvmgr::manager();
        if (ctrl == 600) {
            bool started = dm.start_sync(true);
            if (env_.desk) {
                env_.desk->apply_appearance();
                env_.desk->notify("Dispositivos e Drivers", started ? "Buscando e instalando drivers compatíveis…" : dm.status(), started ? Tone::NORMAL : Tone::OK);
            }
        } else if (ctrl == 601) {
            dm.apply_local_optimizations(true);
            if (env_.desk) {
                env_.desk->apply_appearance();
                env_.desk->notify("Otimização", dm.optimization().profile_name, Tone::OK);
            }
        } else if (ctrl >= 610 && ctrl < 610 + static_cast<int32_t>(drvmgr::MAX_PKGS)) {
            size_t idx = static_cast<size_t>(ctrl - 610);
            if (dm.install_package(idx) && env_.desk)
                env_.desk->notify("Drivers", "Baixando pacote de driver…");
        }
    }

    void page_drivers(Ui& ui) {
        drvmgr::Manager& dm = drvmgr::manager();
        const hw::Inventory& inv = hw::inventory();
        const drvmgr::OptSummary& opt = dm.optimization();
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;

        // Cartao de resumo e acoes automaticas
        Rect card = {cx_, cy_, cw_, ui.px(116)};
        ui.card(card, ui.px(8));
        g.icon(card.x + ui.px(18), card.y + ui.px(18), ui.px(28), gfont::ICON_CHIP, t.accent);
        g.text(card.x + ui.px(56), card.y + ui.px(14), opt.profile_name, t.text, ui.font(Type::subtitle), card.w - ui.px(74));
        g.text(card.x + ui.px(56), card.y + ui.px(42), opt.details, t.text2, ui.font(Type::caption), card.w - ui.px(74));
        g.text(card.x + ui.px(56), card.y + ui.px(60), dm.status(), dm.busy() ? t.accent_text : t.text3, ui.font(Type::caption), card.w - ui.px(74));
        ui.button({card.x + ui.px(56), card.y + ui.px(80), ui.px(230), ui.px(28)},
                  dm.busy() ? "Sincronizando…" : "Detectar, Baixar e Otimizar",
                  Hit::APP, app_ctrl(WIN_SETTINGS, 600), Ui::Btn::PRIMARY, gfont::ICON_REFRESH, !dm.busy());
        ui.button({card.x + ui.px(294), card.y + ui.px(80), ui.px(150), ui.px(28)},
                  "Otimizar local", Hit::APP, app_ctrl(WIN_SETTINGS, 601), Ui::Btn::SECONDARY, gfont::ICON_STAR);
        cy_ += card.h + ui.px(12);

        header(ui, "Categoria e plataforma detectadas");
        kv(ui, "Dispositivo", hw::form_name(inv.form_factor()));
        kv(ui, "SoC / Plataforma", inv.soc_info().family[0] ? inv.soc_info().family : env_.info->cpu_vendor);
        kv(ui, "Repositório", dm.repo_url());

        // Pacotes online compativeis (.gdrv)
        if (dm.pkg_count() > 0) {
            header(ui, "Pacotes de drivers e otimização (.gdrv)");
            for (size_t i = 0; i < dm.pkg_count(); ++i) {
                const drvmgr::Package& pk = dm.pkg(i);
                if (pk.state == drvmgr::PkgState::INCOMPATIBLE) continue;
                char desc[128];
                kstd::strcpy_safe(desc, pk.hw_id, sizeof(desc));
                kstd::strcat_safe(desc, " · v", sizeof(desc));
                kstd::strcat_safe(desc, pk.version, sizeof(desc));
                if (pk.state == drvmgr::PkgState::INSTALLED) {
                    kstd::strcat_safe(desc, " · SHA-256 verificado", sizeof(desc));
                    if (!pk.persistent && pk.err[0]) { kstd::strcat_safe(desc, " · ", sizeof(desc)); kstd::strcat_safe(desc, pk.err, sizeof(desc)); }
                } else if (pk.state == drvmgr::PkgState::FAILED && pk.err[0]) { kstd::strcat_safe(desc, " · ", sizeof(desc)); kstd::strcat_safe(desc, pk.err, sizeof(desc)); }
                Rect r = row(ui, pk.name, desc, gfont::ICON_PACKAGE, ui.px(58));
                const char* bl = pk.state == drvmgr::PkgState::INSTALLED ? "Instalado" : (pk.state == drvmgr::PkgState::DOWNLOADING ? "Baixando…" : "Instalar");
                ui.button({r.right() - ui.px(124), r.y + (r.h - ui.px(28)) / 2, ui.px(108), ui.px(28)}, bl,
                          Hit::APP, app_ctrl(WIN_SETTINGS, 610 + static_cast<int32_t>(i)),
                          pk.state == drvmgr::PkgState::INSTALLED ? Ui::Btn::SUBTLE : Ui::Btn::PRIMARY, 0xFFFF,
                          pk.state == drvmgr::PkgState::AVAILABLE || pk.state == drvmgr::PkgState::FAILED);
            }
        }

        header(ui, "Hardware real detectado");
        for (size_t i = 0; i < inv.count(); ++i) {
            const hw::DeviceEntry& d = inv.at(i);
            char val[112];
            kstd::strcpy_safe(val, d.driver, sizeof(val));
            kstd::strcat_safe(val, " · ", sizeof(val));
            kstd::strcat_safe(val, hw::state_name(d.state), sizeof(val));
            if (d.hw_id[0]) { kstd::strcat_safe(val, " [", sizeof(val)); kstd::strcat_safe(val, d.hw_id, sizeof(val)); kstd::strcat_safe(val, "]", sizeof(val)); }
            kv(ui, d.name, val);
        }
    }

    // Pre-visualizacao redonda do recorte (mesma mascara do avatar do sistema).
    void draw_preview(Compositor& g, Rect r) {
        int32_t n = r.w;
        uint32_t* c = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(n) * static_cast<size_t>(n)));
        if (!c) return;
        int64_t r2 = static_cast<int64_t>(n) * n * 16;
        for (int32_t y = 0; y < n; ++y)
            for (int32_t x = 0; x < n; ++x) {
                int cover = 0;
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        int64_t dx = static_cast<int64_t>(x) * 8 + sx * 2 + 1 - static_cast<int64_t>(n) * 4;
                        int64_t dy = static_cast<int64_t>(y) * 8 + sy * 2 + 1 - static_cast<int64_t>(n) * 4;
                        if (dx * dx + dy * dy <= r2) ++cover;
                    }
                uint32_t p = preview_[(y * UserProfile::SIZE / n) * UserProfile::SIZE + x * UserProfile::SIZE / n];
                c[static_cast<size_t>(y) * static_cast<size_t>(n) + static_cast<size_t>(x)] = (static_cast<uint32_t>(cover * 255 / 16) << 24) | (p & 0xFFFFFF);
            }
        g.blit_scaled(r, c, n, n, n, true);
        kfree(c);
    }

    // cartao de configuracao com titulo, descricao e area de controle a direita
    Rect row(Ui& ui, const char* title, const char* desc, uint16_t icon, int32_t h = 0) {
        if (h <= 0) h = ui.px(68);
        Rect r = {cx_, cy_, cw_, h};
        ui.card(r, ui.px(8));
        ui.g->icon(r.x + ui.px(18), r.y + (kstd::min_i32(h, ui.px(68)) - ui.px(22)) / 2, ui.px(22), icon, ui.t->text);
        int32_t ty = r.y + (kstd::min_i32(h, ui.px(68)) - ui.px(36)) / 2;
        ui.g->text(r.x + ui.px(58), ty, title, ui.t->text, ui.font(Type::body_med), r.w / 2);
        if (desc) ui.g->text(r.x + ui.px(58), ty + ui.px(20), desc, ui.t->text3, ui.font(Type::caption), r.w / 2);
        cy_ += h + ui.px(6);
        return r;
    }
    void toggle_row(Ui& ui, const char* title, const char* desc, uint16_t icon, bool on, int32_t ctrl) {
        Rect r = row(ui, title, desc, icon);
        Rect tg = {r.right() - ui.px(70), r.y + (r.h - ui.px(22)) / 2, ui.px(50), ui.px(22)};
        ui.g->text_right(tg.x - ui.px(10), ui.g->vcenter(tg, ui.font(Type::body)), on ? "Ligado" : "Desligado", ui.t->text2, ui.font(Type::body));
        ui.toggle(tg, on, Hit::APP, app_ctrl(WIN_SETTINGS, ctrl), title);
    }
    void header(Ui& ui, const char* s) { cy_ += ui.px(8); ui.g->text(cx_, cy_, s, ui.t->text, ui.font(Type::body_bold)); cy_ += ui.px(28); }
    void kv(Ui& ui, const char* k, const char* v) {
        Rect r = {cx_, cy_, cw_, ui.px(40)};
        ui.g->fill_rect(r, ui.t->card);
        ui.g->hline(r.x + ui.px(16), r.right() - ui.px(16), r.bottom() - 1, ui.t->divider);
        ui.g->text(r.x + ui.px(18), ui.g->vcenter(r, ui.font(Type::body)), k, ui.t->text2, ui.font(Type::body), cw_ / 3);
        ui.g->text(r.x + cw_ / 3 + ui.px(10), ui.g->vcenter(r, ui.font(Type::body)), v, ui.t->text, ui.font(Type::body), cw_ * 2 / 3 - ui.px(30));
        cy_ += ui.px(40);
    }

    void page_personalize(Ui& ui) {
        Settings& s = *env_.settings;
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        // pre-visualizacao
        Rect pv = {cx_, cy_, kstd::min_i32(cw_, ui.px(420)), ui.px(170)};
        if (const uint32_t* wp = g.wallpaper_pixels()) g.blit_scaled(pv, wp, static_cast<int32_t>(g.width()), static_cast<int32_t>(g.height()), static_cast<int32_t>(g.width()));
        Rect mini = {pv.x + pv.w / 6, pv.y + pv.h / 5, pv.w * 2 / 3, pv.h * 3 / 5};
        g.shadow(mini, ui.px(6), ui.px(10), 90, ui.px(3));
        g.fill_round(mini, ui.px(6), t.window);
        g.fill_round({mini.x, mini.y, mini.w, ui.px(16)}, ui.px(6), t.window_alt, corner::TOP);
        g.fill_round({mini.x + ui.px(12), mini.y + ui.px(28), mini.w / 3, ui.px(10)}, ui.px(3), t.accent);
        g.fill_round({mini.x + ui.px(12), mini.y + ui.px(46), mini.w / 2, ui.px(6)}, ui.px(3), t.text3);
        g.fill_round({mini.x + ui.px(12), mini.y + ui.px(58), mini.w / 3, ui.px(6)}, ui.px(3), t.text3);
        g.stroke_round(pv, ui.px(8), t.border_strong);
        cy_ += pv.h + ui.px(16);
        // tema
        Rect r = row(ui, "Modo de cor", "Escuro ou claro, para todo o sistema", gfont::ICON_MOON);
        static constexpr const char* TH[2] = {"Escuro", "Claro"};
        Rect seg = {r.right() - ui.px(220), r.y + (r.h - ui.px(32)) / 2, ui.px(200), ui.px(32)};
        for (int i = 0; i < 2; ++i) {
            Rect c = {seg.x + i * seg.w / 2, seg.y, seg.w / 2 - ui.px(4), seg.h};
            ui.button(c, TH[i], Hit::APP, app_ctrl(WIN_SETTINGS, 100 + i), s.theme == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        // destaque
        r = row(ui, "Cor de destaque", Accents::NAMES[s.accent % 8], gfont::ICON_PALETTE);
        int32_t dot = ui.px(24);
        for (int i = 0; i < 8; ++i) {
            Rect d = {r.right() - ui.px(20) - (8 - i) * (dot + ui.px(10)), r.y + (r.h - dot) / 2, dot, dot};
            bool hv = ui.hot(d.inset(-ui.px(3)), Hit::APP, app_ctrl(WIN_SETTINGS, 200 + i));
            g.fill_circle(d.x + dot * 0.5f, d.y + dot * 0.5f, dot * 0.5f, Accents::LIST[i]);
            if (s.accent == i) g.icon(d.x + ui.px(5), d.y + ui.px(5), dot - ui.px(10), gfont::ICON_CHECK, rgba(255, 255, 255), Weight::BOLD);
            if (hv) g.stroke_circle(d.x + dot * 0.5f, d.y + dot * 0.5f, dot * 0.5f + ui.px(3), 1.5f, t.text2);
        }
        // papel de parede
        r = row(ui, "Papel de parede", wallpaper::NAMES[s.wallpaper % 6], gfont::ICON_IMAGE, ui.px(132));
        static constexpr Color WP[6][2] = {{{20, 30, 90, 255}, {80, 140, 255, 255}}, {{40, 20, 80, 255}, {200, 120, 255, 255}}, {{214, 112, 86, 255}, {60, 24, 60, 255}},
                                           {{8, 40, 74, 255}, {60, 160, 220, 255}}, {{58, 60, 66, 255}, {16, 16, 19, 255}}, {{255, 210, 200, 255}, {196, 214, 255, 255}}};
        int32_t tw = kstd::min_i32(ui.px(96), (r.w - ui.px(80)) / 6 - ui.px(8)), th = tw * 9 / 16;
        for (int i = 0; i < 6; ++i) {
            Rect c = {r.x + ui.px(58) + i * (tw + ui.px(10)), r.y + ui.px(64), tw, th};
            bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_SETTINGS, 210 + i));
            g.fill_round_vgradient(c, ui.px(6), WP[i][0], WP[i][1]);
            if (s.wallpaper == i) g.stroke_round(c.inset(-ui.px(3)), ui.px(8), t.accent, 2.5f);
            else if (hv) g.stroke_round(c.inset(-ui.px(2)), ui.px(7), t.text2, 1.5f);
        }
        // escala
        r = row(ui, "Escala da interface", "Tamanho de textos, ícones e janelas", gfont::ICON_FULLSCREEN);
        static constexpr const char* SC[5] = {"Auto", "100%", "125%", "150%", "200%"};
        int32_t bw = ui.px(62);
        for (int i = 0; i < 5; ++i) {
            Rect c = {r.right() - ui.px(20) - (5 - i) * (bw + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, bw, ui.px(30)};
            const bool ok = i == 0 || !env_.desk || i <= env_.desk->max_ui_scale();
            ui.button(c, SC[i], Hit::APP, app_ctrl(WIN_SETTINGS, 110 + i), s.ui_scale == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, 0xFFFF, ok);
        }
        // rotacao da tela
        r = row(ui, "Rotação da tela", "Retrato ou paisagem; a entrada (mouse e toque) gira junto", gfont::ICON_FULLSCREEN);
        static constexpr const char* RT[4] = {"0°", "90°", "180°", "270°"};
        int32_t rb = ui.px(56);
        int cur_rot = env_.desk ? env_.desk->screen_rotation() : 0;
        for (int i = 0; i < 4; ++i) {
            Rect c = {r.right() - ui.px(20) - (4 - i) * (rb + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, rb, ui.px(30)};
            ui.button(c, RT[i], Hit::APP, app_ctrl(WIN_SETTINGS, 190 + i), cur_rot == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        // fonte do sistema
        r = row(ui, "Fonte do sistema", s.ui_font == 0 ? "Inter e JetBrains Mono — Open Font License" : "GiraSans e GiraMono — desenho autoral do GiraOS", gfont::ICON_NOTE);
        static constexpr const char* FN[2] = {"Inter", "GiraSans"};
        int32_t fw = ui.px(104);
        for (int i = 0; i < 2; ++i) {
            Rect c = {r.right() - ui.px(20) - (2 - i) * (fw + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, fw, ui.px(30)};
            ui.button(c, FN[i], Hit::APP, app_ctrl(WIN_SETTINGS, 116 + i), s.ui_font == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        header(ui, "Efeitos");
        toggle_row(ui, "Superfície translúcida", "Barras e menus translúcidos com desfoque suave", gfont::ICON_SNAP, s.transparency, 120);
        toggle_row(ui, "Animações", "Abrir, fechar e minimizar janelas", gfont::ICON_STAR, s.animations, 121);
        save_row(ui);
    }

    void save_row(Ui& ui) {
        cy_ += ui.px(8);
        Rect r = row(ui, "Manter estas configurações", "Salva suas preferências para os próximos reinícios", gfont::ICON_SAVE);
        ui.button({r.right() - ui.px(140), r.y + (r.h - ui.px(32)) / 2, ui.px(120), ui.px(32)}, "Salvar", Hit::APP, app_ctrl(WIN_SETTINGS, 150), Ui::Btn::PRIMARY);
    }

    void page_system(Ui& ui) {
        const BootInfo& bi = *env_.info;
        char v[128];
        header(ui, "Dispositivo");
        kv(ui, "Categoria", hw::form_name(hw::inventory().form_factor()));
        kv(ui, "Processador", bi.cpu_vendor);
        kv(ui, "Arquitetura", hal::arch_name());
        kv(ui, "Recursos da CPU", hal::cpu_features());
        v[0] = 0; kstd::cat_u64(v, bi.total_ram_bytes >> 20, sizeof(v)); kstd::strcat_safe(v, " MiB instalados · ", sizeof(v)); kstd::cat_u64(v, bi.usable_ram_bytes >> 20, sizeof(v)); kstd::strcat_safe(v, " MiB livres no boot", sizeof(v));
        kv(ui, "Memória", v);
        v[0] = 0; kstd::cat_u64(v, bi.fb.width, sizeof(v)); kstd::strcat_safe(v, "×", sizeof(v)); kstd::cat_u64(v, bi.fb.height, sizeof(v)); kstd::strcat_safe(v, " · ", sizeof(v)); kstd::cat_u64(v, bi.gop_mode_count, sizeof(v)); kstd::strcat_safe(v, " modos GOP", sizeof(v));
        kv(ui, "Tela", v);
        kstd::strcpy_safe(v, hal::boot_mode_name(), sizeof(v)); kstd::strcat_safe(v, " — ", sizeof(v)); kstd::strcat_safe(v, boot_mode_reason_str(bi.boot_mode_reason), sizeof(v));
        kv(ui, "Modo de operação", v);
        kv(ui, "Firmware", bi.firmware_vendor);
        save_row(ui);
    }

    void page_input(Ui& ui) {
        Settings& s = *env_.settings;
        Rect r = row(ui, "Formato do teclado", s.kb_layout == 1 ? "Inglês (US internacional)" : "Português (ABNT2 — Brasil)", gfont::ICON_KEYBOARD);
        static constexpr const char* KB[2] = {"ABNT2", "US"};
        for (int i = 0; i < 2; ++i) {
            Rect c = {r.right() - ui.px(20) - (2 - i) * ui.px(90), r.y + (r.h - ui.px(32)) / 2, ui.px(84), ui.px(32)};
            ui.button(c, KB[i], Hit::APP, app_ctrl(WIN_SETTINGS, 130 + i), s.kb_layout == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        r = row(ui, "Velocidade do ponteiro", "Multiplicador do movimento do mouse", gfont::ICON_CHEV_RIGHT);
        mouse_rect_ = {r.right() - ui.px(260), r.y + (r.h - ui.px(24)) / 2, ui.px(240), ui.px(24)};
        ui.slider(mouse_rect_, (s.mouse_speed - 1) * 1000 / 9, Hit::APP, app_ctrl(WIN_SETTINGS, 181), gfont::ICON_CHEV_RIGHT);
        header(ui, "Dispositivos de entrada");
        kv(ui, "Barramento", hal::hw_bus_info());
        kv(ui, "Mouse", hal::has_mouse() ? "detectado" : "não detectado (use teclado)");
        save_row(ui);
    }

    void page_network(Ui& ui) {
        net::Stack& n = net::stack();
        char v[96];
        Rect r = row(ui, n.up() ? "Conectado" : "Sem conexão", n.nic_name(), gfont::ICON_NETWORK);
        ui.button({r.right() - ui.px(170), r.y + (r.h - ui.px(32)) / 2, ui.px(150), ui.px(32)}, "Renovar DHCP", Hit::APP, app_ctrl(WIN_SETTINGS, 160), Ui::Btn::SECONDARY, gfont::ICON_REFRESH);
        // Entrada unica para as telas dedicadas em tela cheia (mesmo alvo do painel de conectividade)
        Rect rw = row(ui, "Wi-Fi", "Redes, senha e redes salvas em tela cheia", gfont::ICON_WIFI);
        ui.button({rw.right() - ui.px(190), rw.y + (rw.h - ui.px(32)) / 2, ui.px(170), ui.px(32)}, "Abrir Wi-Fi", Hit::APP, app_ctrl(WIN_SETTINGS, 161), Ui::Btn::PRIMARY, gfont::ICON_WIFI);
        Rect rb = row(ui, "Bluetooth", "Dispositivos pareados e próximos em tela cheia", gfont::ICON_BLUETOOTH);
        ui.button({rb.right() - ui.px(190), rb.y + (rb.h - ui.px(32)) / 2, ui.px(170), ui.px(32)}, "Abrir Bluetooth", Hit::APP, app_ctrl(WIN_SETTINGS, 162), Ui::Btn::PRIMARY, gfont::ICON_BLUETOOTH);
        header(ui, "Propriedades IPv4 e IPv6");
        net::format_ip(n.ip(), v, sizeof(v)); kv(ui, "Endereço IPv4", n.ip() ? v : "—");
        net::format_ip(n.mask(), v, sizeof(v)); kv(ui, "Máscara", n.mask() ? v : "—");
        net::format_ip(n.gateway(), v, sizeof(v)); kv(ui, "Gateway", n.gateway() ? v : "—");
        net::format_ip(n.dns(), v, sizeof(v)); kv(ui, "DNS", n.dns() ? v : "—");
        net::format_ipv6(n.ipv6().link_local(), v, sizeof(v)); kv(ui, "IPv6 link-local", n.has_nic() ? v : "—");
        if (n.ipv6().has_global()) { net::format_ipv6(n.ipv6().global(), v, sizeof(v)); kv(ui, "IPv6 SLAAC", v); }
        net::format_mac(n.mac(), v, sizeof(v)); kv(ui, "MAC", n.has_nic() ? v : "—");
        v[0] = 0; kstd::cat_u64(v, n.stats().rx_frames, sizeof(v)); kstd::strcat_safe(v, " recebidos · ", sizeof(v)); kstd::cat_u64(v, n.stats().tx_frames, sizeof(v)); kstd::strcat_safe(v, " enviados", sizeof(v));
        kv(ui, "Quadros", v);
        cy_ += ui.px(10);
        ui.g->text_wrapped({cx_, cy_, cw_, ui.px(64)}, "A pilha de rede do GiraOS (ARP, IPv4, IPv6/ICMPv6/NDP/SLAAC, ICMP, UDP, TCP, DHCP, DNS, HTTP até 48 MiB e TLS 1.3) suporta virtio-net e Intel Gigabit (GiraNet) no modo nativo e SNP do UEFI no modo firmware.", ui.t->text3, ui.font(Type::caption));
        cy_ += ui.px(64);
    }

    void page_sound(Ui& ui) {
        Settings& s = *env_.settings;
        Rect r = row(ui, "Volume", "Saída principal", gfont::ICON_VOLUME);
        vol_rect_ = {r.right() - ui.px(300), r.y + (r.h - ui.px(24)) / 2, ui.px(280), ui.px(24)};
        ui.slider(vol_rect_, s.volume * 10, Hit::APP, app_ctrl(WIN_SETTINGS, 180), gfont::ICON_VOLUME);
        header(ui, "Dispositivo");
        kv(ui, "Saída", hal::audio_status());
        save_row(ui);
    }

    void page_time(Ui& ui) {
        Settings& s = *env_.settings;
        wallclock::DateTime dt = wallclock::from_epoch(wallclock::boot_epoch(env_.info->boot_time) + static_cast<int64_t>(env_.stats->uptime_sec) + s.tz_offset_min * 60);
        char hm[16], date[96];
        wallclock::format_hms(dt, hm, sizeof(hm), true);
        wallclock::format_date_long(dt, date, sizeof(date));
        Rect big = {cx_, cy_, cw_, ui.px(96)};
        ui.card(big, ui.px(8));
        ui.g->text(big.x + ui.px(20), big.y + ui.px(10), hm, ui.t->text, ui.font(Font{40, Weight::LIGHT, false}));
        ui.g->text(big.x + ui.px(22), big.y + ui.px(64), date, ui.t->text2, ui.font(Type::body));
        cy_ += big.h + ui.px(10);
        char tz[48] = "UTC";
        int32_t m = s.tz_offset_min;
        kstd::strcat_safe(tz, m < 0 ? "−" : "+", sizeof(tz));
        if (m < 0) m = -m;
        kstd::cat_u64_pad(tz, static_cast<uint64_t>(m / 60), 2, sizeof(tz)); kstd::strcat_safe(tz, ":", sizeof(tz)); kstd::cat_u64_pad(tz, static_cast<uint64_t>(m % 60), 2, sizeof(tz));
        if (s.tz_offset_min == -180) kstd::strcat_safe(tz, " (Brasília)", sizeof(tz));
        Rect r = row(ui, "Fuso horário", tz, gfont::ICON_GLOBE);
        ui.button({r.right() - ui.px(250), r.y + (r.h - ui.px(32)) / 2, ui.px(40), ui.px(32)}, "−", Hit::APP, app_ctrl(WIN_SETTINGS, 140));
        ui.button({r.right() - ui.px(204), r.y + (r.h - ui.px(32)) / 2, ui.px(40), ui.px(32)}, "+", Hit::APP, app_ctrl(WIN_SETTINGS, 141));
        ui.button({r.right() - ui.px(156), r.y + (r.h - ui.px(32)) / 2, ui.px(136), ui.px(32)}, "Brasília (−3)", Hit::APP, app_ctrl(WIN_SETTINGS, 142), Ui::Btn::SECONDARY);
        header(ui, "Fonte");
        kv(ui, "Relógio", env_.info->boot_time.valid ? "RTC do firmware (UEFI GetTime) + contador da CPU" : "RTC indisponível");
        save_row(ui);
    }

    void page_storage(Ui& ui) {
        OmniFS& fs = *env_.fs;
        char v[96];
        Rect r = row(ui, "OmniFS (memória · limite 48 MiB/arquivo)", nullptr, gfont::ICON_DISK, ui.px(92));
        uint64_t used = fs.used_bytes();
        uint64_t cap = kheap().capacity();
        v[0] = 0; kstd::cat_u64(v, used >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB em ", sizeof(v)); kstd::cat_u64(v, fs.used_nodes(), sizeof(v)); kstd::strcat_safe(v, " itens", sizeof(v));
        ui.g->text(r.x + ui.px(58), r.y + ui.px(36), v, ui.t->text3, ui.font(Type::caption));
        Rect bar = {r.x + ui.px(58), r.y + ui.px(60), r.w - ui.px(80), ui.px(8)};
        ui.g->fill_round(bar, ui.px(4), ui.t->dark ? rgba(255, 255, 255, 30) : rgba(0, 0, 0, 20));
        int32_t fw = cap ? static_cast<int32_t>(bar.w * kstd::min_u64(used, cap) / cap) : 0;
        if (fw > 0) ui.g->fill_round({bar.x, bar.y, kstd::max_i32(ui.px(8), fw), bar.h}, ui.px(4), ui.t->accent);
        bool can = hal::can_write_boot_volume();
        const bool fw_mode = kstd::streq(hal::boot_mode_name(), "firmware UEFI");
        const char* st = !can ? "Somente leitura (nenhum volume FAT gravável encontrado)"
                       : fw_mode ? "Gravação disponível (modo firmware UEFI)"
                              : "Gravação disponível (FAT32 nativo)";
        r = row(ui, "Volume de boot (/disco)", st, gfont::ICON_SAVE);
        if (can) ui.button({r.right() - ui.px(190), r.y + (r.h - ui.px(32)) / 2, ui.px(170), ui.px(32)}, "Sincronizar /disco", Hit::APP, app_ctrl(WIN_SETTINGS, 170), Ui::Btn::PRIMARY, gfont::ICON_UPLOAD);
        header(ui, "Importado no boot");
        v[0] = 0; kstd::cat_u64(v, env_.info->disk_entry_count, sizeof(v)); kstd::strcat_safe(v, " entradas · ", sizeof(v)); kstd::cat_u64(v, env_.info->disk_total_bytes >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB", sizeof(v));
        kv(ui, "/disco", v);
        kv(ui, "Limite por arquivo", "48 MiB (OmniFS, HTTP/HTTPS, perfil GIF/vídeo e drivers)");
        kv(ui, "Origem", env_.info->data_part_valid ? (env_.info->disk_from_subdir ? "pasta giraos_disk da partição GiraOS Data" : "raiz da partição GiraOS Data")
                         : env_.info->disk_from_subdir ? "pasta giraos_disk do volume de boot" : "raiz do volume de boot");
    }

    void page_about(Ui& ui) {
        Compositor& g = *ui.g;
        Rect r = {cx_, cy_, cw_, ui.px(120)};
        ui.card(r, ui.px(8));
        ui.logo(r.x + ui.px(20), r.y + ui.px(20), ui.px(80));
        g.text(r.x + ui.px(120), r.y + ui.px(24), "GiraOS Elite 4.1", ui.t->text, ui.font(Type::title));
        g.text(r.x + ui.px(120), r.y + ui.px(56), "Versão 4.1 — edição autoral", ui.t->text2, ui.font(Type::body));
        g.text(r.x + ui.px(120), r.y + ui.px(78), "Sistema operacional autoral, construído do zero.", ui.t->text3, ui.font(Type::caption), r.w - ui.px(140));
        cy_ += r.h + ui.px(10);
        header(ui, "Especificações");
        kv(ui, "Arquiteturas", "x86_64 · ARM64 · ARMv7 · RISC-V 64");
        kv(ui, "Interface", "GiraGlass: Inter/GiraSans, superfície translúcida e pesquisa");
        kv(ui, "Ferramentas", "GiraForge (C/C++/Python/JS), GiraStudio, Lume, Revela, Estúdio");
        kv(ui, "Processador", env_.info->cpu_vendor);
    }

    void page_power(Ui& ui) {
        Compositor& g = *ui.g;
        const Theme& t = *ui.t;
        const power::Snapshot& ps = power::manager().snapshot();

        // Cartao principal de bateria / alimentacao AC
        Rect card = {cx_, cy_, cw_, ui.px(ps.has_battery && ps.pct >= 0 ? 114 : 92)};
        ui.card(card, ui.px(10));
        Color accent_col = !ps.has_battery ? t.accent :
                           (ps.pct >= 0 && ps.pct <= 20 && ps.state == power::State::DISCHARGING ? t.red :
                           (ps.state == power::State::CHARGING || ps.state == power::State::FULL ? t.green : t.accent));
        g.fill_round({card.x + ui.px(16), card.y + ui.px(18), ui.px(44), ui.px(44)}, ui.px(10), with_alpha(accent_col, 38));
        g.icon(card.x + ui.px(27), card.y + ui.px(29), ui.px(22), gfont::ICON_POWER, accent_col);
        g.text(card.x + ui.px(74), card.y + ui.px(18), ps.status_text, t.text, ui.font(Type::subtitle), card.w - ui.px(92));
        g.text(card.x + ui.px(74), card.y + ui.px(46), ps.source_desc, t.text2, ui.font(Type::caption), card.w - ui.px(92));
        if (ps.has_battery && ps.pct >= 0) {
            Rect bar = {card.x + ui.px(74), card.y + ui.px(76), card.w - ui.px(96), ui.px(10)};
            g.fill_round(bar, ui.px(5), t.dark ? rgba(255, 255, 255, 28) : rgba(0, 0, 0, 18));
            int32_t fw = static_cast<int32_t>(static_cast<int64_t>(bar.w) * kstd::clamp_i32(ps.pct, 0, 100) / 100);
            if (fw > 0) g.fill_round({bar.x, bar.y, kstd::max_i32(ui.px(10), fw), bar.h}, ui.px(5), accent_col);
        }
        cy_ += card.h + ui.px(14);

        header(ui, "Perfil de energia");
        struct ProfOpt { const char* name; const char* sub; int id; };
        static constexpr ProfOpt OPTS[3] = {
            {"Equilibrado", "Equilíbrio entre fluidez e duração da bateria", 700},
            {"Economia de Energia", "Reduz efeitos visuais para economizar bateria", 701},
            {"Alto Desempenho", "Prioriza máxima velocidade e resposta do sistema", 702},
        };
        for (int i = 0; i < 3; ++i) {
            bool active = static_cast<int>(ps.profile) == i;
            Rect r = row(ui, OPTS[i].name, OPTS[i].sub, gfont::ICON_POWER);
            if (active) g.stroke_round(r, ui.px(8), t.accent, 1.8f);
            ui.button({r.right() - ui.px(116), r.y + (r.h - ui.px(30)) / 2, ui.px(100), ui.px(30)},
                      active ? "Ativo" : "Ativar", Hit::APP, app_ctrl(WIN_SETTINGS, OPTS[i].id),
                      active ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }

        header(ui, "Resumo");
        char v[128];
        if (ps.has_thermal && ps.cpu_temp_c >= 0) {
            v[0] = 0; kstd::cat_u64(v, static_cast<uint64_t>(ps.cpu_temp_c), sizeof(v)); kstd::strcat_safe(v, " °C", sizeof(v));
            kv(ui, "Temperatura", v);
        } else {
            kv(ui, "Temperatura", "Indisponível neste dispositivo");
        }
        v[0] = 0; kstd::cat_u64(v, ps.target_hz, sizeof(v)); kstd::strcat_safe(v, " Hz", sizeof(v));
        if (power::manager().saver_mode()) kstd::strcat_safe(v, " (economia ativa)", sizeof(v));
        kv(ui, "Fluidez da tela", v);

        cy_ += ui.px(8);
        Rect adv_r = row(ui, "Detalhes avançados", "Telemetria avançada de hardware e energia", gfont::ICON_CHIP);
        ui.button({adv_r.right() - ui.px(136), adv_r.y + (adv_r.h - ui.px(30)) / 2, ui.px(120), ui.px(30)},
                  power_adv_ ? "Ocultar" : "Mostrar", Hit::APP, app_ctrl(WIN_SETTINGS, C_POWER_ADV),
                  power_adv_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        if (power_adv_) {
            const intelpm::Status pmst = intelpm::manager().read();
            const char* prochot_txt = "Indisponível neste hardware";
            if (pmst.ok) {
                if (pmst.bd_prochot && pmst.prochot_now) prochot_txt = "Limitando CPU (sinal externo ativo — verifique o carregador)";
                else if (!pmst.bd_prochot && intelpm::manager().active()) prochot_txt = "Desativado pelo GiraOS (proteção térmica interna ativa)";
                else if (pmst.bd_prochot) prochot_txt = "Ativo pelo firmware (sem limitação no momento)";
                else prochot_txt = "Desativado (sem limitação externa)";
            }
            kv(ui, "BD PROCHOT (Dell 5558 / Intel)", prochot_txt);
            // Painel estilo ThrottleStop (C2): tudo lido de intelpm::Status — unica fonte de
            // verdade. Temperatura por nucleo: so o nucleo 0 e lido (o BSP); por nucleo exigiria
            // leitura em cada CPU e nao existe hoje — nao inventar os demais nucleos.
            if (pmst.ok) {
                auto cat_w1 = [&](double w) {   // "4.5" (1 casa decimal, sem printf)
                    const int64_t t = static_cast<int64_t>(w * 10.0 + 0.5);
                    kstd::cat_u64(v, static_cast<uint64_t>(t / 10), sizeof(v));
                    kstd::strcat_safe(v, ".", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(t % 10), sizeof(v));
                };
                v[0] = 0; kstd::strcat_safe(v, "FID ", sizeof(v)); kstd::cat_u64(v, pmst.ratio_now, sizeof(v));
                kstd::strcat_safe(v, " (", sizeof(v)); kstd::cat_u64(v, pmst.ratio_now * 100ull, sizeof(v));
                kstd::strcat_safe(v, " MHz), base ", sizeof(v)); kstd::cat_u64(v, pmst.ratio_base * 100ull, sizeof(v));
                kstd::strcat_safe(v, " MHz, minima ", sizeof(v)); kstd::cat_u64(v, pmst.ratio_min * 100ull, sizeof(v));
                kstd::strcat_safe(v, " MHz", sizeof(v));
                if (pmst.freq_eff_mhz > 0) { kstd::strcat_safe(v, ", efetiva ", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(pmst.freq_eff_mhz), sizeof(v)); kstd::strcat_safe(v, " MHz", sizeof(v)); }
                kv(ui, "CPU — FID / multiplicador", v);
                v[0] = 0;
                if (pmst.c0_pct >= 0) { kstd::cat_u64(v, static_cast<uint64_t>(pmst.c0_pct + 0.5), sizeof(v)); kstd::strcat_safe(v, "%", sizeof(v)); }
                else kstd::strcat_safe(v, "— (aguarde a 2ª leitura)", sizeof(v));
                kv(ui, "C0% (tempo acordado)", v);
                v[0] = 0; kstd::strcat_safe(v, pmst.clock_mod ? "LIGADA" : "desligada", sizeof(v));
                kstd::strcat_safe(v, " (Mod ", sizeof(v)); kstd::cat_i64(v, pmst.clock_mod_pct, sizeof(v)); kstd::strcat_safe(v, "%)", sizeof(v));
                kv(ui, "Modulação de clock", v);
                v[0] = 0; kstd::strcat_safe(v, "núcleo 0 ", sizeof(v));
                if (pmst.temp_c >= 0) { kstd::cat_i64(v, pmst.temp_c, sizeof(v)); kstd::strcat_safe(v, " °C", sizeof(v)); } else kstd::strcat_safe(v, "—", sizeof(v));
                kstd::strcat_safe(v, ", pacote ", sizeof(v));
                if (pmst.pkg_temp_c >= 0) { kstd::cat_i64(v, pmst.pkg_temp_c, sizeof(v)); kstd::strcat_safe(v, " °C", sizeof(v)); } else kstd::strcat_safe(v, "—", sizeof(v));
                kstd::strcat_safe(v, " (TjMax ", sizeof(v)); kstd::cat_i64(v, pmst.tjmax, sizeof(v)); kstd::strcat_safe(v, " °C)", sizeof(v));
                kv(ui, "Temperatura", v);
                v[0] = 0;
                if (pmst.pkg_power_w >= 0) { cat_w1(pmst.pkg_power_w); kstd::strcat_safe(v, " W", sizeof(v)); } else kstd::strcat_safe(v, "—", sizeof(v));
                kv(ui, "PKG Power", v);
                v[0] = 0;
                if (pmst.rapl.ok) {
                    kstd::strcat_safe(v, "PL1 ", sizeof(v)); cat_w1(pmst.rapl.pl1_w); kstd::strcat_safe(v, " W, PL2 ", sizeof(v)); cat_w1(pmst.rapl.pl2_w); kstd::strcat_safe(v, " W", sizeof(v));
                    if (pmst.rapl.locked) kstd::strcat_safe(v, " (travado pelo BIOS)", sizeof(v));
                } else kstd::strcat_safe(v, "—", sizeof(v));
                kv(ui, "Limites PL1 / PL2", v);
                v[0] = 0; kstd::strcat_safe(v, pmst.prochot_now ? "ATIVO agora" : "inativo", sizeof(v));
                if (pmst.prochot_log) kstd::strcat_safe(v, " (já ocorreu desde o boot)", sizeof(v));
                kv(ui, "PROCHOT", v);
                v[0] = 0;
                const intelpm::Reasons& rr = pmst.reasons;
                if (rr.prochot) kstd::strcat_safe(v, "PROCHOT ", sizeof(v));
                if (rr.thermal) kstd::strcat_safe(v, "térmico ", sizeof(v));
                if (rr.pl1) kstd::strcat_safe(v, "PL1 ", sizeof(v));
                if (rr.pl2) kstd::strcat_safe(v, "PL2 ", sizeof(v));
                if (rr.vr) kstd::strcat_safe(v, "regulador(VR) ", sizeof(v));
                if (rr.edp) kstd::strcat_safe(v, "EDP ", sizeof(v));
                if (!(rr.prochot || rr.thermal || rr.pl1 || rr.pl2 || rr.vr || rr.edp)) kstd::strcat_safe(v, "nenhum", sizeof(v));
                kv(ui, "Motivos de limitação", v);
            }
            v[0] = 0; kstd::cat_u64(v, ps.target_hz, sizeof(v)); kstd::strcat_safe(v, " Hz", sizeof(v));
            kv(ui, "Taxa do compositor", v);
            v[0] = 0; kstd::strcat_safe(v, "Pré-busca ", sizeof(v)); kstd::cat_u64(v, soc::tune().prefetch, sizeof(v));
            kstd::strcat_safe(v, " B · cópia ", sizeof(v)); kstd::cat_u64(v, soc::tune().rep_min, sizeof(v)); kstd::strcat_safe(v, " B", sizeof(v));
            kv(ui, "Otimização de memória", v);
            kv(ui, "Fonte de detecção", power::source_name(ps.source));
            if (ps.has_battery) {
                if (ps.maker[0]) kv(ui, "Fabricante", ps.maker);
                if (ps.model[0]) kv(ui, "Modelo", ps.model);
                kv(ui, "Química", power::chemistry_name(ps.chemistry));
                if (ps.design_cap_mwh) {
                    v[0] = 0; kstd::cat_u64(v, ps.design_cap_mwh, sizeof(v)); kstd::strcat_safe(v, " mWh (", sizeof(v));
                    kstd::cat_u64(v, ps.design_cap_mwh / 1000, sizeof(v)); kstd::strcat_safe(v, " Wh)", sizeof(v));
                    kv(ui, "Capacidade nominal", v);
                }
                if (ps.design_volt_mv) {
                    v[0] = 0; kstd::cat_u64(v, ps.design_volt_mv, sizeof(v)); kstd::strcat_safe(v, " mV", sizeof(v));
                    kv(ui, "Tensão nominal", v);
                }
                // Diagnóstico da bateria (B1): ultimo `carga verificar` / `carga diagnostico`
                // lido do SBS; sem leitura ainda, nao inventar — pedir o comando no Shell.
                // H-09: os numeros sao do ULTIMO diagnostico lido (sem timestamp na telemetria);
                // se a bateria for trocada ou o diagnostico for antigo, rode `carga verificar`.
                const dell_power::BatteryTelemetry bt = dell_power::sbs_reader().last_telemetry();
                if (bt.valid) {
                    kv(ui, "Diagnóstico da bateria", "último diagnóstico lido (rode `carga verificar` no Shell para atualizar)");
                    v[0] = 0;
                    if (bt.health_pct >= 0) { kstd::cat_i64(v, bt.health_pct, sizeof(v)); kstd::strcat_safe(v, "% (Full ", sizeof(v)); kstd::cat_u64(v, bt.full_mah, sizeof(v)); kstd::strcat_safe(v, " / Design ", sizeof(v)); kstd::cat_u64(v, bt.design_mah, sizeof(v)); kstd::strcat_safe(v, " mAh)", sizeof(v)); }
                    else kstd::strcat_safe(v, "não calculável (Design 0x18 não informado)", sizeof(v));
                    kv(ui, "Saúde da bateria", v);
                    v[0] = 0;
                    if (bt.cycle_known) kstd::cat_u64(v, bt.cycle_count, sizeof(v)); else kstd::strcat_safe(v, "não informado", sizeof(v));
                    kv(ui, "Ciclos da bateria", v);
                    v[0] = 0; kstd::cat_u64(v, bt.voltage_mv, sizeof(v)); kstd::strcat_safe(v, " mV", sizeof(v));
                    kv(ui, "Tensão instantânea", v);
                    v[0] = 0;
                    if (bt.current_ma < 0) { kstd::strcat_safe(v, "-", sizeof(v)); kstd::cat_u64(v, static_cast<uint64_t>(-bt.current_ma), sizeof(v)); }
                    else kstd::cat_u64(v, static_cast<uint64_t>(bt.current_ma), sizeof(v));
                    kstd::strcat_safe(v, " mA", sizeof(v));
                    kv(ui, "Corrente instantânea", v);
                } else {
                    kv(ui, "Diagnóstico da bateria", "execute `carga verificar` no Shell");
                }
            }
            v[0] = 0;
            kstd::strcat_safe(v, "Perfil ACPI ", sizeof(v)); kstd::cat_u64(v, ps.pm_profile, sizeof(v));
            kstd::strcat_safe(v, ps.hw_reduced_acpi ? " · Reduzido" : " · Completo", sizeof(v));
            if (ps.has_ec) kstd::strcat_safe(v, " · Controlador embarcado", sizeof(v));
            if (ps.has_lid) kstd::strcat_safe(v, " · Sensor de tampa", sizeof(v));
            kv(ui, "ACPI Energia", v);
        }
    }

    void page_display(Ui& ui) {
        Settings& s = *env_.settings;
        const BootInfo& bi = *env_.info;
        const bool has_bl = inspiron_panel::panel().ready();
        if (has_bl) {
            char btxt[32] = "Brilho atual: ";
            kstd::cat_u64(btxt, inspiron_panel::panel().brightness_pct(), sizeof(btxt));
            kstd::strcat_safe(btxt, "%", sizeof(btxt));
            Rect r = row(ui, "Brilho da tela", btxt, gfont::ICON_SUN);
            bright_rect_ = {r.right() - ui.px(260), r.y + (r.h - ui.px(24)) / 2, ui.px(240), ui.px(24)};
            int32_t sv = (static_cast<int32_t>(inspiron_panel::panel().brightness_pct()) - 5) * 1000 / 95;
            ui.slider(bright_rect_, kstd::clamp_i32(sv, 0, 1000), Hit::APP, app_ctrl(WIN_SETTINGS, 182), gfont::ICON_SUN);
        } else {
            Rect r = row(ui, "Brilho da tela", "Controle indisponível sem driver de painel compatível", gfont::ICON_SUN);
            ui.g->text_right(r.right() - ui.px(18), ui.g->vcenter(r, ui.font(Type::body_med)), "Indisponível", ui.t->text3, ui.font(Type::body_med));
        }
        // [GPU-HD5500] Video: dispositivo, modo, conector e aceleracao lidos do driver.
        {
            char vtxt[160] = "";
            const auto& hg = intel_gpu::hd5500();
            if (hg.ready()) {
                const auto& m = hg.mode();
                kstd::strcpy_safe(vtxt, "HD Graphics 5500 — ", sizeof(vtxt));
                kstd::cat_u64(vtxt, m.width, sizeof(vtxt)); kstd::strcat_safe(vtxt, "×", sizeof(vtxt));
                kstd::cat_u64(vtxt, m.height, sizeof(vtxt)); kstd::strcat_safe(vtxt, "@", sizeof(vtxt));
                kstd::cat_u64(vtxt, m.refresh_hz, sizeof(vtxt)); kstd::strcat_safe(vtxt, "Hz ", sizeof(vtxt));
                kstd::strcat_safe(vtxt, m.connector == intel_gpu::OutputConnector::EDP_INTERNAL ? "eDP" : "HDMI", sizeof(vtxt));
                kstd::strcat_safe(vtxt, hg.cursor().enabled ? " · cursor HW" : " · cursor SW", sizeof(vtxt));
                kstd::strcat_safe(vtxt, " · 2D por driver (blit por CPU; sem 3D)", sizeof(vtxt));
            } else {
                kstd::strcpy_safe(vtxt, "Framebuffer GOP — driver HD 5500 desligado (cursor por software)", sizeof(vtxt));
            }
            row(ui, "Vídeo (HD 5500)", vtxt, gfont::ICON_SNAP);
        }
        toggle_row(ui, "Luz noturna", "Reduz luz azul para maior conforto visual à noite", gfont::ICON_MOON, s.night_light > 0, 124);
        if (s.night_light > 0) {
            char nt[32] = "Intensidade: ";
            kstd::cat_u64(nt, s.night_light, sizeof(nt));
            kstd::strcat_safe(nt, "%", sizeof(nt));
            Rect r = row(ui, "Intensidade da luz noturna", nt, gfont::ICON_SUN);
            night_rect_ = {r.right() - ui.px(260), r.y + (r.h - ui.px(24)) / 2, ui.px(240), ui.px(24)};
            ui.slider(night_rect_, s.night_light * 10, Hit::APP, app_ctrl(WIN_SETTINGS, 183), gfont::ICON_SUN);
        }
        Rect r = row(ui, "Escala da interface", "Tamanho de textos, ícones e janelas", gfont::ICON_FULLSCREEN);
        static constexpr const char* SC[5] = {"Auto", "100%", "125%", "150%", "200%"};
        int32_t bw = ui.px(62);
        for (int i = 0; i < 5; ++i) {
            Rect c = {r.right() - ui.px(20) - (5 - i) * (bw + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, bw, ui.px(30)};
            const bool ok = i == 0 || !env_.desk || i <= env_.desk->max_ui_scale();
            ui.button(c, SC[i], Hit::APP, app_ctrl(WIN_SETTINGS, 110 + i), s.ui_scale == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, 0xFFFF, ok);
        }
        r = row(ui, "Rotação da tela", "Retrato ou paisagem; mouse e toque giram junto", gfont::ICON_FULLSCREEN);
        static constexpr const char* RT[4] = {"0°", "90°", "180°", "270°"};
        int32_t rb = ui.px(56);
        int cur_rot = env_.desk ? env_.desk->screen_rotation() : 0;
        for (int i = 0; i < 4; ++i) {
            Rect c = {r.right() - ui.px(20) - (4 - i) * (rb + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, rb, ui.px(30)};
            ui.button(c, RT[i], Hit::APP, app_ctrl(WIN_SETTINGS, 190 + i), cur_rot == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        header(ui, "Monitor conectado");
        char res[64] = "";
        kstd::cat_u64(res, bi.fb.width, sizeof(res)); kstd::strcat_safe(res, " × ", sizeof(res)); kstd::cat_u64(res, bi.fb.height, sizeof(res));
        kv(ui, "Resolução", res);
        save_row(ui);
    }

    void page_accessibility(Ui& ui) {
        Settings& s = *env_.settings;
        header(ui, "Lupa e ampliação");
        toggle_row(ui, "Suavização da lupa", "Atalhos: Win + amplia, Win − reduz e Win + Esc desliga", gfont::ICON_SEARCH, s.zoom_smooth, 125);
        header(ui, "Contraste e cores");
        toggle_row(ui, "Alto contraste", "Aumenta a legibilidade de textos, bordas e botões", gfont::ICON_SUN, s.color_filter == dfx::CONTRAST, 126);
        static constexpr const char* FL[dfx::FILTER_COUNT] = {"Nenhum", "Cinza", "Invertido", "Contraste", "Daltonismo"};
        // v4.5 a11y: em escala alta os 5 filtros quebram em 2 linhas em vez de cortar "Daltonismo"
        int32_t need = 0;
        for (int i = 0; i < dfx::FILTER_COUNT; ++i) need = kstd::max_i32(need, ui.g->text_width(FL[i], ui.font(Type::body_med)) + ui.px(16));
        const int32_t avail_w = cw_ - ui.px(78);
        const int per_row = avail_w / dfx::FILTER_COUNT - ui.px(4) >= need ? dfx::FILTER_COUNT : 3;
        const int rows = (dfx::FILTER_COUNT + per_row - 1) / per_row;
        Rect r = row(ui, "Filtro de cor", dfx::filter_name(s.color_filter), gfont::ICON_PALETTE, ui.px(108) + (rows - 1) * ui.px(36));
        int32_t fw = kstd::min_i32(kstd::max_i32(ui.px(104), need), (r.w - ui.px(78)) / per_row - ui.px(4));
        for (int i = 0; i < dfx::FILTER_COUNT; ++i) {
            Rect c = {r.x + ui.px(58) + (i % per_row) * (fw + ui.px(4)), r.y + ui.px(64) + (i / per_row) * ui.px(36), fw, ui.px(30)};
            ui.button(c, FL[i], Hit::APP, app_ctrl(WIN_SETTINGS, 220 + i), s.color_filter == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        header(ui, "Movimento");
        toggle_row(ui, "Reduzir movimento", "Desliga animações de janelas, menus e avisos", gfont::ICON_STAR, !s.animations, 137);
        header(ui, "Leitura confortável");
        r = row(ui, "Tamanho de textos e ícones", "Amplia toda a interface para facilitar a leitura", gfont::ICON_TEXT);
        static constexpr const char* SC[4] = {"100%", "125%", "150%", "200%"};
        int32_t bw = ui.px(64);
        for (int i = 0; i < 4; ++i) {
            Rect c = {r.right() - ui.px(20) - (4 - i) * (bw + ui.px(4)), r.y + (r.h - ui.px(30)) / 2, bw, ui.px(30)};
            const bool ok = !env_.desk || i + 1 <= env_.desk->max_ui_scale();   // escala maior que a tela comporta: indisponivel
            ui.button(c, SC[i], Hit::APP, app_ctrl(WIN_SETTINGS, 111 + i), s.ui_scale == i + 1 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY, 0xFFFF, ok);
        }
        save_row(ui);
    }

    void page_notifications(Ui& ui) {
        Settings& s = *env_.settings;
        bool dnd = high_end_ux::control_center().do_not_disturb();
        toggle_row(ui, "Não perturbe", "Silencia avisos não urgentes enquanto você foca", gfont::ICON_BELL, dnd, 127);
        toggle_row(ui, "Economia automática de bateria", "Ativa o modo economia ao atingir carga baixa", gfont::ICON_POWER, power::manager().auto_saver(), 128);
        toggle_row(ui, "Lembretes de pausa (Gaspar)", "Exibe lembretes amigáveis de descanso durante o uso", gfont::ICON_CLOCK, s.goose_enabled, 129);
        save_row(ui);
    }

    void page_developer(Ui& ui) {
        Settings& s = *env_.settings;
        header(ui, "Interface e depuração");
        toggle_row(ui, "Mostrar FPS e CPU na barra", "Exibe medições em tempo real do compositor na barra superior", gfont::ICON_CPU_GRAPH, s.show_fps, 123);
        toggle_row(ui, "Ampliar dock", "Aumenta gradualmente os ícones da barra inferior sob o cursor", gfont::ICON_SEARCH, s.dock_magnify, 122);
        toggle_row(ui, "Quebra de linha no console", "Ajusta linhas longas automaticamente no terminal", gfont::ICON_CODE, s.console_wrap, 135);
        toggle_row(ui, "Limpar RAM ao bloquear", "Zera buffers temporários ao bloquear a sessão", gfont::ICON_SHIELD, s.ram_wipe_lock, 136);
        if (env_.stats) {
            header(ui, "Diagnósticos do compositor");
            char v[64];
            v[0] = 0; kstd::cat_u64(v, env_.stats->fps, sizeof(v)); kstd::strcat_safe(v, " FPS", sizeof(v));
            kv(ui, "Taxa efetiva", v);
            v[0] = 0; kstd::cat_u64(v, env_.stats->redraw_fps, sizeof(v)); kstd::strcat_safe(v, " quadros/s", sizeof(v));
            kv(ui, "Redesenhos reais", v);
            v[0] = 0; kstd::cat_u64(v, env_.stats->frame_us, sizeof(v)); kstd::strcat_safe(v, " µs", sizeof(v));
            kv(ui, "Tempo médio de quadro", v);
            v[0] = 0; kstd::cat_u64(v, env_.stats->present_rows, sizeof(v)); kstd::strcat_safe(v, " linhas", sizeof(v));
            kv(ui, "Linhas atualizadas", v);
            v[0] = 0; kstd::cat_u64(v, env_.stats->frames_total, sizeof(v));
            kv(ui, "Quadros totais", v);
            v[0] = 0; kstd::cat_u64(v, env_.stats->events_total, sizeof(v));
            kv(ui, "Eventos processados", v);
        }
        save_row(ui);
    }

    void save() {
        bool ok = hal::save_settings(*env_.info, env_.settings->to_persisted());
        if (env_.desk) env_.desk->notify("Configurações", ok ? "Preferências salvas com sucesso." : "Não foi possível gravar permanentemente; as alterações valem para esta sessão.", ok ? Tone::OK : Tone::WARN);
    }

    void sync_disk() {
        OmniFS& fs = *env_.fs;
        int root = fs.resolve("/disco", OmniFS::ROOT);
        if (root < 0) return;
        uint32_t ok = 0, fail = 0;
        size_t cap = fs.node_capacity();
        for (size_t i = 0; i < cap; ++i) {
            int idx = static_cast<int>(i);
            if (!fs.is_valid(idx) || fs.node(idx).is_dir) continue;
            int p = idx;
            bool under = false;
            for (int d = 0; d < 64 && p > 0; ++d) { p = fs.parent_of(p); if (p == root) { under = true; break; } }
            if (!under) continue;
            if (persist_to_boot_volume(fs, env_.info, idx)) ++ok; else ++fail;
        }
        char m[96] = "";
        kstd::cat_u64(m, ok, sizeof(m)); kstd::strcat_safe(m, " arquivos gravados", sizeof(m));
        if (fail) { kstd::strcat_safe(m, ", ", sizeof(m)); kstd::cat_u64(m, fail, sizeof(m)); kstd::strcat_safe(m, " falharam", sizeof(m)); }
        if (env_.desk) env_.desk->notify("Armazenamento", m, fail ? Tone::WARN : Tone::OK);
    }

    int     page_ = 0;
    int32_t scroll_ = 0;
    int32_t cx_ = 0, cy_ = 0, cw_ = 0;
    int32_t pct_ = 100;
    Rect    vol_rect_{0, 0, 0, 0}, mouse_rect_{0, 0, 0, 0}, bright_rect_{0, 0, 0, 0}, night_rect_{0, 0, 0, 0};
    LineEdit<48> search_{};
    bool    power_adv_ = false;
    uint64_t now_ms_ = 0;
};

