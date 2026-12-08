#pragma once
// Motor de previsao do tempo "Fusao GiraOS" — v2.6.
//
// O que o motor faz (e o que NAO faz):
//   * Nao roda um modelo numerico proprio: nenhum aparelho resolve as equacoes
//     primitivas da atmosfera melhor que o ECMWF. O ganho vem de COMBINAR bem
//     os modelos globais e de CORRIGIR cada um contra a observacao local.
//   * Pos-processamento estatistico (MOS adaptativo), em quatro camadas:
//       1. Vies por hora do dia, por modelo e por variavel (media exponencial):
//          cada modelo erra de forma sistematica num lugar (relevo, brisa
//          maritima, ilha de calor) e esse erro e aprendido e removido.
//       2. Pesos por desempenho: w_i ~ 1/MSE_i (MSE dos residuos ja sem vies,
//          com esquecimento exponencial), encolhidos para pesos iguais
//          w = (1-a) w_mse + a/M  (James-Stein; evita sobreajuste com poucos dados).
//       3. Ancoragem de nowcast: nas primeiras horas a previsao e puxada para a
//          ultima observacao METAR: f'(t+h) = f(t+h) + (obs - f(t)) e^(-h/tau).
//       4. Incerteza honesta: sigma^2 = espalhamento ponderado dos modelos +
//          erro residual aprendido; intervalo P10..P90 = mu +- 1.2816 sigma.
//   * Chuva: quantidade = mediana ponderada (distribuicao assimetrica; a media
//     "inventa" garoa onde um modelo so chove); probabilidade = fracao ponderada
//     de modelos com >= 0,1 mm, combinada com a probabilidade de conjunto
//     quando o provedor fornece.
//   * Avisos: oficiais do INMET (poligono contem o ponto do usuario) e avisos
//     proprios calculados da previsao com os MESMOS limiares do INMET.
//   Medicao real (tools/clima_backtest.py) em docs/clima-backtest.md.
#include "../../include/types.hpp"
#include "../heap.hpp"
#include "../json.hpp"
#include "../kmath.hpp"

namespace clima {

constexpr int MAXM = 8;          // modelos combinados
constexpr int HORAS = 168;       // 7 dias horarios
enum Var : uint8_t { T, TD, VENTO, RAJADA, CHUVA, PROB, PRESSAO, NUVEM, CAPE, UV, DIR, CODIGO, NV };
constexpr int NAPRENDE = 3;      // variaveis com vies/peso aprendidos (T, TD, VENTO)

inline constexpr const char* CHAVE[NV] = {"temperature_2m", "dew_point_2m", "wind_speed_10m", "wind_gusts_10m",
                                          "precipitation", "precipitation_probability", "pressure_msl", "cloud_cover",
                                          "cape", "uv_index", "wind_direction_10m", "weather_code"};
inline constexpr const char* MODELOS[] = {"ecmwf_ifs025", "gfs_seamless", "icon_seamless", "gem_seamless",
                                          "jma_seamless", "meteofrance_seamless", "ukmo_seamless", "cma_grapes_global"};
inline constexpr const char* MODELO_NOME[] = {"ECMWF IFS", "NOAA GFS", "DWD ICON", "CMC GEM", "JMA GSM", "Meteo-France", "UK Met Office", "CMA GRAPES"};
constexpr int NMODELOS = 8;

constexpr float NAN_F = -9999.0f;
inline bool ok(float v) { return v > -9000.0f; }

// ---------------------------------------------------------------- fisica
// Umidade relativa por Magnus-Tetens (Alduchov & Eskridge 1996: a=17.625, b=243.04 C).
inline double umidade_relativa(double t, double td) {
    double a = 17.625, b = 243.04;
    double rh = 100.0 * kmath::exp(a * td / (b + td) - a * t / (b + t));
    return rh > 100 ? 100 : (rh < 0 ? 0 : rh);
}
// Sensacao termica: indice de calor NOAA (Rothfusz + ajustes) acima de 26,7 C;
// "wind chill" (Environment Canada) abaixo de 10 C com vento > 4,8 km/h.
inline double sensacao(double t, double rh, double vento_kmh) {
    if (t >= 26.7) {
        double f = t * 9 / 5 + 32;
        double hi = 0.5 * (f + 61.0 + (f - 68.0) * 1.2 + rh * 0.094);
        if ((hi + f) / 2 >= 80.0) {
            hi = -42.379 + 2.04901523 * f + 10.14333127 * rh - 0.22475541 * f * rh - 6.83783e-3 * f * f
               - 5.481717e-2 * rh * rh + 1.22874e-3 * f * f * rh + 8.5282e-4 * f * rh * rh - 1.99e-6 * f * f * rh * rh;
            if (rh < 13 && f >= 80 && f <= 112) hi -= ((13 - rh) / 4) * kmath::sqrt((17 - kmath::fabs(f - 95)) / 17);
            else if (rh > 85 && f >= 80 && f <= 87) hi += ((rh - 85) / 10) * ((87 - f) / 5);
        }
        return (hi - 32) * 5 / 9;
    }
    if (t <= 10 && vento_kmh > 4.8) {
        double v = kmath::pow(vento_kmh, 0.16);
        return 13.12 + 0.6215 * t - 11.37 * v + 0.3965 * t * v;
    }
    return t;
}
inline double haversine_km(double la1, double lo1, double la2, double lo2) {
    constexpr double R = 6371.0, D = kmath::PI / 180.0;
    double dla = (la2 - la1) * D, dlo = (lo2 - lo1) * D;
    double s1 = kmath::sin(dla / 2), s2 = kmath::sin(dlo / 2);
    double a = s1 * s1 + kmath::cos(la1 * D) * kmath::cos(la2 * D) * s2 * s2;
    double c = 2 * kmath::atan2(kmath::sqrt(a), kmath::sqrt(1 - a));
    return R * c;
}

// ---------------------------------------------------------------- estacoes METAR do Brasil
struct Estacao { const char* icao; const char* nome; float lat, lon; };
inline constexpr Estacao ESTACOES[] = {
    {"SBRJ", "Rio de Janeiro (Santos Dumont)", -22.910f, -43.163f}, {"SBGL", "Rio de Janeiro (Galeao)", -22.809f, -43.250f},
    {"SBJR", "Rio (Jacarepagua)", -22.987f, -43.370f}, {"SBAF", "Rio (Campo dos Afonsos)", -22.875f, -43.384f},
    {"SBSP", "Sao Paulo (Congonhas)", -23.626f, -46.656f}, {"SBGR", "Guarulhos", -23.432f, -46.469f}, {"SBKP", "Campinas (Viracopos)", -23.007f, -47.134f},
    {"SBMT", "Sao Paulo (Campo de Marte)", -23.509f, -46.638f}, {"SBSJ", "Sao Jose dos Campos", -23.229f, -45.871f},
    {"SBBR", "Brasilia", -15.869f, -47.921f}, {"SBCF", "Belo Horizonte (Confins)", -19.624f, -43.972f}, {"SBBH", "Belo Horizonte (Pampulha)", -19.851f, -43.951f},
    {"SBPA", "Porto Alegre", -29.994f, -51.171f}, {"SBCT", "Curitiba", -25.528f, -49.176f}, {"SBFL", "Florianopolis", -27.670f, -48.552f},
    {"SBSV", "Salvador", -12.909f, -38.322f}, {"SBRF", "Recife", -8.126f, -34.923f}, {"SBFZ", "Fortaleza", -3.776f, -38.533f},
    {"SBNT", "Natal", -5.769f, -35.376f}, {"SBJP", "Joao Pessoa", -7.148f, -34.951f}, {"SBMO", "Maceio", -9.511f, -35.792f},
    {"SBAR", "Aracaju", -10.984f, -37.070f}, {"SBTE", "Teresina", -5.060f, -42.823f}, {"SBSL", "Sao Luis", -2.585f, -44.234f},
    {"SBBE", "Belem", -1.379f, -48.476f}, {"SBEG", "Manaus", -3.039f, -60.050f}, {"SBPV", "Porto Velho", -8.709f, -63.902f},
    {"SBRB", "Rio Branco", -9.869f, -67.898f}, {"SBBV", "Boa Vista", 2.846f, -60.690f}, {"SBMQ", "Macapa", 0.051f, -51.072f},
    {"SBPJ", "Palmas", -10.292f, -48.357f}, {"SBGO", "Goiania", -16.632f, -49.221f}, {"SBCY", "Cuiaba", -15.653f, -56.117f},
    {"SBCG", "Campo Grande", -20.469f, -54.673f}, {"SBVT", "Vitoria", -20.258f, -40.286f}, {"SBFI", "Foz do Iguacu", -25.600f, -54.485f},
    {"SBLO", "Londrina", -23.334f, -51.130f}, {"SBUL", "Uberlandia", -18.884f, -48.225f}, {"SBRP", "Ribeirao Preto", -21.134f, -47.777f},
    {"SBNF", "Navegantes", -26.880f, -48.651f}, {"SBJV", "Joinville", -26.225f, -48.797f}, {"SBCX", "Caxias do Sul", -29.197f, -51.188f},
    {"SBME", "Macae", -22.343f, -41.766f}, {"SBCB", "Cabo Frio", -22.921f, -42.074f}, {"SBJF", "Juiz de Fora", -21.792f, -43.387f},
};
inline const Estacao* estacao_mais_proxima(double lat, double lon, double* dist_km = nullptr) {
    const Estacao* best = nullptr; double bd = 1e18;
    for (const Estacao& e : ESTACOES) { double d = haversine_km(lat, lon, e.lat, e.lon); if (d < bd) { bd = d; best = &e; } }
    if (dist_km) *dist_km = bd;
    return best;
}

// ---------------------------------------------------------------- dados
struct Hora {
    int64_t t = 0;                                  // epoch UTC
    float v[NV];                                    // combinado (corrigido)
    float sigma_t = 0, p10_t = 0, p90_t = 0;        // incerteza da temperatura
    float rh = 0, sens = 0;
    uint8_t concordancia = 0;                       // 0..100 (quanto os modelos concordam)
};
struct Obs { int64_t t = 0; float temp = NAN_F, dew = NAN_F, vento = NAN_F, rajada = NAN_F, pressao = NAN_F; char icao[8]{}; char raw[120]{}; };

// Aprendizado por modelo e variavel.
struct Skill {
    float vies[24]{};          // vies medio (previsto - observado) por hora UTC
    uint16_t nvies[24]{};
    float mse = 1.0f;          // erro quadratico residual (apos vies), media exponencial
    uint32_t n = 0;
};

enum class Grau : uint8_t { NENHUM, POTENCIAL, PERIGO, GRANDE };
inline const char* grau_nome(Grau g) { return g == Grau::GRANDE ? "Grande Perigo" : g == Grau::PERIGO ? "Perigo" : g == Grau::POTENCIAL ? "Perigo Potencial" : "-"; }
inline uint32_t grau_cor(Grau g) { return g == Grau::GRANDE ? 0xFFE53935u : g == Grau::PERIGO ? 0xFFFB8C00u : g == Grau::POTENCIAL ? 0xFFFDD835u : 0xFF9E9E9Eu; }

struct Aviso {
    char titulo[48]{}; char detalhe[200]{}; char fonte[12]{};   // "INMET" | "GiraOS"
    Grau grau = Grau::NENHUM;
    int64_t inicio = 0, fim = 0;
};

// ---------------------------------------------------------------- geometria (avisos INMET)
// Ponto em poligono (regra par-impar com raio horizontal) sobre o anel GeoJSON.
inline bool ponto_no_anel(const float* xy, size_t n, double lon, double lat) {
    bool in = false;
    for (size_t i = 0, j = n - 1; i < n; j = i++) {
        double xi = xy[2 * i], yi = xy[2 * i + 1], xj = xy[2 * j], yj = xy[2 * j + 1];
        if (((yi > lat) != (yj > lat)) && (lon < (xj - xi) * (lat - yi) / (yj - yi) + xi)) in = !in;
    }
    return in;
}
// Interpreta um GeoJSON Polygon/MultiPolygon (texto) e testa o ponto.
// Furos (aneis internos) sao respeitados.
inline bool geojson_contem(const char* gj, size_t n, double lat, double lon) {
    json::Doc d;
    if (!d.parse(gj, n)) return false;
    int32_t coords = d.get(d.root(), "coordinates");
    const char* tipo = d.str(d.get(d.root(), "type"));
    bool multi = kstd::streq(tipo, "MultiPolygon");
    if (coords < 0) { d.release(); return false; }
    kvec<float> ring;
    bool dentro = false;
    for (int32_t poly = multi ? d.first(coords) : coords; poly >= 0 && !dentro; poly = multi ? d.next(poly) : -1) {
        bool no_externo = false, num_furo = false; int idx = 0;
        for (int32_t r = d.first(poly); r >= 0; r = d.next(r), ++idx) {
            ring.clear();
            for (int32_t p = d.first(r); p >= 0; p = d.next(p)) { ring.push(static_cast<float>(d.num(d.at(p, 0)))); ring.push(static_cast<float>(d.num(d.at(p, 1)))); }
            if (ring.size < 6) continue;
            bool in = ponto_no_anel(ring.data, ring.size / 2, lon, lat);
            if (idx == 0) no_externo = in; else if (in) num_furo = true;
        }
        dentro = no_externo && !num_furo;
    }
    ring.release(); d.release();
    return dentro;
}

// "2026-12-07 23:59" (horario de Brasilia, UTC-3) -> epoch UTC
inline int64_t inmet_epoch(const char* s) {
    auto num = [&](int a, int l) { int v = 0; for (int i = 0; i < l; ++i) { char c = s[a + i]; if (c < '0' || c > '9') return -1; v = v * 10 + (c - '0'); } return v; };
    if (kstd::strlen(s) < 16) return 0;
    int y = num(0, 4), mo = num(5, 2), da = num(8, 2), h = num(11, 2), mi = num(14, 2);
    if (y < 0 || mo < 1 || da < 1 || h < 0 || mi < 0) return 0;
    // dias civis (Hinnant)
    int64_t yy = y - (mo <= 2);
    int64_t era = (yy >= 0 ? yy : yy - 399) / 400;
    uint32_t yoe = static_cast<uint32_t>(yy - era * 400);
    uint32_t doy = (153 * (static_cast<uint32_t>(mo) + (mo > 2 ? -3u : 9u)) + 2) / 5 + static_cast<uint32_t>(da) - 1;
    uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = era * 146097 + static_cast<int64_t>(doe) - 719468;
    return days * 86400 + h * 3600 + mi * 60 + 3 * 3600;
}

// ---------------------------------------------------------------- motor
class Motor {
public:
    // Parametros calibrados pelo backtest (docs/clima-backtest.md).
    float alfa = 0.25f;          // encolhimento para pesos iguais
    float meia_vida_h = 168.0f;  // esquecimento do MSE (7 dias)
    float tau_nowcast_h = 6.0f;  // decaimento da ancoragem (otimo medido: 4-9 h, mediana 6 h)

    // ---- 1. previsoes por modelo (resposta Open-Meteo com &models=... e timeformat=unixtime)
    // `agora` = instante da consulta (epoch UTC). O Open-Meteo devolve o dia
    // inteiro, inclusive horas ja passadas: essas nao sao previsao e nao entram
    // na verificacao.
    bool carregar_openmeteo(const char* js, size_t n, int64_t agora) {
        json::Doc d;
        if (!d.parse(js, n)) return false;
        int32_t h = d.get(d.root(), "hourly");
        int32_t tm = d.get(h, "time");
        if (tm < 0) { d.release(); return false; }
        utc_offset_ = static_cast<int32_t>(d.num(d.get(d.root(), "utc_offset_seconds"), 0));
        elev_ = static_cast<float>(d.num(d.get(d.root(), "elevation"), 0));
        nh_ = 0;
        for (int32_t c = d.first(tm); c >= 0 && nh_ < HORAS; c = d.next(c)) tempo_[nh_++] = static_cast<int64_t>(d.num(c));
        nm_ = 0;
        for (int m = 0; m < NMODELOS && nm_ < MAXM; ++m) {
            char k[64]; kstd::strcpy_safe(k, CHAVE[T], sizeof(k)); kstd::strcat_safe(k, "_", sizeof(k)); kstd::strcat_safe(k, MODELOS[m], sizeof(k));
            int32_t arr = d.get(h, k);
            if (arr < 0) continue;
            int idx = nm_++;
            modelo_[idx] = static_cast<uint8_t>(m);
            for (int vv = 0; vv < NV; ++vv) {
                char kk[64]; kstd::strcpy_safe(kk, CHAVE[vv], sizeof(kk)); kstd::strcat_safe(kk, "_", sizeof(kk)); kstd::strcat_safe(kk, MODELOS[m], sizeof(kk));
                int32_t a = d.get(h, kk);
                int i = 0;
                for (int32_t c = a >= 0 ? d.first(a) : -1; c >= 0 && i < nh_; c = d.next(c), ++i) x_[idx][vv][i] = d.is_null(c) ? NAN_F : static_cast<float>(d.num(c));
                for (; i < nh_; ++i) x_[idx][vv][i] = NAN_F;
            }
        }
        d.release();
        if (!nm_ || !nh_) return false;
        guardar_para_verificar(agora);
        combinar();
        return true;
    }

    // ---- 2. observacao METAR (aviationweather.gov format=json)
    bool carregar_metar(const char* js, size_t n) {
        json::Doc d;
        if (!d.parse(js, n)) return false;
        int32_t o = d.at(d.root(), 0);
        if (o < 0) { d.release(); return false; }
        Obs ob;
        ob.t = static_cast<int64_t>(d.num(d.get(o, "obsTime"), 0));
        auto f = [&](const char* k, float mult) { int32_t i = d.get(o, k); return (i < 0 || d.is_null(i)) ? NAN_F : static_cast<float>(d.num(i) * mult); };
        ob.temp = f("temp", 1); ob.dew = f("dewp", 1); ob.vento = f("wspd", 1.852f); ob.rajada = f("wgst", 1.852f); ob.pressao = f("altim", 1);
        kstd::strcpy_safe(ob.icao, d.str(d.get(o, "icaoId")), sizeof(ob.icao));
        kstd::strcpy_safe(ob.raw, d.str(d.get(o, "rawOb")), sizeof(ob.raw));
        d.release();
        if (!ob.t || !ok(ob.temp)) return false;
        observar(ob);
        return true;
    }

    // Aprende com uma observacao: compara com o que cada modelo havia previsto
    // para aquela hora numa rodada ANTERIOR (sem olhar o futuro).
    void observar(const Obs& ob) {
        obs_ = ob; tem_obs_ = true;
        int64_t hora = (ob.t + 1800) / 3600 * 3600;
        if (hora == ultima_verif_) { combinar(); return; }         // mesma hora: nao conta duas vezes
        const float y[NAPRENDE] = {ob.temp, ob.dew, ob.vento};
        for (int k = 0; k < PASSADO; ++k) {
            Passado& p = passado_[k];
            if (p.t != hora || p.feito >= hora) continue;
            int hutc = static_cast<int>((hora / 3600) % 24);
            for (int m = 0; m < p.nm; ++m) for (int vv = 0; vv < NAPRENDE; ++vv) {
                if (!ok(p.v[m][vv]) || !ok(y[vv])) continue;
                Skill& s = skill_[p.modelo[m]][vv];
                float e = p.v[m][vv] - y[vv];
                float r = e - s.vies[hutc];
                // MSE com esquecimento: lambda = 0.5^(1h / meia-vida)
                float lam = static_cast<float>(kmath::pow(0.5, 1.0 / meia_vida_h));
                s.mse = s.n ? lam * s.mse + (1 - lam) * r * r : r * r;
                if (s.mse < 0.01f) s.mse = 0.01f;
                // vies: media movel por hora do dia (1/n ate 14 amostras, depois fixo)
                uint16_t& nv = s.nvies[hutc];
                if (nv < 14) ++nv;
                s.vies[hutc] += (e - s.vies[hutc]) / nv;
                ++s.n;
            }
            ++verificacoes_;
        }
        ultima_verif_ = hora;
        combinar();
    }

    // ---- 3. avisos do INMET que contem o ponto do usuario
    int carregar_inmet(const char* js, size_t n, double lat, double lon, int64_t agora) {
        json::Doc d;
        if (!d.parse(js, n)) return -1;
        n_inmet_ = 0;
        const char* grupos[2] = {"hoje", "futuro"};
        for (const char* g : grupos) {
            int32_t arr = d.get(d.root(), g);
            for (int32_t a = d.first(arr); a >= 0 && n_inmet_ < 8; a = d.next(a)) {
                const char* pol = d.str(d.get(a, "poligono"));
                if (!pol[0] || !geojson_contem(pol, kstd::strlen(pol), lat, lon)) continue;
                Aviso& v = inmet_[n_inmet_];
                v = Aviso{};
                kstd::strcpy_safe(v.fonte, "INMET", sizeof(v.fonte));
                kstd::strcpy_safe(v.titulo, d.str(d.get(a, "descricao")), sizeof(v.titulo));
                const char* sev = d.str(d.get(a, "severidade"));
                v.grau = kstd::contains(sev, "Grande") ? Grau::GRANDE : kstd::streq(sev, "Perigo") ? Grau::PERIGO : Grau::POTENCIAL;
                v.inicio = inmet_epoch(d.str(d.get(a, "inicio")));
                v.fim = inmet_epoch(d.str(d.get(a, "fim")));
                // riscos: array JSON de frases (ou texto "['...']" em versoes antigas)
                int32_t rr = d.get(a, "riscos");
                const json::Node* rn = d.node(rr);
                if (rn && rn->type == json::Type::ARR) {
                    for (int32_t q = d.first(rr); q >= 0; q = d.next(q)) {
                        if (v.detalhe[0]) kstd::strcat_safe(v.detalhe, " ", sizeof(v.detalhe));
                        kstd::strcat_safe(v.detalhe, d.str(q), sizeof(v.detalhe));
                    }
                } else {
                    size_t o = 0;
                    for (const char* p = d.str(rr); *p && o + 1 < sizeof(v.detalhe); ++p) { if (*p == '[' || *p == ']' || *p == '\'') continue; v.detalhe[o++] = *p; }
                    v.detalhe[o] = 0;
                }
                if (v.fim && v.fim < agora) continue;              // ja encerrado
                ++n_inmet_;
            }
        }
        d.release();
        return n_inmet_;
    }

    // ---- 4. avisos proprios, mesmos limiares do INMET
    int avisos_proprios(int64_t agora, Aviso* out, int max) const {
        int k = 0;
        if (!nh_) return 0;
        float chuva_h = 0, chuva_24 = 0, raj = 0, rh_min = 100, sens_max = -99, uv = 0, cape = 0, tmin = 99, tmax = -99;
        int64_t t_chuva = 0, t_raj = 0, t_rh = 0, t_sens = 0, t_tempest = 0;
        for (int i = 0; i < nh_; ++i) {
            const Hora& h = hora_[i];
            if (h.t < agora - 3600 || h.t > agora + 24 * 3600) continue;
            if (ok(h.v[CHUVA])) { chuva_24 += h.v[CHUVA]; if (h.v[CHUVA] > chuva_h) { chuva_h = h.v[CHUVA]; t_chuva = h.t; } }
            if (ok(h.v[RAJADA]) && h.v[RAJADA] > raj) { raj = h.v[RAJADA]; t_raj = h.t; }
            if (h.rh < rh_min) { rh_min = h.rh; t_rh = h.t; }
            if (h.sens > sens_max) { sens_max = h.sens; t_sens = h.t; }
            if (ok(h.v[UV]) && h.v[UV] > uv) uv = h.v[UV];
            if (ok(h.v[CAPE]) && h.v[CAPE] > cape && ok(h.v[CHUVA]) && h.v[CHUVA] >= 1.0f) { cape = h.v[CAPE]; t_tempest = h.t; }
            if (ok(h.v[T])) { if (h.v[T] < tmin) tmin = h.v[T]; if (h.v[T] > tmax) tmax = h.v[T]; }
        }
        auto add = [&](const char* tit, Grau g, int64_t t0, const char* det) {
            if (k >= max || g == Grau::NENHUM) return;
            Aviso& a = out[k++]; a = Aviso{};
            kstd::strcpy_safe(a.titulo, tit, sizeof(a.titulo)); kstd::strcpy_safe(a.detalhe, det, sizeof(a.detalhe));
            kstd::strcpy_safe(a.fonte, "GiraOS", sizeof(a.fonte)); a.grau = g; a.inicio = t0; a.fim = t0 + 3600;
        };
        Grau gc = (chuva_h > 60 || chuva_24 > 100) ? Grau::GRANDE : (chuva_h > 30 || chuva_24 > 50) ? Grau::PERIGO : (chuva_h > 20 || chuva_24 > 30) ? Grau::POTENCIAL : Grau::NENHUM;
        add("Chuvas intensas", gc, t_chuva, gc == Grau::GRANDE ? "Acima de 60 mm/h ou 100 mm/dia: risco de alagamentos e deslizamentos" : gc == Grau::PERIGO ? "30 a 60 mm/h ou 50 a 100 mm/dia: alto risco de alagamentos" : "20 a 30 mm/h ou ate 50 mm/dia: alagamentos pontuais");
        Grau gv = raj > 100 ? Grau::GRANDE : raj > 60 ? Grau::PERIGO : raj > 40 ? Grau::POTENCIAL : Grau::NENHUM;
        add("Ventos costeiros/vendaval", gv, t_raj, gv == Grau::GRANDE ? "Rajadas acima de 100 km/h" : gv == Grau::PERIGO ? "Rajadas de 60 a 100 km/h: queda de arvores e destelhamento" : "Rajadas de 40 a 60 km/h: queda de galhos");
        Grau gt = (cape > 2500 && chuva_h > 10) ? Grau::PERIGO : (cape > 1000 && chuva_h > 2) ? Grau::POTENCIAL : Grau::NENHUM;
        add("Tempestade", gt, t_tempest, "Instabilidade (CAPE) alta com chuva: raios, granizo e rajadas");
        Grau gu = rh_min < 12 ? Grau::GRANDE : rh_min < 20 ? Grau::PERIGO : rh_min < 30 ? Grau::POTENCIAL : Grau::NENHUM;
        add("Baixa umidade", gu, t_rh, gu == Grau::GRANDE ? "Umidade abaixo de 12%: risco grave a saude" : gu == Grau::PERIGO ? "Umidade entre 20% e 12%" : "Umidade entre 30% e 20%");
        Grau gs = sens_max >= 54 ? Grau::GRANDE : sens_max >= 41 ? Grau::PERIGO : sens_max >= 32 ? Grau::POTENCIAL : Grau::NENHUM;   // faixas NOAA do indice de calor
        add("Calor (sensacao termica)", gs, t_sens, gs == Grau::GRANDE ? "Sensacao acima de 54 C: perigo extremo de insolacao" : gs == Grau::PERIGO ? "Sensacao de 41 a 54 C: hidrate-se, evite sol forte" : "Sensacao de 32 a 41 C: cansaco com exposicao");
        Grau gx = uv >= 11 ? Grau::PERIGO : uv >= 8 ? Grau::POTENCIAL : Grau::NENHUM;
        add("Indice UV", gx, agora, uv >= 11 ? "UV extremo (11+): evite sol entre 10h e 16h" : "UV muito alto (8-10): protetor e sombra");
        (void)tmin; (void)tmax;
        return k;
    }

    // ---- consulta
    int horas() const { return nh_; }
    const Hora& hora(int i) const { return hora_[i < 0 ? 0 : (i >= nh_ ? nh_ - 1 : i)]; }
    int indice(int64_t t) const { for (int i = 0; i < nh_; ++i) if (hora_[i].t + 1800 > t) return i; return nh_ ? nh_ - 1 : 0; }
    int modelos() const { return nm_; }
    const char* modelo_nome(int i) const { return MODELO_NOME[modelo_[i]]; }
    float peso(int i) const { return peso_[i]; }
    float modelo_valor(int i, Var v, int h) const { return x_[i][v][h]; }
    const Skill& skill(int modelo_global, int var) const { return skill_[modelo_global][var]; }
    int modelo_global(int i) const { return modelo_[i]; }
    uint32_t verificacoes() const { return verificacoes_; }
    bool tem_obs() const { return tem_obs_; }
    const Obs& obs() const { return obs_; }
    int32_t utc_offset() const { return utc_offset_; }
    float elevacao() const { return elev_; }
    int n_inmet() const { return n_inmet_; }
    const Aviso& inmet(int i) const { return inmet_[i]; }

    struct Dia { int64_t t; float tmin, tmax, chuva, prob, raj, uv; int codigo; };
    int dias(Dia* out, int max) const {
        int k = 0;
        for (int i = 0; i < nh_ && k < max;) {
            int64_t loc = hora_[i].t + utc_offset_;
            int64_t dia = loc >= 0 ? loc / 86400 : (loc - 86399) / 86400;
            Dia d{hora_[i].t, 99, -99, 0, 0, 0, 0, 0};
            int cods[100]{};
            int j = i;
            for (; j < nh_; ++j) {
                int64_t l2 = hora_[j].t + utc_offset_; int64_t d2 = l2 >= 0 ? l2 / 86400 : (l2 - 86399) / 86400;
                if (d2 != dia) break;
                const Hora& h = hora_[j];
                if (ok(h.v[T])) { if (h.v[T] < d.tmin) d.tmin = h.v[T]; if (h.v[T] > d.tmax) d.tmax = h.v[T]; }
                if (ok(h.v[CHUVA])) d.chuva += h.v[CHUVA];
                if (ok(h.v[PROB]) && h.v[PROB] > d.prob) d.prob = h.v[PROB];
                if (ok(h.v[RAJADA]) && h.v[RAJADA] > d.raj) d.raj = h.v[RAJADA];
                if (ok(h.v[UV]) && h.v[UV] > d.uv) d.uv = h.v[UV];
                int lh = static_cast<int>((l2 % 86400 + 86400) % 86400 / 3600);
                if (ok(h.v[CODIGO]) && lh >= 7 && lh <= 19) { int c = static_cast<int>(h.v[CODIGO]); if (c >= 0 && c < 100) ++cods[c]; }
            }
            // codigo do dia: o mais severo que aparece em >= 2 horas diurnas (como os servicos oficiais)
            for (int c = 99; c >= 0; --c) if (cods[c] >= 2) { d.codigo = c; break; }
            out[k++] = d;
            i = j;
        }
        return k;
    }

    // Persistencia do aprendizado (sobrevive a reinicios): bloco binario simples.
    size_t salvar(uint8_t* out, size_t cap) const {
        size_t need = 8 + sizeof(skill_) + 4;
        if (cap < need) return 0;
        memcpy(out, "GCLIMA01", 8); memcpy(out + 8, skill_, sizeof(skill_)); memcpy(out + 8 + sizeof(skill_), &verificacoes_, 4);
        return need;
    }
    bool restaurar(const uint8_t* in, size_t n) {
        if (n != 8 + sizeof(skill_) + 4 || memcmp(in, "GCLIMA01", 8) != 0) return false;
        memcpy(skill_, in + 8, sizeof(skill_)); memcpy(&verificacoes_, in + 8 + sizeof(skill_), 4);
        for (auto& m : skill_) for (auto& s : m) { if (!(s.mse > 0.0f && s.mse < 1e4f)) s.mse = 1.0f; for (float& b : s.vies) if (!(b > -50.0f && b < 50.0f)) b = 0; }
        if (nh_) combinar();
        return true;
    }

private:
    static constexpr int PASSADO = 96;
    struct Passado { int64_t t = 0, feito = 0; uint8_t nm = 0; uint8_t modelo[MAXM]{}; float v[MAXM][NAPRENDE]{}; };

    void guardar_para_verificar(int64_t agora) {
        // guarda as proximas 48 h desta rodada (antecedencia >= 1 h); uma hora
        // ja guardada e substituida pela previsao mais nova (a que o usuario
        // viu por ultimo). Horas <= agora mantem a previsao antiga.
        for (int i = 0; i < nh_; ++i) {
            int64_t t = tempo_[i];
            if (t <= agora) continue;
            if (t > agora + 48 * 3600) break;
            int slot = static_cast<int>((t / 3600) % PASSADO);
            Passado& p = passado_[slot];
            p.t = t; p.feito = agora; p.nm = static_cast<uint8_t>(nm_);
            for (int m = 0; m < nm_; ++m) { p.modelo[m] = modelo_[m]; for (int vv = 0; vv < NAPRENDE; ++vv) p.v[m][vv] = x_[m][vv][i]; }
        }
        feito_ = agora;
    }

    // Combina os modelos hora a hora.
    void combinar() {
        // pesos por variavel aprendida (usa a temperatura para as demais)
        float w[NAPRENDE][MAXM];
        for (int vv = 0; vv < NAPRENDE; ++vv) {
            double s = 0;
            for (int m = 0; m < nm_; ++m) { double inv = 1.0 / skill_[modelo_[m]][vv].mse; w[vv][m] = static_cast<float>(inv); s += inv; }
            for (int m = 0; m < nm_; ++m) w[vv][m] = static_cast<float>((1 - alfa) * w[vv][m] / s + alfa / nm_);
        }
        for (int m = 0; m < nm_; ++m) peso_[m] = w[T][m];
        for (int i = 0; i < nh_; ++i) {
            Hora& h = hora_[i];
            h.t = tempo_[i];
            int hutc = static_cast<int>(((h.t / 3600) % 24 + 24) % 24);
            for (int vv = 0; vv < NV; ++vv) {
                const float* ww = w[vv < NAPRENDE ? vv : T];
                double acc = 0, ws = 0;
                if (vv == CHUVA) { h.v[vv] = mediana_ponderada(vv, i, ww); continue; }
                if (vv == DIR) { h.v[vv] = media_circular(i, ww); continue; }
                if (vv == CODIGO) { h.v[vv] = moda_ponderada(i, ww); continue; }
                for (int m = 0; m < nm_; ++m) {
                    float x = x_[m][vv][i];
                    if (!ok(x)) continue;
                    if (vv < NAPRENDE) x -= skill_[modelo_[m]][vv].vies[hutc];
                    acc += ww[m] * x; ws += ww[m];
                }
                h.v[vv] = ws > 0 ? static_cast<float>(acc / ws) : NAN_F;
            }
            // probabilidade de chuva: fracao ponderada de modelos com >= 0,1 mm,
            // combinada com a probabilidade de conjunto do provedor (quando existe)
            double pw = 0, ps = 0;
            for (int m = 0; m < nm_; ++m) { float x = x_[m][CHUVA][i]; if (!ok(x)) continue; ps += w[T][m]; if (x >= 0.1f) pw += w[T][m]; }
            float pmod = ps > 0 ? static_cast<float>(100.0 * pw / ps) : NAN_F;
            if (ok(h.v[PROB]) && ok(pmod)) h.v[PROB] = 0.5f * h.v[PROB] + 0.5f * pmod;
            else if (ok(pmod)) h.v[PROB] = pmod;
            if (ok(h.v[VENTO]) && h.v[VENTO] < 0) h.v[VENTO] = 0;
            if (ok(h.v[RAJADA]) && ok(h.v[VENTO]) && h.v[RAJADA] < h.v[VENTO]) h.v[RAJADA] = h.v[VENTO];
            // incerteza da temperatura: espalhamento + erro residual
            double mu = h.v[T], sp = 0, wsum = 0, res = 0;
            for (int m = 0; m < nm_; ++m) { float x = x_[m][T][i]; if (!ok(x)) continue; x -= skill_[modelo_[m]][T].vies[hutc]; sp += w[T][m] * (x - mu) * (x - mu); res += w[T][m] * skill_[modelo_[m]][T].mse; wsum += w[T][m]; }
            if (wsum > 0) { sp /= wsum; res /= wsum; }
            // residual cresce com a antecedencia (~ raiz do tempo, difusao do erro)
            double lead_h = static_cast<double>(h.t - feito_) / 3600.0; if (lead_h < 0) lead_h = 0;
            double cresc = 1.0 + kmath::sqrt(lead_h / 24.0) * 0.35;
            double sig = kmath::sqrt(sp + res * cresc * cresc);
            h.sigma_t = static_cast<float>(sig);
            h.concordancia = static_cast<uint8_t>(100.0 * kmath::exp(-kmath::sqrt(sp) / 1.5));
        }
        // ancoragem na observacao (nowcast)
        if (tem_obs_) {
            int i0 = -1; for (int i = 0; i < nh_; ++i) if (hora_[i].t <= obs_.t + 1800) i0 = i;
            if (i0 >= 0 && obs_.t > hora_[i0].t - 3 * 3600) {
                const float y[3] = {obs_.temp, obs_.dew, obs_.vento};
                const Var vs[3] = {T, TD, VENTO};
                for (int q = 0; q < 3; ++q) {
                    if (!ok(y[q]) || !ok(hora_[i0].v[vs[q]])) continue;
                    float d0 = y[q] - hora_[i0].v[vs[q]];
                    for (int i = i0; i < nh_; ++i) {
                        double hh = static_cast<double>(hora_[i].t - obs_.t) / 3600.0; if (hh < 0) hh = 0;
                        double k = kmath::exp(-hh / tau_nowcast_h);
                        if (k < 0.01) break;
                        if (ok(hora_[i].v[vs[q]])) hora_[i].v[vs[q]] += static_cast<float>(d0 * k);
                        if (q == 0) hora_[i].sigma_t = static_cast<float>(hora_[i].sigma_t * (1 - 0.6 * k) + 0.5 * 0.6 * k);
                    }
                }
            }
        }
        for (int i = 0; i < nh_; ++i) {
            Hora& h = hora_[i];
            if (ok(h.v[TD]) && ok(h.v[T]) && h.v[TD] > h.v[T]) h.v[TD] = h.v[T];
            h.p10_t = h.v[T] - 1.2816f * h.sigma_t; h.p90_t = h.v[T] + 1.2816f * h.sigma_t;
            h.rh = ok(h.v[T]) && ok(h.v[TD]) ? static_cast<float>(umidade_relativa(h.v[T], h.v[TD])) : 0;
            h.sens = ok(h.v[T]) ? static_cast<float>(sensacao(h.v[T], h.rh, ok(h.v[VENTO]) ? h.v[VENTO] : 0)) : 0;
        }
    }
    float mediana_ponderada(int vv, int i, const float* w) const {
        float xs[MAXM], ws[MAXM]; int n = 0; float tot = 0;
        for (int m = 0; m < nm_; ++m) { float x = x_[m][vv][i]; if (!ok(x)) continue; xs[n] = x < 0 ? 0 : x; ws[n] = w[m]; tot += w[m]; ++n; }
        if (!n) return NAN_F;
        for (int a = 1; a < n; ++a) { float x = xs[a], y = ws[a]; int b = a - 1; while (b >= 0 && xs[b] > x) { xs[b + 1] = xs[b]; ws[b + 1] = ws[b]; --b; } xs[b + 1] = x; ws[b + 1] = y; }
        float acc = 0;
        for (int a = 0; a < n; ++a) { acc += ws[a]; if (acc >= tot / 2) return xs[a]; }
        return xs[n - 1];
    }
    float media_circular(int i, const float* w) const {
        double sx = 0, sy = 0; bool any = false;
        for (int m = 0; m < nm_; ++m) { float d = x_[m][DIR][i]; if (!ok(d)) continue; double r = d * kmath::PI / 180; sx += w[m] * kmath::cos(r); sy += w[m] * kmath::sin(r); any = true; }
        if (!any) return NAN_F;
        double a = kmath::atan2(sy, sx) * 180 / kmath::PI;
        return static_cast<float>(a < 0 ? a + 360 : a);
    }
    float moda_ponderada(int i, const float* w) const {
        float best = NAN_F, bw = -1;
        for (int m = 0; m < nm_; ++m) {
            float c = x_[m][CODIGO][i]; if (!ok(c)) continue;
            float s = 0; for (int k = 0; k < nm_; ++k) if (x_[k][CODIGO][i] == c) s += w[k];
            if (s > bw || (s == bw && c > best)) { bw = s; best = c; }
        }
        return best;
    }

    int64_t tempo_[HORAS]{};
    float x_[MAXM][NV][HORAS]{};
    uint8_t modelo_[MAXM]{};
    float peso_[MAXM]{};
    int nm_ = 0, nh_ = 0;
    Hora hora_[HORAS]{};
    Skill skill_[NMODELOS][NAPRENDE]{};
    Passado passado_[PASSADO]{};
    int64_t feito_ = 0, ultima_verif_ = 0;
    uint32_t verificacoes_ = 0;
    Obs obs_{}; bool tem_obs_ = false;
    int32_t utc_offset_ = 0; float elev_ = 0;
    Aviso inmet_[8]{}; int n_inmet_ = 0;
};

// Descricao WMO (codigos 0..99 usados pelo Open-Meteo).
inline const char* descricao_wmo(int c) {
    switch (c) {
    case 0: return "Ceu limpo"; case 1: return "Predominio de sol"; case 2: return "Parcialmente nublado"; case 3: return "Nublado";
    case 45: case 48: return "Nevoeiro";
    case 51: case 53: case 55: return "Garoa"; case 56: case 57: return "Garoa congelante";
    case 61: return "Chuva fraca"; case 63: return "Chuva moderada"; case 65: return "Chuva forte";
    case 66: case 67: return "Chuva congelante"; case 71: case 73: case 75: case 77: return "Neve";
    case 80: return "Pancadas fracas"; case 81: return "Pancadas de chuva"; case 82: return "Pancadas fortes";
    case 85: case 86: return "Pancadas de neve"; case 95: return "Trovoadas"; case 96: case 99: return "Trovoadas com granizo";
    default: return "Tempo variavel";
    }
}

} // namespace clima
