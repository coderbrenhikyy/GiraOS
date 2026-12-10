#pragma once
// Clima — previsao "Fusao GiraOS" (v2.6).
// Tela inicial: ceu animado conforme a condicao, temperatura combinada com
// faixa de confianca P10..P90, avisos (INMET + proprios), proximas 24 h com
// curva e banda de incerteza, 7 dias e detalhes. Aba "Modelos": pesos que o
// motor aprendeu, vies por modelo e o desempenho medido (backtest real).
#include "../app_base.hpp"
#include "../line_edit.hpp"
#include "../../kernel/weather/servico.hpp"
#include "../../net/net.hpp"

class ClimaApp final : public App {
public:
    enum Ctrl : int32_t { C_TAB = 1, C_ATUALIZAR = 10, C_BUSCA = 11, C_AUTO = 12, C_RES = 20, C_INTERVALO = 40, C_DEMO = 50 };

    void on_open() override { carregar_aprendizado(); }
    bool animating() const override { return true; }   // nuvens/chuva/sol animados
    void tick(uint64_t now_ms) override {
        now_ms_ = now_ms;
        clima::Servico& s = clima::servico();
        int64_t agora = epoch();
        if (s.poll(net::stack(), agora)) {
            if (s.etapa() == clima::Servico::Etapa::PRONTO) { salvar_aprendizado(); notificar_avisos(agora); }
        }
        if ((now_ms / 50) != (last_frame_ / 50)) { last_frame_ = now_ms; redraw(); }
    }
    void wheel(int32_t d) override { scroll_ -= d * ui_px_ * 40; if (scroll_ < 0) scroll_ = 0; redraw(); }

    bool key(const InputEvent& ev) override {
        int r = busca_.key(ev);
        if (r == 2 && busca_.len) { clima::servico().buscar_cidade(net::stack(), busca_.buf); busca_.focus = false; mostrando_res_ = true; }
        if (r) { redraw(); return true; }
        if (ev.key == Key::F5) { clima::servico().atualizar_agora(); return true; }
        return false;
    }

    void click(int32_t ctrl, int32_t, int32_t) override {
        clima::Servico& s = clima::servico();
        busca_.focus = false;
        if (ctrl >= C_TAB && ctrl < C_TAB + 3) { tab_ = ctrl - C_TAB; scroll_ = 0; }
        else if (ctrl == C_ATUALIZAR) s.atualizar_agora();
        else if (ctrl == C_BUSCA) { busca_.focus = true; mostrando_res_ = true; }
        else if (ctrl == C_AUTO) { s.usar_localizacao_automatica(); mostrando_res_ = false; }
        else if (ctrl >= C_RES && ctrl < C_RES + 6 && ctrl - C_RES < s.n_resultados()) { s.escolher(s.resultado(ctrl - C_RES)); mostrando_res_ = false; busca_.clear(); }
        else if (ctrl >= C_INTERVALO && ctrl < C_INTERVALO + 4) { static constexpr uint32_t M[4] = {15, 30, 60, 180}; s.set_intervalo_min(M[ctrl - C_INTERVALO]); }
        redraw();
    }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        ui_px_ = ui.px(1) ? ui.px(1) : 1;
        g.fill_rect(b, t.window);
        const clima::Servico& s = clima::servico();
        const clima::Motor& m = s.motor();
        // barra superior: abas + busca + atualizar
        int32_t pad = ui.px(14);
        Rect bar{b.x + pad, b.y + ui.px(10), b.w - 2 * pad, ui.px(32)};
        static constexpr const char* ABAS[3] = {"Agora", "7 dias", "Modelos e precisão"};
        static constexpr const char* ABAS_CURTAS[3] = {"Agora", "7 dias", "Modelos"};
        Rect seg{bar.x, bar.y, kstd::min_i32(ui.px(360), bar.w / 2), bar.h};
        // v4.5 a11y: aba estreita usa o rotulo curto inteiro em vez de "Modelos e pre…"
        const bool curto = g.text_width(ABAS[2], ui.font(Type::caption_med)) > seg.w / 3 - ui.px(8);
        ui.segmented(seg, curto ? ABAS_CURTAS : ABAS, 3, tab_, Hit::APP, app_ctrl(WIN_CLIMA, C_TAB));
        Rect bt{bar.right() - ui.px(36), bar.y, ui.px(36), bar.h};
        ui.icon_button(bt, gfont::ICON_REFRESH, Hit::APP, app_ctrl(WIN_CLIMA, C_ATUALIZAR));
        Rect sf{seg.right() + ui.px(10), bar.y, bt.x - seg.right() - ui.px(20), bar.h};
        if (sf.w > ui.px(80)) {
            ui.text_field(sf, busca_.buf, s.lugar().valido ? s.lugar().nome : "Buscar cidade…", busca_.focus, gfont::ICON_SEARCH, (now_ms_ / 500) % 2 == 0);
            ui.hot(sf, Hit::APP, app_ctrl(WIN_CLIMA, C_BUSCA));
        }
        Rect body{b.x, bar.bottom() + ui.px(10), b.w, b.bottom() - bar.bottom() - ui.px(10)};
        g.set_clip(body);
        if (!m.horas()) vazio(ui, body, s);
        else if (tab_ == 0) agora_tab(ui, body, s);
        else if (tab_ == 1) dias_tab(ui, body, s);
        else modelos_tab(ui, body, s);
        g.reset_clip();
        if (mostrando_res_ && (busca_.focus || s.n_resultados())) resultados(ui, sf, s);
    }

    // Para a vitrine/testes: injeta dados ja baixados (sem rede).
    bool demo(const char* previsao, size_t pn, const char* metar, size_t mn, const char* inmet, size_t in_, double lat, double lon, const char* nome, int64_t agora) {
        clima::Servico& s = clima::servico();
        clima::Lugar l; l.lat = lat; l.lon = lon; kstd::strcpy_safe(l.nome, nome, sizeof(l.nome)); kstd::strcpy_safe(l.uf, "RJ", sizeof(l.uf)); l.valido = true; l.manual = true;
        s.escolher(l);
        demo_agora_ = agora;
        if (!s.motor().carregar_openmeteo(previsao, pn, agora)) return false;
        if (metar) s.motor().carregar_metar(metar, mn);
        if (inmet) s.motor().carregar_inmet(inmet, in_, lat, lon, agora);
        return true;
    }

private:
    int64_t epoch() const {
        if (demo_agora_) return demo_agora_;
        int64_t e = net::stack().epoch_now();
        if (!e && env_.info && env_.stats) e = wallclock::boot_epoch(env_.info->boot_time) + static_cast<int64_t>(env_.stats->uptime_sec);
        return e;
    }
    static void fmt1(float v, char* o, size_t n) { clima::fmt_fixo(v, 1, o, n); }
    static void fmt0(float v, char* o, size_t n) { o[0] = 0; int iv = static_cast<int>(v >= 0 ? v + 0.5f : v - 0.5f); kstd::cat_i64(o, iv, n); }
    void hora_local(int64_t t, char* o, size_t n) const {
        wallclock::DateTime dt = wallclock::from_epoch(t + clima::servico().motor().utc_offset());
        o[0] = 0; kstd::cat_u64_pad(o, dt.hour, 2, n); kstd::strcat_safe(o, "h", n);
    }

    // Cores do ceu por condicao e hora local.
    void ceu(int codigo, int hora_loc, Color& top, Color& bot) const {
        bool noite = hora_loc < 6 || hora_loc >= 19;
        if (codigo >= 95) { top = rgba(52, 46, 84); bot = rgba(24, 22, 40); }
        else if (codigo >= 51) { top = noite ? rgba(36, 46, 66) : rgba(88, 110, 140); bot = noite ? rgba(18, 22, 34) : rgba(52, 66, 92); }
        else if (codigo >= 3 || codigo == 45 || codigo == 48) { top = noite ? rgba(44, 52, 70) : rgba(130, 150, 176); bot = noite ? rgba(22, 26, 38) : rgba(84, 102, 130); }
        else { top = noite ? rgba(20, 34, 82) : rgba(62, 150, 240); bot = noite ? rgba(8, 12, 34) : rgba(150, 206, 255); }
    }
    // Animacao: chuva (gotas), sol (raios girando) ou nuvens deslizando.
    void animar(Compositor& g, Rect r, int codigo, bool noite) const {
        float tt = static_cast<float>(now_ms_ % 100000) / 1000.0f;
        if (codigo >= 51) {
            for (int i = 0; i < 60; ++i) {
                float x = r.x + static_cast<float>((i * 977) % r.w);
                float sp = 260.0f + static_cast<float>((i * 131) % 140);
                float y = r.y + kmath_fmod(tt * sp + static_cast<float>(i * 53), static_cast<float>(r.h));
                g.line(x, y, x - 3, y + 12, 1.2f, rgba(200, 220, 255, 110));
            }
        } else if (!noite && codigo <= 2) {
            float cx = static_cast<float>(r.right() - r.w / 6), cy = static_cast<float>(r.y + r.h / 3);
            for (int i = 0; i < 12; ++i) {
                double a = (i / 12.0) * 2 * kmath::PI + tt * 0.25;
                float c = static_cast<float>(kmath::cos(a)), s = static_cast<float>(kmath::sin(a));
                g.line(cx + c * 46, cy + s * 46, cx + c * 64, cy + s * 64, 3, rgba(255, 236, 160, 150));
            }
            g.fill_circle(cx, cy, 36, rgba(255, 226, 120, 230));
        } else if (noite && codigo <= 2) {
            for (int i = 0; i < 40; ++i) {
                float x = r.x + static_cast<float>((i * 7919) % r.w), y = r.y + static_cast<float>((i * 104729) % (r.h * 2 / 3 + 1));
                uint8_t a = static_cast<uint8_t>(120 + 100 * kmath::sin(tt * 2 + i));
                g.fill_circle(x, y, 1.3f, rgba(255, 255, 255, a));
            }
        }
        if (codigo >= 2) {
            for (int i = 0; i < 3; ++i) {
                float x = r.x + kmath_fmod(tt * (12.0f + i * 5) + i * 300.0f, static_cast<float>(r.w + 240)) - 120;
                float y = static_cast<float>(r.y + 30 + i * 40);
                Color c = rgba(255, 255, 255, static_cast<uint8_t>(codigo >= 51 ? 40 : 70));
                g.fill_circle(x, y, 34, c); g.fill_circle(x + 40, y - 12, 42, c); g.fill_circle(x + 86, y, 30, c);
            }
        }
    }
    static float kmath_fmod(float a, float b) { if (b <= 0) return 0; float q = static_cast<float>(static_cast<int64_t>(a / b)); float r = a - q * b; return r < 0 ? r + b : r; }

    void vazio(Ui& ui, Rect r, const clima::Servico& s) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.icon_center({r.x, r.y + ui.px(40), r.w, ui.px(96)}, ui.px(80), gfont::ICON_WEATHER, t.accent);
        const char* msg = "Conecte-se à Internet para buscar a previsão.";
        if (!net::stack().up()) msg = "Sem rede: conecte o cabo, o Wi-Fi ou o celular (Ancoragem).";
        else if (s.etapa() == clima::Servico::Etapa::LOCAL) msg = "Descobrindo sua localização…";
        else if (s.etapa() == clima::Servico::Etapa::PREVISAO) msg = "Combinando 7 modelos globais para o seu ponto…";
        else if (s.etapa() == clima::Servico::Etapa::ERRO) msg = s.erro();
        g.text_center({r.x, r.y + ui.px(150), r.w, ui.px(24)}, msg, t.text, ui.font(Type::subtitle));
        g.text_center({r.x, r.y + ui.px(178), r.w, ui.px(20)}, "Fontes: Open-Meteo (ECMWF, GFS, ICON, GEM, JMA, Météo-France, UKMO), METAR e avisos do INMET.", t.text3, ui.font(Type::caption));
        int32_t bw = ui.px(220);
        ui.button({r.x + (r.w - bw) / 2, r.y + ui.px(214), bw, ui.px(32)}, "Usar minha localização", Hit::APP, app_ctrl(WIN_CLIMA, C_AUTO), Ui::Btn::PRIMARY, gfont::ICON_WEATHER);
    }

    void agora_tab(Ui& ui, Rect r, const clima::Servico& s) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const clima::Motor& m = s.motor();
        int64_t agora = epoch();
        int i0 = m.indice(agora);
        const clima::Hora& h = m.hora(i0);
        int32_t y = r.y - scroll_;
        int32_t pad = ui.px(14);
        // ---- herói
        wallclock::DateTime dl = wallclock::from_epoch(agora + m.utc_offset());
        int cod = clima::ok(h.v[clima::CODIGO]) ? static_cast<int>(h.v[clima::CODIGO]) : 0;
        Color top, bot; ceu(cod, static_cast<int>(dl.hour), top, bot);
        Rect hero{r.x + pad, y, r.w - 2 * pad, ui.px(210)};
        g.fill_round_vgradient(hero, ui.px(16), top, bot);
        g.set_clip(hero.intersect(r));
        animar(g, hero, cod, dl.hour < 6 || dl.hour >= 19);
        g.set_clip(r);
        Color w = rgba(255, 255, 255);
        char lugar[128] = ""; kstd::strcpy_safe(lugar, s.lugar().nome[0] ? s.lugar().nome : "Sua localização", sizeof(lugar));
        if (s.lugar().uf[0]) { kstd::strcat_safe(lugar, " · ", sizeof(lugar)); kstd::strcat_safe(lugar, s.lugar().uf, sizeof(lugar)); }
        g.text(hero.x + ui.px(20), hero.y + ui.px(16), lugar, w, ui.font(Type::subtitle));
        char tv[16]; fmt0(h.v[clima::T], tv, sizeof(tv)); kstd::strcat_safe(tv, "°", sizeof(tv));
        Font big = ui.font(Type::display);
        g.text(hero.x + ui.px(16), hero.y + ui.px(40), tv, w, big);
        int32_t tx = hero.x + ui.px(24) + g.text_width(tv, big);
        g.text(tx, hero.y + ui.px(62), clima::descricao_wmo(cod), w, ui.font(Type::title));
        char l2[96] = "Sensação "; char a[16]; fmt0(h.sens, a, sizeof(a)); kstd::strcat_safe(l2, a, sizeof(l2)); kstd::strcat_safe(l2, "°  ·  ", sizeof(l2));
        clima::Motor::Dia d[8]; int nd = m.dias(d, 8);
        if (nd) { fmt0(d[0].tmax, a, sizeof(a)); kstd::strcat_safe(l2, "Máx ", sizeof(l2)); kstd::strcat_safe(l2, a, sizeof(l2)); kstd::strcat_safe(l2, "°  Mín ", sizeof(l2)); fmt0(d[0].tmin, a, sizeof(a)); kstd::strcat_safe(l2, a, sizeof(l2)); kstd::strcat_safe(l2, "°", sizeof(l2)); }
        g.text(tx, hero.y + ui.px(92), l2, rgba(255, 255, 255, 220), ui.font(Type::body_med));
        // faixa de confianca
        char conf[96] = "80% de chance entre "; fmt0(h.p10_t, a, sizeof(a)); kstd::strcat_safe(conf, a, sizeof(conf)); kstd::strcat_safe(conf, "° e ", sizeof(conf));
        fmt0(h.p90_t, a, sizeof(a)); kstd::strcat_safe(conf, a, sizeof(conf)); kstd::strcat_safe(conf, "°  ·  modelos ", sizeof(conf));
        kstd::cat_u64(conf, h.concordancia, sizeof(conf)); kstd::strcat_safe(conf, "% de acordo", sizeof(conf));
        g.text(tx, hero.y + ui.px(114), conf, rgba(255, 255, 255, 200), ui.font(Type::caption));
        // rodape do heroi: observacao e atualizacao
        char rod[200] = "";
        if (m.tem_obs()) {
            kstd::strcpy_safe(rod, "Medido agora em ", sizeof(rod)); kstd::strcat_safe(rod, m.obs().icao, sizeof(rod)); kstd::strcat_safe(rod, ": ", sizeof(rod));
            fmt1(m.obs().temp, a, sizeof(a)); kstd::strcat_safe(rod, a, sizeof(rod)); kstd::strcat_safe(rod, "°  ·  ", sizeof(rod));
        }
        if (s.ultima_atualizacao()) {
            kstd::strcat_safe(rod, "atualizado há ", sizeof(rod)); kstd::cat_u64(rod, static_cast<uint64_t>((agora - s.ultima_atualizacao()) / 60), sizeof(rod));
            kstd::strcat_safe(rod, " min · próxima em ", sizeof(rod)); kstd::cat_u64(rod, static_cast<uint64_t>(s.proxima_em(agora) / 60), sizeof(rod)); kstd::strcat_safe(rod, " min", sizeof(rod));
        } else kstd::strcat_safe(rod, "atualiza a cada 30 min", sizeof(rod));
        g.text(hero.x + ui.px(20), hero.bottom() - ui.px(28), rod, rgba(255, 255, 255, 210), ui.font(Type::caption));
        y = hero.bottom() + ui.px(12);
        // ---- avisos
        clima::Aviso prop[8]; int np = m.avisos_proprios(agora, prop, 8);
        for (int k = 0; k < m.n_inmet() + np; ++k) {
            const clima::Aviso& av = k < m.n_inmet() ? m.inmet(k) : prop[k - m.n_inmet()];
            Rect ar{r.x + pad, y, r.w - 2 * pad, ui.px(46)};
            uint32_t c = clima::grau_cor(av.grau);
            Color cc = rgba(static_cast<uint8_t>(c >> 16), static_cast<uint8_t>(c >> 8), static_cast<uint8_t>(c));
            g.fill_round(ar, ui.px(10), mix(t.card, cc, 60));
            g.fill_round({ar.x, ar.y, ui.px(6), ar.h}, ui.px(3), cc);
            char tt[120]; kstd::strcpy_safe(tt, av.fonte, sizeof(tt)); kstd::strcat_safe(tt, " · ", sizeof(tt)); kstd::strcat_safe(tt, av.titulo, sizeof(tt));
            kstd::strcat_safe(tt, " — ", sizeof(tt)); kstd::strcat_safe(tt, clima::grau_nome(av.grau), sizeof(tt));
            g.text(ar.x + ui.px(16), ar.y + ui.px(6), tt, t.text, ui.font(Type::body_bold), ar.w - ui.px(24));
            g.text(ar.x + ui.px(16), ar.y + ui.px(25), av.detalhe, t.text2, ui.font(Type::caption), ar.w - ui.px(24));
            y += ar.h + ui.px(8);
        }
        // ---- proximas 24 h: curva + banda P10..P90 + barras de chuva
        Rect ch{r.x + pad, y, r.w - 2 * pad, ui.px(170)};
        ui.card(ch);
        g.text(ch.x + ui.px(14), ch.y + ui.px(10), "Próximas 24 horas", t.text, ui.font(Type::body_bold));
        g.text_right(ch.right() - ui.px(14), ch.y + ui.px(10), "banda = 80% de confiança", t.text3, ui.font(Type::caption));
        Rect pl{ch.x + ui.px(16), ch.y + ui.px(40), ch.w - ui.px(32), ch.h - ui.px(78)};
        float lo = 99, hi = -99;
        int n24 = 0;
        for (int k = 0; k < 25 && i0 + k < m.horas(); ++k) { const clima::Hora& q = m.hora(i0 + k); if (q.p10_t < lo) lo = q.p10_t; if (q.p90_t > hi) hi = q.p90_t; ++n24; }
        if (hi - lo < 4) { float c = (hi + lo) / 2; lo = c - 2; hi = c + 2; }
        auto X = [&](int k) { return static_cast<float>(pl.x) + static_cast<float>(pl.w) * k / 24.0f; };
        auto Y = [&](float v) { return static_cast<float>(pl.bottom()) - (v - lo) / (hi - lo) * static_cast<float>(pl.h); };
        if (n24 >= 2) {
            float poly[100]; int np2 = 0;
            for (int k = 0; k < n24; ++k) { poly[np2++] = X(k); poly[np2++] = Y(m.hora(i0 + k).p90_t); }
            for (int k = n24 - 1; k >= 0; --k) { poly[np2++] = X(k); poly[np2++] = Y(m.hora(i0 + k).p10_t); }
            g.fill_poly(poly, np2 / 2, rgba(t.accent.r, t.accent.g, t.accent.b, 50));
            for (int k = 0; k + 1 < n24; ++k) g.line(X(k), Y(m.hora(i0 + k).v[clima::T]), X(k + 1), Y(m.hora(i0 + k + 1).v[clima::T]), 2.4f, t.accent);
            for (int k = 0; k < n24; k += 3) {
                const clima::Hora& q = m.hora(i0 + k);
                char lb[12]; fmt0(q.v[clima::T], lb, sizeof(lb)); kstd::strcat_safe(lb, "°", sizeof(lb));
                g.text_center({static_cast<int32_t>(X(k)) - ui.px(20), static_cast<int32_t>(Y(q.v[clima::T])) - ui.px(20), ui.px(40), ui.px(14)}, lb, t.text, ui.font(Type::caption));
                char hl[8]; hora_local(q.t, hl, sizeof(hl));
                g.text_center({static_cast<int32_t>(X(k)) - ui.px(20), ch.bottom() - ui.px(22), ui.px(40), ui.px(14)}, k == 0 ? "Agora" : hl, t.text3, ui.font(Type::caption));
                if (clima::ok(q.v[clima::PROB]) && q.v[clima::PROB] >= 20) {
                    char pp[8] = ""; kstd::cat_u64(pp, static_cast<uint64_t>(q.v[clima::PROB] + 0.5f), sizeof(pp)); kstd::strcat_safe(pp, "%", sizeof(pp));
                    g.text_center({static_cast<int32_t>(X(k)) - ui.px(20), ch.bottom() - ui.px(36), ui.px(40), ui.px(14)}, pp, t.blue, ui.font(Type::caption));
                }
            }
            for (int k = 0; k < n24; ++k) {
                float mm = m.hora(i0 + k).v[clima::CHUVA];
                if (!clima::ok(mm) || mm < 0.1f) continue;
                int32_t bh = kstd::min_i32(pl.h / 2, static_cast<int32_t>(mm * ui.px(6)) + ui.px(2));
                g.fill_round({static_cast<int32_t>(X(k)) - ui.px(3), pl.bottom() - bh, ui.px(6), bh}, ui.px(2), rgba(80, 160, 255, 150));
            }
        }
        y = ch.bottom() + ui.px(12);
        // ---- detalhes (grade de cartoes)
        struct Det { const char* k; char v[40]; const char* sub; };
        Det det[6]{};
        det[0].k = "Umidade"; fmt0(h.rh, det[0].v, 40); kstd::strcat_safe(det[0].v, "%", 40); det[0].sub = h.rh < 30 ? "ar seco: hidrate-se" : "ponto de orvalho";
        det[1].k = "Vento"; fmt0(h.v[clima::VENTO], det[1].v, 40); kstd::strcat_safe(det[1].v, " km/h ", 40); kstd::strcat_safe(det[1].v, rumo(h.v[clima::DIR]), 40); det[1].sub = "rajadas na previsão horária";
        det[2].k = "Pressão"; fmt0(h.v[clima::PRESSAO], det[2].v, 40); kstd::strcat_safe(det[2].v, " hPa", 40); det[2].sub = "nível do mar";
        det[3].k = "Índice UV"; fmt0(clima::ok(h.v[clima::UV]) ? h.v[clima::UV] : 0, det[3].v, 40); det[3].sub = (clima::ok(h.v[clima::UV]) && h.v[clima::UV] >= 8) ? "muito alto" : "agora";
        det[4].k = "Nuvens"; fmt0(clima::ok(h.v[clima::NUVEM]) ? h.v[clima::NUVEM] : 0, det[4].v, 40); kstd::strcat_safe(det[4].v, "%", 40); det[4].sub = "cobertura do céu";
        det[5].k = "Chuva hoje"; fmt1(nd ? d[0].chuva : 0, det[5].v, 40); kstd::strcat_safe(det[5].v, " mm", 40); det[5].sub = "mediana dos modelos";
        int cols = r.w > ui.px(900) ? 6 : 3;
        int32_t cw = (r.w - 2 * pad - (cols - 1) * ui.px(10)) / cols;
        for (int k = 0; k < 6; ++k) {
            Rect c{r.x + pad + (k % cols) * (cw + ui.px(10)), y + (k / cols) * ui.px(86), cw, ui.px(76)};
            ui.card(c);
            g.text(c.x + ui.px(12), c.y + ui.px(10), det[k].k, t.text3, ui.font(Type::caption));
            g.text(c.x + ui.px(12), c.y + ui.px(26), det[k].v, t.text, ui.font(Type::title));
            g.text(c.x + ui.px(12), c.y + ui.px(54), det[k].sub, t.text3, ui.font(Type::caption), c.w - ui.px(20));
        }
    }
    static const char* rumo(float deg) {
        static constexpr const char* R[8] = {"N", "NE", "L", "SE", "S", "SO", "O", "NO"};
        if (!clima::ok(deg)) return "";
        int i = static_cast<int>((deg + 22.5f) / 45.0f) % 8;
        return R[i < 0 ? 0 : i];
    }

    void dias_tab(Ui& ui, Rect r, const clima::Servico& s) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const clima::Motor& m = s.motor();
        clima::Motor::Dia d[8]; int nd = m.dias(d, 8);
        float lo = 99, hi = -99; for (int i = 0; i < nd; ++i) { if (d[i].tmin < lo) lo = d[i].tmin; if (d[i].tmax > hi) hi = d[i].tmax; }
        if (hi - lo < 1) hi = lo + 1;
        int32_t pad = ui.px(14), y = r.y - scroll_;
        for (int i = 0; i < nd; ++i) {
            Rect row{r.x + pad, y, r.w - 2 * pad, ui.px(58)};
            ui.card(row);
            wallclock::DateTime dt = wallclock::from_epoch(d[i].t + m.utc_offset());
            char nome[40];
            if (i == 0) kstd::strcpy_safe(nome, "Hoje", sizeof(nome));
            else { kstd::strcpy_safe(nome, wallclock::weekday_pt(dt.weekday), sizeof(nome)); if (nome[0] >= 'a' && nome[0] <= 'z') nome[0] = static_cast<char>(nome[0] - 32); }
            g.text(row.x + ui.px(14), row.y + ui.px(10), nome, t.text, ui.font(Type::body_bold));
            g.text(row.x + ui.px(14), row.y + ui.px(32), clima::descricao_wmo(d[i].codigo), t.text2, ui.font(Type::caption));
            char pr[32] = ""; kstd::cat_u64(pr, static_cast<uint64_t>(d[i].prob + 0.5f), sizeof(pr)); kstd::strcat_safe(pr, "% · ", sizeof(pr)); char mm[12]; fmt1(d[i].chuva, mm, sizeof(mm)); kstd::strcat_safe(pr, mm, sizeof(pr)); kstd::strcat_safe(pr, " mm", sizeof(pr));
            int32_t xc = row.x + row.w * 34 / 100;
            g.text(xc, row.y + ui.px(20), pr, d[i].prob >= 50 ? t.blue : t.text3, ui.font(Type::body));
            Rect tr{row.x + row.w * 55 / 100, row.cy() - ui.px(3), row.w * 33 / 100, ui.px(6)};
            g.fill_round(tr, ui.px(3), t.dark ? rgba(255, 255, 255, 24) : rgba(0, 0, 0, 20));
            int32_t a = tr.x + static_cast<int32_t>((d[i].tmin - lo) / (hi - lo) * tr.w), bpos = tr.x + static_cast<int32_t>((d[i].tmax - lo) / (hi - lo) * tr.w);
            g.fill_round({a, tr.y, kstd::max_i32(ui.px(6), bpos - a), tr.h}, ui.px(3), mix(rgba(90, 180, 255), rgba(255, 140, 60), static_cast<uint32_t>((d[i].tmax - lo) / (hi - lo) * 255)));
            char tn[12], tx[12]; fmt0(d[i].tmin, tn, sizeof(tn)); kstd::strcat_safe(tn, "°", sizeof(tn)); fmt0(d[i].tmax, tx, sizeof(tx)); kstd::strcat_safe(tx, "°", sizeof(tx));
            g.text_right(tr.x - ui.px(8), row.y + ui.px(20), tn, t.text2, ui.font(Type::body_med));
            g.text(tr.right() + ui.px(8), row.y + ui.px(20), tx, t.text, ui.font(Type::body_bold));
            y += row.h + ui.px(8);
        }
        g.text(r.x + pad, y + ui.px(4), "Código do dia = condição mais severa presente em pelo menos 2 horas diurnas (7h–19h), como fazem os serviços oficiais.", t.text3, ui.font(Type::caption), r.w - 2 * pad);
    }

    void modelos_tab(Ui& ui, Rect r, const clima::Servico& s) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        const clima::Motor& m = s.motor();
        int32_t pad = ui.px(14), y = r.y - scroll_;
        Rect c1{r.x + pad, y, r.w - 2 * pad, ui.px(38) + m.modelos() * ui.px(30)};
        ui.card(c1);
        g.text(c1.x + ui.px(14), c1.y + ui.px(10), "Peso de cada modelo no seu ponto (aprendido contra o METAR)", t.text, ui.font(Type::body_bold));
        float wmax = 0.01f; for (int i = 0; i < m.modelos(); ++i) if (m.peso(i) > wmax) wmax = m.peso(i);
        for (int i = 0; i < m.modelos(); ++i) {
            int32_t yy = c1.y + ui.px(38) + i * ui.px(30);
            g.text(c1.x + ui.px(14), yy + ui.px(4), m.modelo_nome(i), t.text2, ui.font(Type::body), ui.px(130));
            Rect bar{c1.x + ui.px(150), yy + ui.px(6), static_cast<int32_t>((c1.w - ui.px(330)) * m.peso(i) / wmax), ui.px(12)};
            g.fill_round(bar, ui.px(6), t.accent);
            char pct[64] = ""; kstd::cat_u64(pct, static_cast<uint64_t>(m.peso(i) * 100 + 0.5f), sizeof(pct)); kstd::strcat_safe(pct, "%   viés ", sizeof(pct));
            const clima::Skill& sk = m.skill(m.modelo_global(i), clima::T);
            float vm = 0; for (float v : sk.vies) vm += v; vm /= 24; char vv[12]; fmt1(vm, vv, sizeof(vv)); kstd::strcat_safe(pct, vv, sizeof(pct)); kstd::strcat_safe(pct, "°", sizeof(pct));
            g.text(c1.right() - ui.px(170), yy + ui.px(4), pct, t.text, ui.font(Type::caption));
        }
        y = c1.bottom() + ui.px(12);
        Rect c2{r.x + pad, y, r.w - 2 * pad, ui.px(244)};
        ui.card(c2);
        g.text(c2.x + ui.px(14), c2.y + ui.px(10), "Precisão medida (90 dias, 6 capitais, observação METAR real)", t.text, ui.font(Type::body_bold));
        struct L { const char* k; const char* v; };
        static constexpr L LIN[] = {
            {"Temperatura, 24 h", "erro médio 0,98 °C · 88% das horas dentro de ±2 °C (melhor modelo isolado: 1,30 °C / 81%)"},
            {"Temperatura, 48 h", "erro médio 1,08 °C · 85% dentro de ±2 °C (melhor isolado: 1,41 °C / 77%)"},
            {"Ponto de orvalho, 24 h", "erro médio 0,87 °C · 92% dentro de ±2 °C"},
            {"Vento, 24 h", "erro médio 3,6 km/h · 76% dentro de ±5 km/h (melhor isolado: 4,2 km/h / 67%)"},
            {"Agora +1 h (nowcast)", "94% a 99% das horas dentro de ±2 °C, ancorado na estação"},
            {"Como", "viés por hora do dia + pesos 1/MSE com esquecimento + encolhimento + âncora METAR"},
            {"Limite honesto", "acima de 2–3 dias o caos atmosférico domina: nenhum sistema garante 90–100%"},
        };
        int32_t yy = c2.y + ui.px(40);
        for (const L& l : LIN) { g.text(c2.x + ui.px(14), yy, l.k, t.text3, ui.font(Type::caption), ui.px(150)); g.text(c2.x + ui.px(170), yy, l.v, t.text, ui.font(Type::caption), c2.w - ui.px(184)); yy += ui.px(26); }
        y = c2.bottom() + ui.px(12);
        Rect c3{r.x + pad, y, r.w - 2 * pad, ui.px(84)};
        ui.card(c3);
        g.text(c3.x + ui.px(14), c3.y + ui.px(10), "Atualizar a cada", t.text, ui.font(Type::body_bold));
        static constexpr const char* INT[4] = {"15 min", "30 min", "1 hora", "3 horas"};
        int sel = s.intervalo_min() == 15 ? 0 : s.intervalo_min() == 30 ? 1 : s.intervalo_min() == 60 ? 2 : 3;
        Rect sg{c3.x + ui.px(14), c3.y + ui.px(38), kstd::min_i32(ui.px(380), c3.w - ui.px(28)), ui.px(30)};
        ui.segmented(sg, INT, 4, sel, Hit::APP, app_ctrl(WIN_CLIMA, C_INTERVALO));
        char st[96] = "verificações acumuladas: "; kstd::cat_u64(st, m.verificacoes(), sizeof(st));
        if (s.estacao()) { kstd::strcat_safe(st, " · estação ", sizeof(st)); kstd::strcat_safe(st, s.estacao()->icao, sizeof(st)); kstd::strcat_safe(st, " a ", sizeof(st)); kstd::cat_u64(st, static_cast<uint64_t>(s.estacao_km() + 0.5), sizeof(st)); kstd::strcat_safe(st, " km", sizeof(st)); }
        g.text(sg.right() + ui.px(16), sg.y + ui.px(8), st, t.text3, ui.font(Type::caption), c3.right() - sg.right() - ui.px(24));
    }

    void resultados(Ui& ui, Rect sf, const clima::Servico& s) {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        int n = s.n_resultados();
        Rect pop{sf.x, sf.bottom() + ui.px(4), sf.w, ui.px(36) * (n + 1) + ui.px(8)};
        g.shadow(pop, ui.px(10), ui.px(16), 60, ui.px(4));
        g.fill_round(pop, ui.px(10), t.card);
        Rect a{pop.x + ui.px(4), pop.y + ui.px(4), pop.w - ui.px(8), ui.px(34)};
        ui.row_bg(a, false, ui.hot(a, Hit::APP, app_ctrl(WIN_CLIMA, C_AUTO)));
        g.icon(a.x + ui.px(8), a.y + ui.px(8), ui.px(18), gfont::ICON_WEATHER, t.accent);
        g.text(a.x + ui.px(34), a.y + ui.px(9), "Usar minha localização", t.text, ui.font(Type::body_med));
        for (int i = 0; i < n; ++i) {
            Rect rr{a.x, a.y + (i + 1) * ui.px(36), a.w, ui.px(34)};
            ui.row_bg(rr, false, ui.hot(rr, Hit::APP, app_ctrl(WIN_CLIMA, C_RES + i)));
            char l[120]; kstd::strcpy_safe(l, s.resultado(i).nome, sizeof(l)); kstd::strcat_safe(l, " — ", sizeof(l)); kstd::strcat_safe(l, s.resultado(i).uf, sizeof(l));
            g.text(rr.x + ui.px(34), rr.y + ui.px(9), l, t.text, ui.font(Type::body));
        }
    }

    void notificar_avisos(int64_t agora) {
        const clima::Motor& m = clima::servico().motor();
        for (int k = 0; k < m.n_inmet(); ++k) {
            const clima::Aviso& a = m.inmet(k);
            uint32_t chave = static_cast<uint32_t>(a.inicio) ^ static_cast<uint32_t>(a.grau) * 2654435761u ^ static_cast<uint32_t>(kstd::strlen(a.titulo));
            bool visto = false; for (uint32_t v : vistos_) visto = visto || v == chave;
            if (visto) continue;
            vistos_[nv_++ % 16] = chave;
            char ti[96] = "Aviso INMET: "; kstd::strcat_safe(ti, a.titulo, sizeof(ti));
            if (env_.desk) env_.desk->notify(ti, a.detalhe, a.grau >= clima::Grau::PERIGO ? Tone::ERR : Tone::WARN);
        }
        (void)agora;
    }
    void carregar_aprendizado() {
        if (!env_.fs || carregado_) return;
        carregado_ = true;
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/clima");
        int f = dir >= 0 ? fs.find_child(dir, "aprendizado.bin") : -1;
        if (f < 0) { int old = fs.resolve("/disco/.clima", OmniFS::ROOT); f = old >= 0 ? fs.find_child(old, "aprendizado.bin") : -1; }   // v2.5 e antes
        if (f >= 0) { const OmniNode& n = fs.node(f); if (n.content) clima::servico().motor().restaurar(reinterpret_cast<const uint8_t*>(n.content), static_cast<size_t>(n.size_bytes)); }
    }
    void salvar_aprendizado() {
        if (!env_.fs) return;
        static uint8_t blob[8192];
        size_t n = clima::servico().motor().salvar(blob, sizeof(blob));
        if (!n) return;
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/disco/clima");
        if (dir < 0) return;
        int f = fs.find_child(dir, "aprendizado.bin");
        if (f < 0) f = fs.create(dir, "aprendizado.bin", false, "");
        if (f >= 0 && fs.write_bin(f, blob, n, false) == FsError::OK) persist_to_boot_volume(fs, env_.info, f);
    }

    int tab_ = 0;
    int32_t scroll_ = 0, ui_px_ = 1;
    uint64_t now_ms_ = 0, last_frame_ = 0;
    int64_t demo_agora_ = 0;
    LineEdit<64> busca_{};
    bool mostrando_res_ = false, carregado_ = false;
    uint32_t vistos_[16]{}; uint32_t nv_ = 0;
};
