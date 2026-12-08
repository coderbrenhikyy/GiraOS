#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Radio FM/AM com RDS (sintonizador local).
//
// Este e o radio de SINTONIZADOR (chip FM/AM, ex.: Silicon Labs Si470x via
// USB — wdb::Kind::FM_RADIO). Nao confundir com o app de radio pela
// internet (`audio::RadioPlayer`, kernel/audio/radio.hpp — Icecast/SHOUTcast,
// MP3/AAC): aquele toca stream de rede; este sintoniza o ar. A integracao
// entre os dois esta documentada no fim deste header e em INTEGRACAO.md —
// o arquivo radio.hpp NAO foi editado.
//
// Cobre: sintonia FM/AM, varredura de estacoes com limiar de sinal, RDS
// basico (nome da estacao PS + radiotexto, grupos 0A/2A) e presets. O
// backend real (I2C do Si470x, demodulador, saida PCM para audio::Sink)
// NAO existe nesta entrega — NAO TESTADO em hardware fisico. O FakeRadio
// abaixo e o backend simulado para os testes do host.
//
// Freestanding: so "../include/types.hpp" e "../arch/wireless_db.hpp".

#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"

namespace radiofm {

enum class Band : uint8_t { FM = 0, AM = 1 };

inline const char* band_name(Band b) { return b == Band::AM ? "AM" : "FM"; }

// FM Brasil: 76–108 MHz (faixa estendida; 87,5–108 MHz e a faixa comercial
// mais comum). AM: 530–1700 kHz. Passo de varredura: FM 100 kHz, AM 10 kHz.
inline constexpr uint32_t FM_MIN_KHZ  = 76000;
inline constexpr uint32_t FM_MAX_KHZ  = 108000;
inline constexpr uint32_t FM_STEP_KHZ = 100;
inline constexpr uint32_t AM_MIN_KHZ  = 530;
inline constexpr uint32_t AM_MAX_KHZ  = 1700;
inline constexpr uint32_t AM_STEP_KHZ = 10;

inline bool freq_in_band(Band b, uint32_t f_khz) {
    return b == Band::FM ? (f_khz >= FM_MIN_KHZ && f_khz <= FM_MAX_KHZ)
                         : (f_khz >= AM_MIN_KHZ && f_khz <= AM_MAX_KHZ);
}
inline uint32_t step_khz(Band b) { return b == Band::FM ? FM_STEP_KHZ : AM_STEP_KHZ; }

// [FUSAO-M1] Do modulo drivers: freq_valid() e o mesmo teste de
// freq_in_band() com o nome do modulo; round_freq() arredonda para o
// passo da banda (0 = fora da faixa, nunca um valor inventado).
inline bool freq_valid(Band b, uint32_t khz) { return freq_in_band(b, khz); }
inline uint32_t round_freq(Band b, uint32_t khz) {
    if (!freq_in_band(b, khz)) return 0;
    uint32_t step = step_khz(b);
    uint32_t lo = (b == Band::FM ? FM_MIN_KHZ : AM_MIN_KHZ);
    return lo + ((khz - lo) / step) * step;
}

struct Station {
    Band     band = Band::FM;
    uint32_t freq_khz = 0;
    int8_t   signal = -1;        // 0..100, -1 = nao medido
    bool     stereo = false;     // FM estereo (piloto de 19 kHz detectado)
    char     name[48] = "";      // nome (RDS PS ou rotulo da varredura)
    char     rds_ps[9] = "";     // PS do RDS (8 caracteres + '\0')
    char     rds_text[65] = "";  // radiotexto (ate 64 caracteres + '\0')
    uint16_t pi_code = 0;        // PI do RDS (identifica a rede)
};

// ------------------------------------------------------------- RDS
// Grupo RDS = 4 blocos de 16 bits de informacao (A=PI, B, C, D), aqui como
// 8 bytes big-endian. Implementado (EN 50067):
//   * grupo 0A (Basic Tuning): PS — 2 caracteres no bloco D; o indice do
//     par (0..3) esta nos 2 bits baixos do bloco B;
//   * grupo 2A (Radiotext): 4 caracteres nos blocos C e D; o segmento
//     (0..15) esta nos 4 bits baixos do bloco B.
// Outras variantes (0B, 2B, 4A...) nao sao interpretadas: devolvem false
// em vez de inventar dados. Caracteres fora de 0x20..0x7E sao recusados
// (o RDS real usa tabela propria; aqui so ASCII imprimivel).
// [FUSAO-M1] Dispositivo de radio detectado (modulo drivers). O Manager
// da v2.1 continua sendo o dono da sintonia (attach de RadioBackend);
// RadioDevice so carrega a identidade do hardware USB.
struct RadioDevice {
    bool present = false;
    bool usb = false;
    uint16_t vid = 0, pid = 0;
    Band band = Band::FM;
    char name[64] = "";
    char driver[32] = "";
    bool needs_firmware = false;
};

// Deteccao por USB via tabela wdb (Si470x, radioSHARK; SDR RTL2832U
// tambem serve como radio FM, com demodulacao por software).
inline bool detect_usb(uint16_t vid, uint16_t pid, RadioDevice& out) {
    const wdb::Chip* c = wdb::lookup(true, vid, pid);
    if (!c || !wdb::is_radio(c->kind)) { out = RadioDevice{}; return false; }
    out = RadioDevice{};
    out.present = true; out.usb = true; out.vid = vid; out.pid = pid;
    out.band = Band::FM;
    kstd::strcpy_safe(out.name, c->name, sizeof(out.name));
    kstd::strcpy_safe(out.driver, c->driver, sizeof(out.driver));
    out.needs_firmware = c->firmware && c->firmware[0];
    return true;
}

struct RdsState {
    uint16_t pi = 0;
    bool     has_pi = false;
    char     ps[9] = "";         // 8 caracteres
    uint8_t  ps_mask = 0;        // bit i = par de caracteres i recebido
    char     text[65] = "";
    uint8_t  text_mask = 0;      // bit i = segmento i recebido (16 bits -> 2 bytes)
    uint16_t text_seg_mask = 0;
};

inline uint16_t rd16be(const uint8_t* p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

// Alimenta um grupo RDS (8 bytes). Devolve true quando o grupo era 0A/2A
// valido e atualizou o estado; false quando ignorado ou malformado.
inline bool rds_feed(RdsState& st, const uint8_t g[8]) {
    if (!g) return false;
    uint16_t a = rd16be(g + 0), b = rd16be(g + 2), c = rd16be(g + 4), d = rd16be(g + 6);
    uint8_t type = static_cast<uint8_t>((b >> 12) & 0x0F);
    uint8_t version = static_cast<uint8_t>((b >> 11) & 0x01);
    if (version != 0) return false;                 // so versao A (0A/2A)
    if (!st.has_pi) { st.pi = a; st.has_pi = true; }
    else if (st.pi != a) return false;              // outro PI no meio: ignora
    if (type == 0) {
        uint8_t idx = static_cast<uint8_t>(b & 0x03);
        char ch0 = static_cast<char>(d >> 8), ch1 = static_cast<char>(d & 0xFF);
        if (ch0 < 0x20 || ch0 > 0x7E || ch1 < 0x20 || ch1 > 0x7E) return false;
        st.ps[idx * 2] = ch0;
        st.ps[idx * 2 + 1] = ch1;
        st.ps[8] = 0;
        st.ps_mask = static_cast<uint8_t>(st.ps_mask | (1u << idx));
        return true;
    }
    if (type == 2) {
        uint8_t seg = static_cast<uint8_t>(b & 0x0F);
        char ch[4] = {static_cast<char>(c >> 8), static_cast<char>(c & 0xFF),
                      static_cast<char>(d >> 8), static_cast<char>(d & 0xFF)};
        for (int i = 0; i < 4; ++i) if (ch[i] < 0x20 || ch[i] > 0x7E) return false;
        for (int i = 0; i < 4; ++i) st.text[seg * 4 + i] = ch[i];
        st.text[64] = 0;
        st.text_seg_mask = static_cast<uint16_t>(st.text_seg_mask | (1u << seg));
        return true;
    }
    return false;
}

inline bool rds_ps_complete(const RdsState& st) { return st.ps_mask == 0x0F; }

// [FASE 1.1 v2.3] Estrutura de array segura para grupos RDS decodificados (sem heap).
struct RdsGroup {
    uint16_t pi = 0;
    uint8_t  group_type = 0;   // 0..15
    bool     version_b = false;
    uint8_t  pty = 0;
    uint8_t  seg_idx = 0;
    char     chars[5]{};       // ate 4 bytes ASCII filtrados + NUL
    uint8_t  nchars = 0;
};

inline bool rds_parse_group(const uint8_t* g, size_t len, RdsGroup& out) {
    out = RdsGroup{};
    if (!g || len < 8) return false;
    uint16_t a = static_cast<uint16_t>((g[0] << 8) | g[1]);
    uint16_t b = static_cast<uint16_t>((g[2] << 8) | g[3]);
    uint16_t c = static_cast<uint16_t>((g[4] << 8) | g[5]);
    uint16_t d = static_cast<uint16_t>((g[6] << 8) | g[7]);
    out.pi = a;
    out.group_type = static_cast<uint8_t>((b >> 12) & 0x0F);
    out.version_b  = ((b >> 11) & 1u) != 0;
    out.pty        = static_cast<uint8_t>((b >> 5) & 0x1F);
    auto clean = [](uint8_t ch) -> char { return (ch >= 0x20 && ch <= 0x7E) ? static_cast<char>(ch) : ' '; };
    if (out.group_type == 0) {
        out.seg_idx = static_cast<uint8_t>(b & 0x03);
        out.chars[0] = clean(static_cast<uint8_t>((d >> 8) & 0xFF));
        out.chars[1] = clean(static_cast<uint8_t>(d & 0xFF));
        out.chars[2] = '\0';
        out.nchars = 2;
        return true;
    }
    if (out.group_type == 2 && !out.version_b) {
        out.seg_idx = static_cast<uint8_t>(b & 0x0F);
        out.chars[0] = clean(static_cast<uint8_t>((c >> 8) & 0xFF));
        out.chars[1] = clean(static_cast<uint8_t>(c & 0xFF));
        out.chars[2] = clean(static_cast<uint8_t>((d >> 8) & 0xFF));
        out.chars[3] = clean(static_cast<uint8_t>(d & 0xFF));
        out.chars[4] = '\0';
        out.nchars = 4;
        return true;
    }
    return false;
}

struct RdsRing {
    static constexpr size_t CAP = 32;
    RdsGroup items[CAP]{};
    size_t   count = 0;
    bool push(const RdsGroup& rg) {
        if (count >= CAP) return false;
        items[count++] = rg;
        return true;
    }
    void clear() { count = 0; }
};

// ------------------------------------------------------------- backend
// Fronteira com o hardware. O backend real (Si470x via I2C/USB, RDS por
// hardware, PCM para o Sink) nao existe nesta entrega.
struct RadioBackend {
    virtual ~RadioBackend() {}
    virtual bool tune(Band b, uint32_t freq_khz) = 0;
    virtual int8_t signal() const = 0;              // 0..100, -1 = sem medida
    virtual bool stereo() const = 0;
    // Le ate `len` grupos RDS brutos (8 bytes cada). Devolve grupos lidos.
    virtual size_t read_rds(uint8_t* buf, size_t len) = 0;
};

// Backend simulado com estacoes fixas (marcadas como simuladas):
//   FM: 87.5 "Gira FM", 101.1 "Radio Horizonte", 106.5 "Onda Livre"
//   AM: 720 "AM Gira", 1010 "Voz do Vale"
// O sinal cai 1 ponto a cada passo de distancia da estacao; fora do alcance
// fica o piso de ruido (8). Deterministico, sem aleatoriedade.
struct FakeRadio : RadioBackend {
    struct FakeStation { Band band; uint32_t freq; const char* name; uint16_t pi; bool stereo; };
    static constexpr FakeStation kStations[5] = {
        {Band::FM, 87500,  "Gira FM",          0x4321, true},
        {Band::FM, 101100, "Radio Horizonte",  0x1234, true},
        {Band::FM, 106500, "Onda Livre",       0x5678, true},
        {Band::AM, 720,    "AM Gira",          0x9ABC, false},
        {Band::AM, 1010,   "Voz do Vale",      0xDEF0, false},
    };
    Band     band = Band::FM;
    uint32_t freq_khz = 0;
    bool     tuned = false;
    uint32_t rds_calls = 0;      // grupos RDS ja entregues (para o teste)

    static int8_t fake_signal_at(Band b, uint32_t f) {
        int8_t best = 8;         // piso de ruido
        for (const FakeStation& s : kStations) {
            if (s.band != b) continue;
            uint32_t dist = f > s.freq ? f - s.freq : s.freq - f;
            uint32_t steps = dist / step_khz(b);
            int32_t v = 92 - static_cast<int32_t>(steps);
            if (v > best) best = static_cast<int8_t>(v > 100 ? 100 : v);
        }
        return best;
    }
    bool tune(Band b, uint32_t f) override {
        if (!freq_in_band(b, f)) { tuned = false; return false; }
        band = b; freq_khz = f; tuned = true; rds_calls = 0;
        return true;
    }
    int8_t signal() const override { return tuned ? fake_signal_at(band, freq_khz) : -1; }
    bool stereo() const override {
        if (!tuned || band != Band::FM) return false;
        for (const FakeStation& s : kStations)
            if (s.band == Band::FM && s.freq == freq_khz) return s.stereo;
        return false;
    }
    // Entrega grupos 0A do PS da estacao sintonizada (4 grupos, 1 por par),
    // depois nada. Sem estacao exata, nenhum grupo.
    size_t read_rds(uint8_t* buf, size_t len) override {
        if (!tuned || !buf || len < 8) return 0;
        const FakeStation* stn = nullptr;
        for (const FakeStation& s : kStations)
            if (s.band == band && s.freq == freq_khz) stn = &s;
        if (!stn || rds_calls >= 4) return 0;
        uint8_t idx = static_cast<uint8_t>(rds_calls);
        // Grupo 0A: A=PI, B=0x0000|idx, C=0, D=2 caracteres do nome.
        char name8[9] = "";
        kstd::strcpy_safe(name8, stn->name, sizeof(name8));
        size_t nl = kstd::strlen(name8);
        for (size_t i = nl; i < 8; ++i) name8[i] = ' ';
        name8[8] = 0;
        buf[0] = static_cast<uint8_t>(stn->pi >> 8); buf[1] = static_cast<uint8_t>(stn->pi & 0xFF);
        buf[2] = 0x00; buf[3] = idx;                  // tipo 0, versao A, par idx
        buf[4] = 0x00; buf[5] = 0x00;
        buf[6] = static_cast<uint8_t>(name8[idx * 2]);
        buf[7] = static_cast<uint8_t>(name8[idx * 2 + 1]);
        ++rds_calls;
        return 1;
    }
};

// ------------------------------------------------------------- presets
struct Presets {
    static constexpr int MAX = 12;
    Station slots[MAX]{};
    bool    used[MAX]{};

    bool save(int i, const Station& s) {
        if (i < 0 || i >= MAX) return false;
        slots[i] = s; used[i] = true;
        return true;
    }
    const Station* recall(int i) const {
        if (i < 0 || i >= MAX || !used[i]) return nullptr;
        return &slots[i];
    }
    bool clear(int i) {
        if (i < 0 || i >= MAX) return false;
        used[i] = false; slots[i] = Station{};
        return true;
    }
    int count() const {
        int n = 0;
        for (int i = 0; i < MAX; ++i) if (used[i]) ++n;
        return n;
    }
};

// ------------------------------------------------------------- gerente
struct Manager {
    RadioBackend* backend = nullptr;   // nao possui: o dono e o boot/driver_mgr
    Band          band = Band::FM;
    uint32_t      freq_khz = 0;
    RdsState      rds{};
    Presets       presets{};

    void attach(RadioBackend* b) { backend = b; }

    // [FUSAO-M1] Acessores usados por ui/shell_drivers.hpp e
    // ui/app_connect_drivers.hpp (o modulo os chamava de metodos; aqui
    // sao so leituras dos campos publicos do Manager).
    bool present() const { return backend != nullptr; }
    bool tuned() const { return freq_khz != 0; }

    bool tune(Band b, uint32_t f) {
        if (!backend) return false;
        if (!backend->tune(b, f)) return false;
        band = b; freq_khz = f; rds = RdsState{};
        return true;
    }
    bool tune_station(const Station& s) { return tune(s.band, s.freq_khz); }
    int8_t signal() const { return backend ? backend->signal() : -1; }
    bool stereo() const { return backend ? backend->stereo() : false; }

    // Le os grupos RDS disponiveis e atualiza o estado (PS/texto).
    void poll_rds() {
        if (!backend) return;
        uint8_t g[8];
        while (backend->read_rds(g, sizeof(g)) == 1) rds_feed(rds, g);
    }
    // Estacao atual com os dados RDS ja recebidos (nome = PS quando completo).
    Station current() const {
        Station s{};
        s.band = band; s.freq_khz = freq_khz;
        s.signal = signal(); s.stereo = stereo();
        s.pi_code = rds.pi;
        kstd::strcpy_safe(s.rds_ps, rds.ps, sizeof(s.rds_ps));
        kstd::strcpy_safe(s.rds_text, rds.text, sizeof(s.rds_text));
        if (rds_ps_complete(rds)) kstd::strcpy_safe(s.name, rds.ps, sizeof(s.name));
        return s;
    }

    // Varredura da banda com deteccao de PICOS: uma estacao e registrada
    // quando o sinal, apos subir, volta a cair (maximo local) e o pico esta
    // >= threshold. Um limiar puro registraria cada passo ao redor da
    // estacao como "estacao" — aqui cada transmissor aparece uma vez.
    // Devolve quantas foram encontradas (<= cap).
    int scan(Band b, int8_t threshold, Station* out, int cap) {
        if (!backend || !out || cap <= 0) return 0;
        int found = 0;
        uint32_t step = step_khz(b);
        uint32_t lo = (b == Band::FM ? FM_MIN_KHZ : AM_MIN_KHZ);
        uint32_t hi = (b == Band::FM ? FM_MAX_KHZ : AM_MAX_KHZ);
        int8_t prev_s = -1;
        uint32_t prev_f = 0;
        bool rising = false;
        for (uint32_t f = lo;; f += step) {
            if (!backend->tune(b, f)) { prev_s = -1; rising = false; }
            else {
                int8_t s = backend->signal();
                if (prev_s >= 0) {
                    if (s > prev_s) rising = true;
                    else if (s < prev_s && rising && prev_s >= threshold && found < cap) {
                        Station st{};
                        st.band = b; st.freq_khz = prev_f; st.signal = prev_s;
                        // stereo so vale na frequencia exata do pico
                        backend->tune(b, prev_f);
                        st.stereo = backend->stereo();
                        out[found++] = st;
                        rising = false;
                    }
                }
                prev_s = s; prev_f = f;
            }
            if (f > hi - step) break;
        }
        if (rising && prev_s >= threshold && found < cap) {
            Station st{};
            st.band = b; st.freq_khz = prev_f; st.signal = prev_s;
            backend->tune(b, prev_f);
            st.stereo = backend->stereo();
            out[found++] = st;
        }
        // O estado volta para a frequencia anterior (a varredura nao rouba o dial).
        if (freq_khz) backend->tune(band, freq_khz);
        return found;
    }
};

// ------------------------------------------------- integracao com o app de radio
// O app de radio pela internet (`audio::RadioPlayer`, kernel/audio/radio.hpp)
// toca URLs (Icecast/SHOUTcast/HLS) e entrega PCM ao `audio::Sink` via
// resample/volume. O sintonizador FM/AM NAO passa por ele: e outra FONTE.
// Ponto exato de integracao (a implementar no app, fora deste header):
//   * o app ganha uma fonte "FM/AM" ao lado de "Internet": quando ativa, o
//     RadioPlayer e parado (stop) e o PCM demodulado pelo backend FM vai
//     direto para `audio::Sink::write(const int16_t*, uint32_t)` (48 kHz
//     estereo, mesma taxa do Sink) — ver kernel/audio/sink.hpp;
//   * RDS PS/texto alimenta a mesma linha de "agora tocando" que o
//     StreamTitle do ICY (RadioPlayer::title_); presets FM/AM vivem no
//     mesmo arquivo de favoritos do app (formato a definir no app);
//   * a gravacao FM (se pedida) reusa o formato do RadioPlayer
//     (bytes brutos em arquivo), nao o Recorder .ts da TV.
// Nada disso foi implementado aqui: so o sintonizador e o RDS.

} // namespace radiofm
