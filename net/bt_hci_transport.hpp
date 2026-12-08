#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Transporte HCI Bluetooth sobre USB.
//
// Liga a deteccao (btdet::Controller READY) ao parser HCI da v2.0
// (bt::HciController, arch/bt_hci.hpp). O transporte e a fronteira com o
// hardware: comandos HCI vao pelo endpoint de controle (USB Control,
// endpoint 0) e eventos chegam pelo endpoint de interrupcao IN; dados
// ACL vao pelos endpoints bulk. A implementacao REAL desses endpoints
// (xHCI: transfer rings, TRBs) nao existe nesta entrega — a interface
// UsbHciIo e onde ela entra. Nos testes, o FakeUsb responde com eventos
// HCI sinteticos validos (Command Complete de Reset / Read Local
// Version / Read BD_ADDR), o que prova o fluxo ponta a ponta.
//
// O que NAO esta aqui: pareamento SSP, A2DP-Sink, HFP, LE. Ver
// INTEGRACAO.md §6.
//
// Freestanding: "../include/types.hpp", "bt_detect.hpp" e
// "../arch/bt_hci.hpp" (symlink de harness; na v2.1, o arquivo real).

#include "../include/types.hpp"
#include "bt_detect.hpp"
#include "../arch/bt_hci.hpp"

namespace bthci {

// Operacoes USB que o transporte precisa. O driver xHCI real implementa
// estas 3; o FakeUsb dos testes tambem.
struct UsbHciIo {
    void* ctx = nullptr;
    // Envia um comando HCI (pacote ja montado por bt::HciController).
    bool (*control_out)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;
    // Le um evento HCI pendente do endpoint de interrupcao. False = nenhum.
    bool (*interrupt_in)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
    // Envia um pacote ACL (dados) pelo endpoint bulk OUT.
    bool (*bulk_out)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;
};

enum class TransportState : uint8_t {
    IDLE = 0,
    RESETTING,
    READING_VERSION,
    READING_ADDR,
    READY,
    FAILED,
};

inline const char* transport_state_name(TransportState s) {
    switch (s) {
        case TransportState::IDLE: return "ocioso";
        case TransportState::RESETTING: return "resetando";
        case TransportState::READING_VERSION: return "lendo versao";
        case TransportState::READING_ADDR: return "lendo endereco";
        case TransportState::READY: return "pronto";
        case TransportState::FAILED: return "falhou";
        default: return "?";
    }
};

// Gerente do transporte. Um unico dono por controlador. A sequencia de
// inicializacao e a do Core Spec: Reset -> Read Local Version ->
// Read BD_ADDR -> (opcional) Write Scan Enable. Cada passo so avanca
// quando o evento Command Complete correspondente chega via pump().
class Transport {
public:
    void bind(btdet::Controller* ctl, UsbHciIo* io) {
        ctl_ = ctl;
        io_ = io;
        reset();
    }

    void reset() {
        hci_.reset_state();
        state_ = TransportState::IDLE;
        pending_op_ = 0;
        last_error_[0] = 0;
    }

    TransportState state() const { return state_; }
    bt::HciController& hci() { return hci_; }
    const bt::HciController& hci() const { return hci_; }
    const char* last_error() const { return last_error_; }
    bool ready() const { return state_ == TransportState::READY; }

    // Inicia a sequencia: exige controlador READY/NO_TRANSPORT e IO
    // com control_out. Envia Reset e aguarda o evento via pump().
    bool start() {
        if (!ctl_ || !io_ || !io_->control_out || !io_->interrupt_in)
            return fail("transporte HCI incompleto");
        if (ctl_->state != btdet::State::READY && ctl_->state != btdet::State::NO_TRANSPORT)
            return fail("controlador Bluetooth nao esta pronto");
        uint8_t cmd[4];
        size_t n = bt::HciController::cmd_reset(cmd);
        if (!io_->control_out(io_->ctx, cmd, n)) return fail("falha ao enviar Reset");
        pending_op_ = bt::HCI_OP_RESET;
        state_ = TransportState::RESETTING;
        return true;
    }

    // Processa eventos pendentes e avanca a sequencia. Deve ser chamado
    // pelo loop (ou pelo poll da Central) ate READY ou FAILED.
    // [WIFI-BT 2026-12-08] C1 P2-7: o transporte guarda o opcode do
    // comando pendente e so aceita o Command Complete correspondente.
    // Um Complete repetido/antigo (outro opcode) e ignorado, sem
    // avancar a maquina nem fixar versao/endereco forjados. Um Complete
    // com status != 0 falha SO o passo (o estado e mantido e o erro
    // fica em last_error()); so a falha do Reset mata o transporte —
    // sem Reset nao ha sequencia.
    bool pump() {
        if (state_ == TransportState::IDLE || state_ == TransportState::READY ||
            state_ == TransportState::FAILED)
            return state_ == TransportState::READY;
        uint8_t buf[260];
        size_t len = 0;
        if (!io_->interrupt_in(io_->ctx, buf, sizeof(buf), &len)) return true; // aguardando
        if (!hci_.feed_event(buf, len)) return fail("evento HCI invalido");
        if (!hci_.last_was_complete()) return true;  // nao e Complete: nada a casar
        if (hci_.last_complete_op() != pending_op_) return true;  // Complete de outro comando: ignora
        if (hci_.last_status() != 0) {
            kstd::strcpy_safe(last_error_, "controlador respondeu erro HCI no passo", sizeof(last_error_));
            if (state_ == TransportState::RESETTING) {
                state_ = TransportState::FAILED;
                return false;
            }
            return false;  // passo falhou; estado mantido para retry pelo chamador
        }
        if (state_ == TransportState::RESETTING && hci_.ready()) {
            uint8_t cmd[4];
            size_t n = bt::HciController::cmd_read_local_version(cmd);
            if (!io_->control_out(io_->ctx, cmd, n)) return fail("falha ao enviar Read Local Version");
            pending_op_ = bt::HCI_OP_READ_LOCAL_VERSION;
            state_ = TransportState::READING_VERSION;
            return true;
        }
        if (state_ == TransportState::READING_VERSION && hci_.hci_version() != 0) {
            uint8_t cmd[4];
            size_t n = bt::HciController::cmd_read_bd_addr(cmd);
            if (!io_->control_out(io_->ctx, cmd, n)) return fail("falha ao enviar Read BD_ADDR");
            pending_op_ = bt::HCI_OP_READ_BD_ADDR;
            state_ = TransportState::READING_ADDR;
            return true;
        }
        if (state_ == TransportState::READING_ADDR && hci_.has_bd_addr()) {
            if (ctl_) {
                for (int i = 0; i < 6; ++i) ctl_->bd_addr[i] = hci_.bd_addr()[i];
                ctl_->has_addr = true;
                ctl_->hci_version = hci_.hci_version();
                ctl_->state = btdet::State::READY;
            }
            pending_op_ = 0;
            state_ = TransportState::READY;
            return true;
        }
        return true;
    }

    // Reenvia o comando do passo corrente apos uma falha de status
    // (pump() devolveu false sem matar o transporte). false quando nao
    // ha passo pendente ou o envio falhou. O chamador decide quantas
    // vezes tenta; sem retry, o transporte fica no passo falhado.
    bool retry_step() {
        if (!ctl_ || !io_ || !io_->control_out) return false;
        uint8_t cmd[4];
        size_t n = 0;
        switch (state_) {
            case TransportState::RESETTING:
                n = bt::HciController::cmd_reset(cmd);
                pending_op_ = bt::HCI_OP_RESET;
                break;
            case TransportState::READING_VERSION:
                n = bt::HciController::cmd_read_local_version(cmd);
                pending_op_ = bt::HCI_OP_READ_LOCAL_VERSION;
                break;
            case TransportState::READING_ADDR:
                n = bt::HciController::cmd_read_bd_addr(cmd);
                pending_op_ = bt::HCI_OP_READ_BD_ADDR;
                break;
            default: return false;
        }
        if (n == 0) return false;
        return io_->control_out(io_->ctx, cmd, n);
    }

    // Inicia uma varredura (inquiry) quando READY. Os pares aparecem em
    // hci().peers() via eventos Inquiry Result / RSSI.
    bool start_inquiry(uint8_t duration_1280ms = 8) {
        if (state_ != TransportState::READY) return fail("transporte nao esta pronto");
        uint8_t cmd[9];
        size_t n = bt::HciController::cmd_inquiry(duration_1280ms, 0, cmd);
        if (!io_->control_out(io_->ctx, cmd, n)) return fail("falha ao enviar Inquiry");
        return true;
    }

    // Liga o modo detectavel/conectavel (Write Scan Enable: 0x03 = ambos).
    bool set_discoverable(bool on) {
        if (state_ != TransportState::READY) return fail("transporte nao esta pronto");
        uint8_t cmd[5];
        size_t n = bt::HciController::cmd_write_scan_enable(on ? 0x03 : 0x00, cmd);
        if (!io_->control_out(io_->ctx, cmd, n)) return fail("falha ao enviar Write Scan Enable");
        return true;
    }

private:
    bool fail(const char* msg) {
        kstd::strcpy_safe(last_error_, msg, sizeof(last_error_));
        state_ = TransportState::FAILED;
        return false;
    }

    btdet::Controller* ctl_ = nullptr;
    UsbHciIo* io_ = nullptr;
    bt::HciController hci_{};
    TransportState state_ = TransportState::IDLE;
    // Opcode do comando aguardado (C1 P2-7): so o Complete com este
    // opcode avanca a sequencia.
    uint16_t pending_op_ = 0;
    char last_error_[96] = "";
};

// ---- Backend USB simulado (so para testes do host) -------------------
// Responde a cada comando com o Command Complete correspondente, no
// layout exato que bt::HciController::feed_event (v2.0) le:
//   [0]=0x0E (evt) [1]=plen [2]=num_hci(1) [3..4]=opcode LE [5]=status
//   [6..]=parametros (p = pkt+2: p[4]=hci_ver, p[8..9]=manufacturer,
//   p[4..9]=bd_addr).
// Reset -> status 0; Read Local Version -> HCI 5.3 (12), fabricante
// 0x0002; Read BD_ADDR -> 00:11:22:33:44:55. Os eventos sao enfileirados
// em ordem e devolvidos um por chamada de interrupt_in. Nenhum USB real
// e tocado. Nota: bt::HciController::build_cmd NAO inclui o byte de tipo
// HCI 0x01 (H4) — o pacote aqui e [opcode_lo][opcode_hi][plen][params].
struct FakeUsb {
    uint8_t last_cmd[16] = {};
    size_t last_cmd_len = 0;
    uint8_t events[4][32] = {};
    size_t event_lens[4] = {};
    int n_events = 0;
    int next_event = 0;

    static bool control_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeUsb* f = static_cast<FakeUsb*>(ctx);
        if (!pkt || len < 3 || len > sizeof(f->last_cmd)) return false;
        for (size_t i = 0; i < len; ++i) f->last_cmd[i] = pkt[i];
        f->last_cmd_len = len;
        if (f->n_events >= 4) return false;
        uint16_t op = static_cast<uint16_t>(pkt[0] | (static_cast<uint16_t>(pkt[1]) << 8));
        uint8_t* e = f->events[f->n_events];
        size_t el = 0;
        e[0] = 0x0E; e[2] = 0x01; e[3] = pkt[0]; e[4] = pkt[1]; e[5] = 0x00;
        if (op == bt::HCI_OP_READ_LOCAL_VERSION) {
            e[1] = 12;
            e[6] = 12;              // hci_ver 5.3
            e[7] = 0x00; e[8] = 0x00; // hci_rev
            e[9] = 0x00;            // lmp_ver
            e[10] = 0x02; e[11] = 0x00; // manufacturer 0x0002
            e[12] = 0x00; e[13] = 0x00; // lmp_subver
            el = 14;
        } else if (op == bt::HCI_OP_READ_BD_ADDR) {
            e[1] = 10;
            e[6] = 0x55; e[7] = 0x44; e[8] = 0x33; e[9] = 0x22; e[10] = 0x11; e[11] = 0x00;
            el = 12;
        } else {
            // Reset, Write Scan Enable, Inquiry (Command Status chega
            // como Complete generico aqui; o Inquiry real usa Status).
            e[1] = 4;
            el = 6;
        }
        f->event_lens[f->n_events] = el;
        f->n_events++;
        return true;
    }
    static bool interrupt_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        FakeUsb* f = static_cast<FakeUsb*>(ctx);
        if (f->next_event >= f->n_events) return false;
        size_t n = f->event_lens[f->next_event];
        if (n == 0 || n > cap) return false;
        for (size_t i = 0; i < n; ++i) buf[i] = f->events[f->next_event][i];
        *out_len = n;
        f->next_event++;
        return true;
    }
    static bool bulk_fn(void* ctx, const uint8_t* pkt, size_t len) {
        (void)ctx; (void)pkt; (void)len;
        return true;
    }
    UsbHciIo io() {
        UsbHciIo u{};
        u.ctx = this;
        u.control_out = &control_fn;
        u.interrupt_in = &interrupt_fn;
        u.bulk_out = &bulk_fn;
        return u;
    }
};

} // namespace bthci
