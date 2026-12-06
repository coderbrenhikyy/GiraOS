#pragma once
// GiraOS Elite v1.12: agendamento da luz noturna (como Night Shift do macOS, luz noturna do
// Windows 11 e "Conforto visual" da One UI).
//
//  * Modo 0 manual (comportamento da v1.11), 1 horario fixo (passo de 15 min), 2 do por do sol
//    ao nascer do sol, calculado pela latitude/longitude e pelo dia do ano.
//  * Transicao suave de 30 min na entrada e na saida (fator linear), em vez de um degrau.
//  * Calculo solar (NOAA, forma simplificada, erro tipico < 2 min entre +-60 graus):
//      B     = 2 pi (n - 81) / 365
//      EoT   = 9,87 sen 2B - 7,53 cos B - 1,5 sen B                     (minutos)
//      delta = 23,44 graus * sen B                                     (declinacao)
//      cos H = (sen(-0,833) - sen(phi) sen(delta)) / (cos(phi) cos(delta))
//      meio-dia (UTC, min) = 720 - 4 lambda - EoT
//      nascer = meio-dia - 4 H ,  por = meio-dia + 4 H                 (H em graus)
//    Com |cos H| > 1 o sol nao nasce (noite polar) ou nao se poe (dia polar).
#include "../kernel/system.hpp"
#include "../kernel/kmath.hpp"

namespace nsched {

enum Mode : uint8_t { MANUAL = 0, FIXED = 1, SUN = 2, MODE_COUNT = 3 };
constexpr int32_t FADE_MIN = 30;
constexpr int32_t DAY_MIN = 1440;

inline const char* mode_name(uint8_t m) {
    switch (m) {
        case FIXED: return "Horário";
        case SUN: return "Pôr do sol";
        default: return "Manual";
    }
}

inline int32_t day_of_year(int32_t y, uint32_t m, uint32_t d) {
    return static_cast<int32_t>(wallclock::days_from_civil(y, m, d) - wallclock::days_from_civil(y, 1, 1)) + 1;
}

// acos por Newton sobre cos (kmath nao tem acos). x em [-1, 1], resultado em radianos.
inline double acos_d(double x) {
    if (x <= -1.0) return kmath::PI;
    if (x >= 1.0) return 0.0;
    double t = kmath::PI / 2 - x - x * x * x / 6;   // chute pela serie de asin
    for (int i = 0; i < 30; ++i) {
        double s = kmath::sin(t);
        if (s > -1e-9 && s < 1e-9) break;
        double nt = t + (kmath::cos(t) - x) / s;    // f(t) = cos t - x, f' = -sen t
        if (nt < 0) nt = 0;
        if (nt > kmath::PI) nt = kmath::PI;
        if (kmath::fabs(nt - t) < 1e-10) { t = nt; break; }
        t = nt;
    }
    return t;
}

struct SunTimes {
    int32_t rise_min = 0, set_min = 0;   // hora local em minutos (0..1439)
    bool polar_day = false, polar_night = false;
};

inline int32_t wrap_day(int32_t m) { m %= DAY_MIN; return m < 0 ? m + DAY_MIN : m; }

// lat/lon em graus (lon positivo a leste), tz em minutos (Rio: -180).
inline SunTimes sun_times(int32_t doy, double lat, double lon, int32_t tz_min) {
    SunTimes s;
    const double rad = kmath::PI / 180.0;
    double B = 2 * kmath::PI * (doy - 81) / 365.0;
    double eot = 9.87 * kmath::sin(2 * B) - 7.53 * kmath::cos(B) - 1.5 * kmath::sin(B);
    double decl = 23.44 * rad * kmath::sin(B);
    double phi = lat * rad;
    double den = kmath::cos(phi) * kmath::cos(decl);
    double ch = den > -1e-12 && den < 1e-12 ? 2.0 : (kmath::sin(-0.833 * rad) - kmath::sin(phi) * kmath::sin(decl)) / den;
    double noon = 720.0 - 4.0 * lon - eot + tz_min;
    if (ch > 1.0) { s.polar_night = true; s.rise_min = s.set_min = wrap_day(static_cast<int32_t>(noon)); return s; }
    if (ch < -1.0) { s.polar_day = true; s.rise_min = s.set_min = wrap_day(static_cast<int32_t>(noon)); return s; }
    double H = acos_d(ch) / rad;   // graus
    s.rise_min = wrap_day(static_cast<int32_t>(noon - 4 * H + 0.5));
    s.set_min = wrap_day(static_cast<int32_t>(noon + 4 * H + 0.5));
    return s;
}

// Minutos decorridos de a ate b, andando para frente no relogio (0..1439).
inline int32_t fwd(int32_t a, int32_t b) { return wrap_day(b - a); }

// Fator Q8 (0..256) da janela [start, end) com rampa de FADE_MIN nas bordas. start == end = vazia.
inline int32_t window_factor(int32_t now, int32_t start, int32_t end) {
    int32_t len = fwd(start, end);
    if (len == 0) return 0;
    int32_t since = fwd(start, now);
    if (since >= len) return 0;
    int32_t until = len - since;
    int32_t fade = kstd::min_i32(FADE_MIN, len / 2);
    if (fade <= 0) return 256;
    int32_t f = 256;
    if (since < fade) f = kstd::min_i32(f, since * 256 / fade);
    if (until < fade) f = kstd::min_i32(f, until * 256 / fade);
    return f;
}

inline int32_t longitude(const Settings& s) { return s.night_lon; }

// Janela [start, end) do modo atual em minutos locais. false = sem janela (manual ou dia polar).
inline bool window_of(const Settings& s, const wallclock::DateTime& t, int32_t& start, int32_t& end) {
    if (s.night_mode == FIXED) { start = s.night_from * 15; end = s.night_to * 15; return start != end; }
    if (s.night_mode == SUN) {
        SunTimes st = sun_times(day_of_year(t.year, t.month, t.day), s.night_lat, s.night_lon, s.tz_offset_min);
        if (st.polar_day) return false;
        if (st.polar_night) { start = 0; end = DAY_MIN - 1; return true; }
        start = st.set_min; end = st.rise_min;
        return true;
    }
    return false;
}

// Intensidade efetiva (0..100) agora. override: -1 segue o agendamento, 0 forca desligada, 1 forca ligada.
inline uint8_t effective(const Settings& s, const wallclock::DateTime& t, int8_t override_state = -1) {
    if (s.night_mode == MANUAL || s.night_mode >= MODE_COUNT) return s.night_light;
    uint8_t strength = s.night_light ? s.night_light : 50;
    if (override_state == 0) return 0;
    if (override_state == 1) return strength;
    int32_t a = 0, b = 0;
    if (!window_of(s, t, a, b)) return 0;
    int32_t f = window_factor(static_cast<int32_t>(t.hour * 60 + t.minute), a, b);
    return static_cast<uint8_t>((strength * f + 128) >> 8);
}

// Dentro da janela (ignora a rampa): usado para soltar o "ligar ate amanha" na proxima borda.
inline bool in_window(const Settings& s, const wallclock::DateTime& t) {
    int32_t a = 0, b = 0;
    if (!window_of(s, t, a, b)) return false;
    return fwd(a, static_cast<int32_t>(t.hour * 60 + t.minute)) < fwd(a, b);
}

inline void fmt_hm(int32_t m, char* out, size_t cap) {
    out[0] = 0;
    m = wrap_day(m);
    kstd::cat_u64_pad(out, static_cast<uint64_t>(m / 60), 2, cap);
    kstd::strcat_safe(out, ":", cap);
    kstd::cat_u64_pad(out, static_cast<uint64_t>(m % 60), 2, cap);
}

}  // namespace nsched

