#pragma once
// GiraOS Design Language 4.1 (T-26 + Paleta "Cata-vento") — Tokens canonicos
// de Design System, Acessibilidade e Estados de App.
// Decisao arquitetural T-26: adotado o design system SOBRIO (blur por CPU desligado por padrao;
// economia de banda de memoria em hardware DDR3L/integrado).
#include "../include/types.hpp"

namespace ui_tokens {

// Identidade autoral da linguagem visual (GiraOS Design Language 4.1)
constexpr const char* DESIGN_LANGUAGE_NAME  = "GiraOS Design Language 4.1";
constexpr const char* PALETTE_NAME          = "Cata-vento";
constexpr const char* SURFACE_MATERIAL_NAME = "Superficie Translucida GiraOS";
constexpr float       WCAG_AA_NORMAL_TEXT   = 4.5f;
constexpr float       WCAG_AAA_NORMAL_TEXT  = 7.0f;
constexpr bool        WALLPAPER_ORDERED_DITHER = true;

// Escala estrita de espacamento (px): 4, 8, 12, 16, 24, 32
enum Space : int32_t {
    SP_4  = 4,
    SP_8  = 8,
    SP_12 = 12,
    SP_16 = 16,
    SP_24 = 24,
    SP_32 = 32
};

// Escala estrita de tipografia (px): 12, 14, 16, 20, 24, 32
enum FontSize : int32_t {
    FS_CAPTION = 12,
    FS_BODY    = 14,
    FS_SUBHEAD = 16,
    FS_TITLE   = 20,
    FS_HEADING = 24,
    FS_DISPLAY = 32
};

constexpr int32_t MIN_TOUCH_TARGET_PX = 44; // Acessibilidade: alvos >= 44 px
constexpr bool    DEFAULT_SOFTWARE_BLUR = false; // T-26/T-27: blur desligado por padrao em modo software

// Estados obrigatorios para todo app (T-26)
enum class AppUiState : uint8_t {
    READY = 0,
    LOADING,
    EMPTY,
    ERROR_ACTIONABLE,
    OFFLINE,
    PERMISSION_DENIED,
    PROGRESS_INDETERMINATE
};

struct AccessibilityConfig {
    float font_scale = 1.0f;         // 1.0, 1.25, 1.5, 2.0
    bool  high_contrast = false;
    bool  focus_ring_visible = true; // anel de foco sempre visivel na navegacao por teclado
    bool  reduce_motion = false;
    bool  keyboard_only_nav = true;

    int32_t scaled_font(FontSize base) const {
        float v = static_cast<float>(base) * (font_scale < 0.75f ? 0.75f : (font_scale > 2.5f ? 2.5f : font_scale));
        return static_cast<int32_t>(v + 0.5f);
    }
};

// Valida se um valor pertence a escala oficial de espacamento ou tipografia.
constexpr bool is_valid_space(int32_t px) {
    return px == 0 || px == 4 || px == 8 || px == 12 || px == 16 || px == 24 || px == 32;
}
constexpr bool is_valid_font(int32_t px) {
    return px == 12 || px == 14 || px == 16 || px == 20 || px == 24 || px == 32;
}

// [T-26] Plano transacional de disco do Instalador (evita janela de brick entre GPT e formatacao).
struct DiskPlanEntry {
    char     device[32]{};
    char     action[48]{}; // "APAGAR", "CRIAR ESP FAT32", "CRIAR DADOS"
    uint64_t size_mib = 0;
    bool     destructive = false;
};

struct TransactionalInstallPlan {
    static constexpr size_t MAX_ENTRIES = 8;
    DiskPlanEntry entries[MAX_ENTRIES]{};
    size_t   count = 0;
    uint32_t est_seconds = 0;
    bool     user_confirmed_destructive = false;
    bool     staged_alt_gpt = false;
    bool     committed_primary_gpt = false;
    int32_t  last_error_code = 0;

    bool add_step(const char* dev, const char* act, uint64_t mib, bool destr) {
        if (count >= MAX_ENTRIES) return false;
        kstd::strcpy_safe(entries[count].device, dev, sizeof(entries[count].device));
        kstd::strcpy_safe(entries[count].action, act, sizeof(entries[count].action));
        entries[count].size_mib = mib;
        entries[count].destructive = destr;
        ++count;
        return true;
    }
    // So permite commit do GPT primario apos gravar area alternativa + confirmacao explicita.
    bool can_commit_gpt() const {
        return user_confirmed_destructive && staged_alt_gpt && count > 0;
    }
};

} // namespace ui_tokens
