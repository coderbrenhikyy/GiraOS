#pragma once
// GiraOS Elite v4.1 — Encaminhamento fino de compatibilidade para o driver autoral
// Wi-Fi Qualcomm QCA95xx (net/wifi_qca95xx_pcie.hpp). 100% freestanding.

#include "wifi_qca95xx_pcie.hpp"

namespace wifi_ath9k {

inline constexpr uint16_t PCI_VENDOR_ATHEROS = wifi_qca95xx::PCI_VENDOR_QUALCOMM;
inline constexpr uint16_t PCI_DEV_QCA9565    = wifi_qca95xx::PCI_DEV_QCA9565;
inline constexpr uint16_t PCI_DEV_AR9485     = wifi_qca95xx::PCI_DEV_QCA9485;
inline constexpr uint16_t PCI_DEV_AR9462     = wifi_qca95xx::PCI_DEV_QCA9462;

using Security        = wifi_qca95xx::Security;
using MmioOps         = wifi_qca95xx::MmioOps;
using NetworkInfo     = wifi_qca95xx::NetworkInfo;
using SavedProfile    = wifi_qca95xx::SavedProfile;
using Ath9kPcieDriver = wifi_qca95xx::Qca95xxPcieDriver;

inline Ath9kPcieDriver& qca9565() {
    return wifi_qca95xx::qca9565();
}

} // namespace wifi_ath9k
