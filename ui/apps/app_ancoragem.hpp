#pragma once
// Ancoragem e Roteador (v2.6) — compartilha a conexao que o aparelho ja esta
// usando (Ethernet, Wi-Fi cliente ou dados moveis) sem precisar trocar de
// interface, como o "Baidu WiFi": NAPT + DHCP + DNS proprios (net/router.hpp).
//
// Vias de compartilhamento e o que cada uma exige, sem maquiagem:
//   Cabo (Ethernet LAN) ... FUNCIONA: segunda placa (virtio-net/e1000) vira a LAN.
//   Dados moveis ........ FUNCIONA como uplink: modem AT + PPP (todas as
//                          operadoras BR, APN automatico pelo IMSI).
//   USB (RNDIS/NCM) ...... exige controlador USB em modo dispositivo (OTG/UDC);
//                          PCs so tem xHCI hospedeiro -> indisponivel no PC.
//   Bluetooth PAN ........ exige pilha BT (HCI/L2CAP/BNEP) — ainda nao ha driver.
//   Wi-Fi ponto de acesso  exige driver Wi-Fi com modo AP (beacons/WPA2) — idem.
// A tela mostra cada via com o motivo exato, nunca um interruptor que nao faz nada.
#include "../app_base.hpp"
#include "../telefonia_central.hpp"
#include "../../net/router.hpp"
#include "../../kernel/telephony/operators_br.hpp"

class AncoragemApp final : public App {
public:
    enum Ctrl : int32_t { C_LIGAR = 1, C_ISOLAR = 2, C_DADOS = 3, C_COTA = 10, C_BLOQ = 60 };
    bool animating() const override { return router::global().running(); }
    void tick(uint64_t now) override { if (now - ult_ > 1000) { ult_ = now; redraw(); } }

    void click(int32_t c, int32_t, int32_t) override {
        router::Router& r = router::global();
        if (c == C_LIGAR) {
            if (r.running()) { r.stop(); msg_ = "Compartilhamento desligado."; }
            else if (!hal::net_lan_nic()) msg_ = "Conecte uma segunda placa de rede (cabo) para a rede local.";
            else if (!net::stack().up()) msg_ = "Sem Internet para compartilhar: conecte Ethernet, Wi-Fi ou dados móveis.";
            else { r.start(&net::stack(), hal::net_lan_nic()); r.set_isolation(isolar_); msg_ = "Compartilhando em 192.168.77.1/24 (DHCP ativo)."; }
        } else if (c == C_ISOLAR) { isolar_ = !isolar_; r.set_isolation(isolar_); }
        else if (c == C_DADOS) {
            telefonia::Central& ce = telefonia::central();
            if (ce.dados_fase()) ce.dados_desligar();
            else if (!ce.tem_modem()) msg_ = "Nenhum modem celular conectado.";
            else msg_ = ce.dados_ligar() ? "Conectando dados móveis…" : "Não foi possível iniciar os dados.";
        } else if (c >= C_COTA && c < C_COTA + 50) {
            const router::Client* cs[50]; int n = r.clients(cs, 50); int i = c - C_COTA;
            if (i < n) { static constexpr uint64_t Q[4] = {0, 500ull << 20, 1ull << 30, 5ull << 30}; int k = (cota_idx_[i] + 1) % 4; cota_idx_[i] = static_cast<uint8_t>(k); r.set_quota(cs[i]->ip, Q[k]); }
        } else if (c >= C_BLOQ && c < C_BLOQ + 50) {
            const router::Client* cs[50]; int n = r.clients(cs, 50); int i = c - C_BLOQ;
            if (i < n) r.set_block(cs[i]->ip, !cs[i]->blocked);
        }
        redraw();
    }

    void render(Ui& ui, Rect b, bool) override {
        Compositor& g = *ui.g; const Theme& t = *ui.t;
        g.fill_rect(b, t.window);
        router::Router& r = router::global();
        int32_t pad = ui.px(16), y = b.y + pad, w = b.w - 2 * pad;
        // ---- cartao principal
        Rect hero{b.x + pad, y, w, ui.px(118)};
        g.fill_round_vgradient(hero, ui.px(14), r.running() ? rgba(110, 90, 255) : rgba(70, 74, 90), r.running() ? rgba(60, 40, 200) : rgba(40, 42, 54));
        g.icon(hero.x + ui.px(20), hero.y + ui.px(22), ui.px(44), gfont::ICON_HOTSPOT, rgba(255, 255, 255));
        g.text(hero.x + ui.px(80), hero.y + ui.px(18), r.running() ? "Compartilhando a Internet" : "Compartilhamento desligado", rgba(255, 255, 255), ui.font(Type::title));
        char l[160] = "Origem: "; kstd::strcat_safe(l, net::stack().has_nic() ? net::stack().nic_name() : "nenhuma", sizeof(l));
        if (net::stack().up()) { kstd::strcat_safe(l, " · ", sizeof(l)); ip(net::stack().ip(), l, sizeof(l)); }
        g.text(hero.x + ui.px(80), hero.y + ui.px(48), l, rgba(255, 255, 255, 220), ui.font(Type::body), hero.w - ui.px(240));
        char l2[160] = "Rede local: ";
        kstd::strcat_safe(l2, hal::net_lan_nic() ? hal::net_lan_nic()->name() : "sem segunda placa", sizeof(l2));
        if (r.running()) { kstd::strcat_safe(l2, " · ", sizeof(l2)); kstd::cat_u64(l2, static_cast<uint64_t>(r.client_count()), sizeof(l2)); kstd::strcat_safe(l2, " aparelho(s), ", sizeof(l2)); kstd::cat_u64(l2, static_cast<uint64_t>(r.active_flows()), sizeof(l2)); kstd::strcat_safe(l2, " fluxos NAT", sizeof(l2)); }
        g.text(hero.x + ui.px(80), hero.y + ui.px(70), l2, rgba(255, 255, 255, 200), ui.font(Type::caption), hero.w - ui.px(240));
        ui.button({hero.right() - ui.px(150), hero.y + ui.px(20), ui.px(130), ui.px(34)}, r.running() ? "Desligar" : "Compartilhar", Hit::APP, app_ctrl(WIN_ANCORAGEM, C_LIGAR), r.running() ? Ui::Btn::DANGER : Ui::Btn::PRIMARY);
        ui.button({hero.right() - ui.px(150), hero.y + ui.px(62), ui.px(130), ui.px(30)}, isolar_ ? "Isolamento: sim" : "Isolamento: não", Hit::APP, app_ctrl(WIN_ANCORAGEM, C_ISOLAR));
        y = hero.bottom() + ui.px(12);
        if (msg_[0]) { g.text(b.x + pad, y, msg_, t.text2, ui.font(Type::caption), w); y += ui.px(20); }
        // ---- vias
        struct Via { const char* nome; bool ok; const char* motivo; };
        const bool lan = hal::net_lan_nic() != nullptr;
        telefonia::Central& ce = telefonia::central();
        const Via V[5] = {
            {"Cabo (Ethernet)", lan, lan ? "segunda placa pronta: NAT + DHCP + DNS" : "conecte uma segunda placa de rede"},
            {"Dados móveis", ce.tem_modem(), ce.tem_modem() ? "modem pronto (uplink PPP)" : "sem modem celular (COM2/USB)"},
            {"USB (RNDIS/NCM)", false, "PC só tem USB hospedeiro (sem controlador OTG/dispositivo)"},
            {"Bluetooth (PAN)", false, "pilha Bluetooth ainda sem driver"},
            {"Wi-Fi (ponto de acesso)", false, "driver Wi-Fi com modo AP ainda não disponível"},
        };
        int cols = b.w > ui.px(860) ? 5 : 3;
        int32_t cw = (w - (cols - 1) * ui.px(8)) / cols;
        for (int i = 0; i < 5; ++i) {
            Rect c{b.x + pad + (i % cols) * (cw + ui.px(8)), y + (i / cols) * ui.px(80), cw, ui.px(72)};
            ui.card(c);
            g.fill_circle(static_cast<float>(c.x + ui.px(16)), static_cast<float>(c.y + ui.px(18)), static_cast<float>(ui.px(5)), V[i].ok ? t.green : t.text3);
            g.text(c.x + ui.px(28), c.y + ui.px(10), V[i].nome, t.text, ui.font(Type::body_bold), c.w - ui.px(36));
            g.text(c.x + ui.px(12), c.y + ui.px(34), V[i].motivo, t.text3, ui.font(Type::caption), c.w - ui.px(20));
        }
        y += ((5 + cols - 1) / cols) * ui.px(80) + ui.px(4);
        // ---- chip e operadora
        Rect op{b.x + pad, y, w, ui.px(92)};
        ui.card(op);
        const modem::Status& s = ce.st();
        g.text(op.x + ui.px(14), op.y + ui.px(10), "Chip e operadora", t.text, ui.font(Type::body_bold));
        char a[200];
        if (!ce.tem_modem()) kstd::strcpy_safe(a, "Nenhum modem detectado. Compatível com Vivo, Claro, TIM, Algar, Brisanet, Surf e MVNOs (APN automático pelo IMSI, 2G/3G/4G/5G).", sizeof(a));
        else {
            kstd::strcpy_safe(a, operadoras::nome_exibicao(s.op), sizeof(a));
            if (s.op) { kstd::strcat_safe(a, " · APN ", sizeof(a)); kstd::strcat_safe(a, s.op->apn, sizeof(a)); char rt[32]; kstd::strcat_safe(a, " · ", sizeof(a)); kstd::strcat_safe(a, operadoras::rats_texto(s.op->rats, rt, sizeof(rt)), sizeof(a)); }
            if (s.gen) { kstd::strcat_safe(a, " · agora ", sizeof(a)); kstd::cat_u64(a, static_cast<uint64_t>(s.gen), sizeof(a)); kstd::strcat_safe(a, "G ", sizeof(a)); kstd::cat_i64(a, s.dbm, sizeof(a)); kstd::strcat_safe(a, " dBm", sizeof(a)); }
        }
        g.text(op.x + ui.px(14), op.y + ui.px(32), a, t.text2, ui.font(Type::caption), op.w - ui.px(200));
        int f = ce.dados_fase();
        const char* dl = f == 0 ? "Ligar dados móveis" : f == 1 ? "Conectando…" : f == 2 ? "Desligar dados" : "Encerrando…";
        ui.button({op.right() - ui.px(180), op.y + ui.px(26), ui.px(166), ui.px(32)}, dl, Hit::APP, app_ctrl(WIN_ANCORAGEM, C_DADOS), f == 2 ? Ui::Btn::DANGER : Ui::Btn::SECONDARY, gfont::ICON_SIGNAL, ce.tem_modem());
        if (f == 2) { char p[96] = "PPP ativo · "; ip(ce.ppp_link().ip(), p, sizeof(p)); kstd::strcat_safe(p, " · autenticação ", sizeof(p)); kstd::strcat_safe(p, ce.ppp_link().auth_used(), sizeof(p)); g.text(op.x + ui.px(14), op.y + ui.px(66), p, t.green, ui.font(Type::caption)); }
        else if (ce.dados_erro()[0]) g.text(op.x + ui.px(14), op.y + ui.px(66), ce.dados_erro(), t.orange, ui.font(Type::caption));
        y = op.bottom() + ui.px(12);
        // ---- clientes
        g.text(b.x + pad, y, "Aparelhos conectados", t.text, ui.font(Type::subtitle)); y += ui.px(26);
        const router::Client* cs[50]; int n = r.clients(cs, 50);
        if (!n) { g.text(b.x + pad, y, r.running() ? "Aguardando aparelhos pedirem endereço (DHCP)…" : "Ligue o compartilhamento para ver aparelhos.", t.text3, ui.font(Type::body)); return; }
        for (int i = 0; i < n && y < b.bottom() - ui.px(40); ++i) {
            const router::Client& c = *cs[i];
            Rect row{b.x + pad, y, w, ui.px(44)};
            ui.card(row);
            char nm[64]; kstd::strcpy_safe(nm, c.host[0] ? c.host : "aparelho", sizeof(nm));
            g.text(row.x + ui.px(14), row.y + ui.px(6), nm, c.blocked ? t.text3 : t.text, ui.font(Type::body_bold));
            char d[120] = ""; ip(c.ip, d, sizeof(d)); kstd::strcat_safe(d, " · ↓ ", sizeof(d)); bytes(c.rx_bytes, d, sizeof(d)); kstd::strcat_safe(d, " · ↑ ", sizeof(d)); bytes(c.tx_bytes, d, sizeof(d));
            if (c.limit_bytes) { kstd::strcat_safe(d, " · cota ", sizeof(d)); bytes(c.limit_bytes, d, sizeof(d)); }
            g.text(row.x + ui.px(14), row.y + ui.px(24), d, t.text3, ui.font(Type::caption));
            static constexpr const char* QN[4] = {"Sem cota", "500 MB", "1 GB", "5 GB"};
            ui.button({row.right() - ui.px(220), row.y + ui.px(8), ui.px(100), ui.px(28)}, QN[cota_idx_[i] % 4], Hit::APP, app_ctrl(WIN_ANCORAGEM, C_COTA + i));
            ui.button({row.right() - ui.px(112), row.y + ui.px(8), ui.px(100), ui.px(28)}, c.blocked ? "Liberar" : "Bloquear", Hit::APP, app_ctrl(WIN_ANCORAGEM, C_BLOQ + i), c.blocked ? Ui::Btn::PRIMARY : Ui::Btn::SECONDARY);
            y += row.h + ui.px(6);
        }
    }

private:
    static void ip(uint32_t v, char* o, size_t n) { for (int i = 3; i >= 0; --i) { kstd::cat_u64(o, (v >> (i * 8)) & 255, n); if (i) kstd::strcat_safe(o, ".", n); } }
    static void bytes(uint64_t b, char* o, size_t n) {
        if (b >= (1ull << 30)) { kstd::cat_u64(o, b >> 30, n); kstd::strcat_safe(o, ",", n); kstd::cat_u64(o, ((b * 10) >> 30) % 10, n); kstd::strcat_safe(o, " GB", n); }
        else if (b >= (1ull << 20)) { kstd::cat_u64(o, b >> 20, n); kstd::strcat_safe(o, " MB", n); }
        else { kstd::cat_u64(o, b >> 10, n); kstd::strcat_safe(o, " KB", n); }
    }
    bool isolar_ = false;
    const char* msg_ = "";
    uint8_t cota_idx_[50]{};
    uint64_t ult_ = 0;
};
