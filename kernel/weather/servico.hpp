#pragma once
// Servico de clima — busca, agenda e aprende (v2.6).
//
// Ciclo (uma conexao por vez, sem bloquear a interface):
//   LOCAL    -> ip-api.com (localizacao aproximada pelo IP) ou cidade escolhida
//               pelo usuario (geocodificacao Open-Meteo, nomes em portugues)
//   PREVISAO -> Open-Meteo, 7 modelos globais por hora, 7 dias
//   METAR    -> aviationweather.gov, estacao mais proxima (ate 60 km)
//   AVISOS   -> INMET (avisos oficiais ativos; so os que contem o ponto)
// Intervalo padrao: 30 min (15 / 30 / 60 / 180 configuraveis). Em falha de
// rede, nova tentativa com espera exponencial (1, 2, 4... ate 15 min).
#include "clima.hpp"
#include "../../net/http.hpp"

namespace clima {

// Formata com casas decimais fixas (coordenadas na URL).
inline void fmt_fixo(double v, int casas, char* out, size_t cap) {
    out[0] = 0;
    if (v < 0) { kstd::strcat_safe(out, "-", cap); v = -v; }
    double esc = 1; for (int i = 0; i < casas; ++i) esc *= 10;
    uint64_t q = static_cast<uint64_t>(v * esc + 0.5);
    kstd::cat_u64(out, q / static_cast<uint64_t>(esc), cap);
    if (casas) { kstd::strcat_safe(out, ".", cap); kstd::cat_u64_pad(out, q % static_cast<uint64_t>(esc), casas, cap); }
}

struct Lugar { double lat = 0, lon = 0; char nome[64]{}; char uf[32]{}; bool valido = false; bool manual = false; };

class Servico {
public:
    enum class Etapa : uint8_t { PARADO, LOCAL, BUSCA, PREVISAO, METAR, AVISOS, PRONTO, ERRO };

    Motor& motor() { return motor_; }
    const Motor& motor() const { return motor_; }
    const Lugar& lugar() const { return lugar_; }
    Etapa etapa() const { return etapa_; }
    const char* erro() const { return erro_; }
    const Estacao* estacao() const { return est_; }
    double estacao_km() const { return est_km_; }
    int64_t ultima_atualizacao() const { return ultima_; }
    uint32_t intervalo_min() const { return intervalo_min_; }
    void set_intervalo_min(uint32_t m) { intervalo_min_ = m < 5 ? 5 : (m > 720 ? 720 : m); }
    int64_t proxima_em(int64_t agora) const { return proxima_ > agora ? proxima_ - agora : 0; }

    // Busca de cidade (nomes em portugues). Resultados em resultados()/n_resultados().
    void buscar_cidade(net::Stack& s, const char* nome) {
        char u[net::http::URL_MAX] = "https://geocoding-api.open-meteo.com/v1/search?count=6&language=pt&format=json&name=";
        url_escape(nome, u, sizeof(u));
        n_res_ = 0;
        iniciar(s, Etapa::BUSCA, u, nullptr);
    }
    int n_resultados() const { return n_res_; }
    const Lugar& resultado(int i) const { return res_[i]; }
    void escolher(const Lugar& l) { lugar_ = l; lugar_.valido = true; lugar_.manual = true; proxima_ = 0; etapa_ = Etapa::PARADO; }
    void usar_localizacao_automatica() { lugar_ = Lugar{}; proxima_ = 0; etapa_ = Etapa::PARADO; }
    void atualizar_agora() { proxima_ = 0; if (etapa_ == Etapa::PRONTO || etapa_ == Etapa::ERRO) etapa_ = Etapa::PARADO; }

    // Chamado a cada quadro pelo app (ou pelo servico de fundo).
    // Devolve true quando chegaram dados novos.
    bool poll(net::Stack& s, int64_t agora) {
        agora_ = agora;
        if (etapa_ == Etapa::PARADO || etapa_ == Etapa::PRONTO || etapa_ == Etapa::ERRO) {
            if (agora < proxima_ || !s.up()) return false;
            if (!lugar_.valido) { iniciar(s, Etapa::LOCAL, "https://ip-api.com/json/?fields=status,lat,lon,city,regionName&lang=pt-BR", nullptr); return false; }
            pedir_previsao(s);
            return false;
        }
        http_.poll(s);
        if (http_.busy()) return false;
        bool ok_http = http_.state() == net::http::Client::State::DONE && http_.status() == 200;
        const kbuf& b = http_.body();
        const char* js = b.data ? b.data : "";
        switch (etapa_) {
        case Etapa::BUSCA:
            if (ok_http) ler_busca(js, b.size);
            etapa_ = motor_.horas() ? Etapa::PRONTO : Etapa::PARADO;
            http_.release();
            return true;
        case Etapa::LOCAL:
            if (!ok_http || !ler_ip(js, b.size)) { falhar("nao foi possivel descobrir a localizacao (escolha a cidade)"); return false; }
            http_.release();
            pedir_previsao(s);
            return false;
        case Etapa::PREVISAO:
            if (!ok_http || !motor_.carregar_openmeteo(js, b.size, agora)) { falhar(ok_http ? "resposta de previsao invalida" : http_.error()); return false; }
            http_.release();
            est_ = estacao_mais_proxima(lugar_.lat, lugar_.lon, &est_km_);
            if (est_ && est_km_ <= 60) {
                char u[160] = "https://aviationweather.gov/api/data/metar?format=json&ids=";
                kstd::strcat_safe(u, est_->icao, sizeof(u));
                iniciar(s, Etapa::METAR, u, nullptr);
            } else pedir_avisos(s);
            return true;
        case Etapa::METAR:
            if (ok_http) motor_.carregar_metar(js, b.size);       // sem METAR o motor segue so com os modelos
            http_.release();
            pedir_avisos(s);
            return true;
        case Etapa::AVISOS:
            if (ok_http) motor_.carregar_inmet(js, b.size, lugar_.lat, lugar_.lon, agora);
            http_.release();
            etapa_ = Etapa::PRONTO; falhas_ = 0; erro_[0] = 0;
            ultima_ = agora;
            proxima_ = agora + static_cast<int64_t>(intervalo_min_) * 60;
            ++ciclos_;
            return true;
        default: return false;
        }
    }
    uint32_t ciclos() const { return ciclos_; }
    // URLs montadas (para testes e diagnostico)
    const char* ultima_url() const { return url_; }
    void release() { http_.release(); }

    // Monta a URL da previsao para um ponto (publica para testes).
    static void url_previsao(double lat, double lon, char* u, size_t cap) {
        char la[24], lo[24]; fmt_fixo(lat, 4, la, sizeof(la)); fmt_fixo(lon, 4, lo, sizeof(lo));
        kstd::strcpy_safe(u, "https://api.open-meteo.com/v1/forecast?latitude=", cap); kstd::strcat_safe(u, la, cap);
        kstd::strcat_safe(u, "&longitude=", cap); kstd::strcat_safe(u, lo, cap);
        kstd::strcat_safe(u, "&hourly=", cap);
        for (int v = 0; v < NV; ++v) { if (v) kstd::strcat_safe(u, ",", cap); kstd::strcat_safe(u, CHAVE[v], cap); }
        kstd::strcat_safe(u, "&models=", cap);
        for (int m = 0; m < 7; ++m) { if (m) kstd::strcat_safe(u, ",", cap); kstd::strcat_safe(u, MODELOS[m], cap); }
        kstd::strcat_safe(u, "&forecast_days=7&timeformat=unixtime&timezone=auto", cap);
    }
    // Para testes sem rede: entrega uma resposta como se tivesse chegado.
    bool ler_ip(const char* js, size_t n) {
        json::Doc d;
        if (!d.parse(js, n)) return false;
        bool okk = kstd::streq(d.str(d.get(d.root(), "status")), "success");
        if (okk) {
            lugar_.lat = d.num(d.get(d.root(), "lat")); lugar_.lon = d.num(d.get(d.root(), "lon"));
            kstd::strcpy_safe(lugar_.nome, d.str(d.get(d.root(), "city")), sizeof(lugar_.nome));
            kstd::strcpy_safe(lugar_.uf, d.str(d.get(d.root(), "regionName")), sizeof(lugar_.uf));
            lugar_.valido = true; lugar_.manual = false;
        }
        d.release();
        return okk;
    }
    void ler_busca(const char* js, size_t n) {
        json::Doc d; n_res_ = 0;
        if (!d.parse(js, n)) return;
        int32_t arr = d.get(d.root(), "results");
        for (int32_t r = d.first(arr); r >= 0 && n_res_ < 6; r = d.next(r)) {
            Lugar& l = res_[n_res_++];
            l = Lugar{};
            l.lat = d.num(d.get(r, "latitude")); l.lon = d.num(d.get(r, "longitude"));
            kstd::strcpy_safe(l.nome, d.str(d.get(r, "name")), sizeof(l.nome));
            const char* uf = d.str(d.get(r, "admin1"));
            kstd::strcpy_safe(l.uf, uf[0] ? uf : d.str(d.get(r, "country")), sizeof(l.uf));
            l.valido = true; l.manual = true;
        }
        d.release();
    }

private:
    static void url_escape(const char* s, char* out, size_t cap) {
        static constexpr char HX[] = "0123456789ABCDEF";
        size_t o = kstd::strlen(out);
        for (; *s && o + 4 < cap; ++s) {
            unsigned char c = static_cast<unsigned char>(*s);
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_') out[o++] = static_cast<char>(c);
            else { out[o++] = '%'; out[o++] = HX[c >> 4]; out[o++] = HX[c & 15]; }
        }
        out[o] = 0;
    }
    void iniciar(net::Stack& s, Etapa e, const char* url, const char* ua) {
        etapa_ = e;
        kstd::strcpy_safe(url_, url, sizeof(url_));
        http_.set_streaming(false, false);
        http_.start_ex(s, url, "GET", "Accept: application/json\r\n", nullptr, 0, ua);
    }
    void pedir_previsao(net::Stack& s) {
        char u[net::http::URL_MAX];
        url_previsao(lugar_.lat, lugar_.lon, u, sizeof(u));
        iniciar(s, Etapa::PREVISAO, u, nullptr);
    }
    void pedir_avisos(net::Stack& s) {
        // o servidor do INMET recusa clientes sem User-Agent de navegador
        iniciar(s, Etapa::AVISOS, "https://apiprevmet3.inmet.gov.br/avisos/ativos", "Mozilla/5.0 (X11; GiraOS) NavegadorGira/" GIRAOS_VERSAO);
    }
    void falhar(const char* e) {
        kstd::strcpy_safe(erro_, e && *e ? e : "falha de rede", sizeof(erro_));
        http_.release();
        etapa_ = Etapa::ERRO;
        // espera exponencial: 1, 2, 4, 8, 15 min
        int64_t esp = 60LL << (falhas_ < 4 ? falhas_ : 4); if (esp > 900) esp = 900;
        ++falhas_;
        proxima_ = agora_ + esp;
    }

    Motor motor_{};
    net::http::Client http_{};
    Lugar lugar_{};
    Lugar res_[6]{}; int n_res_ = 0;
    Etapa etapa_ = Etapa::PARADO;
    const Estacao* est_ = nullptr; double est_km_ = 0;
    int64_t agora_ = 0, ultima_ = 0, proxima_ = 0;
    uint32_t intervalo_min_ = 30, falhas_ = 0, ciclos_ = 0;
    char erro_[120]{};
    char url_[net::http::URL_MAX]{};
};

// Servico unico do sistema (o app e o relogio da barra compartilham).
inline Servico& servico() { static Servico s; return s; }

} // namespace clima
