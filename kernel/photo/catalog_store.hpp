#pragma once
// GiraOS Elite v2.2 — Persistencia do catalogo de fotos, dos presets de
// radio FM/AM e do guia EPG de TV em /disco (INTEGRACAO v2.2).
//
// Antes (v2.1) os tres estados viviam so em memoria: edcat::Catalog dizia
// explicitamente "NAO ha persistencia em disco aqui"; radiofm::Presets so
// existia no Manager; e tvcable::Manager "nao armazena EPG". Fechar o app
// ou reiniciar perdia tudo. Este header serializa os tres em texto
// versionado sob /disco/config/ (OmniFS), com o mesmo padrao de gravacao
// dos pacotes de driver (kernel/driver_mgr.hpp): mkdirs + create_bin /
// write_bin no OmniFS e, quando o firmware permite, write_boot_file para
// o volume de boot (persist_to_boot_volume() faz o mesmo em ui/app_base.hpp).
//
// Formatos (linha 1 = cabecalho com versao; linhas ruins sao ignoradas e
// contadas, nunca abortam a carga):
//   catalogo:  GIRAOS-CATALOGO 1
//              C <nome da colecao>
//              K <palavra-chave>
//              E <path>|<edit_file>|<colecao>|<nota 0..5>|<flag 0..2>|<keywords bits>|<edited 0|1>
//   radio:     GIRAOS-RADIO-PRESETS 1
//              P <slot 0..11>|<FM|AM>|<freq_khz>|<sinal>|<estereo 0|1>|<pi>|<nome>|<rds_ps>
//   epg:       GIRAOS-TV-EPG 1
//              E <service_id>|<event_id>|<start_unix>|<duracao_s>|<titulo>|<texto>
// Campos de texto nao podem conter '|' nem '\n': na gravacao eles viram
// '_' (sanitizado); na leitura, linhas com campos a menos sao descartadas.
// Nada aqui toca em rede ou hardware: so OmniFS (+ boot volume opcional).
//
// Freestanding: kernel/vfs.hpp (OmniFS), arch/hal.hpp (boot volume),
// arch/radio_fm.hpp, arch/tv_cable.hpp, kernel/photo/catalog.hpp.
#include "../../include/types.hpp"
#include "../vfs.hpp"
#include "../../arch/hal.hpp"
#include "../../arch/radio_fm.hpp"
#include "../../arch/tv_cable.hpp"
#include "catalog.hpp"

namespace persist {

// ------------------------------------------------------------------ caminhos
inline constexpr const char* CATALOG_PATH = "/disco/config/catalogo_fotos.txt";
inline constexpr const char* RADIO_PATH = "/disco/config/radio_presets.txt";
inline constexpr const char* EPG_PATH = "/disco/config/tv_epg.txt";
inline constexpr const char* CONFIG_DIR = "/disco/config";

// Guia EPG em memoria (o Manager da TV nao o guarda; quem guarda e este
// modulo, apos parse_eit das secoes recebidas).
struct EpgGuide {
    static constexpr int MAX = 64;
    tvcable::EitEvent ev[MAX]{};
    int n = 0;
    bool add(const tvcable::EitEvent& e) {
        for (int i = 0; i < n; ++i)
            if (ev[i].service_id == e.service_id && ev[i].event_id == e.event_id) { ev[i] = e; return true; }
        if (n >= MAX) return false;
        ev[n++] = e;
        return true;
    }
    const tvcable::EitEvent* find(uint16_t service_id, uint16_t event_id) const {
        for (int i = 0; i < n; ++i)
            if (ev[i].service_id == service_id && ev[i].event_id == event_id) return &ev[i];
        return nullptr;
    }
};

namespace detail {
// Copia sanitizando '|' e '\n'/'\r' para '_' (o separador do formato).
inline void clean_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src)
        while (src[i] && i + 1 < cap) {
            char c = src[i];
            dst[i] = (c == '|' || c == '\n' || c == '\r') ? '_' : c;
            ++i;
        }
    dst[i] = '\0';
}
// Divide `line` por '|'; devolve o numero de campos (no maximo maxf).
inline int split(char* line, char** fields, int maxf) {
    int n = 0;
    char* p = line;
    while (p && n < maxf) {
        fields[n++] = p;
        char* bar = nullptr;
        for (char* q = p; *q; ++q) if (*q == '|') { bar = q; break; }
        if (!bar) break;
        *bar = '\0';
        p = bar + 1;
    }
    return n;
}
inline bool parse_i(const char* s, int64_t& out) { return s && kstd::parse_i64(s, out); }
inline void append_i(kbuf& b, int64_t v) {
    char tmp[24] = "";
    kstd::i64_to_str(v, tmp);
    b.append(tmp, kstd::strlen(tmp));
}
// Grava `data` em `path` no OmniFS (cria o diretorio e o arquivo quando
// preciso) e, se `info` for dado e o firmware permitir, no volume de boot.
// Devolve false sem gravar nada parcial: o arquivo so e tocado no fim.
inline bool write_file(OmniFS& fs, const char* path, const char* data, size_t len, const BootInfo* info) {
    if (!path || !data) return false;
    int dir = fs.mkdirs(OmniFS::ROOT, CONFIG_DIR);
    if (dir < 0) return false;
    char leaf[64] = "";
    const char* slash = nullptr;
    for (const char* p = path; *p; ++p) if (*p == '/') slash = p;
    if (!slash) return false;
    kstd::strcpy_safe(leaf, slash + 1, sizeof(leaf));
    int nd = fs.find_child(dir, leaf);
    bool ok = false;
    if (nd < 0) ok = fs.create_bin(dir, leaf, false, data, len) >= 0;
    else ok = fs.write_bin(nd, data, len, false) == FsError::OK;
    if (!ok) return false;
    if (info && hal::can_write_boot_volume()) {
        char rel[160] = "";
        kstd::strcpy_safe(rel, info->disk_from_subdir ? "giraos_disk/" : "", sizeof(rel));
        kstd::strcat_safe(rel, path + 1, sizeof(rel));  // sem a '/' inicial
        hal::write_boot_file(rel, data, len);
    }
    return true;
}
// Le o arquivo inteiro para `out` (com '\0' no fim). false = inexistente.
inline bool read_file(OmniFS& fs, const char* path, kbuf& out) {
    int nd = fs.resolve(path, OmniFS::ROOT);
    if (nd < 0 || fs.node(nd).is_dir) return false;
    const OmniNode& n = fs.node(nd);
    out.clear();
    out.append(n.content, static_cast<size_t>(n.size_bytes));
    out.push('\0');
    return true;
}
// Proxima linha de `p` (modifica o buffer com '\0'); devolve false no fim.
inline bool next_line(char*& p, char*& line) {
    if (!p || !*p) return false;
    line = p;
    while (*p && *p != '\n') ++p;
    if (*p == '\n') { *p = '\0'; ++p; }
    size_t len = kstd::strlen(line);
    if (len && line[len - 1] == '\r') line[len - 1] = '\0';
    return true;
}
} // namespace detail

// ------------------------------------------------------------------ catalogo
inline bool save_catalog(OmniFS& fs, const edcat::Catalog& cat, const BootInfo* info = nullptr) {
    kbuf b;
    b.append("GIRAOS-CATALOGO 1\n", kstd::strlen("GIRAOS-CATALOGO 1\n"));
    for (int32_t i = 0; i < cat.collection_count; ++i) {
        char name[40] = "";
        detail::clean_copy(name, sizeof(name), cat.collections[i].name);
        b.append("C ", 2);
        b.append(name, kstd::strlen(name));
        b.push('\n');
    }
    for (int32_t i = 0; i < edcat::Catalog::MAX_KEYWORDS; ++i) {
        if (!cat.keywords[i][0]) continue;
        char kw[28] = "";
        detail::clean_copy(kw, sizeof(kw), cat.keywords[i]);
        b.append("K ", 2);
        b.append(kw, kstd::strlen(kw));
        b.push('\n');
    }
    for (int32_t i = 0; i < cat.count; ++i) {
        const edcat::Entry& e = cat.entries[i];
        char path[128] = "", edit[128] = "";
        detail::clean_copy(path, sizeof(path), e.path);
        detail::clean_copy(edit, sizeof(edit), e.edit_file);
        b.append("E ", 2);
        b.append(path, kstd::strlen(path));
        b.push('|');
        b.append(edit, kstd::strlen(edit));
        b.push('|');
        detail::append_i(b, e.collection);
        b.push('|');
        detail::append_i(b, e.rating);
        b.push('|');
        detail::append_i(b, static_cast<int64_t>(e.flag));
        b.push('|');
        detail::append_i(b, static_cast<int64_t>(e.keywords));
        b.push('|');
        detail::append_i(b, e.edited ? 1 : 0);
        b.push('\n');
    }
    bool ok = detail::write_file(fs, CATALOG_PATH, b.c_str(), b.size, info);
    b.release();
    return ok;
}

// Carrega o catalogo (zera antes). Devolve entradas validas, ou -1 se o
// arquivo nao existe; `skipped` (se dado) conta linhas descartadas.
inline int load_catalog(OmniFS& fs, edcat::Catalog& cat, int* skipped = nullptr) {
    if (skipped) *skipped = 0;
    kbuf b;
    if (!detail::read_file(fs, CATALOG_PATH, b)) return -1;
    cat = edcat::Catalog{};
    int loaded = 0;
    char* p = const_cast<char*>(b.c_str());
    char* line = nullptr;
    bool first = true;
    while (detail::next_line(p, line)) {
        if (first) {
            first = false;
            if (!kstd::starts_with(line, "GIRAOS-CATALOGO 1")) { b.release(); return -1; }
            continue;
        }
        if (!line[0]) continue;
        if (line[0] == 'C' && line[1] == ' ') {
            if (cat.add_collection(line + 2) < 0 && skipped) ++(*skipped);
        } else if (line[0] == 'K' && line[1] == ' ') {
            if (cat.keyword_id(line + 2) < 0 && skipped) ++(*skipped);
        } else if (line[0] == 'E' && line[1] == ' ') {
            char* f[7] = {};
            if (detail::split(line + 2, f, 7) != 7) { if (skipped) ++(*skipped); continue; }
            int64_t col = 0, rating = 0, flag = 0, kw = 0, edited = 0;
            if (!detail::parse_i(f[2], col) || !detail::parse_i(f[3], rating) ||
                !detail::parse_i(f[4], flag) || !detail::parse_i(f[5], kw) ||
                !detail::parse_i(f[6], edited)) { if (skipped) ++(*skipped); continue; }
            if (!cat.add(f[0], static_cast<int32_t>(col))) { if (skipped) ++(*skipped); continue; }
            edcat::Entry* e = cat.find(f[0]);
            if (!e) { if (skipped) ++(*skipped); continue; }
            kstd::strcpy_safe(e->edit_file, f[1], 128);
            e->rating = static_cast<int32_t>(rating < 0 ? 0 : (rating > 5 ? 5 : rating));
            e->flag = flag == 1 ? edcat::Flag::PICK : (flag == 2 ? edcat::Flag::REJECT : edcat::Flag::NONE);
            e->keywords = static_cast<uint32_t>(kw);
            e->edited = edited != 0;
            ++loaded;
        } else if (skipped) {
            ++(*skipped);
        }
    }
    b.release();
    return loaded;
}

// ------------------------------------------------------------------ radio
inline bool save_radio_presets(OmniFS& fs, const radiofm::Presets& pr, const BootInfo* info = nullptr) {
    kbuf b;
    b.append("GIRAOS-RADIO-PRESETS 1\n", kstd::strlen("GIRAOS-RADIO-PRESETS 1\n"));
    for (int i = 0; i < radiofm::Presets::MAX; ++i) {
        if (!pr.used[i]) continue;
        const radiofm::Station& s = pr.slots[i];
        char name[48] = "", ps[12] = "";
        detail::clean_copy(name, sizeof(name), s.name);
        detail::clean_copy(ps, sizeof(ps), s.rds_ps);
        b.append("P ", 2);
        detail::append_i(b, i);
        b.push('|');
        b.append(radiofm::band_name(s.band), kstd::strlen(radiofm::band_name(s.band)));
        b.push('|');
        detail::append_i(b, s.freq_khz);
        b.push('|');
        detail::append_i(b, s.signal);
        b.push('|');
        detail::append_i(b, s.stereo ? 1 : 0);
        b.push('|');
        detail::append_i(b, s.pi_code);
        b.push('|');
        b.append(name, kstd::strlen(name));
        b.push('|');
        b.append(ps, kstd::strlen(ps));
        b.push('\n');
    }
    bool ok = detail::write_file(fs, RADIO_PATH, b.c_str(), b.size, info);
    b.release();
    return ok;
}

inline int load_radio_presets(OmniFS& fs, radiofm::Presets& pr, int* skipped = nullptr) {
    if (skipped) *skipped = 0;
    kbuf b;
    if (!detail::read_file(fs, RADIO_PATH, b)) return -1;
    pr = radiofm::Presets{};
    int loaded = 0;
    char* p = const_cast<char*>(b.c_str());
    char* line = nullptr;
    bool first = true;
    while (detail::next_line(p, line)) {
        if (first) {
            first = false;
            if (!kstd::starts_with(line, "GIRAOS-RADIO-PRESETS 1")) { b.release(); return -1; }
            continue;
        }
        if (!line[0]) continue;
        if (line[0] != 'P' || line[1] != ' ') { if (skipped) ++(*skipped); continue; }
        char* f[8] = {};
        if (detail::split(line + 2, f, 8) != 8) { if (skipped) ++(*skipped); continue; }
        int64_t slot = 0, freq = 0, sig = 0, stereo = 0, pi = 0;
        if (!detail::parse_i(f[0], slot) || !detail::parse_i(f[2], freq) ||
            !detail::parse_i(f[3], sig) || !detail::parse_i(f[4], stereo) ||
            !detail::parse_i(f[5], pi)) { if (skipped) ++(*skipped); continue; }
        radiofm::Station s;
        s.band = (f[1][0] == 'A' && f[1][1] == 'M') ? radiofm::Band::AM : radiofm::Band::FM;
        s.freq_khz = static_cast<uint32_t>(freq);
        s.signal = static_cast<int8_t>(sig);
        s.stereo = stereo != 0;
        s.pi_code = static_cast<uint16_t>(pi);
        kstd::strcpy_safe(s.name, f[6], 48);
        kstd::strcpy_safe(s.rds_ps, f[7], 9);
        if (!radiofm::freq_valid(s.band, s.freq_khz) || !pr.save(static_cast<int>(slot), s)) {
            if (skipped) ++(*skipped);
            continue;
        }
        ++loaded;
    }
    b.release();
    return loaded;
}

// ------------------------------------------------------------------ EPG
inline bool save_epg(OmniFS& fs, const EpgGuide& guide, const BootInfo* info = nullptr) {
    kbuf b;
    b.append("GIRAOS-TV-EPG 1\n", kstd::strlen("GIRAOS-TV-EPG 1\n"));
    for (int i = 0; i < guide.n; ++i) {
        const tvcable::EitEvent& e = guide.ev[i];
        char title[64] = "", text[128] = "";
        detail::clean_copy(title, sizeof(title), e.title);
        detail::clean_copy(text, sizeof(text), e.text);
        b.append("E ", 2);
        detail::append_i(b, e.service_id);
        b.push('|');
        detail::append_i(b, e.event_id);
        b.push('|');
        detail::append_i(b, e.start_unix);
        b.push('|');
        detail::append_i(b, e.duration_s);
        b.push('|');
        b.append(title, kstd::strlen(title));
        b.push('|');
        b.append(text, kstd::strlen(text));
        b.push('\n');
    }
    bool ok = detail::write_file(fs, EPG_PATH, b.c_str(), b.size, info);
    b.release();
    return ok;
}

inline int load_epg(OmniFS& fs, EpgGuide& guide, int* skipped = nullptr) {
    if (skipped) *skipped = 0;
    kbuf b;
    if (!detail::read_file(fs, EPG_PATH, b)) return -1;
    guide = EpgGuide{};
    int loaded = 0;
    char* p = const_cast<char*>(b.c_str());
    char* line = nullptr;
    bool first = true;
    while (detail::next_line(p, line)) {
        if (first) {
            first = false;
            if (!kstd::starts_with(line, "GIRAOS-TV-EPG 1")) { b.release(); return -1; }
            continue;
        }
        if (!line[0]) continue;
        if (line[0] != 'E' || line[1] != ' ') { if (skipped) ++(*skipped); continue; }
        char* f[6] = {};
        if (detail::split(line + 2, f, 6) != 6) { if (skipped) ++(*skipped); continue; }
        int64_t svc = 0, ev = 0, start = 0, dur = 0;
        if (!detail::parse_i(f[0], svc) || !detail::parse_i(f[1], ev) ||
            !detail::parse_i(f[2], start) || !detail::parse_i(f[3], dur)) { if (skipped) ++(*skipped); continue; }
        tvcable::EitEvent e;
        e.service_id = static_cast<uint16_t>(svc);
        e.event_id = static_cast<uint16_t>(ev);
        e.start_unix = start;
        e.duration_s = static_cast<uint32_t>(dur);
        kstd::strcpy_safe(e.title, f[4], 64);
        kstd::strcpy_safe(e.text, f[5], 128);
        if (!guide.add(e)) { if (skipped) ++(*skipped); continue; }
        ++loaded;
    }
    b.release();
    return loaded;
}

} // namespace persist
