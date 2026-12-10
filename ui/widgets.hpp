#pragma once
// Kit de controles do GiraOS Elite 1.0 (modo imediato).
// Cada controle desenhado registra seu retangulo "quente"; o mesmo registro
// serve para hover e clique (a geometria do clique nunca diverge do desenho).
#include "compositor.hpp"
#include "../arch/hal.hpp"

enum class Hit : uint8_t {
    NONE, DOCK, WIN_TITLE, WIN_CLOSE, WIN_MIN, WIN_MAX, WIN_BODY, WIN_RESIZE,
    EXP_SIDE, EXP_ROW, EXP_UP, EXP_NEW, EXP_MKDIR, EXP_DEL, EXP_OPEN, EXP_BACK, EXP_FWD, EXP_VIEW, EXP_SEARCH, EXP_SORT,
    TM_ROW, TM_NEW, TM_KILL, TM_PAUSE, TM_TAB, TM_SORT,
    TERM_BODY, LOCK_BTN, OVERLAY_BG, OVERLAY_BODY, OVERLAY_CLOSE, APP_ICON, ARC_EXTRACT, ARC_RUN,
    // v1.0
    MENUBAR_LOGO, MENUBAR_MENU, MENU_ITEM, MENU_BG, STATUS_CC, STATUS_CLOCK, STATUS_NET, STATUS_VOL, STATUS_SEARCH, STATUS_POWER,
    DOCK_START, DOCK_SEARCH, DOCK_SEARCH_TAB, DOCK_SEARCH_WEB, START_APP, START_FILE, START_POWER, START_USER, START_SEARCH, START_ALL, POWER_ITEM,
    SPOT_RESULT, SPOT_BOX, CC_TILE, CC_SLIDER, CC_ACCENT, CC_MEDIA, CC_WALL, CC_POWER,
    SNAP_ZONE, DESK_SWITCH, DESK_ADD, CTX_ITEM, ALTTAB_ITEM, APP, DESKTOP_BG, NOTIF, TASKVIEW_WIN, CAL_DAY,
    // v1.11
    CLIP_ITEM, CLIP_PIN, CLIP_CLEAR, STATUS_REC,
    // v4.0: Flyouts reais de Wi-Fi e Bluetooth na barra
    STATUS_BT,
    // v4.5 GiraLink L1: pilula de status + kill switch do acesso remoto
    STATUS_GIRALINK,
    WIFI_TOGGLE, WIFI_REFRESH, WIFI_NET_CLICK, WIFI_SAVED_CONNECT, WIFI_SAVED_FORGET, WIFI_PASS_OK, WIFI_PASS_CANCEL,
    BT_TOGGLE, BT_REFRESH, BT_PAIR_CLICK, BT_PAN_TOGGLE,
    // v4.1: campo dedicado de senha/PIN na tela de bloqueio
    LOCK_FIELD,
    // v4.5 Wi-Fi/Bluetooth como no Windows/macOS: desconectar, conectar automaticamente,
    // mostrar senha; Bluetooth: remover dispositivo e confirmar/recusar o codigo SSP
    WIFI_DISCONNECT, WIFI_SAVED_AUTO, WIFI_PASS_SHOW, BT_REMOVE, BT_SSP_ACCEPT, BT_SSP_REJECT,
    // v4.6 telas dedicadas de Wi-Fi/Bluetooth em tela cheia (ui/net_pages.hpp): voltar, abrir a
    // tela a partir do flyout, "conectar automaticamente" do dialogo de senha, desconectar BT
    PAGE_BACK, PAGE_OPEN, PAGE_WIFI_DLG_AUTO, PAGE_BT_DISCONNECT,
    // v4.6 WPS no dialogo de senha da tela cheia: botao do roteador (PBC) e PIN de 8 digitos
    PAGE_WIFI_WPS_PBC, PAGE_WIFI_WPS_PIN,
    // v4.6 WPS: o GiraOS gera o PIN (digitado no roteador, em "adicionar aparelho por PIN")
    PAGE_WIFI_WPS_GENPIN,
    // v4.6 "Outra rede (oculta)": abre o dialogo; os dois campos do dialogo (nome e senha) recebem foco por toque
    PAGE_WIFI_HIDDEN, PAGE_WIFI_FIELD_SSID, PAGE_WIFI_FIELD_PASS
};

// v1.13: rotulo/papel p/ Narrador. v4.5 a11y: estado (selecionado) e valor (deslizante 0..1000, -1 = sem
// valor) para a arvore de acessibilidade (ui/a11y.hpp); 'full' = retangulo antes do recorte (auditoria de corte).
struct HotRect { Rect r; Hit kind; int32_t arg; char label[64] = ""; uint8_t role = 0; uint8_t state = 0; int16_t value = -1; Rect full{0, 0, 0, 0}; };
enum : uint8_t { ROLE_NONE = 0, ROLE_BUTTON, ROLE_TOGGLE_ON, ROLE_TOGGLE_OFF, ROLE_SLIDER, ROLE_TAB };
// HSTATE_FLOATING: sobreposicao flutuante de proposito (mascote, bilhete) — a auditoria de sobreposicao a ignora
enum : uint8_t { HSTATE_SELECTED = 1, HSTATE_FLOATING = 2 };
struct HitId {
    Hit kind = Hit::NONE; int32_t arg = 0;
    bool operator==(const HitId& o) const { return kind == o.kind && arg == o.arg; }
    bool operator!=(const HitId& o) const { return !(*this == o); }
};

// Contexto de desenho compartilhado por desktop e aplicativos.
struct Ui {
    Compositor* g = nullptr;
    const Theme* t = nullptr;
    int32_t pct = 100;            // escala da interface (100..200)
    uint64_t now_ms = 0;
    HotRect* hot_list = nullptr;
    int32_t* hot_count = nullptr;
    int32_t  hot_max = 0;
    HitId    hover{};
    HitId    pressed{};
    bool     animations = true;
    const char* next_label = nullptr;   // v1.13: o proximo hot() leva este rotulo (Narrador)
    uint8_t     next_role = 0;
    uint8_t     next_state = 0;         // v4.5 a11y: HSTATE_* do proximo hot()
    int16_t     next_value = -1;        // v4.5 a11y: valor 0..1000 do proximo hot() (deslizante)
    // v4.5 a11y: auditoria de corte de rotulos (botao/guia cujo texto nao coube e ganhou "...")
    int32_t     clipped_labels = 0;
    char        last_clipped[40] = "";
    void note_clip(const char* label, int32_t need, int32_t avail) {
        if (label && *label && need > avail) { ++clipped_labels; kstd::strcpy_safe(last_clipped, label, sizeof(last_clipped)); }
    }

    // v4.5 a11y: controle sem rotulo herda o texto visivel desenhado dentro dele
    static void name_from_text(void* ctx, int32_t x, int32_t y, int32_t h, const char* s) {
        Ui* u = static_cast<Ui*>(ctx);
        if (!u->hot_list || !u->hot_count) return;
        int32_t cx = x + 1, cy = y + h / 2;
        for (int32_t i = *u->hot_count - 1, k = 0; i >= 0 && k < 24; --i, ++k) {
            HotRect& hr = u->hot_list[i];
            if (!hr.r.contains(cx, cy)) continue;
            if (!hr.label[0]) {
                const char* p = s;
                while (*p == ' ') ++p;
                char buf[64]; size_t n = 0;
                while (*p && *p != '\n' && n + 1 < sizeof(buf)) buf[n++] = *p++;
                if (*p && (static_cast<uint8_t>(*p) & 0xC0) == 0x80) {   // nao parte UTF-8 ao truncar
                    while (n && (static_cast<uint8_t>(buf[n - 1]) & 0xC0) == 0x80) --n;
                    if (n) --n;
                }
                buf[n] = 0;
                if (n) kstd::strcpy_safe(hr.label, buf, sizeof(hr.label));
            }
            return;   // o controle mais recente que contem o texto decide
        }
    }
    void attach_text_names() { if (g) { g->text_sink = &Ui::name_from_text; g->text_sink_ctx = this; } }
    void detach_text_names() { if (g) { g->text_sink = nullptr; g->text_sink_ctx = nullptr; } }

    int32_t px(int32_t v) const { return (v * pct + 50) / 100; }
    Font font(const Font& base) const { Font f = base; f.size = static_cast<uint16_t>((base.size * pct + 50) / 100); return f; }
    Font font(uint16_t size, Weight w = Weight::REGULAR, bool mono = false) const { return font(Font{size, w, mono}); }

    bool hot(Rect r, Hit kind, int32_t arg = 0) {
        if (!hot_list || !hot_count || *hot_count >= hot_max) return is_hover(kind, arg);
        Rect v = r.intersect(g->clip());
        if (!v.empty()) {
            HotRect& h = hot_list[(*hot_count)++];
            h.r = v; h.full = r; h.kind = kind; h.arg = arg; h.role = next_role; h.state = next_state; h.value = next_value;
            kstd::strcpy_safe(h.label, next_label ? next_label : "", sizeof(h.label));
        }
        next_label = nullptr; next_role = 0; next_state = 0; next_value = -1;
        return is_hover(kind, arg);
    }
    bool is_hover(Hit k, int32_t arg = 0) const { return hover.kind == k && hover.arg == arg; }
    bool is_pressed(Hit k, int32_t arg = 0) const { return pressed.kind == k && pressed.arg == arg; }

    // ---------------------------------------------------------------- controles
    enum class Btn : uint8_t { PRIMARY, SECONDARY, SUBTLE, DANGER };

    void button(Rect r, const char* label, Hit k, int32_t arg = 0, Btn style = Btn::SECONDARY, uint16_t icon_id = 0xFFFF, bool enabled = true) {
        if (label && *label) next_label = label;   // so icone: mantem o nome dado pelo app (Narrador)
        next_role = ROLE_BUTTON;
        bool hv = enabled && hot(r, k, arg);
        if (!enabled) { next_label = nullptr; next_role = 0; next_state = 0; next_value = -1; }   // desabilitado: nao vaza rotulo
        bool pr = hv && is_pressed(k, arg);
        int32_t rad = px(6);
        Color fill, fg, border = with_alpha(t->text, 0);
        switch (style) {
            case Btn::PRIMARY: fill = pr ? darken(t->accent, 30) : (hv ? t->accent_hover : t->accent); fg = t->on_accent; break;
            case Btn::DANGER:  fill = pr ? darken(t->red, 30) : (hv ? lighten(t->red, 30) : t->red); fg = rgba(255, 255, 255); break;
            case Btn::SUBTLE:  fill = pr ? t->press : (hv ? t->hover : with_alpha(t->text, 0)); fg = t->text; break;
            default:           fill = pr ? t->card : (hv ? t->card_hover : t->card); fg = t->text; border = t->border; break;
        }
        if (!enabled) { fill = with_alpha(fill, 90); fg = t->text3; }
        if (fill.a) g->fill_round(r, rad, fill);
        if (border.a) g->stroke_round(r, rad, border);
        Font f = font(Type::body_med);
        int32_t isz = px(16);
        int32_t tw = label && *label ? g->text_width(label, f) : 0;
        // v4.5 a11y: em escala alta o rotulo tem prioridade — sai o icone, depois a fonte desce um passo
        const int32_t avail = r.w - px(10);
        if (tw && icon_id != 0xFFFF && tw + isz + px(6) > avail) icon_id = 0xFFFF;
        if (tw > avail) { Font fs = font(Type::caption_med); int32_t ts = g->text_width(label, fs); if (ts < tw) { f = fs; tw = ts; } }
        int32_t total = tw + (icon_id != 0xFFFF ? isz + (tw ? px(6) : 0) : 0);
        int32_t x = r.x + (r.w - total) / 2;
        if (x < r.x + px(6)) x = r.x + px(6);
        if (icon_id != 0xFFFF) { g->icon(x, r.y + (r.h - isz) / 2, isz, icon_id, fg); x += isz + px(6); }
        if (tw) { note_clip(label, tw, r.right() - x - px(4)); g->text(x, g->vcenter(r, f), label, fg, f, r.right() - x - px(4)); }
    }

    void icon_button(Rect r, uint16_t icon_id, Hit k, int32_t arg = 0, bool active = false, Color tint = {0, 0, 0, 0}) {
        bool hv = hot(r, k, arg);
        if (active) g->fill_round(r, px(6), t->accent_soft);
        else if (hv) g->fill_round(r, px(6), is_pressed(k, arg) ? t->press : t->hover);
        int32_t isz = kstd::min_i32(r.w, r.h) * 55 / 100;
        g->icon_center(r, isz, icon_id, tint.a ? tint : (active ? t->accent_text : t->text));
    }

    // Interruptor estilo iOS/Win11.
    void toggle(Rect r, bool on, Hit k, int32_t arg = 0, const char* label = nullptr) {
        if (label) next_label = label;
        next_role = on ? ROLE_TOGGLE_ON : ROLE_TOGGLE_OFF;
        bool hv = hot(r, k, arg);
        int32_t h = kstd::min_i32(r.h, px(22)), w = h * 2 - px(4);
        Rect tr = {r.x, r.y + (r.h - h) / 2, w, h};
        g->fill_round(tr, h / 2, on ? (hv ? t->accent_hover : t->accent) : (t->dark ? rgba(80, 80, 88) : rgba(200, 200, 206)));
        float kr = h * 0.5f - px(3);
        float kx = on ? tr.right() - h * 0.5f : tr.x + h * 0.5f;
        g->fill_circle(kx, tr.y + h * 0.5f, kr, rgba(255, 255, 255));
    }

    // Controle deslizante (valor 0..1000); o desktop converte o clique em valor.
    void slider(Rect r, int32_t value, Hit k, int32_t arg = 0, uint16_t icon_id = 0xFFFF, bool enabled = true) {
        if (enabled) { next_role = ROLE_SLIDER; next_value = static_cast<int16_t>(kstd::clamp_i32(value, 0, 1000)); hot(r, k, arg); }
        else { next_label = nullptr; next_role = 0; next_state = 0; next_value = -1; }
        int32_t x0 = r.x, w = r.w;
        if (icon_id != 0xFFFF) { g->icon(r.x, r.y + (r.h - px(18)) / 2, px(18), icon_id, enabled ? t->text2 : t->text3); x0 += px(26); w -= px(26); }
        int32_t th = px(4);
        Rect track = {x0, r.y + (r.h - th) / 2, w, th};
        g->fill_round(track, th / 2, t->dark ? rgba(255, 255, 255, enabled ? 40 : 20) : rgba(0, 0, 0, enabled ? 30 : 16));
        if (!enabled) return;
        int32_t fillw = static_cast<int32_t>((static_cast<int64_t>(w) * kstd::clamp_i32(value, 0, 1000)) / 1000);
        if (fillw > 0) g->fill_round({track.x, track.y, fillw, th}, th / 2, t->accent);
        float kx = static_cast<float>(track.x + fillw), ky = track.y + th * 0.5f;
        g->fill_circle(kx, ky + px(1), static_cast<float>(px(9)), rgba(0, 0, 0, 50));
        g->fill_circle(kx, ky, static_cast<float>(px(9)), rgba(255, 255, 255));
        g->fill_circle(kx, ky, static_cast<float>(px(4)), t->accent);
    }
    static int32_t slider_value(Rect r, int32_t mx, bool has_icon, int32_t pct) {
        int32_t x0 = r.x + (has_icon ? (26 * pct + 50) / 100 : 0), w = r.w - (has_icon ? (26 * pct + 50) / 100 : 0);
        if (w <= 0) return 0;
        return kstd::clamp_i32(static_cast<int32_t>((static_cast<int64_t>(mx - x0) * 1000) / w), 0, 1000);
    }

    // Campo de texto de uma linha (o conteudo e editado por quem chama).
    void text_field(Rect r, const char* text, const char* placeholder, bool focused, uint16_t icon_id = 0xFFFF, bool caret_on = true) {
        g->fill_round(r, px(7), t->input);
        g->stroke_round(r, px(7), focused ? t->focus_ring : t->border, focused ? 1.6f : 1.0f);
        int32_t x = r.x + px(10);
        if (icon_id != 0xFFFF) { g->icon(x, r.y + (r.h - px(16)) / 2, px(16), icon_id, t->text3); x += px(24); }
        Font f = font(Type::body);
        int32_t ty = g->vcenter(r, f);
        Rect saved = g->clip();
        g->set_clip(Rect{x, r.y, r.right() - x - px(8), r.h}.intersect(saved));
        int32_t avail = r.right() - x - px(10);
        int32_t tw = g->text_width(text, f);
        int32_t sx = tw > avail ? x - (tw - avail) : x;  // mostra o fim quando nao cabe
        int32_t ex = x;
        if (text && *text) ex = g->text(sx, ty, text, t->text, f);
        else if (placeholder) g->text(x, ty, placeholder, t->text3, f);
        if (focused && caret_on) g->fill_rect(ex + px(1), r.y + (r.h - px(16)) / 2, kstd::max_i32(1, px(2) - 1) + 1, px(16), t->accent);
        g->set_clip(saved);
    }

    // Linha de lista com selecao/hover arredondados (estilo Win11/macOS).
    void row_bg(Rect r, bool selected, bool hovered, bool focused_list = true) {
        if (selected) g->fill_round(r, px(6), focused_list ? t->selected : t->hover);
        else if (hovered) g->fill_round(r, px(6), t->hover);
        if (selected && focused_list) g->fill_round({r.x + px(1), r.y + r.h / 4, px(3), r.h / 2}, px(2), t->accent);
    }

    // Barra de rolagem fina (somente indicacao).
    void scrollbar(Rect track, int32_t total, int32_t visible, int32_t offset) {
        if (total <= visible || total <= 0) return;
        int32_t th = kstd::max_i32(px(24), track.h * visible / total);
        int32_t ty = track.y + (track.h - th) * offset / kstd::max_i32(1, total - visible);
        g->fill_round({track.x, ty, track.w, th}, track.w / 2, t->dark ? rgba(255, 255, 255, 70) : rgba(0, 0, 0, 60));
    }

    // Controle segmentado (abas).
    void segmented(Rect r, const char* const* labels, int32_t n, int32_t sel, Hit k, int32_t arg0 = 0) {
        g->fill_round(r, px(7), t->dark ? rgba(255, 255, 255, 14) : rgba(0, 0, 0, 12));
        int32_t w = r.w / kstd::max_i32(1, n);
        Font f = font(Type::body_med);
        for (int32_t i = 0; i < n; ++i) {
            Rect c = {r.x + i * w + px(2), r.y + px(2), w - px(4), r.h - px(4)};
            next_label = labels[i]; next_role = ROLE_TAB; next_state = i == sel ? HSTATE_SELECTED : 0;
            bool hv = hot(c, k, arg0 + i);
            Font fl = f;   // v4.5 a11y: guia apertada desce um passo de fonte antes de cortar
            if (g->text_width(labels[i], fl) > c.w - px(4)) fl = font(Type::caption_med);
            note_clip(labels[i], g->text_width(labels[i], fl), c.w);
            if (i == sel) { g->fill_round(c, px(5), t->dark ? rgba(255, 255, 255, 34) : rgba(255, 255, 255)); }
            else if (hv) g->fill_round(c, px(5), t->hover);
            g->text_center(c, labels[i], i == sel ? t->text : t->text2, fl);
        }
    }

    // Cabecalho de secao (texto pequeno em caixa alta).
    void section(int32_t x, int32_t y, const char* label) { g->text(x, y, label, t->text3, font(11, Weight::SEMIBOLD)); }

    // Cartao (superficie elevada).
    void card(Rect r, int32_t radius = -1) {
        int32_t rad = radius < 0 ? px(10) : radius;
        g->fill_round(r, rad, t->card);
        g->stroke_round(r, rad, t->border);
    }

    // Icone de aplicativo: "squircle" com degrade + glifo branco.
    void app_icon(Rect r, uint16_t icon_id, Color top, Color bottom, bool shadow = true) {
        int32_t rad = r.w * 23 / 100;
        if (shadow) g->shadow(r, rad, kstd::max_i32(2, r.w / 8), 70, kstd::max_i32(1, r.w / 24));
        g->fill_round_vgradient(r, rad, top, bottom);
        g->fill_round({r.x + 1, r.y + 1, r.w - 2, r.h / 2}, rad, rgba(255, 255, 255, 22), corner::TOP);
        g->stroke_round(r, rad, rgba(255, 255, 255, 36));
        int32_t isz = r.w * 58 / 100;
        g->icon(r.x + (r.w - isz) / 2, r.y + (r.h - isz) / 2, isz, icon_id, rgba(255, 255, 255), r.w >= 40 ? Weight::SEMIBOLD : Weight::REGULAR);
    }

    // Logotipo colorido (catavento de 4 pas).
    void logo(int32_t x, int32_t y, int32_t size) {
        Color c[4] = {t->accent, rgba(175, 82, 222), rgba(255, 55, 135), rgba(50, 200, 210)};
        for (int k = 0; k < 4; ++k) g->icon(x, y, size, static_cast<uint16_t>(gfont::ICON_LOGO_B0 + k), c[k]);
    }
};

