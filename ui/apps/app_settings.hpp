#pragma once
// Configuracoes do GiraOS Elite 1.0 (estilo Windows 11): navegacao lateral e
// paginas com cartoes — Personalizacao, Sistema, Teclado e mouse, Rede, Som,
// Data e hora, Armazenamento, Sobre e (v1.2) Conta, com a foto de perfil:
// escolher imagem, recortar (zoom, setas ou arrastar), pre-visualizar e salvar.
// As mudancas sao aplicadas na hora e podem ser gravadas na NVRAM do UEFI.
#include "../app_base.hpp"
#include "../profile.hpp"
#include "../../net/net.hpp"

class SettingsApp final : public App {
public:
    static constexpr int PAGES = 9;
    static constexpr int PAGE_ACCOUNT = 8;
    void go_page(int p) { page_ = kstd::clamp_i32(p, 0, PAGES - 1); scroll_ = 0; }
    int page() const { return page_; }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::UP) { go_page((page_ + PAGES - 1) % PAGES); return true; }
        if (ev.key == Key::DOWN) { go_page((page_ + 1) % PAGES); return true; }
        if (ev.key == Key::CHAR && (ev.mods & Mod::CTRL) && (ev.cp | 0x20) == 's') { save(); return true; }
        return false;
    }
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 40); }

    void click(int32_t ctrl, int32_t mx, int32_t my) override {
        Settings& s = *env_.settings;
        if (ctrl >= 0 && ctrl < PAGES) { go_page(ctrl); return; }
        if (ctrl >= 300 && ctrl < 400 + MAX_PICS) { account_click(ctrl, mx, my); if (env_.desk) env_.desk->request_redraw(); return; }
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
            case 130: case 131: s.kb_layout = static_cast<uint8_t>(ctrl - 130); hal::set_keyboard_layout(s.kb_layout == 1 ? KbLayout::US : KbLayout::ABNT2); break;
            case 140: if (s.tz_offset_min > -720) s.tz_offset_min = static_cast<int16_t>(s.tz_offset_min - 60); break;
            case 141: if (s.tz_offset_min < 840) s.tz_offset_min = static_cast<int16_t>(s.tz_offset_min + 60); break;
            case 142: s.tz_offset_min = -180; break;
            case 150: save(); return;
            case 160: net::stack().request_dhcp(); if (env_.desk) env_.desk->notify("Rede", "Solicitando endereço por DHCP…"); break;
            case 170: sync_disk(); return;
            case 180: { // volume (slider)
                Rect r = vol_rect_;
                s.volume = static_cast<uint8_t>(Ui::slider_value(r, mx, true, pct_) / 10);
                appearance = true;
                break;
            }
            case 181: {
                Rect r = mouse_rect_;
                s.mouse_speed = static_cast<uint8_t>(kstd::clamp_i32(1 + Ui::slider_value(r, mx, true, pct_) * 9 / 1000, 1, 10));
                break;
            }
            default:
                if (ctrl >= 200 && ctrl < 208) { s.accent = static_cast<uint8_t>(ctrl - 200); appearance = true; }
                else if (ctrl >= 210 && ctrl < 216) { s.wallpaper = static_cast<uint8_t>(ctrl - 210); appearance = true; }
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
        int32_t y = nav.y + ui.px(16);
        if (!icons_only) {
            Rect head = {nav.x + ui.px(8), y - ui.px(6), nav_w - ui.px(16), ui.px(56)};
            if (ui.hot(head, Hit::APP, app_ctrl(WIN_SETTINGS, PAGE_ACCOUNT))) g.fill_round(head, ui.px(8), t.hover);
            Rect av = {nav.x + ui.px(16), y, ui.px(44), ui.px(44)};
            draw_avatar(g, av, t.accent, ui.font(Font{15, Weight::SEMIBOLD, false}));
            g.text(av.right() + ui.px(12), av.y + ui.px(4), user_profile().name, t.text, ui.font(Type::body_bold), nav_w - ui.px(80));
            g.text(av.right() + ui.px(12), av.y + ui.px(24), "Conta local", t.text3, ui.font(Type::caption));
            y = av.bottom() + ui.px(18);
        }
        // 9 paginas: em janelas baixas o espacamento encolhe (40 -> 28 px) para todas caberem
        int32_t pitch = kstd::clamp_i32((nav.bottom() - y - ui.px(8)) / PAGES, ui.px(28), ui.px(40));
        for (int i = 0; i < PAGES; ++i) {
            Rect it = {nav.x + ui.px(8), y, nav_w - ui.px(16), pitch - ui.px(4)};
            bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_SETTINGS, i));
            if (i == page_) g.fill_round(it, ui.px(6), t.dark ? rgba(255, 255, 255, 18) : rgba(0, 0, 0, 10));
            else if (hv) g.fill_round(it, ui.px(6), t.hover);
            if (i == page_) g.fill_round({it.x, it.y + (it.h - ui.px(16)) / 2, ui.px(3), ui.px(16)}, ui.px(2), t.accent);
            g.icon(it.x + ui.px(12), it.y + (it.h - ui.px(18)) / 2, ui.px(18), PAGE_ICON[i], i == page_ ? t.accent : t.text2);
            if (!icons_only) g.text(it.x + ui.px(42), g.vcenter(it, ui.font(Type::body)), PAGE_NAME[i], t.text, ui.font(Type::body), it.w - ui.px(46));
            y += pitch;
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
            default: page_account(ui); break;
        }
        int32_t content_h = cy_ + scroll_ - c.y;
        if (content_h < c.h) scroll_ = 0;
        else scroll_ = kstd::min_i32(scroll_, content_h - c.h + ui.px(20));
        g.set_clip(saved);
    }

private:
    static constexpr const char* PAGE_NAME[PAGES] = {"Personalização", "Sistema", "Teclado e mouse", "Rede", "Som", "Data e hora", "Armazenamento", "Sobre", "Conta"};
    static constexpr uint16_t PAGE_ICON[PAGES] = {gfont::ICON_PALETTE, gfont::ICON_MONITOR, gfont::ICON_KEYBOARD, gfont::ICON_NETWORK,
                                                  gfont::ICON_VOLUME, gfont::ICON_CLOCK, gfont::ICON_DISK, gfont::ICON_INFO, gfont::ICON_USER};

public:
    // ---------------------------------------------------------------- Conta: foto de perfil
    enum class AcctMode : uint8_t { VIEW, PICK, CROP };
    static constexpr int MAX_PICS = 48;
    AcctMode account_mode() const { return acct_; }
    int  picture_count() const { return static_cast<int>(pics_.size); }
    int  picture_node(int i) const { return i >= 0 && i < picture_count() ? pics_[static_cast<size_t>(i)] : -1; }
    int32_t crop_zoom() const { return zoom_; }
    void crop_center(int32_t& x, int32_t& y) const { x = crop_cx_; y = crop_cy_; }
    // Mesmo efeito dos botoes (para testes e atalhos).
    void account_action(int32_t ctrl, int32_t mx = 0, int32_t my = 0) { account_click(ctrl, mx, my); }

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
        // pixels de tela -> pixels da imagem (arrastar a imagem move o recorte no sentido oposto)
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
            else if (img::is_image_name(n.name) && n.size_bytes) pics_.push(kids[i]);
        }
        kids.release();
    }
    void close_editor() {
        src_.release();
        if (preview_) kfree(preview_);
        preview_ = nullptr;
        preview_key_[0] = preview_key_[1] = preview_key_[2] = -1;
        acct_ = AcctMode::VIEW; dragging_ = false; pics_.clear();
    }

    void account_click(int32_t ctrl, int32_t mx, int32_t my) {
        UserProfile& up = user_profile();
        if (ctrl == 300) {                                            // escolher foto
            pics_.clear();
            scan_pictures(env_.fs->resolve("/usuarios/admin", OmniFS::ROOT), 0);
            scan_pictures(env_.fs->resolve("/disco", OmniFS::ROOT), 0);
            acct_ = AcctMode::PICK;
            scroll_ = 0;
        } else if (ctrl == 301) {                                     // remover
            if (!up.has_photo()) return;
            up.clear_photo();
            up.save(*env_.fs, env_.info);
            if (env_.desk) env_.desk->notify("Conta", "Foto de perfil removida");
        } else if (ctrl == 302) {
            close_editor();
        } else if (ctrl >= 400 && ctrl < 400 + MAX_PICS && static_cast<size_t>(ctrl - 400) < pics_.size) {
            const OmniNode& n = env_.fs->node(pics_[static_cast<size_t>(ctrl - 400)]);
            const char* err = nullptr;
            src_.release();
            if (!img::decode(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes), src_, &err) || src_.w < 16 || src_.h < 16) {
                src_.release();
                if (env_.desk) env_.desk->notify("Conta", err ? err : "Imagem pequena demais (minimo 16 x 16)", Tone::ERR);
                return;
            }
            acct_ = AcctMode::CROP;
            zoom_ = 100;
            crop_cx_ = src_.w / 2; crop_cy_ = src_.h / 2;
            clamp_crop();
        } else if (acct_ == AcctMode::CROP) {
            int32_t step = kstd::max_i32(1, crop_side() / 10);
            switch (ctrl) {
                case 310: zoom_ = 100 + Ui::slider_value(zoom_rect_, mx, false, pct_) * 300 / 1000; break;
                case 311: crop_cx_ -= step; break;
                case 312: crop_cx_ += step; break;
                case 313: crop_cy_ -= step; break;
                case 314: crop_cy_ += step; break;
                case 315: zoom_ = kstd::max_i32(100, zoom_ - 25); break;
                case 316: zoom_ = kstd::min_i32(400, zoom_ + 25); break;
                case 320: {                                           // salvar
                    uint32_t* out = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * UserProfile::SIZE * UserProfile::SIZE));
                    if (!out) { if (env_.desk) env_.desk->notify("Conta", "Memoria insuficiente", Tone::ERR); return; }
                    UserProfile::crop_square(src_, crop_cx_, crop_cy_, crop_side(), out);
                    bool ok = up.set_photo(out) && up.save(*env_.fs, env_.info);
                    kfree(out);
                    if (env_.desk) env_.desk->notify("Conta", ok ? "Foto de perfil atualizada" : "Nao foi possivel gravar a foto", ok ? Tone::OK : Tone::ERR);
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
            g.text(av.right() + ui.px(20), card.y + ui.px(30), up.name, t.text, ui.font(Type::title), card.w - ui.px(140));
            g.text(av.right() + ui.px(20), card.y + ui.px(62), up.has_photo() ? "Conta local · administrador · com foto" : "Conta local · administrador · sem foto (iniciais)",
                   t.text3, ui.font(Type::caption), card.w - ui.px(140));
            cy_ += card.h + ui.px(12);
            Rect r = row(ui, "Foto de perfil", "Tela de bloqueio, menu Iniciar e Ajustes", gfont::ICON_IMAGE);
            ui.button({r.right() - ui.px(300), r.y + (r.h - ui.px(32)) / 2, ui.px(150), ui.px(32)}, "Escolher foto…", Hit::APP, app_ctrl(WIN_SETTINGS, 300), Ui::Btn::PRIMARY, gfont::ICON_IMAGE);
            ui.button({r.right() - ui.px(140), r.y + (r.h - ui.px(32)) / 2, ui.px(120), ui.px(32)}, "Remover", Hit::APP, app_ctrl(WIN_SETTINGS, 301), Ui::Btn::SECONDARY, 0xFFFF, up.has_photo());
            g.text(cx_, cy_ + ui.px(4), "A foto fica em /disco/usuario/foto.bmp (256 x 256) e vai para o volume de boot quando o firmware permite.", t.text3, ui.font(Type::caption), cw_);
            cy_ += ui.px(28);
            return;
        }
        // Escolher/recortar: o cabecalho leva o Cancelar, sempre visivel.
        cy_ += ui.px(8);
        g.text(cx_, cy_ + ui.px(6), acct_ == AcctMode::PICK ? "Escolha uma imagem (PNG, JPEG, BMP, PPM ou QOI)" : "Arraste a imagem, use as setas ou o zoom",
               t.text, ui.font(Type::body_bold), cw_ - ui.px(140));
        ui.button({cx_ + cw_ - ui.px(120), cy_, ui.px(120), ui.px(32)}, "Cancelar", Hit::APP, app_ctrl(WIN_SETTINGS, 302));
        cy_ += ui.px(44);
        if (acct_ == AcctMode::PICK) {
            if (!pics_.size) { g.text(cx_, cy_, "Nenhuma imagem em /usuarios/admin nem em /disco.", t.text2, ui.font(Type::body)); cy_ += ui.px(30); }
            for (size_t i = 0; i < pics_.size; ++i) {
                const OmniNode& n = env_.fs->node(pics_[i]);
                char p[160];
                env_.fs->build_path(pics_[i], p, sizeof(p));
                Rect it = {cx_, cy_, cw_, ui.px(34)};
                bool hv = ui.hot(it, Hit::APP, app_ctrl(WIN_SETTINGS, 400 + static_cast<int32_t>(i)));
                g.fill_round(it, ui.px(6), hv ? t.hover : t.card);
                g.icon(it.x + ui.px(12), it.y + (it.h - ui.px(16)) / 2, ui.px(16), gfont::ICON_IMAGE, t.accent);
                g.text(it.x + ui.px(40), g.vcenter(it, ui.font(Type::body)), n.name, t.text, ui.font(Type::body), it.w / 3);
                g.text(it.x + it.w / 3 + ui.px(56), g.vcenter(it, ui.font(Type::caption)), p, t.text3, ui.font(Type::caption), it.w - it.w / 3 - ui.px(66));
                cy_ += ui.px(38);
            }
            cy_ += ui.px(12);
            return;
        }
        // editor de recorte: a imagem inteira cabe na caixa; fora do quadrado fica escurecido
        int32_t box = kstd::min_i32(ui.px(360), kstd::min_i32(cw_ - ui.px(230), cbot_ - cy_ - ui.px(16)));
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
        g.stroke_round(crop_box_, ss / 2, rgba(255, 255, 255, 230));   // contorno do avatar
        g.stroke_round(crop_box_, ui.px(2), rgba(255, 255, 255, 90));
        ui.hot(img_rect_, Hit::APP, app_ctrl(WIN_SETTINGS, 330));
        // coluna da direita: pre-visualizacao, setas, zoom e salvar
        int32_t px0 = area.right() + ui.px(24);
        int32_t colw = kstd::max_i32(ui.px(160), cx_ + cw_ - px0);
        if (!preview_) preview_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * UserProfile::SIZE * UserProfile::SIZE));
        if (preview_ && (preview_key_[0] != crop_cx_ || preview_key_[1] != crop_cy_ || preview_key_[2] != side)) {
            UserProfile::crop_square(src_, crop_cx_, crop_cy_, side, preview_);
            preview_key_[0] = crop_cx_; preview_key_[1] = crop_cy_; preview_key_[2] = side;
        }
        g.text(px0, cy_, "Pré-visualização", t.text2, ui.font(Type::caption));
        if (preview_) {
            draw_preview(g, {px0, cy_ + ui.px(22), ui.px(96), ui.px(96)});
            draw_preview(g, {px0 + ui.px(112), cy_ + ui.px(22 + 52), ui.px(44), ui.px(44)});
        }
        int32_t by = cy_ + ui.px(136);
        int32_t bs = ui.px(34);
        ui.icon_button({px0, by, bs, bs}, gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_SETTINGS, 311));
        ui.icon_button({px0 + bs + ui.px(4), by, bs, bs}, gfont::ICON_CHEV_RIGHT, Hit::APP, app_ctrl(WIN_SETTINGS, 312));
        ui.icon_button({px0 + 2 * (bs + ui.px(4)), by, bs, bs}, gfont::ICON_CHEV_UP, Hit::APP, app_ctrl(WIN_SETTINGS, 313));
        ui.icon_button({px0 + 3 * (bs + ui.px(4)), by, bs, bs}, gfont::ICON_CHEV_DOWN, Hit::APP, app_ctrl(WIN_SETTINGS, 314));
        int32_t zy = by + bs + ui.px(12);
        char z[24] = "Zoom ";
        kstd::cat_u64(z, static_cast<uint64_t>(zoom_), sizeof(z));
        kstd::strcat_safe(z, "%", sizeof(z));
        g.text(px0, zy, z, t.text2, ui.font(Type::caption));
        ui.icon_button({px0, zy + ui.px(20), bs, bs}, gfont::ICON_MINIMIZE, Hit::APP, app_ctrl(WIN_SETTINGS, 315));
        zoom_rect_ = {px0 + bs + ui.px(8), zy + ui.px(25), kstd::min_i32(ui.px(220), colw - 2 * bs - ui.px(16)), ui.px(24)};
        ui.slider(zoom_rect_, (zoom_ - 100) * 1000 / 300, Hit::APP, app_ctrl(WIN_SETTINGS, 310));
        ui.icon_button({zoom_rect_.right() + ui.px(8), zy + ui.px(20), bs, bs}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_SETTINGS, 316));
        ui.button({px0, zy + ui.px(70), ui.px(150), ui.px(34)}, "Salvar foto", Hit::APP, app_ctrl(WIN_SETTINGS, 320), Ui::Btn::PRIMARY, gfont::ICON_CHECK);
        cy_ += kstd::max_i32(box, ui.px(136) + bs + ui.px(12 + 70 + 34)) + ui.px(16);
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
        ui.toggle(tg, on, Hit::APP, app_ctrl(WIN_SETTINGS, ctrl));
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
            ui.button(c, SC[i], Hit::APP, app_ctrl(WIN_SETTINGS, 110 + i), s.ui_scale == i ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        // rotacao da tela (v1.3): sem acelerometro, a escolha e manual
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
        toggle_row(ui, "Transparência (Mica e Acrylic)", "Barras e menus translúcidos com desfoque", gfont::ICON_SNAP, s.transparency, 120);
        toggle_row(ui, "Animações", "Abrir, fechar e minimizar janelas", gfont::ICON_STAR, s.animations, 121);
        toggle_row(ui, "Ampliação do dock", "Ícones crescem sob o cursor", gfont::ICON_SEARCH, s.dock_magnify, 122);
        save_row(ui);
    }

    void save_row(Ui& ui) {
        cy_ += ui.px(8);
        Rect r = row(ui, "Manter estas configurações", "Grava na NVRAM do UEFI (variável GiraOSEliteCfg)", gfont::ICON_SAVE);
        ui.button({r.right() - ui.px(140), r.y + (r.h - ui.px(32)) / 2, ui.px(120), ui.px(32)}, "Salvar", Hit::APP, app_ctrl(WIN_SETTINGS, 150), Ui::Btn::PRIMARY);
    }

    void page_system(Ui& ui) {
        const BootInfo& bi = *env_.info;
        char v[128];
        header(ui, "Dispositivo");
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
        cy_ += ui.px(10);
        toggle_row(ui, "Mostrar FPS e CPU na barra", "Medidas reais do compositor", gfont::ICON_CPU_GRAPH, env_.settings->show_fps, 123);
        save_row(ui);
    }

    void page_input(Ui& ui) {
        Settings& s = *env_.settings;
        Rect r = row(ui, "Layout do teclado", s.kb_layout == 1 ? "US internacional" : "ABNT2 (Brasil) com teclas mortas", gfont::ICON_KEYBOARD);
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
        header(ui, "Propriedades");
        net::format_ip(n.ip(), v, sizeof(v)); kv(ui, "Endereço IPv4", n.ip() ? v : "—");
        net::format_ip(n.mask(), v, sizeof(v)); kv(ui, "Máscara", n.mask() ? v : "—");
        net::format_ip(n.gateway(), v, sizeof(v)); kv(ui, "Gateway", n.gateway() ? v : "—");
        net::format_ip(n.dns(), v, sizeof(v)); kv(ui, "DNS", n.dns() ? v : "—");
        net::format_mac(n.mac(), v, sizeof(v)); kv(ui, "MAC", n.has_nic() ? v : "—");
        v[0] = 0; kstd::cat_u64(v, n.stats().rx_frames, sizeof(v)); kstd::strcat_safe(v, " recebidos · ", sizeof(v)); kstd::cat_u64(v, n.stats().tx_frames, sizeof(v)); kstd::strcat_safe(v, " enviados", sizeof(v));
        kv(ui, "Quadros", v);
        cy_ += ui.px(10);
        ui.g->text_wrapped({cx_, cy_, cw_, ui.px(60)}, "A pilha de rede do GiraOS (ARP, IPv4, ICMP, UDP, TCP, DHCP, DNS, HTTP e TLS 1.3) usa a placa virtio-net no modo nativo e, no modo firmware, a placa de rede do próprio UEFI (protocolo SNP).", ui.t->text3, ui.font(Type::caption));
        cy_ += ui.px(60);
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
        Rect r = row(ui, "OmniFS (memória)", nullptr, gfont::ICON_DISK, ui.px(92));
        uint64_t used = fs.used_bytes();
        uint64_t cap = kheap().capacity();
        v[0] = 0; kstd::cat_u64(v, used >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB em ", sizeof(v)); kstd::cat_u64(v, fs.used_nodes(), sizeof(v)); kstd::strcat_safe(v, " itens", sizeof(v));
        ui.g->text(r.x + ui.px(58), r.y + ui.px(36), v, ui.t->text3, ui.font(Type::caption));
        Rect bar = {r.x + ui.px(58), r.y + ui.px(60), r.w - ui.px(80), ui.px(8)};
        ui.g->fill_round(bar, ui.px(4), ui.t->dark ? rgba(255, 255, 255, 30) : rgba(0, 0, 0, 20));
        int32_t fw = cap ? static_cast<int32_t>(bar.w * kstd::min_u64(used, cap) / cap) : 0;
        if (fw > 0) ui.g->fill_round({bar.x, bar.y, kstd::max_i32(ui.px(8), fw), bar.h}, ui.px(4), ui.t->accent);
        bool can = hal::can_write_boot_volume();
        r = row(ui, "Volume de boot (/disco)", can ? "Gravação disponível (modo firmware UEFI)" : "Somente leitura no modo nativo", gfont::ICON_SAVE);
        if (can) ui.button({r.right() - ui.px(190), r.y + (r.h - ui.px(32)) / 2, ui.px(170), ui.px(32)}, "Sincronizar /disco", Hit::APP, app_ctrl(WIN_SETTINGS, 170), Ui::Btn::PRIMARY, gfont::ICON_UPLOAD);
        header(ui, "Importado no boot");
        v[0] = 0; kstd::cat_u64(v, env_.info->disk_entry_count, sizeof(v)); kstd::strcat_safe(v, " entradas · ", sizeof(v)); kstd::cat_u64(v, env_.info->disk_total_bytes >> 10, sizeof(v)); kstd::strcat_safe(v, " KiB", sizeof(v));
        kv(ui, "/disco", v);
        kv(ui, "Origem", env_.info->disk_from_subdir ? "pasta giraos_disk do volume de boot" : "raiz do volume de boot");
    }

    void page_about(Ui& ui) {
        Compositor& g = *ui.g;
        Rect r = {cx_, cy_, cw_, ui.px(120)};
        ui.card(r, ui.px(8));
        ui.logo(r.x + ui.px(20), r.y + ui.px(20), ui.px(80));
        g.text(r.x + ui.px(120), r.y + ui.px(24), "GiraOS Elite", ui.t->text, ui.font(Type::title));
        g.text(r.x + ui.px(120), r.y + ui.px(56), "Versão 1.0 “High-End” · C++20 freestanding", ui.t->text2, ui.font(Type::body));
        g.text(r.x + ui.px(120), r.y + ui.px(78), "Sistema operacional autoral, escrito do zero para UEFI.", ui.t->text3, ui.font(Type::caption), r.w - ui.px(140));
        cy_ += r.h + ui.px(10);
        header(ui, "Especificações");
        kv(ui, "Arquiteturas", "x86_64 · ARM64 (ARMv8-A / ARMv9-A) · ARMv7-A");
        kv(ui, "Interface", "GiraGlass: GiraSans/GiraMono, Mica, Acrylic, Snap");
        kv(ui, "Ferramentas", "GiraForge (C/C++/Python/JS), GiraStudio, GiraCompat");
        kv(ui, "Processador", env_.info->cpu_vendor);
    }

    void save() {
        bool ok = hal::save_settings(*env_.info, env_.settings->to_persisted());
        if (env_.desk) env_.desk->notify("Configurações", ok ? "Salvas na NVRAM do UEFI" : "NVRAM indisponível neste firmware", ok ? Tone::OK : Tone::WARN);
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
            // somente descendentes de /disco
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
    Rect    vol_rect_{0, 0, 0, 0}, mouse_rect_{0, 0, 0, 0};
};
