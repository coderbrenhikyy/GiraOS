#pragma once
// GiraOS Elite v4.7 — Bluetooth nativo do AR3012 (Dell Inspiron 15 5558): liga o hardware a pilha da UI.
//
//   start(): acha o AR3012 no barramento xHCI, roda xhci_ar3012::Ar3012Bringup (firmware ar3k/ do
//            linux-firmware verificado por SHA-256 em /disco/firmware/manifest.txt, troca de PID,
//            endpoints HCI) e manda o HCI Reset.
//   poll():  termina a inicializacao (Reset -> versao -> BD_ADDR) e, pronto, drena os eventos HCI:
//            cada evento vai ao gerente SSP da pilha (pareamento com confirmacao numerica) e ao
//            HciController (Inquiry Result), cujos pares viram dispositivos descobertos na UI.
//   inquiry(): a varredura de verdade ("Procurar" na tela Bluetooth).
// Codigo 100% autoral; o firmware e dado do fabricante lido do disco, nunca embutido.
// LIMITE: testado so contra o AR3012/xHCI simulados (tests/bt_native_test.cpp); hardware real: runbook 7.x.
#include "xhci_ar3012.hpp"
#include "../net/bt_ar3012_stack.hpp"

namespace btnative {

enum class State : uint8_t { OFF, NO_BUS, NOT_FOUND, BRINGUP_FAILED, STARTING, READY, FAILED };

inline bt_stack::DeviceClass class_of(uint32_t cod) {
    switch ((cod >> 8) & 0x1F) {   // classe maior do dispositivo (Bluetooth Assigned Numbers)
        case 0x02: return bt_stack::DeviceClass::PHONE;
        case 0x04: return bt_stack::DeviceClass::AUDIO;
        case 0x05: return (cod & 0xC0) == 0x40 ? bt_stack::DeviceClass::KEYBOARD : bt_stack::DeviceClass::GAMEPAD;
        default:   return bt_stack::DeviceClass::OTHER;
    }
}

class Native {
public:
    // bus: xhci::Bus do boot nativo (nullptr fora do x86_64/ARM64 real). reader: leitor do disco.
    bool start(xhci::Bus* bus, const fwverify::Reader* reader, fwverify::Sha256Fn sha256,
               bt_stack::Ar3012BluetoothStack& stk) {
        stk_ = &stk;
        if (!bus) { state_ = State::NO_BUS; return false; }
        xhci::Controller* hc = nullptr;
        xhci::Controller::UsbInfo dev{};
        if (!xhci_ar3012::find_ar3012_on_bus(*bus, &hc, &dev)) { state_ = State::NOT_FOUND; return false; }
        ops_ = xhci_ar3012::make_xhci_bt_ops(hc);
        port_ = xhci_ar3012::make_xhci_port_ops(hc);
        fw_.bind(reader, sha256);
        rep_ = up_.run(dev, ops_, port_, fw_, det_, usb_, tr_);
        if (rep_.status != xhci_ar3012::BringupStatus::OK) { state_ = State::BRINGUP_FAILED; return false; }
        io_ = usb_.hci_io();
        sink_.ctx = this;
        sink_.send = &send_thunk;
        state_ = State::STARTING;
        return true;
    }

    // Chamado a cada tick da UI. Barato quando nao ha evento.
    void poll(uint32_t now_ms) {
        if (state_ == State::STARTING) {
            if (!tr_.pump() && tr_.state() == bthci::TransportState::FAILED) { state_ = State::FAILED; return; }
            if (tr_.state() != bthci::TransportState::READY) return;
            if (!stk_->attach_native_controller(rep_.vid, rep_.pid)) { state_ = State::FAILED; return; }
            stk_->bind_ssp_sink(&sink_);
            state_ = State::READY;
        }
        if (state_ != State::READY || !io_.interrupt_in) return;
        for (int i = 0; i < 8; ++i) {   // no maximo 8 eventos por tick: a UI nunca trava
            uint8_t ev[260];
            size_t n = 0;
            if (!io_.interrupt_in(io_.ctx, ev, sizeof(ev), &n) || n < 2) break;
            stk_->feed_ssp_event(ev, n, now_ms);
            if (tr_.hci().feed_event(ev, n)) publish_peers();
        }
    }

    bool inquiry() { return state_ == State::READY && tr_.start_inquiry(8); }   // 8 x 1,28 s, como no Linux
    State state() const { return state_; }
    const xhci_ar3012::BringupReport& report() const { return rep_; }
    const char* status_text() const {
        switch (state_) {
            case State::OFF: return "Bluetooth nativo nao iniciado";
            case State::NO_BUS: return "sem controlador USB xHCI nesta plataforma";
            case State::NOT_FOUND: return "AR3012 nao encontrado no USB";
            case State::BRINGUP_FAILED: return xhci_ar3012::bringup_status_name(rep_.status);
            case State::STARTING: return "iniciando o controlador Bluetooth";
            case State::READY: return "AR3012 pronto";
            case State::FAILED: return "o controlador Bluetooth nao respondeu";
        }
        return "?";
    }

private:
    void publish_peers() {
        const auto& h = tr_.hci();
        for (int i = 0; i < h.peer_count(); ++i) {
            const bt::Peer& p = h.peer(i);
            if (p.name[0]) { stk_->add_discovered(p.addr, p.name, class_of(p.cod), p.rssi, false); continue; }
            // shortcut: sem nome do aparelho, mostra o fim do endereco; some quando o nome HCI chega
            char name[24] = "Dispositivo ";
            static const char hx[] = "0123456789ABCDEF";
            size_t k = kstd::strlen(name);
            for (int b = 2; b >= 0 && k + 3 < sizeof(name); --b) {
                name[k++] = hx[p.addr[b] >> 4]; name[k++] = hx[p.addr[b] & 0xF];
                if (b) name[k++] = ':';
            }
            name[k] = 0;
            stk_->add_discovered(p.addr, name, class_of(p.cod), p.rssi, false);
        }
    }
    static bool send_thunk(void* ctx, const uint8_t* pkt, size_t len) {
        auto* self = static_cast<Native*>(ctx);
        return self->io_.control_out && self->io_.control_out(self->io_.ctx, pkt, len);
    }

    State state_ = State::OFF;
    bt_stack::Ar3012BluetoothStack* stk_ = nullptr;
    btusb::XhciBtOps ops_{};
    xhci_ar3012::PortControlOps port_{};
    xhci_ar3012::LinuxFirmwareSource fw_{};
    xhci_ar3012::Ar3012Bringup up_{};
    xhci_ar3012::BringupReport rep_{};
    btdet::Controller det_{};
    btusb::BtUsb usb_{};
    bthci::Transport tr_{};
    bthci::UsbHciIo io_{};
    btprof::CmdSink sink_{};
};

inline Native& native() { static Native n; return n; }

} // namespace btnative
