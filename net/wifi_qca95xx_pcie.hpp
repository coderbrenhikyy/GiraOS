#pragma once
// GiraOS Elite v4.4 — Driver PCIe Autoral Wi-Fi Qualcomm QCA95xx (QCA9565)
// 100% autoral e freestanding (sem <string.h>).
//
// Hardware alvo no Dell Inspiron 15 5558:
//   - Qualcomm QCA9565 802.11b/g/n (PCI 168C:0036, subsys 020E:1028, rev 01)
//
// Estado desta versao (2026-12-08, frente Wi-Fi/Bluetooth):
//   - Radio 802.11 ATIVO nesta versao: varredura passiva por beacons,
//     associacao (open system), 4-Way Handshake WPA2-PSK real
//     (net/wpa2.hpp, via wifiassoc::Associator), CCMP-AES-128 nos quadros
//     de dados (PTK p/ unicast, GTK p/ grupo/broadcast) e DHCP (cliente
//     minimo com net::dhcp::build/parse, as mesmas primitivas do Stack)
//     sobre o encapsulamento 802.11 + LLC/SNAP. O driver E um net::Nic:
//     a pilha completa (DNS/TCP) roda na net::Stack global, que a
//     integracao liga a este driver DEPOIS do connect() (ela refaz o
//     DHCP por conta propria ao ser ligada; a renovacao da concessao
//     pertence a ela).
//   - NUNCA gera, injeta ou retorna redes Wi-Fi falsas: a lista de
//     varredura so contem redes cujos beacons/probe responses o radio
//     realmente ouviu (via RadioTransport::rx_frame / on_rx_frame).
//     feed_scan_result() continua recusando injecao por campos prontos.
//
// FRONTEIRA COM O HARDWARE (honestidade tecnica — ler antes de afirmar):
//   - O datapath 802.11 (quadros 802.11 brutos) entra e sai pelo
//     RadioTransport: tx_frame() envia um quadro 802.11 bruto e
//     rx_frame() entrega o proximo quadro recebido (com RSSI). O
//     transporte real sao os aneis DMA TX/RX PCIe do QCA9565 — e os
//     registradores desses aneis (base, formato do descritor, bits de
//     propriedade) NAO estao documentados em nenhum arquivo desta
//     arvore (o mapa MMIO aqui e de nomenclatura autoral). Sem o motor
//     DMA ligado a RadioTransport, nenhum quadro flui no hardware real:
//     a MLME/WPA2/DHCP acima da fronteira e real e testada em host com
//     um transporte simulado (tests/wifi_bt_radio_tests.hpp), mas NAO
//     ha teste em hardware fisico nem em QEMU nesta versao.
//   - A mascara de IRQ escrita em REG_IRQ_ENABLE (IRQ_ENABLE_RX_MASK)
//     NAO foi confirmada contra o datasheet AR9565/ath9k: o bit 0 e
//     a hipotese documentada aqui. O driver NAO depende da IRQ: o
//     caminho autoritativo e o polling de RadioTransport::rx_frame
//     (poll()); se o bit estiver errado, o radio simplesmente nao
//     gera IRQ e o polling continua funcionando.
//   - SNonce: vem de RngOps (o chamador liga o RNG do firmware/EFI).
//     Sem RNG ligado, connect() WPA2 recusa (NO_RANDOM) em vez de
//     usar nonce previsivel.
//   - WPA3-SAE NAO esta implementado: redes RSN com AKM so-SAE sao
//     detectadas pelo parse do AKM e recusadas com WPA3_UNSUPPORTED.
//   - Quadros de grupo usam a GTK do handshake; a GTK vem do
//     Associator (wpa2::FourWayHandshake). O KeyID do KDE nao e
//     exposto pelo handshake: o driver escolhe PTK/GTK pelo bit
//     multicast do endereco de destino, nao pelo KeyID.
//   - Redes salvas: connect(save=true) persiste a senha CIFRADA no cofre
//     (wifi_saved::WifiSavedStore) ligado por set_saved_store(); sem cofre
//     ligado, o perfil fica so em RAM e NADA afirma persistencia. Com o
//     cofre ligado, a senha nunca fica em RAM apos o connect (o perfil em
//     RAM guarda so SSID/seguranca, com passphrase vazia).
//   - Quadros de dados em claro numa rede WPA2 sao recusados (o CCMP nao e
//     opcional no RX); EAPOL em claro so vale em HANDSHAKE (ou rekey) e so
//     do BSSID associado. A seguranca de uma rede salva nunca e rebaixada
//     por beacon (anti-downgrade WPA2 -> OPEN). Deauth/disassoc do BSSID
//     associado desconecta; deauth de outro BSSID e ignorado. Falha de MIC
//     em grupo dispara o re-fazer do 4-Way (rekey de GTK); o PN CCMP de 48
//     bits forca rekey antes do wrap e desconecta se o rekey falhar.

#include "../include/types.hpp"
#include "../kernel/persist_journal.hpp"
#include "wifi_detect.hpp"
#include "wifi_assoc.hpp"
#include "wifi_ath9k_htc.hpp"
#include "wpa3_sae.hpp"
#include "wps.hpp"
#include "wps_eap.hpp"
#include "nic.hpp"
#include "dhcp.hpp"

// Declaracao avancada do cofre de redes salvas (wifi_saved.hpp inclui este
// header; o driver nao pode inclui-lo de volta). O driver so guarda o
// ponteiro e uma tabela de operacoes preenchida por set_saved_store().
namespace wifi_saved { class WifiSavedStore; }

namespace wifi_qca95xx {

inline constexpr uint16_t PCI_VENDOR_QUALCOMM    = 0x168Cu;
inline constexpr uint16_t PCI_DEV_QCA9565        = 0x0036u;
inline constexpr uint16_t PCI_DEV_QCA9485        = 0x0032u;
inline constexpr uint16_t PCI_DEV_QCA9462        = 0x0034u;

// Hardware alvo Dell Inspiron 15 5558 (PCI 168C:0036, subsys 020E:1028, rev 01)
inline constexpr uint16_t SUBSYS_DELL_5558_VID   = 0x1028u;
inline constexpr uint16_t SUBSYS_DELL_5558_DID   = 0x020Eu;
inline constexpr uint8_t  REV_DELL_5558_QCA9565  = 0x01u;

// Offsets MMIO da controladora QCA95xx (nomenclatura autoral GiraOS)
inline constexpr uint32_t REG_MAC_CTRL           = 0x0008u;
inline constexpr uint32_t REG_DMA_CFG            = 0x0014u;
inline constexpr uint32_t REG_IRQ_ENABLE         = 0x0024u;
inline constexpr uint32_t REG_POWER_RESET        = 0x7040u;
inline constexpr uint32_t REG_POWER_STATUS       = 0x7044u;
inline constexpr uint32_t REG_MAC_ADDR_LO        = 0x8000u;
inline constexpr uint32_t REG_MAC_ADDR_HI        = 0x8004u;

// Mascara escrita em REG_IRQ_ENABLE com o radio ligado. Bit 0 = "RX
// pronto" — VALOR NAO CONFIRMADO contra o datasheet AR9565/ath9k
// (ver comentario no cabecalho). O driver nao depende da IRQ.
inline constexpr uint32_t IRQ_ENABLE_RX_MASK     = 0x00000001u;

enum class Security : uint8_t { OPEN = 0, WPA2_PSK = 1, WPA3_SAE = 2 };

struct MmioOps {
    void* ctx = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
};

// Transporte de quadros 802.11 brutos (fronteira com o DMA PCIe).
// O motor DMA real do QCA9565 implementa estas 2 operacoes quando os
// aneis TX/RX forem documentados e ligados; o transporte simulado dos
// testes tambem. Sem transporte ligado, connect() recusa (NO_TRANSPORT)
// em vez de fingir transmissao.
struct RadioTransport {
    void* ctx = nullptr;
    // Envia um quadro 802.11 bruto (sem FCS). false = fila cheia / sem TX.
    bool (*tx_frame)(void* ctx, const uint8_t* frame, size_t len) = nullptr;
    // Copia o proximo quadro 802.11 recebido para `buf` (0 = nenhum
    // pendente). `rssi_dbm_out` recebe o RSSI do descritor de RX (0 =
    // desconhecido). Chamado por poll(), ate 32 quadros por ciclo.
    size_t (*rx_frame)(void* ctx, uint8_t* buf, size_t cap, int8_t* rssi_dbm_out) = nullptr;
    // [v4.7] Opcional: sintoniza o canal 2,4 GHz (1..14) no radio QCA9565 real (arch/qca9565/radio.hpp).
    bool (*set_channel)(void* ctx, uint8_t ch) = nullptr;
};

// Fonte de aleatoriedade para o SNonce do handshake (em producao: RNG
// do firmware/EFI). Sem ela, connect() WPA2 recusa (NO_RANDOM).
// fill_random devolve false quando a fonte falhou: o chamador recusa em
// vez de usar zeros (um SNonce zero repetiria a PTK e o keystream CCMP).
struct RngOps {
    void* ctx = nullptr;
    bool (*fill_random)(void* ctx, uint8_t* buf, size_t len) = nullptr;
};

// Resultado da tentativa de conexao (connect_start / connect()).
enum class ConnectResult : uint8_t {
    NONE = 0,
    STARTED,            // fluxo iniciado; acompanhar com poll()/connected()
    OK,                 // conectado (WPA2-PSK + DHCP)
    OK_OPEN,            // conectado (rede aberta + DHCP) — sem criptografia
    ALREADY_CONNECTED,  // ja conectado a este SSID
    NOT_INITIALIZED,
    RADIO_OFF,
    AIRPLANE_MODE,
    BUSY,               // outra conexao em andamento
    NETWORK_NOT_FOUND,  // SSID ausente da varredura (ou probe sem resposta)
    INVALID_PASSWORD,   // ausente ou fora de 8..63 caracteres (WPA2)
    NO_RANDOM,          // sem RNG ligado para o SNonce
    NO_TRANSPORT,       // sem RadioTransport ligado (anel DMA pendente)
    WPA3_UNSUPPORTED,   // rede WPA3-SAE (AKM so-SAE)
    AP_REFUSED,         // AP recusou autenticacao/associacao
    HANDSHAKE_FAILED,   // handshake abortado antes da Msg 3
    WRONG_PASSWORD,     // Msg 3 recusada (MIC/GTK) — senha incorreta
    DHCP_TIMEOUT,       // sem resposta do servidor DHCP no prazo
    TIMEOUT,            // AP sem resposta no prazo
    WPS_FAILED,         // WPS: PIN errado, NACK, EAP-Failure ou mensagem invalida
    WPS_UNSUPPORTED_KEY,// credencial WPS sem senha WPA2 de 8..63 ASCII (PSK bruta)
    FAILED,             // falha generica (ver last_error())
};

inline const char* connect_result_name(ConnectResult r) {
    switch (r) {
        case ConnectResult::NONE: return "nenhum";
        case ConnectResult::STARTED: return "iniciado";
        case ConnectResult::OK: return "conectado (WPA2 + DHCP)";
        case ConnectResult::OK_OPEN: return "conectado (rede aberta + DHCP)";
        case ConnectResult::ALREADY_CONNECTED: return "ja conectado";
        case ConnectResult::NOT_INITIALIZED: return "driver nao inicializado";
        case ConnectResult::RADIO_OFF: return "radio desligado";
        case ConnectResult::AIRPLANE_MODE: return "modo aviao ativo";
        case ConnectResult::BUSY: return "conexao em andamento";
        case ConnectResult::NETWORK_NOT_FOUND: return "rede nao encontrada";
        case ConnectResult::INVALID_PASSWORD: return "senha invalida";
        case ConnectResult::NO_RANDOM: return "sem fonte de aleatoriedade";
        case ConnectResult::NO_TRANSPORT: return "sem transporte de radio";
        case ConnectResult::WPA3_UNSUPPORTED: return "WPA3-SAE nao suportado";
        case ConnectResult::AP_REFUSED: return "AP recusou";
        case ConnectResult::HANDSHAKE_FAILED: return "handshake falhou";
        case ConnectResult::WRONG_PASSWORD: return "senha incorreta";
        case ConnectResult::DHCP_TIMEOUT: return "DHCP sem resposta";
        case ConnectResult::TIMEOUT: return "tempo esgotado";
        case ConnectResult::WPS_FAILED: return "WPS falhou";
        case ConnectResult::WPS_UNSUPPORTED_KEY: return "WPS: chave nao suportada";
        case ConnectResult::FAILED: return "falhou";
        default: return "?";
    }
}

// Estado da maquina de conexao (poll()).
enum class ConnState : uint8_t {
    IDLE = 0,
    PROBING,      // rede oculta: probe request enviado, aguardando resposta
    ASSOCIATING,  // rede aberta: aguardando confirmacao da associacao
    HANDSHAKE,    // WPA2/WPA3: 4-Way Handshake em andamento
    SAE_EXCHANGE, // WPA3-SAE: commit/confirm (auth algoritmo 3) antes da associacao
    WPS_EXCHANGE, // WPS: EAP-WSC (M1..M8) sobre 802.1X, antes do 4-Way
    DHCP,         // associado: DHCP em andamento (cliente interno)
    CONNECTED,
    FAILED,
};

inline const char* conn_state_name(ConnState s) {
    switch (s) {
        case ConnState::IDLE: return "ocioso";
        case ConnState::PROBING: return "sondando rede oculta";
        case ConnState::ASSOCIATING: return "associando";
        case ConnState::SAE_EXCHANGE: return "trocando chaves SAE (WPA3)";
        case ConnState::WPS_EXCHANGE: return "WPS: trocando credenciais (EAP-WSC)";
        case ConnState::HANDSHAKE: return "handshake WPA2";
        case ConnState::DHCP: return "DHCP";
        case ConnState::CONNECTED: return "conectado";
        case ConnState::FAILED: return "falhou";
        default: return "?";
    }
}

struct NetworkInfo {
    char     ssid[33]{};
    uint8_t  bssid[6]{};
    int8_t   rssi_dbm = -90;
    uint8_t  channel = 1;
    Security security = Security::WPA2_PSK;
    bool     connected = false;
    bool     saved = false;
    bool     rsn = false; // RSN IE presente (WPA2/WPA3)
    bool     wpa = false; // WPA legado (vendor IE Microsoft)
};

struct SavedProfile {
    bool     used = false;
    char     ssid[33]{};
    char     passphrase[65]{};
    Security security = Security::WPA2_PSK;
    bool     auto_connect = true;
    bool     hidden = false;   // rede oculta (SSID digitado, nao anunciado)
    // true quando a senha vive no cofre cifrado (set_saved_store) e a RAM
    // nao a reteve: passphrase[] fica vazio nesse caso.
    bool     in_vault = false;
};

// Operacoes minimas do cofre de redes salvas (wifi_saved::WifiSavedStore).
// security_of devolve -1 (sem perfil), 0 (OPEN), 1 (WPA2_PSK) ou 2 (WPA3_SAE).
struct SavedVaultOps {
    void* ctx = nullptr;
    bool (*save)(void* ctx, const char* ssid, const char* passphrase, Security security,
                 bool auto_connect, bool hidden, uint8_t priority, uint32_t now_ms) = nullptr;
    size_t (*reveal)(void* ctx, const char* ssid, char* out, size_t cap) = nullptr;
    bool (*forget)(void* ctx, const char* ssid, uint32_t now_ms) = nullptr;
    bool (*contains)(void* ctx, const char* ssid) = nullptr;
    bool (*is_unlocked)(void* ctx) = nullptr;
    size_t (*auto_connect_order)(void* ctx, char (*out)[33], size_t cap) = nullptr;
    int (*security_of)(void* ctx, const char* ssid) = nullptr;
    // Lista TODOS os SSIDs salvos (para o sync do flyout apos o reboot).
    size_t (*list_ssids)(void* ctx, char (*out)[33], size_t cap) = nullptr;
    // Flags de um perfil (security/hidden/auto_connect), sem revelar a senha.
    bool (*entry_of)(void* ctx, const char* ssid, int* security, bool* hidden,
                     bool* auto_connect) = nullptr;
};

class Qca95xxPcieDriver : public net::Nic {
public:
    static constexpr size_t MAX_SCAN  = 32u;
    static constexpr size_t MAX_SAVED = 16u;
    // PN CCMP de 48 bits: o rekey e forcado 2^20 quadros antes do wrap, para
    // nunca reutilizar um nonce com a mesma chave.
    static constexpr uint64_t kPnRekeyAt = (1ULL << 48) - (1ULL << 20);

    static bool is_supported_pci(uint16_t vendor, uint16_t device) {
        return vendor == PCI_VENDOR_QUALCOMM &&
               (device == PCI_DEV_QCA9565 || device == PCI_DEV_QCA9485 || device == PCI_DEV_QCA9462);
    }

    bool init(uint16_t vendor, uint16_t device, const MmioOps& mmio, const uint8_t mac[6]) {
        return init_pci(vendor, device, 0u, 0u, 0u, mmio, mac);
    }

    bool init_pci(uint16_t vendor, uint16_t device,
                  uint16_t subsys_vendor, uint16_t subsys_device, uint8_t rev_id,
                  const MmioOps& mmio, const uint8_t mac[6]) {
        if (!is_supported_pci(vendor, device) || !mmio.rd32 || !mmio.wr32 || !mac) return false;
        // MAC zero ou multicast nunca e identidade valida (o handshake
        // recusaria em set_identity; recusar ja no init e mais cedo).
        bool mac_zero = true;
        for (int i = 0; i < 6; ++i) if (mac[i] != 0) mac_zero = false;
        if (mac_zero || (mac[0] & 0x01u) != 0) return false;
        device_id_ = device;
        subsys_vendor_ = subsys_vendor;
        subsys_device_ = subsys_device;
        rev_id_ = rev_id;
        mmio_ = mmio;
        copy_bytes(mac_, mac, 6u);

        // Sequencia inicial de reset de energia e configuracao do endereco MAC
        mmio_.wr32(mmio_.ctx, REG_POWER_RESET, 0x00000001u);
        mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, 0x00000000u);

        const uint32_t lo = static_cast<uint32_t>(mac_[0]) |
                            (static_cast<uint32_t>(mac_[1]) << 8) |
                            (static_cast<uint32_t>(mac_[2]) << 16) |
                            (static_cast<uint32_t>(mac_[3]) << 24);
        const uint32_t hi = static_cast<uint32_t>(mac_[4]) |
                            (static_cast<uint32_t>(mac_[5]) << 8);
        mmio_.wr32(mmio_.ctx, REG_MAC_ADDR_LO, lo);
        mmio_.wr32(mmio_.ctx, REG_MAC_ADDR_HI, hi);

        initialized_ = true;
        hardware_detected_ = true;
        radio_enabled_ = false;
        connected_ = false;
        scan_count_ = 0u;
        active_ssid_[0] = 0;

        // Dispositivo logico para o Associator (MLME): QCA9565 -> READY
        // (o driver de radio existe nesta arvore); demais QCA suportados
        // -> READY quando nao exigem firmware.
        const wdb::Chip* chip = wdb::lookup(false, vendor, device);
        wifidet::from_chip(dev_, false, vendor, device, 0, 0, 0, chip);
        if (dev_.state == wifidet::State::DETECTED && !dev_.needs_firmware)
            dev_.state = wifidet::State::READY;
        if (dev_.state == wifidet::State::UNSUPPORTED && is_supported_pci(vendor, device)) {
            // QCA9462 (0034): sem entrada na wdb, mas com driver nesta arvore.
            kstd::strcpy_safe(dev_.name, "Qualcomm QCA9462 802.11b/g/n", sizeof(dev_.name));
            kstd::strcpy_safe(dev_.driver, "giraos-qca95xx", sizeof(dev_.driver));
            kstd::strcpy_safe(dev_.standard, "802.11b/g/n 2,4 GHz, 1x1", sizeof(dev_.standard));
            dev_.needs_firmware = false;
            dev_.state = wifidet::State::READY;
        }
        backend_.ctx = this;
        backend_.scan = &scan_thunk;
        backend_.send_eapol = &send_eapol_thunk;
        backend_.recv_eapol = &recv_eapol_thunk;
        backend_.associate = &associate_thunk;
        assoc_.bind(&dev_, &backend_);
        return true;
    }

    // ---- ligacao com o transporte / RNG (feita pelo coordenador/PCI) ----
    void bind_transport(const RadioTransport& t) { transport_ = t; }
    void bind_rng(const RngOps& r) { rng_ = r; }
    bool has_transport() const { return transport_.tx_frame != nullptr && transport_.rx_frame != nullptr; }

    // ---- ligacao com o cofre de redes salvas (wifi_saved::WifiSavedStore) ----
    // Template para nao criar ciclo de include (wifi_saved.hpp inclui este
    // header): o corpo so e instanciado no TU que inclui os dois headers;
    // para o tipo concreto a chamada e exatamente set_saved_store(WifiSavedStore*).
    // Perfis ja salvos em RAM migram para o cofre quando ele esta destravado
    // (a senha sai da RAM); sem cofre ligado, o comportamento fica so em RAM
    // e nenhuma mensagem afirma persistencia. Ligar o cofre de novo depois
    // do unlock() migra o que ficou em RAM.
    template <typename Store>
    void set_saved_store(Store* s) {
        vault_ops_ = SavedVaultOps{};
        if (!s) return;
        vault_ops_.ctx = s;
        vault_ops_.save = [](void* ctx, const char* ssid, const char* pass, Security sec,
                             bool ac, bool hidden, uint8_t prio, uint32_t now_ms) -> bool {
            return static_cast<Store*>(ctx)->save(ssid, pass, sec, ac, hidden, prio, now_ms);
        };
        vault_ops_.reveal = [](void* ctx, const char* ssid, char* out, size_t cap) -> size_t {
            return static_cast<Store*>(ctx)->reveal(ssid, out, cap);
        };
        vault_ops_.forget = [](void* ctx, const char* ssid, uint32_t now_ms) -> bool {
            return static_cast<Store*>(ctx)->forget(ssid, now_ms);
        };
        vault_ops_.contains = [](void* ctx, const char* ssid) -> bool {
            return static_cast<Store*>(ctx)->contains(ssid);
        };
        vault_ops_.is_unlocked = [](void* ctx) -> bool {
            return static_cast<Store*>(ctx)->unlocked();
        };
        vault_ops_.auto_connect_order = [](void* ctx, char (*out)[33], size_t cap) -> size_t {
            return static_cast<Store*>(ctx)->auto_connect_order(out, cap);
        };
        vault_ops_.security_of = [](void* ctx, const char* ssid) -> int {
            const auto* e = static_cast<Store*>(ctx)->find(ssid);
            if (!e) return -1;
            return static_cast<int>(e->security);
        };
        vault_ops_.list_ssids = [](void* ctx, char (*out)[33], size_t cap) -> size_t {
            return static_cast<Store*>(ctx)->list_ssids(out, cap);
        };
        vault_ops_.entry_of = [](void* ctx, const char* ssid, int* security, bool* hidden,
                                 bool* auto_connect) -> bool {
            return static_cast<Store*>(ctx)->entry_info(ssid, security, hidden, auto_connect);
        };
        migrate_ram_profiles_to_vault();
    }
    // Variante sem tipo concreto (para TUs que nao incluem o cofre).
    void set_saved_store_ops(const SavedVaultOps& ops) {
        vault_ops_ = ops;
        migrate_ram_profiles_to_vault();
    }
    // Migra perfis em RAM (com senha) para o cofre quando ele e ligado ja
    // destravado; a senha sai da RAM em seguida. Sem cofre destravado, nada
    // migra (os perfis seguem em RAM). Publico: o desktop o chama depois
    // do destrave no login (o bind pode ter acontecido com o cofre trancado).
    void migrate_ram_profiles_to_vault() {
        if (!vault_ops_.save || !saved_store_unlocked()) return;
        for (size_t i = 0; i < MAX_SAVED; ++i) {
            if (!saved_[i].used || saved_[i].in_vault || !saved_[i].passphrase[0]) continue;
            char pass[65]{};
            kstd::strcpy_safe(pass, saved_[i].passphrase, sizeof(pass));
            const bool ok = vault_ops_.save(vault_ops_.ctx, saved_[i].ssid, pass,
                                            saved_[i].security, saved_[i].auto_connect,
                                            saved_[i].hidden, 0xFF, 0u);
            secure_zero(pass, sizeof(pass));
            if (ok) {
                secure_zero(saved_[i].passphrase, sizeof(saved_[i].passphrase));
                saved_[i].in_vault = true;
            }
        }
    }
    // Sincroniza a lista em RAM com o cofre destravado: as redes salvas
    // voltam a aparecer no flyout apos o reboot. A senha continua so no
    // cofre (passphrase[] fica vazio, in_vault=true); connect() revela
    // sob demanda. Idempotente: perfis em RAM com senha nunca sao
    // tocados (a migracao ja os moveu para o cofre); entradas in_vault
    // que sumiram do cofre sao podadas. Sem cofre destravado, nada muda.
    // Publico: o desktop o chama depois do destrave no login.
    void sync_saved_from_vault() {
        if (!vault_ops_.list_ssids || !vault_ops_.entry_of || !saved_store_unlocked()) return;
        char ssids[16][33]{};
        const size_t n = vault_ops_.list_ssids(vault_ops_.ctx, ssids, 16);
        for (size_t i = 0; i < MAX_SAVED; ++i) {
            if (!saved_[i].used || !saved_[i].in_vault) continue;
            bool gone = true;
            for (size_t j = 0; j < n; ++j)
                if (kstd::streq(saved_[i].ssid, ssids[j])) { gone = false; break; }
            if (gone) {
                secure_zero(saved_[i].passphrase, sizeof(saved_[i].passphrase));
                saved_[i] = SavedProfile{};
            }
        }
        for (size_t j = 0; j < n; ++j) {
            if (find_saved(ssids[j]) >= 0) continue;
            int sec = -1;
            bool hidden = false, ac = true;
            if (!vault_ops_.entry_of(vault_ops_.ctx, ssids[j], &sec, &hidden, &ac)) continue;
            if (sec < 0) continue;
            save_profile_ram(ssids[j], nullptr, static_cast<Security>(sec), hidden, true);
            // save_profile_ram marca auto_connect=true (semantica de um
            // save novo); o sync restaura o valor guardado no cofre.
            const int slot = find_saved(ssids[j]);
            if (slot >= 0) saved_[slot].auto_connect = ac;
        }
    }
    bool has_saved_store() const { return vault_ops_.save != nullptr; }
    bool saved_store_unlocked() const {
        return vault_ops_.is_unlocked && vault_ops_.is_unlocked(vault_ops_.ctx);
    }
    // true quando a rede esta persistida no cofre cifrado (nao so em RAM).
    bool saved_in_vault(const char* ssid) const {
        return vault_ops_.contains && ssid && vault_ops_.contains(vault_ops_.ctx, ssid);
    }

    void set_radio_enabled(bool on) {
        if (!initialized_) return;
        if (!on) {
            disconnect();
            scan_count_ = 0u; // redes ouvidas ficam obsoletas com o radio off
            radio_enabled_ = false;
            mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, 0u);
        } else {
            radio_enabled_ = true;
            airplane_ = false; // religar manual sai do modo aviao
            // IRQ ligada (mascara NAO confirmada no datasheet — ver cabecalho).
            // O driver nao depende da IRQ: o polling de rx_frame e autoritativo.
            mmio_.wr32(mmio_.ctx, REG_IRQ_ENABLE, IRQ_ENABLE_RX_MASK);
        }
    }

    bool radio_enabled() const { return radio_enabled_; }
    bool initialized() const { return initialized_; }
    bool hardware_detected() const { return hardware_detected_; }

    // WPA2 ativo de verdade: associado + PTK instalada (falso em rede aberta).
    bool wpa2_active() const { return connected_ && has_ptk_; }

    // Modo aviao: desliga o radio (guardando o estado anterior) e recusa
    // connect()/reconnect_auto() enquanto ativo. Religar manual o radio
    // (set_radio_enabled(true)) tambem sai do modo aviao.
    void set_airplane_mode(bool on) {
        if (on == airplane_) return;
        if (on) {
            prev_radio_on_ = radio_enabled_;
            airplane_ = true;
            set_radio_enabled(false);
        } else {
            airplane_ = false;
            if (prev_radio_on_) set_radio_enabled(true);
        }
    }
    bool airplane_mode() const { return airplane_; }

    const char* status_message() const {
        if (connected_ && has_ptk_) return "Wi-Fi conectado (WPA2-PSK, DHCP ok).";
        if (connected_) return "Wi-Fi conectado (rede aberta, DHCP ok).";
        if (!hardware_detected_) return "Nenhuma placa Wi-Fi QCA95xx detectada. Use cabo Ethernet ou celular via USB.";
        if (!radio_enabled_) return "Wi-Fi QCA9565 detectado, radio desligado.";
        return "Wi-Fi QCA9565 ligado. Aguardando varredura/conexao.";
    }

    const char* fallback_guidance() const {
        return "Conecte um cabo Ethernet (Realtek 8136) ou compartilhe a internet do celular via USB Tethering.";
    }

    // ---- varredura (passiva: beacons/probe responses ouvidos) ----
    // Politica estrita: NUNCA aceita nem expoe redes Wi-Fi falsas.
    // feed_scan_result() (injecao por campos prontos) continua recusando:
    // redes so entram na lista via on_rx_frame(), apos o parse real de
    // um quadro 802.11 ouvido pelo radio.
    bool feed_scan_result(const char*, const uint8_t[6], int8_t, uint8_t, Security) {
        return false;
    }

    // Limpa a lista e passa a acumular beacons ouvidos. Varredura passiva:
    // nao ha troca de canal aqui (registradores de sintonia do QCA9565
    // nao documentados na arvore); o radio escuta o canal atual.
    bool start_scan(uint32_t now_ms) {
        if (!initialized_ || !radio_enabled_) return false;
        scan_count_ = 0u;
        scanning_ = true;
        scan_started_ms_ = now_ms;
        return true;
    }
    void stop_scan() { scanning_ = false; }
    bool scanning() const { return scanning_; }

    // Entrega um quadro 802.11 bruto ouvido pelo radio (chamado pelo
    // transporte DMA via poll(), ou direto pelos testes). `rssi_dbm` vem
    // do descritor de RX (0 = desconhecido). Devolve true quando o quadro
    // foi consumido (beacon, resposta de associacao, EAPOL ou dados).
    bool on_rx_frame(const uint8_t* f, size_t n, int8_t rssi_dbm) {
        if (!initialized_ || !radio_enabled_ || !f || n < 24) return false;
        const uint8_t type = static_cast<uint8_t>((f[0] >> 2) & 0x03);
        if (type == 0) return on_mgmt_frame(f, n, rssi_dbm);
        if (type == 2) {
            // So quadros para nos (unicast) ou para todos (broadcast).
            static const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
            if (memcmp(f + 4, mac_, 6) != 0 && memcmp(f + 4, kBcast, 6) != 0) return false;
            if ((f[1] & 0x40u) != 0) return on_ccmp_data_frame(f, n); // Protected
            return on_plain_data_frame(f, n);
        }
        return false; // controle: ignorado
    }

    // ---- conexao ----
    // connect_start(): inicia o fluxo (nao bloqueante) — a UI e o laco
    // principal devem chamar poll() ate CONNECTED ou FAILED. connect()
    // (abaixo) e o atalho sincrono, com teto de 30 s de relogio simulado,
    // para shell/testes; em hardware real, prefira connect_start()+poll()
    // no laco principal (o relogio simulado pode esgotar antes de o AP
    // responder em tempo real).
    // WPS (PBC ou PIN do AP) sobre 802.1X/EAP-WSC: auth aberta + assoc sem RSN ->
    // EAP-Identity -> WSC_Start -> M1..M8 -> WSC_Done -> EAP-Success -> credencial ->
    // conexao WPA2 normal (4-Way) com a senha recebida. Nao bloqueia: chame poll().
    // So validado contra o Registrar simulado (tests/); NAO contra AP real.
    ConnectResult connect_wps(const char* ssid, bool pbc, const char* pin8, uint32_t now_ms) {
        if (!initialized_) return reject_result(ConnectResult::NOT_INITIALIZED, "driver Wi-Fi nao inicializado");
        if (airplane_) return reject_result(ConnectResult::AIRPLANE_MODE, "modo aviao ativo");
        if (!radio_enabled_) return reject_result(ConnectResult::RADIO_OFF, "radio Wi-Fi desligado");
        if (!ssid || !ssid[0] || kstd::strlen(ssid) > 32)
            return reject_result(ConnectResult::NETWORK_NOT_FOUND, "SSID invalido");
        if (conn_state_ == ConnState::PROBING || conn_state_ == ConnState::ASSOCIATING ||
            conn_state_ == ConnState::HANDSHAKE || conn_state_ == ConnState::DHCP ||
            conn_state_ == ConnState::SAE_EXCHANGE || conn_state_ == ConnState::WPS_EXCHANGE)
            return reject_result(ConnectResult::BUSY, "outra conexao em andamento");
        if (!pbc && (!pin8 || !wps::pin_valid(pin8)))
            return reject_result(ConnectResult::INVALID_PASSWORD, "PIN WPS invalido (8 digitos com checksum)");
        const int idx = find_scan(ssid);
        if (idx < 0) return reject_result(ConnectResult::NETWORK_NOT_FOUND, "rede WPS ausente da varredura");
        if (!rng_.fill_random) return reject_result(ConnectResult::NO_RANDOM, "fonte de aleatoriedade ausente (WPS)");
        if (connected_) disconnect();
        clear_connection_state();
        kstd::strcpy_safe(pending_ssid_, ssid, sizeof(pending_ssid_));
        wps_pbc_ = pbc;
        if (pbc) wps_pin_[0] = 0;
        else kstd::strcpy_safe(wps_pin_, pin8, sizeof(wps_pin_));
        wps_.set_rng(rng_thunk, this);
        wps_mode_ = true;
        conn_deadline_ms_ = now_ms + kWpsTimeoutMs;
        const NetworkInfo& net = scan_[idx];
        if (!associate_thunk(this, net.bssid, net.channel))
            return fail_result(ConnectResult::FAILED, "falha ao enviar autenticacao/associacao WPS");
        conn_state_ = ConnState::ASSOCIATING;
        connect_result_ = ConnectResult::STARTED;
        last_error_[0] = 0;
        return ConnectResult::STARTED;
    }

    // Bloqueia (poll a cada 100 ms) ate CONNECTED/FAILED ou estourar o orcamento. Para o WPS.
    bool wait_connected(uint32_t now_ms, uint32_t budget_ms) { return connect_wait(now_ms, budget_ms); }

    ConnectResult connect_start(const char* ssid, const char* passphrase, bool save,
                                uint32_t now_ms, bool hidden = false) {
        if (!initialized_) return reject_result(ConnectResult::NOT_INITIALIZED, "driver Wi-Fi nao inicializado");
        if (airplane_) return reject_result(ConnectResult::AIRPLANE_MODE, "modo aviao ativo");
        if (!radio_enabled_) return reject_result(ConnectResult::RADIO_OFF, "radio Wi-Fi desligado");
        if (!ssid || !ssid[0] || kstd::strlen(ssid) > 32)
            return reject_result(ConnectResult::NETWORK_NOT_FOUND, "SSID invalido");
        for (const char* p = ssid; *p; ++p) {
            const uint8_t c = static_cast<uint8_t>(*p);
            if (c < 0x20u || c == 0x7Fu)
                return reject_result(ConnectResult::NETWORK_NOT_FOUND, "SSID com byte de controle");
        }
        if (conn_state_ == ConnState::PROBING || conn_state_ == ConnState::ASSOCIATING ||
            conn_state_ == ConnState::HANDSHAKE || conn_state_ == ConnState::DHCP ||
            conn_state_ == ConnState::SAE_EXCHANGE || conn_state_ == ConnState::WPS_EXCHANGE)
            return reject_result(ConnectResult::BUSY, "outra conexao em andamento");
        if (connected_ && kstd::streq(active_ssid_, ssid)) {
            connect_result_ = ConnectResult::ALREADY_CONNECTED;
            return ConnectResult::ALREADY_CONNECTED;
        }
        if (connected_) disconnect(); // troca de rede: desconecta limpo antes

        const int idx = find_scan(ssid);
        const NetworkInfo* net = idx >= 0 ? &scan_[idx] : nullptr;
        if (!net && !hidden)
            return reject_result(ConnectResult::NETWORK_NOT_FOUND,
                               "rede nao encontrada na varredura (use rede oculta para SSID nao anunciado)");
        // Decisao unica de seguranca (snapshot): vale para todo o fluxo ate
        // o fim da conexao; nenhum beacon posterior a muda (anti-TOCTOU).
        const bool is_open = decide_open(ssid, net, passphrase);
        if (!is_open) {
            // A senha vem do argumento; quando o chamador nao passou (ex.: a
            // UI re-conecta uma rede salva cuja senha vive no cofre), ela e
            // revelada do cofre e zerada logo apos a copia para pending_pass_.
            char vault_pass[65]{};
            const char* pass = passphrase;
            if (!pass || !pass[0]) {
                if (vault_ops_.reveal &&
                    vault_ops_.reveal(vault_ops_.ctx, ssid, vault_pass, sizeof(vault_pass)) > 0)
                    pass = vault_pass;
            }
            if (!pass || !pass[0]) {
                secure_zero(vault_pass, sizeof(vault_pass));
                return reject_result(ConnectResult::INVALID_PASSWORD,
                                     (net && net->security == Security::WPA3_SAE) ? "senha necessaria (WPA3-SAE)"
                                                                                  : "senha necessaria (WPA2)");
            }
            const size_t plen = kstd::strlen(pass);
            if (plen < 8 || plen > 63) {
                secure_zero(vault_pass, sizeof(vault_pass));
                return reject_result(ConnectResult::INVALID_PASSWORD, "senha WPA2 deve ter 8..63 caracteres");
            }
            if (!rng_.fill_random) {
                secure_zero(vault_pass, sizeof(vault_pass));
                return reject_result(ConnectResult::NO_RANDOM,
                                   "sem fonte de aleatoriedade para o SNonce (RNG nao ligado)");
            }
            kstd::strcpy_safe(pending_pass_, pass, sizeof(pending_pass_));
            secure_zero(vault_pass, sizeof(vault_pass));
        } else {
            pending_pass_[0] = 0;
        }
        if (!transport_.tx_frame)
            return reject_result(ConnectResult::NO_TRANSPORT,
                               "sem transporte de quadros 802.11 ligado (anel DMA PCIe pendente)");
        kstd::strcpy_safe(pending_ssid_, ssid, sizeof(pending_ssid_));
        pending_save_ = save;
        pending_open_ = is_open;
        pending_hidden_ = hidden;

        if (!net && hidden) {
            // Rede oculta: probe request dirigido; a probe response real
            // (com BSSID) alimenta a varredura e a associacao comeca no poll().
            uint8_t frame[64];
            const size_t flen = build_probe_req_frame(mac_, ssid, frame, sizeof(frame));
            if (flen == 0 || !transport_.tx_frame(transport_.ctx, frame, flen))
                return reject_result(ConnectResult::FAILED, "falha ao enviar probe request");
            conn_state_ = ConnState::PROBING;
            connect_result_ = ConnectResult::STARTED;
            last_error_[0] = 0;
            probe_deadline_ms_ = now_ms + 2000;
            return ConnectResult::STARTED;
        }
        return begin_association(ssid, now_ms, net);
    }

    // Atalho sincrono (shell/testes): inicia e bombeia poll() com relogio
    // simulado ate CONNECTED, FAILED ou 30 s. true = conectado com DHCP.
    // A senha nunca e registrada em log; last_error() explica a falha.
    // O parametro pstore e legado e ignorado (mantido por compatibilidade
    // com os chamadores): a persistencia cifrada e do cofre ligado por
    // set_saved_store(), nao do store direto.
    bool connect(const char* ssid, const char* passphrase, bool save, uint32_t now_ms,
                 persist::SilentPersistStore* /*pstore*/ = nullptr) {
        const ConnectResult r = connect_start(ssid, passphrase, save, now_ms, false);
        if (r == ConnectResult::ALREADY_CONNECTED) return true;
        if (r != ConnectResult::STARTED) return false;
        return connect_wait(now_ms, 30000);
    }

    // Rede oculta (SSID nao anunciado): probe dirigido + associacao.
    bool connect_hidden(const char* ssid, const char* passphrase, bool save, uint32_t now_ms,
                        persist::SilentPersistStore* /*pstore*/ = nullptr) {
        const ConnectResult r = connect_start(ssid, passphrase, save, now_ms, true);
        if (r == ConnectResult::ALREADY_CONNECTED) return true;
        if (r != ConnectResult::STARTED) return false;
        return connect_wait(now_ms, 30000);
    }

    // Reconexao automatica: candidatos na ordem do cofre (quando ligado)
    // e depois os perfis em RAM nao presentes no cofre. A senha de um
    // perfil do cofre vem de reveal() e e zerada logo apos o uso; a de um
    // perfil em RAM vem de saved_[]. Tenta os visiveis na varredura
    // primeiro, depois os demais como rede oculta (probe).
    // Devolve true quando alguma reconexao completou (com DHCP).
    bool reconnect_auto(uint32_t now_ms, persist::SilentPersistStore* /*pstore*/ = nullptr) {
        if (!initialized_ || !radio_enabled_ || airplane_) return false;
        if (connected_) return true;
        if (conn_state_ == ConnState::PROBING || conn_state_ == ConnState::ASSOCIATING ||
            conn_state_ == ConnState::HANDSHAKE || conn_state_ == ConnState::DHCP)
            return false;
        char candidates[16][33]{};
        bool cand_vault[16]{};
        size_t n_cand = 0;
        if (vault_ops_.auto_connect_order) {
            n_cand = vault_ops_.auto_connect_order(vault_ops_.ctx, candidates, 16);
            for (size_t i = 0; i < n_cand; ++i) cand_vault[i] = true;
        }
        for (size_t i = 0; i < MAX_SAVED && n_cand < 16; ++i) {
            if (!saved_[i].used || !saved_[i].auto_connect) continue;
            bool dup = false;
            for (size_t j = 0; j < n_cand; ++j)
                if (kstd::streq(candidates[j], saved_[i].ssid)) { dup = true; break; }
            if (dup) continue;
            kstd::strcpy_safe(candidates[n_cand], saved_[i].ssid, sizeof(candidates[n_cand]));
            cand_vault[n_cand] = false;
            ++n_cand;
        }
        for (int pass = 0; pass < 2; ++pass) {
            for (size_t c = 0; c < n_cand; ++c) {
                const bool visible = find_scan(candidates[c]) >= 0;
                if ((pass == 0) != visible) continue;
                char pass_copy[65]{};
                if (cand_vault[c]) {
                    // Rede do cofre: a senha vem de reveal() e e zerada
                    // logo apos o uso. Se o cofre estiver travado (reveal
                    // devolve 0) e houver um perfil em RAM com senha, usa
                    // o da RAM como fallback em vez de desistir.
                    size_t n = 0;
                    if (vault_ops_.reveal)
                        n = vault_ops_.reveal(vault_ops_.ctx, candidates[c], pass_copy, sizeof(pass_copy));
                    if (n == 0) {
                        const int p = find_saved(candidates[c]);
                        if (p >= 0) kstd::strcpy_safe(pass_copy, saved_[p].passphrase, sizeof(pass_copy));
                    }
                } else {
                    const int p = find_saved(candidates[c]);
                    if (p < 0) continue;
                    kstd::strcpy_safe(pass_copy, saved_[p].passphrase, sizeof(pass_copy));
                }
                const ConnectResult r = connect_start(candidates[c], pass_copy, false, now_ms, !visible);
                secure_zero(pass_copy, sizeof(pass_copy));
                if (r == ConnectResult::ALREADY_CONNECTED) return true;
                if (r != ConnectResult::STARTED) continue;
                if (connect_wait(now_ms, 10000)) return true;
            }
        }
        return false;
    }

    // v4.5 UI: versao NAO bloqueante de reconnect_auto() para o laco da UI
    // (como Windows/macOS: ao ver uma rede conhecida, conecta sozinho).
    // So redes VISIVEIS na varredura com auto_connect ligado; inicia o fluxo
    // e devolve STARTED — quem chama acompanha com poll()/connect_state().
    // Mesma ordem de candidatos do reconnect_auto() (cofre, depois RAM).
    ConnectResult reconnect_auto_start(uint32_t now_ms, char* ssid_out = nullptr, size_t ssid_cap = 0,
                                       const char* skip_ssid = nullptr) {
        if (!initialized_ || !radio_enabled_ || airplane_) return ConnectResult::NONE;
        if (connected_) return ConnectResult::ALREADY_CONNECTED;
        if (conn_state_ == ConnState::PROBING || conn_state_ == ConnState::ASSOCIATING ||
            conn_state_ == ConnState::HANDSHAKE || conn_state_ == ConnState::DHCP)
            return ConnectResult::BUSY;
        char candidates[16][33]{};
        bool cand_vault[16]{};
        size_t n_cand = 0;
        if (vault_ops_.auto_connect_order) {
            n_cand = vault_ops_.auto_connect_order(vault_ops_.ctx, candidates, 16);
            for (size_t i = 0; i < n_cand; ++i) cand_vault[i] = true;
        }
        for (size_t i = 0; i < MAX_SAVED && n_cand < 16; ++i) {
            if (!saved_[i].used || !saved_[i].auto_connect) continue;
            bool dup = false;
            for (size_t j = 0; j < n_cand; ++j)
                if (kstd::streq(candidates[j], saved_[i].ssid)) { dup = true; break; }
            if (dup) continue;
            kstd::strcpy_safe(candidates[n_cand], saved_[i].ssid, sizeof(candidates[n_cand]));
            ++n_cand;
        }
        for (size_t c = 0; c < n_cand; ++c) {
            if (find_scan(candidates[c]) < 0) continue;
            if (skip_ssid && skip_ssid[0] && kstd::streq(skip_ssid, candidates[c])) continue;  // desconectada pelo usuario
            const int p = find_saved(candidates[c]);
            if (p >= 0 && !saved_[p].auto_connect) continue;   // usuario desligou "conectar automaticamente"
            char pass_copy[65]{};
            size_t n = 0;
            if (cand_vault[c] && vault_ops_.reveal) n = vault_ops_.reveal(vault_ops_.ctx, candidates[c], pass_copy, sizeof(pass_copy));
            if (n == 0 && p >= 0) kstd::strcpy_safe(pass_copy, saved_[p].passphrase, sizeof(pass_copy));
            const ConnectResult r = connect_start(candidates[c], pass_copy, false, now_ms, false);
            secure_zero(pass_copy, sizeof(pass_copy));
            if (r == ConnectResult::STARTED || r == ConnectResult::ALREADY_CONNECTED) {
                if (ssid_out && ssid_cap) kstd::strcpy_safe(ssid_out, candidates[c], ssid_cap);
                return r;
            }
        }
        return ConnectResult::NETWORK_NOT_FOUND;
    }

    // Liga/desliga "conectar automaticamente" no perfil em RAM (o cofre tem
    // o seu set_auto_connect; a UI chama os dois).
    bool set_auto_connect(const char* ssid, bool on) {
        const int p = find_saved(ssid);
        if (p < 0) return false;
        saved_[p].auto_connect = on;
        return true;
    }

    // Bombeia o transporte de RX e avanca a maquina de conexao/DHCP.
    // Deve ser chamado pelo laco principal com o relogio real (ms).
    ConnState poll(uint32_t now_ms) {
        if (!initialized_) return ConnState::IDLE;
        pump_rx_frames();
        if (scanning_ && now_ms - scan_started_ms_ > 10000) scanning_ = false;
        switch (conn_state_) {
            case ConnState::IDLE:
            case ConnState::FAILED:
                break;
            case ConnState::PROBING: {
                const int idx = find_scan(pending_ssid_);
                if (idx >= 0) {
                    const NetworkInfo* net = &scan_[idx];
                    // A resposta do probe diz WPA2 e nao ha senha nem perfil
                    // salvo: conectar em claro seria errado (o snapshot de
                    // connect_start ja teria recusado com senha).
                    if (net->security == Security::WPA2_PSK && pending_open_) {
                        fail_now(ConnectResult::INVALID_PASSWORD,
                                 "rede WPA2 exige senha (nenhuma senha informada)");
                        return ConnState::FAILED;
                    }
                    return begin_association_state(pending_ssid_, now_ms, net);
                }
                if (now_ms > probe_deadline_ms_) {
                    fail_now(ConnectResult::NETWORK_NOT_FOUND, "rede oculta nao respondeu ao probe request");
                    return ConnState::FAILED;
                }
                break;
            }
            case ConnState::SAE_EXCHANGE: {
                if (sae_rx_bad_) {
                    if (sae_confirm_sent_)
                        fail_now(ConnectResult::WRONG_PASSWORD,
                                 "AP rejeitou o confirm SAE: senha incorreta e a causa mais provavel");
                    else
                        fail_now(ConnectResult::AP_REFUSED, "AP recusou o commit SAE");
                    return ConnState::FAILED;
                }
                if (sae_have_commit_ && !sae_confirm_sent_) {
                    if (!sae_.process_peer_commit(sae_rx_scalar_, sae_rx_elem_)) {
                        fail_now(ConnectResult::HANDSHAKE_FAILED,
                                 "commit SAE do AP invalido (escalar ou ponto fora da curva)");
                        return ConnState::FAILED;
                    }
                    const uint16_t sc = sae_.next_send_confirm();
                    uint8_t conf[32];
                    if (!sae_.make_confirm(sc, conf)) {
                        fail_now(ConnectResult::HANDSHAKE_FAILED, "sessao SAE nao pronta para o confirm");
                        return ConnState::FAILED;
                    }
                    uint8_t body[34];
                    body[0] = static_cast<uint8_t>(sc & 0xFF);
                    body[1] = static_cast<uint8_t>(sc >> 8);
                    memcpy(body + 2, conf, 32);
                    uint8_t frame[128];
                    const size_t n = ath9khtc::build_sae_auth_frame(mac_, assoc_bssid_, 2, body, sizeof(body),
                                                                    frame, sizeof(frame));
                    secure_zero(conf, sizeof(conf));
                    if (n == 0 || !transport_.tx_frame(transport_.ctx, frame, n)) {
                        fail_now(ConnectResult::FAILED, "falha ao enviar o confirm SAE");
                        return ConnState::FAILED;
                    }
                    sae_confirm_sent_ = true;
                    break;
                }
                if (sae_have_confirm_) {
                    if (!sae_.verify_peer_confirm(sae_rx_sc_, sae_rx_conf_)) {
                        fail_now(ConnectResult::WRONG_PASSWORD,
                                 "confirm SAE do AP nao confere: senha incorreta ou AP sem a senha");
                        return ConnState::FAILED;
                    }
                    memcpy(sae_pmk_, sae_.pmk(), 32);
                    if (begin_sae_association(now_ms) != ConnectResult::STARTED) {
                        fail_now(ConnectResult::FAILED, assoc_.last_error());
                        return ConnState::FAILED;
                    }
                    break;
                }
                if (now_ms > conn_deadline_ms_) {
                    fail_now(ConnectResult::TIMEOUT, "SAE sem resposta do AP no prazo");
                    return ConnState::FAILED;
                }
                break;
            }
            case ConnState::WPS_EXCHANGE: {
                if (!step_wps(now_ms)) return ConnState::FAILED;
                break;
            }
            case ConnState::ASSOCIATING: {
                if (assoc_refused_) {
                    fail_now(ConnectResult::AP_REFUSED, "AP recusou autenticacao/associacao");
                    return ConnState::FAILED;
                }
                if (assoc_confirmed_) {
                    if (wps_mode_) {   // WPS: sem DHCP; segue a troca EAP-WSC
                        conn_state_ = ConnState::WPS_EXCHANGE;
                        conn_deadline_ms_ = now_ms + kWpsTimeoutMs;
                        break;
                    }
                    link_up_ = true;
                    start_dhcp(now_ms);
                    break;
                }
                if (now_ms > conn_deadline_ms_) {
                    fail_now(ConnectResult::TIMEOUT, "AP nao respondeu a associacao no prazo");
                    return ConnState::FAILED;
                }
                break;
            }
            case ConnState::HANDSHAKE: {
                if (rekeying_) {
                    // Re-fazer o 4-Way (rekey de GTK/PTK): sem DHCP e sem
                    // falhar a conexao — se o rekey nao completar, as
                    // chaves antigas continuam valendo (salvo PN esgotado,
                    // que desconecta para nao reutilizar o nonce CCMP).
                    if (now_ms > rekey_deadline_ms_) { abort_rekey(); break; }
                    if (assoc_.state() == wifiassoc::AssocState::FAILED) { abort_rekey(); break; }
                    if (assoc_.state() == wifiassoc::AssocState::CONNECTED) {
                        install_handshake_keys();
                        finish_rekey();
                        break;
                    }
                    if (!assoc_.pump_handshake()) { abort_rekey(); break; }
                    if (assoc_.state() == wifiassoc::AssocState::CONNECTED) {
                        install_handshake_keys();
                        finish_rekey();
                    }
                    break;
                }
                if (assoc_refused_) {
                    fail_now(ConnectResult::AP_REFUSED, "AP recusou autenticacao/associacao");
                    return ConnState::FAILED;
                }
                if (assoc_.state() == wifiassoc::AssocState::FAILED) {
                    if (m2_sent_) {
                        fail_now(ConnectResult::WRONG_PASSWORD,
                                 "handshake WPA2 recusado na Msg 3 (MIC/GTK) — senha incorreta e a causa mais provavel");
                    } else {
                        fail_now(ConnectResult::HANDSHAKE_FAILED, assoc_.last_error());
                    }
                    return ConnState::FAILED;
                }
                if (assoc_.state() == wifiassoc::AssocState::CONNECTED) {
                    install_handshake_keys();
                    eapol_n_ = 0; // EAPOLs obsoletas do handshake nao viram rekey
                    link_up_ = true;
                    start_dhcp(now_ms);
                    break;
                }
                if (!assoc_.pump_handshake()) {
                    if (m2_sent_) {
                        fail_now(ConnectResult::WRONG_PASSWORD,
                                 "handshake WPA2 recusado na Msg 3 (MIC/GTK) — senha incorreta e a causa mais provavel");
                    } else {
                        fail_now(ConnectResult::HANDSHAKE_FAILED, assoc_.last_error());
                    }
                    return ConnState::FAILED;
                }
                // Msg 2 enviada e nenhuma Msg 3: um AP real descarta a Msg 2
                // com MIC invalido e nao responde — senha incorreta e a causa
                // mais provavel (o prazo geral de 30 s continua valendo p/
                // a Msg 1 nunca chegar).
                if (m2_sent_) {
                    if (m2_sent_ms_ == 0) m2_sent_ms_ = now_ms;
                    else if (now_ms > m2_sent_ms_ + 5000) {
                        fail_now(ConnectResult::WRONG_PASSWORD,
                                 "AP nao respondeu apos a Msg 2 (senha incorreta e a causa mais provavel)");
                        return ConnState::FAILED;
                    }
                }
                if (now_ms > conn_deadline_ms_) {
                    fail_now(ConnectResult::TIMEOUT, "handshake WPA2 sem resposta do AP no prazo");
                    return ConnState::FAILED;
                }
                break;
            }
            case ConnState::DHCP: {
                if (dhcp_poll(now_ms)) break; // dhcp_finish() ja mudou o estado
                if (conn_state_ == ConnState::FAILED) return ConnState::FAILED;
                break;
            }
            case ConnState::CONNECTED: {
                // Rekey: o AP rodou a GTK (falhas de MIC em grupo), o PN
                // CCMP se aproximou do wrap, ou o AP enviou uma M1 nova
                // (EAPOL do BSSID associado). Sem rekey, o trafego de
                // grupo morre quando a GTK roda. Os quadros recebidos
                // ficam na fila do Nic para a pilha ligada a ele (a
                // renovacao da concessao DHCP pertence a essa pilha).
                if (has_ptk_ && (group_rekey_needed_ || pn_exhausted_ || eapol_n_ > 0)) {
                    if (!start_rekey(now_ms)) {
                        group_rekey_needed_ = false;
                        eapol_n_ = 0;
                        if (pn_exhausted_) {
                            disconnect();
                            connect_result_ = ConnectResult::FAILED;
                            kstd::strcpy_safe(last_error_,
                                              "PN CCMP esgotado e sem RNG/PMK para rekey; desconectado",
                                              sizeof(last_error_));
                            conn_state_ = ConnState::FAILED;
                            return ConnState::FAILED;
                        }
                    }
                }
                break;
            }
        }
        return conn_state_;
    }

    void disconnect() {
        if ((assoc_confirmed_ || connected_) && assoc_bssid_set_ && transport_.tx_frame) {
            uint8_t frame[26];
            const size_t n = build_deauth_frame(mac_, assoc_bssid_, frame, sizeof(frame));
            if (n) transport_.tx_frame(transport_.ctx, frame, n);
        }
        clear_connection_state();
    }

    bool forget_network(const char* ssid, uint32_t now_ms, persist::SilentPersistStore* pstore = nullptr) {
        if (!ssid || !ssid[0]) return false;
        const int p = find_saved(ssid);
        const bool in_vault = (p >= 0 && saved_[p].in_vault) || saved_in_vault(ssid);
        if (p < 0 && !in_vault) return false;
        if (connected_ && kstd::streq(active_ssid_, ssid)) disconnect();
        if (p >= 0) {
            secure_zero(saved_[p].passphrase, sizeof(saved_[p].passphrase));
            saved_[p] = SavedProfile{};
        }
        if (in_vault && vault_ops_.forget) vault_ops_.forget(vault_ops_.ctx, ssid, now_ms);
        if (pstore && pstore->is_mounted_rw()) {
            char key[64] = "wifi.";
            kstd::strcat_safe(key, ssid, sizeof(key));
            pstore->remove_silent(key, now_ms);
        }
        // v4.8: a lista de varredura guarda `saved` por beacon; sem isto a rede esquecida continuava "salva" ate o proximo beacon/rescan
        // e tocar nela tentava conectar com senha vazia em vez de abrir o dialogo de senha (achado pela a11y: "Gerar PIN" sem dialogo).
        for (size_t i = 0; i < scan_count_; ++i)
            if (kstd::streq(scan_[i].ssid, ssid)) scan_[i].saved = false;
        return true;
    }

    bool connected() const { return connected_; }
    const char* active_ssid() const { return active_ssid_; }
    size_t scan_count() const { return scan_count_; }
    const NetworkInfo* scan_list() const { return scan_; }
    size_t saved_count() const {
        size_t c = 0u;
        for (size_t i = 0; i < MAX_SAVED; ++i) if (saved_[i].used) ++c;
        return c;
    }
    const SavedProfile* saved_list() const { return saved_; }
    uint16_t device_id() const { return device_id_; }
    uint16_t subsys_vendor() const { return subsys_vendor_; }
    uint16_t subsys_device() const { return subsys_device_; }
    uint8_t  rev_id() const { return rev_id_; }
    const uint8_t* mac() const override { return mac_; }

    // ---- estado da conexao / diagnostico ----
    ConnState connect_state() const { return conn_state_; }
    ConnectResult connect_result() const { return connect_result_; }
    const char* last_error() const { return last_error_; }
    uint32_t ip() const { return ip_; }
    uint32_t netmask() const { return mask_; }
    uint32_t gateway() const { return gw_; }
    uint32_t dns_server() const { return dns_; }
    uint64_t rx_frames() const { return rx_frames_; }
    uint64_t rx_dropped() const { return rx_dropped_; }
    // EAPOL em claro descartado por origem/estado errado (defesa P0-1/P1-2).
    uint64_t eapol_junk() const { return eapol_junk_; }
    // EAPOL invalido descartado pelo Associator sem falhar o handshake.
    uint32_t assoc_eapol_junk_for_test() const { return assoc_.eapol_junk(); }
    uint64_t group_mic_failures() const { return group_mic_failures_; }
    uint64_t rekey_count() const { return rekey_count_; }
    uint32_t dhcp_xid_for_test() const { return dhcp_xid_; }
    uint64_t tx_pn_ptk_for_test() const { return tx_pn_ptk_; }
    uint64_t tx_pn_gtk_for_test() const { return tx_pn_gtk_; }
    // So para testes: posiciona os PNs de TX proximos do limite de rekey.
    void set_tx_pn_for_test(uint64_t ptk, uint64_t gtk) {
        tx_pn_ptk_ = ptk;
        tx_pn_gtk_ = gtk;
    }
    // Prova de teste: PMK/PTK/GTK do Associator zeradas (nenhum segredo
    // retido apos falha ou desconexao).
    bool assoc_secrets_zeroed_for_test() const { return assoc_.secrets_zeroed_for_test(); }

    // ---- net::Nic (a pilha DHCP/DNS/TCP usa o driver como placa) ----
    const char* name() const override { return "Wi-Fi QCA9565"; }
    bool link_up() const override { return link_up_; }
    uint32_t speed_mbps() const override { return 72u; } // 802.11n 1x1, 20 MHz
    bool send(const uint8_t* frame, size_t len) override { return send_ethernet_frame(frame, len); }
    size_t recv(uint8_t* out, size_t max_len) override { return recv_ethernet_frame(out, max_len); }

private:
    static void copy_bytes(uint8_t* dst, const uint8_t* src, size_t n) {
        for (size_t i = 0; i < n; ++i) dst[i] = src[i];
    }

    int find_saved(const char* ssid) const {
        if (!ssid) return -1;
        for (size_t i = 0; i < MAX_SAVED; ++i) {
            if (saved_[i].used && kstd::streq(saved_[i].ssid, ssid)) return static_cast<int>(i);
        }
        return -1;
    }

    int find_scan(const char* ssid) const {
        if (!ssid) return -1;
        for (size_t i = 0; i < scan_count_; ++i) {
            if (kstd::streq(scan_[i].ssid, ssid)) return static_cast<int>(i);
        }
        return -1;
    }

    int find_scan_by_bssid(const uint8_t bssid[6]) const {
        if (!bssid) return -1;
        for (size_t i = 0; i < scan_count_; ++i) {
            if (memcmp(scan_[i].bssid, bssid, 6) == 0) return static_cast<int>(i);
        }
        return -1;
    }

    // Decisao unica de seguranca para a conexao (snapshot anti-TOCTOU e
    // anti-downgrade): o perfil salvo (RAM ou cofre) e autoritativo e nunca
    // pode ser rebaixado por beacon — um beacon falsificado sem RSN IE nao
    // transforma uma rede WPA2 salva em rede aberta; sem perfil salvo vale
    // a classificacao do beacon; sem beacon (rede oculta) vale a presenca
    // de senha. begin_association() usa o snapshot (pending_open_), nunca
    // re-le a varredura.
    bool decide_open(const char* ssid, const NetworkInfo* net, const char* passphrase) const {
        const int p = find_saved(ssid);
        if (p >= 0) return saved_[p].security == Security::OPEN;
        if (vault_ops_.security_of) {
            const int sec = vault_ops_.security_of(vault_ops_.ctx, ssid);
            if (sec >= 0) return sec == 0;
        }
        if (net) return net->security == Security::OPEN;
        return !passphrase || !passphrase[0];
    }

    // ---- quadros 802.11 (construcao) ----
    static size_t build_probe_req_frame(const uint8_t sta[6], const char* ssid,
                                        uint8_t* out, size_t cap) {
        const size_t slen = ssid ? kstd::strlen(ssid) : 0;
        if (slen > 32 || !out || cap < 30 + slen) return 0;
        out[0] = 0x40; out[1] = 0x00; // mgmt, subtype 4 (probe request)
        out[2] = 0x00; out[3] = 0x00;
        memset(out + 4, 0xFF, 6);     // addr1 = broadcast
        memcpy(out + 10, sta, 6);     // addr2 = STA
        memset(out + 16, 0xFF, 6);    // addr3 = broadcast
        out[22] = 0x00; out[23] = 0x00;
        size_t o = 24;
        out[o++] = 0x00; out[o++] = static_cast<uint8_t>(slen); // SSID IE
        if (slen) { memcpy(out + o, ssid, slen); o += slen; }
        out[o++] = 0x01; out[o++] = 0x01; out[o++] = 0x82; // rates: 1 Mbps
        return o;
    }

    static size_t build_deauth_frame(const uint8_t sta[6], const uint8_t bssid[6],
                                     uint8_t* out, size_t cap) {
        if (!out || cap < 26) return 0;
        out[0] = 0xC0; out[1] = 0x00; // mgmt, subtype 12 (deauthentication)
        out[2] = 0x00; out[3] = 0x00;
        memcpy(out + 4, bssid, 6);
        memcpy(out + 10, sta, 6);
        memcpy(out + 16, bssid, 6);
        out[22] = 0x00; out[23] = 0x00;
        out[24] = 0x03; out[25] = 0x00; // reason 3: station leaving
        return 26;
    }

    // Quadro de dados 802.11 ToDS (STA -> AP) + LLC/SNAP, sem criptografia.
    static size_t build_data_frame(const uint8_t sta[6], const uint8_t bssid[6],
                                   const uint8_t dst[6], uint16_t ethertype,
                                   const uint8_t* payload, size_t plen,
                                   uint8_t* out, size_t cap) {
        if (!out || cap < 32 + plen) return 0;
        out[0] = 0x08; out[1] = 0x01; // data, ToDS=1
        out[2] = 0x00; out[3] = 0x00;
        memcpy(out + 4, bssid, 6);    // addr1 RA = BSSID
        memcpy(out + 10, sta, 6);     // addr2 TA = STA
        memcpy(out + 16, dst, 6);     // addr3 DA = destino Ethernet
        out[22] = 0x00; out[23] = 0x00;
        static const uint8_t kLlcSnap[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
        memcpy(out + 24, kLlcSnap, 6);
        out[30] = static_cast<uint8_t>(ethertype >> 8);
        out[31] = static_cast<uint8_t>(ethertype & 0xFFu);
        if (plen && payload) memcpy(out + 32, payload, plen);
        return 32 + plen;
    }

    // Le os AKMs do RSN IE (00-0F-AC:02 = PSK, :08 = SAE). Sem RSN IE ou
    // sem AKM legivel, os dois ficam false (o chamador trata como WPA2).
    static void parse_rsn_akm(const uint8_t* f, size_t n, bool& has_psk, bool& has_sae) {
        has_psk = false; has_sae = false;
        if (!f || n < 38) return;
        size_t i = 36; // apos cabecalho (24) + fixos (12)
        while (i + 2 <= n) {
            const uint8_t id = f[i], len = f[i + 1];
            if (i + 2 + len > n) break;
            if (id == 48 && len >= 10) {
                const uint8_t* v = f + i + 2;
                const uint16_t pcnt = static_cast<uint16_t>(v[6] | (v[7] << 8));
                size_t off = 8 + static_cast<size_t>(pcnt) * 4;
                if (off + 2 > len) return;
                const uint16_t acnt = static_cast<uint16_t>(v[off] | (v[off + 1] << 8));
                off += 2;
                for (uint16_t k = 0; k < acnt; ++k) {
                    if (off + 4 > len) return;
                    if (v[off] == 0x00 && v[off + 1] == 0x0F && v[off + 2] == 0xAC) {
                        if (v[off + 3] == 0x02) has_psk = true;
                        if (v[off + 3] == 0x08) has_sae = true;
                    }
                    off += 4;
                }
                return;
            }
            i += 2 + len;
        }
    }

    void ingest_beacon(const wifiassoc::Network& net, const uint8_t* raw, size_t raw_len,
                       int8_t rssi_dbm) {
        // SSID vazio ou com NUL/controle no IE: rejeitado (o parse trunca em
        // NUL e colidiria na selecao por streq). Beacon de rede oculta (SSID
        // vazio) nao entra na varredura — a rede oculta entra pela probe
        // response, que traz o SSID.
        if (!net.ssid[0] || !ssid_ie_valid(raw, raw_len)) return;
        NetworkInfo info{};
        kstd::strcpy_safe(info.ssid, net.ssid, sizeof(info.ssid));
        copy_bytes(info.bssid, net.bssid, 6);
        info.rssi_dbm = (rssi_dbm < 0) ? rssi_dbm : -100;
        info.channel = net.channel;
        info.rsn = net.rsn;
        info.wpa = net.wpa;
        bool has_psk = false, has_sae = false;
        parse_rsn_akm(raw, raw_len, has_psk, has_sae);
        if (net.rsn && has_sae && !has_psk) info.security = Security::WPA3_SAE;
        else if (net.rsn || net.wpa) info.security = Security::WPA2_PSK;
        else info.security = Security::OPEN;
        // Um beacon nunca rebaixa a seguranca de uma rede conhecida: vale a
        // classificacao mais forte ja vista (e a do perfil salvo, quando ha).
        // Um evil twin sem RSN IE nao transforma uma rede WPA2 em aberta.
        const int saved = find_saved(info.ssid);
        if (saved >= 0 && saved_[saved].security == Security::WPA2_PSK &&
            info.security == Security::OPEN)
            info.security = Security::WPA2_PSK;
        else if (vault_ops_.security_of) {
            const int sec = vault_ops_.security_of(vault_ops_.ctx, info.ssid);
            if (sec == 1 && info.security == Security::OPEN) info.security = Security::WPA2_PSK;
        }
        // A seguranca final (pos anti-downgrade) manda nos flags rsn/wpa:
        // o Associator decide o handshake por eles (n.rsn || n.wpa), nao
        // por `security`. Sem isso um beacon OPEN falsificado zeraria os
        // flags e o handshake WPA2 seria pulado (a rede viraria "aberta"
        // no Associator embora `security` dissesse WPA2_PSK).
        if ((info.security == Security::WPA2_PSK || info.security == Security::WPA3_SAE) &&
            !info.rsn && !info.wpa)
            info.rsn = true;
        const int idx = find_scan_by_bssid(info.bssid);
        if (idx >= 0) {
            const bool was_connected = scan_[idx].connected;
            // Nunca rebaixa a entrada existente por beacon (ver acima).
            if (static_cast<int>(scan_[idx].security) > static_cast<int>(info.security))
                info.security = scan_[idx].security;
            info.connected = was_connected;
            info.saved = find_saved(info.ssid) >= 0;
            scan_[idx] = info;
            return;
        }
        if (scan_count_ >= MAX_SCAN) return;
        info.saved = find_saved(info.ssid) >= 0;
        scan_[scan_count_++] = info;
    }

    // Valida o IE do SSID no beacon cru: 1..32 bytes, sem NUL nem bytes de
    // controle. O parse (ath9khtc) aceita SSID vazio e trunca em NUL; aqui
    // o driver recusa antes de expor/selecionar.
    static bool ssid_ie_valid(const uint8_t* f, size_t n) {
        if (!f || n < 38) return false;
        size_t i = 36; // apos cabecalho (24) + fixos (12)
        while (i + 2 <= n) {
            const uint8_t id = f[i], len = f[i + 1];
            if (i + 2 + len > n) return false;
            if (id == 0) {
                if (len < 1 || len > 32) return false;
                for (uint8_t k = 0; k < len; ++k) {
                    const uint8_t c = f[i + 2 + k];
                    if (c < 0x20u || c == 0x7Fu) return false;
                }
                return true;
            }
            i += 2 + len;
        }
        return false;
    }

    bool on_mgmt_frame(const uint8_t* f, size_t n, int8_t rssi_dbm) {
        const uint8_t subtype = static_cast<uint8_t>((f[0] >> 4) & 0x0F);
        if (subtype == 8 || subtype == 5) { // beacon / probe response
            wifiassoc::Network net{};
            if (!ath9khtc::parse_mgmt_frame(f, n, net)) return false;
            ingest_beacon(net, f, n, rssi_dbm);
            return true;
        }
        if (subtype == 11 && conn_state_ == ConnState::SAE_EXCHANGE) return on_sae_auth_frame(f, n);
        if ((subtype == 11 || subtype == 1) &&
            (conn_state_ == ConnState::ASSOCIATING || conn_state_ == ConnState::HANDSHAKE)) {
            if (memcmp(f + 4, mac_, 6) != 0) return false; // resposta para outra estacao
            const size_t status_off = (subtype == 11) ? 28 : 26;
            if (n < status_off + 2) return false;
            const uint16_t status = static_cast<uint16_t>(f[status_off] | (f[status_off + 1] << 8));
            if (status != 0) { assoc_refused_ = true; return true; }
            if (subtype == 1) {
                assoc_confirmed_ = true;
                copy_bytes(assoc_bssid_, f + 10, 6);
                assoc_bssid_set_ = true;
            }
            return true;
        }
        if (subtype == 12 || subtype == 10) { // deauthentication / disassociation
            if (n < 26) return false;
            if (memcmp(f + 4, mac_, 6) != 0) return false; // nao e para nos
            // So o BSSID associado pode nos expulsar; deauth de outro BSSID
            // (forjado) e ignorado — sem ele, qualquer estacao nos
            // desconectaria.
            if (assoc_bssid_set_ && memcmp(f + 10, assoc_bssid_, 6) != 0) return false;
            if (!assoc_bssid_set_ || conn_state_ == ConnState::IDLE) return true;
            remote_disconnect(); // expulsao legitima: sem deauth de volta
            connect_result_ = ConnectResult::AP_REFUSED;
            kstd::strcpy_safe(last_error_, "AP expulsou a estacao (deauth/disassoc)",
                              sizeof(last_error_));
            return true;
        }
        return false;
    }

    bool on_plain_data_frame(const uint8_t* f, size_t n) {
        // EAPOL em claro: so durante o handshake (ou rekey) e so do BSSID
        // associado — e so quando ha PTK instalada (rekey) ou handshake em
        // andamento. Qualquer outro EAPOL em claro e lixo (contador, sem
        // falhar o handshake): um quadro forjado nao pode matar a
        // autenticacao nem injetar EAPOL na fila.
        const uint8_t* eapol = nullptr;
        size_t elen = 0;
        if (ath9khtc::parse_eapol_data_frame(f, n, &eapol, &elen)) {
            if (wps_mode_ && (conn_state_ == ConnState::WPS_EXCHANGE || conn_state_ == ConnState::ASSOCIATING)) {
                // WPS: so EAP-Packet do BSSID associado, na fila do WPS (nunca na do 4-Way).
                if (!assoc_bssid_set_ || memcmp(f + 10, assoc_bssid_, 6) != 0 || elen < 4 ||
                    elen > kWpsFrameMax || eapol[1] != wpseap::kEapolEapPacket) {
                    ++eapol_junk_;
                    return false;
                }
                if (wps_n_ < 2) {
                    memcpy(wps_queue_[wps_n_], eapol, elen);
                    wps_lens_[wps_n_] = elen;
                    ++wps_n_;
                    return true;
                }
                ++eapol_junk_;
                return false;
            }
            const bool rekey_eapol = conn_state_ == ConnState::CONNECTED && has_ptk_;
            if ((conn_state_ != ConnState::HANDSHAKE && !rekey_eapol) || !assoc_bssid_set_ ||
                memcmp(f + 10, assoc_bssid_, 6) != 0) {
                ++eapol_junk_;
                return false;
            }
            if (eapol_n_ < 4 && elen <= 512) {
                memcpy(eapol_queue_[eapol_n_], eapol, elen);
                eapol_lens_[eapol_n_] = elen;
                ++eapol_n_;
                return true;
            }
            ++eapol_junk_; // fila cheia: descarta (o AP retransmite)
            return false;
        }
        // Dados Ethernet em claro: so em rede aberta, so do BSSID associado
        // e so depois de associado. Numa rede WPA2 (PTK/GTK instalada ou
        // handshake em andamento) o quadro em claro e recusado: o CCMP nao
        // e opcional no RX — sem isso, qualquer estacao injeta ARP/DHCP
        // forjado sem conhecer a senha.
        if (has_ptk_ || has_gtk_ || !pending_open_) { ++rx_dropped_; return false; }
        if (conn_state_ != ConnState::ASSOCIATING && conn_state_ != ConnState::DHCP &&
            conn_state_ != ConnState::CONNECTED) {
            ++rx_dropped_;
            return false;
        }
        if (!assoc_bssid_set_ || memcmp(f + 10, assoc_bssid_, 6) != 0) {
            ++rx_dropped_;
            return false;
        }
        if ((f[1] & 0x02u) == 0 || n < 32) return false;
        static const uint8_t kLlcSnap6[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
        if (memcmp(f + 24, kLlcSnap6, 6) != 0) return false;
        const uint16_t ethertype = static_cast<uint16_t>((f[30] << 8) | f[31]);
        return queue_ethernet(f + 4, f + 16, ethertype, f + 32, n - 32, false, f + 10);
    }

    bool on_ccmp_data_frame(const uint8_t* f, size_t n) {
        if (n < 24 + 8 + 8 + 8) return false; // hdr + CCMP hdr + SNAP + MIC
        if ((f[30] & 0x20u) == 0 || (f[30] & 0xC0u) != 0) return false; // ExtIV obrigatorio
        uint64_t pn = 0;
        for (int i = 0; i < 6; ++i) pn |= static_cast<uint64_t>(f[24 + i]) << (8 * i);
        // Grupo (multicast/broadcast) usa a GTK; unicast usa a TK da PTK.
        const bool group = (f[4] & 0x01u) != 0;
        const uint8_t* key = nullptr;
        uint64_t* last_pn = nullptr;
        if (group) {
            if (!has_gtk_) return false;
            key = gtk_;
            last_pn = &rx_pn_gtk_;
        } else {
            if (!has_ptk_) return false;
            key = ptk_tk_;
            last_pn = &rx_pn_ptk_;
        }
        if (pn <= *last_pn) { ++rx_dropped_; return false; } // replay
        uint8_t aad[30];
        size_t aad_len = 0;
        if (!wpa2::Ccmp::build_aad(f, 24, aad, aad_len)) return false;
        uint8_t nonce[13];
        wpa2::Ccmp::build_nonce(0, f + 10, pn, nonce); // A2 = transmissor
        const size_t clen = n - 32;
        uint8_t plain[1600];
        if (clen < 8 || clen - 8 > sizeof(plain)) return false;
        if (!wpa2::Ccmp::open(key, nonce, aad, aad_len, f + 32, clen, plain)) {
            ++rx_dropped_; // MIC invalido: descarta antes da pilha
            if (group) {
                // Falha de MIC em grupo: o AP pode ter rodado a GTK. Duas
                // falhas seguidas disparam o re-fazer do 4-Way (uma so pode
                // ser erro de bit no ar); sem rekey, o trafego de grupo morre.
                ++group_mic_failures_;
                if (group_mic_failures_ >= 2) group_rekey_needed_ = true;
            }
            return false;
        }
        static const uint8_t kLlcSnap6[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
        if (memcmp(plain, kLlcSnap6, 6) != 0) return false;
        const uint16_t ethertype = static_cast<uint16_t>((plain[6] << 8) | plain[7]);
        *last_pn = pn;
        if (group) group_mic_failures_ = 0; // grupo valido: zera o contador
        return queue_ethernet(f + 4, f + 16, ethertype, plain + 8, clen - 8 - 8, true, f + 10);
    }

    // Enfileira um quadro Ethernet decifrado (ou em claro, em rede aberta)
    // para a pilha. `encrypted` diz se veio por CCMP e `tx80211` e o
    // transmissor 802.11 (addr2): o cliente DHCP so aceita resposta do
    // BSSID associado e recusa DHCP em claro numa rede WPA2.
    bool queue_ethernet(const uint8_t dst[6], const uint8_t src[6], uint16_t ethertype,
                        const uint8_t* payload, size_t plen, bool encrypted,
                        const uint8_t tx80211[6]) {
        if (rxq_n_ >= 4 || plen + 14 > 1600) { ++rx_dropped_; return false; }
        ++rx_frames_;
        uint8_t* out = rxq_[rxq_tail_];
        memcpy(out, dst, 6);
        memcpy(out + 6, src, 6);
        out[12] = static_cast<uint8_t>(ethertype >> 8);
        out[13] = static_cast<uint8_t>(ethertype & 0xFFu);
        if (plen) memcpy(out + 14, payload, plen);
        rxq_len_[rxq_tail_] = 14 + plen;
        rxq_enc_[rxq_tail_] = encrypted;
        if (tx80211) memcpy(rxq_tx_[rxq_tail_], tx80211, 6);
        else memset(rxq_tx_[rxq_tail_], 0, 6);
        rxq_tail_ = (rxq_tail_ + 1) & 3;
        ++rxq_n_;
        return true;
    }

    // Envia um quadro Ethernet pela associacao 802.11 (CCMP quando ha
    // chaves; texto claro so em rede aberta). Grupo -> GTK, unicast -> PTK.
    bool send_ethernet_frame(const uint8_t* frame, size_t len) {
        if (!link_up_ || !transport_.tx_frame || !frame || len < 14 || len > 1514) return false;
        if (!assoc_bssid_set_) return false;
        const bool group = (frame[0] & 0x01u) != 0;
        if (!has_ptk_ && !has_gtk_) {
            // Rede aberta: quadro de dados sem criptografia.
            uint8_t out[1600];
            const uint16_t ethertype = static_cast<uint16_t>((frame[12] << 8) | frame[13]);
            const size_t n = build_data_frame(mac_, assoc_bssid_, frame, ethertype,
                                              frame + 14, len - 14, out, sizeof(out));
            if (n == 0) return false;
            return transport_.tx_frame(transport_.ctx, out, n);
        }
        const uint8_t* key = nullptr;
        uint64_t pn = 0;
        uint8_t keyid = 0x20;
        if (group) {
            if (!has_gtk_) return false;
            key = gtk_;
            // PN de 48 bits perto do wrap: nao transmitir (o nonce se
            // repetiria com a mesma chave). O poll() forca o rekey; se o
            // rekey falhar, desconecta em vez de reusar o nonce.
            if (tx_pn_gtk_ >= kPnRekeyAt) { pn_exhausted_ = true; return false; }
            pn = tx_pn_gtk_++;
            keyid = 0x21; // GTK (KeyID 1)
        } else {
            if (!has_ptk_) return false;
            key = ptk_tk_;
            if (tx_pn_ptk_ >= kPnRekeyAt) { pn_exhausted_ = true; return false; }
            pn = tx_pn_ptk_++;
        }
        // 32 bytes (nao 24): Ccmp::build_aad le ate hdr[25] no ramo QoS e o
        // -Warray-bounds do -O2 reclama de um array de 24 na pilha, mesmo
        // com o ramo QoS inalcançavel aqui (subtipo 0, sem QoS).
        uint8_t hdr[32]{};
        hdr[0] = 0x08; hdr[1] = 0x41; // data, ToDS=1, Protected=1
        memcpy(hdr + 4, assoc_bssid_, 6);
        memcpy(hdr + 10, mac_, 6);
        memcpy(hdr + 16, frame, 6); // addr3 = destino Ethernet
        uint8_t plain[1600];
        static const uint8_t kLlcSnap6[6] = {0xAA, 0xAA, 0x03, 0x00, 0x00, 0x00};
        memcpy(plain, kLlcSnap6, 6);
        plain[6] = frame[12]; plain[7] = frame[13];
        const size_t plain_len = 8 + (len - 14);
        memcpy(plain + 8, frame + 14, len - 14);
        uint8_t aad[30];
        size_t aad_len = 0;
        if (!wpa2::Ccmp::build_aad(hdr, 24, aad, aad_len)) return false;
        uint8_t nonce[13];
        wpa2::Ccmp::build_nonce(0, mac_, pn, nonce);
        uint8_t sealed[1610];
        if (!wpa2::Ccmp::seal(key, nonce, aad, aad_len, plain, plain_len, sealed)) return false;
        uint8_t out[1700];
        memcpy(out, hdr, 24);
        for (int i = 0; i < 6; ++i) out[24 + i] = static_cast<uint8_t>(pn >> (8 * i));
        out[30] = keyid; out[31] = 0x00;
        memcpy(out + 32, sealed, plain_len + 8);
        return transport_.tx_frame(transport_.ctx, out, 32 + plain_len + 8);
    }

    size_t recv_ethernet_frame(uint8_t* out, size_t max_len) {
        return recv_ethernet_frame_ex(out, max_len, nullptr, nullptr);
    }

    // Como recv_ethernet_frame, e ainda devolve se o quadro veio cifrado
    // (CCMP) e o transmissor 802.11 (addr2) — usado pelo cliente DHCP.
    size_t recv_ethernet_frame_ex(uint8_t* out, size_t max_len, bool* encrypted_out,
                                  uint8_t tx_out[6]) {
        if (!out || max_len == 0 || rxq_n_ == 0) return 0;
        const size_t n = rxq_len_[rxq_head_];
        if (n > max_len) return 0;
        memcpy(out, rxq_[rxq_head_], n);
        if (encrypted_out) *encrypted_out = rxq_enc_[rxq_head_];
        if (tx_out) memcpy(tx_out, rxq_tx_[rxq_head_], 6);
        rxq_head_ = (rxq_head_ + 1) & 3;
        --rxq_n_;
        return n;
    }

    void pump_rx_frames() {
        if (!transport_.rx_frame || !radio_enabled_) return;
        uint8_t buf[2048];
        for (int i = 0; i < 32; ++i) {
            int8_t rssi = 0;
            const size_t n = transport_.rx_frame(transport_.ctx, buf, sizeof(buf), &rssi);
            if (n == 0) break;
            on_rx_frame(buf, n, rssi);
        }
    }

    // ---- cliente DHCP minimo (RFC 2131) ----
    // Usa as mesmas primitivas net::dhcp::build/parse do Stack. O driver
    // NAO inclui net::Stack de proposito: o Stack instancia crypto::rng()
    // e quebraria o link de TUs que so incluem este driver (hal::entropy
    // / hal::read_ticks). A pilha completa (DNS/TCP) roda na net::Stack
    // global, ligada a este driver como Nic depois do connect().
    enum class DhcpPhase : uint8_t { IDLE = 0, DISCOVER, REQUEST, BOUND };

    void dhcp_start(uint32_t now_ms) {
        dhcp_phase_ = DhcpPhase::DISCOVER;
        dhcp_xid_ = dhcp_new_xid(now_ms);
        dhcp_offer_ = 0;
        dhcp_server_ = 0;
        dhcp_tries_ = 0;
        dhcp_start_ms_ = now_ms;
        dhcp_next_ms_ = now_ms;
        dhcp_deadline_ms_ = now_ms + 15000;
        conn_state_ = ConnState::DHCP;
        dhcp_send_msg(net::dhcp::DISCOVER, 0, 0, now_ms);
        dhcp_next_ms_ = now_ms + 1000;
    }

    void start_dhcp(uint32_t now_ms) { dhcp_start(now_ms); }

    // Identificador de transacao: 4 bytes do RNG quando ligado (nunca de
    // relogio+MAC, que e previsivel e legivel no ar). Sem RNG (rede aberta
    // sem RNG ligado), mistura relogio + MAC — fraco e documentado como
    // tal; nao e segredo, so um identificador de transacao.
    uint32_t dhcp_new_xid(uint32_t now_ms) {
        uint8_t b[4]{};
        if (rng_.fill_random && rng_.fill_random(rng_.ctx, b, sizeof(b))) {
            const uint32_t x = (static_cast<uint32_t>(b[0]) << 24) |
                               (static_cast<uint32_t>(b[1]) << 16) |
                               (static_cast<uint32_t>(b[2]) << 8) | static_cast<uint32_t>(b[3]);
            if (x != 0) return x;
        }
        uint32_t x = 0xC0FFEE00u ^ (now_ms * 2654435761u);
        for (int i = 0; i < 6; ++i) x = (x * 33u) ^ mac_[i];
        return x ? x : 0x12345678u;
    }

    static uint64_t dhcp_backoff(uint8_t tries) {
        uint8_t k = tries ? static_cast<uint8_t>(tries - 1) : 0;
        if (k > 4) k = 4;
        return 1000u << k; // 1, 2, 4, 8, 16 s
    }

    // Ethernet(14) + IPv4(20) + UDP(8) + payload, com checksums corretos.
    static size_t build_udp_ip(uint8_t* out, size_t cap, const uint8_t eth_dst[6],
                               const uint8_t eth_src[6], uint32_t src_ip, uint32_t dst_ip,
                               uint16_t sport, uint16_t dport, const uint8_t* payload, size_t plen) {
        if (!out || cap < 42 + plen) return 0;
        memcpy(out, eth_dst, 6);
        memcpy(out + 6, eth_src, 6);
        out[12] = 0x08; out[13] = 0x00;
        uint8_t* ip = out + 14;
        ip[0] = 0x45; ip[1] = 0;
        net::wr16(ip + 2, static_cast<uint16_t>(20 + 8 + plen));
        net::wr16(ip + 4, 0x0001);
        net::wr16(ip + 6, 0);
        ip[8] = 64; ip[9] = 17;
        net::wr16(ip + 10, 0);
        net::wr32(ip + 12, src_ip);
        net::wr32(ip + 16, dst_ip);
        net::wr16(ip + 10, net::checksum(ip, 20));
        uint8_t* udp = ip + 20;
        net::wr16(udp, sport);
        net::wr16(udp + 2, dport);
        net::wr16(udp + 4, static_cast<uint16_t>(8 + plen));
        net::wr16(udp + 6, 0);
        if (plen) memcpy(udp + 8, payload, plen);
        net::wr16(udp + 6, net::udp_checksum(src_ip, dst_ip, udp, 8 + plen));
        return 42 + plen;
    }

    bool dhcp_send_msg(uint8_t type, uint32_t req_ip, uint32_t server_id, uint32_t now_ms) {
        uint8_t msg[320];
        const uint32_t secs = (now_ms - dhcp_start_ms_) / 1000;
        const uint32_t ciaddr = (dhcp_phase_ == DhcpPhase::BOUND) ? ip_ : 0;
        const size_t mlen = net::dhcp::build(msg, sizeof(msg), type, dhcp_xid_, mac_,
                                             static_cast<uint16_t>(secs > 65535 ? 65535 : secs),
                                             ciaddr, req_ip, server_id, true);
        if (mlen == 0) return false;
        static const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        uint8_t pkt[1500];
        const size_t plen = build_udp_ip(pkt, sizeof(pkt), kBcast, mac_, ciaddr, 0xFFFFFFFFu,
                                         68, 67, msg, mlen);
        if (plen == 0) return false;
        return send_ethernet_frame(pkt, plen);
    }

    bool dhcp_apply(const net::dhcp::Reply& r, uint32_t now_ms) {
        const uint32_t mask = r.has_mask ? r.mask : 0xFFFFFF00u;
        uint32_t m = mask;
        int pfx = 0;
        while (pfx < 32 && (m & 0x80000000u)) { ++pfx; m <<= 1; }
        if (m != 0 || pfx < 8 || pfx > 30) return false;
        ip_ = r.yiaddr;
        mask_ = mask;
        gw_ = (r.router && (r.router & mask) == (r.yiaddr & mask)) ? r.router : 0;
        dns_ = r.dns;
        const uint32_t lease = r.has_lease ? r.lease : 3600;
        dhcp_lease_ms_ = lease * 1000u;
        dhcp_t1_ms_ = now_ms + (r.t1 ? r.t1 * 1000u : lease * 500u);
        dhcp_t2_ms_ = now_ms + (r.t2 ? r.t2 * 1000u : lease * 875u);
        dhcp_expire_ms_ = now_ms + dhcp_lease_ms_;
        return true;
    }

    // Uma resposta DHCP recebida. Devolve true quando mudou a fase.
    // `encrypted` diz se o quadro veio por CCMP e `tx80211` e o transmissor
    // 802.11 (addr2): so aceita resposta do BSSID associado, e recusa DHCP
    // em claro quando a rede e WPA2 (o AP responde cifrado com a GTK) —
    // sem isso, um atacante injeta gateway/DNS forjado sem a senha.
    bool handle_dhcp_reply(const uint8_t* eth, size_t len, uint32_t now_ms, bool encrypted,
                           const uint8_t tx80211[6]) {
        if (len < 14 + 20 + 8 + 240) return false;
        if (assoc_bssid_set_ && tx80211 && memcmp(tx80211, assoc_bssid_, 6) != 0) return false;
        if (!encrypted && has_ptk_) return false;
        if (eth[12] != 0x08 || eth[13] != 0x00) return false; // so IPv4
        const uint8_t* ip = eth + 14;
        if ((ip[0] >> 4) != 4 || ip[9] != 17) return false;   // so UDP
        const size_t ihl = static_cast<size_t>(ip[0] & 0xF) * 4;
        if (ihl < 20 || len < 14 + ihl + 8) return false;
        const uint16_t tot = net::rd16(ip + 2);
        if (tot < ihl + 8 || 14u + tot > len) return false;
        if (net::checksum(ip, ihl) != 0) return false;
        const uint8_t* udp = ip + ihl;
        const size_t ulen = net::rd16(udp + 4);
        if (ulen < 8 || ulen > static_cast<size_t>(tot - ihl)) return false;
        if (!net::udp_checksum_ok(net::rd32(ip + 12), net::rd32(ip + 16), udp, ulen)) return false;
        if (net::rd16(udp) != 67 || net::rd16(udp + 2) != 68) return false;
        net::dhcp::Reply r{};
        if (!net::dhcp::parse(udp + 8, ulen - 8, mac_, r)) return false;
        if (r.xid != dhcp_xid_) return false;
        if (dhcp_phase_ == DhcpPhase::DISCOVER) {
            if (r.type != net::dhcp::OFFER || !r.yiaddr || !r.server_id) return false;
            dhcp_offer_ = r.yiaddr;
            dhcp_server_ = r.server_id;
            dhcp_phase_ = DhcpPhase::REQUEST;
            dhcp_tries_ = 0;
            dhcp_next_ms_ = now_ms + 1000;
            dhcp_send_msg(net::dhcp::REQUEST, dhcp_offer_, dhcp_server_, now_ms);
            return true;
        }
        if (dhcp_phase_ == DhcpPhase::REQUEST) {
            if (r.type == net::dhcp::NAK) {
                dhcp_phase_ = DhcpPhase::DISCOVER;
                dhcp_xid_ = dhcp_new_xid(now_ms);
                dhcp_tries_ = 0;
                dhcp_next_ms_ = now_ms;
                return true;
            }
            if (r.type != net::dhcp::ACK || r.yiaddr != dhcp_offer_) return false;
            if (!dhcp_apply(r, now_ms)) return false;
            dhcp_phase_ = DhcpPhase::BOUND;
            return true;
        }
        return false;
    }

    // Avanca o DHCP: devolve true quando a concessao foi obtida.
    bool dhcp_poll(uint32_t now_ms) {
        uint8_t buf[1600];
        size_t n = 0;
        bool enc = false;
        uint8_t tx[6]{};
        while ((n = recv_ethernet_frame_ex(buf, sizeof(buf), &enc, tx)) != 0) {
            if (handle_dhcp_reply(buf, n, now_ms, enc, tx) &&
                dhcp_phase_ == DhcpPhase::BOUND) {
                dhcp_finish(now_ms);
                return true;
            }
        }
        if (now_ms > dhcp_deadline_ms_) {
            fail_now(ConnectResult::DHCP_TIMEOUT, "DHCP sem resposta do servidor no prazo");
            return false;
        }
        if (now_ms < dhcp_next_ms_) return false;
        if (dhcp_phase_ == DhcpPhase::DISCOVER) {
            if (dhcp_tries_ >= 8) {
                fail_now(ConnectResult::DHCP_TIMEOUT, "DHCP sem resposta do servidor no prazo");
                return false;
            }
            ++dhcp_tries_;
            dhcp_send_msg(net::dhcp::DISCOVER, 0, 0, now_ms);
            dhcp_next_ms_ = now_ms + static_cast<uint32_t>(dhcp_backoff(dhcp_tries_));
            return false;
        }
        if (dhcp_phase_ == DhcpPhase::REQUEST) {
            if (dhcp_tries_ >= 4) { // oferta perdida: recomeca do DISCOVER
                dhcp_phase_ = DhcpPhase::DISCOVER;
                dhcp_xid_ = dhcp_new_xid(now_ms);
                dhcp_tries_ = 0;
                dhcp_next_ms_ = now_ms;
                return false;
            }
            ++dhcp_tries_;
            dhcp_send_msg(net::dhcp::REQUEST, dhcp_offer_, dhcp_server_, now_ms);
            dhcp_next_ms_ = now_ms + static_cast<uint32_t>(dhcp_backoff(dhcp_tries_));
            return false;
        }
        return false;
    }

    void dhcp_finish(uint32_t now_ms) {
        connected_ = true;
        kstd::strcpy_safe(active_ssid_, pending_ssid_, sizeof(active_ssid_));
        const int idx = find_scan(pending_ssid_);
        if (idx >= 0) scan_[idx].connected = true;
        if (pending_save_)
            save_profile(pending_ssid_, pending_pass_,
                         pending_open_ ? Security::OPEN : Security::WPA2_PSK,
                         now_ms, pending_hidden_);
        secure_zero(pending_pass_, sizeof(pending_pass_));
        pending_save_ = false;
        pending_hidden_ = false;
        conn_state_ = ConnState::CONNECTED;
        connect_result_ = pending_open_ ? ConnectResult::OK_OPEN : ConnectResult::OK;
        last_error_[0] = 0;
    }

    bool connect_wait(uint32_t now_ms, uint32_t budget_ms) {
        uint32_t t = now_ms;
        const uint32_t end = now_ms + budget_ms;
        while (t <= end) {
            const ConnState s = poll(t);
            if (s == ConnState::CONNECTED) return true;
            if (s == ConnState::FAILED || s == ConnState::IDLE) return false;
            t += 100;
        }
        fail_now(ConnectResult::TIMEOUT, "tempo esgotado sem concluir a conexao");
        return false;
    }

    // Comeca associacao + handshake com uma rede ja presente na varredura.
    // A decisao de seguranca e o snapshot de connect_start() (pending_open_):
    // um beacon que chega entre connect_start() e aqui NAO muda a decisao
    // (TOCTOU). `net` so e usado para a defesa em profundidade WPA3.
    // ---- WPA3-SAE: auth algoritmo 3 (commit/confirm) antes da associacao; o
    // 4-Way usa o PMK do SAE com AKM 8 e descritor versao 3 (AES-CMAC).
    static bool rng_thunk(void* ctx, uint8_t* out, size_t n) {
        auto* self = static_cast<Qca95xxPcieDriver*>(ctx);
        return self->rng_.fill_random && self->rng_.fill_random(self->rng_.ctx, out, n);
    }
    void sae_reset() {
        sae_.wipe();
        sae_assoc_ = false;
        sae_have_commit_ = false;
        sae_have_confirm_ = false;
        sae_confirm_sent_ = false;
        sae_rx_bad_ = false;
        sae_status_ = 0;
        sae_rx_sc_ = 0;
        secure_zero(sae_rx_scalar_, sizeof(sae_rx_scalar_));
        secure_zero(sae_rx_elem_, sizeof(sae_rx_elem_));
        secure_zero(sae_rx_conf_, sizeof(sae_rx_conf_));
        secure_zero(sae_pmk_, sizeof(sae_pmk_));
    }
    // Envia o commit SAE (seq 1). A senha vem de pending_pass_ (snapshot de connect_start).
    ConnectResult begin_sae(const char* ssid, uint32_t now_ms, const NetworkInfo* net) {
        sae_reset();
        kstd::strcpy_safe(pending_ssid_, ssid, sizeof(pending_ssid_));
        pending_open_ = false;
        assoc_confirmed_ = false;
        assoc_refused_ = false;
        m2_sent_ = false;
        m2_sent_ms_ = 0;
        m4_sent_ = false;
        conn_deadline_ms_ = now_ms + 30000;
        if (!rng_.fill_random)
            return fail_result(ConnectResult::NO_RANDOM, "fonte de aleatoriedade ausente (SAE)");
        if (!sae_.begin(reinterpret_cast<const uint8_t*>(net->ssid), kstd::strlen(net->ssid),
                        reinterpret_cast<const uint8_t*>(pending_pass_), kstd::strlen(pending_pass_),
                        mac_, net->bssid))
            return fail_result(ConnectResult::INVALID_PASSWORD, "senha WPA3 deve ter 8..63 caracteres");
        wpa3::SaeRandSource rs{rng_thunk, this};
        uint8_t cs[32], ce[64];
        if (!sae_.make_commit(rs, cs, ce))
            return fail_result(ConnectResult::NO_RANDOM, "falha ao gerar o commit SAE");
        uint8_t body[2 + 32 + 64];
        body[0] = 19; body[1] = 0;                       // grupo 19 (P-256), LE
        memcpy(body + 2, cs, 32);
        memcpy(body + 34, ce, 64);
        uint8_t frame[128];
        const size_t n = ath9khtc::build_sae_auth_frame(mac_, net->bssid, 1, body, sizeof(body), frame, sizeof(frame));
        secure_zero(cs, sizeof(cs));
        secure_zero(body, sizeof(body));
        if (n == 0 || !transport_.tx_frame || !transport_.tx_frame(transport_.ctx, frame, n))
            return fail_result(ConnectResult::FAILED, "falha ao enviar o commit SAE");
        copy_bytes(assoc_bssid_, net->bssid, 6);
        assoc_bssid_set_ = true;
        conn_state_ = ConnState::SAE_EXCHANGE;
        connect_result_ = ConnectResult::STARTED;
        last_error_[0] = 0;
        return ConnectResult::STARTED;
    }
    // Depois do confirm verificado: associa com o PMK do SAE (sem auth aberta).
    ConnectResult begin_sae_association(uint32_t now_ms) {
        assoc_confirmed_ = false;
        assoc_refused_ = false;
        m2_sent_ = false;
        m2_sent_ms_ = 0;
        m4_sent_ = false;
        conn_deadline_ms_ = now_ms + 30000;
        uint8_t snonce[32]{};
        if (!rng_.fill_random || !rng_.fill_random(rng_.ctx, snonce, sizeof(snonce))) {
            secure_zero(snonce, sizeof(snonce));
            return fail_result(ConnectResult::NO_RANDOM, "fonte de aleatoriedade falhou ao gerar o SNonce");
        }
        if (!assoc_.set_identity(mac_, snonce)) {
            secure_zero(snonce, sizeof(snonce));
            return fail_result(ConnectResult::NO_RANDOM, "identidade do radio invalida (MAC ou SNonce zero)");
        }
        secure_zero(snonce, sizeof(snonce));
        assoc_.scan();
        if (!assoc_.select(pending_ssid_)) return fail_result(ConnectResult::NETWORK_NOT_FOUND, assoc_.last_error());
        uint8_t rsn[24] = {};
        assoc_.set_rsn(rsn, ath9khtc::build_rsn_ie(true, rsn, sizeof(rsn)));
        sae_assoc_ = true;
        const bool ok = assoc_.connect_sae(sae_pmk_);   // assoc req dentro (sincrono)
        sae_assoc_ = false;
        secure_zero(sae_pmk_, sizeof(sae_pmk_));        // o PMK agora vive no Associator
        if (!ok) return fail_result(ConnectResult::FAILED, assoc_.last_error());
        conn_state_ = ConnState::HANDSHAKE;
        connect_result_ = ConnectResult::STARTED;
        last_error_[0] = 0;
        return ConnectResult::STARTED;
    }
    // Quadro de auth SAE recebido do AP (IEEE 802.11-2020 12.4.8): commit = seq 1
    // com 98 bytes; confirm = seq 2 com 34 bytes. Receptor = nossa MAC; origem = BSSID.
    bool on_sae_auth_frame(const uint8_t* f, size_t n) {
        if (n < 30 || memcmp(f + 4, mac_, 6) != 0) return false;
        if (assoc_bssid_set_ && memcmp(f + 10, assoc_bssid_, 6) != 0) return false;
        const uint16_t alg = static_cast<uint16_t>(f[24] | (f[25] << 8));
        if (alg != 3) return false;
        const uint16_t seq = static_cast<uint16_t>(f[26] | (f[27] << 8));
        const uint16_t status = static_cast<uint16_t>(f[28] | (f[29] << 8));
        if (status != 0) { sae_rx_bad_ = true; sae_status_ = status; return true; }
        const size_t body = n - 30;
        if (seq == 1 && body == 98 && !sae_have_commit_) {
            if (f[30] != 19 || f[31] != 0) { sae_rx_bad_ = true; sae_status_ = 77; return true; }  // grupo nao suportado
            memcpy(sae_rx_scalar_, f + 32, 32);
            memcpy(sae_rx_elem_, f + 64, 64);
            sae_have_commit_ = true;
            return true;
        }
        if (seq == 2 && body == 34 && sae_confirm_sent_ && !sae_have_confirm_) {
            sae_rx_sc_ = static_cast<uint16_t>(f[30] | (f[31] << 8));
            memcpy(sae_rx_conf_, f + 32, 32);
            sae_have_confirm_ = true;
            return true;
        }
        return false;
    }
    // ---- WPS: passos privados
    void wps_wipe() {
        wps_.reset();
        secure_zero(wps_pin_, sizeof(wps_pin_));
        wps_mode_ = false;
        wps_pbc_ = false;
        wps_n_ = 0;
    }
    bool wps_fail(const char* msg) {
        fail_now(ConnectResult::WPS_FAILED, msg);
        return false;
    }
    bool wps_send_eap(const uint8_t* eap, size_t n) {
        uint8_t buf[kWpsFrameMax + 64];
        const size_t fn = ath9khtc::build_eapol_data_frame(mac_, assoc_bssid_, eap, n, buf, sizeof(buf));
        return fn != 0 && transport_.tx_frame && transport_.tx_frame(transport_.ctx, buf, fn);
    }
    bool wps_reply(uint8_t id, uint8_t opcode, const uint8_t* msg, size_t mlen) {
        uint8_t eap[kWpsFrameMax + 64];
        const size_t n = wpseap::build_response_wsc(id, opcode, msg, mlen, eap, sizeof(eap));
        if (n == 0) return wps_fail("mensagem WPS grande demais");
        if (!wps_send_eap(eap, n)) return wps_fail("falha ao enviar quadro WPS");
        return true;
    }
    bool wps_identity(wps::Identity& id) {
        if (!rng_.fill_random || !rng_.fill_random(rng_.ctx, id.uuid_e, sizeof(id.uuid_e))) return false;
        memcpy(id.mac, mac_, 6);
        id.config_methods = 0x0084;   // Label | Push Button
        id.auth_flags = 0x0020;       // WPA2-PSK
        id.encr_flags = 0x0008;       // AES
        return true;
    }
    // Consome no maximo um quadro EAP pendente. false = falhou (fail_now ja chamado).
    bool step_wps(uint32_t now_ms) {
        if (now_ms > conn_deadline_ms_) {
            fail_now(ConnectResult::TIMEOUT, "WPS sem resposta do AP no prazo");
            return false;
        }
        if (wps_n_ <= 0) return true;
        uint8_t frame[kWpsFrameMax];
        const size_t fl = wps_lens_[0];
        memcpy(frame, wps_queue_[0], fl);
        for (int i = 1; i < wps_n_; ++i) {
            memcpy(wps_queue_[i - 1], wps_queue_[i], wps_lens_[i]);
            wps_lens_[i - 1] = wps_lens_[i];
        }
        --wps_n_;
        wpseap::EapView ev;
        if (!wpseap::parse_eap(frame, fl, ev)) return true;   // lixo: ignora
        if (ev.code == wpseap::kEapFailure) return wps_fail("AP recusou o WPS (EAP-Failure)");
        if (ev.code == wpseap::kEapSuccess) return wps_finish(now_ms);
        if (ev.code != wpseap::kEapRequest || !ev.has_type) return true;
        if (ev.type == wpseap::kEapTypeIdentity) {
            uint8_t out[96];
            const size_t n = wpseap::build_response_identity(ev.id, out, sizeof(out));
            if (n == 0 || !wps_send_eap(out, n)) return wps_fail("falha ao enviar a identidade WPS");
            return true;
        }
        wpseap::WscView w;
        if (!wpseap::parse_wsc(ev, w)) return true;
        if (w.opcode == wpseap::kOpNack) return wps_fail("registrar recusou a mensagem WPS (WSC_NACK)");
        if (w.opcode == wpseap::kOpStart) {
            wps::Identity id{};
            if (!wps_identity(id)) return wps_fail("fonte de aleatoriedade falhou (UUID do WPS)");
            uint8_t m1[wps::kMaxMsg];
            size_t ml = 0;
            const bool ok = wps_pbc_ ? wps_.start_pbc(id, m1, ml) : wps_.start_pin(id, wps_pin_, m1, ml);
            if (!ok) return wps_fail("enrollee WPS nao iniciou (PIN ou aleatoriedade)");
            return wps_reply(ev.id, wpseap::kOpMsg, m1, ml);
        }
        if (w.opcode == wpseap::kOpMsg) {
            uint8_t out[wps::kMaxMsg];
            size_t ol = 0;
            if (!wps_.handle(w.msg, w.mlen, out, ol)) return wps_fail("WPS: PIN incorreto ou mensagem recusada");
            if (ol == 0) return true;
            uint8_t mt = 0;
            const bool done = wpseap::wsc_message_type(out, ol, mt) && mt == wps::mt::DONE;
            return wps_reply(ev.id, done ? wpseap::kOpDone : wpseap::kOpMsg, out, ol);
        }
        return true;   // ACK e afins
    }
    // EAP-Success: pega a credencial e abre a conexao WPA2 normal com a senha recebida.
    bool wps_finish(uint32_t now_ms) {
        if (!wps_.done()) return wps_fail("EAP-Success antes do WSC_Done");
        const wps::Credential& c = wps_.credential();
        bool ok = c.ssid_len > 0 && c.ssid_len <= 32 && c.net_key_len >= 8 && c.net_key_len <= 63;
        for (size_t i = 0; ok && i < c.net_key_len; ++i)
            if (c.net_key[i] < 0x20 || c.net_key[i] >= 0x7F) ok = false;
        if (!ok) {
            fail_now(ConnectResult::WPS_UNSUPPORTED_KEY,
                     "credencial WPS sem senha WPA2 de 8..63 caracteres (PSK bruta nao suportada)");
            return false;
        }
        char ssid[33] = {};
        char pass[64] = {};
        memcpy(ssid, c.ssid, c.ssid_len);
        memcpy(pass, c.net_key, c.net_key_len);
        if (!kstd::streq(ssid, pending_ssid_)) {
            secure_zero(pass, sizeof(pass));
            return wps_fail("credencial WPS e de outra rede");
        }
        clear_connection_state();   // sai do modo WPS (apaga o enrollee); 4-Way comeca do zero
        const ConnectResult r = connect_start(ssid, pass, true, now_ms);
        secure_zero(pass, sizeof(pass));
        if (r != ConnectResult::STARTED) {
            fail_now(ConnectResult::WPS_FAILED, "credencial WPS recebida, mas a conexao WPA2 nao iniciou");
            return false;
        }
        return true;
    }

    ConnectResult begin_association(const char* ssid, uint32_t now_ms, const NetworkInfo* net) {
        if (net && net->security == Security::WPA3_SAE) return begin_sae(ssid, now_ms, net);
        const bool is_open = pending_open_;
        kstd::strcpy_safe(pending_ssid_, ssid, sizeof(pending_ssid_));
        pending_open_ = is_open;
        assoc_confirmed_ = false;
        assoc_refused_ = false;
        m2_sent_ = false;
        m2_sent_ms_ = 0;
        m4_sent_ = false;
        conn_deadline_ms_ = now_ms + 30000;
        if (!is_open) {
            uint8_t snonce[32]{};
            // RNG com falha invisivel nao existe mais: fill_random devolve
            // bool e um SNonce zero e recusado por set_identity.
            if (!rng_.fill_random || !rng_.fill_random(rng_.ctx, snonce, sizeof(snonce))) {
                secure_zero(snonce, sizeof(snonce));
                return fail_result(ConnectResult::NO_RANDOM,
                                   "fonte de aleatoriedade falhou ao gerar o SNonce");
            }
            if (!assoc_.set_identity(mac_, snonce)) {
                secure_zero(snonce, sizeof(snonce));
                return fail_result(ConnectResult::NO_RANDOM,
                                   "identidade do radio invalida (MAC ou SNonce zero)");
            }
            secure_zero(snonce, sizeof(snonce));
        }
        assoc_.scan();
        if (!assoc_.select(ssid)) return fail_result(ConnectResult::NETWORK_NOT_FOUND, assoc_.last_error());
        if (!is_open) {   // WPA2: IE RSN (AKM PSK) no assoc req e na Msg 2 do 4-Way
            uint8_t rsn[24] = {};
            assoc_.set_rsn(rsn, ath9khtc::build_rsn_ie(false, rsn, sizeof(rsn)));
        }
        if (!assoc_.connect(is_open ? nullptr : pending_pass_)) {
            return fail_result(ConnectResult::FAILED, assoc_.last_error());
        }
        conn_state_ = is_open ? ConnState::ASSOCIATING : ConnState::HANDSHAKE;
        connect_result_ = ConnectResult::STARTED;
        last_error_[0] = 0;
        return ConnectResult::STARTED;
    }

    ConnState begin_association_state(const char* ssid, uint32_t now_ms, const NetworkInfo* net) {
        const ConnectResult r = begin_association(ssid, now_ms, net);
        if (r == ConnectResult::STARTED) return conn_state_;
        return ConnState::FAILED;
    }

    // Instala PTK/GTK do handshake concluido e reinicia os PNs CCMP em 1
    // (0 nunca e valido). Usado no connect e no rekey.
    void install_handshake_keys() {
        for (int i = 0; i < 16; ++i) ptk_tk_[i] = assoc_.ptk_for_test().tk[i];
        has_ptk_ = true;
        if (assoc_.gtk_len() >= 16) {
            for (int i = 0; i < 16; ++i) gtk_[i] = assoc_.gtk()[i];
            has_gtk_ = true;
        }
        tx_pn_ptk_ = 1; rx_pn_ptk_ = 0; // PN CCMP comeca em 1 (0 nunca e valido)
        tx_pn_gtk_ = 1; rx_pn_gtk_ = 0;
        link_up_ = true;
    }

    // Inicia o re-fazer do 4-Way com a PMK ja derivada (rekey de GTK/PTK).
    // Devolve false sem tocar na conexao quando nao ha como (sem RNG/PMK).
    bool start_rekey(uint32_t now_ms) {
        if (!has_ptk_) return false;
        uint8_t snonce[32]{};
        if (!rng_.fill_random || !rng_.fill_random(rng_.ctx, snonce, sizeof(snonce))) return false;
        if (!assoc_.set_identity(mac_, snonce)) {
            secure_zero(snonce, sizeof(snonce));
            return false;
        }
        secure_zero(snonce, sizeof(snonce));
        if (!assoc_.start_rekey()) return false;
        rekeying_ = true;
        group_rekey_needed_ = false;
        group_mic_failures_ = 0;
        rekey_deadline_ms_ = now_ms + 5000;
        conn_state_ = ConnState::HANDSHAKE;
        return true;
    }

    void finish_rekey() {
        rekeying_ = false;
        ++rekey_count_;
        conn_state_ = ConnState::CONNECTED;
        connect_result_ = ConnectResult::OK;
    }

    // Aborta o rekey e volta a associacao estabelecida com as chaves
    // antigas. Com o PN esgotado nao ha volta: desconecta para nunca
    // transmitir com nonce repetido.
    void abort_rekey() {
        rekeying_ = false;
        eapol_n_ = 0; // descarta EAPOLs obsoletas do rekey abortado
        assoc_.abort_rekey();
        if (pn_exhausted_) {
            disconnect();
            connect_result_ = ConnectResult::FAILED;
            kstd::strcpy_safe(last_error_,
                              "PN CCMP esgotado e rekey falhou; desconectado para nao reutilizar nonce",
                              sizeof(last_error_));
            conn_state_ = ConnState::FAILED;
            return;
        }
        conn_state_ = ConnState::CONNECTED;
    }

    // Limpeza da conexao sem enviar deauth (usado por disconnect() — que
    // envia — e por remote_disconnect(), expulsao pelo AP).
    void clear_connection_state() {
        for (size_t i = 0; i < scan_count_; ++i) scan_[i].connected = false;
        active_ssid_[0] = 0;
        connected_ = false;
        link_up_ = false;
        ip_ = mask_ = gw_ = dns_ = 0;
        has_ptk_ = false;
        has_gtk_ = false;
        secure_zero(ptk_tk_, sizeof(ptk_tk_));
        secure_zero(gtk_, sizeof(gtk_));
        secure_zero(pending_pass_, sizeof(pending_pass_));
        pending_save_ = false;
        pending_hidden_ = false;
        assoc_confirmed_ = false;
        assoc_refused_ = false;
        sae_reset();
        wps_wipe();
        assoc_bssid_set_ = false;
        m2_sent_ = false;
        m2_sent_ms_ = 0;
        m4_sent_ = false;
        rekeying_ = false;
        group_rekey_needed_ = false;
        group_mic_failures_ = 0;
        pn_exhausted_ = false;
        conn_state_ = ConnState::IDLE;
        connect_result_ = ConnectResult::NONE;
        last_error_[0] = 0;
        rxq_n_ = rxq_head_ = rxq_tail_ = 0;
        eapol_n_ = 0;
        dhcp_phase_ = DhcpPhase::IDLE;
        assoc_.disconnect(); // zera PMK/PTK/GTK do Associator (secure_zero)
    }

    // Expulsao pelo AP (deauth/disassoc): limpa sem enviar deauth de volta.
    void remote_disconnect() { clear_connection_state(); }

    void fail_now(ConnectResult r, const char* msg) {
        connect_result_ = r;
        kstd::strcpy_safe(last_error_, msg ? msg : "falha", sizeof(last_error_));
        conn_state_ = ConnState::FAILED;
        wps_wipe();
        connected_ = false;
        link_up_ = false;
        ip_ = mask_ = gw_ = dns_ = 0;
        has_ptk_ = false;
        has_gtk_ = false;
        secure_zero(ptk_tk_, sizeof(ptk_tk_));
        secure_zero(gtk_, sizeof(gtk_));
        secure_zero(pending_pass_, sizeof(pending_pass_));
        pending_save_ = false;
        pending_hidden_ = false;
        m2_sent_ms_ = 0;
        rekeying_ = false;
        group_rekey_needed_ = false;
        group_mic_failures_ = 0;
        pn_exhausted_ = false;
        eapol_n_ = 0;
        rxq_n_ = rxq_head_ = rxq_tail_ = 0;
        dhcp_phase_ = DhcpPhase::IDLE;
        assoc_.disconnect(); // zera PMK/PTK/GTK do Associator (secure_zero)
    }

    ConnectResult fail_result(ConnectResult r, const char* msg) {
        fail_now(r, msg);
        return r;
    }

    // Rejeicao de pre-validacao em connect_start(): registra o motivo sem
    // derrubar uma conexao ativa — um SSID invalido ou uma senha ausente
    // para OUTRA rede nao desconecta a rede atual (o fail_now faria isso:
    // zera connected_/ip_/chaves). Sem conexao ativa e sem fluxo em
    // andamento, o estado vira FAILED (a tentativa falhou). Um fluxo em
    // andamento (PROBING/ASSOCIATING/HANDSHAKE/DHCP) nao e cancelado por
    // uma rejeicao BUSY.
    ConnectResult reject_result(ConnectResult r, const char* msg) {
        connect_result_ = r;
        kstd::strcpy_safe(last_error_, msg ? msg : "falha", sizeof(last_error_));
        if (!connected_ && (conn_state_ == ConnState::IDLE || conn_state_ == ConnState::FAILED))
            conn_state_ = ConnState::FAILED;
        return r;
    }

    // Salva o perfil: com cofre ligado e destravado, a senha vai para o
    // cofre cifrado e a RAM nao a reteve (passphrase vazia + in_vault). Sem
    // cofre (ou com ele travado/recusando), cai para RAM — e saved_in_vault()
    // continua falso para esta rede, sem afirmar persistencia.
    void save_profile(const char* ssid, const char* passphrase, Security sec, uint32_t now_ms,
                      bool hidden) {
        if (!ssid || !ssid[0]) return;
        if (vault_ops_.save && saved_store_unlocked() && passphrase && passphrase[0]) {
            if (vault_ops_.save(vault_ops_.ctx, ssid, passphrase, sec, true, hidden, 0xFF, now_ms)) {
                save_profile_ram(ssid, nullptr, sec, hidden, true);
                return;
            }
        }
        save_profile_ram(ssid, passphrase, sec, hidden, false);
    }

    void save_profile_ram(const char* ssid, const char* passphrase, Security sec, bool hidden,
                          bool in_vault) {
        if (!ssid || !ssid[0]) return;
        int slot = find_saved(ssid);
        if (slot < 0) {
            for (size_t i = 0; i < MAX_SAVED; ++i) {
                if (!saved_[i].used) { slot = static_cast<int>(i); break; }
            }
        }
        if (slot < 0) return; // sem espaco: nao sobrescreve outro perfil
        SavedProfile& p = saved_[slot];
        secure_zero(p.passphrase, sizeof(p.passphrase));
        p = SavedProfile{};
        p.used = true;
        kstd::strcpy_safe(p.ssid, ssid, sizeof(p.ssid));
        if (passphrase) kstd::strcpy_safe(p.passphrase, passphrase, sizeof(p.passphrase));
        p.security = sec;
        p.auto_connect = true;
        p.hidden = hidden;
        p.in_vault = in_vault;
    }

    // ---- adaptador para wifiassoc::Associator ----
    static int scan_thunk(void* ctx, wifiassoc::Network* out, int cap) {
        auto* self = static_cast<Qca95xxPcieDriver*>(ctx);
        if (!out || cap <= 0) return 0;
        int n = 0;
        for (size_t i = 0; i < self->scan_count_ && n < cap; ++i) {
            const NetworkInfo& s = self->scan_[i];
            wifiassoc::Network nw{};
            kstd::strcpy_safe(nw.ssid, s.ssid, sizeof(nw.ssid));
            copy_bytes(nw.bssid, s.bssid, 6);
            nw.channel = s.channel;
            nw.rssi_dbm = s.rssi_dbm;
            nw.rsn = s.rsn;
            nw.wpa = s.wpa;
            nw.open = (s.security == Security::OPEN);
            nw.band = (s.channel <= 14) ? 2 : 5;
            out[n++] = nw;
        }
        return n;
    }

    static bool send_eapol_thunk(void* ctx, const uint8_t* frame, size_t len) {
        auto* self = static_cast<Qca95xxPcieDriver*>(ctx);
        if (!self->transport_.tx_frame || !self->assoc_bssid_set_ || len > 1024) return false;
        // Marca Msg 2 / Msg 4 (para distinguir "senha incorreta" no poll()).
        if (len >= 7) {
            const uint16_t ki = static_cast<uint16_t>((frame[5] << 8) | frame[6]);
            if (ki == 0x010Au) self->m2_sent_ = true;
            if (ki == 0x030Au) self->m4_sent_ = true;
        }
        uint8_t buf[1100];
        const size_t n = ath9khtc::build_eapol_data_frame(self->mac_, self->assoc_bssid_,
                                                         frame, len, buf, sizeof(buf));
        if (n == 0) return false;
        return self->transport_.tx_frame(self->transport_.ctx, buf, n);
    }

    static bool recv_eapol_thunk(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        auto* self = static_cast<Qca95xxPcieDriver*>(ctx);
        if (self->eapol_n_ <= 0) return false;
        const size_t n = self->eapol_lens_[0];
        if (n > cap) return false;
        memcpy(buf, self->eapol_queue_[0], n);
        if (out_len) *out_len = n;
        for (int i = 1; i < self->eapol_n_; ++i) {
            memcpy(self->eapol_queue_[i - 1], self->eapol_queue_[i], self->eapol_lens_[i]);
            self->eapol_lens_[i - 1] = self->eapol_lens_[i];
        }
        --self->eapol_n_;
        return true;
    }

    static bool associate_thunk(void* ctx, const uint8_t bssid[6], uint8_t channel) {
        auto* self = static_cast<Qca95xxPcieDriver*>(ctx);
        (void)channel; // o canal vem da rede selecionada
        if (!self->transport_.tx_frame || !bssid) return false;
        const int idx = self->find_scan_by_bssid(bssid);
        if (idx < 0) return false;
        copy_bytes(self->assoc_bssid_, bssid, 6);
        self->assoc_bssid_set_ = true;
        uint8_t frame[128];
        if (!self->sae_assoc_) {   // WPA3: a autenticacao ja foi feita pelo SAE (alg 3)
            size_t na = ath9khtc::build_auth_frame(self->mac_, bssid, frame, sizeof(frame));
            if (na == 0 || !self->transport_.tx_frame(self->transport_.ctx, frame, na)) return false;
        }
        uint8_t rsn[24] = {};
        size_t rl = 0;
        const Security sec = self->scan_[idx].security;
        if (self->wps_mode_) rl = 0;   // WPS: associacao 802.11 aberta, sem RSN
        else if (sec == Security::WPA3_SAE) rl = ath9khtc::build_rsn_ie(true, rsn, sizeof(rsn));
        else if (sec == Security::WPA2_PSK) rl = ath9khtc::build_rsn_ie(false, rsn, sizeof(rsn));
        const size_t n = ath9khtc::build_assoc_req_frame_rsn(self->mac_, bssid, self->scan_[idx].ssid,
                                                             rsn, rl, frame, sizeof(frame));
        if (n == 0 || !self->transport_.tx_frame(self->transport_.ctx, frame, n)) return false;
        return true;
    }

    bool initialized_ = false;
    bool hardware_detected_ = false;
    bool radio_enabled_ = false;
    bool connected_ = false;
    bool link_up_ = false;
    bool airplane_ = false;
    bool prev_radio_on_ = false;
    uint16_t device_id_ = 0;
    uint16_t subsys_vendor_ = 0;
    uint16_t subsys_device_ = 0;
    uint8_t  rev_id_ = 0;
    uint8_t mac_[6]{};
    MmioOps mmio_{};
    RadioTransport transport_{};
    RngOps rng_{};
    SavedVaultOps vault_ops_{}; // cofre de redes salvas (set_saved_store)
    NetworkInfo scan_[MAX_SCAN]{};
    size_t scan_count_ = 0;
    SavedProfile saved_[MAX_SAVED]{};
    char active_ssid_[33]{};

    wifidet::Device dev_{};
    wifiassoc::Associator assoc_{};
    wifiassoc::RadioBackend backend_{};

    DhcpPhase dhcp_phase_ = DhcpPhase::IDLE;
    uint32_t dhcp_xid_ = 0, dhcp_offer_ = 0, dhcp_server_ = 0;
    uint32_t dhcp_start_ms_ = 0, dhcp_next_ms_ = 0, dhcp_deadline_ms_ = 0;
    uint32_t dhcp_lease_ms_ = 0, dhcp_t1_ms_ = 0, dhcp_t2_ms_ = 0, dhcp_expire_ms_ = 0;
    uint8_t dhcp_tries_ = 0;
    uint64_t rx_frames_ = 0, rx_dropped_ = 0;
    uint64_t eapol_junk_ = 0;       // EAPOL em claro descartado (origem/estado)
    uint64_t group_mic_failures_ = 0; // falhas seguidas de MIC em grupo
    uint64_t rekey_count_ = 0;      // rekeys de GTK/PTK concluidos
    bool group_rekey_needed_ = false;
    bool pn_exhausted_ = false;     // PN perto do wrap: rekey ou desconecta
    bool rekeying_ = false;         // 4-Way de rekey em andamento
    uint32_t rekey_deadline_ms_ = 0;

    ConnState conn_state_ = ConnState::IDLE;
    ConnectResult connect_result_ = ConnectResult::NONE;
    char last_error_[128]{};
    char pending_ssid_[33]{};
    char pending_pass_[65]{};
    bool pending_save_ = false;
    bool pending_open_ = false;
    bool pending_hidden_ = false;
    uint32_t conn_deadline_ms_ = 0;
    uint32_t probe_deadline_ms_ = 0;
    uint32_t scan_started_ms_ = 0;
    bool scanning_ = false;
    // ---- WPA3-SAE (estado do handshake de autenticacao, auth algoritmo 3)
    wpa3::SaeSession sae_;
    bool sae_assoc_ = false;                 // associacao com PMK do SAE (sem auth aberta)
    bool sae_have_commit_ = false, sae_have_confirm_ = false;
    bool sae_confirm_sent_ = false, sae_rx_bad_ = false;
    uint16_t sae_status_ = 0, sae_rx_sc_ = 0;
    uint8_t sae_rx_scalar_[32] = {}, sae_rx_elem_[64] = {}, sae_rx_conf_[32] = {}, sae_pmk_[32] = {};
    // ---- WPS (enrollee sobre EAP-WSC)
    static constexpr size_t kWpsFrameMax = 1100;
    static constexpr uint32_t kWpsTimeoutMs = 120000;
    wps::Enrollee wps_;
    bool wps_mode_ = false;
    bool wps_pbc_ = false;
    char wps_pin_[9] = {};
    uint8_t wps_queue_[2][kWpsFrameMax] = {};
    size_t wps_lens_[2] = {};
    int wps_n_ = 0;
    bool assoc_confirmed_ = false;
    bool assoc_refused_ = false;
    bool assoc_bssid_set_ = false;
    uint8_t assoc_bssid_[6]{};
    bool m2_sent_ = false;
    uint32_t m2_sent_ms_ = 0;
    bool m4_sent_ = false;
    uint8_t ptk_tk_[16]{};
    bool has_ptk_ = false;
    uint8_t gtk_[16]{};
    bool has_gtk_ = false;
    uint64_t tx_pn_ptk_ = 0, rx_pn_ptk_ = 0;
    uint64_t tx_pn_gtk_ = 0, rx_pn_gtk_ = 0;
    uint32_t ip_ = 0, mask_ = 0, gw_ = 0, dns_ = 0;

    uint8_t eapol_queue_[4][512]{};
    size_t eapol_lens_[4]{};
    int eapol_n_ = 0;
    uint8_t rxq_[4][1600]{};
    size_t rxq_len_[4]{};
    bool rxq_enc_[4]{};      // quadro veio cifrado (CCMP)
    uint8_t rxq_tx_[4][6]{}; // transmissor 802.11 (addr2) do quadro
    int rxq_head_ = 0, rxq_tail_ = 0, rxq_n_ = 0;
};

inline Qca95xxPcieDriver& qca9565() {
    static Qca95xxPcieDriver d;
    return d;
}

} // namespace wifi_qca95xx
