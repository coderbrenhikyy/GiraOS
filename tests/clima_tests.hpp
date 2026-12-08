#pragma once
// v2.6 — motor de clima "Fusao GiraOS": fisica, geometria, leitura das APIs
// reais (fixtures gravadas de Open-Meteo, METAR e INMET) e — o principal —
// prova numerica de que a fusao aprende: com modelos sinteticos de erro
// conhecido, o combinado tem de ficar MELHOR que o melhor modelo isolado.
#include "../kernel/weather/clima.hpp"

namespace climatest {

using Leitor = bool (*)(const char* caminho, kbuf& out);

inline bool perto(double a, double b, double tol) { return a > b - tol && a < b + tol; }

// Gerador deterministico (xorshift) + normal por Box-Muller.
struct Rng {
    uint64_t s = 0x9E3779B97F4A7C15ULL;
    double u() { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return static_cast<double>(s >> 11) / 9007199254740992.0; }
    double normal() { double a = u(), b = u(); if (a < 1e-12) a = 1e-12; return kmath::sqrt(-2 * kmath::log(a)) * kmath::cos(2 * kmath::PI * b); }
};

// Atmosfera "verdadeira" sintetica: ciclo diurno + frente fria no dia 9.
inline double verdade(int64_t t) {
    double h = static_cast<double>((t / 3600) % 24);
    double dia = static_cast<double>(t / 86400 % 1000);
    return 24 + 5 * kmath::sin((h - 9) / 24.0 * 2 * kmath::PI) - (dia >= 9 && dia < 11 ? 4 : 0);
}

// Monta uma resposta Open-Meteo com 3 modelos:
//   ecmwf = verdade + ruido 0,6 C;  gfs = verdade + 2,5 C de vies + ruido 0,8;
//   icon  = verdade + ruido 2,5 C (modelo ruim)
inline void resposta(kbuf& b, int64_t t0, Rng& r, int horas) {
    const char* nomes[3] = {"ecmwf_ifs025", "gfs_seamless", "icon_seamless"};
    const double vies[3] = {0, 2.5, 0}, ruido[3] = {0.6, 0.8, 2.5};
    b.clear();
    b.append("{\"utc_offset_seconds\":-10800,\"elevation\":5,\"hourly\":{\"time\":[");
    for (int i = 0; i < horas; ++i) { if (i) b.push(','); b.append_i64(t0 + i * 3600); }
    b.append("]");
    for (int m = 0; m < 3; ++m) {
        b.append(",\"temperature_2m_"); b.append(nomes[m]); b.append("\":[");
        for (int i = 0; i < horas; ++i) {
            if (i) b.push(',');
            double v = verdade(t0 + i * 3600) + vies[m] + ruido[m] * r.normal() * (1 + i / 48.0);
            int64_t c = static_cast<int64_t>(v * 100 + (v >= 0 ? 0.5 : -0.5));
            b.append_i64(c / 100); b.push('.'); int64_t f = c % 100; if (f < 0) f = -f; if (f < 10) b.push('0'); b.append_i64(f);
        }
        b.append("],\"precipitation_"); b.append(nomes[m]); b.append("\":[");
        for (int i = 0; i < horas; ++i) { if (i) b.push(','); b.append(m == 2 && i % 5 == 0 ? "3" : "0"); }
        b.append("]");
    }
    b.append("}}");
}

inline void test_fisica() {
    CHECK(perto(kmath::atan2(1, 1), kmath::PI / 4, 1e-8) && perto(kmath::atan2(-1, -1), -3 * kmath::PI / 4, 1e-8)
          && perto(kmath::atan2(1, 0), kmath::PI / 2, 1e-12) && perto(kmath::atan(0.5), 0.4636476090008061, 1e-8)
          && perto(kmath::atan(10), 1.4711276743037347, 1e-8), "clima: atan/atan2 com erro < 1e-8 rad");
    CHECK(perto(clima::umidade_relativa(25, 25), 100, 0.01) && perto(clima::umidade_relativa(30, 10), 28.9, 0.6), "clima: umidade relativa (Magnus-Tetens)");
    CHECK(perto(clima::sensacao(32.2, 70, 5), 41.1, 0.8), "clima: indice de calor NOAA (90 F, 70% -> 106 F)");
    CHECK(perto(clima::sensacao(0, 80, 20), -5.2, 0.3), "clima: sensacao de frio (wind chill)");
    double d = clima::haversine_km(-22.910, -43.163, -23.626, -46.656);
    CHECK(perto(d, 366, 4), "clima: distancia Santos Dumont -> Congonhas ~366 km (haversine)");
    const clima::Estacao* e = clima::estacao_mais_proxima(-22.97, -43.18);     // Copacabana
    CHECK(e && kstd::streq(e->icao, "SBRJ"), "clima: estacao METAR mais proxima de Copacabana = SBRJ");
    e = clima::estacao_mais_proxima(-3.10, -60.02);
    CHECK(e && kstd::streq(e->icao, "SBEG"), "clima: estacao mais proxima de Manaus = SBEG");
    CHECK(clima::inmet_epoch("2026-12-07 23:59") == 1796698740 && clima::inmet_epoch("xx") == 0, "clima: horario do INMET (Brasilia) -> UTC");
}

inline void test_apis_reais(Leitor ler, const char* dir) {
    char p[256]; kbuf f; const char* js; size_t n;
    static clima::Motor m;
    kstd::strcpy_safe(p, dir, sizeof(p)); kstd::strcat_safe(p, "/clima/openmeteo_rio.json", sizeof(p));
    js = ler(p, f) ? f.data : nullptr; n = f.size;
    CHECK(js && m.carregar_openmeteo(js, n, 1796612400), "clima: le resposta real do Open-Meteo (7 modelos)");
    if (js) {
        CHECK(m.modelos() == 7 && m.horas() == 168 && m.utc_offset() == -10800, "clima: 7 modelos x 168 horas, fuso -3 h");
        bool plaus = true;
        for (int i = 0; i < m.horas(); ++i) { const clima::Hora& h = m.hora(i); if (!(h.v[clima::T] > 5 && h.v[clima::T] < 45 && h.rh >= 0 && h.rh <= 100 && h.sigma_t > 0 && h.p10_t < h.v[clima::T] && h.p90_t > h.v[clima::T])) plaus = false; }
        CHECK(plaus, "clima: todas as horas fisicamente plausiveis, com intervalo P10..P90");
        float ws = 0; for (int i = 0; i < m.modelos(); ++i) ws += m.peso(i);
        CHECK(perto(ws, 1, 1e-4), "clima: pesos somam 1");
        clima::Motor::Dia dd[8]; int k = m.dias(dd, 8);
        CHECK(k >= 7 && k <= 8 && dd[1].tmin <= dd[1].tmax && dd[1].codigo >= 0, "clima: resumo diario (min/max/chuva/codigo)");
    }
    kstd::strcpy_safe(p, dir, sizeof(p)); kstd::strcat_safe(p, "/clima/metar_sbrj.json", sizeof(p));
    js = ler(p, f) ? f.data : nullptr; n = f.size;
    CHECK(js && m.carregar_metar(js, n) && m.tem_obs() && kstd::streq(m.obs().icao, "SBRJ") && kstd::starts_with(m.obs().raw, "METAR SBRJ"), "clima: le METAR real (SBRJ)");
    kstd::strcpy_safe(p, dir, sizeof(p)); kstd::strcat_safe(p, "/clima/inmet_ativos.json", sizeof(p));
    js = ler(p, f) ? f.data : nullptr; n = f.size;
    if (js) {
        int64_t agora = clima::inmet_epoch("2026-12-07 12:00");
        int rio = m.carregar_inmet(js, n, -22.91, -43.16, agora);
        printf("  [clima] INMET Rio: %d avisos", rio); for (int i = 0; i < m.n_inmet(); ++i) printf(" | %s %s %lld..%lld", m.inmet(i).titulo, clima::grau_nome(m.inmet(i).grau), static_cast<long long>(m.inmet(i).inicio), static_cast<long long>(m.inmet(i).fim)); printf(" (agora %lld)\n", static_cast<long long>(agora));
        CHECK(rio == 2 && m.inmet(0).grau == clima::Grau::POTENCIAL && kstd::streq(m.inmet(0).titulo, "Tempestade") && kstd::contains(m.inmet(0).detalhe, "mm/h"), "clima: INMET real — Rio dentro de 2 avisos (poligono)");
        CHECK(m.carregar_inmet(js, n, -8.05, -34.90, agora) == 0, "clima: INMET real — Recife fora de todos os avisos");
        CHECK(m.carregar_inmet(js, n, -15.79, -47.88, agora) == 1, "clima: INMET real — Brasilia so no aviso de amanha");
        CHECK(m.carregar_inmet(js, n, -22.91, -43.16, clima::inmet_epoch("2026-12-09 00:30")) == 0, "clima: avisos vencidos sao descartados");
    } else CHECK(false, "clima: fixture do INMET ausente");
    // GeoJSON com furo e MultiPolygon
    const char* gj = "{\"type\":\"MultiPolygon\",\"coordinates\":[[[[0,0],[10,0],[10,10],[0,10],[0,0]],[[4,4],[6,4],[6,6],[4,6],[4,4]]],[[[20,20],[22,20],[22,22],[20,20]]]]}";
    CHECK(clima::geojson_contem(gj, kstd::strlen(gj), 2, 2) && !clima::geojson_contem(gj, kstd::strlen(gj), 5, 5)
          && clima::geojson_contem(gj, kstd::strlen(gj), 20.5, 21.5) && !clima::geojson_contem(gj, kstd::strlen(gj), 15, 15), "clima: poligono com furo e MultiPolygon");
    f.release();
}

// A prova: 21 dias de rodadas a cada 6 h e observacao a cada hora.
inline void test_aprendizado() {
    static clima::Motor m;
    Rng r; kbuf b;
    int64_t t0 = 1796601600 - 1796601600 % 86400;      // meia-noite UTC
    double e_fus = 0, e_best = 0, e_media = 0; int ne = 0;
    double ecmwf_mae = 0, gfs_mae = 0, icon_mae = 0;
    for (int hora = 0; hora < 21 * 24; ++hora) {
        int64_t t = t0 + hora * 3600;
        if (hora % 6 == 0) { resposta(b, t, r, 72); m.carregar_openmeteo(b.data, b.size, t); }
        // avalia a previsao para daqui a 24 h (antes de ver a observacao)
        if (hora >= 14 * 24) {
            int i = m.indice(t + 24 * 3600);
            double y = verdade(m.hora(i).t);
            e_fus += kmath::fabs(m.hora(i).v[clima::T] - y);
            double s = 0; for (int k = 0; k < m.modelos(); ++k) s += m.modelo_valor(k, clima::T, i);
            e_media += kmath::fabs(s / m.modelos() - y);
            ecmwf_mae += kmath::fabs(m.modelo_valor(0, clima::T, i) - y);
            gfs_mae += kmath::fabs(m.modelo_valor(1, clima::T, i) - y);
            icon_mae += kmath::fabs(m.modelo_valor(2, clima::T, i) - y);
            ++ne;
        }
        clima::Obs o; o.t = t; o.temp = static_cast<float>(verdade(t) + 0.1 * r.normal()); kstd::strcpy_safe(o.icao, "TEST", 8);
        m.observar(o);
    }
    e_fus /= ne; e_media /= ne; ecmwf_mae /= ne; gfs_mae /= ne; icon_mae /= ne;
    e_best = ecmwf_mae < gfs_mae ? ecmwf_mae : gfs_mae; if (icon_mae < e_best) e_best = icon_mae;
    float vies_gfs = 0; for (int h = 0; h < 24; ++h) vies_gfs += m.skill(1, clima::T).vies[h]; vies_gfs /= 24;
    printf("  [clima] vies aprendido do GFS: %.2f C\n", static_cast<double>(vies_gfs));
    CHECK(perto(vies_gfs, 2.5, 0.35), "clima: aprende o vies do GFS (+2,5 C) por hora do dia");
    CHECK(m.peso(0) > m.peso(2) && m.peso(1) > m.peso(2), "clima: modelo ruidoso (ICON sintetico) perde peso");
    CHECK(e_fus < e_best && e_fus < e_media, "clima: fusao supera o MELHOR modelo isolado e a media simples (24 h)");
    printf("  [clima] MAE 24 h: fusao %.2f | melhor modelo %.2f | media %.2f | gfs %.2f | icon %.2f (C)\n", e_fus, e_best, e_media, gfs_mae, icon_mae);
    CHECK(m.verificacoes() > 400, "clima: verificacoes contadas uma vez por hora");
    // nowcast: observacao 3 C acima -> agora fica perto da observacao, +12 h volta ao modelo
    int64_t tn = t0 + 21 * 24 * 3600;
    resposta(b, tn, r, 72); m.carregar_openmeteo(b.data, b.size, tn);
    float antes0 = m.hora(0).v[clima::T], antes12 = m.hora(12).v[clima::T];
    clima::Obs o; o.t = tn; o.temp = antes0 + 3; m.observar(o);
    double d12 = m.hora(12).v[clima::T] - antes12, esperado = 3 * kmath::exp(-12.0 / m.tau_nowcast_h);
    printf("  [clima] nowcast: h0 %.2f (obs %.2f) | desvio em +12 h %.2f (teoria %.2f)\n", static_cast<double>(m.hora(0).v[clima::T]), static_cast<double>(o.temp), d12, esperado);
    CHECK(perto(m.hora(0).v[clima::T], o.temp, 0.05) && perto(d12, esperado, 0.15), "clima: nowcast ancora na observacao e decai com e^(-h/tau)");
    // persistencia
    static uint8_t blob[8192];
    size_t bn = m.salvar(blob, sizeof(blob));
    static clima::Motor m2;
    CHECK(bn && m2.restaurar(blob, bn) && m2.verificacoes() == m.verificacoes() && perto(m2.skill(1, clima::T).vies[5], m.skill(1, clima::T).vies[5], 1e-6), "clima: aprendizado salvo e restaurado");
    blob[0] = 'X';
    CHECK(!m2.restaurar(blob, bn), "clima: arquivo de aprendizado corrompido recusado");
    // chuva: mediana ponderada nao inventa garoa quando so o modelo ruim chove
    CHECK(m.hora(5).v[clima::CHUVA] == 0, "clima: chuva por mediana ponderada (um modelo isolado nao molha a previsao)");
    b.release();
}

inline void test_avisos() {
    static clima::Motor m;
    int64_t t0 = 1796601600;
    kbuf b;
    b.append("{\"utc_offset_seconds\":-10800,\"hourly\":{\"time\":[");
    for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append_i64(t0 + i * 3600); }
    b.append("],\"temperature_2m_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append("34"); }
    b.append("],\"dew_point_2m_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append(i == 14 ? "2" : "20"); }
    b.append("],\"precipitation_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append(i == 18 ? "35" : "0"); }
    b.append("],\"wind_gusts_10m_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append(i == 18 ? "110" : "20"); }
    b.append("],\"cape_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append(i == 18 ? "3000" : "100"); }
    b.append("],\"uv_index_ecmwf_ifs025\":["); for (int i = 0; i < 24; ++i) { if (i) b.push(','); b.append(i == 12 ? "11.5" : "2"); }
    b.append("]}}");
    CHECK(m.carregar_openmeteo(b.data, b.size, t0), "clima: previsao sintetica de tempo severo");
    clima::Aviso av[8]; int k = m.avisos_proprios(t0, av, 8);
    auto grau = [&](const char* tit) { for (int i = 0; i < k; ++i) if (kstd::contains(av[i].titulo, tit)) return av[i].grau; return clima::Grau::NENHUM; };
    CHECK(grau("Chuvas") == clima::Grau::PERIGO, "clima: 35 mm/h -> Perigo (limiar INMET 30-60 mm/h)");
    CHECK(grau("vendaval") == clima::Grau::GRANDE, "clima: rajada 110 km/h -> Grande Perigo (>100 km/h)");
    CHECK(grau("Tempestade") == clima::Grau::PERIGO, "clima: CAPE 3000 + chuva forte -> tempestade");
    CHECK(grau("umidade") == clima::Grau::PERIGO, "clima: T 34 C / Td 2 C (UR 13,3%) -> baixa umidade, Perigo (20%-12%)");
    CHECK(grau("Calor") >= clima::Grau::POTENCIAL && grau("UV") == clima::Grau::PERIGO, "clima: calor e UV extremo");
    CHECK(kstd::streq(av[0].fonte, "GiraOS"), "clima: avisos proprios identificados como GiraOS");
    b.release();
}

inline void test_clima(Leitor ler, const char* fixtures) {
    test_fisica();
    test_apis_reais(ler, fixtures);
    test_aprendizado();
    test_avisos();
}

} // namespace climatest
