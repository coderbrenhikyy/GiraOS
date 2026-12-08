#pragma once
// GiraOS Elite v4.5 — App Bluetooth (frente Wi-Fi/Bluetooth).
//
// A tela de Bluetooth "como no Windows/macOS": ligar/desligar, visivel,
// lista de dispositivos com nome/tipo/icone, parear com confirmacao
// numerica de 6 digitos, pareados salvos, esquecer. Segue o padrao de
// ui/app_connect_drivers.hpp: este arquivo NAO desenha nada — produz
// as LINHAS (rotulo/valor/tom/acao) e despacha as acoes. O desenho fica
// com o app real; a integracao na Central e do coordenador.
//
// Tudo aqui le estado REAL: controlador detectado (btdet), pares do
// inquiry (bt::HciController), pareamento (btprof::SspManager),
// perfis (btprof::A2dpSink/HfpHf), pilha AR3012 (bt_stack) e pareados
// salvos (btsaved::SavedDevices). Nenhum dispositivo e inventado: sem
// radio/transporte, a lista e vazia e diz por que. Sem transporte HCI
// ligado, scan/parear recusam (btdet::NO_TRANSPORT).
//
// Freestanding: "../include/types.hpp" + os headers Bluetooth.

#include "../include/types.hpp"
#include "../arch/bt_hci.hpp"
#include "../net/bt_detect.hpp"
#include "../net/bt_hci_transport.hpp"
#include "../net/bt_profiles.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "../net/bt_saved.hpp"

namespace btui {

struct Line {
    char label[48] = "";
    char value[128] = "";
    int tone = 0;        // 0 normal, 1 ok, 2 aviso, 3 erro
    char action[32] = "";  // "" = so texto; senao, id do botao
};

struct Model {
    static constexpr int MAX_LINES = 24;
    Line lines[MAX_LINES]{};
    int n = 0;
    void add(const char* label, const char* value, int tone = 0, const char* action = "") {
        if (n >= MAX_LINES) return;
        kstd::strcpy_safe(lines[n].label, label, sizeof(lines[n].label));
        kstd::strcpy_safe(lines[n].value, value, sizeof(lines[n].value));
        lines[n].tone = tone;
        kstd::strcpy_safe(lines[n].action, action, sizeof(lines[n].action));
        n++;
    }
};

// Contexto: ponteiros para o estado real. Nenhum e obrigatorio, mas
// cada linha so aparece quando sua fonte existe (sem fonte, sem linha).
struct Ctx {
    btdet::Controller* ctl = nullptr;
    bthci::Transport* transport = nullptr;
    bt_stack::Ar3012BluetoothStack* stack = nullptr;
    btprof::SspManager* ssp = nullptr;
    btprof::A2dpSink* a2dp = nullptr;
    btprof::HfpHf* hfp = nullptr;
    btsaved::SavedDevices* saved = nullptr;
    bool discoverable = false;  // ultimo Write Scan Enable enviado (ver handle_action)
};

// Tipo/icone a partir da Class of Device (Core Spec Vol 3 Part C §3.2:
// bits 2-7 minor, bits 8-12 major; menores conforme Bluetooth Assigned
// Numbers). Texto curto, sem emoji: a Central desenha o icone a partir disto.
inline const char* device_icon(uint32_t cod) {
    uint8_t major = static_cast<uint8_t>((cod >> 8) & 0x1Fu);
    uint8_t minor = static_cast<uint8_t>((cod >> 2) & 0x3Fu);
    switch (major) {
        case 4:  // Audio/Video
            if (minor == 0x01) return "Headset";
            if (minor == 0x02) return "Viva-voz";
            if (minor == 0x04) return "Microfone";
            if (minor == 0x05) return "Caixa de som";
            if (minor == 0x06) return "Fones de ouvido";
            if (minor == 0x07) return "Audio portatil";
            if (minor == 0x08) return "Audio de carro";
            return "Audio";
        case 5:  // Periferico (HID)
            if (minor == 0x10) return "Teclado";
            if (minor == 0x20) return "Mouse";
            if (minor == 0x30) return "Teclado + mouse";
            if (minor == 0x40) return "Joystick";
            if (minor == 0x50) return "Controle";
            return "Periferico";
        case 2: return "Telefone";
        case 1: return "Computador";
        case 7: return "Vestivel";
        case 3: return "Rede";
        case 6: return "Imagem";
        default: return "Dispositivo";
    }
}

// Endereco em 12 hex (ordem de exibicao, sem ':') para acoes.
inline void addr_to_hex12(const uint8_t addr[6], char out[13]) {
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 5; i >= 0; --i) {
        out[p++] = hx[addr[i] >> 4];
        out[p++] = hx[addr[i] & 0x0F];
    }
    out[p] = 0;
}
inline bool parse_hex12(const char* s, uint8_t addr[6]) {
    // [WIFI-BT 2026-12-08] O comprimento e conferido ANTES de indexar:
    // sem isto, uma acao como "bt_pair:ZZZ" lia alem do fim da string
    // (global-buffer-overflow achado pelo ASan nos testes).
    if (!s || !addr || kstd::strlen(s) != 12) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 6; ++i) {
        int hi = nib(s[2 * (5 - i)]), lo = nib(s[2 * (5 - i) + 1]);
        if (hi < 0 || lo < 0) return false;
        addr[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

inline void build_model(Model& m, const Ctx& c) {
    m.n = 0;
    const bool powered = c.stack ? c.stack->powered() : false;
    const bool fw_ok = c.stack ? c.stack->firmware_loaded() : false;
    m.add("Bluetooth", !c.stack ? "pilha nao ligada"
                                : (!fw_ok ? "firmware nao carregado" : (powered ? "Ligado" : "Desligado")),
          !c.stack ? 3 : (!fw_ok ? 2 : (powered ? 1 : 0)), "bt_power");
    if (c.ctl) {
        char v[128] = "";
        kstd::strcpy_safe(v, c.ctl->name, sizeof(v));
        kstd::strcat_safe(v, " · ", sizeof(v));
        kstd::strcat_safe(v, btdet::state_name(c.ctl->state), sizeof(v));
        if (c.ctl->needs_firmware && c.ctl->fw_reason != fwverify::Reason::OK) {
            kstd::strcat_safe(v, " · fw: ", sizeof(v));
            kstd::strcat_safe(v, fwverify::reason_name(c.ctl->fw_reason), sizeof(v));
        }
        m.add("Controlador", v, c.ctl->state == btdet::State::READY ? 1 : 2);
        if (c.ctl->has_addr) {
            char a[18];
            btdet::format_bdaddr(c.ctl->bd_addr, a);
            char v2[128] = "";
            kstd::strcpy_safe(v2, a, sizeof(v2));
            if (c.ctl->hci_version) {
                kstd::strcat_safe(v2, " · BT ", sizeof(v2));
                kstd::strcat_safe(v2, btdet::hci_version_name(c.ctl->hci_version), sizeof(v2));
            }
            m.add("Endereco local", v2);
        }
    }
    if (c.transport) {
        m.add("Visivel", c.discoverable ? "Sim (detectavel e conectavel)" : "Nao",
              0, "bt_discoverable");
        const bool ready = c.transport->ready();
        const bool scanning = c.transport->hci().scanning();
        if (!ready) {
            m.add("Busca", c.transport->last_error()[0] ? c.transport->last_error()
                                                        : "transporte nao pronto",
                  3);
        } else {
            m.add("Buscar dispositivos", scanning ? "Buscando..." : "Procurar por perto",
                  0, "bt_scan");
        }
        // Pares do inquiry (estado real do HciController).
        int shown = 0;
        for (int i = 0; i < c.transport->hci().peer_count() && shown < 8; ++i, ++shown) {
            const bt::Peer& p = c.transport->hci().peer(i);
            char label[48] = "";
            kstd::strcpy_safe(label, p.name[0] ? p.name : "Sem nome", sizeof(label));
            char v[128] = "";
            kstd::strcpy_safe(v, device_icon(p.cod), sizeof(v));
            if (p.has_rssi) {
                kstd::strcat_safe(v, " · ", sizeof(v));
                char r[16] = "";
                kstd::cat_i64(r, p.rssi, sizeof(r));
                kstd::strcat_safe(v, r, sizeof(v));
                kstd::strcat_safe(v, " dBm", sizeof(v));
            }
            char a[18];
            bt::format_bdaddr(p.addr, a);
            kstd::strcat_safe(v, " · ", sizeof(v));
            kstd::strcat_safe(v, a, sizeof(v));
            char hex[13];
            addr_to_hex12(p.addr, hex);
            char act[32] = "bt_pair:";
            kstd::strcat_safe(act, hex, sizeof(act));
            m.add(label, v, 0, act);
        }
        if (c.transport->hci().peer_count() == 0 && ready)
            m.add("Dispositivos", "nenhum encontrado (ligue o aparelho e busque de novo)", 0);
    } else {
        m.add("Busca", "sem transporte HCI ligado (ver Central de Conectividade)", 3);
    }
    // Pareamento SSP: codigo de 6 digitos para confirmar. A linha
    // amarra o codigo ao peer (endereco) — a confirmacao so vale para
    // este (peer, numerico) e dentro do prazo de 30 s.
    if (c.ssp) {
        if (c.ssp->state() == btprof::SspState::WAIT_USER_CONFIRM) {
            char v[128] = "Codigo ";
            char num[16] = "";
            kstd::cat_u64_pad(num, c.ssp->numeric_value(), 6, sizeof(num));
            kstd::strcat_safe(v, num, sizeof(v));
            if (c.ssp->has_peer()) {
                char a[18];
                bt::format_bdaddr(c.ssp->peer_addr(), a);
                kstd::strcat_safe(v, " · ", sizeof(v));
                kstd::strcat_safe(v, a, sizeof(v));
            }
            kstd::strcat_safe(v, " — confira no outro aparelho", sizeof(v));
            m.add("Confirmar pareamento", v, 2, "bt_confirm_yes");
            m.add("Recusar pareamento", "o codigo nao bate ou nao foi voce", 0, "bt_confirm_no");
        } else if (c.ssp->state() == btprof::SspState::PAIRED) {
            char v[128] = "pareado";
            if (c.ssp->has_peer()) {
                char a[18];
                bt::format_bdaddr(c.ssp->peer_addr(), a);
                kstd::strcat_safe(v, " · ", sizeof(v));
                kstd::strcat_safe(v, a, sizeof(v));
            }
            kstd::strcat_safe(v, c.ssp->encrypted() ? " · criptografado" : " · sem criptografia",
                              sizeof(v));
            // Protecao MITM do pareamento (C1 P0-5): so a chave
            // autenticada (tipo 0x05) prova comparacao numerica.
            kstd::strcat_safe(v, c.ssp->mitm_protected() ? " · com MITM" : " · sem MITM",
                              sizeof(v));
            m.add("Pareamento", v, 1);
        } else if (c.ssp->state() == btprof::SspState::FAILED) {
            m.add("Pareamento", c.ssp->last_error()[0] ? c.ssp->last_error() : "falhou", 3);
        }
    }
    // Perfis do dispositivo conectado (estado real das maquinas de estado).
    if (c.a2dp && c.a2dp->state() != btprof::A2dpState::IDLE) {
        char v[128] = "";
        kstd::strcpy_safe(v, btprof::a2dp_state_name(c.a2dp->state()), sizeof(v));
        if (c.a2dp->sample_rate()) {
            kstd::strcat_safe(v, " · ", sizeof(v));
            char r[16] = "";
            kstd::cat_u64(r, c.a2dp->sample_rate(), sizeof(r));
            kstd::strcat_safe(v, r, sizeof(v));
            kstd::strcat_safe(v, " Hz", sizeof(v));
        }
        char f[32] = "";
        kstd::strcat_safe(f, " · ", sizeof(f));
        kstd::cat_u64(f, c.a2dp->frames_ok(), sizeof(f));
        kstd::strcat_safe(f, " quadros", sizeof(f));
        kstd::strcat_safe(v, f, sizeof(v));
        m.add("Audio (A2DP Sink)", v, c.a2dp->state() == btprof::A2dpState::STREAMING ? 1 : 0);
    }
    if (c.hfp && c.hfp->slc() != btprof::HfpSlc::IDLE) {
        char v[128] = "";
        kstd::strcpy_safe(v, btprof::hfp_slc_name(c.hfp->slc()), sizeof(v));
        if (c.hfp->call() == btprof::HfpCall::RINGING) kstd::strcat_safe(v, " · tocando", sizeof(v));
        if (c.hfp->call() == btprof::HfpCall::ACTIVE) kstd::strcat_safe(v, " · em chamada", sizeof(v));
        m.add("Chamada (HFP)", v, c.hfp->slc_ready() ? 1 : 0);
        if (c.hfp->slc_ready() && !c.hfp->audio_sco())
            m.add("Audio de chamada", "indisponivel (sem isocrono USB no xHCI)", 2);
        if (c.hfp->call() == btprof::HfpCall::RINGING)
            m.add("Atender", "chamada tocando", 1, "bt_hfp_answer");
        if (c.hfp->call() != btprof::HfpCall::IDLE)
            m.add("Desligar", "encerrar chamada", 0, "bt_hfp_hangup");
    }
    // HID: ultimo estado decodificado do canal de interrupcao.
    if (c.stack && c.stack->hid_input().reports_ok() > 0) {
        const bt_stack::BtHidInput& hid = c.stack->hid_input();
        char v[128] = "";
        if (hid.pressed_count() > 0) {
            kstd::strcpy_safe(v, "teclas: ", sizeof(v));
            bool first = true;
            for (int i = 0; i < 6; ++i) {
                uint8_t u = hid.key_state().keys[i];
                if (!u) continue;
                char nm[16] = "";
                if (bt_stack::BtHidInput::key_name(u, nm, sizeof(nm))) {
                    if (!first) kstd::strcat_safe(v, "+", sizeof(v));
                    first = false;
                    kstd::strcat_safe(v, nm, sizeof(v));
                }
            }
        } else {
            kstd::strcpy_safe(v, "mouse ativo", sizeof(v));
        }
        m.add("Teclado/mouse (HID)", v);
    }
    // Pareados salvos: nome + endereco + auto, com conectar/esquecer.
    if (c.saved) {
        for (int i = 0; i < c.saved->count(); ++i) {
            const btsaved::Saved& e = c.saved->entry(i);
            char v[128] = "";
            btsaved::SavedDevices::describe(e, v, sizeof(v));
            char hex[13];
            addr_to_hex12(e.addr, hex);
            char act[32] = "bt_connect:";
            kstd::strcat_safe(act, hex, sizeof(act));
            char label[48] = "Pareado: ";
            kstd::strcat_safe(label, e.name[0] ? e.name : "Sem nome", sizeof(label));
            m.add(label, v, 1, act);
            char flabel[48] = "Esquecer ";
            kstd::strcat_safe(flabel, e.name[0] ? e.name : "dispositivo", sizeof(flabel));
            char fact[32] = "bt_forget:";
            kstd::strcat_safe(fact, hex, sizeof(fact));
            m.add(flabel, "remove o pareamento e a chave salva", 0, fact);
        }
    }
}

// Sincroniza o gate de criptografia dos perfis com o SSP (C1 P0-5):
// com o gerente ligado, A2DP/HFP so iniciam com o enlace criptografado.
// Sem gerente, o gate fica como esta (uso standalone/teste).
inline void sync_profile_encryption(Ctx& c) {
    if (!c.ssp) return;
    const bool enc = c.ssp->encrypted();
    if (c.a2dp) {
        c.a2dp->require_encryption(true);
        c.a2dp->set_link_encrypted(enc);
    }
    if (c.hfp) {
        c.hfp->require_encryption(true);
        c.hfp->set_link_encrypted(enc);
    }
}

// Nome do peer para o salvamento: lista do stack, senao do transporte.
inline const char* pairing_peer_name(const Ctx& c, const uint8_t addr[6]) {
    if (c.stack) {
        for (size_t i = 0; i < c.stack->max_devices(); ++i) {
            const bt_stack::BtDevice& d = c.stack->devices()[i];
            bool eq = d.used;
            for (int k = 0; eq && k < 6; ++k) if (d.bdaddr[k] != addr[k]) eq = false;
            if (eq && d.name[0]) return d.name;
        }
    }
    if (c.transport) {
        for (int i = 0; i < c.transport->hci().peer_count(); ++i) {
            const bt::Peer& p = c.transport->hci().peer(i);
            bool eq = true;
            for (int k = 0; k < 6; ++k) if (p.addr[k] != addr[k]) eq = false;
            if (eq && p.name[0]) return p.name;
        }
    }
    return "";
}

// Conclusao do pareamento SSP (C2 P1-2): quando o gerente esta PAIRED
// e a Link Key Notification ja guardou a chave, marca o dispositivo e
// salva a link key cifrada no cofre. O bombeador de eventos chama isto
// apos cada evento SSP; sem chave guardada ainda, nao faz nada.
// Devolve true quando um pareamento foi salvo agora.
inline bool sync_pairing_complete(Ctx& c, uint32_t now_ms) {
    if (!c.ssp || !c.saved) return false;
    if (c.ssp->state() != btprof::SspState::PAIRED || !c.ssp->has_peer()) return false;
    const uint8_t* peer = c.ssp->peer_addr();
    if (!c.ssp->has_key(peer)) return false;
    if (c.saved->has(peer)) return false;  // ja salvo
    uint8_t key[16];
    if (!c.ssp->key_for(peer, key)) return false;
    if (c.stack) c.stack->mark_paired_after_ssp(peer);
    const bool ok = c.saved->save(peer, pairing_peer_name(c, peer), key,
                                  c.ssp->key_type_for(peer), true, now_ms);
    secure_zero(key, sizeof(key));
    return ok;
}

// Alimenta UM evento HCI no gerente SSP com o relogio da UI e roda a
// sincronizacao de conclusao do pareamento. O bombeador de eventos da
// Central usa isto em vez de chamar `ssp->feed_event()` direto.
inline bool feed_ssp_event(Ctx& c, const uint8_t* pkt, size_t len, uint32_t now_ms) {
    if (!c.ssp) return false;
    c.ssp->set_clock(now_ms);
    if (!c.ssp->feed_event(pkt, len)) return false;
    sync_pairing_complete(c, now_ms);
    return true;
}

// Desconecta e limpa as maquinas de estado do peer (esquecer/desligar,
// C1 P2-10): Disconnect HCI (melhor esforco), reset do SSP e dos
// perfis. As chaves guardadas NAO sao apagadas aqui — isso e `forget()`.
inline void teardown_peer(Ctx& c, const uint8_t addr[6]) {
    if (c.ssp && c.ssp->has_peer() && addr) {
        bool same = true;
        for (int k = 0; k < 6; ++k) if (c.ssp->peer_addr()[k] != addr[k]) same = false;
        if (same && c.ssp->state() != btprof::SspState::IDLE) {
            (void)c.ssp->disconnect();  // melhor esforco; o reset abaixo garante o teardown
            c.ssp->reset();
        }
    }
    if (c.a2dp) c.a2dp->reset();
    if (c.hfp) c.hfp->reset();
    if (c.stack && addr) c.stack->mark_unpaired(addr);
}

// Despacha uma acao da UI para o estado real. Devolve false quando a
// acao nao se aplica ou o backend recusou (o modelo continua honesto).
// [WIFI-BT 2026-12-08] C1 P2-10: cada acao valida origem/estado
// (radio ligado, transporte pronto, peer descoberto, pareamento
// permitido); esquecer/desligar fazem teardown; a confirmacao usa o
// prazo de 30 s amarrado ao (peer, numerico) exibido.
inline bool handle_action(Ctx& c, const char* action, uint32_t now_ms) {
    if (!action || !*action) return false;
    sync_profile_encryption(c);
    sync_pairing_complete(c, now_ms);
    if (kstd::streq(action, "bt_power")) {
        if (!c.stack) return false;
        if (c.stack->powered()) {
            // Teardown antes de desligar: desconecta o peer corrente e
            // limpa SSP/A2DP/HFP (a pilha ja limpa canais/dispositivos).
            if (c.ssp && c.ssp->has_peer()) teardown_peer(c, c.ssp->peer_addr());
            else {
                if (c.ssp) c.ssp->reset();
                if (c.a2dp) c.a2dp->reset();
                if (c.hfp) c.hfp->reset();
            }
            c.discoverable = false;
            c.stack->set_powered(false);
            return true;
        }
        if (!c.stack->firmware_loaded()) return false;  // sem firmware verificado, nao liga
        c.stack->set_powered(true);
        if (c.transport && c.transport->state() == bthci::TransportState::IDLE) {
            if (!c.transport->start()) { c.stack->set_powered(false); return false; }
        }
        return true;
    }
    if (kstd::streq(action, "bt_discoverable")) {
        if (!c.transport || !c.transport->ready()) return false;
        if (!c.transport->set_discoverable(!c.discoverable)) return false;
        c.discoverable = !c.discoverable;
        return true;
    }
    if (kstd::streq(action, "bt_scan")) {
        if (!c.transport || !c.stack || !c.stack->powered()) return false;
        return c.transport->start_inquiry(8);
    }
    if (kstd::streq(action, "bt_confirm_yes")) {
        if (!c.ssp) return false;
        return c.ssp->confirm_pairing(true, now_ms);
    }
    if (kstd::streq(action, "bt_confirm_no")) {
        if (!c.ssp) return false;
        return c.ssp->confirm_pairing(false, now_ms);
    }
    if (kstd::streq(action, "bt_hfp_answer")) {
        if (!c.hfp) return false;
        return c.hfp->answer();
    }
    if (kstd::streq(action, "bt_hfp_hangup")) {
        if (!c.hfp) return false;
        return c.hfp->hangup();
    }
    const char* prefixes[3] = {"bt_pair:", "bt_connect:", "bt_forget:"};
    for (int k = 0; k < 3; ++k) {
        if (!kstd::starts_with(action, prefixes[k])) continue;
        uint8_t addr[6];
        if (!parse_hex12(action + kstd::strlen(prefixes[k]), addr)) return false;
        if (k == 0) {  // parear (SSP com confirmacao numerica)
            if (!c.ssp || !c.stack || !c.stack->powered()) return false;
            if (!c.transport || !c.transport->ready()) return false;  // sem transporte HCI, nao parea
            // O peer precisa ter sido descoberto (lista do inquiry) e
            // nenhum pareamento pode estar em curso.
            bool discovered = false;
            for (int i = 0; i < c.transport->hci().peer_count(); ++i) {
                const bt::Peer& p = c.transport->hci().peer(i);
                bool eq = true;
                for (int j = 0; j < 6; ++j) if (p.addr[j] != addr[j]) eq = false;
                if (eq) { discovered = true; break; }
            }
            if (!discovered) return false;
            if (!c.ssp->pairing_allowed()) return false;
            return c.ssp->start_pairing(addr);
        }
        if (k == 1) {  // reconectar um pareado salvo
            if (!c.ssp || !c.saved) return false;
            if (!c.stack || !c.stack->powered()) return false;
            if (!c.transport || !c.transport->ready()) return false;
            if (!c.saved->has(addr)) return false;  // so pareado salvo reconecta
            uint8_t key[16];
            uint8_t type = 0;
            for (int i = 0; i < c.saved->count(); ++i) {
                const btsaved::Saved& e = c.saved->entry(i);
                bool eq = true;
                for (int j = 0; j < 6; ++j) if (e.addr[j] != addr[j]) eq = false;
                if (eq) { type = e.key_type; break; }
            }
            if (!c.saved->key_for(addr, key)) return false;
            if (!c.ssp->restore_key(addr, key, type)) {
                secure_zero(key, sizeof(key));
                return false;
            }
            secure_zero(key, sizeof(key));
            return c.ssp->start_pairing(addr);
        }
        // esquecer: desconecta e limpa as maquinas, some a chave da
        // RAM, do SSP e do store (com o slot zerado antes de remover).
        teardown_peer(c, addr);
        if (c.ssp) c.ssp->forget(addr);
        if (c.saved) return c.saved->forget(addr, now_ms);
        return true;
    }
    return false;
}

}  // namespace btui
