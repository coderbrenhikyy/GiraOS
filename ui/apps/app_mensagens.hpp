#pragma once
// Mensagens (v2.6): conversas por contato, baloes com hora e estado
// (enviando / enviada / entregue / lida), indicador "digitando…", contador de
// partes SMS (GSM-7 160/153, UCS-2 70/67) e troca automatica SMS <-> GiraLink.
#include "../app_base.hpp"
#include "../line_edit.hpp"
#include "../telefonia_central.hpp"
#include "../../kernel/telephony/sms_pdu.hpp"

class MensagensApp final : public App {
public:
    enum Ctrl : int32_t { C_CONV = 100, C_NOVA = 1, C_PARA = 2, C_TEXTO = 3, C_ENVIAR = 4, C_APAGAR = 5 };

    void abrir_com(const char* num) { char e[24]; if (!operadoras::normaliza_e164(num, telefonia::central().modem().ddd(), e, sizeof(e))) kstd::strcpy_safe(e, num, sizeof(e)); kstd::strcpy_safe(peer_, e, sizeof(peer_)); nova_ = false; thread_scroll_ = 0; texto_.focus = true; }
    bool animating() const override { return peer_[0] && telefonia::central().digitando_agora(peer_); }
    void tick(uint64_t now) override { now_ = now; if (peer_[0] && telefonia::central().nao_lidas(peer_)) { telefonia::central().marcar_lidas(peer_); redraw(); } }
    // A roda move a lista e a conversa; a conversa e ancorada embaixo, por isso o sinal e invertido.
    void wheel(int32_t d) override { list_scroll_ = kstd::max_i32(0, list_scroll_ - d * 40); thread_scroll_ = kstd::max_i32(0, thread_scroll_ + d * 40); redraw(); }

    bool key(const InputEvent& ev) override {
        if (nova_ && para_.focus) { int r = para_.key(ev); if (r == 2 && para_.len) { abrir_com(para_.buf); para_.clear(); } if (r) { redraw(); return true; } }
        if (peer_[0]) {
            texto_.focus = true;
            int r = texto_.key(ev);
            if (r == 2) enviar();
            else if (r == 1) telefonia::central().digitando(peer_);
            if (r) { redraw(); return true; }
        }
        return false;
    }
    void click(int32_t c, int32_t, int32_t) override {
        para_.focus = texto_.focus = false;
        if (c >= C_CONV && c < C_CONV + 64 && c - C_CONV < nconv_) { kstd::strcpy_safe(peer_, telefonia::central().msgs()[static_cast<size_t>(conv_[c - C_CONV])].peer, sizeof(peer_)); nova_ = false; thread_scroll_ = 0; texto_.focus = true; }
        else if (c == C_NOVA) { nova_ = true; peer_[0] = 0; para_.focus = true; }
        else if (c == C_PARA) para_.focus = true;
        else if (c == C_TEXTO) texto_.focus = true;
        else if (c == C_ENVIAR) enviar();
        else if (c == C_APAGAR && peer_[0]) { telefonia::central().apagar_conversa(peer_); peer_[0] = 0; }
        redraw();
    }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        int32_t lw = kstd::min_i32(ui.px(300), b.w * 2 / 5);
        Rect side{b.x, b.y, lw, b.h}; g.fill_rect(side, t.sidebar);
        conversas(ui, side);
        Rect main{b.x + lw, b.y, b.w - lw, b.h};
        if (nova_) nova(ui, main);
        else if (peer_[0]) conversa(ui, main);
        else {
            g.icon_center({main.x, main.y + main.h / 2 - ui.px(90), main.w, ui.px(80)}, ui.px(64), gfont::ICON_MESSAGE, t.text3);
            g.text_center({main.x, main.y + main.h / 2, main.w, ui.px(22)}, "Escolha uma conversa ou comece uma nova", t.text2, ui.font(Type::subtitle));
            g.text_center({main.x, main.y + main.h / 2 + ui.px(26), main.w, ui.px(18)}, "SMS pelo chip · GiraLink (grátis, com recibos de leitura) entre aparelhos GiraOS", t.text3, ui.font(Type::caption));
        }
    }

private:
    void enviar() {
        if (!peer_[0] || !texto_.len) return;
        telefonia::central().enviar(peer_, texto_.buf);
        texto_.clear();
    }
    static void hora(int64_t t, char* o, size_t n) { wallclock::DateTime d = wallclock::from_epoch(t - 3 * 3600); o[0] = 0; kstd::cat_u64_pad(o, d.hour, 2, n); kstd::strcat_safe(o, ":", n); kstd::cat_u64_pad(o, d.minute, 2, n); }

    void conversas(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        telefonia::Central& ce = telefonia::central();
        int32_t pad = ui.px(10);
        g.text(r.x + ui.px(16), r.y + ui.px(14), "Mensagens", t.text, ui.font(Type::title));
        ui.icon_button({r.right() - ui.px(44), r.y + ui.px(10), ui.px(32), ui.px(32)}, gfont::ICON_PLUS, Hit::APP, app_ctrl(WIN_MENSAGENS, C_NOVA));
        nconv_ = ce.conversas(conv_, 64);
        // rolagem: clamp antes de desenhar; clip entre o titulo e o rodape
        const int32_t ltop = r.y + ui.px(52), lbot = r.bottom() - ui.px(60), lpitch = ui.px(56) + ui.px(2);
        list_scroll_ = kstd::clamp_i32(list_scroll_, 0, kstd::max_i32(0, nconv_ * lpitch - (lbot - ltop)));
        g.set_clip({r.x, ltop, r.w, lbot - ltop});
        int32_t y = ltop - list_scroll_;
        for (int i = 0; i < nconv_ && y < lbot; ++i) {
            const telefonia::Msg& m = ce.msgs()[static_cast<size_t>(conv_[i])];
            Rect row{r.x + ui.px(6), y, r.w - ui.px(12), ui.px(56)};
            ui.row_bg(row, contatos::same_phone(m.peer, peer_), ui.hot(row, Hit::APP, app_ctrl(WIN_MENSAGENS, C_CONV + i)));
            char nome[64]; ce.nome_de(m.peer, nome, sizeof(nome));
            int nl = ce.nao_lidas(m.peer);
            g.text(row.x + ui.px(12), row.y + ui.px(8), nome, t.text, ui.font(nl ? Type::body_bold : Type::body_med), row.w - ui.px(70));
            char h[8]; hora(m.t, h, sizeof(h)); g.text_right(row.right() - ui.px(10), row.y + ui.px(8), h, t.text3, ui.font(Type::caption));
            g.text(row.x + ui.px(12), row.y + ui.px(30), ce.digitando_agora(m.peer) ? "digitando…" : m.texto, nl ? t.text : t.text3, ui.font(Type::caption), row.w - ui.px(44));
            if (nl) g.fill_circle(static_cast<float>(row.right() - ui.px(16)), static_cast<float>(row.y + ui.px(36)), static_cast<float>(ui.px(5)), t.accent);
            y += row.h + ui.px(2);
        }
        g.reset_clip();
        if (!nconv_) g.text_center({r.x, y + ui.px(20), r.w, ui.px(18)}, "Nenhuma conversa", t.text3, ui.font(Type::body));
        // pares GiraLink online
        const telefonia::Par* ps[8]; int np = ce.pares(ps, 8);
        char on[64] = ""; kstd::cat_u64(on, static_cast<uint64_t>(np), sizeof(on)); kstd::strcat_safe(on, np == 1 ? " aparelho GiraLink na rede" : " aparelhos GiraLink na rede", sizeof(on));
        g.fill_circle(static_cast<float>(r.x + ui.px(20)), static_cast<float>(r.bottom() - ui.px(22)), static_cast<float>(ui.px(4)), np ? t.green : t.text3);
        g.text(r.x + ui.px(30), r.bottom() - ui.px(29), on, t.text3, ui.font(Type::caption));
        (void)pad;
    }
    void nova(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.text(r.x + ui.px(20), r.y + ui.px(18), "Nova mensagem", t.text, ui.font(Type::title));
        Rect f{r.x + ui.px(20), r.y + ui.px(58), r.w - ui.px(40), ui.px(32)};
        ui.text_field(f, para_.buf, "Para: nome ou número (Enter)", para_.focus, gfont::ICON_CONTACTS);
        ui.hot(f, Hit::APP, app_ctrl(WIN_MENSAGENS, C_PARA));
        uint32_t ids[8]; int n = para_.len ? telefonia::central().agenda().search(para_.buf, ids, 8) : 0;
        int32_t y = f.bottom() + ui.px(8);
        for (int i = 0; i < n; ++i) {
            const contatos::Contact* k = telefonia::central().agenda().by_id(ids[i]); if (!k || !k->ntel) continue;
            char l[100]; kstd::strcpy_safe(l, k->fn, sizeof(l)); kstd::strcat_safe(l, "   ", sizeof(l)); char ff[32]; operadoras::formata_br(k->tel[0].num, ff, sizeof(ff)); kstd::strcat_safe(l, ff, sizeof(l));
            g.text(f.x + ui.px(10), y, l, t.text2, ui.font(Type::body), f.w);
            y += ui.px(22);
        }
    }
    void conversa(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        telefonia::Central& ce = telefonia::central();
        // cabecalho
        char nome[64]; ce.nome_de(peer_, nome, sizeof(nome));
        Rect hd{r.x, r.y, r.w, ui.px(56)};
        g.fill_rect(hd, t.window_alt);
        g.text(hd.x + ui.px(20), hd.y + ui.px(10), nome, t.text, ui.font(Type::subtitle));
        const bool online = ce.par(peer_) != nullptr;
        const char* via = online ? "GiraLink · online · recibos de leitura ativos" : ce.tem_modem() ? "SMS pela operadora" : "Sem modem: SMS indisponível";
        g.text(hd.x + ui.px(20), hd.y + ui.px(32), via, online ? t.green : t.text3, ui.font(Type::caption));
        ui.icon_button({hd.right() - ui.px(46), hd.y + ui.px(12), ui.px(32), ui.px(32)}, gfont::ICON_TRASH, Hit::APP, app_ctrl(WIN_MENSAGENS, C_APAGAR));
        // compositor de texto
        Rect cp{r.x + ui.px(16), r.bottom() - ui.px(52), r.w - ui.px(32), ui.px(36)};
        Rect tf{cp.x, cp.y, cp.w - ui.px(48), cp.h};
        ui.text_field(tf, texto_.buf, online ? "Mensagem GiraLink" : "Mensagem SMS", texto_.focus, 0xFFFF, (now_ / 500) % 2 == 0);
        ui.hot(tf, Hit::APP, app_ctrl(WIN_MENSAGENS, C_TEXTO));
        Rect sb{tf.right() + ui.px(8), cp.y, ui.px(40), cp.h};
        ui.hot(sb, Hit::APP, app_ctrl(WIN_MENSAGENS, C_ENVIAR));
        g.fill_circle(static_cast<float>(sb.cx()), static_cast<float>(sb.cy()), static_cast<float>(ui.px(18)), texto_.len ? t.accent : t.text3);
        g.line(static_cast<float>(sb.cx()), static_cast<float>(sb.cy() + ui.px(8)), static_cast<float>(sb.cx()), static_cast<float>(sb.cy() - ui.px(8)), 2.4f, rgba(255, 255, 255));
        g.line(static_cast<float>(sb.cx() - ui.px(6)), static_cast<float>(sb.cy() - ui.px(2)), static_cast<float>(sb.cx()), static_cast<float>(sb.cy() - ui.px(8)), 2.4f, rgba(255, 255, 255));
        g.line(static_cast<float>(sb.cx() + ui.px(6)), static_cast<float>(sb.cy() - ui.px(2)), static_cast<float>(sb.cx()), static_cast<float>(sb.cy() - ui.px(8)), 2.4f, rgba(255, 255, 255));
        if (texto_.len && !online) {
            sms::Plan p = sms::plan(texto_.buf);
            char info[64] = ""; kstd::cat_u64(info, p.units, sizeof(info)); kstd::strcat_safe(info, "/", sizeof(info)); kstd::cat_u64(info, p.per_part * p.parts, sizeof(info));
            kstd::strcat_safe(info, p.coding == sms::Coding::UCS2 ? " (acentos/emoji: UCS-2) · " : " · ", sizeof(info)); kstd::cat_u64(info, p.parts, sizeof(info)); kstd::strcat_safe(info, p.parts == 1 ? " SMS" : " partes", sizeof(info));
            g.text_right(tf.right() - ui.px(4), cp.y - ui.px(16), info, t.text3, ui.font(Type::caption));
        }
        // baloes (de baixo para cima)
        Rect area{r.x, hd.bottom(), r.w, cp.y - hd.bottom() - ui.px(20)};
        g.set_clip(area);
        // rolagem: thread_scroll_ = px acima do ultimo balao; limite = altura medida no quadro anterior
        thread_scroll_ = kstd::clamp_i32(thread_scroll_, 0, kstd::max_i32(0, thread_h_ - (area.h - ui.px(6))));
        int32_t y = area.bottom() - ui.px(6) + thread_scroll_;
        if (ce.digitando_agora(peer_)) {
            Rect bb{area.x + ui.px(20), y - ui.px(30), ui.px(64), ui.px(30)};
            g.fill_round(bb, ui.px(15), t.card);
            for (int i = 0; i < 3; ++i) { float ph = static_cast<float>(kmath::sin(static_cast<double>(now_) / 180.0 - i * 0.8)); g.fill_circle(static_cast<float>(bb.x + ui.px(18) + i * ui.px(14)), static_cast<float>(bb.cy()) - ph * ui.px(3), static_cast<float>(ui.px(4)), t.text3); }
            y = bb.y - ui.px(8);
        }
        Font f = ui.font(Type::body);
        int32_t maxw = area.w * 68 / 100;
        const kvec<telefonia::Msg>& M = ce.msgs();
        // shortcut: layout de toda a conversa a cada quadro (para medir a altura); upgrade: cachear a altura por balao se as conversas crescerem muito
        for (size_t i = M.size; i-- > 0;) {
            const telefonia::Msg& m = M[i];
            if (!contatos::same_phone(m.peer, peer_)) continue;
            // quebra simples em linhas pela largura
            static char lin[24][160]; int nl = 0;
            const char* s = m.texto;
            while (*s && nl < 24) {
                size_t take = 0, last_sp = 0;
                char tmp[160];
                while (s[take] && s[take] != '\n' && take < sizeof(tmp) - 1) {
                    memcpy(tmp, s, take + 1); tmp[take + 1] = 0;
                    if (g.text_width(tmp, f) > maxw - ui.px(28)) break;
                    if (s[take] == ' ') last_sp = take;
                    ++take;
                }
                if (s[take] && s[take] != '\n' && last_sp) take = last_sp + 1;
                if (!take) take = 1;
                memcpy(lin[nl], s, take); lin[nl][take] = 0; ++nl;
                s += take; if (*s == '\n') ++s;
            }
            int32_t lh = ui.px(18), bw = 0;
            for (int k = 0; k < nl; ++k) bw = kstd::max_i32(bw, g.text_width(lin[k], f));
            bw = kstd::max_i32(bw + ui.px(28), ui.px(90));
            int32_t bh = nl * lh + ui.px(32);
            y -= bh;
            Rect bb{m.saida ? area.right() - ui.px(20) - bw : area.x + ui.px(20), y, bw, bh};
            Color bg = m.saida ? (m.via == telefonia::Via::GIRALINK ? t.accent : t.green) : t.card;
            Color fg = m.saida ? rgba(255, 255, 255) : t.text;
            g.fill_round(bb, ui.px(14), bg);
            for (int k = 0; k < nl; ++k) g.text(bb.x + ui.px(14), bb.y + ui.px(8) + k * lh, lin[k], fg, f);
            char st[40]; hora(m.t, st, sizeof(st));
            if (m.saida) {
                static constexpr const char* E[6] = {" · enviando", " · enviada", " · entregue", " · lida", " · falhou", ""};
                kstd::strcat_safe(st, E[static_cast<int>(m.estado)], sizeof(st));
            }
            g.text_right(bb.right() - ui.px(12), bb.bottom() - ui.px(18), st, m.saida ? rgba(255, 255, 255, 200) : t.text3, ui.font(Type::caption));
            y -= ui.px(8);
        }
        thread_h_ = area.bottom() - ui.px(6) + thread_scroll_ - y - ui.px(8);   // altura da conversa, sem a rolagem
        g.reset_clip();
    }

    char peer_[24]{};
    bool nova_ = false;
    LineEdit<64> para_{};
    LineEdit<480> texto_{};
    int conv_[64]{}; int nconv_ = 0;
    uint64_t now_ = 0;
    int32_t list_scroll_ = 0, thread_scroll_ = 0, thread_h_ = 0;   // rolagem em px; thread_h_ = altura da conversa no ultimo quadro
};
