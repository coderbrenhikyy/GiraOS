#pragma once
// Contatos (v2.6): lista alfabetica com busca instantanea (nome, empresa,
// e-mail, telefone e T9), ficha com acoes (ligar, mensagem, favorito),
// edicao, importacao/exportacao vCard 2.1/3.0/4.0 e CSV (Google/Outlook) e
// sincronizacao CardDAV (iCloud, Fastmail, Yahoo, Zoho, Nextcloud).
#include "../app_base.hpp"
#include "../line_edit.hpp"
#include "../telefonia_central.hpp"

class ContatosApp final : public App {
public:
    enum Ctrl : int32_t { C_BUSCA = 1, C_ITEM = 100, C_NOVO = 2, C_IMPORTAR = 3, C_EXPORTAR = 4, C_CONTAS = 5, C_LIGAR = 6, C_MSG = 7, C_FAV = 8, C_EXCLUIR = 9,
                          C_EDITAR = 10, C_SALVAR = 11, C_CANCELAR = 12, C_CAMPO = 20, C_PROV = 40, C_SYNC = 50, C_FECHAR = 51 };
    enum class Modo : uint8_t { LISTA, EDITAR, CONTAS };

    bool key(const InputEvent& ev) override {
        if (modo_ == Modo::LISTA) {
            if (!busca_.focus && ev.key == Key::CHAR && !(ev.mods & Mod::CTRL)) busca_.focus = true;
            int r = busca_.key(ev);
            if (r) { sel_ = -1; redraw(); return true; }
            if (ev.key == Key::DOWN || ev.key == Key::UP) { mover(ev.key == Key::DOWN ? 1 : -1); return true; }
            return false;
        }
        LineEdit<64>* f = campo_ativo();
        if (ev.key == Key::TAB) { foco_ = (foco_ + 1) % (modo_ == Modo::EDITAR ? 5 : 3); return true; }
        if (f) { f->focus = true; int r = f->key(ev); if (r == 2) click(modo_ == Modo::EDITAR ? C_SALVAR : C_SYNC, 0, 0); if (r == 3) click(C_CANCELAR, 0, 0); if (r) { redraw(); return true; } }
        return false;
    }

    void wheel(int32_t d) override { scroll_ = kstd::max_i32(0, scroll_ - d * 40); if (env_.desk) env_.desk->request_redraw(); }

    void click(int32_t c, int32_t, int32_t) override {
        telefonia::Central& ce = telefonia::central();
        contatos::Book& bk = ce.agenda();
        busca_.focus = false;
        if (c == C_BUSCA) busca_.focus = true;
        else if (c >= C_ITEM && c < C_ITEM + 400) sel_ = static_cast<int32_t>(ids_[c - C_ITEM]);
        else if (c == C_NOVO) { editar(nullptr); }
        else if (c == C_EDITAR) { if (contatos::Contact* k = bk.by_id(static_cast<uint32_t>(sel_))) editar(k); }
        else if (c == C_FAV) { if (contatos::Contact* k = bk.by_id(static_cast<uint32_t>(sel_))) { k->fav = !k->fav; ce.agenda_mudou(); } }
        else if (c == C_EXCLUIR) { if (bk.remove(static_cast<uint32_t>(sel_))) { sel_ = -1; ce.agenda_mudou(); msg("Contato excluído."); } }
        else if (c == C_LIGAR || c == C_MSG) {
            const contatos::Contact* k = bk.by_id(static_cast<uint32_t>(sel_));
            if (k && k->ntel && env_.desk) {
                if (contatos::Contact* km = bk.by_id(k->id)) { ++km->chamadas; km->ultima = ce.msgs().size ? ce.msgs()[ce.msgs().size - 1].t : 0; }
                if (abrir_cb_) abrir_cb_(abrir_ctx_, c == C_LIGAR ? WIN_TELEFONE : WIN_MENSAGENS, k->tel[0].num);
                else env_.desk->open_app(c == C_LIGAR ? WIN_TELEFONE : WIN_MENSAGENS);
            }
        }
        else if (c == C_SALVAR) salvar_edicao();
        else if (c == C_CANCELAR || c == C_FECHAR) modo_ = Modo::LISTA;
        else if (c >= C_CAMPO && c < C_CAMPO + 5) foco_ = c - C_CAMPO;
        else if (c == C_IMPORTAR) importar();
        else if (c == C_EXPORTAR) exportar();
        else if (c == C_CONTAS) { modo_ = Modo::CONTAS; foco_ = 1; if (!f_[0].len) f_[0].set(carddav::PROVEDORES[0].base); }
        else if (c >= C_PROV && c < C_PROV + 6) { prov_ = c - C_PROV; f_[0].set(carddav::PROVEDORES[prov_].base); foco_ = f_[0].len ? 1 : 0; }
        else if (c == C_SYNC) {
            if (!f_[0].len || !f_[1].len || !f_[2].len) msg("Preencha o servidor, o usuário e a senha de aplicativo.");
            else if (!net::stack().ip()) msg("Sem conexão com a internet. Verifique a rede em Configurações → Rede.");
            else { ce.sincronizar(net::stack(), f_[0].buf, f_[1].buf, f_[2].buf); msg("Sincronizando…"); }
        }
        redraw();
    }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        int32_t lw = kstd::min_i32(ui.px(320), b.w * 2 / 5);
        Rect side{b.x, b.y, lw, b.h};
        g.fill_rect(side, t.sidebar);
        lista(ui, side);
        Rect main{b.x + lw, b.y, b.w - lw, b.h};
        if (modo_ == Modo::EDITAR) edicao(ui, main);
        else if (modo_ == Modo::CONTAS) contas(ui, main);
        else ficha(ui, main);
        if (aviso_[0] && now_ms_ui_ < aviso_ate_) {
            Rect a{main.x + ui.px(16), main.bottom() - ui.px(44), main.w - ui.px(32), ui.px(32)};
            g.fill_round(a, ui.px(8), t.accent_soft);
            g.text(a.x + ui.px(12), a.y + ui.px(9), aviso_, t.text, ui.font(Type::body_med), a.w - ui.px(24));
        }
    }
    void tick(uint64_t now) override {
        now_ms_ui_ = now;
        carddav::Sync& s = telefonia::central().sync();
        carddav::Step st = s.step();
        if (st != ultimo_step_) {
            ultimo_step_ = st;
            if (st == carddav::Step::DONE) {
                char m[120] = "Sincronizado: "; kstd::cat_u64(m, s.received(), sizeof(m)); kstd::strcat_safe(m, " recebidos, ", sizeof(m));
                kstd::cat_u64(m, s.added(), sizeof(m)); kstd::strcat_safe(m, " novos, ", sizeof(m)); kstd::cat_u64(m, s.uploaded(), sizeof(m)); kstd::strcat_safe(m, " enviados.", sizeof(m));
                msg(m);
            } else if (st == carddav::Step::FAILED) { msg("Não foi possível sincronizar. Verifique usuário, senha de aplicativo e conexão."); }
            redraw();
        }
    }
    bool animating() const override { carddav::Step s = telefonia::central().sync().step(); return s != carddav::Step::IDLE && s != carddav::Step::DONE && s != carddav::Step::FAILED; }

    // O desktop liga isto para que "Ligar"/"Mensagem" abram ja com o numero.
    void set_abrir(void (*fn)(void*, int, const char*), void* ctx) { abrir_cb_ = fn; abrir_ctx_ = ctx; }
    // Importa um arquivo do disco (tambem usado pelo Explorador ao abrir .vcf/.csv).
    bool open_node(int node) override {
        if (!env_.fs) return false;
        const OmniNode& n = env_.fs->node(node);
        bool csv = kstd::ends_with(n.name, ".csv"), vcf = kstd::ends_with(n.name, ".vcf");
        if (!csv && !vcf) return false;
        contatos::Book::ImportResult r = telefonia::central().importar(n.content, static_cast<size_t>(n.size_bytes), csv, csv ? "csv" : "local");
        resultado(r, n.name);
        return true;
    }

private:
    void msg(const char* m) { kstd::strcpy_safe(aviso_, m, sizeof(aviso_)); aviso_ate_ = now_ms_ui_ + 6000; }
    void resultado(const contatos::Book::ImportResult& r, const char* nome) {
        char m[160]; kstd::strcpy_safe(m, nome, sizeof(m)); kstd::strcat_safe(m, ": ", sizeof(m));
        kstd::cat_u64(m, r.lidos, sizeof(m)); kstd::strcat_safe(m, " lidos, ", sizeof(m)); kstd::cat_u64(m, r.novos, sizeof(m));
        kstd::strcat_safe(m, " novos, ", sizeof(m)); kstd::cat_u64(m, r.mesclados, sizeof(m)); kstd::strcat_safe(m, " mesclados (duplicados unidos).", sizeof(m));
        msg(m);
    }
    void mover(int d) {
        int k = -1; for (int i = 0; i < nids_; ++i) if (static_cast<int32_t>(ids_[i]) == sel_) k = i;
        k = k < 0 ? 0 : k + d; if (k >= 0 && k < nids_) sel_ = static_cast<int32_t>(ids_[k]); redraw();
    }
    LineEdit<64>* campo_ativo() { int n = modo_ == Modo::EDITAR ? 5 : 3; return foco_ >= 0 && foco_ < n ? &f_[foco_] : nullptr; }
    void editar(const contatos::Contact* k) {
        modo_ = Modo::EDITAR; foco_ = 0; editando_ = k ? k->id : 0;
        for (auto& f : f_) f.clear();
        if (k) { f_[0].set(k->fn); f_[1].set(k->ntel ? k->tel[0].num : ""); f_[2].set(k->nemail ? k->email[0].addr : ""); f_[3].set(k->org); f_[4].set(k->note); }
    }
    void salvar_edicao() {
        telefonia::Central& ce = telefonia::central();
        if (!f_[0].len && !f_[1].len) { msg("Informe ao menos nome ou telefone."); return; }
        contatos::Contact* k = editando_ ? ce.agenda().by_id(editando_) : nullptr;
        contatos::Contact nv{};
        contatos::Contact& c = k ? *k : nv;
        kstd::strcpy_safe(c.fn, f_[0].buf, sizeof(c.fn));
        if (f_[1].len) { char e[24]; if (!operadoras::normaliza_e164(f_[1].buf, ce.modem().ddd(), e, sizeof(e))) kstd::strcpy_safe(e, f_[1].buf, sizeof(e)); kstd::strcpy_safe(c.tel[0].num, e, sizeof(c.tel[0].num)); if (!c.tel[0].tipo[0]) kstd::strcpy_safe(c.tel[0].tipo, "celular", sizeof(c.tel[0].tipo)); if (!c.ntel) c.ntel = 1; }
        if (f_[2].len) { kstd::strcpy_safe(c.email[0].addr, f_[2].buf, sizeof(c.email[0].addr)); if (!c.nemail) c.nemail = 1; }
        kstd::strcpy_safe(c.org, f_[3].buf, sizeof(c.org)); kstd::strcpy_safe(c.note, f_[4].buf, sizeof(c.note));
        c.etag[0] = 0;   // alterado localmente: sera reenviado na proxima sincronizacao
        if (!k) { kstd::strcpy_safe(c.origem, "local", sizeof(c.origem)); contatos::Contact* a = ce.agenda().add(c); if (a) sel_ = static_cast<int32_t>(a->id); }
        ce.agenda().sort_by_name(); ce.agenda_mudou();
        modo_ = Modo::LISTA; msg(k ? "Contato atualizado." : "Contato criado.");
    }
    void importar() {
        if (!env_.fs) return;
        OmniFS& fs = *env_.fs;
        static constexpr const char* DIRS[3] = {"/disco/Downloads", "/disco/Documentos", "/disco"};
        size_t tot = 0, novos = 0, merg = 0; int arqs = 0;
        for (const char* d : DIRS) {
            int dir = fs.resolve(d, OmniFS::ROOT); if (dir < 0) continue;
            for (int i = fs.node(dir).first_child; i >= 0; i = fs.node(i).next_sibling) {
                const OmniNode& n = fs.node(i);
                if (!n.used || n.is_dir || n.backed_by_disk) continue;
                bool csv = kstd::ends_with(n.name, ".csv"), vcf = kstd::ends_with(n.name, ".vcf");
                if (!csv && !vcf) continue;
                contatos::Book::ImportResult r = telefonia::central().importar(n.content, static_cast<size_t>(n.size_bytes), csv, csv ? "csv" : "local");
                tot += r.lidos; novos += r.novos; merg += r.mesclados; ++arqs;
            }
        }
        if (!arqs) { msg("Nenhum arquivo de contatos (.vcf ou .csv) encontrado em Downloads ou Documentos."); return; }
        contatos::Book::ImportResult r; r.lidos = tot; r.novos = novos; r.mesclados = merg;
        char nm[40] = ""; kstd::cat_u64(nm, static_cast<uint64_t>(arqs), sizeof(nm)); kstd::strcat_safe(nm, " arquivo(s)", sizeof(nm));
        resultado(r, nm);
    }
    void exportar() {
        if (!env_.fs) return;
        kbuf b; telefonia::central().agenda().export_vcf(b);
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/Documentos");
        int f = dir >= 0 ? fs.find_child(dir, "contatos.vcf") : -1;
        if (dir >= 0 && f < 0) f = fs.create(dir, "contatos.vcf", false, "");
        if (f >= 0 && fs.write_bin(f, b.data ? b.data : "", b.size, false) == FsError::OK) { persist_to_boot_volume(fs, env_.info, f); msg("Exportado para /disco/Documentos/contatos.vcf (vCard 3.0)."); }
        else msg("Não foi possível exportar os contatos. Verifique se o disco permite gravação.");
        b.release();
    }

    void lista(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        contatos::Book& bk = telefonia::central().agenda();
        int32_t pad = ui.px(10);
        Rect sf{r.x + pad, r.y + pad, r.w - 2 * pad, ui.px(30)};
        ui.text_field(sf, busca_.buf, "Buscar por nome ou número", busca_.focus, gfont::ICON_SEARCH);
        ui.hot(sf, Hit::APP, app_ctrl(WIN_CONTATOS, C_BUSCA));
        nids_ = bk.search(busca_.buf, ids_, 400);
        const int32_t top = sf.bottom() + ui.px(8);
        int32_t y = top - scroll_;   // roda do mouse: a lista sobe scroll_ px
        // v4.5 a11y: lista estreita — os 4 botoes viram 2x2 em vez de cortar "Exportar"
        const int32_t need_b = ui.g->text_width("Importar", ui.font(Type::caption_med)) + ui.px(12);
        const bool two_rows = (r.w - 2 * pad - ui.px(12)) / 4 < need_b;
        Rect bar{r.x + pad, r.bottom() - ui.px(two_rows ? 74 : 40), r.w - 2 * pad, ui.px(30)};
        const int32_t fim = bar.y - ui.px(4);
        g.set_clip({r.x, top, r.w, fim - top});
        char last = 0;
        for (int i = 0; i < nids_; ++i) {
            const contatos::Contact* k = bk.by_id(ids_[i]); if (!k) continue;
            char L = k->fn[0] >= 'a' && k->fn[0] <= 'z' ? static_cast<char>(k->fn[0] - 32) : k->fn[0];
            if (!busca_.len && L != last) { last = L; char h[2] = {L, 0}; g.text(r.x + ui.px(16), y + ui.px(4), h, t.accent, ui.font(Type::body_bold)); y += ui.px(22); }
            Rect row{r.x + ui.px(6), y, r.w - ui.px(12), ui.px(40)};
            if (row.bottom() > top && row.y < fim) {   // so desenha as linhas visiveis (rolagem)
                ui.row_bg(row, static_cast<int32_t>(k->id) == sel_, ui.hot(row, Hit::APP, app_ctrl(WIN_CONTATOS, C_ITEM + i)));
                avatar(ui, row.x + ui.px(8), row.y + ui.px(6), ui.px(28), k->fn);
                g.text(row.x + ui.px(44), row.y + ui.px(4), k->fn[0] ? k->fn : "(sem nome)", t.text, ui.font(Type::body_med), row.w - ui.px(70));
                char sub[48]; if (k->ntel) operadoras::formata_br(k->tel[0].num, sub, sizeof(sub)); else kstd::strcpy_safe(sub, k->org, sizeof(sub));
                g.text(row.x + ui.px(44), row.y + ui.px(21), sub, t.text3, ui.font(Type::caption), row.w - ui.px(70));
                if (k->fav) g.fill_circle(static_cast<float>(row.right() - ui.px(14)), static_cast<float>(row.cy()), static_cast<float>(ui.px(4)), t.yellow);
            }
            y += row.h + ui.px(2);
        }
        // y ja contem o offset de rolagem: altura do conteudo = y + scroll_ - top; prende scroll_ em [0, altura - visivel]
        const int32_t content_h = y + scroll_ - top;
        const int32_t limite = kstd::clamp_i32(scroll_, 0, kstd::max_i32(0, content_h - (fim - top)));
        if (limite != scroll_) { scroll_ = limite; if (env_.desk) env_.desk->request_redraw(); }
        if (!nids_) g.text_center({r.x, top + ui.px(20), r.w, ui.px(20)}, bk.size() ? "Nada encontrado." : "Agenda vazia — importe ou crie.", t.text3, ui.font(Type::body));
        g.reset_clip();
        const int per = two_rows ? 2 : 4;
        int32_t bw = (bar.w - ui.px(4) * (per - 1)) / per;
        static constexpr const char* BL[4] = {"Novo", "Importar", "Exportar", "Contas"};
        static constexpr int32_t BC[4] = {C_NOVO, C_IMPORTAR, C_EXPORTAR, C_CONTAS};
        for (int i = 0; i < 4; ++i)
            ui.button({bar.x + (i % per) * (bw + ui.px(4)), bar.y + (i / per) * ui.px(34), bw, bar.h}, BL[i], Hit::APP, app_ctrl(WIN_CONTATOS, BC[i]), i == 0 ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
    }
    static void avatar(Ui& ui, int32_t x, int32_t y, int32_t s, const char* nome) {
        uint32_t h = 2166136261u; for (const char* p = nome; *p; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
        static constexpr Color P[6] = {{235, 110, 90, 255}, {90, 160, 240, 255}, {100, 200, 140, 255}, {200, 120, 230, 255}, {240, 180, 70, 255}, {80, 190, 200, 255}};
        ui.g->fill_circle(static_cast<float>(x + s / 2), static_cast<float>(y + s / 2), static_cast<float>(s / 2), P[h % 6]);
        char ini[3] = {0, 0, 0}; int k = 0;
        if (nome[0]) ini[k++] = nome[0];
        for (const char* p = nome; *p && k < 2; ++p) if (*p == ' ' && p[1] && p[1] != ' ') { ini[k++] = p[1]; }
        for (int i = 0; i < k; ++i) if (ini[i] >= 'a' && ini[i] <= 'z') ini[i] = static_cast<char>(ini[i] - 32);
        if (static_cast<uint8_t>(ini[0]) >= 0x80) { ini[0] = '#'; ini[1] = 0; }
        if (static_cast<uint8_t>(ini[1]) >= 0x80) ini[1] = 0;
        ui.g->text_center({x, y, s, s}, ini, rgba(255, 255, 255), ui.font(static_cast<uint16_t>(s * 100 / ui.pct * 42 / 100), Weight::SEMIBOLD));
    }
    void ficha(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const contatos::Contact* k = telefonia::central().agenda().by_id(static_cast<uint32_t>(sel_));
        if (!k) {
            g.icon_center({r.x, r.y + r.h / 2 - ui.px(90), r.w, ui.px(80)}, ui.px(64), gfont::ICON_CONTACTS, t.text3);
            char l[80] = ""; kstd::cat_u64(l, telefonia::central().agenda().size(), sizeof(l)); kstd::strcat_safe(l, " contatos", sizeof(l));
            g.text_center({r.x, r.y + r.h / 2, r.w, ui.px(24)}, l, t.text2, ui.font(Type::subtitle));
            g.text_center({r.x, r.y + r.h / 2 + ui.px(26), r.w, ui.px(20)}, "iCloud e CardDAV em Contas · Google: exporte vCard/CSV e importe", t.text3, ui.font(Type::caption));
            return;
        }
        int32_t cx = r.cx();
        avatar(ui, cx - ui.px(44), r.y + ui.px(28), ui.px(88), k->fn);
        g.text_center({r.x, r.y + ui.px(128), r.w, ui.px(30)}, k->fn, t.text, ui.font(Type::title));
        if (k->org[0]) g.text_center({r.x, r.y + ui.px(160), r.w, ui.px(18)}, k->org, t.text2, ui.font(Type::body));
        int32_t bw = ui.px(96), by = r.y + ui.px(190);
        ui.button({cx - 2 * bw - ui.px(12), by, bw, ui.px(32)}, "Ligar", Hit::APP, app_ctrl(WIN_CONTATOS, C_LIGAR), Ui::Btn::PRIMARY, gfont::ICON_PHONE, k->ntel > 0);
        ui.button({cx - bw - ui.px(4), by, bw, ui.px(32)}, "Mensagem", Hit::APP, app_ctrl(WIN_CONTATOS, C_MSG), Ui::Btn::SECONDARY, gfont::ICON_MESSAGE, k->ntel > 0);
        ui.button({cx + ui.px(4), by, bw, ui.px(32)}, k->fav ? "Favorito" : "Favoritar", Hit::APP, app_ctrl(WIN_CONTATOS, C_FAV));
        ui.button({cx + bw + ui.px(12), by, bw, ui.px(32)}, "Editar", Hit::APP, app_ctrl(WIN_CONTATOS, C_EDITAR));
        Rect card{r.x + ui.px(24), by + ui.px(52), r.w - ui.px(48), ui.px(20) + (k->ntel + k->nemail + (k->bday[0] ? 1 : 0) + (k->note[0] ? 1 : 0) + 1) * ui.px(44)};
        ui.card(card);
        int32_t y = card.y + ui.px(10);
        auto linha = [&](const char* rot, const char* val) {
            g.text(card.x + ui.px(16), y, rot, t.text3, ui.font(Type::caption));
            g.text(card.x + ui.px(16), y + ui.px(16), val, t.text, ui.font(Type::body_med), card.w - ui.px(32));
            y += ui.px(44);
        };
        for (int i = 0; i < k->ntel; ++i) { char f[40]; operadoras::formata_br(k->tel[i].num, f, sizeof(f)); linha(k->tel[i].tipo[0] ? k->tel[i].tipo : "telefone", f); }
        for (int i = 0; i < k->nemail; ++i) linha(k->email[i].tipo[0] ? k->email[i].tipo : "e-mail", k->email[i].addr);
        if (k->bday[0]) linha("aniversário", k->bday);
        if (k->note[0]) linha("notas", k->note);
        linha("origem", k->origem[0] ? k->origem : "local");
        ui.button({r.right() - ui.px(124), r.bottom() - ui.px(56) - (aviso_[0] ? ui.px(40) : 0), ui.px(108), ui.px(30)}, "Excluir", Hit::APP, app_ctrl(WIN_CONTATOS, C_EXCLUIR), Ui::Btn::DANGER);
    }
    void campo(Ui& ui, Rect r, int i, const char* rot, const char* ph) {
        ui.g->text(r.x, r.y, rot, ui.t->text3, ui.font(Type::caption));
        Rect f{r.x, r.y + ui.px(16), r.w, ui.px(30)};
        bool secreto = modo_ == Modo::CONTAS && i == 2;
        char mask[64]; if (secreto) { int n = f_[i].len < 63 ? f_[i].len : 63; for (int k = 0; k < n; ++k) mask[k] = '*'; mask[n] = 0; }
        ui.text_field(f, secreto ? mask : f_[i].buf, ph, foco_ == i);
        ui.hot(f, Hit::APP, app_ctrl(WIN_CONTATOS, C_CAMPO + i));
    }
    void edicao(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.text(r.x + ui.px(24), r.y + ui.px(18), editando_ ? "Editar contato" : "Novo contato", t.text, ui.font(Type::title));
        static constexpr const char* R[5] = {"Nome", "Celular", "E-mail", "Empresa", "Notas"};
        static constexpr const char* P[5] = {"Nome completo", "(21) 99999-0000", "nome@exemplo.com", "", ""};
        int32_t w = kstd::min_i32(ui.px(460), r.w - ui.px(48));
        for (int i = 0; i < 5; ++i) campo(ui, {r.x + ui.px(24), r.y + ui.px(60) + i * ui.px(58), w, ui.px(50)}, i, R[i], P[i]);
        int32_t by = r.y + ui.px(60) + 5 * ui.px(58) + ui.px(8);
        ui.button({r.x + ui.px(24), by, ui.px(120), ui.px(32)}, "Salvar", Hit::APP, app_ctrl(WIN_CONTATOS, C_SALVAR), Ui::Btn::PRIMARY);
        ui.button({r.x + ui.px(152), by, ui.px(120), ui.px(32)}, "Cancelar", Hit::APP, app_ctrl(WIN_CONTATOS, C_CANCELAR));
        g.text(r.x + ui.px(24), by + ui.px(44), "O número é salvo no formato internacional (+55 DDD número); DDD padrão do chip.", t.text3, ui.font(Type::caption), w);
    }
    void contas(Ui& ui, Rect r) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.text(r.x + ui.px(24), r.y + ui.px(18), "Contas de contatos (CardDAV)", t.text, ui.font(Type::title));
        int32_t x = r.x + ui.px(24), y = r.y + ui.px(58), w = kstd::min_i32(ui.px(520), r.w - ui.px(48));
        int32_t pw = (w - 5 * ui.px(6)) / 6;
        for (int i = 0; i < 6; ++i) {
            Rect p{x + i * (pw + ui.px(6)), y, pw, ui.px(30)};
            ui.button(p, carddav::PROVEDORES[i].nome, Hit::APP, app_ctrl(WIN_CONTATOS, C_PROV + i), i == prov_ ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
        }
        y += ui.px(40);
        g.text(x, y, carddav::PROVEDORES[prov_].dica, t.text2, ui.font(Type::caption), w); y += ui.px(24);
        campo(ui, {x, y, w, ui.px(50)}, 0, "Servidor", "https://…"); y += ui.px(58);
        campo(ui, {x, y, w, ui.px(50)}, 1, "Usuário (e-mail da conta)", "voce@icloud.com"); y += ui.px(58);
        campo(ui, {x, y, w, ui.px(50)}, 2, "Senha de aplicativo", "xxxx-xxxx-xxxx-xxxx"); y += ui.px(62);
        carddav::Sync& s = telefonia::central().sync();
        ui.button({x, y, ui.px(150), ui.px(32)}, "Sincronizar", Hit::APP, app_ctrl(WIN_CONTATOS, C_SYNC), Ui::Btn::PRIMARY, gfont::ICON_REFRESH, prov_ != 5);
        ui.button({x + ui.px(158), y, ui.px(110), ui.px(32)}, "Voltar", Hit::APP, app_ctrl(WIN_CONTATOS, C_FECHAR));
        y += ui.px(46);
        // etapas da sincronizacao
        static constexpr carddav::Step ETAPAS[5] = {carddav::Step::PRINCIPAL, carddav::Step::HOME, carddav::Step::BOOKS, carddav::Step::FETCH, carddav::Step::UPLOAD};
        static constexpr const char* NOMES[5] = {"Conta", "Pasta", "Agendas", "Baixar", "Enviar"};
        int at = -1; for (int i = 0; i < 5; ++i) if (s.step() == ETAPAS[i]) at = i;
        if (s.step() == carddav::Step::DONE) at = 5;
        int32_t sw = w / 5;
        for (int i = 0; i < 5; ++i) {
            Color c = i < at ? t.green : i == at ? t.accent : t.text3;
            g.fill_circle(static_cast<float>(x + i * sw + sw / 2), static_cast<float>(y + ui.px(8)), static_cast<float>(ui.px(6)), c);
            if (i < 4) g.line(static_cast<float>(x + i * sw + sw / 2 + ui.px(10)), static_cast<float>(y + ui.px(8)), static_cast<float>(x + (i + 1) * sw + sw / 2 - ui.px(10)), static_cast<float>(y + ui.px(8)), 2, i < at ? t.green : t.divider);
            g.text_center({x + i * sw, y + ui.px(20), sw, ui.px(14)}, NOMES[i], c, ui.font(Type::caption));
        }
        y += ui.px(44);
        if (s.step() == carddav::Step::FAILED) g.text(x, y, s.error(), t.red, ui.font(Type::caption), w);
        else if (s.book_url()[0]) g.text(x, y, s.book_url(), t.text3, ui.font(Type::caption), w);
    }

    LineEdit<64> busca_{};
    LineEdit<64> f_[5]{};
    int foco_ = 0, prov_ = 0, nids_ = 0;
    uint32_t ids_[400]{};
    int32_t sel_ = -1;
    int32_t scroll_ = 0;
    uint32_t editando_ = 0;
    Modo modo_ = Modo::LISTA;
    char aviso_[160]{};
    uint64_t aviso_ate_ = 0, now_ms_ui_ = 0;
    carddav::Step ultimo_step_ = carddav::Step::IDLE;
    void (*abrir_cb_)(void*, int, const char*) = nullptr;
    void* abrir_ctx_ = nullptr;
};
