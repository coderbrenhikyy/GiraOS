#pragma once
// GiraOS Elite v2.1 (fusao v1.10 + v2.0) — Difusao: Radio pela Internet e TV (IPTV/HLS).
// v2.1: Playlist com os dois modelos de chave/faixa (tabela por trecho da v1.10 +
// visao de "chave atual" da v2.0, sincronizada) e demuxer fMP4/CMAF da v2.0.
//
// Pecas puras (sem E/S), testaveis no simulador e reutilizadas pelo app
// "Central de Conectividade":
//   * IcyDemux  — separa audio e metadados no fluxo Icecast/SHOUTcast
//                 (icy-metaint: N bytes de audio, 1 byte L, 16*L bytes de texto).
//   * Playlist  — M3U/M3U8 estendido (#EXTINF com tvg-*/group-title), PLS e
//                 HLS (RFC 8216: lista mestra com #EXT-X-STREAM-INF e lista de
//                 midia com #EXTINF/#EXT-X-MEDIA-SEQUENCE/#EXT-X-ENDLIST).
//   * TsDemux   — MPEG-TS (ISO/IEC 13818-1): PAT -> PMT -> PES; entrega
//                 H.264 Annex B (stream_type 0x1B) e AAC ADTS (0x0F) / MP3 (0x03/0x04),
//                 com contador de continuidade, adaptation field e PTS de 33 bits.
// Limites contra fluxo hostil: tamanhos e contagens fixos, nada de recursao,
// todo indice validado antes do acesso.
#include "../../include/types.hpp"
#include "../heap.hpp"
#include "../../net/http.hpp"
#include "../crypto/aes_cbc.hpp"   // v2.1: hls_iv_parse, usado por Playlist::parse_key (v1.10)

namespace bcast {

// ======================================================================= ICY
class IcyDemux {
public:
    void reset(uint32_t metaint) { metaint_ = metaint; left_ = metaint; mlen_ = 0; mgot_ = 0; state_ = AUDIO; title_[0] = 0; changed_ = false; meta_blocks_ = 0; }
    // Processa n bytes; o audio vai para sink(const uint8_t*, size_t).
    template <class F> void feed(const uint8_t* d, size_t n, F sink) {
        if (!metaint_) { if (n) sink(d, n); return; }
        size_t i = 0;
        while (i < n) {
            if (state_ == AUDIO) {
                size_t take = n - i < left_ ? n - i : left_;
                if (take) sink(d + i, take);
                i += take; left_ -= take;
                if (!left_) state_ = LEN;
            } else if (state_ == LEN) {
                mlen_ = static_cast<size_t>(d[i++]) * 16;
                mgot_ = 0;
                if (mlen_) state_ = META; else { state_ = AUDIO; left_ = metaint_; }
            } else {
                size_t take = n - i < mlen_ - mgot_ ? n - i : mlen_ - mgot_;
                memcpy(meta_ + mgot_, d + i, take);
                mgot_ += take; i += take;
                if (mgot_ == mlen_) { meta_[mlen_] = 0; parse_meta(); ++meta_blocks_; state_ = AUDIO; left_ = metaint_; }
            }
        }
    }
    const char* title() const { return title_; }
    bool take_changed() { bool c = changed_; changed_ = false; return c; }
    uint32_t meta_blocks() const { return meta_blocks_; }

    // StreamTitle='Artista - Faixa'; (o titulo pode conter apostrofos: o fim e "';")
    static bool stream_title(const char* m, char* out, size_t cap) {
        const char* p = m;
        for (; *p; ++p) if (kstd::starts_with(p, "StreamTitle='")) break;
        if (!*p) return false;
        p += 13;
        const char* e = p;
        const char* end = nullptr;
        for (; *e; ++e) if (e[0] == '\'' && (e[1] == ';' || e[1] == 0)) { end = e; if (e[1] == ';') break; }
        if (!end) return false;
        size_t L = static_cast<size_t>(end - p);
        if (L >= cap) L = cap - 1;
        // copia so bytes imprimiveis/UTF-8 (sem controles)
        size_t o = 0;
        // alguns servidores (SHOUTcast v2, Liquidsoap) escapam o apostrofo como '' : volta a um so
        for (size_t k = 0; k < L; ++k) {
            uint8_t c = static_cast<uint8_t>(p[k]);
            if (c == '\'' && k + 1 < L && p[k + 1] == '\'') { out[o++] = '\''; ++k; continue; }
            if (c >= 0x20 && c != 0x7F) out[o++] = static_cast<char>(c);
        }
        out[o] = 0;
        return true;
    }

private:
    enum State : uint8_t { AUDIO, LEN, META };
    void parse_meta() {
        char t[sizeof(title_)];
        if (stream_title(meta_, t, sizeof(t)) && !kstd::streq(t, title_)) { kstd::strcpy_safe(title_, t, sizeof(title_)); changed_ = true; }
    }
    uint32_t metaint_ = 0;
    size_t left_ = 0, mlen_ = 0, mgot_ = 0;
    State state_ = AUDIO;
    char meta_[255 * 16 + 1]{};
    char title_[160] = "";
    bool changed_ = false;
    uint32_t meta_blocks_ = 0;
};

// Fim do ultimo quadro ADTS completo em d[0..n) (0 = nenhum). Cabecalho: sync 0xFFF,
// layer 00; aac_frame_length = 13 bits (bytes 3..5), inclui o proprio cabecalho.
inline size_t adts_cut(const uint8_t* d, size_t n) {
    size_t p = 0, last = 0;
    while (p + 7 <= n) {
        if (d[p] != 0xFF || (d[p + 1] & 0xF6) != 0xF0) { ++p; continue; }
        size_t len = (static_cast<size_t>(d[p + 3] & 3) << 11) | (static_cast<size_t>(d[p + 4]) << 3) | (d[p + 5] >> 5);
        if (len < 7) { ++p; continue; }
        if (p + len > n) break;
        p += len; last = p;
    }
    return last;
}

// Primeiro cabecalho de audio MPEG no inicio do fluxo: 1 = MP3 (layer != 00), 2 = AAC/ADTS
// (layer 00), 0 = ainda sem sincronismo. Confere o quadro seguinte quando da para ver.
inline int sniff_audio(const uint8_t* d, size_t n) {
    for (size_t p = 0; p + 7 <= n; ++p) {
        if (d[p] != 0xFF || (d[p + 1] & 0xE0) != 0xE0) continue;
        if ((d[p + 1] & 0xF6) == 0xF0) {
            size_t len = (static_cast<size_t>(d[p + 3] & 3) << 11) | (static_cast<size_t>(d[p + 4]) << 3) | (d[p + 5] >> 5);
            if (len >= 7 && (p + len + 2 > n || (d[p + len] == 0xFF && (d[p + len + 1] & 0xF6) == 0xF0))) return 2;
            continue;
        }
        if ((d[p + 1] & 0x06) != 0 && (d[p + 2] & 0xF0) != 0xF0 && (d[p + 2] & 0x0C) != 0x0C) return 1;
    }
    return 0;
}

// ======================================================================= Playlists
struct Entry {
    char     name[96] = "";
    char     url[net::http::URL_MAX] = "";
    char     group[48] = "";
    char     logo[160] = "";
    char     tvg_id[48] = "";
    int32_t  duration_ms = -1;     // #EXTINF (HLS: duracao do segmento)
    uint32_t bandwidth = 0;        // HLS mestra
    uint16_t width = 0, height = 0;
    bool     is_variant = false;   // HLS: aponta para outra lista
    int8_t   key = -1;             // v2.1 (v1.10): indice em Playlist::key() (-1 = segmento em claro)
    char     audio_group[48] = ""; // HLS: atributo AUDIO="..." de EXT-X-STREAM-INF
};

// v2.1 (v1.10): chave de um trecho da lista de midia (#EXT-X-KEY, RFC 8216 4.3.2.4).
struct Key {
    char    uri[net::http::URL_MAX] = "";
    uint8_t iv[16] = {};
    bool    has_iv = false;        // sem IV: IV = numero de sequencia do segmento (5.2)
};
// v2.1 (v1.10): faixa alternativa (#EXT-X-MEDIA, RFC 8216 4.3.4.1). So TYPE=AUDIO com URI e guardada.
// (v2.0 chamava-a AudioRendition, com GROUP-ID em `group_id` e sem AUTOSELECT; aqui o
//  campo e `group` e ha `autoselect` — ver DECISOES.md. `using AudioRendition = Rendition;`.)
struct Rendition {
    char group[48] = "", name[48] = "", lang[16] = "";
    char uri[net::http::URL_MAX] = "";
    bool is_default = false, autoselect = false;
};

enum class ListKind : uint8_t { UNKNOWN, M3U, PLS, HLS_MASTER, HLS_MEDIA };

// Nome legivel de um stream_type MPEG-TS (ISO/IEC 13818-1 tabela 2-34 + registros ATSC/SMPTE).
inline const char* ts_type_name(uint8_t t) {
    switch (t) {
        case 0x01: return "MPEG-1 vídeo";   case 0x02: return "MPEG-2 vídeo";   case 0x10: return "MPEG-4 Part 2";
        case 0x1B: return "H.264/AVC";      case 0x24: return "H.265/HEVC";     case 0x42: return "AVS";
        case 0xEA: return "VC-1";           case 0x0F: return "AAC (ADTS)";     case 0x11: return "AAC (LATM)";
        case 0x03: return "MPEG-1 áudio";   case 0x04: return "MPEG-2 áudio";   case 0x81: return "AC-3 (Dolby)";
        case 0x87: return "E-AC-3 (Dolby)"; case 0x06: return "privado (PES)";  default: return "desconhecido";
    }
}

inline const char* list_kind_name(ListKind k) {
    switch (k) {
        case ListKind::M3U: return "M3U";
        case ListKind::PLS: return "PLS";
        case ListKind::HLS_MASTER: return "HLS (lista mestra)";
        case ListKind::HLS_MEDIA: return "HLS (lista de midia)";
        default: return "desconhecida";
    }
}

class Playlist {
public:
    static constexpr int MAX = 512;
    // Sem destrutor de proposito: instancias globais (app Conectividade dentro do desktop)
    // nao podem gerar atexit no kernel freestanding. Quem usa chama release().
    static constexpr int MAX_KEYS = 8, MAX_REND = 8;
    void release() {
        if (e_) { kfree(e_); e_ = nullptr; } n_ = cap_ = 0;
        if (keys_) { kfree(keys_); keys_ = nullptr; } nkeys_ = 0;
        if (rend_) { kfree(rend_); rend_ = nullptr; } nrend_ = 0;
    }
    int count() const { return n_; }
    const Entry& at(int i) const {  // [S-04] indice sem limite -> sentinela vazia
        static const Entry empty{};
        if (i < 0 || i >= n_ || !e_) return empty;
        return e_[i];
    }
    ListKind kind() const { return kind_; }
    uint64_t media_sequence() const { return media_seq_; }
    int32_t  target_duration_s() const { return target_s_; }
    bool     ended() const { return endlist_; }
    enum class KeyMethod : uint8_t { NONE, AES_128, UNSUPPORTED };
    bool      encrypted() const { return encrypted_; }   // #EXT-X-KEY com METHOD != NONE (DRM/AES-128)
    bool      fmp4() const { return fmp4_; }             // #EXT-X-MAP: segmentos fMP4/CMAF
    const char* map_uri() const { return map_uri_; }
    // ---- v2.1 (v1.10): tabela de chaves por trecho + faixas alternativas ----
    // AES-128 (segmento inteiro, AES-CBC + PKCS#7) e decifrado; SAMPLE-AES, SAMPLE-AES-CTR
    // e KEYFORMAT diferente de "identity" (FairPlay, Widevine, PlayReady = DRM) nao.
    bool     unsupported_encryption() const { return bad_key_; }
    int      key_count() const { return nkeys_; }
    const Key& key(int i) const {  // [SEGURANCA-v2.2] S-04 residual: sem guarda lia keys_[i] fora da tabela
        static const Key empty{};
        if (i < 0 || i >= nkeys_ || !keys_) return empty;
        return keys_[i];
    }
    int      rendition_count() const { return nrend_; }
    const Rendition& rendition(int i) const {  // [SEGURANCA-v2.2] S-04 residual: idem
        static const Rendition empty{};
        if (i < 0 || i >= nrend_ || !rend_) return empty;
        return rend_[i];
    }
    // Faixa de audio do grupo: DEFAULT=YES, senao idioma "pt", senao a primeira. -1 = nenhuma
    // com URI (o audio vem junto do video).
    int audio_rendition(const char* group) const {
        if (!group || !*group) return -1;
        int best = -1, score = -1;
        for (int k = 0; k < nrend_; ++k) {
            if (!kstd::streq(rend_[k].group, group) || !rend_[k].uri[0]) continue;
            int sc = rend_[k].is_default ? 3 : (rend_[k].lang[0] == 'p' && rend_[k].lang[1] == 't') ? 2 : rend_[k].autoselect ? 1 : 0;
            if (sc > score) { score = sc; best = k; }
        }
        return best;
    }
    // ---- v2.1 (v2.0): visao de "chave atual" (sincronizada com a tabela acima) ----
    // key_method()/key_uri()/has_key_iv()/key_iv() refletem a #EXT-X-KEY corrente.
    KeyMethod key_method() const { return key_method_; }
    const char* key_uri() const { return key_uri_; }
    bool      has_key_iv() const { return has_key_iv_; }
    const uint8_t* key_iv() const { return key_iv_; }
    using AudioRendition = Rendition;
    int       audio_rendition_count() const { return nrend_; }
    const AudioRendition& audio_rendition(int i) const {  // [S-04] (adaptado: fundido usa rend_/nrend_)
        static const AudioRendition empty{};
        if (i < 0 || i >= nrend_) return empty;
        return rend_[i];
    }
    // URI da faixa de audio do grupo, pela mesma pontuacao de audio_rendition()
    // (v2.0 devolvia DEFAULT, senao a primeira; a v1.10 prefere idioma "pt" antes da
    // primeira — ver DECISOES.md).
    const char* audio_uri_for(const char* group) const {
        int i = audio_rendition(group);
        return i >= 0 ? rend_[i].uri : "";
    }
    int      skipped() const { return skipped_; }

    // Interpreta o texto; base = URL de onde veio (para resolver URLs relativas).
    bool parse(const char* text, size_t len, const char* base) {
        n_ = 0; kind_ = ListKind::UNKNOWN; media_seq_ = 0; target_s_ = 0; endlist_ = false; skipped_ = 0; encrypted_ = false; fmp4_ = false;
        nkeys_ = 0; nrend_ = 0; cur_key_ = -1; bad_key_ = false; key_method_ = KeyMethod::NONE; key_uri_[0] = 0; has_key_iv_ = false; memset(key_iv_, 0, 16); map_uri_[0] = 0;
        size_t i = 0;
        if (len >= 3 && static_cast<uint8_t>(text[0]) == 0xEF && static_cast<uint8_t>(text[1]) == 0xBB && static_cast<uint8_t>(text[2]) == 0xBF) i = 3;   // BOM
        // detecta o tipo pela primeira linha util
        {
            size_t j = i; while (j < len && (text[j] == ' ' || text[j] == '\r' || text[j] == '\n' || text[j] == '\t')) ++j;
            if (j + 7 <= len && starts_ci_n(text + j, len - j, "#extm3u")) kind_ = ListKind::M3U;
            else if (j + 10 <= len && starts_ci_n(text + j, len - j, "[playlist]")) kind_ = ListKind::PLS;
        }
        if (kind_ == ListKind::PLS) return parse_pls(text, len, i, base);
        Entry cur{};
        bool have_inf = false, have_stream_inf = false;
        while (i < len) {
            size_t e = i; while (e < len && text[e] != '\n') ++e;
            size_t ll = e; while (ll > i && (text[ll - 1] == '\r' || text[ll - 1] == ' ' || text[ll - 1] == '\t')) --ll;
            size_t b = i; while (b < ll && (text[b] == ' ' || text[b] == '\t')) ++b;
            char line[1024];
            size_t L = ll - b < sizeof(line) - 1 ? ll - b : sizeof(line) - 1;
            memcpy(line, text + b, L); line[L] = 0;
            i = e + 1;
            if (!L) continue;
            if (line[0] == '#') {
                if (starts_ci(line, "#extinf:")) {
                    cur = Entry{}; have_inf = true;
                    parse_extinf(line + 8, cur);
                } else if (starts_ci(line, "#ext-x-stream-inf:")) {
                    cur = Entry{}; have_stream_inf = true; cur.is_variant = true;
                    kind_ = ListKind::HLS_MASTER;
                    attr_u32(line + 18, "BANDWIDTH", cur.bandwidth);
                    char res[24];
                    if (attr_str(line + 18, "RESOLUTION", res, sizeof(res))) parse_res(res, cur);
                    char nm[96];
                    if (attr_str(line + 18, "NAME", nm, sizeof(nm))) kstd::strcpy_safe(cur.name, nm, sizeof(cur.name));
                    attr_str(line + 18, "AUDIO", cur.audio_group, sizeof(cur.audio_group));
                } else if (starts_ci(line, "#ext-x-targetduration:")) {
                    if (kind_ != ListKind::HLS_MASTER) kind_ = ListKind::HLS_MEDIA;
                    target_s_ = static_cast<int32_t>(dec_u64(line + 22));
                } else if (starts_ci(line, "#ext-x-media-sequence:")) {
                    kind_ = ListKind::HLS_MEDIA;
                    media_seq_ = dec_u64(line + 22);
                } else if (starts_ci(line, "#ext-x-endlist")) {
                    endlist_ = true;
                } else if (starts_ci(line, "#ext-x-media:")) {
                    parse_media(line + 13, base);
                } else if (starts_ci(line, "#ext-x-key:")) {
                    parse_key(line + 11, base);
                } else if (starts_ci(line, "#ext-x-map:")) {
                    fmp4_ = true;                                   // segmentos fMP4/CMAF
                    char mu[net::http::URL_MAX] = "";
                    if (attr_str(line + 11, "URI", mu, sizeof(mu)) && mu[0]) {
                        char abs[net::http::URL_MAX];
                        if (net::http::resolve(base && *base ? base : mu, mu, abs, sizeof(abs)))
                            kstd::strcpy_safe(map_uri_, abs, sizeof(map_uri_));
                    }
                }
                continue;
            }
            // linha de URI
            if (n_ >= MAX) { ++skipped_; have_inf = have_stream_inf = false; continue; }
            if (!have_inf && !have_stream_inf) cur = Entry{};
            char abs[net::http::URL_MAX];
            if (!net::http::resolve(base && *base ? base : line, line, abs, sizeof(abs))) {
                // URL nao-HTTP (rtmp://, udp://...) ou malformada: ignorada com contagem
                ++skipped_; have_inf = have_stream_inf = false; continue;
            }
            kstd::strcpy_safe(cur.url, abs, sizeof(cur.url));
            cur.key = static_cast<int8_t>(cur_key_);
            if (!cur.name[0]) {
                if (cur.is_variant && cur.height) { cur.name[0] = 0; kstd::cat_u64(cur.name, cur.height, sizeof(cur.name)); kstd::strcat_safe(cur.name, "p", sizeof(cur.name)); }
                else basename(abs, cur.name, sizeof(cur.name));
            }
            if (!push(cur)) return false;
            if (kind_ == ListKind::UNKNOWN) kind_ = ListKind::M3U;
            have_inf = have_stream_inf = false;
        }
        if (kind_ == ListKind::M3U && target_s_) kind_ = ListKind::HLS_MEDIA;
        return n_ > 0 || kind_ == ListKind::HLS_MEDIA;
    }

    // HLS mestra: variante com maior banda <= limite (0 = maior de todas).
    int best_variant(uint32_t max_bw) const {
        int best = -1;
        for (int k = 0; k < n_; ++k) {
            if (!e_[k].is_variant) continue;
            if (max_bw && e_[k].bandwidth > max_bw) continue;
            if (best < 0 || e_[k].bandwidth > e_[best].bandwidth) best = k;
        }
        if (best < 0) for (int k = 0; k < n_; ++k) if (e_[k].is_variant && (best < 0 || e_[k].bandwidth < e_[best].bandwidth)) best = k;   // nenhuma cabe: a menor
        return best;
    }

    // Grupos distintos (para filtros "Noticias", "Esportes"...). Devolve quantos.
    int groups(const char** out, int cap) const {
        int g = 0;
        for (int k = 0; k < n_; ++k) {
            if (!e_[k].group[0]) continue;
            bool seen = false;
            for (int j = 0; j < g; ++j) if (kstd::streq(out[j], e_[k].group)) { seen = true; break; }
            if (!seen && g < cap) out[g++] = e_[k].group;
        }
        return g;
    }

    static bool starts_ci(const char* s, const char* pre) {
        for (; *pre; ++s, ++pre) if (kstd::to_lower(*s) != *pre) return false;
        return true;
    }

private:
    static bool starts_ci_n(const char* s, size_t n, const char* pre) {
        size_t k = 0;
        for (; pre[k]; ++k) { if (k >= n || kstd::to_lower(s[k]) != pre[k]) return false; }
        return true;
    }
    static uint64_t dec_u64(const char* s) { uint64_t v = 0; int d = 0; while (*s >= '0' && *s <= '9' && d < 19) { v = v * 10 + static_cast<uint64_t>(*s++ - '0'); ++d; } return v; }

    bool push(const Entry& x) {
        if (n_ >= MAX) return false;  // [S-03] teto defensivo
        if (n_ == cap_) {
            int nc = cap_ ? cap_ * 2 : 16;
            if (nc > MAX) nc = MAX;
            Entry* ne = static_cast<Entry*>(kmalloc(sizeof(Entry) * static_cast<size_t>(nc)));
            if (!ne) return false;
            if (e_) { memcpy(ne, e_, sizeof(Entry) * static_cast<size_t>(n_)); kfree(e_); }
            e_ = ne; cap_ = nc;
        }
        e_[n_++] = x;
        return true;
    }

    // Atributo KEY=valor ou KEY="valor" numa lista separada por virgulas (fora de aspas).
    static bool attr_str(const char* s, const char* key, char* out, size_t cap) {
        size_t kl = kstd::strlen(key);
        bool q = false;
        for (const char* p = s; *p; ++p) {
            if (*p == '"') { q = !q; continue; }
            if (q) continue;
            bool at_start = (p == s) || p[-1] == ',' || p[-1] == ' ';
            if (!at_start) continue;
            size_t k = 0;
            while (k < kl && p[k] && kstd::to_lower(p[k]) == kstd::to_lower(key[k])) ++k;
            if (k != kl || p[k] != '=') continue;
            const char* v = p + k + 1;
            size_t o = 0;
            if (*v == '"') { ++v; while (*v && *v != '"' && o + 1 < cap) out[o++] = *v++; }
            else { while (*v && *v != ',' && o + 1 < cap) out[o++] = *v++; }
            out[o] = 0;
            return true;
        }
        return false;
    }
    static bool attr_u32(const char* s, const char* key, uint32_t& v) {
        char b[16];
        if (!attr_str(s, key, b, sizeof(b))) return false;
        uint64_t x = dec_u64(b);
        v = x > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(x);
        return true;
    }
    static void parse_res(const char* r, Entry& e) {
        uint64_t w = dec_u64(r);
        const char* x = r; while (*x && *x != 'x' && *x != 'X') ++x;
        if (*x) { uint64_t h = dec_u64(x + 1); if (w <= 16384 && h <= 16384) { e.width = static_cast<uint16_t>(w); e.height = static_cast<uint16_t>(h); } }
    }
    // "#EXTINF:" ja removido: "<duracao> [atributos],<titulo>"
    static void parse_extinf(const char* s, Entry& e) {
        // duracao (pode ser -1 ou decimal "9.009")
        const char* p = s;
        bool neg = false;
        if (*p == '-') { neg = true; ++p; }
        uint64_t ip = 0; while (*p >= '0' && *p <= '9') ip = ip * 10 + static_cast<uint64_t>(*p++ - '0');
        uint64_t frac = 0, scale = 1;
        if (*p == '.') { ++p; while (*p >= '0' && *p <= '9') { if (scale < 1000) { frac = frac * 10 + static_cast<uint64_t>(*p - '0'); scale *= 10; } ++p; } }
        if (!neg && ip < 86400) e.duration_ms = static_cast<int32_t>(ip * 1000 + frac * 1000 / scale);
        // atributos ate a virgula fora de aspas
        const char* attrs = p;
        bool q = false;
        const char* comma = nullptr;
        for (const char* c = p; *c; ++c) { if (*c == '"') q = !q; else if (*c == ',' && !q) { comma = c; break; } }
        char a[640];
        size_t al = comma ? static_cast<size_t>(comma - attrs) : kstd::strlen(attrs);
        if (al >= sizeof(a)) al = sizeof(a) - 1;
        memcpy(a, attrs, al); a[al] = 0;
        attr_str(a, "tvg-name", e.name, sizeof(e.name));
        attr_str(a, "group-title", e.group, sizeof(e.group));
        attr_str(a, "tvg-logo", e.logo, sizeof(e.logo));
        attr_str(a, "tvg-id", e.tvg_id, sizeof(e.tvg_id));
        if (comma) {
            const char* t = comma + 1; while (*t == ' ') ++t;
            if (*t) kstd::strcpy_safe(e.name, t, sizeof(e.name));   // o titulo apos a virgula vence o tvg-name
        }
    }
    static void basename(const char* url, char* out, size_t cap) {
        const char* s = url;
        for (const char* p = url; *p && *p != '?' && *p != '#'; ++p) if (*p == '/') s = p + 1;
        size_t o = 0;
        while (s[o] && s[o] != '?' && s[o] != '#' && o + 1 < cap) { out[o] = s[o]; ++o; }
        out[o] = 0;
        if (!o) kstd::strcpy_safe(out, url, cap);
    }

    bool parse_pls(const char* text, size_t len, size_t i, const char* base) {
        // FileN=..., TitleN=...; N de 1 a MAX. Guarda por indice e compacta no fim.
        while (i < len) {
            size_t e = i; while (e < len && text[e] != '\n') ++e;
            size_t ll = e; while (ll > i && (text[ll - 1] == '\r' || text[ll - 1] == ' ')) --ll;
            char line[net::http::URL_MAX + 32];
            size_t L = ll - i < sizeof(line) - 1 ? ll - i : sizeof(line) - 1;
            memcpy(line, text + i, L); line[L] = 0;
            i = e + 1;
            bool file = starts_ci(line, "file"), title = starts_ci(line, "title");
            if (!file && !title) continue;
            const char* p = line + (file ? 4 : 5);
            uint64_t idx = 0; int d = 0;
            while (*p >= '0' && *p <= '9' && d < 4) { idx = idx * 10 + static_cast<uint64_t>(*p++ - '0'); ++d; }
            if (!d || *p != '=' || idx == 0 || idx > static_cast<uint64_t>(MAX)) continue;
            ++p;
            int k = find_or_add_pls(static_cast<int>(idx));
            if (k < 0) return false;
            if (file) {
                char abs[net::http::URL_MAX];
                if (net::http::resolve(base && *base ? base : p, p, abs, sizeof(abs))) kstd::strcpy_safe(e_[k].url, abs, sizeof(e_[k].url));
                else ++skipped_;
            } else kstd::strcpy_safe(e_[k].name, p, sizeof(e_[k].name));
        }
        // remove entradas sem URL e ordena por indice (insercao: n pequeno)
        int o = 0;
        for (int k = 0; k < n_; ++k) if (e_[k].url[0]) { if (o != k) e_[o] = e_[k]; ++o; }
        n_ = o;
        for (int a = 1; a < n_; ++a) for (int b = a; b > 0 && pls_idx(e_[b]) < pls_idx(e_[b - 1]); --b) { Entry t = e_[b]; e_[b] = e_[b - 1]; e_[b - 1] = t; }
        for (int k = 0; k < n_; ++k) { if (!e_[k].name[0]) basename(e_[k].url, e_[k].name, sizeof(e_[k].name)); e_[k].tvg_id[0] = 0; }
        return n_ > 0;
    }
    // o indice PLS fica guardado em tvg_id enquanto interpreta (texto decimal)
    static int pls_idx(const Entry& e) { return static_cast<int>(dec_u64(e.tvg_id)); }
    int find_or_add_pls(int idx) {
        for (int k = 0; k < n_; ++k) if (pls_idx(e_[k]) == idx) return k;
        Entry x{};
        kstd::cat_u64(x.tvg_id, static_cast<uint64_t>(idx), sizeof(x.tvg_id));
        if (!push(x)) return -1;
        return n_ - 1;
    }

    Entry* e_ = nullptr;
    int n_ = 0, cap_ = 0;
    ListKind kind_ = ListKind::UNKNOWN;
    uint64_t media_seq_ = 0;
    int32_t target_s_ = 0;
    // #EXT-X-KEY: METHOD=NONE|AES-128|SAMPLE-AES[-CTR], URI, IV=0x..., KEYFORMAT.
    void parse_key(const char* a, const char* base) { parse_key_inner(a, base); sync_key_view(); }
    void parse_key_inner(const char* a, const char* base) {
        char m[24] = "", fmt[64] = "", uri[net::http::URL_MAX] = "", iv[48] = "";
        attr_str(a, "METHOD", m, sizeof(m));
        if (!m[0] || kstd::streq(m, "NONE")) { cur_key_ = -1; return; }
        encrypted_ = true;
        bool fmt_ok = !attr_str(a, "KEYFORMAT", fmt, sizeof(fmt)) || kstd::streq(fmt, "identity");
        if (!kstd::streq(m, "AES-128") || !fmt_ok) {
            // DRM: com varias KEYs (uma por sistema), basta uma "identity" AES-128 servir.
            if (cur_key_ < 0) bad_key_ = true;
            return;
        }
        char abs[net::http::URL_MAX];
        if (!attr_str(a, "URI", uri, sizeof(uri)) || !net::http::resolve(base && *base ? base : uri, uri, abs, sizeof(abs))) { bad_key_ = true; return; }
        if (!keys_) { keys_ = static_cast<Key*>(kmalloc(sizeof(Key) * MAX_KEYS)); if (!keys_) { bad_key_ = true; return; } }
        // mesma chave repetida: reaproveita a entrada
        uint8_t ivb[16] = {}; bool has_iv = attr_str(a, "IV", iv, sizeof(iv)) && crypto::hls_iv_parse(iv, ivb);
        if (attr_str(a, "IV", iv, sizeof(iv)) && !has_iv) { bad_key_ = true; return; }
        for (int k = 0; k < nkeys_; ++k)
            if (kstd::streq(keys_[k].uri, abs) && keys_[k].has_iv == has_iv && !memcmp(keys_[k].iv, ivb, 16)) { cur_key_ = k; bad_key_ = false; return; }
        if (nkeys_ >= MAX_KEYS) { bad_key_ = true; return; }
        Key& k = keys_[nkeys_];
        k = Key{};
        kstd::strcpy_safe(k.uri, abs, sizeof(k.uri));
        memcpy(k.iv, ivb, 16); k.has_iv = has_iv;
        cur_key_ = nkeys_++;
        bad_key_ = false;
    }

    void parse_media(const char* a, const char* base) {
        char type[16] = "", uri[net::http::URL_MAX] = "", yn[8] = "";
        attr_str(a, "TYPE", type, sizeof(type));
        if (!kstd::streq(type, "AUDIO")) return;
        if (!rend_) { rend_ = static_cast<Rendition*>(kmalloc(sizeof(Rendition) * MAX_REND)); if (!rend_) return; }
        if (nrend_ >= MAX_REND) return;
        Rendition& r = rend_[nrend_];
        r = Rendition{};
        attr_str(a, "GROUP-ID", r.group, sizeof(r.group));
        attr_str(a, "NAME", r.name, sizeof(r.name));
        attr_str(a, "LANGUAGE", r.lang, sizeof(r.lang));
        if (attr_str(a, "DEFAULT", yn, sizeof(yn))) r.is_default = kstd::streq(yn, "YES");
        if (attr_str(a, "AUTOSELECT", yn, sizeof(yn))) r.autoselect = kstd::streq(yn, "YES");
        if (attr_str(a, "URI", uri, sizeof(uri))) {
            char abs[net::http::URL_MAX];
            if (net::http::resolve(base && *base ? base : uri, uri, abs, sizeof(abs))) kstd::strcpy_safe(r.uri, abs, sizeof(r.uri));
        }
        ++nrend_;
    }

    // Mantem a visao de "chave atual" (API v2.0) sincronizada com a tabela (v1.10):
    //   chave AES-128 corrente -> AES_128 (+ URI/IV); METHOD=NONE por ultimo -> NONE;
    //   chave corrente nao utilizavel (DRM/KEYFORMAT/IV invalido) -> UNSUPPORTED.
    void sync_key_view() {
        if (cur_key_ >= 0 && cur_key_ < nkeys_) {
            key_method_ = KeyMethod::AES_128;
            kstd::strcpy_safe(key_uri_, keys_[cur_key_].uri, sizeof(key_uri_));
            has_key_iv_ = keys_[cur_key_].has_iv;
            memcpy(key_iv_, keys_[cur_key_].iv, 16);
        } else if (bad_key_) {
            key_method_ = KeyMethod::UNSUPPORTED;
            key_uri_[0] = 0; has_key_iv_ = false; memset(key_iv_, 0, 16);
        } else {
            key_method_ = KeyMethod::NONE;
            key_uri_[0] = 0; has_key_iv_ = false; memset(key_iv_, 0, 16);
        }
    }

    bool endlist_ = false, encrypted_ = false, fmp4_ = false, bad_key_ = false;
    int skipped_ = 0;
    Key* keys_ = nullptr;
    Rendition* rend_ = nullptr;
    int  nkeys_ = 0, nrend_ = 0, cur_key_ = -1;
    KeyMethod key_method_ = KeyMethod::NONE;
    char key_uri_[net::http::URL_MAX] = "";
    bool has_key_iv_ = false;
    uint8_t key_iv_[16] = {};
    char map_uri_[net::http::URL_MAX] = "";
};

// Libera uma Playlist local ao sair do escopo (inclusive nos retornos de erro).
struct PlaylistGuard { Playlist& p; ~PlaylistGuard() { p.release(); } };

// ======================================================================= MPEG-TS
// CRC-32/MPEG-2 (polinomio 0x04C11DB7, sem reflexao, inicial 0xFFFFFFFF, sem XOR final),
// usado nas secoes PSI (PAT/PMT). Propriedade: CRC sobre secao + CRC == 0.
inline uint32_t crc32_mpeg2(const uint8_t* d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= static_cast<uint32_t>(d[i]) << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
    }
    return c;
}

enum class EsKind : uint8_t { NONE, H264, AAC_ADTS, MPEG_AUDIO };

struct TsStats {
    uint64_t packets = 0, sync_lost = 0, cc_errors = 0, crc_errors = 0, pes_video = 0, pes_audio = 0;
    uint16_t pmt_pid = 0, video_pid = 0, audio_pid = 0, program = 0;
    EsKind   video = EsKind::NONE, audio = EsKind::NONE;
    uint8_t  other_video = 0, other_audio = 0;   // stream_type nao suportado visto na PMT (ex.: 0x24 HEVC, 0x81 AC-3)
    uint64_t discontinuities = 0;                // discontinuity_indicator no campo de adaptacao
};

// on_pes(EsKind, const uint8_t* payload, size_t n, int64_t pts90k /* -1 = sem PTS */)
class TsDemux {
public:
    static constexpr size_t PES_MAX = 4u << 20;     // 4 MiB por unidade (quadro 1080p I cabe com folga)
    ~TsDemux() { release(); }
    void release() { for (auto& b : pes_) b.buf.release(); }
    void reset() { st_ = TsStats{}; for (auto& b : pes_) { b.buf.clear(); b.active = false; b.pts = -1; b.cc = 0xFF; } carry_n_ = 0; pat_cc_ = pmt_cc_ = 0xFF; }
    const TsStats& stats() const { return st_; }

    template <class F> void feed(const uint8_t* d, size_t n, F on_pes) {
        size_t i = 0;
        // completa um pacote partido entre chamadas
        if (carry_n_) {
            size_t need = 188 - carry_n_;
            size_t t = n < need ? n : need;
            memcpy(carry_ + carry_n_, d, t); carry_n_ += t; i = t;
            if (carry_n_ < 188) return;
            packet(carry_, on_pes);
            carry_n_ = 0;
        }
        while (i + 188 <= n) {
            if (d[i] != 0x47) { ++st_.sync_lost; ++i; while (i < n && d[i] != 0x47) ++i; continue; }
            packet(d + i, on_pes);
            i += 188;
        }
        if (i < n) {
            if (d[i] == 0x47) { carry_n_ = n - i; memcpy(carry_, d + i, carry_n_); }
            else ++st_.sync_lost;
        }
    }
    // Fim do fluxo/segmento: entrega o PES pendente (o ultimo quadro nao tem sucessor).
    template <class F> void flush(F on_pes) { for (int k = 0; k < 2; ++k) emit(k, on_pes); }

private:
    struct Pes { kbuf buf{}; bool active = false; int64_t pts = -1; uint8_t cc = 0xFF; };

    template <class F> void packet(const uint8_t* p, F& on_pes) {
        ++st_.packets;
        bool pusi = (p[1] & 0x40) != 0;
        uint16_t pid = static_cast<uint16_t>(((p[1] & 0x1F) << 8) | p[2]);
        uint8_t afc = (p[3] >> 4) & 3, cc = p[3] & 15;
        if (p[1] & 0x80) return;                           // transport_error_indicator
        size_t off = 4;
        if (afc == 2 || afc == 0) return;                  // sem carga util
        if (afc == 3) {
            off += 1 + p[4]; if (off > 188) return;
            if (p[4] && (p[5] & 0x80)) {                   // descontinuidade anunciada: o CC recomeca
                ++st_.discontinuities;
                for (auto& q : pes_) q.cc = 0xFF;
                pat_cc_ = pmt_cc_ = 0xFF;
            }
        }
        const uint8_t* pl = p + off;
        size_t pn = 188 - off;
        if (pid == 0) { if (cc_ok(pat_cc_, cc)) section(pl, pn, pusi, true); return; }
        if (pid == st_.pmt_pid && st_.pmt_pid) { if (cc_ok(pmt_cc_, cc)) section(pl, pn, pusi, false); return; }
        int k = pid == st_.video_pid && st_.video_pid ? 0 : (pid == st_.audio_pid && st_.audio_pid ? 1 : -1);
        if (k < 0) return;
        Pes& b = pes_[k];
        if (b.cc != 0xFF && cc != ((b.cc + 1) & 15) && cc != b.cc) { ++st_.cc_errors; b.buf.clear(); b.active = false; }   // perdeu pacotes: descarta a unidade
        if (cc == b.cc && b.cc != 0xFF) return;           // pacote duplicado (permitido 1x)
        b.cc = cc;
        if (pusi) {
            emit(k, on_pes);
            if (pn < 9 || pl[0] != 0 || pl[1] != 0 || pl[2] != 1) { b.active = false; return; }
            uint8_t flags = pl[7];
            size_t hl = pl[8];
            if (9 + hl > pn) { b.active = false; return; }
            b.pts = -1;
            if ((flags & 0x80) && hl >= 5) {
                const uint8_t* t = pl + 9;
                b.pts = (static_cast<int64_t>((t[0] >> 1) & 7) << 30) | (static_cast<int64_t>(t[1]) << 22) |
                        (static_cast<int64_t>(t[2] >> 1) << 15) | (static_cast<int64_t>(t[3]) << 7) | (t[4] >> 1);
            }
            b.active = true;
            b.buf.clear();
            append(b, pl + 9 + hl, pn - 9 - hl);
        } else if (b.active) {
            append(b, pl, pn);
        }
    }
    void append(Pes& b, const uint8_t* d, size_t n) {
        if (b.buf.size + n > PES_MAX) { b.active = false; b.buf.clear(); return; }
        if (!b.buf.append(d, n)) { b.active = false; b.buf.clear(); }
    }
    template <class F> void emit(int k, F& on_pes) {
        Pes& b = pes_[k];
        if (b.active && b.buf.size) {
            EsKind ek = k == 0 ? st_.video : st_.audio;
            if (k == 0) ++st_.pes_video; else ++st_.pes_audio;
            on_pes(ek, reinterpret_cast<const uint8_t*>(b.buf.data), b.buf.size, b.pts);
        }
        b.active = false;
        b.buf.clear();
    }
    static bool cc_ok(uint8_t& last, uint8_t cc) { bool dup = last != 0xFF && cc == last; last = cc; return !dup; }

    // PAT/PMT numa unica carga (secoes de ate 183 bytes cobrem praticamente todo IPTV).
    void section(const uint8_t* pl, size_t pn, bool pusi, bool pat) {
        if (!pusi || pn < 1) return;
        size_t ptr = pl[0];
        if (1 + ptr + 3 > pn) return;
        const uint8_t* s = pl + 1 + ptr;
        size_t avail = pn - 1 - ptr;
        size_t slen = (static_cast<size_t>(s[1] & 0x0F) << 8) | s[2];
        if (slen < 9 || 3 + slen > avail) return;
        if (crc32_mpeg2(s, 3 + slen) != 0) { ++st_.crc_errors; return; }
        if (pat) {
            if (s[0] != 0x00) return;
            for (size_t q = 8; q + 4 <= 3 + slen - 4; q += 4) {
                uint16_t prog = static_cast<uint16_t>((s[q] << 8) | s[q + 1]);
                uint16_t pid = static_cast<uint16_t>(((s[q + 2] & 0x1F) << 8) | s[q + 3]);
                if (prog != 0) { if (st_.pmt_pid != pid) { st_.pmt_pid = pid; pmt_cc_ = 0xFF; } st_.program = prog; break; }
            }
        } else {
            if (s[0] != 0x02) return;
            size_t pil = (static_cast<size_t>(s[10] & 0x0F) << 8) | s[11];
            size_t q = 12 + pil;
            size_t end = 3 + slen - 4;
            while (q + 5 <= end) {
                uint8_t type = s[q];
                uint16_t pid = static_cast<uint16_t>(((s[q + 1] & 0x1F) << 8) | s[q + 2]);
                size_t il = (static_cast<size_t>(s[q + 3] & 0x0F) << 8) | s[q + 4];
                if (type == 0x1B && !st_.video_pid) { st_.video_pid = pid; st_.video = EsKind::H264; }
                else if (type == 0x0F && !st_.audio_pid) { st_.audio_pid = pid; st_.audio = EsKind::AAC_ADTS; }
                else if ((type == 0x03 || type == 0x04) && !st_.audio_pid) { st_.audio_pid = pid; st_.audio = EsKind::MPEG_AUDIO; }
                else if (type == 0x24 || type == 0x10 || type == 0x02 || type == 0x01 || type == 0x42 || type == 0xEA) { if (!st_.other_video) st_.other_video = type; }
                else if (type == 0x81 || type == 0x87 || type == 0x11 || type == 0x06) { if (!st_.other_audio) st_.other_audio = type; }
                q += 5 + il;
            }
        }
    }

    TsStats st_{};
    Pes pes_[2]{};
    uint8_t carry_[188]{};
    size_t carry_n_ = 0;
    uint8_t pat_cc_ = 0xFF, pmt_cc_ = 0xFF;
};


// IV padrao do HLS AES-128 (RFC 8216 §5.2): numero de sequencia em big-endian de 128 bits.
inline void hls_aes128_iv(uint64_t media_seq, uint8_t iv[16]) {
    memset(iv, 0, 16);
    for (int i = 0; i < 8; ++i) iv[15 - i] = static_cast<uint8_t>(media_seq >> (8 * i));
}

// ------------------------------------------------------------------ demuxer fMP4 / CMAF (HLS #EXT-X-MAP)
// Le segmento de inicializacao (ftyp/moov: avcC + esds) e segmentos de midia (moof/tfhd/tfdt/trun + mdat),
// convertendo H.264 AVCC -> Annex-B e AAC bruto -> ADTS, emitindo no mesmo formato EsKind do TsDemux.
class Fmp4Demux {
public:
    void reset() {
        vid_id_ = aud_id_ = 0;
        vid_ts_ = aud_ts_ = 90000;
        vid_def_dur_ = aud_def_dur_ = 0;
        vid_def_sz_ = aud_def_sz_ = 0;
        nal_len_size_ = 4;
        sps_pps_.clear();
        has_vid_ = has_aud_ = false;
        aac_profile_ = 1; aac_sr_idx_ = 4; aac_ch_ = 2;
        sent_sps_ = false;
        scratch_.clear();
    }
    void release() { sps_pps_.release(); scratch_.release(); }

    bool ready() const { return has_vid_ || has_aud_; }
    bool has_video() const { return has_vid_; }
    bool has_audio() const { return has_aud_; }

    bool parse_init(const uint8_t* d, size_t n) {
        reset();
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off);
            uint32_t ty = rd32(d + off + 4);
            size_t hdr = 8;
            if (sz == 1 && off + 16 <= n) { sz = rd64(d + off + 8); hdr = 16; }
            else if (sz == 0) sz = n - off;
            if (sz < hdr || sz > n - off) break;  // [S-01] sem soma que pode dar a volta em 64 bits
            if (ty == fcc("moov")) parse_moov(d + off + hdr, static_cast<size_t>(sz - hdr));
            off += static_cast<size_t>(sz);
        }
        return ready();
    }

    template <class F>
    bool demux_segment(const uint8_t* d, size_t n, F on_pes) {
        if (!ready()) return false;
        bool any = false;
        size_t off = 0;
        const uint8_t* cur_moof = nullptr; size_t cur_moof_len = 0; size_t cur_moof_off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off);
            uint32_t ty = rd32(d + off + 4);
            size_t hdr = 8;
            if (sz == 1 && off + 16 <= n) { sz = rd64(d + off + 8); hdr = 16; }
            else if (sz == 0) sz = n - off;
            if (sz < hdr || sz > n - off) break;  // [S-01] sem soma que pode dar a volta em 64 bits
            if (ty == fcc("moof")) {
                cur_moof = d + off + hdr;
                cur_moof_len = static_cast<size_t>(sz - hdr);
                cur_moof_off = off;
            } else if (ty == fcc("mdat") && cur_moof) {
                if (process_moof_mdat(d, n, cur_moof_off, cur_moof, cur_moof_len, off + hdr, static_cast<size_t>(sz - hdr), on_pes))
                    any = true;
                cur_moof = nullptr;
            }
            off += static_cast<size_t>(sz);
        }
        return any;
    }

private:
    static inline uint32_t fcc(const char s[4]) {
        return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) |
               (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) |
               (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8)  |
                static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
    }
    static inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
    static inline uint32_t rd32(const uint8_t* p) {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8)  | p[3];
    }
    static inline uint64_t rd64(const uint8_t* p) { return (static_cast<uint64_t>(rd32(p)) << 32) | rd32(p + 4); }

    void parse_moov(const uint8_t* d, size_t n) {
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            if (ty == fcc("trak")) parse_trak(d + off + 8, static_cast<size_t>(sz - 8));
            else if (ty == fcc("mvex")) parse_mvex(d + off + 8, static_cast<size_t>(sz - 8));
            off += static_cast<size_t>(sz);
        }
    }

    void parse_mvex(const uint8_t* d, size_t n) {
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            if (ty == fcc("trex") && sz >= 32) {
                uint32_t tid = rd32(d + off + 12);
                uint32_t ddur = rd32(d + off + 20);
                uint32_t dsz = rd32(d + off + 24);
                if (tid == vid_id_) { vid_def_dur_ = ddur; vid_def_sz_ = dsz; }
                else if (tid == aud_id_) { aud_def_dur_ = ddur; aud_def_sz_ = dsz; }
            }
            off += static_cast<size_t>(sz);
        }
    }

    void parse_trak(const uint8_t* d, size_t n) {
        uint32_t tid = 0, ts = 90000, hdlr = 0;
        const uint8_t* stsd = nullptr; size_t stsd_len = 0;
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            const uint8_t* p = d + off + 8; size_t pl = static_cast<size_t>(sz - 8);
            if (ty == fcc("tkhd") && pl >= 24) {
                uint8_t ver = p[0];
                tid = ver == 1 ? (pl >= 32 ? rd32(p + 20) : 0) : rd32(p + 12);
            } else if (ty == fcc("mdia")) {
                parse_mdia(p, pl, ts, hdlr, stsd, stsd_len);
            }
            off += static_cast<size_t>(sz);
        }
        if (hdlr == fcc("vide") && stsd) {
            if (parse_stsd_video(stsd, stsd_len)) { vid_id_ = tid; vid_ts_ = ts ? ts : 90000; has_vid_ = true; }
        } else if (hdlr == fcc("soun") && stsd) {
            if (parse_stsd_audio(stsd, stsd_len)) { aud_id_ = tid; aud_ts_ = ts ? ts : 48000; has_aud_ = true; }
        }
    }

    static void parse_mdia(const uint8_t* d, size_t n, uint32_t& ts, uint32_t& hdlr, const uint8_t*& stsd, size_t& stsd_len) {
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            const uint8_t* p = d + off + 8; size_t pl = static_cast<size_t>(sz - 8);
            if (ty == fcc("mdhd") && pl >= 20) {
                uint8_t ver = p[0];
                ts = ver == 1 ? (pl >= 28 ? rd32(p + 20) : 90000) : rd32(p + 12);
            } else if (ty == fcc("hdlr") && pl >= 12) {
                hdlr = rd32(p + 8);
            } else if (ty == fcc("minf")) {
                parse_minf(p, pl, stsd, stsd_len);
            }
            off += static_cast<size_t>(sz);
        }
    }

    static void parse_minf(const uint8_t* d, size_t n, const uint8_t*& stsd, size_t& stsd_len) {
        size_t off = 0;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            if (ty == fcc("stbl")) {
                const uint8_t* p = d + off + 8; size_t pl = static_cast<size_t>(sz - 8);
                size_t q = 0;
                while (q + 8 <= pl) {
                    uint64_t s2 = rd32(p + q); uint32_t t2 = rd32(p + q + 4);
                    if (s2 < 8 || q + s2 > pl) break;
                    if (t2 == fcc("stsd")) { stsd = p + q + 8; stsd_len = static_cast<size_t>(s2 - 8); }
                    q += static_cast<size_t>(s2);
                }
            }
            off += static_cast<size_t>(sz);
        }
    }

    bool parse_stsd_video(const uint8_t* d, size_t n) {
        if (n < 16) return false;
        size_t off = 8;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            if ((ty == fcc("avc1") || ty == fcc("avc3")) && sz >= 86) {
                const uint8_t* sub = d + off + 86; size_t sub_len = static_cast<size_t>(sz - 86);
                size_t q = 0;
                while (q + 8 <= sub_len) {
                    uint64_t s2 = rd32(sub + q); uint32_t t2 = rd32(sub + q + 4);
                    if (s2 < 8 || q + s2 > sub_len) break;
                    if (t2 == fcc("avcC") && s2 >= 15) {
                        const uint8_t* av = sub + q + 8; size_t al = static_cast<size_t>(s2 - 8);
                        nal_len_size_ = (av[4] & 3) + 1;
                        uint8_t nsps = av[5] & 0x1F;
                        size_t pos = 6;
                        sps_pps_.clear();
                        static const uint8_t sc[4] = {0, 0, 0, 1};
                        for (uint8_t i = 0; i < nsps && pos + 2 <= al; ++i) {
                            uint16_t l = rd16(av + pos); pos += 2;
                            if (pos + l > al) break;
                            sps_pps_.append(reinterpret_cast<const char*>(sc), 4);
                            sps_pps_.append(reinterpret_cast<const char*>(av + pos), l);
                            pos += l;
                        }
                        if (pos < al) {
                            uint8_t npps = av[pos++];
                            for (uint8_t i = 0; i < npps && pos + 2 <= al; ++i) {
                                uint16_t l = rd16(av + pos); pos += 2;
                                if (pos + l > al) break;
                                sps_pps_.append(reinterpret_cast<const char*>(sc), 4);
                                sps_pps_.append(reinterpret_cast<const char*>(av + pos), l);
                                pos += l;
                            }
                        }
                        return sps_pps_.size > 0;
                    }
                    q += static_cast<size_t>(s2);
                }
            }
            off += static_cast<size_t>(sz);
        }
        return false;
    }

    bool parse_stsd_audio(const uint8_t* d, size_t n) {
        if (n < 16) return false;
        size_t off = 8;
        while (off + 8 <= n) {
            uint64_t sz = rd32(d + off); uint32_t ty = rd32(d + off + 4);
            if (sz < 8 || off + sz > n) break;
            if (ty == fcc("mp4a") && sz >= 36) {
                const uint8_t* sub = d + off + 36; size_t sub_len = static_cast<size_t>(sz - 36);
                size_t q = 0;
                while (q + 8 <= sub_len) {
                    uint64_t s2 = rd32(sub + q); uint32_t t2 = rd32(sub + q + 4);
                    if (s2 < 8 || q + s2 > sub_len) break;
                    if (t2 == fcc("esds") && s2 >= 16) {
                        const uint8_t* es = sub + q + 12; size_t el = static_cast<size_t>(s2 - 12);
                        for (size_t k = 0; k + 4 <= el; ++k) {
                            if (es[k] == 0x05) {
                                size_t m = k + 1;
                                uint32_t dlen = 0;
                                for (int b = 0; b < 4 && m < el; ++b) {
                                    uint8_t v = es[m++];
                                    dlen = (dlen << 7) | (v & 0x7F);
                                    if (!(v & 0x80)) break;
                                }
                                if (dlen >= 2 && m + 2 <= el) {
                                    uint16_t asc = rd16(es + m);
                                    uint8_t obj = static_cast<uint8_t>((asc >> 11) & 0x1F);
                                    uint8_t sr  = static_cast<uint8_t>((asc >> 7) & 0x0F);
                                    uint8_t ch  = static_cast<uint8_t>((asc >> 3) & 0x0F);
                                    if (obj >= 1 && sr < 13 && ch >= 1 && ch <= 7) {
                                        aac_profile_ = static_cast<uint8_t>(obj - 1);
                                        aac_sr_idx_ = sr;
                                        aac_ch_ = ch;
                                        return true;
                                    }
                                }
                            }
                        }
                    }
                    q += static_cast<size_t>(s2);
                }
            }
            off += static_cast<size_t>(sz);
        }
        return false;
    }

    template <class F>
    bool process_moof_mdat(const uint8_t* seg, size_t seg_len, size_t moof_off,
                           const uint8_t* moof, size_t moof_len, size_t mdat_off, size_t mdat_len, F& on_pes) {
        bool any = false;
        size_t off = 0;
        while (off + 8 <= moof_len) {
            uint64_t sz = rd32(moof + off); uint32_t ty = rd32(moof + off + 4);
            if (sz < 8 || off + sz > moof_len) break;
            if (ty == fcc("traf")) {
                if (process_traf(seg, seg_len, moof_off, moof + off + 8, static_cast<size_t>(sz - 8), mdat_off, mdat_len, on_pes))
                    any = true;
            }
            off += static_cast<size_t>(sz);
        }
        return any;
    }

    template <class F>
    bool process_traf(const uint8_t* seg, size_t seg_len, size_t moof_off,
                      const uint8_t* traf, size_t traf_len, size_t mdat_off, size_t mdat_len, F& on_pes) {
        uint32_t tid = 0, def_dur = 0, def_sz = 0;
        uint64_t base_dts = 0;
        uint64_t base_data_off = moof_off;
        bool has_bdo = false;
        const uint8_t* trun = nullptr; size_t trun_len = 0;

        size_t off = 0;
        while (off + 8 <= traf_len) {
            uint64_t sz = rd32(traf + off); uint32_t ty = rd32(traf + off + 4);
            if (sz < 8 || off + sz > traf_len) break;
            const uint8_t* p = traf + off + 8; size_t pl = static_cast<size_t>(sz - 8);
            if (ty == fcc("tfhd") && pl >= 8) {
                uint32_t fl = rd32(p) & 0xFFFFFFu;
                tid = rd32(p + 4);
                size_t q = 8;
                if (fl & 0x000001u) { if (q + 8 <= pl) { base_data_off = rd64(p + q); has_bdo = true; } q += 8; }
                if (fl & 0x000002u) q += 4;
                if (fl & 0x000008u) { if (q + 4 <= pl) def_dur = rd32(p + q); q += 4; }
                if (fl & 0x000010u) { if (q + 4 <= pl) def_sz = rd32(p + q); q += 4; }
                if (fl & 0x000020u) q += 4;
            } else if (ty == fcc("tfdt") && pl >= 8) {
                uint8_t ver = p[0];
                base_dts = ver == 1 ? (pl >= 12 ? rd64(p + 4) : 0) : rd32(p + 4);
            } else if (ty == fcc("trun")) {
                trun = p; trun_len = pl;
            }
            off += static_cast<size_t>(sz);
        }
        if (!trun || trun_len < 8) return false;
        bool is_vid = has_vid_ && tid == vid_id_;
        bool is_aud = has_aud_ && tid == aud_id_;
        if (!is_vid && !is_aud) return false;
        if (!def_dur) def_dur = is_vid ? vid_def_dur_ : aud_def_dur_;
        if (!def_sz)  def_sz  = is_vid ? vid_def_sz_  : aud_def_sz_;
        uint32_t ts = is_vid ? vid_ts_ : aud_ts_;
        if (!ts) ts = 90000;

        uint32_t fl = rd32(trun) & 0xFFFFFFu;
        uint32_t scount = rd32(trun + 4);
        size_t q = 8;
        int32_t data_off = 0; bool has_do = (fl & 0x000001u) != 0;
        if (has_do) { if (q + 4 > trun_len) return false; data_off = static_cast<int32_t>(rd32(trun + q)); q += 4; }
        if (fl & 0x000004u) q += 4;

        size_t pos = has_do ? static_cast<size_t>(static_cast<int64_t>(has_bdo ? base_data_off : moof_off) + data_off) : mdat_off;
        if (pos >= seg_len) return false;
        (void)mdat_len;

        uint64_t dts = base_dts;
        bool any = false;
        for (uint32_t i = 0; i < scount; ++i) {
            uint32_t sdur = def_dur, ssz = def_sz;
            int32_t scts = 0;
            if (fl & 0x000100u) { if (q + 4 > trun_len) break; sdur = rd32(trun + q); q += 4; }
            if (fl & 0x000200u) { if (q + 4 > trun_len) break; ssz  = rd32(trun + q); q += 4; }
            if (fl & 0x000400u) { if (q + 4 > trun_len) break; q += 4; }
            if (fl & 0x000800u) { if (q + 4 > trun_len) break; scts = static_cast<int32_t>(rd32(trun + q)); q += 4; }
            if (ssz == 0 || pos + ssz > seg_len) break;
            int64_t pts_ts = static_cast<int64_t>(dts) + scts;
            if (pts_ts < 0) pts_ts = 0;
#if defined(__SIZEOF_INT128__)
            // [S-02] satura em INT64_MAX (literal: o cabecalho nao expoe a macro).
            // Saturacao feita ainda em __int128: truncar para uint64_t antes de
            // comparar permitiria que um valor gigante voltasse pequeno e
            // escapasse da saturacao (adaptacao do patch S-01, mesma semantica).
            unsigned __int128 pts90_128 = (unsigned __int128)(uint64_t)pts_ts * 90000u / ts;
            int64_t pts90 = pts90_128 > (unsigned __int128)0x7FFFFFFFFFFFFFFFULL
                                ? (int64_t)0x7FFFFFFFFFFFFFFFULL : (int64_t)pts90_128;
#else
            uint64_t pts90u = (uint64_t)pts_ts / ts * 90000ULL + ((uint64_t)pts_ts % ts) * 90000ULL / ts;
            if ((uint64_t)pts_ts / ts > 0x7FFFFFFFFFFFFFFFULL / 90000ULL) pts90u = 0x7FFFFFFFFFFFFFFFULL;
            // [S-02] satura em INT64_MAX (literal: o cabecalho nao expoe a macro)
            int64_t pts90 = pts90u > 0x7FFFFFFFFFFFFFFFULL ? (int64_t)0x7FFFFFFFFFFFFFFFULL : (int64_t)pts90u;
#endif
            if (is_vid) { emit_avc_sample(seg + pos, ssz, pts90, on_pes); any = true; }
            else        { emit_aac_sample(seg + pos, ssz, pts90, on_pes); any = true; }
            pos += ssz;
            dts += sdur;
        }
        return any;
    }

    template <class F>
    void emit_avc_sample(const uint8_t* p, size_t n, int64_t pts, F& on_pes) {
        scratch_.clear();
        bool need_sps = !sent_sps_;
        size_t scan = 0;
        while (scan + nal_len_size_ <= n) {
            uint32_t nl = 0;
            for (int k = 0; k < nal_len_size_; ++k) nl = (nl << 8) | p[scan + k];
            scan += nal_len_size_;
            if (!nl || scan + nl > n) break;
            if ((p[scan] & 0x1F) == 5) need_sps = true;
            scan += nl;
        }
        if (need_sps && sps_pps_.size > 0) {
            scratch_.append(sps_pps_.data, sps_pps_.size);
            sent_sps_ = true;
        }
        static const uint8_t sc[4] = {0, 0, 0, 1};
        size_t pos = 0;
        while (pos + nal_len_size_ <= n) {
            uint32_t nl = 0;
            for (int k = 0; k < nal_len_size_; ++k) nl = (nl << 8) | p[pos + k];
            pos += nal_len_size_;
            if (!nl || pos + nl > n) break;
            scratch_.append(reinterpret_cast<const char*>(sc), 4);
            scratch_.append(reinterpret_cast<const char*>(p + pos), nl);
            pos += nl;
        }
        if (scratch_.size > 0) on_pes(EsKind::H264, reinterpret_cast<const uint8_t*>(scratch_.data), scratch_.size, pts);
    }

    template <class F>
    void emit_aac_sample(const uint8_t* p, size_t n, int64_t pts, F& on_pes) {
        size_t flen = n + 7;
        if (flen > 8191) return;
        uint8_t hdr[7];
        hdr[0] = 0xFF;
        hdr[1] = 0xF1;
        hdr[2] = static_cast<uint8_t>(((aac_profile_ & 3) << 6) | ((aac_sr_idx_ & 0x0F) << 2) | ((aac_ch_ >> 2) & 1));
        hdr[3] = static_cast<uint8_t>(((aac_ch_ & 3) << 6) | ((flen >> 11) & 3));
        hdr[4] = static_cast<uint8_t>((flen >> 3) & 0xFF);
        hdr[5] = static_cast<uint8_t>(((flen & 7) << 5) | 0x1F);
        hdr[6] = 0xFC;
        scratch_.clear();
        scratch_.append(reinterpret_cast<const char*>(hdr), 7);
        scratch_.append(reinterpret_cast<const char*>(p), n);
        on_pes(EsKind::AAC_ADTS, reinterpret_cast<const uint8_t*>(scratch_.data), scratch_.size, pts);
    }

    uint32_t vid_id_ = 0, aud_id_ = 0;
    uint32_t vid_ts_ = 90000, aud_ts_ = 48000;
    uint32_t vid_def_dur_ = 0, aud_def_dur_ = 0;
    uint32_t vid_def_sz_ = 0, aud_def_sz_ = 0;
    int nal_len_size_ = 4;
    bool has_vid_ = false, has_aud_ = false, sent_sps_ = false;
    uint8_t aac_profile_ = 1, aac_sr_idx_ = 4, aac_ch_ = 2;
    kbuf sps_pps_{};
    kbuf scratch_{};
};

} // namespace bcast

