#pragma once
// GiraOS Elite v4.1 — Brilho Nativo eDP PWM (Intel HD 5500 Broadwell), Teclas Fn Dell e Curva Termica de Ventoinha
//
// Registradores Display Engine Intel PCH-LP (Broadwell PRM):
//   - BLC_PWM_PCH_CTL1 = 0xC8250 (bit 31 = PWM Enable; demais bits preservados do firmware)
//   - BLC_PWM_PCH_CTL2 = 0xC8254 ([31:16] = Frequencia/Max Period real do firmware, [15:0] = Duty Cycle)
// Seguranca:
//   - Ativa SOMENTE quando Intel HD Graphics 5500 (PCI 8086:1616) for detectada.
//   - Le a configuracao real de PWM do firmware sem inventar valores de frequencia/periodo.
//   - Garante piso minimo de 5% (duty nunca zera e a tela nunca apaga totalmente).
// Integracao direta com teclas Fn do Dell Inspiron 15 5558:
//   - Fn+F1 (Mute), Fn+F2 (Vol-), Fn+F3 (Vol+), Fn+F11 (Brilho-), Fn+F12 (Brilho+), Fn+PrtSc (Modo Aviao)

#include <stdint.h>
#include <stddef.h>
#include "inspiron5558_audio_hda.hpp"

namespace inspiron_panel {

inline constexpr uint16_t PCI_VENDOR_INTEL     = 0x8086u;
inline constexpr uint16_t PCI_DEV_HD5500       = 0x1616u;
inline constexpr uint32_t REG_BLC_PWM_PCH_CTL1 = 0xC8250u;
inline constexpr uint32_t REG_BLC_PWM_PCH_CTL2 = 0xC8254u;
inline constexpr uint32_t BLC_PWM_ENABLE_BIT   = 0x80000000u;
inline constexpr uint8_t  MIN_BRIGHTNESS_PCT   = 5u;

enum class DellFnKey : uint8_t {
    NONE = 0,
    MUTE,           // Fn + F1
    VOL_DOWN,       // Fn + F2
    VOL_UP,         // Fn + F3
    BRIGHT_DOWN,    // Fn + F11
    BRIGHT_UP,      // Fn + F12
    AIRPLANE_TOGGLE // Fn + PrtSc
};

enum class FanProfile : uint8_t { QUIET = 0, BALANCED = 1, PERFORMANCE = 2 };

struct PwmOps {
    void* ctx = nullptr;
    uint32_t (*rd32)(void* ctx, uint32_t reg) = nullptr;
    void     (*wr32)(void* ctx, uint32_t reg, uint32_t val) = nullptr;
};

class BroadwellBacklightAndThermal {
public:
    static bool is_supported_gpu(uint16_t pci_vendor, uint16_t pci_device) {
        return pci_vendor == PCI_VENDOR_INTEL && pci_device == PCI_DEV_HD5500;
    }

    // Inicializa somente em Intel HD 5500 (8086:1616), lendo a configuracao real de PWM do firmware.
    bool init(uint16_t pci_vendor, uint16_t pci_device, const PwmOps& ops) {
        ready_ = false;
        if (!is_supported_gpu(pci_vendor, pci_device) || !ops.rd32 || !ops.wr32) return false;

        const uint32_t ctl1 = ops.rd32(ops.ctx, REG_BLC_PWM_PCH_CTL1);
        const uint32_t ctl2 = ops.rd32(ops.ctx, REG_BLC_PWM_PCH_CTL2);
        // Rejeita MMIO invalido/desconectado ou PWM nao configurado pelo firmware (nunca inventa valores)
        if (ctl1 == 0xFFFFFFFFu || ctl2 == 0xFFFFFFFFu) return false;
        if ((ctl1 & BLC_PWM_ENABLE_BIT) == 0u) return false;

        const uint16_t fw_max  = static_cast<uint16_t>((ctl2 >> 16) & 0xFFFFu);
        const uint16_t fw_duty = static_cast<uint16_t>(ctl2 & 0xFFFFu);
        if (fw_max < 16u) return false;

        ops_ = ops;
        fw_ctl1_ = ctl1;
        fw_max_period_ = fw_max;
        fw_duty_cycle_ = fw_duty;
        max_period_ = fw_max;
        duty_cycle_ = (fw_duty > fw_max) ? fw_max : fw_duty;

        uint32_t pct = (static_cast<uint32_t>(duty_cycle_) * 100u + (max_period_ / 2u)) / max_period_;
        if (pct < MIN_BRIGHTNESS_PCT) pct = MIN_BRIGHTNESS_PCT;
        if (pct > 100u) pct = 100u;
        brightness_pct_ = static_cast<uint8_t>(pct);
        ready_ = true;

        // Se o firmware entregou duty abaixo do piso minimo de 5%, eleva imediatamente para o piso seguro
        const uint16_t floor_duty = min_duty();
        if (duty_cycle_ < floor_duty) {
            duty_cycle_ = floor_duty;
            ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL1, fw_ctl1_ | BLC_PWM_ENABLE_BIT);
            ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL2, (static_cast<uint32_t>(max_period_) << 16) | duty_cycle_);
        }
        return true;
    }

    // Piso minimo de duty correspondente a 5% do periodo real do firmware (nunca zero).
    uint16_t min_duty() const {
        if (max_period_ == 0u) return 1u;
        uint32_t d = (static_cast<uint32_t>(max_period_) * MIN_BRIGHTNESS_PCT + 99u) / 100u;
        if (d < 1u) d = 1u;
        if (d > max_period_) d = max_period_;
        return static_cast<uint16_t>(d);
    }

    // Curva perceptiva suave com piso rigido de 5% (tela nunca apaga totalmente)
    bool set_brightness_pct(uint8_t pct) {
        if (!ready_ || max_period_ < 16u) return false;
        if (pct < MIN_BRIGHTNESS_PCT) pct = MIN_BRIGHTNESS_PCT;
        if (pct > 100u) pct = 100u;
        brightness_pct_ = pct;

        // Curva quadratica suave (gamma ~1.8 aproximado em inteiros) para ajuste natural ao olho humano
        const uint32_t linear = (static_cast<uint32_t>(pct) * max_period_) / 100u;
        const uint32_t curved = (static_cast<uint32_t>(pct) * static_cast<uint32_t>(pct) * max_period_) / 10000u;
        uint32_t duty = (linear + curved) / 2u;
        const uint32_t floor_duty = min_duty();
        if (duty < floor_duty) duty = floor_duty;
        if (duty > max_period_) duty = max_period_;
        duty_cycle_ = static_cast<uint16_t>(duty);

        // Preserva bits de controle/polaridade lidos do firmware em CTL1
        ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL1, fw_ctl1_ | BLC_PWM_ENABLE_BIT);
        ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL2, (static_cast<uint32_t>(max_period_) << 16) | duty_cycle_);
        return true;
    }

    void step_brightness(int delta) {
        if (!ready_) return;
        int b = static_cast<int>(brightness_pct_) + delta;
        if (b < static_cast<int>(MIN_BRIGHTNESS_PCT)) b = static_cast<int>(MIN_BRIGHTNESS_PCT);
        if (b > 100) b = 100;
        set_brightness_pct(static_cast<uint8_t>(b));
    }

    // Restaura exatamente os registradores PWM lidos do firmware na inicializacao.
    void restore_firmware() {
        if (!ready_) return;
        max_period_ = fw_max_period_;
        duty_cycle_ = fw_duty_cycle_;
        ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL1, fw_ctl1_);
        ops_.wr32(ops_.ctx, REG_BLC_PWM_PCH_CTL2, (static_cast<uint32_t>(fw_max_period_) << 16) | fw_duty_cycle_);
    }

    // Calcula RPM alvo da ventoinha conforme perfil e temperatura da CPU (protecao termica >= 80 C)
    uint16_t compute_fan_rpm(int cpu_temp_c, FanProfile profile) const {
        if (cpu_temp_c >= 80) return 4800u; // protecao termica maxima
        if (cpu_temp_c >= 70) return (profile == FanProfile::QUIET) ? 3400u : 4100u;
        if (cpu_temp_c >= 58) return (profile == FanProfile::QUIET) ? 2400u : (profile == FanProfile::BALANCED ? 2900u : 3500u);
        if (cpu_temp_c >= 48) return (profile == FanProfile::PERFORMANCE) ? 2600u : 1900u;
        return (profile == FanProfile::PERFORMANCE) ? 2000u : 0u; // silencioso abaixo de 48 C
    }

    // Despacha teclas Fn fisicas do Dell Inspiron 15 5558
    bool handle_fn_key(DellFnKey k, inspiron_audio::RealtekAlc3234Driver* audio, bool* airplane_flag = nullptr) {
        switch (k) {
            case DellFnKey::MUTE:            if (audio) audio->toggle_mute(); return true;
            case DellFnKey::VOL_DOWN:        if (audio) audio->step_volume(-5); return true;
            case DellFnKey::VOL_UP:          if (audio) audio->step_volume(+5); return true;
            case DellFnKey::BRIGHT_DOWN:     step_brightness(-10); return true;
            case DellFnKey::BRIGHT_UP:       step_brightness(+10); return true;
            case DellFnKey::AIRPLANE_TOGGLE: if (airplane_flag) *airplane_flag = !(*airplane_flag); return true;
            default:                         return false;
        }
    }

    bool ready() const { return ready_; }
    uint8_t brightness_pct() const { return brightness_pct_; }
    uint16_t duty_cycle() const { return duty_cycle_; }
    uint16_t max_period() const { return max_period_; }
    uint32_t fw_ctl1() const { return fw_ctl1_; }

private:
    bool ready_ = false;
    PwmOps ops_{};
    uint32_t fw_ctl1_ = 0;
    uint16_t fw_max_period_ = 0;
    uint16_t fw_duty_cycle_ = 0;
    uint16_t max_period_ = 0;
    uint16_t duty_cycle_ = 0;
    uint8_t brightness_pct_ = 75u;
};

inline BroadwellBacklightAndThermal& panel() {
    static BroadwellBacklightAndThermal p;
    return p;
}

} // namespace inspiron_panel
