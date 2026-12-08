#pragma once
// GiraOS Elite v4.1 — Central de Notificacoes 100% freestanding em pt-BR.
// Fila circular segura (zero alocacao), modo "Nao perturbe", agrupamento por app,
// dispensa por teclado/clique e curva de transicao cubic ease-out 100-240 ms (sem mola)
// otimizada para Intel Core i3-5005U (sem GPU dedicada).

#include "../include/types.hpp"

namespace notifications_v41 {

enum class Priority : uint8_t {
    Low      = 0,
    Normal   = 1,
    High     = 2,
    Critical = 3
};

enum class Key : uint8_t {
    None = 0,
    Up,
    Down,
    Enter,
    Delete,
    Backspace,
    Escape,
    ClearAll
};

struct Notification {
    uint32_t id           = 0u;
    uint32_t timestamp_ms = 0u;
    uint32_t toast_ttl_ms = 5000u;
    Priority priority     = Priority::Normal;
    bool     read         = false;
    bool     dismissed    = false;
    bool     toast_active = true;
    uint32_t anim_start_ms = 0u;
    bool     anim_closing  = false;
    char     app_id[32]{};
    char     title[64]{};
    char     body[128]{};
};

struct AppGroupSummary {
    char     app_id[32]{};
    char     latest_title[64]{};
    uint32_t latest_timestamp_ms = 0u;
    uint32_t count               = 0u;
    uint32_t unread_count        = 0u;
    bool     collapsed           = false;
};

struct Rect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

namespace detail {

inline uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

// Curva cubic ease-out Q16 em [0..65536], estritamente monotonica, sem mola/overshoot.
inline uint32_t cubic_ease_out_q16(uint32_t elapsed_ms, uint32_t duration_ms) {
    if (duration_ms == 0u || elapsed_ms >= duration_ms) return 65536u;
    const uint64_t inv  = (static_cast<uint64_t>(duration_ms - elapsed_ms) << 16) / duration_ms;
    const uint64_t inv2 = (inv * inv) >> 16;
    const uint64_t inv3 = (inv2 * inv) >> 16;
    return static_cast<uint32_t>(65536u - inv3);
}

inline bool pt_in_rect(int32_t x, int32_t y, const Rect& r) {
    return x >= r.x && x < (r.x + r.w) && y >= r.y && y < (r.y + r.h);
}

inline uint32_t blend_argb(uint32_t dst, uint32_t src, uint32_t a) {
    if (a >= 255u) return src | 0xFF000000u;
    if (a == 0u) return dst;
    const uint32_t ia = 255u - a;
    const uint32_t rb = (src & 0x00FF00FFu) * a + (dst & 0x00FF00FFu) * ia + 0x00800080u;
    const uint32_t g  = (src & 0x0000FF00u) * a + (dst & 0x0000FF00u) * ia + 0x00008000u;
    const uint32_t rb2 = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    const uint32_t g2  = ((g  + ((g  >> 8) & 0x0000FF00u)) >> 8) & 0x0000FF00u;
    return 0xFF000000u | rb2 | g2;
}

inline void fill_rect(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                      const Rect& r, uint32_t argb, uint32_t alpha) {
    if (!fb || r.w <= 0 || r.h <= 0 || alpha == 0u) return;
    const int32_t x0 = kstd::max_i32(0, r.x);
    const int32_t y0 = kstd::max_i32(0, r.y);
    const int32_t x1 = kstd::min_i32(w, r.x + r.w);
    const int32_t y1 = kstd::min_i32(h, r.y + r.h);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = fb + static_cast<size_t>(py) * static_cast<size_t>(stride);
        if (alpha >= 255u) {
            const uint32_t solid = argb | 0xFF000000u;
            for (int32_t px = x0; px < x1; ++px) row[px] = solid;
        } else {
            for (int32_t px = x0; px < x1; ++px) row[px] = blend_argb(row[px], argb, alpha);
        }
    }
}

inline void draw_border(uint32_t* fb, int32_t stride, int32_t w, int32_t h,
                        const Rect& r, uint32_t argb, uint32_t alpha) {
    fill_rect(fb, stride, w, h, {r.x, r.y, r.w, 1}, argb, alpha);
    fill_rect(fb, stride, w, h, {r.x, r.y + r.h - 1, r.w, 1}, argb, alpha);
    fill_rect(fb, stride, w, h, {r.x, r.y, 1, r.h}, argb, alpha);
    fill_rect(fb, stride, w, h, {r.x + r.w - 1, r.y, 1, r.h}, argb, alpha);
}

} // namespace detail

class NotificationCenter {
public:
    static constexpr size_t   CAPACITY            = 32u;
    static constexpr uint32_t MIN_TRANSITION_MS   = 100u;
    static constexpr uint32_t MAX_TRANSITION_MS   = 240u;
    static constexpr int32_t  MIN_TOUCH_TARGET_PX = 44;

    explicit NotificationCenter(uint32_t transition_ms = 180u) {
        set_transition_ms(transition_ms);
    }

    void set_transition_ms(uint32_t ms) {
        transition_ms_ = detail::clamp_u32(ms, MIN_TRANSITION_MS, MAX_TRANSITION_MS);
    }
    uint32_t transition_ms() const { return transition_ms_; }

    // Modo "Nao perturbe"
    void set_do_not_disturb(bool enabled) { dnd_ = enabled; }
    bool is_do_not_disturb() const { return dnd_; }
    void set_allow_critical_in_dnd(bool allow) { allow_critical_in_dnd_ = allow; }
    bool allow_critical_in_dnd() const { return allow_critical_in_dnd_; }

    // Abertura/fechamento do painel lateral com transicao suave (100-240 ms)
    void open_panel(uint32_t now_ms) {
        if (panel_open_) return;
        panel_open_ = true;
        panel_anim_start_ms_ = now_ms;
        // Marca itens como lidos ao abrir a central
        for (size_t i = 0; i < count_; ++i) {
            ring_[slot_at(i)].read = true;
        }
        clamp_focus();
    }

    void close_panel(uint32_t now_ms) {
        if (!panel_open_) return;
        panel_open_ = false;
        panel_anim_start_ms_ = now_ms;
    }

    void toggle_panel(uint32_t now_ms) {
        if (panel_open_) close_panel(now_ms);
        else open_panel(now_ms);
    }

    bool is_panel_open() const { return panel_open_; }

    // Progresso atual do painel em Q16 (0=fechado .. 65536=aberto), cubic ease-out sem mola.
    uint32_t panel_progress_q16(uint32_t now_ms) const {
        const uint32_t elapsed = (now_ms >= panel_anim_start_ms_) ? (now_ms - panel_anim_start_ms_) : 0u;
        const uint32_t ease = detail::cubic_ease_out_q16(elapsed, transition_ms_);
        return panel_open_ ? ease : (65536u - ease);
    }

    // Insere notificacao na fila circular segura; se cheia, descarta a mais antiga.
    uint32_t push(const char* app_id, const char* title, const char* body,
                  uint32_t now_ms, Priority prio = Priority::Normal, uint32_t toast_ttl_ms = 5000u) {
        if (count_ == CAPACITY) {
            // Descarta a mais antiga (head_) com seguranca
            head_ = (head_ + 1u) % CAPACITY;
            --count_;
            ++evicted_count_;
        }
        const size_t tail = (head_ + count_) % CAPACITY;
        Notification& n = ring_[tail];
        n = Notification{};
        n.id = next_id_++;
        n.timestamp_ms = now_ms;
        n.toast_ttl_ms = toast_ttl_ms;
        n.priority = prio;
        n.read = panel_open_;
        n.dismissed = false;
        const bool suppress_toast = dnd_ && !(allow_critical_in_dnd_ && prio == Priority::Critical);
        n.toast_active = !suppress_toast;
        n.anim_start_ms = now_ms;
        n.anim_closing = false;
        kstd::strcpy_safe(n.app_id, (app_id && *app_id) ? app_id : "Sistema", sizeof(n.app_id));
        kstd::strcpy_safe(n.title,  (title && *title)   ? title  : "Notificação", sizeof(n.title));
        kstd::strcpy_safe(n.body,   body ? body : "", sizeof(n.body));
        ++count_;
        clamp_focus();
        return n.id;
    }

    // Atualiza temporizadores de toasts e finaliza dispensa apos termino da transicao.
    void tick(uint32_t now_ms) {
        size_t i = 0u;
        while (i < count_) {
            Notification& n = ring_[slot_at(i)];
            if (n.toast_active && n.toast_ttl_ms > 0u &&
                now_ms >= n.timestamp_ms && (now_ms - n.timestamp_ms) >= n.toast_ttl_ms) {
                n.toast_active = false;
            }
            if (n.anim_closing && now_ms >= n.anim_start_ms &&
                (now_ms - n.anim_start_ms) >= transition_ms_) {
                remove_at(i);
                continue;
            }
            ++i;
        }
        clamp_focus();
    }

    size_t count() const { return count_; }
    size_t evicted_count() const { return evicted_count_; }

    size_t unread_count() const {
        size_t c = 0u;
        for (size_t i = 0; i < count_; ++i) {
            const Notification& n = ring_[slot_at(i)];
            if (!n.read && !n.anim_closing) ++c;
        }
        return c;
    }

    size_t active_toast_count() const {
        if (dnd_ && !allow_critical_in_dnd_) return 0u;
        size_t c = 0u;
        for (size_t i = 0; i < count_; ++i) {
            const Notification& n = ring_[slot_at(i)];
            if (n.toast_active && !n.anim_closing) {
                if (!dnd_ || (allow_critical_in_dnd_ && n.priority == Priority::Critical)) ++c;
            }
        }
        return c;
    }

    // Acesso ordenado do mais recente (idx=0) para o mais antigo (idx=count-1).
    const Notification* get_newest(size_t newest_idx) const {
        if (newest_idx >= count_) return nullptr;
        return &ring_[slot_at(count_ - 1u - newest_idx)];
    }

    bool dismiss_by_id(uint32_t id, uint32_t now_ms, bool immediate = false) {
        for (size_t i = 0; i < count_; ++i) {
            Notification& n = ring_[slot_at(i)];
            if (n.id == id) {
                if (immediate) {
                    remove_at(i);
                } else {
                    n.anim_closing = true;
                    n.toast_active = false;
                    n.dismissed = true;
                    n.anim_start_ms = now_ms;
                }
                clamp_focus();
                return true;
            }
        }
        return false;
    }

    // Agrupamento por aplicativo (ordenado pelo app com notificacao mais recente).
    size_t get_app_groups(AppGroupSummary* out, size_t max_groups) const {
        if (!out || max_groups == 0u) return 0u;
        size_t gcount = 0u;
        // Percorre do mais recente para o mais antigo
        for (size_t k = 0; k < count_; ++k) {
            const Notification& n = ring_[slot_at(count_ - 1u - k)];
            if (n.anim_closing) continue;
            size_t found = gcount;
            for (size_t g = 0; g < gcount; ++g) {
                if (kstd::streq(out[g].app_id, n.app_id)) { found = g; break; }
            }
            if (found == gcount) {
                if (gcount >= max_groups) continue;
                AppGroupSummary& gs = out[gcount++];
                gs = AppGroupSummary{};
                kstd::strcpy_safe(gs.app_id, n.app_id, sizeof(gs.app_id));
                kstd::strcpy_safe(gs.latest_title, n.title, sizeof(gs.latest_title));
                gs.latest_timestamp_ms = n.timestamp_ms;
                gs.count = 1u;
                gs.unread_count = n.read ? 0u : 1u;
                gs.collapsed = is_app_collapsed(n.app_id);
            } else {
                ++out[found].count;
                if (!n.read) ++out[found].unread_count;
            }
        }
        return gcount;
    }

    void toggle_app_collapsed(const char* app_id) {
        if (!app_id || !*app_id) return;
        for (size_t i = 0; i < collapsed_count_; ++i) {
            if (kstd::streq(collapsed_apps_[i], app_id)) {
                // Remove da lista de recolhidos
                for (size_t j = i + 1u; j < collapsed_count_; ++j) {
                    kstd::strcpy_safe(collapsed_apps_[j - 1u], collapsed_apps_[j], 32u);
                }
                --collapsed_count_;
                return;
            }
        }
        if (collapsed_count_ < MAX_COLLAPSED_APPS) {
            kstd::strcpy_safe(collapsed_apps_[collapsed_count_++], app_id, 32u);
        }
    }

    bool is_app_collapsed(const char* app_id) const {
        if (!app_id) return false;
        for (size_t i = 0; i < collapsed_count_; ++i) {
            if (kstd::streq(collapsed_apps_[i], app_id)) return true;
        }
        return false;
    }

    size_t dismiss_app_group(const char* app_id, uint32_t now_ms, bool immediate = false) {
        if (!app_id || !*app_id) return 0u;
        size_t removed = 0u;
        size_t i = 0u;
        while (i < count_) {
            Notification& n = ring_[slot_at(i)];
            if (kstd::streq(n.app_id, app_id)) {
                ++removed;
                if (immediate) {
                    remove_at(i);
                    continue;
                } else {
                    n.anim_closing = true;
                    n.toast_active = false;
                    n.dismissed = true;
                    n.anim_start_ms = now_ms;
                }
            }
            ++i;
        }
        clamp_focus();
        return removed;
    }

    void clear_all() {
        head_ = 0u;
        count_ = 0u;
        focused_idx_ = 0u;
    }

    size_t focused_index() const { return focused_idx_; }

    // Navegacao e dispensa por teclado na Central de Notificacoes.
    bool handle_key(Key key, uint32_t now_ms) {
        switch (key) {
            case Key::Escape:
                if (panel_open_) { close_panel(now_ms); return true; }
                return false;
            case Key::Up:
                if (count_ == 0u) return false;
                focused_idx_ = (focused_idx_ == 0u) ? (count_ - 1u) : (focused_idx_ - 1u);
                return true;
            case Key::Down:
                if (count_ == 0u) return false;
                focused_idx_ = (focused_idx_ + 1u) % count_;
                return true;
            case Key::Delete:
            case Key::Backspace:
            case Key::Enter: {
                const Notification* n = get_newest(focused_idx_);
                if (!n) return false;
                return dismiss_by_id(n->id, now_ms, false);
            }
            case Key::ClearAll:
                clear_all();
                return true;
            default:
                return false;
        }
    }

    // Dispensa e controles por clique (hit-test consistente com render).
    bool handle_click(int32_t x, int32_t y, int32_t screen_w, int32_t screen_h, uint32_t now_ms) {
        if (screen_w <= 0 || screen_h <= 0) return false;
        const Rect panel = panel_rect(screen_w, screen_h, now_ms);
        if (panel_open_ && detail::pt_in_rect(x, y, panel)) {
            const Rect dnd_btn{panel.x + 16, panel.y + 16, 150, MIN_TOUCH_TARGET_PX};
            const Rect clr_btn{panel.x + panel.w - 126, panel.y + 16, 110, MIN_TOUCH_TARGET_PX};
            if (detail::pt_in_rect(x, y, dnd_btn)) {
                dnd_ = !dnd_;
                return true;
            }
            if (detail::pt_in_rect(x, y, clr_btn)) {
                clear_all();
                return true;
            }
            // Hit-test nos cards (mais recente primeiro; alvos de toque >= 44 px)
            const int32_t card_h = 72;
            const int32_t gap = 10;
            int32_t cy = panel.y + 72;
            for (size_t k = 0; k < count_; ++k) {
                if (cy + card_h > panel.y + panel.h - 12) break;
                const Rect close_btn{panel.x + panel.w - 16 - MIN_TOUCH_TARGET_PX,
                                     cy + (card_h - MIN_TOUCH_TARGET_PX) / 2,
                                     MIN_TOUCH_TARGET_PX, MIN_TOUCH_TARGET_PX};
                if (detail::pt_in_rect(x, y, close_btn)) {
                    const Notification* n = get_newest(k);
                    if (n) return dismiss_by_id(n->id, now_ms, false);
                }
                cy += card_h + gap;
            }
            return true;
        }

        // Hit-test em toasts flutuantes (canto superior direito) quando painel fechado
        if (!panel_open_ && (!dnd_ || allow_critical_in_dnd_)) {
            int32_t ty = 16;
            const int32_t th = 72;
            for (size_t k = 0; k < count_; ++k) {
                const Notification* n = get_newest(k);
                if (!n || !n->toast_active || n->anim_closing) continue;
                if (dnd_ && n->priority != Priority::Critical) continue;
                const Rect close_btn{screen_w - 16 - MIN_TOUCH_TARGET_PX,
                                     ty + (th - MIN_TOUCH_TARGET_PX) / 2,
                                     MIN_TOUCH_TARGET_PX, MIN_TOUCH_TARGET_PX};
                if (detail::pt_in_rect(x, y, close_btn)) {
                    return dismiss_by_id(n->id, now_ms, false);
                }
                ty += th + 10;
                if (ty + th > screen_h / 2) break;
            }
        }
        return false;
    }

    Rect panel_rect(int32_t screen_w, int32_t screen_h, uint32_t now_ms) const {
        const int32_t pw = kstd::clamp_i32((screen_w * 26) / 100, 340, 420);
        const int32_t ph = kstd::max_i32(200, screen_h - 32);
        const uint32_t p_q16 = panel_progress_q16(now_ms);
        // Desliza da borda direita com cubic ease-out (sem overshoot)
        const int32_t x_closed = screen_w + 8;
        const int32_t x_open   = screen_w - pw - 16;
        const int32_t cur_x    = x_closed + static_cast<int32_t>((static_cast<int64_t>(x_open - x_closed) * p_q16) >> 16);
        return {cur_x, 16, pw, ph};
    }

    // Renderizador leve em buffer ARGB uint32_t* (sem blur, otimizado para i3-5005U).
    void render(uint32_t* fb, int32_t screen_w, int32_t screen_h,
                uint32_t now_ms, int32_t stride_px = 0, bool dark_mode = true) const {
        if (!fb || screen_w <= 0 || screen_h <= 0) return;
        const int32_t stride = (stride_px > 0) ? stride_px : screen_w;

        const uint32_t bg_panel = dark_mode ? 0xFF1A1E28u : 0xFFF7F8FAu;
        const uint32_t bg_card  = dark_mode ? 0xFF252B38u : 0xFFFFFFFFu;
        const uint32_t border   = dark_mode ? 0xFF3A4256u : 0xFFD0D6E0u;
        const uint32_t accent   = 0xFF3E63DDu; // Indigo Cata-vento
        const uint32_t dnd_col  = dnd_ ? 0xFF844AD6u : border; // Violeta
        const uint32_t close_bg = dark_mode ? 0xFF384052u : 0xFFE2E6EEu;

        const uint32_t p_q16 = panel_progress_q16(now_ms);
        if (p_q16 > 0u) {
            const Rect panel = panel_rect(screen_w, screen_h, now_ms);
            const uint32_t alpha = static_cast<uint32_t>((p_q16 * 242u) >> 16);
            detail::fill_rect(fb, stride, screen_w, screen_h, panel, bg_panel, alpha);
            detail::draw_border(fb, stride, screen_w, screen_h, panel, border, alpha);

            // Botoes do cabecalho: Nao perturbe + Limpar tudo (alvos >= 44 px)
            const Rect dnd_btn{panel.x + 16, panel.y + 16, 150, MIN_TOUCH_TARGET_PX};
            const Rect clr_btn{panel.x + panel.w - 126, panel.y + 16, 110, MIN_TOUCH_TARGET_PX};
            detail::fill_rect(fb, stride, screen_w, screen_h, dnd_btn, dnd_col, alpha);
            detail::fill_rect(fb, stride, screen_w, screen_h, clr_btn, bg_card, alpha);
            detail::draw_border(fb, stride, screen_w, screen_h, clr_btn, border, alpha);

            // Cards de notificacao
            const int32_t card_h = 72;
            const int32_t gap = 10;
            int32_t cy = panel.y + 72;
            for (size_t k = 0; k < count_; ++k) {
                if (cy + card_h > panel.y + panel.h - 12) break;
                const Notification* n = get_newest(k);
                if (!n) continue;
                const uint32_t el = (now_ms >= n->anim_start_ms) ? (now_ms - n->anim_start_ms) : 0u;
                const uint32_t card_q16 = n->anim_closing
                    ? (65536u - detail::cubic_ease_out_q16(el, transition_ms_))
                    : detail::cubic_ease_out_q16(el, transition_ms_);
                const uint32_t card_a = static_cast<uint32_t>((static_cast<uint64_t>(alpha) * card_q16) >> 16);
                const Rect card{panel.x + 16, cy, panel.w - 32, card_h};
                detail::fill_rect(fb, stride, screen_w, screen_h, card, bg_card, card_a);
                detail::draw_border(fb, stride, screen_w, screen_h, card,
                                    (k == focused_idx_) ? accent : border, card_a);
                // Faixa de prioridade a esquerda (Coral / Ambar Sol / Indigo Cata-vento)
                const uint32_t pcol = (n->priority == Priority::Critical) ? 0xFFE05C4Au
                                    : (n->priority == Priority::High)     ? 0xFFE5981Cu : accent;
                detail::fill_rect(fb, stride, screen_w, screen_h, {card.x, card.y, 4, card.h}, pcol, card_a);
                // Botao fechar (alvo >= 44x44 px)
                detail::fill_rect(fb, stride, screen_w, screen_h,
                                  {card.x + card.w - MIN_TOUCH_TARGET_PX,
                                   card.y + (card.h - MIN_TOUCH_TARGET_PX) / 2,
                                   MIN_TOUCH_TARGET_PX, MIN_TOUCH_TARGET_PX},
                                  close_bg, card_a);
                cy += card_h + gap;
            }
        } else if (!dnd_ || allow_critical_in_dnd_) {
            // Toasts flutuantes leves no canto superior direito
            int32_t ty = 16;
            const int32_t tw = 340;
            const int32_t th = 72;
            for (size_t k = 0; k < count_; ++k) {
                const Notification* n = get_newest(k);
                if (!n || !n->toast_active) continue;
                if (dnd_ && n->priority != Priority::Critical) continue;
                const uint32_t el = (now_ms >= n->anim_start_ms) ? (now_ms - n->anim_start_ms) : 0u;
                const uint32_t q16 = n->anim_closing
                    ? (65536u - detail::cubic_ease_out_q16(el, transition_ms_))
                    : detail::cubic_ease_out_q16(el, transition_ms_);
                const int32_t tx = (screen_w + 16) + static_cast<int32_t>(
                    (static_cast<int64_t>((screen_w - tw - 16) - (screen_w + 16)) * q16) >> 16);
                const uint32_t ta = static_cast<uint32_t>((q16 * 244u) >> 16);
                const Rect card{tx, ty, tw, th};
                detail::fill_rect(fb, stride, screen_w, screen_h, card, bg_card, ta);
                detail::draw_border(fb, stride, screen_w, screen_h, card, accent, ta);
                detail::fill_rect(fb, stride, screen_w, screen_h,
                                  {card.x + card.w - MIN_TOUCH_TARGET_PX,
                                   card.y + (card.h - MIN_TOUCH_TARGET_PX) / 2,
                                   MIN_TOUCH_TARGET_PX, MIN_TOUCH_TARGET_PX},
                                  close_bg, ta);
                ty += th + 10;
                if (ty + th > screen_h / 2) break;
            }
        }
    }

private:
    static constexpr size_t MAX_COLLAPSED_APPS = 16u;

    size_t slot_at(size_t logical_idx) const {
        return (head_ + logical_idx) % CAPACITY;
    }

    void remove_at(size_t logical_idx) {
        if (logical_idx >= count_) return;
        for (size_t i = logical_idx; i + 1u < count_; ++i) {
            ring_[slot_at(i)] = ring_[slot_at(i + 1u)];
        }
        --count_;
        if (count_ == 0u) head_ = 0u;
    }

    void clamp_focus() {
        if (count_ == 0u) focused_idx_ = 0u;
        else if (focused_idx_ >= count_) focused_idx_ = count_ - 1u;
    }

    Notification ring_[CAPACITY]{};
    size_t       head_                  = 0u;
    size_t       count_                 = 0u;
    size_t       evicted_count_         = 0u;
    uint32_t     next_id_               = 1u;
    uint32_t     transition_ms_         = 180u;
    bool         dnd_                   = false;
    bool         allow_critical_in_dnd_ = false;
    bool         panel_open_            = false;
    uint32_t     panel_anim_start_ms_   = 0u;
    size_t       focused_idx_           = 0u;
    char         collapsed_apps_[MAX_COLLAPSED_APPS][32]{};
    size_t       collapsed_count_       = 0u;
};

} // namespace notifications_v41
