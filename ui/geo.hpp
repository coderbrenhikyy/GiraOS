#pragma once
// GiraOS Elite v1.13: base de cidades para a luz noturna "do por ao nascer do sol".
// Antes (v1.12) o usuario digitava latitude/longitude; agora: "luz local Rio de Janeiro",
// "luz local auto" (pelo fuso do relogio) e "luz local" mostra a cidade mais proxima.
//
// Coordenadas em centesimos de grau (precisao ~1 km, muito abaixo do erro de +-1 min do
// algoritmo NOAA). Distancia: formula de haversine num globo de raio 6371 km.
#include "../include/types.hpp"
#include "../kernel/kmath.hpp"

namespace geo {

struct City { const char* name; const char* region; int16_t lat_c100; int32_t lon_c100; int16_t tz_min; };

// Ordem importa para "auto": a primeira cidade de cada fuso e a escolhida.
inline constexpr City CITIES[] = {
    {"Rio de Janeiro", "RJ, Brasil", -2291, -4317, -180}, {"São Paulo", "SP, Brasil", -2355, -4663, -180},
    {"Brasília", "DF, Brasil", -1579, -4788, -180},       {"Belo Horizonte", "MG, Brasil", -1992, -4394, -180},
    {"Vitória", "ES, Brasil", -2032, -4034, -180},         {"Curitiba", "PR, Brasil", -2543, -4927, -180},
    {"Florianópolis", "SC, Brasil", -2760, -4855, -180},   {"Porto Alegre", "RS, Brasil", -3003, -5123, -180},
    {"Salvador", "BA, Brasil", -1297, -3850, -180},        {"Aracaju", "SE, Brasil", -1091, -3707, -180},
    {"Maceió", "AL, Brasil", -966, -3573, -180},           {"Recife", "PE, Brasil", -805, -3488, -180},
    {"João Pessoa", "PB, Brasil", -712, -3486, -180},      {"Natal", "RN, Brasil", -579, -3521, -180},
    {"Fortaleza", "CE, Brasil", -373, -3852, -180},        {"Teresina", "PI, Brasil", -509, -4280, -180},
    {"São Luís", "MA, Brasil", -253, -4430, -180},         {"Belém", "PA, Brasil", -146, -4850, -180},
    {"Macapá", "AP, Brasil", 3, -5107, -180},              {"Palmas", "TO, Brasil", -1018, -4833, -180},
    {"Goiânia", "GO, Brasil", -1668, -4925, -180},         {"Fernando de Noronha", "PE, Brasil", -385, -3242, -120},
    {"Manaus", "AM, Brasil", -313, -6002, -240},           {"Cuiabá", "MT, Brasil", -1560, -5610, -240},
    {"Campo Grande", "MS, Brasil", -2045, -5462, -240},    {"Porto Velho", "RO, Brasil", -876, -6390, -240},
    {"Boa Vista", "RR, Brasil", 282, -6067, -240},         {"Rio Branco", "AC, Brasil", -997, -6781, -300},
    {"Lisboa", "Portugal", 3872, -914, 0},                 {"Londres", "Reino Unido", 5151, -13, 0},
    {"Porto", "Portugal", 4115, -861, 0},                  {"Madri", "Espanha", 4042, -370, 60},
    {"Paris", "França", 4886, 235, 60},                    {"Berlim", "Alemanha", 5252, 1340, 60},
    {"Roma", "Itália", 4190, 1250, 60},                    {"Luanda", "Angola", -883, 1323, 60},
    {"Maputo", "Moçambique", -2597, 3257, 120},            {"Joanesburgo", "África do Sul", -2620, 2805, 120},
    {"Cairo", "Egito", 3004, 3124, 120},                   {"Atenas", "Grécia", 3798, 2373, 120},
    {"Moscou", "Rússia", 5576, 3762, 180},                 {"Istambul", "Turquia", 4101, 2898, 180},
    {"Dubai", "Emirados Árabes", 2520, 5527, 240},         {"Nova Délhi", "Índia", 2861, 7721, 330},
    {"Pequim", "China", 3990, 11641, 480},                 {"Xangai", "China", 3123, 12147, 480},
    {"Tóquio", "Japão", 3568, 13976, 540},                 {"Seul", "Coreia do Sul", 3757, 12698, 540},
    {"Sydney", "Austrália", -3387, 15121, 600},            {"Auckland", "Nova Zelândia", -3685, 17476, 720},
    {"Praia", "Cabo Verde", 1493, -2351, -60},             {"Buenos Aires", "Argentina", -3460, -5838, -180},
    {"Montevidéu", "Uruguai", -3490, -5616, -180},         {"Santiago", "Chile", -3345, -7067, -180},
    {"Assunção", "Paraguai", -2526, -5758, -180},          {"La Paz", "Bolívia", -1650, -6815, -240},
    {"Caracas", "Venezuela", 1048, -6690, -240},           {"Lima", "Peru", -1205, -7704, -300},
    {"Bogotá", "Colômbia", 471, -7407, -300},              {"Nova York", "EUA", 4071, -7401, -300},
    {"Miami", "EUA", 2576, -8019, -300},                   {"Toronto", "Canadá", 4365, -7938, -300},
    {"Cidade do México", "México", 1943, -9913, -360},     {"Chicago", "EUA", 4188, -8763, -360},
    {"Denver", "EUA", 3974, -10499, -420},                 {"Los Angeles", "EUA", 3405, -11824, -480},
    {"São Francisco", "EUA", 3777, -12242, -480},          {"Honolulu", "EUA", 2131, -15786, -600},
};
inline constexpr int COUNT = static_cast<int>(sizeof(CITIES) / sizeof(CITIES[0]));

// Dobra UTF-8 latino para ASCII minusculo sem acento ("São Luís" -> "sao luis").
inline void fold(const char* s, char* out, size_t n) {
    size_t o = 0;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    while (*p && o + 1 < n) {
        uint32_t c = *p;
        if (c >= 0xC0 && (c & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) { c = ((c & 0x1F) << 6) | (p[1] & 0x3F); p += 2; }
        else ++p;
        char a = 0;
        if (c < 0x80) a = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
        else if ((c >= 0xC0 && c <= 0xC5) || (c >= 0xE0 && c <= 0xE5)) a = 'a';
        else if (c == 0xC7 || c == 0xE7) a = 'c';
        else if ((c >= 0xC8 && c <= 0xCB) || (c >= 0xE8 && c <= 0xEB)) a = 'e';
        else if ((c >= 0xCC && c <= 0xCF) || (c >= 0xEC && c <= 0xEF)) a = 'i';
        else if (c == 0xD1 || c == 0xF1) a = 'n';
        else if ((c >= 0xD2 && c <= 0xD6) || (c >= 0xF2 && c <= 0xF6)) a = 'o';
        else if ((c >= 0xD9 && c <= 0xDC) || (c >= 0xF9 && c <= 0xFC)) a = 'u';
        else continue;
        if (a == '-' || a == '_') a = ' ';
        if (a == ' ' && (o == 0 || out[o - 1] == ' ')) continue;
        out[o++] = a;
    }
    while (o && out[o - 1] == ' ') --o;
    out[o] = 0;
}

// Busca por nome sem acento/caixa: exato, senao prefixo unico, senao o primeiro que contem.
inline int find(const char* q) {
    char fq[64], fn[64];
    fold(q, fq, sizeof(fq));
    if (!fq[0]) return -1;
    size_t lq = kstd::strlen(fq);
    int pref = -1, npref = 0, sub = -1;
    for (int i = 0; i < COUNT; ++i) {
        fold(CITIES[i].name, fn, sizeof(fn));
        if (kstd::streq(fn, fq)) return i;
        bool pre = true;
        for (size_t k = 0; k < lq; ++k) if (fn[k] != fq[k]) { pre = false; break; }
        if (pre) { if (pref < 0) pref = i; ++npref; }
        if (sub < 0) {
            size_t ln = kstd::strlen(fn);
            for (size_t s = 0; s + lq <= ln && sub < 0; ++s) {
                bool m = true;
                for (size_t k = 0; k < lq; ++k) if (fn[s + k] != fq[k]) { m = false; break; }
                if (m) sub = i;
            }
        }
    }
    if (npref >= 1) return pref;
    return sub;
}

// Distancia de grande circulo (km), haversine.
inline double distance_km(double la1, double lo1, double la2, double lo2) {
    const double R = 6371.0, D = kmath::PI / 180.0;
    double dla = (la2 - la1) * D, dlo = (lo2 - lo1) * D;
    double s1 = kmath::sin(dla / 2), s2 = kmath::sin(dlo / 2);
    double a = s1 * s1 + kmath::cos(la1 * D) * kmath::cos(la2 * D) * s2 * s2;
    if (a > 1) a = 1;
    // 2*asin(sqrt(a)) = 2*atan2(sqrt(a), sqrt(1-a)); asin por serie de Newton sobre sin
    double x = kmath::sqrt(a), y = x;
    for (int i = 0; i < 30; ++i) { double c = kmath::cos(y); if (c < 1e-9) break; y -= (kmath::sin(y) - x) / c; }
    return 2 * R * y;
}
inline int nearest(double lat, double lon, double* km = nullptr) {
    int best = 0; double bd = 1e18;
    for (int i = 0; i < COUNT; ++i) {
        double d = distance_km(lat, lon, CITIES[i].lat_c100 / 100.0, CITIES[i].lon_c100 / 100.0);
        if (d < bd) { bd = d; best = i; }
    }
    if (km) *km = bd;
    return best;
}
// Primeira cidade da tabela no fuso (minutos); -1 se nenhuma.
inline int by_timezone(int tz_min) {
    for (int i = 0; i < COUNT; ++i) if (CITIES[i].tz_min == tz_min) return i;
    return -1;
}
inline int round_deg(int32_t c100) { return c100 >= 0 ? (c100 + 50) / 100 : -((-c100 + 50) / 100); }

}  // namespace geo

