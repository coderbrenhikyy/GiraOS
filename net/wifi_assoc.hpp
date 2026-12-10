#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Associacao Wi-Fi: varredura + WPA2-PSK.
//
// Este arquivo LIGA a deteccao (wifi_detect.hpp) ao handshake WPA2 da
// v2.0 (net/wpa2.hpp, FourWayHandshake) atraves de um backend de radio
// abstrato (RadioBackend). O backend REAL 802.11 nao existe — a interface
// e a fronteira exata onde ele entra: scan() devolve redes, send_eapol()
// transmite quadros EAPOL-Key e recv_eapol() os recebe. Nos testes, o
// FakeRadio responde com uma rede e um handshake sintetico valido, o que
// prova a maquina de estados ponta a ponta sem hardware.
//
// O que NAO esta aqui (e nao deve ser afirmado): transmissao/recepcao
// 802.11 real, scan por hardware, roam, 802.11r/k/v. Ver INTEGRACAO.md §6.
//
// Freestanding: "../include/types.hpp", "wifi_detect.hpp" e
// "../net/wpa2.hpp" (symlink de harness; na v2.1, o arquivo real).

#include "../include/types.hpp"
#include "wifi_detect.hpp"
#include "../net/wpa2.hpp"

namespace wifiassoc {

// Uma rede vista na varredura. SSID com ate 32 bytes (802.11), sem NUL
// obrigatorio no ar: aqui sempre NUL-terminado para o Shell/Central.
struct Network {
    char ssid[33] = "";
    uint8_t bssid[6] = {};
    uint8_t channel = 0;      // 1..14 (2,4 GHz), 36..165 (5 GHz), 1..233 (6 GHz)
    int8_t rssi_dbm = -100;   // negativo; maior (menos negativo) = mais forte
    bool rsn = false;         // WPA2 (RSN)
    bool wpa = false;         // WPA (legado)
    bool open = false;
    uint8_t band = 0;         // 2 = 2,4 GHz, 5 = 5 GHz, 6 = 6 GHz
};

inline const char* security_name(const Network& n) {
    if (n.rsn) return "WPA2";
    if (n.wpa) return "WPA";
    if (n.open) return "aberta";
    return "desconhecida";
}

// Backend de radio 802.11 (fronteira com o hardware). O driver real
// implementa estas 4 operacoes; o FakeRadio dos testes tambem.
struct RadioBackend {
    void* ctx = nullptr;
    // Varredura: preenche `out` (capacidade `cap`) e devolve a quantidade.
    // Deve devolver 0 quando nao ha radio (nunca inventar redes).
    int (*scan)(void* ctx, Network* out, int cap) = nullptr;
    // Envia um quadro EAPOL-Key (Msg 2 / Msg 4 do handshake).
    bool (*send_eapol)(void* ctx, const uint8_t* frame, size_t len) = nullptr;
    // Recebe um quadro EAPOL-Key pendente (Msg 1 / Msg 3). False = nenhum.
    bool (*recv_eapol)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
    // Associa (open system) ao BSSID e devolve true se o AP aceitou.
    bool (*associate)(void* ctx, const uint8_t bssid[6], uint8_t channel) = nullptr;
};

enum class AssocState : uint8_t {
    IDLE = 0,
    SCANNING,
    SELECTED,
    ASSOCIATING,
    HANDSHAKE, // 4-Way em andamento (wpa2::FourWayHandshake)
    CONNECTED,
    FAILED,
};

inline const char* assoc_state_name(AssocState s) {
    switch (s) {
        case AssocState::IDLE: return "ocioso";
        case AssocState::SCANNING: return "varrendo";
        case AssocState::SELECTED: return "rede selecionada";
        case AssocState::ASSOCIATING: return "associando";
        case AssocState::HANDSHAKE: return "handshake WPA2";
        case AssocState::CONNECTED: return "conectado";
        case AssocState::FAILED: return "falhou";
        default: return "?";
    }
};

// Gerente de associacao. Um unico dono por dispositivo Wi-Fi. A PMK e
// derivada com wpa2::derive_pmk (PBKDF2-HMAC-SHA1, 4096 iteracoes) e a
// PTK com o handshake da v2.0; a senha em texto claro nunca e guardada
// depois da derivacao (o buffer e zerado em disconnect()).
class Associator {
public:
    static constexpr int MAX_NETWORKS = 32;

    void bind(wifidet::Device* dev, RadioBackend* backend) {
        dev_ = dev;
        backend_ = backend;
        reset();
    }

    // Identidade do radio para o handshake (obrigatoria antes de
    // connect() em rede WPA2): MAC da estacao e SNonce de 32 bytes.
    // Em producao o SNonce vem do gerador do firmware (EFI RNG); aqui ele
    // e injetado para que o teste seja deterministico. Sem identidade,
    // connect() recusa — nunca usar MAC zero ou SNonce zero em silencio.
    // Devolve false (sem guardar nada) quando o MAC e zero ou multicast,
    // ou o SNonce e todo zero: uma identidade invalida nunca e aceita em
    // silencio (um SNonce zero com o mesmo ANonce repetiria a PTK e o
    // keystream CCMP).
    bool set_identity(const uint8_t sta_mac[6], const uint8_t snonce[32]) {
        if (!sta_mac || !snonce) return false;
        bool mac_zero = true, snonce_zero = true;
        for (int i = 0; i < 6; ++i) if (sta_mac[i] != 0) mac_zero = false;
        for (int i = 0; i < 32; ++i) if (snonce[i] != 0) snonce_zero = false;
        if (mac_zero || (sta_mac[0] & 0x01u) != 0 || snonce_zero) return false;
        for (int i = 0; i < 6; ++i) sta_mac_[i] = sta_mac[i];
        for (int i = 0; i < 32; ++i) snonce_[i] = snonce[i];
        has_identity_ = true;
        return true;
    }

    // Acesso de teste: a PTK apos a Msg 1 (para construir a Msg 3 valida).
    const wpa2::Ptk& ptk_for_test() const { return handshake_.ptk(); }

    // GTK apos a Msg 3 (para quadros de grupo/broadcast CCMP). nullptr/0
    // antes do handshake completar. O driver QCA usa-a para decifrar
    // quadros de grupo (ex.: respostas DHCP em broadcast).
    const uint8_t* gtk() const { return handshake_.gtk(); }
    size_t gtk_len() const { return handshake_.gtk_len(); }

    void reset() {
        state_ = AssocState::IDLE;
        n_networks_ = 0;
        selected_ = -1;
        secure_zero(&handshake_, sizeof(handshake_));
        handshake_ = wpa2::FourWayHandshake{};
        secure_zero(pmk_, sizeof(pmk_));
        has_pmk_ = false;
        m1_len_ = 0;
        last_error_[0] = 0;
    }

    AssocState state() const { return state_; }
    int networks() const { return n_networks_; }
    const Network& network(int i) const { return networks_[i]; }
    const char* last_error() const { return last_error_; }
    bool connected() const { return state_ == AssocState::CONNECTED; }
    // Quantos quadros EAPOL invalidos foram descartados sem falhar o
    // handshake (lixo, replay, ANonce invalido, M3 obsoleta, MIC invalido
    // recuperado). Contador de vida do Associator (diagnostico).
    uint32_t eapol_junk() const { return eapol_junk_; }

    // Prova de teste: PMK, PTK e GTK zeradas (nenhum segredo retido apos
    // falha, desconexao ou reset).
    bool secrets_zeroed_for_test() const {
        for (int i = 0; i < 32; ++i) if (pmk_[i] != 0) return false;
        const wpa2::Ptk& p = handshake_.ptk();
        for (int i = 0; i < 16; ++i)
            if (p.kck[i] != 0 || p.kek[i] != 0 || p.tk[i] != 0) return false;
        if (handshake_.gtk_len() != 0) return false;
        return true;
    }

    // Varredura. Exige dispositivo READY/NO_RADIO e backend com scan().
    // NO_RADIO (sem driver) => falha honesta, sem redes inventadas.
    bool scan() {
        if (!dev_ || !backend_ || !backend_->scan) return fail("sem backend de radio");
        if (dev_->state != wifidet::State::READY && dev_->state != wifidet::State::NO_RADIO)
            return fail("Wi-Fi nao esta pronto");
        if (dev_->state == wifidet::State::NO_RADIO)
            return fail("sem driver de radio 802.11");
        state_ = AssocState::SCANNING;
        n_networks_ = backend_->scan(backend_->ctx, networks_, MAX_NETWORKS);
        if (n_networks_ < 0) n_networks_ = 0;
        // Ordena por RSSI (mais forte primeiro), estavel.
        for (int i = 1; i < n_networks_; ++i) {
            Network t = networks_[i];
            int j = i - 1;
            while (j >= 0 && networks_[j].rssi_dbm < t.rssi_dbm) { networks_[j + 1] = networks_[j]; --j; }
            networks_[j + 1] = t;
        }
        state_ = AssocState::SELECTED;
        selected_ = -1;
        return true;
    }

    // Escolhe uma rede pelo SSID exato (sem curingas, sem case-insensitive:
    // SSID e binario). Retorna false se nao estiver na lista da varredura.
    bool select(const char* ssid) {
        if (!ssid) return fail("SSID vazio");
        for (int i = 0; i < n_networks_; ++i) {
            if (kstd::streq(networks_[i].ssid, ssid)) {
                selected_ = i;
                state_ = AssocState::SELECTED;
                return true;
            }
        }
        return fail("rede nao encontrada na varredura");
    }

    // Conecta: associa + 4-Way Handshake (rede WPA2) ou so associa (aberta).
    // A senha e usada apenas para derivar a PMK e nao e retida.
    // IE RSN que vai na Msg 2 do 4-Way (o mesmo do assoc req). len 0 = sem IE.
    void set_rsn(const uint8_t* ie, size_t len) {
        if (!ie || len == 0 || len > sizeof(rsn_ie_)) { rsn_len_ = 0; return; }
        memcpy(rsn_ie_, ie, len);
        rsn_len_ = len;
    }
    // WPA3-SAE: o PMK vem do SAE (nao da senha). Exige select() feito e a
    // identidade do radio definida. Associa e faz o 4-Way com AKM SAE.
    bool connect_sae(const uint8_t pmk[32]) {
        if (selected_ < 0 || selected_ >= n_networks_) return fail("nenhuma rede selecionada");
        if (!backend_ || !backend_->associate || !backend_->send_eapol || !backend_->recv_eapol)
            return fail("backend de radio incompleto");
        if (!has_identity_) return fail("identidade do radio nao definida");
        const Network& n = networks_[selected_];
        memcpy(pmk_, pmk, 32);
        has_pmk_ = true;
        handshake_.init(pmk_, sta_mac_, n.bssid, snonce_, true);
        state_ = AssocState::ASSOCIATING;
        if (!backend_->associate(backend_->ctx, n.bssid, n.channel))
            return fail("AP recusou a associacao");
        state_ = AssocState::HANDSHAKE;
        return pump_handshake();
    }
    bool connect(const char* password) {
        if (selected_ < 0 || selected_ >= n_networks_) return fail("nenhuma rede selecionada");
        if (!backend_ || !backend_->associate || !backend_->send_eapol || !backend_->recv_eapol)
            return fail("backend de radio incompleto");
        const Network& n = networks_[selected_];
        if (n.rsn || n.wpa) {
            if (!password || !*password) return fail("senha necessaria (WPA2)");
            if (!has_identity_) return fail("identidade do radio nao definida");
            wpa2::derive_pmk(password, n.ssid, pmk_);
            has_pmk_ = true;
            handshake_.init(pmk_, sta_mac_, n.bssid, snonce_);
        }
        state_ = AssocState::ASSOCIATING;
        if (!backend_->associate(backend_->ctx, n.bssid, n.channel))
            return fail("AP recusou a associacao");
        if (!n.rsn && !n.wpa) { state_ = AssocState::CONNECTED; return true; }
        state_ = AssocState::HANDSHAKE;
        return pump_handshake();
    }

    // Avanca o handshake: recebe Msg 1/3, envia Msg 2/4. Deve ser chamado
    // pelo loop de rede ate CONNECTED ou FAILED. Retorna true enquanto
    // ainda ha progresso possivel.
    //
    // Quadros EAPOL invalidos NAO matam o handshake: quadros malformados,
    // M1 com replay 0 ou ANonce zero, e M3 obsoleta (replay/ANonce) sao
    // descartados com contador (eapol_junk_) e o handshake aguarda a
    // mensagem legitima. Uma M3 com MIC invalido tenta se recuperar com a
    // M1 guardada (o AP retransmite a M3 legitima); so aborta quando nao
    // ha como recuperar. Falha de MIC em M3 nao e, portanto, um DoS de um
    // unico quadro forjado.
    bool pump_handshake() {
        if (state_ != AssocState::HANDSHAKE) return false;
        uint8_t buf[512];
        size_t len = 0;
        if (!backend_->recv_eapol(backend_->ctx, buf, sizeof(buf), &len)) return true; // aguardando
        uint8_t out[512];
        size_t out_len = 0;
        bool ok = false;
        if (handshake_.state() == wpa2::HandshakeState::WAIT_M1) {
            // M1 com replay 0 ou ANonce zero e invalida: nunca aceitar (o
            // replay 0 repetiria o nonce e o ANonce zero enfraquece a PTK).
            if (!eapol_is_m1(buf, len) || eapol_replay(buf) == 0 || eapol_anonce_zero(buf)) {
                ++eapol_junk_;
                return true;
            }
            ok = handshake_.process_msg1(buf, len, rsn_len_ ? rsn_ie_ : nullptr, rsn_len_, out, sizeof(out), out_len);
            if (!ok) { ++eapol_junk_; return true; } // M1 nao tem MIC: falha estrutural
            // Guarda a M1 que fundou este handshake (para recuperar de uma
            // M3 com MIC invalido sem abortar).
            if (len <= sizeof(m1_)) { memcpy(m1_, buf, len); m1_len_ = len; }
        } else if (handshake_.state() == wpa2::HandshakeState::WAIT_M3) {
            if (!eapol_is_m3(buf, len)) { ++eapol_junk_; return true; }
            ok = handshake_.process_msg3(buf, len, out, sizeof(out), out_len);
            if (!ok) {
                if (handshake_.state() == wpa2::HandshakeState::WAIT_M3) {
                    ++eapol_junk_; // M3 obsoleta (replay/ANonce): espera a legitima
                    return true;
                }
                // MIC/GTK invalido (estado FAILED): recupera com a M1 guardada.
                ++eapol_junk_;
                if (recover_with_stored_m1()) return true;
                return fail("handshake WPA2 recusado (MIC/GTK)");
            }
        } else {
            return fail("handshake em estado inesperado");
        }
        if (out_len) {
            if (!backend_->send_eapol(backend_->ctx, out, out_len)) return fail("falha ao enviar EAPOL");
        }
        if (handshake_.state() == wpa2::HandshakeState::ESTABLISHED) {
            state_ = AssocState::CONNECTED;
            return true;
        }
        return true;
    }

    // Re-faz o 4-Way com a PMK ja derivada (rekey de GTK/PTK, ex.: o AP
    // rodou a GTK). Nao re-associa e nao re-faz DHCP. Devolve false sem
    // tocar no estado quando nao ha PMK (o chamador mantem a associacao
    // antiga com as chaves anteriores).
    bool start_rekey() {
        if (!has_pmk_ || selected_ < 0 || selected_ >= n_networks_) return false;
        handshake_.init(pmk_, sta_mac_, networks_[selected_].bssid, snonce_);
        state_ = AssocState::HANDSHAKE;
        return true;
    }

    // Aborta um rekey em andamento e volta a associacao estabelecida com
    // as chaves antigas (o driver mantem PTK/GTK anteriores).
    void abort_rekey() {
        if (state_ == AssocState::HANDSHAKE) state_ = AssocState::CONNECTED;
    }

    void disconnect() {
        if (backend_ && backend_->send_eapol) { /* deauth: fora do escopo do handshake */ }
        secure_zero(pmk_, sizeof(pmk_));
        has_pmk_ = false;
        reset();
    }

private:
    // Replay counter do EAPOL-Key (bytes 9..16, big-endian).
    static uint64_t eapol_replay(const uint8_t* f) {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v = (v << 8) | f[9 + i];
        return v;
    }
    static bool eapol_anonce_zero(const uint8_t* f) {
        for (int i = 0; i < 32; ++i) if (f[17 + i] != 0) return false;
        return true;
    }
    // Quadro EAPOL-Key com estrutura valida para a M1 esperada: tipo
    // EAPOL-Key, descritor RSN, Pairwise+ACK, sem MIC (a M1 nao tem MIC,
    // por definicao). Espelha os testes de process_msg1.
    static bool eapol_is_m1(const uint8_t* f, size_t n) {
        if (!f || n < wpa2::FourWayHandshake::EAPOL_KEY_HDR) return false;
        if (f[1] != 0x03 || f[4] != 0x02) return false;
        const uint16_t ki = static_cast<uint16_t>((f[5] << 8) | f[6]);
        if (!(ki & wpa2::FourWayHandshake::KI_PAIRWISE) ||
            !(ki & wpa2::FourWayHandshake::KI_ACK)) return false;
        if (ki & wpa2::FourWayHandshake::KI_MIC) return false;
        return true;
    }
    // Quadro EAPOL-Key com estrutura valida para a M3 esperada: mesmos 5
    // bits que process_msg3 exige (Pairwise, ACK, MIC, Install, Secure).
    static bool eapol_is_m3(const uint8_t* f, size_t n) {
        if (!f || n < wpa2::FourWayHandshake::EAPOL_KEY_HDR) return false;
        if (f[1] != 0x03 || f[4] != 0x02) return false;
        const uint16_t ki = static_cast<uint16_t>((f[5] << 8) | f[6]);
        if (!(ki & wpa2::FourWayHandshake::KI_PAIRWISE) ||
            !(ki & wpa2::FourWayHandshake::KI_ACK) ||
            !(ki & wpa2::FourWayHandshake::KI_MIC) ||
            !(ki & wpa2::FourWayHandshake::KI_INSTALL) ||
            !(ki & wpa2::FourWayHandshake::KI_SECURE))
            return false;
        return true;
    }
    // Reconstroi o estado WAIT_M3 a partir da M1 guardada, apos uma M3 com
    // MIC invalido: uma M3 forjada nao aborta o handshake — o AP
    // retransmite a M3 legitima (ou ela ja esta na fila). A M2 gerada aqui
    // e descartada (o AP ja a recebeu); a PTK derivada e identica.
    bool recover_with_stored_m1() {
        if (m1_len_ == 0 || !has_pmk_ || selected_ < 0 || selected_ >= n_networks_) return false;
        handshake_.init(pmk_, sta_mac_, networks_[selected_].bssid, snonce_);
        uint8_t out[512];
        size_t out_len = 0;
        if (!handshake_.process_msg1(m1_, m1_len_, rsn_len_ ? rsn_ie_ : nullptr, rsn_len_, out, sizeof(out), out_len)) return false;
        return handshake_.state() == wpa2::HandshakeState::WAIT_M3;
    }

    bool fail(const char* msg) {
        kstd::strcpy_safe(last_error_, msg, sizeof(last_error_));
        state_ = AssocState::FAILED;
        // A PMK (e a PTK dentro do handshake) nao sobrevive a falha: zera
        // com secure_zero em todos os caminhos de falha.
        secure_zero(pmk_, sizeof(pmk_));
        has_pmk_ = false;
        secure_zero(&handshake_, sizeof(handshake_));
        handshake_ = wpa2::FourWayHandshake{};
        m1_len_ = 0;
        return false;
    }

    wifidet::Device* dev_ = nullptr;
    RadioBackend* backend_ = nullptr;
    AssocState state_ = AssocState::IDLE;
    Network networks_[MAX_NETWORKS]{};
    int n_networks_ = 0;
    int selected_ = -1;
    wpa2::FourWayHandshake handshake_{};
    uint8_t pmk_[32] = {};
    bool has_pmk_ = false;
    uint8_t rsn_ie_[24] = {};   // IE RSN da Msg 2 (vazio = sem IE)
    size_t  rsn_len_ = 0;
    uint8_t sta_mac_[6] = {};
    uint8_t snonce_[32] = {};
    bool has_identity_ = false;
    // M1 que fundou o handshake em andamento (para recuperar de M3 com MIC
    // invalido) e contador de EAPOL descartado sem falhar o handshake.
    uint8_t m1_[512] = {};
    size_t m1_len_ = 0;
    uint32_t eapol_junk_ = 0;
    char last_error_[96] = "";
};

// ---- Backend simulado (so para testes do host) -----------------------
// Uma rede WPA2 "Casa-5G" (BSSID 02:00:00:00:00:01, canal 36, -42 dBm)
// e uma rede aberta "GiraOS-Aberta" (canal 6, -61 dBm). O handshake
// simulado responde Msg 1 e Msg 3 sinteticas, validas para o
// FourWayHandshake da v2.0 (construidas aqui com a propria API wpa2:
// PMK derivada da senha "senha-teste-123" — o teste usa a mesma senha).
// Nenhum quadro real 802.11 e transmitido.
struct FakeRadio {
    bool associated = false;
    int eapol_step = 0; // 0 = Msg 1 pendente, 1 = Msg 3 pendente, 2 = fim
    uint8_t pmk[32] = {};
    bool has_pmk = false;

    static int scan_fn(void* ctx, Network* out, int cap) {
        (void)ctx;
        if (cap < 2 || !out) return 0;
        Network a{};
        kstd::strcpy_safe(a.ssid, "Casa-5G", sizeof(a.ssid));
        a.bssid[0] = 0x02; a.bssid[5] = 0x01; a.channel = 36; a.rssi_dbm = -42; a.rsn = true; a.band = 5;
        Network b{};
        kstd::strcpy_safe(b.ssid, "GiraOS-Aberta", sizeof(b.ssid));
        b.bssid[0] = 0x02; b.bssid[5] = 0x02; b.channel = 6; b.rssi_dbm = -61; b.open = true; b.band = 2;
        out[0] = a; out[1] = b;
        return 2;
    }
    static bool associate_fn(void* ctx, const uint8_t bssid[6], uint8_t channel) {
        FakeRadio* f = static_cast<FakeRadio*>(ctx);
        (void)bssid; (void)channel;
        f->associated = true;
        f->eapol_step = 0;
        return true;
    }
    // Os quadros EAPOL sinteticos sao construidos pelo proprio teste
    // (testes/drivers_tests.hpp) e injetados via `pending_m1`/`pending_m3`;
    // aqui so se devolve o proximo pendente, na ordem.
    uint8_t pending_m1[128] = {}; size_t pending_m1_len = 0;
    uint8_t pending_m3[256] = {}; size_t pending_m3_len = 0;
    uint8_t last_sent[256] = {}; size_t last_sent_len = 0;
    static bool send_fn(void* ctx, const uint8_t* frame, size_t len) {
        FakeRadio* f = static_cast<FakeRadio*>(ctx);
        if (len > sizeof(f->last_sent)) return false;
        for (size_t i = 0; i < len; ++i) f->last_sent[i] = frame[i];
        f->last_sent_len = len;
        return true;
    }
    static bool recv_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        FakeRadio* f = static_cast<FakeRadio*>(ctx);
        const uint8_t* src = nullptr; size_t n = 0;
        if (f->eapol_step == 0) { src = f->pending_m1; n = f->pending_m1_len; }
        else if (f->eapol_step == 1) { src = f->pending_m3; n = f->pending_m3_len; }
        else return false;
        if (!n || n > cap) return false;
        for (size_t i = 0; i < n; ++i) buf[i] = src[i];
        *out_len = n;
        f->eapol_step++;
        return true;
    }
    RadioBackend backend() {
        RadioBackend b{};
        b.ctx = this;
        b.scan = &scan_fn;
        b.send_eapol = &send_fn;
        b.recv_eapol = &recv_fn;
        b.associate = &associate_fn;
        return b;
    }
};

} // namespace wifiassoc
