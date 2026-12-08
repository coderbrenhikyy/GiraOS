#pragma once
// GiraOS Elite v4.4 — Central de Conectividade: modelo da aba Wi-Fi
// (frente Wi-Fi/Bluetooth, 2026-12-08).
//
// Este arquivo NAO desenha nada: e o MODELO testavel no host (mesmo
// padrao de ui/app_connect_drivers.hpp). Quem desenha e o flyout do
// Desktop / a Central; aqui fica "o que mostrar e em que ordem" e a
// maquina de estados do pedido de senha.
//
// FONTES DE VERDADE (nunca inventadas):
//   - Redes disponiveis: wifi_qca95xx::Qca95xxPcieDriver::scan_list()
//     (o radio entrega os beacons ouvidos via on_rx_frame; sem radio
//     ou sem beacons, a lista e vazia de verdade — ver empty_state()).
//   - Redes salvas: wifi_saved::WifiSavedStore (senha cifrada em repouso).
//   - Conexao atual: driver.connected() / active_ssid().
// Regra de honestidade: sem radio, sem lista; sem conexao, sem
// "Conectada". O estado vazio diz o motivo exato.
//
// PEDIDO DE SENHA
//   - Rede protegida: abre o prompt com campo LineEdit<65>, mostrar /
//     ocultar senha e teclado virtual (vkeyboard::should_show — so
//     aparece se houve toque, como no resto do sistema).
//   - Rede aberta: NAO conecta direto; exige confirmacao explicita com
//     o aviso de rede sem criptografia.
//   - A senha sai daqui em `out` de submit_password() para o chamador
//     (driver.connect() + store.save()); o chamador DEVE zera-la com
//     secure_zero apos o uso. Nenhum log e emitido com a senha.
//   - Rede oculta: SSID digitado + senha (save_hidden no cofre).
//
// Freestanding: "../include/types.hpp", net/wifi_qca95xx_pcie.hpp,
// net/wifi_saved.hpp, ui/line_edit.hpp, ui/vkeyboard.hpp.

#include "../include/types.hpp"
#include "../net/wifi_qca95xx_pcie.hpp"
#include "../net/wifi_saved.hpp"
#include "line_edit.hpp"
#include "vkeyboard.hpp"

namespace appwifi {

using Security = wifi_qca95xx::Security;

// Barras de sinal 0..4 — mesmos limiares de ui_v4::WifiFlyout::
// signal_bars (ui/flyouts_v4.hpp), para o icone e a lista concordarem.
inline uint8_t signal_bars(int8_t rssi_dbm) {
    if (rssi_dbm >= -55) return 4u;
    if (rssi_dbm >= -67) return 3u;
    if (rssi_dbm >= -78) return 2u;
    if (rssi_dbm >= -88) return 1u;
    return 0u;
}

inline const char* security_name(Security s) {
    switch (s) {
        case Security::OPEN: return "aberta";
        case Security::WPA2_PSK: return "WPA2";
        case Security::WPA3_SAE: return "WPA3";
        default: return "?";
    }
}

enum class EmptyState : uint8_t { NO_DRIVER, RADIO_OFF, NO_NETWORKS, OK };

// Uma linha da lista de redes disponiveis.
struct NetRow {
    char     ssid[33]{};
    int8_t   rssi_dbm = -90;
    uint8_t  bars = 0;
    Security security = Security::WPA2_PSK;
    bool     connected = false;  // esta e a rede conectada agora
    bool     saved = false;      // esta no cofre de redes salvas
    bool     auto_connect = false;
};

// Constroi as linhas a partir de uma varredura bruta. Funcao livre para
// ser testada com dados de varredura explicitos (o radio entrega
// resultados reais via on_rx_frame — ver test_scan no teste de radio).
// Ordena: conectada primeiro, depois RSSI decrescente. `store` pode ser nullptr.
inline size_t build_rows(const wifi_qca95xx::NetworkInfo* scan, size_t n_scan,
                         const wifi_saved::WifiSavedStore* store,
                         const char* active_ssid,
                         NetRow* out, size_t cap) {
    if (!scan || !out || cap == 0) return 0;
    size_t n = 0;
    for (size_t i = 0; i < n_scan && n < cap; ++i) {
        const wifi_qca95xx::NetworkInfo& s = scan[i];
        if (!s.ssid[0]) continue;
        NetRow& r = out[n++];
        kstd::strcpy_safe(r.ssid, s.ssid, sizeof(r.ssid));
        r.rssi_dbm = s.rssi_dbm;
        r.bars = signal_bars(s.rssi_dbm);
        r.security = s.security;
        r.connected = s.connected ||
                      (active_ssid && active_ssid[0] && kstd::streq(s.ssid, active_ssid));
        r.saved = false;
        r.auto_connect = false;
        if (store) {
            if (const wifi_saved::SavedEntry* e = store->find(s.ssid)) {
                r.saved = true;
                r.auto_connect = e->auto_connect;
            }
        }
    }
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = i + 1; j < n; ++j) {
            const bool swap = (out[j].connected && !out[i].connected) ||
                              (out[j].connected == out[i].connected && out[j].rssi_dbm > out[i].rssi_dbm);
            if (swap) { NetRow t = out[i]; out[i] = out[j]; out[j] = t; }
        }
    }
    return n;
}

// Detalhe de uma linha para a lista ("sinal 3/4, WPA2, Conectada").
inline void row_detail(const NetRow& r, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    kstd::strcat_safe(out, "sinal ", cap);
    char b[4]{};
    b[0] = static_cast<char>('0' + r.bars);
    kstd::strcat_safe(out, b, cap);
    kstd::strcat_safe(out, "/4, ", cap);
    kstd::strcat_safe(out, security_name(r.security), cap);
    if (r.security != Security::OPEN) kstd::strcat_safe(out, " (cadeado)", cap);
    if (r.connected) kstd::strcat_safe(out, ", Conectada", cap);
    if (r.saved) kstd::strcat_safe(out, ", Salva", cap);
}

enum class SubmitResult : uint8_t { OK, NO_PROMPT, TOO_SHORT, TOO_LONG, RADIO_OFF };

class WifiApp {
public:
    static constexpr size_t MAX_ROWS = 32u;

    void bind(wifi_qca95xx::Qca95xxPcieDriver* driver, wifi_saved::WifiSavedStore* store) {
        driver_ = driver;
        store_ = store;
    }

    // Rele o estado real do driver e reconstrói as linhas.
    void refresh() {
        n_rows_ = 0;
        if (!driver_ || !driver_->initialized()) { state_ = EmptyState::NO_DRIVER; return; }
        if (!driver_->radio_enabled()) { state_ = EmptyState::RADIO_OFF; return; }
        refresh_from(driver_->scan_list(), driver_->scan_count());
    }

    // Reconstrói as linhas a partir de uma varredura ja obtida (o radio
    // ligado e pre-condicao; refresh() verifica). Testes alimentam dados
    // de varredura explicitos aqui; refresh() le a varredura real do
    // driver (on_rx_frame entrega os beacons ouvidos).
    void refresh_from(const wifi_qca95xx::NetworkInfo* scan, size_t n_scan) {
        n_rows_ = build_rows(scan, n_scan, store_,
                             driver_ ? driver_->active_ssid() : "", rows_, MAX_ROWS);
        state_ = n_rows_ ? EmptyState::OK : EmptyState::NO_NETWORKS;
    }

    EmptyState empty_state() const { return state_; }
    const char* empty_message() const {
        switch (state_) {
            case EmptyState::NO_DRIVER: return "Sem adaptador Wi-Fi";
            case EmptyState::RADIO_OFF: return "Wi-Fi desligado";
            case EmptyState::NO_NETWORKS: return "Nenhuma rede encontrada";
            case EmptyState::OK: return "";
        }
        return "";
    }

    size_t row_count() const { return n_rows_; }
    const NetRow* rows() const { return rows_; }
    const NetRow* find_row(const char* ssid) const {
        if (!ssid) return nullptr;
        for (size_t i = 0; i < n_rows_; ++i)
            if (kstd::streq(rows_[i].ssid, ssid)) return &rows_[i];
        return nullptr;
    }

    bool connected() const { return driver_ && driver_->connected(); }
    const char* connected_ssid() const {
        return driver_ ? driver_->active_ssid() : "";
    }

    // Uma linha de status honesta para a Central / menu.
    void status_line(char* out, size_t cap) const {
        if (!out || cap == 0) return;
        out[0] = 0;
        if (!driver_ || !driver_->initialized()) { kstd::strcpy_safe(out, "Sem adaptador Wi-Fi", cap); return; }
        if (!driver_->radio_enabled()) { kstd::strcpy_safe(out, "Wi-Fi desligado", cap); return; }
        if (driver_->connected() && driver_->active_ssid()[0]) {
            kstd::strcpy_safe(out, "Conectado a ", cap);
            kstd::strcat_safe(out, driver_->active_ssid(), cap);
            return;
        }
        if (n_rows_ == 0) { kstd::strcpy_safe(out, "Wi-Fi ligado — nenhuma rede encontrada", cap); return; }
        kstd::strcpy_safe(out, "Wi-Fi ligado — ", cap);
        char n[8]{};
        kstd::cat_u64(n, static_cast<uint64_t>(n_rows_), sizeof(n));
        kstd::strcat_safe(out, n, cap);
        kstd::strcat_safe(out, n_rows_ == 1 ? " rede disponível" : " redes disponíveis", cap);
    }

    // ---- Pedido de senha (rede protegida) ------------------------------
    // Abre o prompt para uma rede da lista. Rede aberta: devolve false —
    // use open_network() (aviso + confirmacao). Sem radio: false.
    bool open_password(const char* ssid) {
        close_all_prompts();
        if (!driver_ || !driver_->radio_enabled() || !ssid || !ssid[0]) return false;
        const NetRow* r = find_row(ssid);
        if (!r) return false;
        if (r->security == Security::OPEN) return false;
        kstd::strcpy_safe(prompt_ssid_, ssid, sizeof(prompt_ssid_));
        pass_field_.clear();
        pass_field_.focus = true;
        show_password_ = false;
        prompt_open_ = true;
        return true;
    }
    bool prompt_open() const { return prompt_open_; }
    const char* prompt_ssid() const { return prompt_ssid_; }
    LineEdit<65>& password_field() { return pass_field_; }
    bool show_password() const { return show_password_; }
    void toggle_show_password() { show_password_ = !show_password_; }

    // Texto a desenhar no campo: senha real se "mostrar" ligado, senao '*'.
    // Nunca vai para log; e so o conteudo do campo na tela.
    void password_display(char* out, size_t cap) const {
        if (!out || cap == 0) return;
        out[0] = 0;
        if (show_password_) { kstd::strcpy_safe(out, pass_field_.buf, cap); return; }
        const size_t n = static_cast<size_t>(pass_field_.len);
        for (size_t i = 0; i < n && i + 1 < cap; ++i) out[i] = '*';
        out[n < cap ? n : cap - 1] = 0;
    }

    // Teclado virtual: so aparece se houve toque (mesma regra do resto
    // do sistema) e o campo de senha esta com foco.
    bool vkeyboard_visible(bool touch_seen, uint8_t touch_mode) const {
        return prompt_open_ &&
               vkeyboard::should_show(touch_seen, touch_mode, pass_field_.focus);
    }

    // Roteia uma tecla ao campo de senha: 0 ignorada, 1 editou,
    // 2 ENTER (chamar submit_password), 3 ESC (cancela e zera).
    int prompt_key(const InputEvent& ev) {
        if (!prompt_open_) return 0;
        if (ev.key == Key::ESC) { cancel_password(); return 3; }
        if (ev.key == Key::ENTER) return 2;
        return pass_field_.key(ev);
    }

    // Valida e entrega a senha ao chamador (driver.connect + store.save).
    // O chamador DEVE zerar `out` com secure_zero apos o uso.
    SubmitResult submit_password(char* out, size_t cap, size_t& out_len) {
        out_len = 0;
        if (!prompt_open_) return SubmitResult::NO_PROMPT;
        if (!driver_ || !driver_->radio_enabled()) return SubmitResult::RADIO_OFF;
        const size_t n = static_cast<size_t>(pass_field_.len);
        if (n < 8) return SubmitResult::TOO_SHORT;
        if (n > wifi_saved::MAX_PASSPHRASE || n + 1 > cap) return SubmitResult::TOO_LONG;
        for (size_t i = 0; i < n; ++i) out[i] = pass_field_.buf[i];
        out[n] = 0;
        out_len = n;
        cancel_password();
        return SubmitResult::OK;
    }
    void cancel_password() {
        pass_field_.clear();  // zera o buffer da senha
        pass_field_.focus = false;
        prompt_ssid_[0] = 0;
        show_password_ = false;
        prompt_open_ = false;
    }

    // ---- Rede aberta: aviso + confirmacao explicita --------------------
    bool open_network(const char* ssid) {
        close_all_prompts();
        if (!driver_ || !driver_->radio_enabled() || !ssid || !ssid[0]) return false;
        const NetRow* r = find_row(ssid);
        if (!r || r->security != Security::OPEN) return false;
        kstd::strcpy_safe(open_ssid_, ssid, sizeof(open_ssid_));
        open_pending_ = true;
        return true;
    }
    bool open_pending() const { return open_pending_; }
    const char* open_warning_text() const {
        return "Rede aberta: sem criptografia. Qualquer pessoa proxima pode ver o que voce envia. Conectar mesmo assim?";
    }
    // Confirma: devolve o SSID para conectar sem senha.
    bool confirm_open(char* out_ssid, size_t cap) {
        if (!open_pending_) return false;
        kstd::strcpy_safe(out_ssid, open_ssid_, cap);
        open_ssid_[0] = 0;
        open_pending_ = false;
        return true;
    }
    void cancel_open() { open_ssid_[0] = 0; open_pending_ = false; }

    // ---- Rede oculta (SSID digitado) -----------------------------------
    void open_hidden_prompt() {
        close_all_prompts();
        hidden_ssid_.clear();
        hidden_pass_.clear();
        hidden_ssid_.focus = true;
        hidden_open_ = true;
    }
    bool hidden_open() const { return hidden_open_; }
    LineEdit<33>& hidden_ssid_field() { return hidden_ssid_; }
    LineEdit<65>& hidden_password_field() { return hidden_pass_; }
    // Valida SSID (1..32) e senha (8..63, ou vazia se OPEN via `security`).
    // Entrega SSID+senha ao chamador (salvar no cofre + conectar direto).
    bool submit_hidden(Security security, char* out_ssid, size_t ssid_cap,
                       char* out_pass, size_t pass_cap, size_t& out_pass_len) {
        out_pass_len = 0;
        if (!hidden_open_) return false;
        // Mesma checagem de radio dos outros submits (P2-14): sem radio
        // nao ha para onde conectar a rede oculta.
        if (!driver_ || !driver_->radio_enabled()) return false;
        const size_t slen = static_cast<size_t>(hidden_ssid_.len);
        const size_t plen = static_cast<size_t>(hidden_pass_.len);
        if (slen == 0 || slen > 32) return false;
        if (security == Security::OPEN) {
            if (plen != 0) return false;
        } else if (plen < 8 || plen > wifi_saved::MAX_PASSPHRASE) {
            return false;
        }
        if (slen + 1 > ssid_cap || plen + 1 > pass_cap) return false;
        for (size_t i = 0; i < slen; ++i) out_ssid[i] = hidden_ssid_.buf[i];
        out_ssid[slen] = 0;
        for (size_t i = 0; i < plen; ++i) out_pass[i] = hidden_pass_.buf[i];
        out_pass[plen] = 0;
        out_pass_len = plen;
        cancel_hidden();
        return true;
    }
    void cancel_hidden() {
        hidden_ssid_.clear();
        hidden_pass_.clear();  // zera a senha
        hidden_ssid_.focus = false;
        hidden_pass_.focus = false;
        hidden_open_ = false;
    }

    // ---- Redes salvas ---------------------------------------------------
    // Esquecer: apaga do cofre cifrado E do driver (mantem os dois em
    // sincronia). Devolve false se a rede nao estava salva.
    bool forget(const char* ssid, uint32_t now_ms) {
        bool ok = false;
        if (store_) ok = store_->forget(ssid, now_ms);
        if (driver_) driver_->forget_network(ssid, now_ms, nullptr);
        refresh();
        return ok;
    }
    bool toggle_auto_connect(const char* ssid, uint32_t now_ms) {
        if (!store_) return false;
        const wifi_saved::SavedEntry* e = store_->find(ssid);
        if (!e) return false;
        return store_->set_auto_connect(ssid, !e->auto_connect, now_ms);
    }

    // Melhor candidata de auto-reconnect entre as redes visiveis agora.
    const wifi_saved::SavedEntry* auto_connect_candidate() const {
        if (!store_ || state_ == EmptyState::NO_DRIVER || state_ == EmptyState::RADIO_OFF) return nullptr;
        const char* visible[MAX_ROWS]{};
        for (size_t i = 0; i < n_rows_; ++i) visible[i] = rows_[i].ssid;
        return store_->pick_visible(visible, n_rows_);
    }
    // Ordem de preferencia do boot (inclui ocultas, para tentativa direta).
    size_t boot_candidates(char (*out)[33], size_t cap) const {
        if (!store_) return 0;
        return store_->auto_connect_order(out, cap);
    }

private:
    void close_all_prompts() {
        cancel_password();
        cancel_open();
        cancel_hidden();
    }

    wifi_qca95xx::Qca95xxPcieDriver* driver_ = nullptr;
    wifi_saved::WifiSavedStore* store_ = nullptr;
    NetRow rows_[MAX_ROWS]{};
    size_t n_rows_ = 0;
    EmptyState state_ = EmptyState::NO_DRIVER;

    bool prompt_open_ = false;
    char prompt_ssid_[33]{};
    LineEdit<65> pass_field_{};
    bool show_password_ = false;

    bool open_pending_ = false;
    char open_ssid_[33]{};

    bool hidden_open_ = false;
    LineEdit<33> hidden_ssid_{};
    LineEdit<65> hidden_pass_{};
};

} // namespace appwifi
