#pragma once
// GiraOS Elite v4.6 — Telas dedicadas de Wi-Fi e Bluetooth em TELA CHEIA
// (frente Wi-Fi/Bluetooth, 2026-12-09).
//
// Padrao "Configuracoes > Rede" (Windows/macOS/Android/One UI/HarmonyOS):
// uma pagina propria, com cabecalho (Voltar + interruptor + Atualizar),
// secoes e dialogos modais (senha do Wi-Fi, confirmacao SSP do Bluetooth).
// O flyout pequeno continua existindo e ganhou o botao "Abrir em tela cheia".
//
// Este arquivo tem DUAS partes:
//   1) Logica pura, testavel no host sem compositor: ordenacao por sinal,
//      validacao de senha 8..63, mensagens de erro em portugues, "conectado"
//      derivado de fontes reais, desconectar e esquecer.
//   2) Desenho: draw_wifi_page() e draw_bt_page(). Recebem uma VISTA
//      (WifiPageView / BtPageView) preenchida pelo Desktop com o estado real
//      e devolvem o layout (area rolavel, altura do conteudo e a lista de
//      alvos de foco, inclusive os que estao fora da area visivel, para que
//      Tab/setas consigam rolar ate eles). Nada e inventado: lista vazia diz
//      "Nenhuma rede encontrada" ou "Nenhum dispositivo próximo".
//
// Fontes de verdade: wifi_qca95xx::Qca95xxPcieDriver (varredura passiva por
// on_rx_frame), wifi_saved::WifiSavedStore (cofre cifrado) e
// bt_stack::Ar3012BluetoothStack (dispositivos, SSP, pareados).
//
// SEGREDOS: a senha so aparece na vista quando "mostrar senha" esta ligado,
// nunca vai para log, Event nem mensagem de erro. As mensagens de erro vem
// de texto fixo (netpg::connect_error_text), nunca da senha.
//
// LIMITES (declarados, sem simulacao de sucesso):
//   - WPS: no dialogo da rede, "WPS · botão" (PBC), "WPS · PIN" (8 digitos digitados no campo) e "Gerar PIN"
//     (o GiraOS gera o PIN e o mostra para ser digitado no roteador) chamam
//     Qca95xxPcieDriver::connect_wps (nao bloqueante). So foi validado contra o Registrar simulado
//     (tests/wps_registrar_sim.hpp); NAO contra um roteador real.
//   - WPA3-SAE: a rede aparece como "WPA3 · SAE" e conecta com senha de 8 a 63;
//     o estado do link vem do backend (connect_state/last_error), sem texto fixo.
//   - Bluetooth: a busca (inquiry) depende do transporte HCI, que nao e ligado
//     ao Desktop nesta versao. Sem transporte, a lista de proximos fica vazia e
//     a tela diz isso. PENDENTE HARDWARE no Dell Inspiron 5558 (Bluetooth AR3012).
//   - "Desconectar" no Bluetooth envia Disconnect HCI pela sessao SSP; a pilha
//     nao zera o flag de conexao, por isso "conectado" e derivado (bt_link_up).

#include "../include/types.hpp"
#include "../net/proto.hpp"
#include "../net/wifi_qca95xx_pcie.hpp"
#include "../net/wifi_saved.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "app_wifi.hpp"
#include "widgets.hpp"
#include "theme.hpp"

namespace netpg {

using WSec = wifi_qca95xx::Security;
using CRes = wifi_qca95xx::ConnectResult;

inline constexpr size_t PASS_MIN = 8u;
inline constexpr size_t PASS_MAX = wifi_saved::MAX_PASSPHRASE;   // 63 (WPA2-PSK)

// Tom das mensagens e dos avisos: 0 neutro, 1 ok, 2 aviso, 3 erro.
enum : uint8_t { TONE_INFO = 0, TONE_OK = 1, TONE_WARN = 2, TONE_ERR = 3 };

// Senha WPA2-PSK valida: 8..63 caracteres (WPA2/WPA3-PSK). Vazia ou curta: recusada.
inline bool pass_len_ok(size_t n) { return n >= PASS_MIN && n <= PASS_MAX; }

// ---- ordenacao por sinal (puro) ------------------------------------------
// Indices das redes visiveis ordenados por RSSI decrescente (mais forte
// primeiro). A rede conectada NAO entra: ela tem cartao proprio. Insercao
// estavel: redes de mesmo sinal mantem a ordem da varredura. Devolve quantos
// indices gravou em `out` (ate `cap`).
inline size_t order_by_signal(const wifi_qca95xx::NetworkInfo* scan, size_t n,
                              const char* active_ssid, uint8_t* out, size_t cap) {
    if (!scan || !out || cap == 0) return 0;
    size_t k = 0;
    for (size_t i = 0; i < n && i < 255u && k < cap; ++i) {
        const wifi_qca95xx::NetworkInfo& s = scan[i];
        if (!s.ssid[0] || s.connected) continue;
        if (active_ssid && active_ssid[0] && kstd::streq(s.ssid, active_ssid)) continue;
        out[k++] = static_cast<uint8_t>(i);
    }
    for (size_t a = 1; a < k; ++a) {
        const uint8_t v = out[a];
        size_t b = a;
        while (b > 0 && scan[out[b - 1]].rssi_dbm < scan[v].rssi_dbm) { out[b] = out[b - 1]; --b; }
        out[b] = v;
    }
    return k;
}

inline const char* security_label(WSec s, bool wpa_legacy) {
    switch (s) {
        case WSec::OPEN: return "Aberta · sem senha";
        case WSec::WPA3_SAE: return "WPA3 · SAE";
        case WSec::WPA2_PSK: break;
    }
    return wpa_legacy ? "Protegida · WPA (antiga)" : "Protegida · WPA2-Pessoal";
}

// Mensagem legivel para o motivo de uma falha de conexao. Texto FIXO (nunca
// inclui a senha). `driver_msg` (last_error do driver) so e usado no caso
// generico, e ele tambem nao contem senha.
inline void connect_error_text(CRes r, const char* driver_msg, char* out, size_t cap) {
    if (!out || cap == 0) return;
    const char* m = nullptr;
    switch (r) {
        case CRes::WRONG_PASSWORD:     m = "Senha incorreta. Confira e tente de novo."; break;
        case CRes::INVALID_PASSWORD:   m = "A senha precisa ter de 8 a 63 caracteres."; break;
        case CRes::WPA3_UNSUPPORTED:   m = "Não foi possível concluir a conexão WPA3 (SAE). Confira a senha e tente de novo."; break;
        case CRes::NETWORK_NOT_FOUND:  m = "Rede fora de alcance ou não encontrada. Atualize a lista."; break;
        case CRes::DHCP_TIMEOUT:       m = "O roteador aceitou, mas não entregou endereço (DHCP)."; break;
        case CRes::TIMEOUT:            m = "O roteador não respondeu a tempo. Tente de novo."; break;
        case CRes::AP_REFUSED:         m = "O roteador recusou a conexão."; break;
        case CRes::HANDSHAKE_FAILED:   m = "Falha na negociação de segurança. Tente de novo."; break;
        case CRes::RADIO_OFF:          m = "Ligue o Wi-Fi para conectar."; break;
        case CRes::AIRPLANE_MODE:      m = "Modo avião ativo. Desligue-o para usar o Wi-Fi."; break;
        case CRes::NO_TRANSPORT:       m = "Adaptador Wi-Fi sem transporte de rádio ativo."; break;
        case CRes::NO_RANDOM:          m = "Sem fonte de aleatoriedade: conexão segura indisponível."; break;
        case CRes::NOT_INITIALIZED:    m = "Adaptador Wi-Fi não inicializado."; break;
        case CRes::BUSY:               m = "Já existe uma conexão em andamento."; break;
        case CRes::WPS_FAILED:         m = "O WPS não foi concluído. Confira o PIN ou aperte o botão WPS do roteador e tente de novo."; break;
        case CRes::WPS_UNSUPPORTED_KEY: m = "O roteador enviou uma chave WPS que este sistema não suporta."; break;
        default: break;
    }
    if (m) { kstd::strcpy_safe(out, m, cap); return; }
    if (driver_msg && driver_msg[0]) { kstd::strcpy_safe(out, driver_msg, cap); return; }
    kstd::strcpy_safe(out, "Não foi possível conectar.", cap);
}

// ---- Bluetooth: tipo e conexao real (puro sobre a pilha) -----------------
inline const char* bt_type_label(bt_stack::DeviceClass c) {
    switch (c) {
        case bt_stack::DeviceClass::PHONE:    return "Celular";
        case bt_stack::DeviceClass::AUDIO:    return "Áudio";
        case bt_stack::DeviceClass::GAMEPAD:  return "Controle";
        case bt_stack::DeviceClass::KEYBOARD: return "Teclado";
        case bt_stack::DeviceClass::OTHER:    break;
    }
    return "Dispositivo";
}

// Conexao viva com `a`. A pilha marca `connected` ao concluir o SSP e NAO o
// limpa ao desconectar; por isso "conectado" exige tambem uma sessao SSP ativa
// para ESTE endereco (com peer e fora de IDLE/FAILED).
inline bool bt_link_up(const bt_stack::Ar3012BluetoothStack& bt, const uint8_t a[6]) {
    if (!a || !bt.powered() || !bt.is_connected(a)) return false;
    const btprof::SspManager& s = bt.ssp();
    if (!s.has_peer()) return false;
    const uint8_t* p = s.peer_addr();
    for (int k = 0; k < 6; ++k) if (p[k] != a[k]) return false;
    return s.state() != btprof::SspState::IDLE && s.state() != btprof::SspState::FAILED;
}

// Desconecta o enlace e MANTEM o pareamento (a chave continua salva). Se o
// controlador nao aceitar o comando (sem transporte HCI), nada muda e a
// mensagem diz por que.
inline bool bt_disconnect(bt_stack::Ar3012BluetoothStack& bt, const uint8_t a[6], char* msg, size_t cap) {
    if (!bt_link_up(bt, a)) {
        kstd::strcpy_safe(msg, "Este dispositivo não está conectado.", cap);
        return false;
    }
    if (!bt.ssp().disconnect()) {
        kstd::strcpy_safe(msg, "Não foi possível desconectar: controlador Bluetooth indisponível.", cap);
        return false;
    }
    bt.ssp().reset();   // a sessao acabou; o pareamento (chave) segue salvo
    kstd::strcpy_safe(msg, "Desconectado. O pareamento foi mantido.", cap);
    return true;
}

// ============================================================ vistas
// Item de foco da pagina, em ordem de desenho. `full` e o retangulo sem o
// recorte da area rolavel (pode estar fora da tela).
// `fixed`: cabecalho e dialogos (nao rolam); os demais itens sao da area rolavel.
struct FocusItem { Hit kind = Hit::NONE; int32_t arg = 0; Rect full{0, 0, 0, 0}; bool fixed = false; };

struct PageLayout {
    static constexpr size_t MAX_FOCUS = 96u;
    Rect      body{0, 0, 0, 0};    // area rolavel (abaixo do cabecalho)
    int32_t   content_h = 0;       // altura do conteudo rolavel (sem o cabecalho)
    FocusItem focus[MAX_FOCUS]{};
    uint8_t   n_focus = 0;
};

struct NetRowView {
    char     ssid[33]{};
    int8_t   rssi = -90;
    WSec     security = WSec::WPA2_PSK;
    bool     wpa_legacy = false;
    bool     saved = false;
    int32_t  arg = 0;               // indice em scan_list() (Hit::WIFI_NET_CLICK)
};

struct SavedRowView {
    char     ssid[33]{};
    bool     auto_on = false;
    bool     connected = false;
    int32_t  arg = 0;               // indice em saved_list() (Hit::WIFI_SAVED_*)
};

struct WifiPageView {
    bool     hw_ready = false;      // driver inicializado
    bool     radio_on = false;
    bool     scanning = false;
    bool     connecting = false;    // conexao em andamento (nao conectada ainda)
    bool     connected = false;
    char     conn_ssid[33]{};
    char     conn_state[72]{};      // "Conectado" / "Conectando… (handshake WPA2)"
    int8_t   conn_rssi = -60;
    WSec     conn_sec = WSec::WPA2_PSK;
    bool     conn_wpa_legacy = false;
    uint32_t conn_ip = 0;
    bool     conn_saved = false;
    int32_t  conn_saved_arg = -1;   // indice em saved_list() para "Esquecer"
    const NetRowView*   rows = nullptr;   size_t n_rows = 0;
    const SavedRowView* saved = nullptr;  size_t n_saved = 0;
    const char* empty_msg = nullptr;      // nulo = ha redes para listar
    bool     dlg_open = false;
    char     dlg_ssid[33]{};
    const char* dlg_text = "";     // senha digitada (so desenhada se dlg_show)
    size_t   dlg_len = 0;
    bool     dlg_show = false;
    bool     dlg_auto = true;
    bool     dlg_pin_ok = false;    // o campo tem um PIN WPS valido (8 digitos com digito verificador)
    bool     dlg_hidden = false;    // "Outra rede (oculta)": o dialogo tem um campo extra com o nome da rede
    bool     dlg_pass_focus = true; // no modo oculto, qual campo recebe o texto (false = nome da rede)
    char     message[160]{};
    uint8_t  message_tone = TONE_INFO;
};

struct BtRowView {
    char     name[40]{};
    char     addr[18]{};
    const char* type = "Dispositivo";
    int8_t   rssi = -90;
    bool     has_rssi = false;
    bool     paired = false;
    bool     link_up = false;
    int32_t  arg = 0;               // indice em devices() (Hit::BT_*)
};

struct BtPageView {
    bool     powered = false;
    bool     fw_ok = false;
    bool     has_stack = true;
    bool     busy = false;          // pareamento em andamento
    char     status[120]{};         // linha de estado do controlador
    const BtRowView* rows = nullptr;  size_t n_rows = 0;
    bool     ssp_confirm = false;   // dialogo de confirmacao numerica aberto
    uint32_t ssp_code = 0;
    char     ssp_peer[18]{};
    char     ssp_peer_name[40]{};
    char     message[160]{};
    uint8_t  message_tone = TONE_INFO;
};

// ============================================================ desenho
namespace detail {

// Acumulador de layout: registra alvos de foco e mede o conteudo.
class Pen {
public:
    Pen(PageLayout& L, bool push) : L_(L), push_(push) {}
    void focus(Hit k, int32_t arg, Rect full) {
        if (push_ && L_.n_focus < PageLayout::MAX_FOCUS) {
            FocusItem& f = L_.focus[L_.n_focus];
            f.kind = k;
            f.arg = arg;
            f.full = full;
            f.fixed = fixed_;
            ++L_.n_focus;
        }
    }
    void set_push(bool on) { push_ = on; }
    void set_fixed(bool on) { fixed_ = on; }
private:
    PageLayout& L_;
    bool push_;
    bool fixed_ = false;
};

// Barras de sinal 0..4 (mesmos limiares do flyout: appwifi::signal_bars).
inline void bars_at(Compositor& g, const Theme& t, int32_t x, int32_t yb, int32_t unit, int8_t rssi, bool on) {
    const uint8_t n = appwifi::signal_bars(rssi);
    for (uint8_t k = 0; k < 4; ++k) {
        const int32_t bh = unit * static_cast<int32_t>(k + 2);
        g.fill_rect(x + static_cast<int32_t>(k) * (unit + 1), yb - bh, unit, bh, (on && k < n) ? t.accent : t.divider);
    }
}

// Cabecalho comum: Voltar (foco) e titulo. Devolve o retangulo do cabecalho.
inline Rect draw_header(Ui& ui, Rect screen, const char* title, Pen& pen) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    Rect hdr = {screen.x, screen.y, screen.w, ui.px(56)};
    g.fill_rect(hdr, t.window_alt);
    g.hline(hdr.x, hdr.right(), hdr.bottom() - 1, t.divider);
    Rect back = {hdr.x + ui.px(10), hdr.y + ui.px(10), ui.px(36), ui.px(36)};
    pen.focus(Hit::PAGE_BACK, 0, back);
    ui.next_label = "Voltar"; ui.next_role = ROLE_BUTTON;
    ui.icon_button(back, gfont::ICON_CHEV_LEFT, Hit::PAGE_BACK);
    g.text(back.right() + ui.px(10), hdr.y + ui.px(16), title, t.text, ui.font(Type::subtitle), hdr.w / 2);
    return hdr;
}

inline void draw_tone_text(Ui& ui, Rect r, const char* s, uint8_t tone) {
    const Theme& t = *ui.t;
    Color c = t.text2;
    if (tone == TONE_OK) c = t.green;
    else if (tone == TONE_WARN) c = t.orange;
    else if (tone == TONE_ERR) c = t.red;
    Font f = ui.font(Type::caption);
    const int32_t lh = ui.g->line_height(f);
    const int32_t lines = kstd::clamp_i32(ui.g->wrap_count(r.w, s, f), 1, 4);
    ui.g->text_wrapped({r.x, r.y, r.w, lines * lh}, s, c, f, 0, lh);
}

inline void draw_section_title(Ui& ui, int32_t x, int32_t y, int32_t w, const char* s) {
    ui.g->text(x, y, s, ui.t->text2, ui.font(Type::caption_med), w);
}

// Botao de acao. So vira alvo de foco e de clique quando habilitado: um
// controle desabilitado nao pode receber Tab nem clique.
inline void row_button(Ui& ui, Pen& pen, Rect r, const char* label, Hit k, int32_t arg,
                       Ui::Btn style, uint16_t icon, bool enabled) {
    if (enabled) {
        pen.focus(k, arg, r);
        ui.next_label = label;
    }
    ui.button(r, label, k, arg, style, icon, enabled);
}

} // namespace detail

// Pagina de Wi-Fi em tela cheia. `scroll` e o deslocamento da area rolavel;
// `L` recebe a area rolavel, a altura do conteudo e os alvos de foco.
inline void draw_wifi_page(Ui& ui, Rect screen, const WifiPageView& v, int32_t scroll, PageLayout& L) {
    using namespace detail;
    L.n_focus = 0;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.set_clip(screen);
    g.fill_rect(screen, t.window);
    Pen pen(L, !v.dlg_open);
    // Modal aberto: o fundo nao registra controles (nao recebe foco nem clique).
    HotRect* saved_hot = ui.hot_list;
    if (v.dlg_open) ui.hot_list = nullptr;
    const Font fb = ui.font(Type::body_med), fc = ui.font(Type::caption);
    const int32_t pad = ui.px(16);
    pen.set_fixed(true);
    Rect hdr = draw_header(ui, screen, "Wi-Fi", pen);
    // Interruptor e "Atualizar" no cabecalho (desabilitados sem adaptador/radio).
    Rect tog = {hdr.right() - pad - ui.px(52), hdr.y + ui.px(14), ui.px(52), ui.px(28)};
    if (v.hw_ready) {
        const char* lab = v.radio_on ? "Ligado" : "Desligado";
        g.text_right(tog.x - ui.px(10), hdr.y + ui.px(20), lab, t.text2, fc);
        pen.focus(Hit::WIFI_TOGGLE, 0, tog);
        ui.toggle(tog, v.radio_on, Hit::WIFI_TOGGLE, 0, "Wi-Fi");
        Rect ref = {tog.x - ui.px(150), hdr.y + ui.px(13), ui.px(128), ui.px(30)};
        row_button(ui, pen, ref, "Atualizar", Hit::WIFI_REFRESH, 0, Ui::Btn::SECONDARY, gfont::ICON_REFRESH,
                   v.radio_on);
    } else {
        g.text_right(hdr.right() - pad, hdr.y + ui.px(20), "Indisponível", t.text3, fc);
    }

    // Area rolavel abaixo do cabecalho.
    Rect body = {screen.x, hdr.bottom(), screen.w, screen.bottom() - hdr.bottom()};
    L.body = body;
    pen.set_fixed(false);
    g.set_clip(body);
    int32_t cy = body.y + ui.px(12) - scroll;
    const int32_t x0 = body.x + pad, w = body.w - 2 * pad;

    if (v.message[0]) {
        const int32_t mh = ui.px(40);
        draw_tone_text(ui, {x0, cy, w, mh}, v.message, v.message_tone);
        cy += mh + ui.px(6);
    }

    // ---- Conectado ------------------------------------------------------
    draw_section_title(ui, x0, cy, w, "CONECTADO");
    cy += ui.px(20);
    if (v.connected || v.connecting) {
        const int32_t ch = ui.px(96);
        Rect card = {x0, cy, w, ch};
        g.fill_round(card, ui.px(10), with_alpha(t.accent, 30));
        g.stroke_round(card, ui.px(10), t.accent);
        const char* ssid = v.connected || v.conn_ssid[0] ? v.conn_ssid : "";
        bars_at(g, t, card.x + ui.px(12), card.y + ui.px(30), ui.px(3), v.conn_rssi, true);
        g.text(card.x + ui.px(40), card.y + ui.px(10), ssid, t.text, fb, card.w - ui.px(56));
        char sub[120] = "";
        if (v.connected) {
            kstd::strcpy_safe(sub, security_label(v.conn_sec, v.conn_wpa_legacy), sizeof(sub));
        } else {
            kstd::strcpy_safe(sub, v.conn_state, sizeof(sub));
        }
        g.text(card.x + ui.px(40), card.y + ui.px(30), sub, v.connected ? t.green : t.text2, fc, card.w - ui.px(56));
        if (v.connected && v.conn_ip) {
            char ipl[48] = "";
            char ipb[24] = "";
            net::format_ip(v.conn_ip, ipb, sizeof(ipb));
            kstd::strcpy_safe(ipl, "Endereço IP ", sizeof(ipl));
            kstd::strcat_safe(ipl, ipb, sizeof(ipl));
            g.text(card.x + ui.px(40), card.y + ui.px(48), ipl, t.text2, fc, card.w - ui.px(56));
        }
        // Acoes do cartao: Desconectar/Cancelar e (se salva) Esquecer.
        const int32_t bw = ui.px(124), bh = ui.px(30), by = card.bottom() - bh - ui.px(10);
        Rect bd = {card.x + ui.px(12), by, bw, bh};
        row_button(ui, pen, bd, v.connected ? "Desconectar" : "Cancelar conexão", Hit::WIFI_DISCONNECT, 0,
                   Ui::Btn::SECONDARY, 0xFFFF, true);
        if (v.conn_saved && v.conn_saved_arg >= 0) {
            Rect bf = {bd.right() + ui.px(8), by, ui.px(104), bh};
            row_button(ui, pen, bf, "Esquecer", Hit::WIFI_SAVED_FORGET, v.conn_saved_arg,
                       Ui::Btn::SECONDARY, gfont::ICON_TRASH, true);
        }
        cy = card.bottom() + ui.px(14);
    } else {
        g.text(x0, cy + ui.px(4), v.hw_ready ? "Você não está conectado a nenhuma rede." : "Sem adaptador Wi-Fi.",
               t.text3, fb, w);
        cy += ui.px(30);
    }

    // ---- Redes disponiveis (por sinal, mais forte primeiro) ---------------
    cy += ui.px(6);
    draw_section_title(ui, x0, cy, w, v.scanning ? "REDES DISPONÍVEIS · procurando…" : "REDES DISPONÍVEIS");
    cy += ui.px(20);
    if (v.empty_msg) {
        g.text(x0 + ui.px(4), cy + ui.px(6), v.empty_msg, t.text3, fb, w - ui.px(8));
        cy += ui.px(36);
    } else {
        for (size_t i = 0; i < v.n_rows; ++i) {
            const NetRowView& n = v.rows[i];
            Rect row = {x0, cy, w, ui.px(52)};
            char lab[128] = "";
            kstd::strcpy_safe(lab, "Rede ", sizeof(lab));
            kstd::strcat_safe(lab, n.ssid, sizeof(lab));
            kstd::strcat_safe(lab, ", ", sizeof(lab));
            kstd::strcat_safe(lab, security_label(n.security, n.wpa_legacy), sizeof(lab));
            if (n.saved) kstd::strcat_safe(lab, ", salva", sizeof(lab));
            pen.focus(Hit::WIFI_NET_CLICK, n.arg, row);
            ui.next_label = lab;
            const bool hv = ui.hot(row, Hit::WIFI_NET_CLICK, n.arg);
            g.fill_round(row, ui.px(8), hv ? t.hover : t.window_alt);
            bars_at(g, t, row.x + ui.px(10), row.y + ui.px(32), ui.px(3), n.rssi, true);
            g.text(row.x + ui.px(40), row.y + ui.px(8), n.ssid, t.text, fb, row.w - ui.px(100));
            g.text(row.x + ui.px(40), row.y + ui.px(28), security_label(n.security, n.wpa_legacy),
                   t.text3, fc, row.w - ui.px(100));
            if (n.saved) g.text_right(row.right() - ui.px(34), row.y + ui.px(16), "Salva", t.accent, fc);
            if (n.security != WSec::OPEN) g.icon(row.right() - ui.px(22), row.y + ui.px(15), ui.px(14), gfont::ICON_LOCK, t.text2);
            cy += ui.px(58);
        }
    }

    // ---- Redes salvas -----------------------------------------------------
    cy += ui.px(6);
    draw_section_title(ui, x0, cy, w, "REDES SALVAS");
    cy += ui.px(20);
    if (v.n_saved == 0) {
        g.text(x0 + ui.px(4), cy + ui.px(4), "Nenhuma rede salva.", t.text3, fc, w - ui.px(8));
        cy += ui.px(28);
    }
    for (size_t i = 0; i < v.n_saved; ++i) {
        const SavedRowView& s = v.saved[i];
        Rect row = {x0, cy, w, ui.px(44)};
        g.fill_round(row, ui.px(8), t.window_alt);
        char lab[96] = "Conectar a ";
        kstd::strcat_safe(lab, s.ssid, sizeof(lab));
        Rect name = {row.x, row.y, row.w - ui.px(250), row.h};
        pen.focus(Hit::WIFI_SAVED_CONNECT, s.arg, name);
        ui.next_label = lab;
        if (ui.hot(name, Hit::WIFI_SAVED_CONNECT, s.arg)) g.fill_round(name, ui.px(8), t.hover);
        g.text(row.x + ui.px(12), g.vcenter(row, fb), s.ssid, s.connected ? t.green : t.text, fb, name.w - ui.px(20));
        // Interruptor "conectar automaticamente" com rotulo proprio.
        char alab[96] = "Conectar automaticamente a ";
        kstd::strcat_safe(alab, s.ssid, sizeof(alab));
        Rect au = {row.right() - ui.px(236), row.y + ui.px(12), ui.px(48), ui.px(22)};
        g.text_right(au.x - ui.px(6), row.y + ui.px(13), "Automático", t.text2, fc);
        pen.focus(Hit::WIFI_SAVED_AUTO, s.arg, au);
        ui.next_label = alab;
        ui.toggle({au.x, au.y - ui.px(3), au.w, au.h + ui.px(6)}, s.auto_on, Hit::WIFI_SAVED_AUTO, s.arg, alab);
        Rect del = {row.right() - ui.px(78), row.y + ui.px(6), ui.px(32), ui.px(32)};
        char dl[96] = "Esquecer ";
        kstd::strcat_safe(dl, s.ssid, sizeof(dl));
        pen.focus(Hit::WIFI_SAVED_FORGET, s.arg, del);
        ui.next_label = dl; ui.next_role = ROLE_BUTTON;
        ui.icon_button(del, gfont::ICON_TRASH, Hit::WIFI_SAVED_FORGET, s.arg);
        cy += ui.px(50);
    }

    // ---- Outras formas: WPS (no dialogo da rede; sem botao solto, o alvo e a rede escolhida) ----
    cy += ui.px(8);
    draw_section_title(ui, x0, cy, w, "OUTRAS FORMAS");
    cy += ui.px(20);
    g.text(x0 + ui.px(4), cy + ui.px(2),
           "WPS: toque numa rede protegida e escolha “WPS · botão”, “WPS · PIN” ou “Gerar PIN” na caixa de senha.",
           t.text3, fc, w - ui.px(8));
    cy += ui.px(30);
    // Rede cujo nome nao e anunciado (Windows: "Rede oculta"; macOS: "Outra..."; Android: "Adicionar rede").
    {
        Rect hb = {x0, cy, kstd::min_i32(ui.px(260), w), ui.px(34)};
        row_button(ui, pen, hb, "Outra rede (oculta)…", Hit::PAGE_WIFI_HIDDEN, 0, Ui::Btn::SECONDARY, 0xFFFF, v.radio_on);
        cy += ui.px(46);
    }

    L.content_h = cy - (body.y - scroll) + ui.px(12);
    g.set_clip(screen);

    // ---- Dialogo de senha (modal): so ele recebe foco enquanto aberto -----
    if (v.dlg_open) {
        ui.hot_list = saved_hot;
        pen.set_push(true);
        pen.set_fixed(true);
        g.fill_rect(screen, rgba(0, 0, 0, 120));
        const int32_t dw = kstd::min_i32(ui.px(440), screen.w - ui.px(32));
        const int32_t dh = ui.px(348);
        Rect box = {screen.x + (screen.w - dw) / 2, screen.y + kstd::max_i32(ui.px(56), (screen.h - dh) / 2), dw, dh};
        g.shadow(box, ui.px(14), ui.px(30), 120, ui.px(8));
        g.fill_round(box, ui.px(14), t.card);
        g.stroke_round(box, ui.px(14), t.border_strong);
        char title[96] = "Conectar a ";
        if (v.dlg_hidden) kstd::strcpy_safe(title, "Entrar em rede oculta", sizeof(title));
        else kstd::strcat_safe(title, v.dlg_ssid, sizeof(title));
        g.text(box.x + ui.px(20), box.y + ui.px(16), title, t.text, ui.font(Type::subtitle), box.w - ui.px(40));
        const int32_t off = v.dlg_hidden ? ui.px(56) : 0;   // o modo oculto ganha o campo "Nome da rede" acima da senha
        if (v.dlg_hidden) {
            g.text(box.x + ui.px(20), box.y + ui.px(50), "Nome da rede (SSID)", t.text2, fc, box.w - ui.px(40));
            Rect sf = {box.x + ui.px(20), box.y + ui.px(70), box.w - ui.px(40), ui.px(34)};
            pen.focus(Hit::PAGE_WIFI_FIELD_SSID, 0, sf);
            ui.next_label = "Nome da rede"; ui.hot(sf, Hit::PAGE_WIFI_FIELD_SSID, 0);
            ui.text_field(sf, v.dlg_ssid, "Nome exato da rede", !v.dlg_pass_focus);
        }
        g.text(box.x + ui.px(20), box.y + ui.px(50) + off,
               v.dlg_hidden ? "Senha (vazia = rede aberta)" : "Senha da rede (ou PIN do WPS)", t.text2, fc, box.w - ui.px(40));
        // Campo mascarado (ou texto, se "mostrar senha").
        Rect inp = {box.x + ui.px(20), box.y + ui.px(70) + off, box.w - ui.px(40) - ui.px(84), ui.px(34)};
        char mask[68] = "";
        if (v.dlg_show) kstd::strcpy_safe(mask, v.dlg_text, sizeof(mask));
        else { for (size_t i = 0; i < v.dlg_len && i + 1 < sizeof(mask); ++i) mask[i] = '*'; }
        if (v.dlg_hidden) { pen.focus(Hit::PAGE_WIFI_FIELD_PASS, 0, inp); ui.next_label = "Senha"; ui.hot(inp, Hit::PAGE_WIFI_FIELD_PASS, 0); }
        ui.text_field(inp, mask, "Senha (8 a 63 caracteres)", v.dlg_pass_focus);
        Rect shw = {inp.right() + ui.px(8), inp.y, ui.px(76), inp.h};
        pen.focus(Hit::WIFI_PASS_SHOW, 0, shw);
        ui.next_label = v.dlg_show ? "Ocultar senha" : "Mostrar senha"; ui.next_role = ROLE_BUTTON;
        ui.button(shw, v.dlg_show ? "Ocultar" : "Mostrar", Hit::WIFI_PASS_SHOW, 0, Ui::Btn::SUBTLE, 0xFFFF, true);
        // Contador e regra 8..63.
        char cnt[64] = "";
        kstd::cat_u64(cnt, static_cast<uint64_t>(v.dlg_len), sizeof(cnt));
        kstd::strcat_safe(cnt, " de 63 caracteres", sizeof(cnt));
        kstd::strcat_safe(cnt, pass_len_ok(v.dlg_len) ? "" : " · mínimo 8", sizeof(cnt));
        g.text(box.x + ui.px(20), inp.bottom() + ui.px(6), cnt,
               pass_len_ok(v.dlg_len) || v.dlg_len == 0 ? t.text3 : t.orange, fc, box.w - ui.px(40));
        // Conectar automaticamente (interruptor proprio da caixa).
        Rect ar = {box.x + ui.px(20), inp.bottom() + ui.px(30), box.w - ui.px(40), ui.px(30)};
        g.text(ar.x, g.vcenter(ar, fb), "Conectar automaticamente", t.text, fb, ar.w - ui.px(60));
        Rect at = {ar.right() - ui.px(52), ar.y + ui.px(4), ui.px(52), ui.px(22)};
        pen.focus(Hit::PAGE_WIFI_DLG_AUTO, 0, at);
        ui.next_label = "Conectar automaticamente"; ui.next_role = v.dlg_auto ? ROLE_TOGGLE_ON : ROLE_TOGGLE_OFF;
        ui.toggle(at, v.dlg_auto, Hit::PAGE_WIFI_DLG_AUTO, 0, "Conectar automaticamente");
        g.text(box.x + ui.px(20), ar.bottom() + ui.px(4),
               v.dlg_auto ? "Salva cifrada no cofre da conta." : "Salva cifrada; conexão automática desligada.",
               t.text3, fc, box.w - ui.px(40));
        // WPS: "botao" (PBC, nada a digitar) e "PIN" (campo = 8 digitos validos). Chamam o driver de verdade.
        // Fica fora do modo oculto: o WPS precisa da rede na varredura.
        if (!v.dlg_hidden) {
            const int32_t hw = (box.w - ui.px(64)) / 3, hh = ui.px(30), hy = ar.bottom() + ui.px(28);
            Rect wb = {box.x + ui.px(20), hy, hw, hh};
            Rect wp = {wb.right() + ui.px(12), hy, hw, hh};
            Rect wg = {wp.right() + ui.px(12), hy, hw, hh};
            row_button(ui, pen, wb, "WPS · botão", Hit::PAGE_WIFI_WPS_PBC, 0, Ui::Btn::SECONDARY, 0xFFFF, true);
            row_button(ui, pen, wp, "WPS · PIN", Hit::PAGE_WIFI_WPS_PIN, 0, Ui::Btn::SECONDARY, 0xFFFF, v.dlg_pin_ok);
            row_button(ui, pen, wg, "Gerar PIN", Hit::PAGE_WIFI_WPS_GENPIN, 0, Ui::Btn::SECONDARY, 0xFFFF, true);
            if (!v.message[0])
                g.text(box.x + ui.px(20), wb.bottom() + ui.px(4),
                       v.dlg_pin_ok ? "PIN válido: toque em “WPS · PIN”."
                                    : "Gerar PIN: o PIN aparece aqui; digite-o no roteador.",
                       t.text3, fc, box.w - ui.px(40));
        }
        // Mensagem (erro, andamento, PIN gerado) DENTRO do dialogo: o fundo fica coberto pelo veu, como no Windows/macOS/Android.
        if (v.message[0]) {
            const int32_t my = v.dlg_hidden ? ar.bottom() + ui.px(24) : ar.bottom() + ui.px(62);
            const int32_t mlim = box.bottom() - ui.px(34) - ui.px(24);
            if (mlim > my) draw_tone_text(ui, {box.x + ui.px(20), my, box.w - ui.px(40), mlim - my}, v.message, v.message_tone);
        }
        // Botoes: Cancelar e Conectar (desabilitado abaixo de 8 caracteres).
        const int32_t bw = (box.w - ui.px(52)) / 2, bh = ui.px(34), by = box.bottom() - bh - ui.px(18);
        Rect bc = {box.x + ui.px(20), by, bw, bh};
        Rect bo = {bc.right() + ui.px(12), by, bw, bh};
        row_button(ui, pen, bc, "Cancelar", Hit::WIFI_PASS_CANCEL, 0, Ui::Btn::SECONDARY, 0xFFFF, true);
        const bool can_go = v.dlg_hidden ? (v.dlg_ssid[0] && (v.dlg_len == 0 || pass_len_ok(v.dlg_len))) : pass_len_ok(v.dlg_len);
        row_button(ui, pen, bo, "Conectar", Hit::WIFI_PASS_OK, 0, Ui::Btn::PRIMARY, 0xFFFF, can_go);
    }
    g.set_clip(screen);
    if (L.content_h < 0) L.content_h = 0;
}

// Pagina de Bluetooth em tela cheia.
inline void draw_bt_page(Ui& ui, Rect screen, const BtPageView& v, int32_t scroll, PageLayout& L) {
    using namespace detail;
    L.n_focus = 0;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.set_clip(screen);
    g.fill_rect(screen, t.window);
    Pen pen(L, !v.ssp_confirm);
    HotRect* saved_hot = ui.hot_list;
    if (v.ssp_confirm) ui.hot_list = nullptr;
    const Font fb = ui.font(Type::body_med), fc = ui.font(Type::caption);
    const int32_t pad = ui.px(16);
    pen.set_fixed(true);
    Rect hdr = draw_header(ui, screen, "Bluetooth", pen);
    Rect tog = {hdr.right() - pad - ui.px(52), hdr.y + ui.px(14), ui.px(52), ui.px(28)};
    if (v.has_stack) {
        g.text_right(tog.x - ui.px(10), hdr.y + ui.px(20), v.powered ? "Ligado" : "Desligado", t.text2, fc);
        pen.focus(Hit::BT_TOGGLE, 0, tog);
        ui.toggle(tog, v.powered, Hit::BT_TOGGLE, 0, "Bluetooth");
        Rect ref = {tog.x - ui.px(150), hdr.y + ui.px(13), ui.px(128), ui.px(30)};
        row_button(ui, pen, ref, "Procurar", Hit::BT_REFRESH, 0, Ui::Btn::SECONDARY, gfont::ICON_REFRESH, v.powered);
    }
    Rect body = {screen.x, hdr.bottom(), screen.w, screen.bottom() - hdr.bottom()};
    L.body = body;
    pen.set_fixed(false);
    g.set_clip(body);
    int32_t cy = body.y + ui.px(12) - scroll;
    const int32_t x0 = body.x + pad, w = body.w - 2 * pad;

    draw_tone_text(ui, {x0, cy, w, ui.px(20)}, v.status, TONE_INFO);
    cy += ui.px(26);
    if (v.message[0]) {
        draw_tone_text(ui, {x0, cy, w, ui.px(40)}, v.message, v.message_tone);
        cy += ui.px(46);
    }

    // ---- Meus dispositivos (pareados / conectados) ------------------------
    draw_section_title(ui, x0, cy, w, "MEUS DISPOSITIVOS");
    cy += ui.px(20);
    size_t shown_paired = 0;
    for (size_t i = 0; i < v.n_rows; ++i) {
        const BtRowView& d = v.rows[i];
        if (!d.paired) continue;
        ++shown_paired;
        Rect row = {x0, cy, w, ui.px(60)};
        g.fill_round(row, ui.px(8), t.window_alt);
        g.text(row.x + ui.px(12), row.y + ui.px(8), d.name[0] ? d.name : "Sem nome", t.text, fb, row.w - ui.px(300));
        char sub[96] = "";
        kstd::strcpy_safe(sub, d.type, sizeof(sub));
        kstd::strcat_safe(sub, d.link_up ? " · conectado" : " · pareado, desconectado", sizeof(sub));
        g.text(row.x + ui.px(12), row.y + ui.px(30), sub, d.link_up ? t.green : t.text3, fc, row.w - ui.px(300));
        const int32_t bh = ui.px(28), by = row.y + ui.px(16);
        Rect fg = {row.right() - ui.px(96), by, ui.px(84), bh};
        row_button(ui, pen, fg, "Esquecer", Hit::BT_REMOVE, d.arg, Ui::Btn::SECONDARY, 0xFFFF, true);
        if (d.link_up) {
            Rect dc = {fg.x - ui.px(122), by, ui.px(114), bh};
            row_button(ui, pen, dc, "Desconectar", Hit::PAGE_BT_DISCONNECT, d.arg, Ui::Btn::SECONDARY, 0xFFFF, true);
        }
        cy += ui.px(66);
    }
    if (shown_paired == 0) {
        g.text(x0 + ui.px(4), cy + ui.px(4), "Nenhum dispositivo pareado.", t.text3, fc, w - ui.px(8));
        cy += ui.px(28);
    }

    // ---- Dispositivos proximos (visiveis, sem pareamento) -----------------
    cy += ui.px(10);
    draw_section_title(ui, x0, cy, w, "DISPOSITIVOS PRÓXIMOS");
    cy += ui.px(20);
    size_t shown_near = 0;
    for (size_t i = 0; i < v.n_rows; ++i) {
        const BtRowView& d = v.rows[i];
        if (d.paired) continue;
        ++shown_near;
        Rect row = {x0, cy, w, ui.px(56)};
        g.fill_round(row, ui.px(8), t.window_alt);
        g.text(row.x + ui.px(12), row.y + ui.px(8), d.name[0] ? d.name : "Sem nome", t.text, fb, row.w - ui.px(260));
        char sub[96] = "";
        kstd::strcpy_safe(sub, d.type, sizeof(sub));
        if (d.has_rssi) {
            char r[24] = "";
            kstd::strcat_safe(sub, " · ", sizeof(sub));
            kstd::cat_i64(r, d.rssi, sizeof(r));
            kstd::strcat_safe(r, " dBm", sizeof(r));
            kstd::strcat_safe(sub, r, sizeof(sub));
        }
        g.text(row.x + ui.px(12), row.y + ui.px(30), sub, t.text3, fc, row.w - ui.px(260));
        Rect pr = {row.right() - ui.px(110), row.y + ui.px(14), ui.px(98), ui.px(28)};
        row_button(ui, pen, pr, "Parear", Hit::BT_PAIR_CLICK, d.arg, Ui::Btn::PRIMARY, 0xFFFF, v.powered && !v.busy);
        cy += ui.px(62);
    }
    if (shown_near == 0) {
        const char* m = !v.has_stack ? "Pilha Bluetooth não ligada."
                      : (!v.powered ? "Ligue o Bluetooth para procurar dispositivos."
                                    : "Nenhum dispositivo próximo");
        g.text(x0 + ui.px(4), cy + ui.px(4), m, t.text3, fb, w - ui.px(8));
        cy += ui.px(28);
    }
    L.content_h = cy - (body.y - scroll) + ui.px(12);
    g.set_clip(screen);

    // ---- Dialogo de confirmacao SSP (modal) --------------------------------
    if (v.ssp_confirm) {
        ui.hot_list = saved_hot;
        pen.set_push(true);
        pen.set_fixed(true);
        g.fill_rect(screen, rgba(0, 0, 0, 120));
        const int32_t dw = kstd::min_i32(ui.px(420), screen.w - ui.px(32));
        const int32_t dh = ui.px(280);
        Rect box = {screen.x + (screen.w - dw) / 2, screen.y + (screen.h - dh) / 2, dw, dh};
        g.shadow(box, ui.px(14), ui.px(30), 120, ui.px(8));
        g.fill_round(box, ui.px(14), t.card);
        g.stroke_round(box, ui.px(14), t.border_strong);
        g.text(box.x + ui.px(20), box.y + ui.px(16), "Confirmar pareamento", t.text, ui.font(Type::subtitle), box.w - ui.px(40));
        g.text(box.x + ui.px(20), box.y + ui.px(46), v.ssp_peer_name[0] ? v.ssp_peer_name : "Dispositivo", t.text2, fb, box.w - ui.px(40));
        char code[16] = "";
        kstd::cat_u64_pad(code, v.ssp_code, 6, sizeof(code));
        char shown[16] = "";
        kstd::strcpy_safe(shown, code, sizeof(shown));
        // Agrupa "123 456" para leitura.
        for (int k = 6; k > 3; --k) shown[k] = shown[k - 1];
        shown[3] = ' ';
        shown[7] = 0;
        g.text_center({box.x, box.y + ui.px(78), box.w, ui.px(44)}, shown, t.text, ui.font(Type::title_lg));
        g.text(box.x + ui.px(20), box.y + ui.px(128), "Confira se o mesmo código aparece no outro aparelho.",
               t.text3, fc, box.w - ui.px(40));
        char peer[48] = "Endereço ";
        kstd::strcat_safe(peer, v.ssp_peer, sizeof(peer));
        g.text(box.x + ui.px(20), box.y + ui.px(150), peer, t.text3, fc, box.w - ui.px(40));
        const int32_t bw = (box.w - ui.px(52)) / 2, bh = ui.px(34), by = box.bottom() - bh - ui.px(18);
        Rect br = {box.x + ui.px(20), by, bw, bh};
        Rect bk = {br.right() + ui.px(12), by, bw, bh};
        row_button(ui, pen, br, "Recusar", Hit::BT_SSP_REJECT, 0, Ui::Btn::SECONDARY, 0xFFFF, true);
        row_button(ui, pen, bk, "Confirmar", Hit::BT_SSP_ACCEPT, 0, Ui::Btn::PRIMARY, 0xFFFF, true);
    }
    g.set_clip(screen);
}

} // namespace netpg
