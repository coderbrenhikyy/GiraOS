#pragma once
// Interface de placa de rede (camada de enlace) consumida pela pilha.
// Implementada por virtio_net::Driver (arch/virtio_net.hpp), rtl8168::RealtekNic
// (net/rtl8168.hpp) e usb_tether::UsbTetheringDriver (net/usb_tethering.hpp).
// Os metodos tem corpo padrao em vez de serem puros: o kernel e livre de runtime
// C++ e nao fornece __cxa_pure_virtual (mesmo padrao de audio::Sink).
#include "../include/types.hpp"

namespace net {

class Nic {
public:
    virtual const char*    name() const { return "nenhuma"; }
    virtual const uint8_t* mac() const { static constexpr uint8_t z[6] = {}; return z; }
    virtual bool           link_up() const { return false; }
    virtual uint32_t       speed_mbps() const { return 0; }
    // Envia um quadro Ethernet completo (sem FCS). false = fila de envio cheia ou sem link.
    virtual bool           send(const uint8_t*, size_t) { return false; }
    // Copia o proximo quadro recebido para `out`; 0 = nada pendente.
    virtual size_t         recv(uint8_t*, size_t) { return 0; }
};

// Failover resiliente entre duas interfaces (ex.: Ethernet Realtek 8136 -> USB Tethering).
// Prefere a interface primaria quando o link esta ativo; alterna automaticamente
// para a secundaria em caso de queda, sem expor credenciais ou segredos.
class FailoverNic : public Nic {
public:
    enum class ActiveSlot : uint8_t { NONE = 0, PRIMARY = 1, SECONDARY = 2 };

    void bind(Nic* primary, Nic* secondary) {
        primary_ = primary;
        secondary_ = secondary;
        last_slot_ = ActiveSlot::NONE;
        refresh_active();
    }

    ActiveSlot refresh_active() {
        ActiveSlot next = ActiveSlot::NONE;
        if (primary_ && primary_->link_up()) {
            next = ActiveSlot::PRIMARY;
        } else if (secondary_ && secondary_->link_up()) {
            next = ActiveSlot::SECONDARY;
        }
        if (next != last_slot_) {
            if (last_slot_ == ActiveSlot::PRIMARY && next == ActiveSlot::SECONDARY) {
                ++failover_count_;
            } else if (last_slot_ == ActiveSlot::SECONDARY && next == ActiveSlot::PRIMARY) {
                ++failback_count_;
            }
            last_slot_ = next;
        }
        return last_slot_;
    }

    Nic* active_nic() const {
        if (primary_ && primary_->link_up()) return primary_;
        if (secondary_ && secondary_->link_up()) return secondary_;
        return nullptr;
    }

    ActiveSlot active_slot() const {
        if (primary_ && primary_->link_up()) return ActiveSlot::PRIMARY;
        if (secondary_ && secondary_->link_up()) return ActiveSlot::SECONDARY;
        return ActiveSlot::NONE;
    }

    const char* name() const override {
        const Nic* n = active_nic();
        return n ? n->name() : "nenhuma (failover sem link)";
    }

    const uint8_t* mac() const override {
        const Nic* n = active_nic();
        if (n) return n->mac();
        static constexpr uint8_t z[6] = {};
        return z;
    }

    bool link_up() const override {
        return active_nic() != nullptr;
    }

    uint32_t speed_mbps() const override {
        const Nic* n = active_nic();
        return n ? n->speed_mbps() : 0u;
    }

    bool send(const uint8_t* frame, size_t len) override {
        if (!frame || len == 0u) return false;
        refresh_active();
        if (primary_ && primary_->link_up()) {
            if (primary_->send(frame, len)) return true;
        }
        if (secondary_ && secondary_->link_up()) {
            if (last_slot_ == ActiveSlot::PRIMARY) {
                ++failover_count_;
                last_slot_ = ActiveSlot::SECONDARY;
            }
            return secondary_->send(frame, len);
        }
        return false;
    }

    size_t recv(uint8_t* out, size_t max_len) override {
        if (!out || max_len == 0u) return 0u;
        refresh_active();
        Nic* n = active_nic();
        return n ? n->recv(out, max_len) : 0u;
    }

    uint32_t failover_count() const { return failover_count_; }
    uint32_t failback_count() const { return failback_count_; }

private:
    Nic* primary_ = nullptr;
    Nic* secondary_ = nullptr;
    ActiveSlot last_slot_ = ActiveSlot::NONE;
    uint32_t failover_count_ = 0;
    uint32_t failback_count_ = 0;
};

} // namespace net
