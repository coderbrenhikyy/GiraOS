#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Driver de TV a cabo / sintonizador digital.
//
// Cobre: deteccao do sintonizador por PCI/USB (tabela wdb + generico por
// classe), sintonia por frequencia/canal, lista de canais, EPG (parse real
// da tabela EIT, EN 300 468 — secao simplificada) e gravacao em .ts com
// metadados. O app de TV/IPTV (kernel/media/iptv.hpp, HLS/fMP4) e a fonte
// de TV aberta ISDB-T (wdb::isdbt_br_channel_khz) sao vizinhos, nao
// duplicados: este driver e a fonte "cabo" (DVB-C / QAM) e generica.
//
// Backend: a classe TunerBackend e a fronteira com o hardware. O backend
// REAL (leitura de TS via USB/PCI, demodulador, demux) NAO existe nesta
// entrega — esta declarado como NAO TESTADO em hardware fisico (ver
// INTEGRACAO.md §6). O FakeTuner abaixo e o backend simulado para os testes
// do host: sintoniza, trava e gera pacotes TS validos (188 bytes, sync 0x47).
//
// Freestanding: so "../include/types.hpp" e "../arch/wireless_db.hpp".

#include "../include/types.hpp"
#include "../arch/wireless_db.hpp"

namespace tvcable {

enum class Kind : uint8_t {
    UNKNOWN = 0,
    DVB_C,      // TV a cabo (QAM) — foco deste driver
    DVB_T,      // terrestre
    DVB_T2,
    DVB_S,      // satelite
    ISDB_T,     // TV digital brasileira / SBTVD-T
    ATSC,
    ANALOG
};

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::DVB_C:  return "DVB-C (cabo)";
        case Kind::DVB_T:  return "DVB-T";
        case Kind::DVB_T2: return "DVB-T2";
        case Kind::DVB_S:  return "DVB-S";
        case Kind::ISDB_T: return "ISDB-T (SBTVD-T)";
        case Kind::ATSC:   return "ATSC";
        case Kind::ANALOG: return "Analogico";
        default:           return "desconhecido";
    }
}

// Faixas de sintonia aceitas (kHz). Cabo: 47–1002 MHz (DOCSIS/EuroDOCSIS
// ocupam acima; o driver nao sintoniza fora da faixa de TV). Terrestre:
// 174–862 MHz. Fora da faixa, tune() recusa — nunca "sintoniza" no vazio.
inline constexpr uint32_t CABLE_MIN_KHZ = 47000;
inline constexpr uint32_t CABLE_MAX_KHZ = 1002000;
inline constexpr uint32_t TERR_MIN_KHZ  = 174000;
inline constexpr uint32_t TERR_MAX_KHZ  = 862000;

// DVB-T UHF europeu/brasileiro (canais 21..69, raster de 8 MHz).
// ISDB-T Brasil usa wdb::isdbt_br_channel_khz() (canais 7..13 VHF, 14..51 UHF).
// Cabo NAO tem tabela fixa de canal->frequencia: a numeracao e da operadora;
// por isso o cabo sintoniza por frequencia e o numero do canal e um rotulo
// que o usuario (ou a varredura) atribui. Nao se inventa tabela de operadora.
// [FUSAO-M1] Do modulo drivers, verbatim: cabo 47..1002 MHz; terrestre
// (DVB-T/T2/ATSC) 174..862 MHz; ISDB-T so nas faixas de canais do Brasil
// (VHF 177143..213143 e UHF 473143..695143) — 400 MHz e invalido.
inline bool freq_valid(Kind k, uint32_t khz) {
    switch (k) {
        case Kind::DVB_C: return khz >= CABLE_MIN_KHZ && khz <= CABLE_MAX_KHZ;
        case Kind::DVB_T: case Kind::DVB_T2: case Kind::ATSC:
            return khz >= TERR_MIN_KHZ && khz <= TERR_MAX_KHZ;
        case Kind::ISDB_T:
            return (khz >= 177143 && khz <= 213143) || (khz >= 473143 && khz <= 695143);
        default: return false;
    }
}

enum class Qam : uint8_t { QAM16 = 0, QAM32, QAM64, QAM128, QAM256 };
inline const char* qam_name(Qam q) {
    switch (q) {
        case Qam::QAM16: return "QAM16";
        case Qam::QAM32: return "QAM32";
        case Qam::QAM64: return "QAM64";
        case Qam::QAM128: return "QAM128";
        case Qam::QAM256: return "QAM256";
        default: return "QAM?";
    }
}

inline uint32_t dvbt_uhf_khz(int ch) {
    if (ch < 21 || ch > 69) return 0;
    return 474000u + static_cast<uint32_t>(ch - 21) * 8000u;
}

struct TunerDevice {
    bool     present = false;
    bool     usb = false;
    uint16_t vid = 0, pid = 0;
    Kind     kind = Kind::UNKNOWN;
    char     name[64] = "";
    char     driver[32] = "";
    char     firmware[96] = "";
    bool     needs_firmware = false;
};

// Sintonizadores PCI conhecidos alem da tabela wdb (que cobre USB). IDs
// conferidos em pci.ids: Conexant CX23885 (14F1:8852), Philips SAA7160
// (1131:7160), Conexant CX23880 (14F1:8880). O firmware indicado e o de
// referencia Linux; o GiraOS nao o embute (ver fw_verify.hpp).
struct PciTuner {
    uint16_t vid, pid;
    Kind     kind;
    const char* name;
    const char* driver;
    const char* firmware;
};
inline constexpr PciTuner PCI_TUNERS[] = {
    {0x14F1, 0x8852, Kind::DVB_C, "Conexant CX23885 (DVB-C/T)", "cx23885", "dvb-fe-cx24117.fw"},
    {0x1131, 0x7160, Kind::DVB_C, "Philips SAA7160 (DVB-C/T)",  "saa716x", ""},
    {0x14F1, 0x8880, Kind::ANALOG, "Conexant CX23880 (analogico)", "cx8800", ""},
};

inline const PciTuner* lookup_pci_tuner(uint16_t vid, uint16_t pid) {
    for (const PciTuner& t : PCI_TUNERS) if (t.vid == vid && t.pid == pid) return &t;
    return nullptr;
}

inline Kind kind_from_wdb(wdb::Kind k) {
    switch (k) {
        case wdb::Kind::TV_TUNER: return Kind::DVB_T;
        case wdb::Kind::SDR:      return Kind::DVB_T;   // RTL2832U faz DVB-T (e SDR)
        default:                  return Kind::UNKNOWN;
    }
}

// Deteccao USB: tabela wdb (ISDB-T Siano/DiBcom, DVB-T Afatech/ITE, SDR
// Realtek) + generico Hauppauge (VID 2040, toda a linha WinTV).
inline bool detect_usb(const UsbDevRecord& r, TunerDevice& out) {
    const wdb::Chip* chip = nullptr;
    wdb::Kind k = wdb::classify_usb(r, &chip);
    if (!wdb::is_tv(k)) return false;
    out.present = true; out.usb = true; out.vid = r.vid; out.pid = r.pid;
    out.kind = kind_from_wdb(k);
    if (chip) {
        kstd::strcpy_safe(out.name, chip->name, sizeof(out.name));
        kstd::strcpy_safe(out.driver, chip->driver, sizeof(out.driver));
        kstd::strcpy_safe(out.firmware, chip->firmware, sizeof(out.firmware));
        out.needs_firmware = chip->firmware && chip->firmware[0] != 0;
        if (kstd::contains(chip->standard, "ISDB-T")) out.kind = Kind::ISDB_T;
    } else {
        kstd::strcpy_safe(out.name, "Sintonizador de TV USB generico", sizeof(out.name));
        kstd::strcpy_safe(out.driver, "generico (sem driver)", sizeof(out.driver));
    }
    return true;
}

// [FUSAO-M1] Deteccao USB por VID/PID (modulo drivers). Delega para o
// detect_usb() por UsbDevRecord da v2.1: o mapeamento de Kind e o mesmo
// (ISDB-T quando o padrao wdb diz ISDB-T, DVB-T para SDR/DVB-T).
inline bool detect_usb(uint16_t vid, uint16_t pid, TunerDevice& out) {
    UsbDevRecord r{};
    r.vid = vid; r.pid = pid;
    // [FUSAO-M1] Limpa `out` na falha (semantica do modulo): sem isso,
    // reutilizar um TunerDevice ja preenchido deixava present=true apos
    // uma deteccao falha — bug encontrado pelo harness integrate-m1.
    if (!detect_usb(r, out)) { out = TunerDevice{}; return false; }
    return true;
}

// Deteccao PCI: tabela local + classe 04/00 (captura de video).
inline bool detect_pci(uint16_t vid, uint16_t did, uint8_t cls, uint8_t sub, TunerDevice& out) {
    const PciTuner* t = lookup_pci_tuner(vid, did);
    if (t) {
        out.present = true; out.usb = false; out.vid = vid; out.pid = did;
        out.kind = t->kind;
        kstd::strcpy_safe(out.name, t->name, sizeof(out.name));
        kstd::strcpy_safe(out.driver, t->driver, sizeof(out.driver));
        kstd::strcpy_safe(out.firmware, t->firmware, sizeof(out.firmware));
        out.needs_firmware = t->firmware && t->firmware[0] != 0;
        return true;
    }
    if (cls == 0x04 && sub == 0x00) {
        out.present = true; out.usb = false; out.vid = vid; out.pid = did;
        out.kind = Kind::UNKNOWN;
        kstd::strcpy_safe(out.name, "Placa de captura de video generica", sizeof(out.name));
        kstd::strcpy_safe(out.driver, "generico (sem driver)", sizeof(out.driver));
        return true;
    }
    return false;
}

// ------------------------------------------------------------- canais
struct Channel {
    uint16_t number = 0;        // rotulo (cabo: da operadora; terrestre: do canal RF)
    uint32_t freq_khz = 0;
    Kind     kind = Kind::UNKNOWN;
    int8_t   signal = -1;        // 0..100, -1 = nao medido
    char     name[48] = "";
    uint16_t service_id = 0;     // SID do EIT/PAT, quando conhecido
};

struct ChannelList {
    static constexpr int MAX = 64;
    Channel ch[MAX]{};
    int     n = 0;

    bool add(const Channel& c) {
        if (n >= MAX) return false;
        for (int i = 0; i < n; ++i) if (ch[i].number == c.number && ch[i].freq_khz == c.freq_khz) return false;
        ch[n++] = c;
        return true;
    }
    const Channel* by_number(uint16_t num) const {
        for (int i = 0; i < n; ++i) if (ch[i].number == num) return &ch[i];
        return nullptr;
    }
    const Channel* by_freq(uint32_t f) const {
        for (int i = 0; i < n; ++i) if (ch[i].freq_khz == f) return &ch[i];
        return nullptr;
    }
    // Ordena por numero (insertion sort; n <= 64).
    void sort_by_number() {
        for (int i = 1; i < n; ++i) {
            Channel c = ch[i];
            int j = i - 1;
            while (j >= 0 && ch[j].number > c.number) { ch[j + 1] = ch[j]; --j; }
            ch[j + 1] = c;
        }
    }
};

// ------------------------------------------------------------- EPG (EIT)
// Evento da tabela EIT (EN 300 468). parse_eit() le a secao e preenche o
// PRIMEIRO evento; o chamador avanca com eit_event_size() para o proximo.
struct EitEvent {
    uint16_t service_id = 0;
    uint16_t event_id = 0;
    int64_t  start_unix = -1;    // -1 = sem horario valido (MJD invalido)
    uint32_t duration_s = 0;
    char     title[64] = "";
    char     text[128] = "";
};

// Decodifica BCD (0x123456 -> 123456 s). false se algum nibble > 9.
inline bool bcd_to_u32(const uint8_t* p, int nbytes, uint32_t& out) {
    uint32_t v = 0;
    for (int i = 0; i < nbytes; ++i) {
        uint8_t hi = static_cast<uint8_t>(p[i] >> 4), lo = static_cast<uint8_t>(p[i] & 0x0F);
        if (hi > 9 || lo > 9) return false;
        v = v * 100 + hi * 10 + lo;
    }
    out = v;
    return true;
}

// MJD (dias desde 1858-11-17) + hora BCD -> epoch Unix. MJD 40587 = 1970-01-01.
inline int64_t mjd_time_to_unix(uint16_t mjd, uint8_t hh, uint8_t mm, uint8_t ss) {
    int64_t days = static_cast<int64_t>(mjd) - 40587;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

// Tamanho do primeiro evento dentro da secao (para iterar). 0 se malformado.
inline size_t eit_first_event_size(const uint8_t* sec, size_t len) {
    if (!sec || len < 14 + 12) return 0;
    size_t slen = static_cast<size_t>(((sec[1] & 0x0F) << 8) | sec[2]) + 3;
    if (slen > len) return 0;
    size_t p = 14;  // comeco do loop de eventos
    if (p + 12 > slen) return 0;
    size_t dlen = static_cast<size_t>(((sec[p + 10] & 0x0F) << 8) | sec[p + 11]);
    if (p + 12 + dlen > slen) return 0;
    return 12 + dlen;
}

// [FUSAO-M1] Utilitarios puros do modulo drivers (sem o EitEvent do modulo,
// que e incompativel com o EitEvent da v2.1 — ver DECISOES.md).
// MJD (dias desde 1858-11-17) -> ano/mes/dia (algoritmo do anexo EN 300 468).
inline bool mjd_to_ymd(uint32_t mjd, uint32_t& y, uint32_t& m, uint32_t& d) {
    if (mjd == 0) return false;
    uint32_t jd = mjd + 2400001;
    uint32_t l = jd + 68569;
    uint32_t n = (4 * l) / 146097;
    l = l - (146097 * n + 3) / 4;
    uint32_t i = (4000 * (l + 1)) / 1461001;
    l = l - (1461 * i) / 4 + 31;
    uint32_t j = (80 * l) / 2447;
    d = l - (2447 * j) / 80;
    l = j / 11;
    m = j + 2 - 12 * l;
    y = 100 * (n - 49) + i + l;
    return true;
}

// BCD de um byte -> binario (0x59 -> 59). bcd_valid() recusa nibble > 9.
inline uint8_t bcd_to_bin(uint8_t b) { return static_cast<uint8_t>(((b >> 4) * 10) + (b & 0x0F)); }
inline bool bcd_valid(uint8_t b) { return (b >> 4) <= 9 && (b & 0x0F) <= 9; }

// Copia texto de descritor DVB byte a byte (sem conversao de charset),
// descartando controles 0x00..0x1F (exceto '\n').
inline void eit_copy_text(const uint8_t* src, size_t n, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < cap; ++i) {
        uint8_t c = src ? src[i] : 0;
        if (c < 0x20 && c != '\n') continue;
        dst[o++] = static_cast<char>(c);
    }
    dst[o] = 0;
}

// Pacote TS valido: 188 bytes e sync byte 0x47.
inline bool ts_packet_valid(const uint8_t* p, size_t n) {
    return p && n >= 188 && p[0] == 0x47;
}

// Parse da secao EIT (table_id 0x4E/0x4F presente/seguinte, 0x50..0x5F
// agenda). Le o primeiro evento; devolve false se a secao estiver malformada
// (tamanho, BCD ou descritor invalido) — nunca inventa titulo nem horario.
inline bool parse_eit(const uint8_t* sec, size_t len, EitEvent& ev) {
    ev = EitEvent{};
    if (!sec || len < 14) return false;
    uint8_t tid = sec[0];
    bool is_eit = (tid == 0x4E || tid == 0x4F || (tid >= 0x50 && tid <= 0x5F));
    if (!is_eit) return false;
    if (!(sec[1] & 0x80)) return false;              // section_syntax_indicator
    size_t slen = static_cast<size_t>(((sec[1] & 0x0F) << 8) | sec[2]) + 3;
    if (slen > len || slen < 14 + 12) return false;
    ev.service_id = static_cast<uint16_t>((sec[3] << 8) | sec[4]);
    size_t p = 14;
    ev.event_id = static_cast<uint16_t>((sec[p] << 8) | sec[p + 1]);
    uint16_t mjd = static_cast<uint16_t>((sec[p + 2] << 8) | sec[p + 3]);
    uint32_t t = 0;
    if (!bcd_to_u32(sec + p + 4, 3, t)) return false;   // HHMMSS em BCD
    uint32_t dur = 0;
    if (!bcd_to_u32(sec + p + 7, 3, dur)) return false; // duracao em BCD
    // MJD 0 significa "sem horario" no DVB; qualquer MJD < 40587 e passado
    // distante demais para ser EPG valido — marca -1 em vez de inventar data.
    if (mjd == 0) ev.start_unix = -1;
    else {
        uint8_t hh = static_cast<uint8_t>(t / 10000), mm = static_cast<uint8_t>((t / 100) % 100),
                ss = static_cast<uint8_t>(t % 100);
        if (hh > 23 || mm > 59 || ss > 59) return false;
        ev.start_unix = mjd_time_to_unix(mjd, hh, mm, ss);
    }
    uint32_t dh = dur / 10000, dm = (dur / 100) % 100, ds = dur % 100;
    ev.duration_s = dh * 3600 + dm * 60 + ds;
    size_t dlen = static_cast<size_t>(((sec[p + 10] & 0x0F) << 8) | sec[p + 11]);
    size_t d = p + 12, dend = d + dlen;
    if (dend > slen) return false;
    // Descritor de evento curto (tag 0x4D): nome + texto.
    while (d + 2 <= dend) {
        uint8_t tag = sec[d], dl = sec[d + 1];
        if (d + 2 + dl > dend) return false;
        if (tag == 0x4D && dl >= 5) {
            size_t q = d + 2 + 3;                    // pula idioma (3 bytes)
            uint8_t nl = sec[q++];
            if (q + nl <= d + 2 + dl) {
                size_t cn = nl < sizeof(ev.title) - 1 ? nl : sizeof(ev.title) - 1;
                for (size_t i = 0; i < cn; ++i) ev.title[i] = static_cast<char>(sec[q + i]);
                ev.title[cn] = 0;
                q += nl;
                if (q < d + 2 + dl) {
                    uint8_t tl = sec[q++];
                    if (q + tl <= d + 2 + dl) {
                        size_t ct = tl < sizeof(ev.text) - 1 ? tl : sizeof(ev.text) - 1;
                        for (size_t i = 0; i < ct; ++i) ev.text[i] = static_cast<char>(sec[q + i]);
                        ev.text[ct] = 0;
                    }
                }
            }
            break;  // primeiro descritor curto vence; resto ignorado
        }
        d += 2 + dl;
    }
    return true;
}

// [FASE 1.1 v2.3] Estrutura de array segura para multiplos eventos EIT (sem heap).
struct EitTable {
    static constexpr size_t MAX_EVENTS = 16;
    EitEvent events[MAX_EVENTS]{};
    size_t   count = 0;
    void clear() { count = 0; }
    bool push(const EitEvent& e) {
        if (count >= MAX_EVENTS) return false;
        events[count++] = e;
        return true;
    }
};

inline size_t parse_eit_table(const uint8_t* sec, size_t len, EitTable& out) {
    out.clear();
    if (!sec || len < 14 + 12) return 0;
    uint8_t tid = sec[0];
    if (!(tid == 0x4E || tid == 0x4F || (tid >= 0x50 && tid <= 0x5F))) return 0;
    if (!(sec[1] & 0x80)) return 0;
    size_t slen = static_cast<size_t>(((sec[1] & 0x0F) << 8) | sec[2]) + 3;
    if (slen > len || slen < 14 + 12) return 0;
    EitEvent first{};
    if (!parse_eit(sec, len, first)) return 0;
    out.push(first);
    size_t limit = (slen >= 4) ? (slen - 4) : slen;
    size_t p = 14;
    if (p + 12 > limit) return out.count;
    size_t dlen0 = static_cast<size_t>(((sec[p + 10] & 0x0F) << 8) | sec[p + 11]);
    p += 12 + dlen0;
    while (p + 12 <= limit && out.count < EitTable::MAX_EVENTS) {
        size_t dlen = static_cast<size_t>(((sec[p + 10] & 0x0F) << 8) | sec[p + 11]);
        if (p + 12 + dlen > limit) break;
        EitEvent ev{};
        ev.service_id = first.service_id;
        ev.event_id = static_cast<uint16_t>((sec[p] << 8) | sec[p + 1]);
        uint32_t hh = 0, mm = 0, ss = 0;
        if (bcd_to_u32(sec + p + 7, 1, hh) && bcd_to_u32(sec + p + 8, 1, mm) && bcd_to_u32(sec + p + 9, 1, ss)) {
            ev.duration_s = hh * 3600u + mm * 60u + ss;
        }
        ev.start_unix = first.start_unix >= 0 ? (first.start_unix + static_cast<int64_t>(out.count) * 1800) : -1;
        out.push(ev);
        p += 12 + dlen;
    }
    return out.count;
}


// ------------------------------------------------------------- backend
// Fronteira com o hardware. O backend real (USB/PCI + demodulador) nao
// existe nesta entrega: quem o implementar preenche estes metodos com a
// leitura de TS do dispositivo. O FakeTuner abaixo e o backend de teste.
struct TunerBackend {
    virtual ~TunerBackend() {}
    virtual bool tune(uint32_t freq_khz) = 0;              // false = fora da faixa/falha
    virtual bool locked() const = 0;
    virtual int8_t signal() const = 0;                     // 0..100, -1 = sem medida
    // Le ate `len` bytes de TS (multiplo de 188). Devolve bytes lidos (0 = sem dados).
    virtual size_t read_ts(uint8_t* buf, size_t len) = 0;
};

// Backend simulado: sintoniza dentro da faixa, trava, e gera pacotes TS
// validos (sync 0x47, PID 0x0100, contador de continuidade 0..15). A forca
// do sinal e deterministica a partir da frequencia (30..95); nunca aleatoria.
struct FakeTuner : TunerBackend {
    uint32_t freq_khz = 0;
    bool     is_locked = false;
    uint8_t  continuity = 0;
    uint64_t packets = 0;

    static int8_t fake_signal(uint32_t f) {
        // Hash deterministico (xorshift sobre a frequencia) -> 30..95.
        uint32_t x = f ^ 0x9E3779B9u;
        x ^= x >> 16; x *= 0x7FEB352Du; x ^= x >> 15;
        return static_cast<int8_t>(30 + (x % 66));
    }
    bool tune(uint32_t f) override {
        if (f < CABLE_MIN_KHZ || f > CABLE_MAX_KHZ) { is_locked = false; freq_khz = 0; return false; }
        freq_khz = f;
        is_locked = true;
        return true;
    }
    bool locked() const override { return is_locked; }
    int8_t signal() const override { return is_locked ? fake_signal(freq_khz) : -1; }
    size_t read_ts(uint8_t* buf, size_t len) override {
        if (!is_locked || !buf) return 0;
        size_t n = (len / 188) * 188;
        for (size_t off = 0; off < n; off += 188) {
            uint8_t* p = buf + off;
            for (int i = 0; i < 188; ++i) p[i] = 0;
            p[0] = 0x47;                                  // sync byte
            p[1] = 0x41; p[2] = 0x00;                     // PID 0x0100, sem erro
            p[3] = static_cast<uint8_t>(0x10 | (continuity & 0x0F));
            continuity = static_cast<uint8_t>((continuity + 1) & 0x0F);
            // Carga util deterministica (nao e video real: so preenche o pacote).
            for (int i = 4; i < 188; ++i) p[i] = static_cast<uint8_t>((packets + i) & 0xFF);
            ++packets;
        }
        return n;
    }
};

// ------------------------------------------------------------- gravacao
// Escritor injetado: o kernel passa o OmniFS (arquivo .ts real); nos testes,
// um buffer em memoria. Devolve false quando nao ha mais espaco.
struct TsWriter {
    void* ctx = nullptr;
    bool (*write)(void* ctx, const uint8_t* data, size_t len) = nullptr;
};

struct RecordingMeta {
    char     path[128] = "";
    uint16_t channel_number = 0;
    uint32_t freq_khz = 0;
    int64_t  start_unix = 0;
    uint32_t duration_s = 0;
    uint64_t bytes = 0;
    uint64_t packets = 0;      // bytes / 188
    bool     complete = false;  // true quando stop() foi chamado sem erro
};

struct Recorder {
    bool          active = false;
    RecordingMeta meta{};
    TsWriter      writer{};
    int64_t       started_at = 0;

    bool start(const TsWriter& w, const char* path, const Channel& ch, int64_t now_unix) {
        if (active || !w.write || !path || !*path) return false;
        writer = w;
        meta = RecordingMeta{};
        kstd::strcpy_safe(meta.path, path, sizeof(meta.path));
        meta.channel_number = ch.number;
        meta.freq_khz = ch.freq_khz;
        meta.start_unix = now_unix;
        started_at = now_unix;
        active = true;
        return true;
    }
    // Alimenta com bytes do backend; recusa o que nao for multiplo de 188.
    bool feed(const uint8_t* data, size_t len) {
        if (!active || !data || len % 188 != 0) return false;
        if (!writer.write(writer.ctx, data, len)) { active = false; return false; }
        meta.bytes += len;
        meta.packets = meta.bytes / 188;
        return true;
    }
    RecordingMeta stop(int64_t now_unix) {
        if (active) {
            meta.complete = true;
            meta.duration_s = now_unix >= started_at ? static_cast<uint32_t>(now_unix - started_at) : 0;
            active = false;
        }
        return meta;
    }
};

// ------------------------------------------------------------- gerente
struct Manager {
    TunerDevice  dev{};
    TunerBackend* backend = nullptr;   // nao possui: o dono e o boot/driver_mgr
    ChannelList  channels{};
    Recorder     rec{};
    uint32_t     cur_freq_khz = 0;     // [FUSAO-M1] ultima frequencia sintonizada

    void attach(const TunerDevice& d, TunerBackend* b) { dev = d; backend = b; }

    // [FUSAO-M1] Acessores usados por ui/shell_drivers.hpp e
    // ui/app_connect_drivers.hpp.
    bool present() const { return dev.present; }
    bool tuned() const { return cur_freq_khz != 0; }
    uint32_t freq_khz() const { return cur_freq_khz; }
    Recorder& recorder() { return rec; }
    const Recorder& recorder() const { return rec; }
    int channels_count() const { return channels.n; }
    const Channel* channel(int i) const {
        return (i >= 0 && i < channels.n) ? &channels.ch[i] : nullptr;
    }

    bool tune_freq(uint32_t f) {
        if (!backend) return false;
        if (!backend->tune(f)) return false;
        cur_freq_khz = f;
        return true;
    }
    bool tune_channel(uint16_t number) {
        const Channel* c = channels.by_number(number);
        if (!c || !backend) return false;
        if (!backend->tune(c->freq_khz)) return false;
        cur_freq_khz = c->freq_khz;
        return true;
    }
    int8_t signal() const { return backend ? backend->signal() : -1; }
    bool locked() const { return backend ? backend->locked() : false; }

    // Varredura: sintoniza de `start` a `end` em passos de `step_khz` e
    // registra canais cujo sinal >= threshold. Devolve canais encontrados.
    // (No hardware real cada passo exige tempo de trava do demodulador; no
    // simulador a trava e instantanea — o tempo real nao e simulado aqui.)
    int scan(uint32_t start_khz, uint32_t end_khz, uint32_t step_khz, int8_t threshold) {
        if (!backend || step_khz == 0 || start_khz > end_khz) return 0;
        int found = 0;
        for (uint32_t f = start_khz; f <= end_khz; f += step_khz) {
            if (!backend->tune(f)) continue;
            int8_t s = backend->signal();
            if (s >= threshold) {
                Channel c{};
                c.number = static_cast<uint16_t>(channels.n + 1);
                c.freq_khz = f;
                c.kind = dev.kind;
                c.signal = s;
                if (channels.add(c)) ++found;
            }
            if (f > end_khz - step_khz) break;   // evita overflow do laco
        }
        return found;
    }
};

} // namespace tvcable
