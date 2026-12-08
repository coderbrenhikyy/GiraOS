#pragma once
#include "../include/boot_info.hpp"

// Estado global compartilhado: configuracoes do usuario, telemetria real e
// relogio de parede.

struct Settings {
    int16_t tz_offset_min = 0;   // QEMU entrega RTC em UTC; use "fuso -3" para Brasilia
    uint8_t kb_layout = 0;       // 0 ABNT2, 1 US
    uint8_t accent = 0;          // 0 azul, 1 ambar, 2 verde, 3 violeta, 4 rosa, 5 ciano, 6 vermelho, 7 grafite
    bool    show_fps = false;
    uint8_t theme = 0;           // 0 escuro, 1 claro
    uint8_t wallpaper = 0;       // indice do papel de parede gerado
    uint8_t ui_scale = 0;        // 0 auto, 1 100%, 2 125%, 3 150%, 4 200%
    bool    dock_magnify = true;
    uint8_t volume = 80;
    bool    transparency = false; // alinhado com ui_tokens::DEFAULT_SOFTWARE_BLUR = false
    bool    animations = true;
    uint8_t mouse_speed = 5;
    uint8_t ui_font = 0;         // 0 Inter (padrao), 1 GiraSans autoral
    uint8_t touch_mode = 0;      // 0 automatico (liga ao detectar toque), 1 sempre, 2 nunca
    uint8_t search_engine = 0;   // 0 Google (padrao), 1 DuckDuckGo, 2 Bing
    uint8_t power_profile = 0;   // 0 Equilibrado, 1 Economia de Energia, 2 Alto Desempenho
    uint8_t night_light = 0;     // v1.11: 0 desligada, 1..100 intensidade (6500 K -> 2700 K)
    uint8_t color_filter = 0;    // v1.11: 0 nenhum, 1 cinza, 2 invertido, 3 alto contraste, 4 deuteranopia
    static constexpr uint8_t COLOR_FILTERS = 5;
    uint8_t night_mode = 0;      // v1.12: 0 manual, 1 horario, 2 por do sol
    uint8_t night_from = 88;     // v1.12: 22:00 (passos de 15 min)
    uint8_t night_to = 28;       // v1.12: 07:00
    int8_t  night_lat = -23;     // v1.12: Rio de Janeiro (22,9 S, 43,2 O)
    int16_t night_lon = -43;
    bool    zoom_smooth = true;
    bool    goose_enabled = true;      // v8
    bool    console_wrap = true;       // v8
    uint8_t safe_mode_strikes = 0;     // v8
    uint8_t eco_mode = 0;              // v8
    uint8_t giradrop_vis = 1;          // v8
    bool    ram_wipe_lock = true;      // v8  // v1.12: lupa bilinear

    static constexpr uint8_t ACCENTS = 8;
    static constexpr uint8_t WALLPAPERS = 6;

    void load(const PersistedSettings& p) {
        tz_offset_min = (p.tz_offset_min >= -720 && p.tz_offset_min <= 840) ? p.tz_offset_min : 0;
        kb_layout = p.kb_layout <= 1 ? p.kb_layout : 0;
        accent = p.accent < ACCENTS ? p.accent : 0;
        show_fps = p.show_fps != 0;
        if (p.version >= 2) {
            theme = p.theme <= 1 ? p.theme : 0;
            wallpaper = p.wallpaper < WALLPAPERS ? p.wallpaper : 0;
            ui_scale = p.ui_scale <= 4 ? p.ui_scale : 0;
            dock_magnify = p.dock_magnify != 0;
            volume = p.volume <= 100 ? p.volume : 80;
            transparency = p.transparency != 0;
            animations = p.animations != 0;
            mouse_speed = (p.mouse_speed >= 1 && p.mouse_speed <= 10) ? p.mouse_speed : 5;
        }
        if (p.version >= 3) {
            ui_font = p.ui_font <= 1 ? p.ui_font : 0;
            touch_mode = p.touch_mode <= 2 ? p.touch_mode : 0;
        }
        if (p.version >= 4) search_engine = p.search_engine <= 2 ? p.search_engine : 0;
        if (p.version >= 5) power_profile = p.power_profile <= 2 ? p.power_profile : 0;
        if (p.version >= 6) {
            night_light = p.night_light <= 100 ? p.night_light : 0;
            color_filter = p.color_filter < COLOR_FILTERS ? p.color_filter : 0;
        }
        if (p.version >= 7) {
            night_mode = p.night_mode <= 2 ? p.night_mode : 0;
            night_from = p.night_from < 96 ? p.night_from : 88;
            night_to = p.night_to < 96 ? p.night_to : 28;
            night_lat = (p.night_lat >= -90 && p.night_lat <= 90) ? p.night_lat : -23;
            int16_t lon = static_cast<int16_t>(static_cast<uint16_t>(p.night_lon_lo) | (static_cast<uint16_t>(p.night_lon_hi) << 8));
            night_lon = (lon >= -180 && lon <= 180) ? lon : -43;
            zoom_smooth = p.zoom_smooth != 0;
        }
        if (p.version >= 8) {
            goose_enabled = p.goose_enabled != 0;
            console_wrap = p.console_wrap != 0;
            safe_mode_strikes = p.safe_mode_strikes <= 10 ? p.safe_mode_strikes : 0;
            eco_mode = p.eco_mode <= 2 ? p.eco_mode : 0;
            giradrop_vis = p.giradrop_vis <= 2 ? p.giradrop_vis : 1;
            ram_wipe_lock = p.ram_wipe_lock != 0;
        }
    }
    PersistedSettings to_persisted() const {
        PersistedSettings p{};
        p.magic = SETTINGS_MAGIC;
        p.version = 8;
        p.tz_offset_min = tz_offset_min;
        p.kb_layout = kb_layout;
        p.accent = accent;
        p.show_fps = show_fps ? 1 : 0;
        p.theme = theme;
        p.wallpaper = wallpaper;
        p.ui_scale = ui_scale;
        p.dock_magnify = dock_magnify ? 1 : 0;
        p.volume = volume;
        p.transparency = transparency ? 1 : 0;
        p.animations = animations ? 1 : 0;
        p.mouse_speed = mouse_speed;
        p.ui_font = ui_font;
        p.touch_mode = touch_mode;
        p.search_engine = search_engine;
        p.power_profile = power_profile;
        p.night_light = night_light;
        p.color_filter = color_filter;
        p.night_mode = night_mode;
        p.night_from = night_from;
        p.night_to = night_to;
        p.night_lat = night_lat;
        p.night_lon_lo = static_cast<uint8_t>(static_cast<uint16_t>(night_lon) & 0xFF);
        p.night_lon_hi = static_cast<uint8_t>((static_cast<uint16_t>(night_lon) >> 8) & 0xFF);
        p.zoom_smooth = zoom_smooth ? 1 : 0;
        p.goose_enabled = goose_enabled ? 1 : 0;
        p.console_wrap = console_wrap ? 1 : 0;
        p.safe_mode_strikes = safe_mode_strikes;
        p.eco_mode = eco_mode;
        p.giradrop_vis = giradrop_vis;
        p.ram_wipe_lock = ram_wipe_lock ? 1 : 0;
        return p;
    }
};

// Telemetria medida (nada de numeros simulados como na v0.3).
struct SystemStats {
    uint32_t cpu_pct_x10   = 0;   // tempo ocupado / tempo total da janela
    // Taxa de quadros efetiva: quantas vezes por segundo o laco de 60 Hz deixou a
    // tela em dia (redesenhou ou confirmou que nada mudou). Ate a v1.1 este campo
    // contava so os redesenhos; como a composicao e sob demanda, uma area de
    // trabalho parada mostrava "0 FPS" mesmo com o sistema fluido.
    uint32_t fps           = 0;
    uint32_t redraw_fps    = 0;   // quadros realmente redesenhados por segundo
    uint32_t frame_us      = 0;   // custo medio de render+present
    uint32_t present_rows  = 0;   // linhas copiadas para a VRAM no ultimo quadro
    uint64_t frames_total  = 0;
    uint64_t uptime_sec    = 0;
    uint64_t events_total  = 0;
    uint8_t  cpu_history[60] = {};
};

namespace wallclock {
// Dias desde 1970-01-01 (algoritmo civil de Howard Hinnant).
inline int64_t days_from_civil(int64_t y, uint32_t m, uint32_t d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

struct DateTime { int32_t year; uint32_t month, day, hour, minute, second, weekday; };

inline DateTime from_epoch(int64_t t) {
    int64_t days = t >= 0 ? t / 86400 : (t - 86399) / 86400;
    int64_t secs = t - days * 86400;
    DateTime dt{};
    dt.hour = static_cast<uint32_t>(secs / 3600);
    dt.minute = static_cast<uint32_t>((secs / 60) % 60);
    dt.second = static_cast<uint32_t>(secs % 60);
    dt.weekday = static_cast<uint32_t>((days + 4) % 7 + 7) % 7; // 1970-01-01 = quinta
    int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    dt.day = doy - (153 * mp + 2) / 5 + 1;
    dt.month = mp < 10 ? mp + 3 : mp - 9;
    dt.year = static_cast<int32_t>(static_cast<int64_t>(yoe) + era * 400 + (dt.month <= 2));
    return dt;
}

inline int64_t boot_epoch(const WallTime& w) {
    if (!w.valid) return 0;
    return days_from_civil(w.year, w.month, w.day) * 86400 + w.hour * 3600 + w.minute * 60 + w.second;
}

inline const char* weekday_pt(uint32_t wd) {
    static constexpr const char* N[7] = {"domingo", "segunda-feira", "terça-feira", "quarta-feira",
                                         "quinta-feira", "sexta-feira", "sábado"};
    return N[wd % 7];
}
inline const char* month_pt(uint32_t m) {
    static constexpr const char* N[12] = {"janeiro", "fevereiro", "março", "abril", "maio", "junho", "julho",
                                          "agosto", "setembro", "outubro", "novembro", "dezembro"};
    return N[(m - 1) % 12];
}

inline void format_hms(const DateTime& dt, char* out, size_t n, bool seconds = true) {
    out[0] = '\0';
    kstd::cat_u64_pad(out, dt.hour, 2, n);
    kstd::strcat_safe(out, ":", n);
    kstd::cat_u64_pad(out, dt.minute, 2, n);
    if (seconds) {
        kstd::strcat_safe(out, ":", n);
        kstd::cat_u64_pad(out, dt.second, 2, n);
    }
}

inline void format_date_long(const DateTime& dt, char* out, size_t n) {
    kstd::strcpy_safe(out, weekday_pt(dt.weekday), n);
    kstd::strcat_safe(out, ", ", n);
    kstd::cat_u64(out, dt.day, n);
    kstd::strcat_safe(out, " de ", n);
    kstd::strcat_safe(out, month_pt(dt.month), n);
    kstd::strcat_safe(out, " de ", n);
    kstd::cat_u64(out, static_cast<uint64_t>(dt.year), n);
}

inline void format_date_short(const DateTime& dt, char* out, size_t n) {
    out[0] = '\0';
    kstd::cat_u64_pad(out, dt.day, 2, n);
    kstd::strcat_safe(out, "/", n);
    kstd::cat_u64_pad(out, dt.month, 2, n);
    kstd::strcat_safe(out, "/", n);
    kstd::cat_u64(out, static_cast<uint64_t>(dt.year), n);
}
} // namespace wallclock

