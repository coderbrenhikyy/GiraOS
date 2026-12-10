#pragma once
// Telefone (v2.6): teclado com busca T9 na agenda enquanto digita, historico
// (feitas/recebidas/perdidas), tela de chamada com cronometro, DTMF, USSD
// (*222# etc.) e numeros de emergencia que funcionam sem chip.
#include "../app_base.hpp"
#include "../line_edit.hpp"
#include "../telefonia_central.hpp"

class TelefoneApp final : public App {
public:
    enum Ctrl : int32_t { C_TAB = 1, C_TECLA = 10, C_APAGAR = 30, C_LIGAR = 31, C_DESLIGAR = 32, C_ATENDER = 33, C_SUG = 40, C_HIST = 60 };
    static constexpr const char* TECLAS = "123456789*0#";
    static constexpr const char* LETRAS[12] = {"", "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ", "", "+", ""};

    bool animating() const override { return em_chamada(); }
    void tick(uint64_t now) override { now_ = now; }
    void set_numero(const char* n) { num_.set(n); tab_ = 0; }

    bool key(const InputEvent& ev) override {
        if (ev.key == Key::ENTER) { ligar(); return true; }
        if (ev.key == Key::ESC && em_chamada()) { telefonia::central().desligar(); return true; }
        num_.focus = true;
        auto ok = [](uint32_t c) { return (c >= '0' && c <= '9') || c == '*' || c == '#' || c == '+'; };
        int r = num_.key(ev, ok);
        if (r == 1 && ev.key == Key::CHAR && em_chamada() && ok(ev.cp)) telefonia::central().modem().dtmf(static_cast<char>(ev.cp));
        if (r) { redraw(); return true; }
        return false;
    }
    void click(int32_t c, int32_t, int32_t) override {
        telefonia::Central& ce = telefonia::central();
        if (c >= C_TAB && c < C_TAB + 2) tab_ = c - C_TAB;
        else if (c >= C_TECLA && c < C_TECLA + 12) {
            char k = TECLAS[c - C_TECLA];
            if (num_.len < 30) { num_.buf[num_.len++] = k; num_.buf[num_.len] = 0; }
            if (em_chamada()) ce.modem().dtmf(k);
        } else if (c == C_APAGAR) { if (num_.len) num_.buf[--num_.len] = 0; }
        else if (c == C_LIGAR) ligar();
        else if (c == C_DESLIGAR) ce.desligar();
        else if (c == C_ATENDER) ce.atender();
        else if (c >= C_SUG && c < C_SUG + 6 && c - C_SUG < nsug_) {
            if (const contatos::Contact* k = ce.agenda().by_id(sug_[c - C_SUG]); k && k->ntel) num_.set(k->tel[0].num);
        } else if (c >= C_HIST && c < C_HIST + 40) {
            size_t n = ce.ligs().size; int i = c - C_HIST;
            if (static_cast<size_t>(i) < n) { num_.set(ce.ligs()[n - 1 - static_cast<size_t>(i)].num); tab_ = 0; }
        }
        redraw();
    }
    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 40); redraw(); }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        telefonia::Central& ce = telefonia::central();
        if (em_chamada()) { chamada(ui, b, ce); return; }
        int32_t pad = ui.px(14);
        static constexpr const char* AB[2] = {"Teclado", "Recentes"};
        Rect seg{b.x + pad, b.y + ui.px(10), kstd::min_i32(ui.px(260), b.w - 2 * pad), ui.px(30)};
        ui.segmented(seg, AB, 2, tab_, Hit::APP, app_ctrl(WIN_TELEFONE, C_TAB));
        status_linha(ui, {seg.right() + ui.px(10), seg.y, b.right() - seg.right() - ui.px(10) - pad, seg.h}, ce);
        Rect body{b.x, seg.bottom() + ui.px(8), b.w, b.bottom() - seg.bottom() - ui.px(8)};
        if (tab_ == 0) teclado(ui, body, ce); else recentes(ui, body, ce);
        (void)g;
    }

private:
    bool em_chamada() const {
        modem::Call c = telefonia::central().st().call;
        return c != modem::Call::LIVRE && c != modem::Call::ENCERRADA;
    }
    void ligar() {
        telefonia::Central& ce = telefonia::central();
        if (!num_.len) { if (ce.ligs().size) num_.set(ce.ligs()[ce.ligs().size - 1].num); return; }   // rediscagem
        if (num_.buf[0] == '*' || (num_.buf[0] == '#' && num_.buf[num_.len - 1] == '#')) { ce.modem().ussd(num_.buf); aviso_ = "Código enviado à operadora."; return; }
        if (!ce.tem_modem()) { aviso_ = ce.st().present ? "Sem sinal." : "Nenhum modem celular conectado (COM2 ou USB)."; return; }
        aviso_ = ce.ligar(num_.buf) ? "" : "Não foi possível discar.";
    }
    void status_linha(Ui& ui, Rect r, telefonia::Central& ce) {
        const Theme& t = *ui.t;
        const modem::Status& s = ce.st();
        char l[120];
        if (!ce.tem_modem()) kstd::strcpy_safe(l, "Sem modem · emergência e GiraLink disponíveis", sizeof(l));
        else {
            kstd::strcpy_safe(l, operadoras::nome_exibicao(s.op), sizeof(l));
            if (s.gen) { kstd::strcat_safe(l, " · ", sizeof(l)); kstd::cat_u64(l, static_cast<uint64_t>(s.gen), sizeof(l)); kstd::strcat_safe(l, "G", sizeof(l)); }
            kstd::strcat_safe(l, " · ", sizeof(l)); kstd::cat_i64(l, s.dbm, sizeof(l)); kstd::strcat_safe(l, " dBm", sizeof(l));
        }
        for (int i = 0; i < 4; ++i) {
            int32_t bh = ui.px(5 + i * 4);
            ui.g->fill_round({r.right() - ui.px(34) + i * ui.px(8), r.cy() + ui.px(10) - bh, ui.px(5), bh}, ui.px(1), i < s.barras ? t.text : t.text3);
        }
        ui.g->text_right(r.right() - ui.px(42), r.y + ui.px(8), l, t.text2, ui.font(Type::caption));
    }
    void teclado(Ui& ui, Rect r, telefonia::Central& ce) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        // numero digitado
        char fmt[48]; if (num_.len >= 8) operadoras::formata_br(num_.buf, fmt, sizeof(fmt)); else kstd::strcpy_safe(fmt, num_.buf, sizeof(fmt));
        g.text_center({r.x, r.y + ui.px(8), r.w, ui.px(40)}, num_.len ? fmt : "Digite um número ou nome", num_.len ? t.text : t.text3, num_.len ? ui.font(Type::title_lg) : ui.font(Type::body));
        // identificacao / sugestoes T9
        nsug_ = num_.len ? ce.agenda().search(num_.buf, sug_, 3) : 0;
        int32_t y = r.y + ui.px(52);
        if (num_.len && operadoras::emergencia(num_.buf)) { g.text_center({r.x, y, r.w, ui.px(18)}, "Número de emergência — liga mesmo sem chip", t.red, ui.font(Type::body_med)); y += ui.px(22); }
        for (int i = 0; i < nsug_; ++i) {
            const contatos::Contact* k = ce.agenda().by_id(sug_[i]); if (!k) continue;
            Rect s{r.x + r.w / 2 - ui.px(170), y, ui.px(340), ui.px(26)};
            ui.row_bg(s, false, ui.hot(s, Hit::APP, app_ctrl(WIN_TELEFONE, C_SUG + i)));
            char l[100]; kstd::strcpy_safe(l, k->fn, sizeof(l)); if (k->ntel) { kstd::strcat_safe(l, "  ", sizeof(l)); char f2[32]; operadoras::formata_br(k->tel[0].num, f2, sizeof(f2)); kstd::strcat_safe(l, f2, sizeof(l)); }
            g.text_center(s, l, t.accent, ui.font(Type::body_med));
            y += ui.px(28);
        }
        if (aviso_[0]) { g.text_center({r.x, y, r.w, ui.px(18)}, aviso_, t.orange, ui.font(Type::caption)); }
        // teclas 3x4
        int32_t kw = ui.px(76), gap = ui.px(18);
        int32_t gx = r.x + (r.w - (3 * kw + 2 * gap)) / 2, gy = kstd::max_i32(y + ui.px(24), r.bottom() - ui.px(400));
        for (int i = 0; i < 12; ++i) {
            Rect k{gx + (i % 3) * (kw + gap), gy + (i / 3) * (kw + ui.px(10)), kw, kw};
            bool hv = ui.hot(k, Hit::APP, app_ctrl(WIN_TELEFONE, C_TECLA + i));
            g.fill_circle(static_cast<float>(k.cx()), static_cast<float>(k.cy()), static_cast<float>(kw / 2), hv ? t.card_hover : t.card);
            char d[2] = {TECLAS[i], 0};
            g.text_center({k.x, k.y + ui.px(12), k.w, ui.px(30)}, d, t.text, ui.font(Type::title_lg));
            g.text_center({k.x, k.y + ui.px(46), k.w, ui.px(14)}, LETRAS[i], t.text3, ui.font(Type::caption));
        }
        int32_t by = gy + 4 * (kw + ui.px(10));
        Rect call{gx + kw + gap, by, kw, kw};
        bool hv = ui.hot(call, Hit::APP, app_ctrl(WIN_TELEFONE, C_LIGAR));
        g.fill_circle(static_cast<float>(call.cx()), static_cast<float>(call.cy()), static_cast<float>(kw / 2), hv ? mix(t.green, rgba(255, 255, 255), 30) : t.green);
        g.icon_center(call, ui.px(34), gfont::ICON_PHONE, rgba(255, 255, 255));
        if (num_.len) {
            Rect del{gx + 2 * (kw + gap), by, kw, kw};
            ui.icon_button(del.inset(ui.px(16)), gfont::ICON_CHEV_LEFT, Hit::APP, app_ctrl(WIN_TELEFONE, C_APAGAR));
        }
    }
    void recentes(Ui& ui, Rect r, telefonia::Central& ce) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const kvec<telefonia::Lig>& L = ce.ligs();
        if (!L.size) { g.text_center({r.x, r.y + ui.px(60), r.w, ui.px(20)}, "Nenhuma chamada ainda.", t.text3, ui.font(Type::body)); return; }
        int32_t pad = ui.px(14);
        // clamp antes de desenhar: o quadro mostrado sempre bate com scroll_
        int32_t n = kstd::min_i32(static_cast<int32_t>(L.size), 40);
        int32_t content_h = n * (ui.px(46) + ui.px(4)) - ui.px(4);
        scroll_ = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, content_h - r.h));
        Rect saved = g.clip();
        g.set_clip(r.intersect(saved));
        int32_t y = r.y - scroll_;
        for (size_t i = 0; i < L.size && i < 40 && y < r.bottom(); ++i) {
            const telefonia::Lig& l = L[L.size - 1 - i];
            Rect row{r.x + pad, y, r.w - 2 * pad, ui.px(46)};
            ui.row_bg(row, false, ui.hot(row, Hit::APP, app_ctrl(WIN_TELEFONE, C_HIST + static_cast<int32_t>(i))));
            char nome[64]; ce.nome_de(l.num, nome, sizeof(nome));
            Color c = l.tipo == telefonia::TipoLig::PERDIDA ? t.red : t.text;
            g.text(row.x + ui.px(40), row.y + ui.px(6), nome, c, ui.font(Type::body_bold));
            static constexpr const char* TP[3] = {"Feita", "Recebida", "Perdida"};
            char sub[64]; kstd::strcpy_safe(sub, TP[static_cast<int>(l.tipo)], sizeof(sub));
            if (l.dur_s) { kstd::strcat_safe(sub, " · ", sizeof(sub)); kstd::cat_u64(sub, l.dur_s / 60, sizeof(sub)); kstd::strcat_safe(sub, ":", sizeof(sub)); kstd::cat_u64_pad(sub, l.dur_s % 60, 2, sizeof(sub)); }
            g.text(row.x + ui.px(40), row.y + ui.px(25), sub, t.text3, ui.font(Type::caption));
            g.icon(row.x + ui.px(10), row.y + ui.px(13), ui.px(18), gfont::ICON_PHONE, c);
            wallclock::DateTime d = wallclock::from_epoch(l.t - 3 * 3600);
            char hm[24] = ""; kstd::cat_u64_pad(hm, d.day, 2, sizeof(hm)); kstd::strcat_safe(hm, "/", sizeof(hm)); kstd::cat_u64_pad(hm, d.month, 2, sizeof(hm));
            kstd::strcat_safe(hm, " ", sizeof(hm)); kstd::cat_u64_pad(hm, d.hour, 2, sizeof(hm)); kstd::strcat_safe(hm, ":", sizeof(hm)); kstd::cat_u64_pad(hm, d.minute, 2, sizeof(hm));
            g.text_right(row.right() - ui.px(12), row.y + ui.px(15), hm, t.text3, ui.font(Type::caption));
            y += row.h + ui.px(4);
        }
        g.set_clip(saved);
    }
    void chamada(Ui& ui, Rect b, telefonia::Central& ce) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const modem::Status& s = ce.st();
        g.vgradient(b, rgba(24, 40, 52), rgba(8, 12, 18));
        char nome[64]; ce.nome_de(s.call_num, nome, sizeof(nome));
        float pulse = 0.5f + 0.5f * static_cast<float>(kmath::sin(static_cast<double>(now_ % 2000) / 2000.0 * 2 * kmath::PI));
        float cx = static_cast<float>(b.cx()), cy = static_cast<float>(b.y + ui.px(140));
        g.fill_circle(cx, cy, static_cast<float>(ui.px(56)) + pulse * ui.px(10), rgba(80, 200, 140, static_cast<uint8_t>(40 + 40 * pulse)));
        g.fill_circle(cx, cy, static_cast<float>(ui.px(52)), rgba(60, 70, 84));
        char ini[4] = {nome[0], 0}; g.text_center({b.x, static_cast<int32_t>(cy) - ui.px(20), b.w, ui.px(40)}, ini, rgba(255, 255, 255), ui.font(Type::title_lg));
        g.text_center({b.x, b.y + ui.px(210), b.w, ui.px(30)}, nome, rgba(255, 255, 255), ui.font(Type::title));
        const char* est = s.call == modem::Call::DISCANDO ? "Discando…" : s.call == modem::Call::CHAMANDO ? "Chamando…" : s.call == modem::Call::RECEBENDO ? "Chamada recebida" : s.call == modem::Call::EM_ESPERA ? "Em espera" : nullptr;
        char tm[32];
        if (!est) { uint64_t sec = s.call_start_ms && now_ > s.call_start_ms ? (now_ - s.call_start_ms) / 1000 : 0; tm[0] = 0; kstd::cat_u64(tm, sec / 60, sizeof(tm)); kstd::strcat_safe(tm, ":", sizeof(tm)); kstd::cat_u64_pad(tm, sec % 60, 2, sizeof(tm)); est = tm; }
        g.text_center({b.x, b.y + ui.px(244), b.w, ui.px(20)}, est, rgba(200, 220, 230), ui.font(Type::body_med));
        int32_t kw = ui.px(72);
        if (s.call == modem::Call::RECEBENDO) {
            Rect a{b.cx() - kw - ui.px(40), b.bottom() - ui.px(130), kw, kw};
            ui.hot(a, Hit::APP, app_ctrl(WIN_TELEFONE, C_ATENDER));
            g.fill_circle(static_cast<float>(a.cx()), static_cast<float>(a.cy()), static_cast<float>(kw / 2), t.green);
            g.icon_center(a, ui.px(30), gfont::ICON_PHONE, rgba(255, 255, 255));
        }
        Rect h{s.call == modem::Call::RECEBENDO ? b.cx() + ui.px(40) : b.cx() - kw / 2, b.bottom() - ui.px(130), kw, kw};
        ui.hot(h, Hit::APP, app_ctrl(WIN_TELEFONE, C_DESLIGAR));
        g.fill_circle(static_cast<float>(h.cx()), static_cast<float>(h.cy()), static_cast<float>(kw / 2), t.red);
        g.icon_center(h, ui.px(30), gfont::ICON_PHONE, rgba(255, 255, 255));
        g.text_center({b.x, b.bottom() - ui.px(44), b.w, ui.px(16)}, "Digite no teclado para enviar tons (DTMF) · Esc encerra", rgba(160, 180, 190), ui.font(Type::caption));
    }

    LineEdit<32> num_{};
    int tab_ = 0, nsug_ = 0;
    int32_t scroll_ = 0;
    uint32_t sug_[6]{};
    uint64_t now_ = 0;
    const char* aviso_ = "";
};
