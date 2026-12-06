#pragma once
// Rede no modo firmware: placa de rede do proprio UEFI pelo
// EFI_SIMPLE_NETWORK_PROTOCOL (SNP, UEFI 2.10 §24.1).
//
// No modo firmware os Boot Services continuam ativos e o driver de rede do
// firmware (VirtioNetDxe, SnpDxe/UNDI de placas Intel, Realtek...) e dono do
// dispositivo. Em vez de disputar as filas com ele, o GiraOS usa a interface
// SNP: Transmit/Receive de quadros Ethernet inteiros.
//
// Cuidados:
//  * a pilha de rede do firmware (MNP) pode estar ligada ao SNP e consumir os
//    quadros recebidos pelo seu proprio temporizador. A abertura EXCLUSIVE
//    desconecta esses drivers e deixa o SNP so para o GiraOS;
//  * o buffer passado ao Transmit pertence ao firmware ate voltar por
//    GetStatus(TxBuf): por isso ha um conjunto fixo de buffers de envio,
//    liberados so quando o firmware os devolve;
//  * o firmware e tratado como nao confiavel nos tamanhos: o quadro recebido
//    nunca passa do buffer informado.
#include "../include/efi.hpp"
#include "../include/boot_info.hpp"
#include "../net/nic.hpp"

namespace efi_snp {

class Nic final : public net::Nic {
public:
    // Procura um SNP Ethernet utilizavel. status descreve o resultado.
    bool attach(const BootInfo& info, const char*& status) {
        if (!info.efi_system_table) { status = "modo firmware: sem tabela do sistema UEFI"; return false; }
        auto* st = reinterpret_cast<EFI_SYSTEM_TABLE*>(static_cast<uintptr_t>(info.efi_system_table));
        EFI_BOOT_SERVICES* bs = st->BootServices;
        EFI_HANDLE img = reinterpret_cast<EFI_HANDLE>(static_cast<uintptr_t>(info.efi_image_handle));
        uintptr_t n = 0;
        EFI_HANDLE* hs = nullptr;
        if (bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::SIMPLE_NETWORK, nullptr, &n, &hs) != EFI_SUCCESS || !hs || !n) {
            status = "modo firmware: o UEFI nao oferece placa de rede (SNP)";
            return false;
        }
        status = "modo firmware: nenhuma placa SNP do UEFI pode ser iniciada";
        for (uintptr_t i = 0; i < n && !snp_; ++i) {
            EFI_SIMPLE_NETWORK_PROTOCOL* p = nullptr;
            bool exclusive = false;
            if (bs->OpenProtocol && img &&
                bs->OpenProtocol(hs[i], &EfiGuid::SIMPLE_NETWORK, reinterpret_cast<void**>(&p), img, nullptr,
                                 EFI_OPEN_PROTOCOL_EXCLUSIVE) == EFI_SUCCESS && p) {
                exclusive = true;
            } else if (bs->HandleProtocol(hs[i], &EfiGuid::SIMPLE_NETWORK, reinterpret_cast<void**>(&p)) != EFI_SUCCESS) {
                p = nullptr;
            }
            if (!p || !p->Mode || !p->Transmit || !p->Receive || !p->GetStatus) continue;
            if (p->Mode->HwAddressSize != 6 || p->Mode->IfType != 1 /* Ethernet */) continue;
            if (!bring_up(p)) continue;
            snp_ = p;
            exclusive_ = exclusive;
        }
        bs->FreePool(hs);
        if (!snp_) return false;
        for (int k = 0; k < 6; ++k) mac_[k] = snp_->Mode->CurrentAddress.Addr[k];
        kstd::strcpy_safe(name_, "rede do firmware UEFI (SNP", sizeof(name_));
        kstd::strcat_safe(name_, exclusive_ ? ", exclusiva)" : ", compartilhada)", sizeof(name_));
        status = name_;
        return true;
    }

    const char*    name() const override { return name_; }
    const uint8_t* mac() const override { return mac_; }
    bool link_up() const override {
        if (!snp_) return false;
        return !snp_->Mode->MediaPresentSupported || snp_->Mode->MediaPresent;
    }

    bool send(const uint8_t* f, size_t len) override {
        if (!snp_ || !f || len < 14 || len > TXL) return false;
        reclaim();
        int slot = -1;
        for (int k = 0; k < TXN; ++k) if (!busy_[k]) { slot = k; break; }
        if (slot < 0) return false;   // firmware ainda nao devolveu nenhum buffer
        for (size_t k = 0; k < len; ++k) tx_[slot][k] = f[k];
        // Quadros curtos: o firmware completa ate 60 bytes (minimo Ethernet sem FCS).
        size_t out = len;
        if (out < 60) { for (size_t k = out; k < 60; ++k) tx_[slot][k] = 0; out = 60; }
        EFI_STATUS r = snp_->Transmit(snp_, 0, out, tx_[slot], nullptr, nullptr, nullptr);
        if (r != EFI_SUCCESS) return false;   // EFI_NOT_READY = fila do firmware cheia
        busy_[slot] = true;
        ++sent_;
        return true;
    }

    size_t recv(uint8_t* out, size_t cap) override {
        if (!snp_ || !out) return 0;
        if ((++polls_ & 15) == 0) reclaim();
        uintptr_t sz = cap;
        EFI_STATUS r = snp_->Receive(snp_, nullptr, &sz, out, nullptr, nullptr, nullptr);
        if (r == EFI_BUFFER_TOO_SMALL) {
            // Quadro maior que o buffer da pilha: descarta (le para o rascunho).
            uintptr_t big = sizeof(drop_);
            snp_->Receive(snp_, nullptr, &big, drop_, nullptr, nullptr, nullptr);
            return 0;
        }
        if (r != EFI_SUCCESS || sz == 0) return 0;
        if (sz > cap) sz = cap;
        ++received_;
        return sz;
    }

    uint64_t sent() const { return sent_; }
    uint64_t received() const { return received_; }

private:
    static constexpr int    TXN = 32;
    static constexpr size_t TXL = 1536;

    static bool bring_up(EFI_SIMPLE_NETWORK_PROTOCOL* p) {
        if (p->Mode->State == 0 && (!p->Start || p->Start(p) != EFI_SUCCESS)) return false;
        if (p->Mode->State == 1 && (!p->Initialize || p->Initialize(p, 0, 0) != EFI_SUCCESS)) return false;
        if (p->Mode->State != 2) return false;
        if (p->ReceiveFilters) {
            uint32_t want = (SNP_RX_UNICAST | SNP_RX_BROADCAST) & p->Mode->ReceiveFilterMask;
            p->ReceiveFilters(p, want, 0, false, 0, nullptr);
        }
        return true;
    }

    // Recupera os buffers de envio que o firmware ja transmitiu.
    void reclaim() {
        for (int guard = 0; guard < TXN + 1; ++guard) {
            void* done = nullptr;
            uint32_t irq = 0;
            if (snp_->GetStatus(snp_, &irq, &done) != EFI_SUCCESS || !done) return;
            for (int k = 0; k < TXN; ++k)
                if (done == static_cast<void*>(tx_[k])) { busy_[k] = false; break; }
        }
    }

    EFI_SIMPLE_NETWORK_PROTOCOL* snp_ = nullptr;
    bool     exclusive_ = false;
    uint8_t  mac_[6]{};
    char     name_[64] = "rede do firmware UEFI (SNP)";
    uint64_t sent_ = 0, received_ = 0;
    uint32_t polls_ = 0;
    bool     busy_[TXN]{};
    alignas(64) uint8_t tx_[TXN][TXL]{};
    alignas(64) uint8_t drop_[16384]{};
};

} // namespace efi_snp

