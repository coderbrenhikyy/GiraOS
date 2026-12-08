#pragma once
// [§4 GiraOS v2.4 — CONGELADO] v2.5: o xHCI ja faz bulk (pendrives, arch/usb_msc.hpp), mas este
// driver ainda nao esta ligado a ele (falta isocrono e a ligacao de endpoints de classe).
// NAO anunciar Bluetooth/Wi-Fi como funcionais ate T-31 implementar xHCI bulk/isoc real.
#define GIRAOS_FROZEN_MISSING_TRANSPORT 1
// GiraOS Elite v2.2 — Transporte USB HCI real para Bluetooth (btusb).
//
// Fecha a lacuna que a v2.1 deixou aberta em `net/bt_hci_transport.hpp`
// ("a implementacao REAL desses endpoints (xHCI: transfer rings, TRBs)
// nao existe nesta entrega") e em `INTEGRACAO.md` §6 item 2. O que
// existe aqui:
//
//   * `parse_config_descriptor()`: le o descritor de configuracao USB
//     do dongle e extrai a interface HCI (classe E0/sub 01/proto 01,
//     Bluetooth Core Spec Vol 4 Part B) com seus endpoints —
//     interrupcao IN (eventos), bulk IN/OUT (ACL) e, quando presentes,
//     isocronos IN/OUT (SCO). Sem endpoint bulk, nao ha ACL; sem
//     interrupcao, nao ha eventos: o parse recusa esses casos.
//   * `BtUsb`: adapta um `BtUsbIo` (o lado USB) ao `bthci::UsbHciIo`
//     (o lado HCI da v2.1), com o layout de pacotes do transporte USB
//     Bluetooth: comandos HCI vao no estagio de dados de uma
//     transferencia de controle EP0 (bmRequestType 0x20, bRequest 0,
//     wIndex = numero da interface, dados = pacote HCI SEM o byte de
//     tipo H4 0x01 — o mesmo layout que `bt::HciController::build_cmd`
//     ja produz); eventos chegam no endpoint de interrupcao IN e
//     pacotes ACL nos endpoints bulk, tambem sem byte H4.
//   * `send_acl()` / `recv_acl()`: empacotamento HCI ACL
//     (`bt::build_acl_packet` / `parse_acl_packet`) com remontagem de
//     pacotes fragmentados (PB = continuacao) e teto de 4096 bytes
//     por pacote remontado (acima disso, descarta e conta).
//   * `XhciBtOps`: a costura com o xHCI REAL. O `xhci::Controller`
//     da v2.1 so configura endpoints de interrupcao HID (`add_hid`);
//     nao ha bulk nem isocrono la. Esta interface diz exatamente o
//     que o xHCI precisa ganhar (controle generico, Configure Endpoint
//     para bulk/interrupcao/isocrono, enqueue de transferencias) para
//     o `BtUsb` falar com hardware de verdade — e trabalho de
//     integracao do coordenador, NAO afirmado como pronto aqui. O
//     `BtUsb` e completo dado um `BtUsbIo`; quem implementa o
//     `BtUsbIo` sobre o xHCI e o `XhciBtOps`.
//
// O que NAO esta aqui (honesto): o audio SCO (HFP) precisa de
// endpoints isocronos, que o xHCI v2.1 nao tem — `has_sco()` diz se
// o dongle os oferece, mas o transporte de audio SCO so existe
// quando o xHCI ganhar isocrono. O plano de controle do HFP
// (RFCOMM/AT) vive em `net/bt_profiles.hpp` e nao precisa de SCO.
//
// Freestanding: "../include/types.hpp", "bt_hci.hpp" e
// "../net/bt_hci_transport.hpp".
#include "../include/types.hpp"
#include "bt_hci.hpp"
#include "../net/bt_hci_transport.hpp"

namespace btusb {

// ------------------------------------------------------------------ endpoints
struct Endpoint {
    uint8_t addr = 0;       // endereco com bit 7 = IN
    uint8_t attr = 0;       // bits 0-1: 1=isocrono, 2=bulk, 3=interrupcao
    uint16_t mps = 0;       // wMaxPacketSize (bits 0-10)
    uint8_t interval = 0;   // bInterval
    bool present = false;
    bool is_in() const { return (addr & 0x80) != 0; }
    uint8_t num() const { return static_cast<uint8_t>(addr & 0x0F); }
};

struct EndpointSet {
    uint8_t iface = 0;      // numero da interface HCI
    bool found = false;     // achou interface HCI com endpoints minimos
    Endpoint evt_in{};      // interrupcao IN: eventos HCI
    Endpoint acl_in{};      // bulk IN: ACL do controlador
    Endpoint acl_out{};     // bulk OUT: ACL para o controlador
    Endpoint sco_in{};      // isocrono IN: SCO (opcional)
    Endpoint sco_out{};     // isocrono OUT: SCO (opcional)
    bool has_sco() const { return sco_in.present && sco_out.present; }
};

// Descritores USB (tipos): 2=configuracao, 4=interface, 5=endpoint.
inline bool parse_config_descriptor(const uint8_t* d, size_t n, EndpointSet& out) {
    out = EndpointSet{};
    if (!d || n < 9 || d[0] < 9 || d[1] != 2) return false;
    // Varre os descritores: procura a interface HCI (classe E0/01/01).
    // O fallback para dongles que declaram a classe so no descritor de
    // dispositivo vive em `parse_config_descriptor_dev_class()`.
    bool in_hci_iface = false;
    uint8_t cur_iface = 0;
    size_t i = 0;
    while (i + 2 <= n) {
        uint8_t len = d[i], type = d[i + 1];
        if (len < 2 || i + len > n) break;
        if (type == 4 && len >= 9) {
            cur_iface = d[i + 2];
            uint8_t cls = d[i + 5], sub = d[i + 6], proto = d[i + 7];
            in_hci_iface = (cls == 0xE0 && sub == 0x01 && proto == 0x01);
            if (in_hci_iface) {
                out.iface = cur_iface;
                out.found = true;
            }
        } else if (type == 5 && len >= 7 && in_hci_iface) {
            Endpoint ep{};
            ep.addr = d[i + 2];
            ep.attr = static_cast<uint8_t>(d[i + 3] & 0x03);
            ep.mps = static_cast<uint16_t>((d[i + 4] | (d[i + 5] << 8)) & 0x07FF);
            ep.interval = d[i + 6];
            ep.present = true;
            if (ep.attr == 3 && ep.is_in() && !out.evt_in.present) out.evt_in = ep;
            else if (ep.attr == 2 && ep.is_in() && !out.acl_in.present) out.acl_in = ep;
            else if (ep.attr == 2 && !ep.is_in() && !out.acl_out.present) out.acl_out = ep;
            else if (ep.attr == 1 && ep.is_in() && !out.sco_in.present) out.sco_in = ep;
            else if (ep.attr == 1 && !ep.is_in() && !out.sco_out.present) out.sco_out = ep;
        }
        i += len;
    }
    if (!out.found) return false;
    // Minimo para HCI sobre USB: interrupcao IN + bulk IN + bulk OUT.
    if (!out.evt_in.present || !out.acl_in.present || !out.acl_out.present) {
        out.found = false;
        return false;
    }
    if (out.evt_in.mps == 0 || out.acl_in.mps == 0 || out.acl_out.mps == 0) {
        out.found = false;
        return false;
    }
    return true;
}

// Fallback: dongle cuja classe HCI esta so no descritor de dispositivo
// (E0/01/01) e cuja interface 0 nao repete a classe. Reaproveita o
// parse acima tratando a interface 0 como HCI. `dev_class/sub/proto`
// sao os do descritor de dispositivo.
inline bool parse_config_descriptor_dev_class(const uint8_t* d, size_t n,
                                              uint8_t dev_cls, uint8_t dev_sub, uint8_t dev_proto,
                                              EndpointSet& out) {
    if (parse_config_descriptor(d, n, out)) return true;
    if (!(dev_cls == 0xE0 && dev_sub == 0x01 && dev_proto == 0x01)) return false;
    out = EndpointSet{};
    if (!d || n < 9) return false;
    bool in_iface0 = false;
    size_t i = 0;
    while (i + 2 <= n) {
        uint8_t len = d[i], type = d[i + 1];
        if (len < 2 || i + len > n) break;
        if (type == 4 && len >= 9) {
            in_iface0 = (d[i + 2] == 0);
            if (in_iface0) { out.iface = 0; out.found = true; }
        } else if (type == 5 && len >= 7 && in_iface0) {
            Endpoint ep{};
            ep.addr = d[i + 2];
            ep.attr = static_cast<uint8_t>(d[i + 3] & 0x03);
            ep.mps = static_cast<uint16_t>((d[i + 4] | (d[i + 5] << 8)) & 0x07FF);
            ep.interval = d[i + 6];
            ep.present = true;
            if (ep.attr == 3 && ep.is_in() && !out.evt_in.present) out.evt_in = ep;
            else if (ep.attr == 2 && ep.is_in() && !out.acl_in.present) out.acl_in = ep;
            else if (ep.attr == 2 && !ep.is_in() && !out.acl_out.present) out.acl_out = ep;
            else if (ep.attr == 1 && ep.is_in() && !out.sco_in.present) out.sco_in = ep;
            else if (ep.attr == 1 && !ep.is_in() && !out.sco_out.present) out.sco_out = ep;
        }
        i += len;
    }
    if (!out.found || !out.evt_in.present || !out.acl_in.present || !out.acl_out.present) {
        out = EndpointSet{};
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ IO USB
// Operacoes USB que o transporte HCI precisa. O driver xHCI real (via
// `XhciBtOps`, abaixo) implementa estas 4; o `FakeBtUsbIo` dos testes
// tambem. `control_out` e a transferencia de controle EP0 do comando
// HCI (wIndex = interface HCI); `interrupt_in` entrega UM evento por
// chamada (false = nenhum pendente); `bulk_out`/`bulk_in` carregam
// pacotes ACL inteiros (sem byte H4).
struct BtUsbIo {
    void* ctx = nullptr;
    bool (*control_out)(void* ctx, uint8_t iface, const uint8_t* pkt, size_t len) = nullptr;
    bool (*interrupt_in)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
    bool (*bulk_out)(void* ctx, const uint8_t* pkt, size_t len) = nullptr;
    bool (*bulk_in)(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
};

// Costura com o xHCI real (trabalho de integracao — ver cabecalho).
//   * control: transferencia de controle EP0 (rt/req/val/idx/len/buf),
//     como `xhci::Controller::control()` (hoje privada e so usada
//     para descritores HID); precisa virar operacao generica.
//   * config_endpoint: Configure Endpoint (TRB_CONFIG_EP) para um
//     endpoint bulk (type 2), interrupcao (3) ou isocrono (1), com
//     MPS e intervalo — hoje o xHCI so faz isto para HID (`add_hid`).
//   * transfer_in/transfer_out: enfileira TRBs Normal no anel do
//     endpoint e aguarda o Transfer Event (com o mesmo `wait_event`
//     do xHCI). Sem estas tres operacoes nao ha btusb em hardware:
//     o `BtUsb` nao inventa TRBs.
struct XhciBtOps {
    void* ctx = nullptr;
    bool (*control)(void* ctx, uint8_t slot, uint8_t rt, uint8_t req, uint16_t val,
                    uint16_t idx, uint16_t len, void* buf) = nullptr;
    bool (*config_endpoint)(void* ctx, uint8_t slot, uint8_t dci, uint8_t ep_addr,
                            uint16_t mps, uint8_t type, uint8_t interval) = nullptr;
    bool (*transfer_in)(void* ctx, uint8_t slot, uint8_t dci, uint8_t* buf,
                        uint16_t len, uint16_t* got) = nullptr;
    bool (*transfer_out)(void* ctx, uint8_t slot, uint8_t dci, const uint8_t* buf,
                         uint16_t len) = nullptr;
};

// ------------------------------------------------------------------ transporte
class BtUsb {
public:
    static constexpr size_t MAX_ACL = 1021;   // maior payload ACL no USB BT
    static constexpr size_t MAX_REASM = 4096; // teto do pacote remontado

    void bind(BtUsbIo* io, uint8_t iface) {
        io_ = io;
        iface_ = iface;
        reset_stats();
    }
    bool bound() const { return io_ != nullptr; }
    uint8_t iface() const { return iface_; }
    uint32_t acl_sent() const { return acl_sent_; }
    uint32_t acl_received() const { return acl_received_; }
    uint32_t acl_dropped() const { return acl_dropped_; }
    const char* last_error() const { return error_; }

    // Adapta este transporte ao `bthci::UsbHciIo` da v2.1, para ligar
    // ao `bthci::Transport` (Reset -> Versao -> BD_ADDR) sem mudar
    // nada nele. O `ctx` do `UsbHciIo` e este `BtUsb`.
    bthci::UsbHciIo hci_io() {
        bthci::UsbHciIo u{};
        u.ctx = this;
        u.control_out = &control_thunk;
        u.interrupt_in = &interrupt_thunk;
        u.bulk_out = &bulk_thunk;
        return u;
    }

    // Envia um pacote ACL (payload ja e o conteudo L2CAP). Recusa
    // payload maior que MAX_ACL: o chamador fragmenta (L2CAP).
    bool send_acl(uint16_t handle, uint8_t pb, uint8_t bc, const uint8_t* payload, uint16_t plen) {
        if (!io_ || !io_->bulk_out) return fail("BtUsb sem IO bulk");
        if (plen > MAX_ACL) return fail("pacote ACL maior que o maximo USB");
        uint8_t buf[4 + MAX_ACL];
        size_t n = bt::build_acl_packet(handle, pb, bc, payload, plen, buf, sizeof(buf));
        if (n == 0) return fail("falha ao montar pacote ACL");
        if (!io_->bulk_out(io_->ctx, buf, n)) return fail("bulk OUT falhou");
        ++acl_sent_;
        return true;
    }

    // Recebe UM pacote ACL completo (com remontagem de fragmentos).
    // Devolve false quando nao ha pacote completo pendente (nao e erro:
    // `last_error()` fica vazio nesse caso). A completude e decidida
    // pelo comprimento L2CAP dentro do payload (4 + length): um
    // primeiro fragmento curto fica guardado em `reasm_` ate a
    // continuacao completar o pacote, e so entao e entregue — o
    // ponteiro devolvido aponta para o buffer interno de remontagem
    // nesse caso (copie antes do proximo `recv_acl()`). Pacotes cujo
    // payload nao parece L2CAP (menos de 4 bytes) sao entregues como
    // estao. Fragmento de continuacao sem inicio, ou pacote que
    // ultrapassa MAX_REASM, e descartado e contado em `acl_dropped_`.
    bool recv_acl(uint16_t* handle_out, const uint8_t** payload_out, uint16_t* plen_out) {
        if (!io_ || !io_->bulk_in) return false;
        uint8_t buf[4 + MAX_ACL];
        size_t len = 0;
        if (!io_->bulk_in(io_->ctx, buf, sizeof(buf), &len)) return false;
        bt::AclPacket pkt{};
        if (!bt::parse_acl_packet(buf, len, pkt)) { ++acl_dropped_; return false; }
        if (pkt.payload_len == 0) return false;
        if (pkt.pb_flag == 1) {  // continuacao
            if (!reasm_active_ || pkt.handle != reasm_handle_) { ++acl_dropped_; return false; }
            if (reasm_len_ + pkt.payload_len > MAX_REASM) {
                reasm_active_ = false;
                ++acl_dropped_;
                return false;
            }
            memcpy(reasm_ + reasm_len_, pkt.payload, pkt.payload_len);
            reasm_len_ += pkt.payload_len;
            if (!reasm_complete()) return false;  // ainda faltam fragmentos
            uint16_t h = reasm_handle_;
            reasm_active_ = false;
            ++acl_received_;
            if (handle_out) *handle_out = h;
            if (payload_out) *payload_out = reasm_;
            if (plen_out) *plen_out = static_cast<uint16_t>(reasm_len_);
            return true;
        }
        // Primeiro fragmento (pb 0 ou 2).
        if (pkt.payload_len > MAX_REASM) { ++acl_dropped_; return false; }
        memcpy(reasm_, pkt.payload, pkt.payload_len);
        reasm_len_ = pkt.payload_len;
        reasm_handle_ = pkt.handle;
        if (reasm_complete()) {
            reasm_active_ = false;
            return deliver(pkt.handle, reasm_, static_cast<uint16_t>(reasm_len_),
                           handle_out, payload_out, plen_out);
        }
        // Fragmentado: guarda o inicio e aguarda a continuacao.
        reasm_active_ = true;
        return false;
    }

    // O pacote entregue por `recv_acl()` era de fato o ultimo
    // fragmento? O chamador L2CAP usa isto: se o comprimento L2CAP
    // disser que faltam bytes, ele chama `recv_acl()` de novo e
    // concatena via `reasm_buffer()`/`reasm_len()`.
    bool reasm_active() const { return reasm_active_; }
    const uint8_t* reasm_buffer() const { return reasm_; }
    size_t reasm_len() const { return reasm_len_; }
    void reasm_reset() { reasm_active_ = false; reasm_len_ = 0; }

private:
    // Completo quando o buffer tem o cabecalho L2CAP (4 bytes) e
    // todos os bytes que ele anuncia, ou quando nao ha cabecalho
    // L2CAP para conferir (payload < 4 bytes: entrega como esta).
    bool reasm_complete() const {
        if (reasm_len_ < 4) return true;
        uint16_t want = static_cast<uint16_t>(reasm_[0] | (reasm_[1] << 8));
        return reasm_len_ >= static_cast<size_t>(4 + want);
    }
    bool deliver(uint16_t handle, const uint8_t* payload, uint16_t plen,
                 uint16_t* handle_out, const uint8_t** payload_out, uint16_t* plen_out) {
        ++acl_received_;
        if (handle_out) *handle_out = handle;
        if (payload_out) *payload_out = payload;
        if (plen_out) *plen_out = plen;
        return true;
    }
    bool fail(const char* msg) {
        kstd::strcpy_safe(error_, msg, sizeof(error_));
        return false;
    }
    void reset_stats() {
        acl_sent_ = acl_received_ = acl_dropped_ = 0;
        reasm_active_ = false;
        reasm_len_ = 0;
        error_[0] = 0;
    }
    static bool control_thunk(void* ctx, const uint8_t* pkt, size_t len) {
        BtUsb* self = static_cast<BtUsb*>(ctx);
        if (!self->io_ || !self->io_->control_out) return false;
        return self->io_->control_out(self->io_->ctx, self->iface_, pkt, len);
    }
    static bool interrupt_thunk(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        BtUsb* self = static_cast<BtUsb*>(ctx);
        if (!self->io_ || !self->io_->interrupt_in) return false;
        return self->io_->interrupt_in(self->io_->ctx, buf, cap, out_len);
    }
    static bool bulk_thunk(void* ctx, const uint8_t* pkt, size_t len) {
        BtUsb* self = static_cast<BtUsb*>(ctx);
        if (!self->io_ || !self->io_->bulk_out) return false;
        return self->io_->bulk_out(self->io_->ctx, pkt, len);
    }

    BtUsbIo* io_ = nullptr;
    uint8_t iface_ = 0;
    uint32_t acl_sent_ = 0, acl_received_ = 0, acl_dropped_ = 0;
    char error_[96] = "";
    // Remontagem ACL.
    uint8_t reasm_[MAX_REASM]{};
    size_t reasm_len_ = 0;
    uint16_t reasm_handle_ = 0;
    bool reasm_active_ = false;
};

// ------------------------------------------------------------------ fake USB
// Dongle Bluetooth simulado (so para testes do host). Responde aos
// comandos HCI com Command Complete sinteticos validos (mesmo layout
// do `FakeUsb` da v2.1), registra os pacotes ACL enviados e entrega
// pacotes ACL enfileirados pelo teste. Nenhum USB real e tocado.
// O descritor de configuracao sintetico (`config_descriptor()`) e o
// de um dongle tipico: interface HCI E0/01/01 com interrupcao IN
// 0x81, bulk IN 0x82, bulk OUT 0x02, isocrono IN 0x83 / OUT 0x03.
struct FakeBtUsbIo {
    uint8_t last_cmd[16] = {};
    size_t last_cmd_len = 0;
    uint8_t events[8][32] = {};
    size_t event_lens[8] = {};
    int n_events = 0, next_event = 0;
    uint8_t last_acl[4 + BtUsb::MAX_ACL] = {};
    size_t last_acl_len = 0;
    uint32_t acl_out_count = 0;
    // Fila de pacotes ACL a entregar no bulk IN (enfileirados pelo teste).
    uint8_t acl_in_queue[4][4 + BtUsb::MAX_ACL] = {};
    size_t acl_in_lens[4] = {};
    int acl_in_n = 0, acl_in_next = 0;

    // Descritor de configuracao sintetico (53 bytes): config + iface +
    // 5 endpoints. `out` recebe os bytes; devolve o comprimento.
    // (Correcao 2026-12-06: o wTotalLength era 37, errado — o
    // descritor tem 9 + 9 + 5*7 = 53 bytes; o teste flagrou.)
    static size_t config_descriptor(uint8_t* out, size_t cap) {
        static const uint8_t kDesc[] = {
            9, 2, 53, 0, 1, 1, 0, 0x80, 250,          // configuracao (wTotalLength = 53)
            9, 4, 0, 0, 5, 0xE0, 0x01, 0x01, 0,       // interface HCI
            7, 5, 0x81, 3, 16, 0, 1,                  // interrupcao IN
            7, 5, 0x82, 2, 64, 0, 0,                  // bulk IN
            7, 5, 0x02, 2, 64, 0, 0,                  // bulk OUT
            7, 5, 0x83, 1, 64, 0, 1,                  // isocrono IN (SCO)
            7, 5, 0x03, 1, 64, 0, 1,                  // isocrono OUT (SCO)
        };
        size_t n = sizeof(kDesc);
        if (n > cap) return 0;
        memcpy(out, kDesc, n);
        return n;
    }

    void enqueue_acl_in(const uint8_t* pkt, size_t len) {
        if (acl_in_n >= 4 || len > sizeof(acl_in_queue[0])) return;
        memcpy(acl_in_queue[acl_in_n], pkt, len);
        acl_in_lens[acl_in_n] = len;
        ++acl_in_n;
    }
    // Enfileira um evento HCI arbitrario no endpoint de interrupcao
    // (ex.: eventos SSP gerados pelo teste).
    void enqueue_event(const uint8_t* pkt, size_t len) {
        if (n_events >= 8 || len > sizeof(events[0])) return;
        memcpy(events[n_events], pkt, len);
        event_lens[n_events] = len;
        ++n_events;
    }

    static bool control_fn(void* ctx, uint8_t /*iface*/, const uint8_t* pkt, size_t len) {
        FakeBtUsbIo* f = static_cast<FakeBtUsbIo*>(ctx);
        if (!pkt || len < 3 || len > sizeof(f->last_cmd)) return false;
        memcpy(f->last_cmd, pkt, len);
        f->last_cmd_len = len;
        if (f->n_events >= 8) return false;
        uint16_t op = static_cast<uint16_t>(pkt[0] | (static_cast<uint16_t>(pkt[1]) << 8));
        uint8_t* e = f->events[f->n_events];
        size_t el = 0;
        e[0] = 0x0E; e[2] = 0x01; e[3] = pkt[0]; e[4] = pkt[1]; e[5] = 0x00;
        if (op == bt::HCI_OP_READ_LOCAL_VERSION) {
            e[1] = 12;
            e[6] = 12; e[7] = 0x00; e[8] = 0x00; e[9] = 0x00;
            e[10] = 0x02; e[11] = 0x00; e[12] = 0x00; e[13] = 0x00;
            el = 14;
        } else if (op == bt::HCI_OP_READ_BD_ADDR) {
            e[1] = 10;
            e[6] = 0x55; e[7] = 0x44; e[8] = 0x33; e[9] = 0x22; e[10] = 0x11; e[11] = 0x00;
            el = 12;
        } else {
            e[1] = 4;
            el = 6;
        }
        f->event_lens[f->n_events] = el;
        f->n_events++;
        return true;
    }
    static bool interrupt_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        FakeBtUsbIo* f = static_cast<FakeBtUsbIo*>(ctx);
        if (f->next_event >= f->n_events) return false;
        size_t n = f->event_lens[f->next_event];
        if (n == 0 || n > cap) return false;
        memcpy(buf, f->events[f->next_event], n);
        *out_len = n;
        f->next_event++;
        return true;
    }
    static bool bulk_out_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeBtUsbIo* f = static_cast<FakeBtUsbIo*>(ctx);
        if (!pkt || len > sizeof(f->last_acl)) return false;
        memcpy(f->last_acl, pkt, len);
        f->last_acl_len = len;
        ++f->acl_out_count;
        return true;
    }
    static bool bulk_in_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        FakeBtUsbIo* f = static_cast<FakeBtUsbIo*>(ctx);
        if (f->acl_in_next >= f->acl_in_n) return false;
        size_t n = f->acl_in_lens[f->acl_in_next];
        if (n > cap) return false;
        memcpy(buf, f->acl_in_queue[f->acl_in_next], n);
        *out_len = n;
        f->acl_in_next++;
        return true;
    }
    BtUsbIo io() {
        BtUsbIo u{};
        u.ctx = this;
        u.control_out = &control_fn;
        u.interrupt_in = &interrupt_fn;
        u.bulk_out = &bulk_out_fn;
        u.bulk_in = &bulk_in_fn;
        return u;
    }
};

}  // namespace btusb
