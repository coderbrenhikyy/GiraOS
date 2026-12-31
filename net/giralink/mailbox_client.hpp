#pragma once
// GiraLink L1 — cliente da caixa de correio GitHub (passos 4 e 8).
//
// ASSINCRONO, no padrao do tree (http::Client::poll() por quadro, como
// media::hub/radio): nenhuma chamada bloqueia o loop do kernel. O fluxo e
//   begin_*() -> poll_*() ate != IN_PROGRESS.
// O transporte copia o corpo da requisicao no begin (mesmo contrato do
// http::Client::start_ex). Em producao, HttpMailboxTransport (ver
// net/giralink/http_transport.hpp) sobre net::http::Client + net::Stack
// (TLS 1.3, Bearer PAT); em testes, FakeGithub/FileMailbox (memoria ou
// diretorio local). A logica de poll, ETag/304, 401/429 e fragmentacao e a
// mesma nos dois — so o transporte muda.
//
// Endpoints (API REST do GitHub, repo privado do aparelho):
//   GET  /repos/{owner}/{repo}/contents/gira-link/devices/{id}/jobs
//        -> array JSON [{name, sha, ...}] (ou 304 com If-None-Match)
//   GET  .../contents/<path>  (Accept: application/vnd.github.raw)
//   PUT  .../contents/<path>  {message, content: base64[, sha]}
// Rate limit: 429 -> Retry-After (s); 401 -> token invalido (parear de novo).
// Fragmentacao (mailbox.md 5): blocos de 4096 bytes de base64 por parte,
// manifest.json com sha256_total; um chunk corrompido/faltando invalida tudo.
#include "../../include/types.hpp"
#include "../../kernel/json.hpp"
#include "../../kernel/system.hpp"
#include "json_min.hpp"

namespace giralink {

inline constexpr size_t MAILBOX_CHUNK = 4096;      // bytes de base64 por parte
inline constexpr size_t MAILBOX_CHUNK_RAW = 3072;  // bytes crus por parte (4096 b64 = 3072 crus)
inline constexpr size_t MAILBOX_MAX_BLOB = 512 * 1024;  // screenshot (PROTOCOL.md 3)
inline constexpr size_t MAILBOX_RESP_MAX = 8192;  // teto de um job/pair (download)

// ---------------------------------------------------------------- transporte
struct MailboxTransport {
protected:
    // Borrowed interface: MailboxClient stores a non-owning pointer and never
    // destroys the transport. Keep destruction on the concrete owner type;
    // deleting through this base is intentionally unsupported.
    ~MailboxTransport() = default;
public:
    // Inicia GET de `path` (caminho no repo, ex.
    // "gira-link/devices/<id>/jobs"). `if_none_match` pode ser "". O corpo
    // da resposta chega no finish(). Retorna false se ocupado.
    virtual bool start_get(const char* path, const char* if_none_match) = 0;
    // Inicia PUT de `path` com `body` (copiado no start). False se ocupado.
    virtual bool start_put(const char* path, const char* body, size_t body_len) = 0;
    // Uma bomba limitada (um poll do http::Client, ou execucao imediata no fake).
    virtual void poll() = 0;
    // true = requisicao terminou (sucesso ou falha).
    virtual bool done() const = 0;
    // Resultado: status HTTP (200/304/401/404/429/...) ou -1 (rede/timeout).
    // Preenche body (ate cap), etag_out ("" se ausente) e retry_after_out.
    virtual int finish(char* body, size_t cap, size_t& body_len,
                       char* etag_out, size_t etag_cap,
                       char* retry_after_out, size_t ra_cap) = 0;
    virtual bool busy() const = 0;
    // Ultimo Date: da resposta (epoch s, 0 = desconhecido). Refinamento do
    // relogio (autostart_spec.md passo 3, R3); 0 = nao usar.
    virtual int64_t last_date_epoch() const { return 0; }
    // Cancela a requisicao em voo (expiracao de sessao / kill switch, F2):
    // o transporte descarta o resultado; o agente nao o processa.
    virtual void cancel() {}
    // Apaga o PAT da RAM do transporte (kill switch, F17).
    virtual void wipe_pat() {}
    // Listagem compacta via GET /git/trees/<branch>?recursive=1 (F6).
    // O padrao delega para start_get (listagem contents); o transporte de
    // producao sobrescreve com o endpoint de arvore. `path` ja e o caminho
    // no repo (ex. "gira-link/devices/<id>/jobs").
    virtual bool start_get_tree(const char* path, const char* if_none_match) {
        return start_get(path, if_none_match);
    }
    // PAT do aparelho (producao). O fake ignora. Chamado pelo agente depois
    // de abrir o cofre de identidade.
    virtual void set_pat(const char* /*pat*/, size_t /*len*/) {}
    // Repo da caixa de correio ("owner/repo"). O fake ignora.
    virtual void set_repo(const char* /*owner*/, const char* /*repo*/) {}
};

// ---------------------------------------------------------------- Date: (IMF-fixdate)
inline bool parse_http_date(const char* s, int64_t& epoch_out) {
    // "Wed, 08 Dec 2026 05:00:00 GMT" — dia da semana ignorado (nao confiavel).
    if (!s) return false;
    const char* p = s;
    while (*p && *p != ',') ++p;
    if (*p != ',') return false;
    ++p;
    while (*p == ' ') ++p;
    auto num = [&](int digits) -> int {
        int v = 0;
        for (int i = 0; i < digits; ++i) {
            if (p[i] < '0' || p[i] > '9') return -1;
            v = v * 10 + (p[i] - '0');
        }
        p += digits;
        return v;
    };
    int day = num(2);
    if (day < 1 || day > 31) return false;
    if (*p != ' ') return false;
    ++p;
    static constexpr const char* MON[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    int mon = -1;
    for (int i = 0; i < 12; ++i) {
        if (p[0] == MON[i][0] && p[1] == MON[i][1] && p[2] == MON[i][2]) { mon = i + 1; break; }
    }
    if (mon < 0) return false;
    // S2 (critica de seguranca): dia tem de existir no mes (31 de fevereiro
    // nao e data). O ano ainda nao foi lido aqui; a checagem final fica
    // depois da leitura do ano (bissexto).
    static constexpr int DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (day > DAYS[mon - 1] && !(mon == 2 && day == 29)) return false;
    p += 3;
    if (*p != ' ') return false;
    ++p;
    int year = num(4);
    if (year < 2020 || year > 2100) return false;
    if (mon == 2 && day == 29) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        if (!leap) return false;
    }
    if (*p != ' ') return false;
    ++p;
    int hh = num(2);
    if (hh < 0 || *p != ':') return false;
    ++p;
    int mm = num(2);
    if (mm < 0 || *p != ':') return false;
    ++p;
    int ss = num(2);
    if (ss < 0) return false;
    epoch_out = wallclock::days_from_civil(year, static_cast<uint32_t>(mon), static_cast<uint32_t>(day)) * 86400 +
                hh * 3600 + mm * 60 + ss;
    return true;
}

// ---------------------------------------------------------------- cliente
enum class OpResult : uint8_t { IN_PROGRESS = 0, OK = 1, NOT_MODIFIED = 2, ERR_NET = 3, ERR_API = 4 };

class MailboxClient {
public:
    MailboxClient(MailboxTransport* t, const char* device_id) : t_(t) {
        kstd::strcpy_safe(device_id_, device_id ? device_id : "", sizeof(device_id_));
    }

    const char* device_id() const { return device_id_; }
    void set_device_id(const char* id) {
        kstd::strcpy_safe(device_id_, id ? id : "", sizeof(device_id_));
    }
    MailboxTransport* transport() const { return t_; }

    // ---- listagem (jobs/, pair/, ...) ----
    bool begin_list(const char* rel, const char* etag_in) {
        if (!t_ || t_->busy()) return false;
        char path[192];
        path_for(rel, path, sizeof(path));
        if (!t_->start_get(path, etag_in ? etag_in : "")) return false;
        op_ = Op::LIST;
        return true;
    }
    // Devolve OK (changed=true, nomes preenchidos), NOT_MODIFIED (304) ou erro.
    // poll_list_sha preenche tambem o sha de cada entrada (F1: o sha e o
    // que permite o PUT de update; poll_list o descartava). `shas` pode ser
    // nullptr (nesse caso so os nomes sao devolvidos).
    OpResult poll_list(char names[][64], size_t max_names, size_t& count,
                       char* etag_out, size_t etag_cap) {
        return poll_list_sha(names, nullptr, max_names, count, etag_out, etag_cap);
    }
    OpResult poll_list_sha(char names[][64], char (*shas)[41], size_t max_names, size_t& count,
                           char* etag_out, size_t etag_cap) {
        count = 0;
        if (op_ != Op::LIST || !t_) return OpResult::ERR_API;
        t_->poll();
        if (!t_->done()) return OpResult::IN_PROGRESS;
        op_ = Op::NONE;
        char etag[128] = "", ra[32] = "";
        size_t body_len = 0;
        int st = t_->finish(resp_, sizeof(resp_), body_len, etag, sizeof(etag), ra, sizeof(ra));
        last_status_ = st;
        last_retry_after_s_ = parse_retry_after(ra);
        if (st == 304) {
            if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, last_etag_, etag_cap);
            return OpResult::NOT_MODIFIED;
        }
        if (st != 200) return st < 0 ? OpResult::ERR_NET : OpResult::ERR_API;
        if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, etag, etag_cap);
        kstd::strcpy_safe(last_etag_, etag, sizeof(last_etag_));
        if (body_len >= sizeof(resp_)) return OpResult::ERR_API;  // listagem grande demais
        resp_[body_len] = 0;
        json::Doc doc;
        if (!doc.parse(resp_, body_len)) return OpResult::ERR_API;
        int32_t root = doc.root();
        if (doc.type(root) != json::Type::ARR) return OpResult::ERR_API;
        uint32_t n = doc.count(root);
        for (uint32_t i = 0; i < n && count < max_names; ++i) {
            int32_t item = doc.at(root, i);
            if (item < 0) continue;
            int32_t nm = doc.get(item, "name");
            if (nm < 0) continue;
            const char* s = doc.str(nm);
            if (!s[0]) continue;
            kstd::strcpy_safe(names[count], s, sizeof(names[count]));
            if (shas) {
                shas[count][0] = 0;
                int32_t sh = doc.get(item, "sha");
                if (sh >= 0) kstd::strcpy_safe(shas[count], doc.str(sh), 41);
            }
            ++count;
        }
        return OpResult::OK;
    }

    // ---- listagem compacta via git/trees (F6) ----
    // GET /git/trees/<branch>?recursive=1 devolve {"tree":[{"path":...,
    // "sha":...,"type":"blob"}]} — ~110 B/entrada contra ~776 B da listagem
    // contents, ou seja ~70 entradas cabem no teto de 8 KiB em vez de 10.
    // Aceita tambem o formato contents (array) — e o que o fallback do
    // transporte padrao devolve — para o mesmo codigo servir nos dois.
    bool begin_list_tree(const char* rel, const char* etag_in) {
        if (!t_ || t_->busy()) return false;
        char path[192];
        path_for(rel, path, sizeof(path));
        if (!t_->start_get_tree(path, etag_in ? etag_in : "")) return false;
        op_ = Op::LIST_TREE;
        tree_rel_[0] = 0;
        kstd::strcpy_safe(tree_rel_, rel ? rel : "", sizeof(tree_rel_));
        return true;
    }
    OpResult poll_list_tree(char names[][64], char (*shas)[41], size_t max_names, size_t& count,
                            char* etag_out, size_t etag_cap) {
        count = 0;
        if (op_ != Op::LIST_TREE || !t_) return OpResult::ERR_API;
        t_->poll();
        if (!t_->done()) return OpResult::IN_PROGRESS;
        op_ = Op::NONE;
        char etag[128] = "", ra[32] = "";
        size_t body_len = 0;
        int st = t_->finish(resp_, sizeof(resp_), body_len, etag, sizeof(etag), ra, sizeof(ra));
        last_status_ = st;
        last_retry_after_s_ = parse_retry_after(ra);
        if (st == 304) {
            if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, last_etag_, etag_cap);
            return OpResult::NOT_MODIFIED;
        }
        if (st != 200) return st < 0 ? OpResult::ERR_NET : OpResult::ERR_API;
        if (etag_out && etag_cap) kstd::strcpy_safe(etag_out, etag, etag_cap);
        kstd::strcpy_safe(last_etag_, etag, sizeof(last_etag_));
        if (body_len >= sizeof(resp_)) return OpResult::ERR_API;  // arvore grande demais
        resp_[body_len] = 0;
        json::Doc doc;
        if (!doc.parse(resp_, body_len)) return OpResult::ERR_API;
        int32_t root = doc.root();
        // Formato contents (fallback do transporte padrao): array de {name,sha}.
        if (doc.type(root) == json::Type::ARR) {
            uint32_t n = doc.count(root);
            for (uint32_t i = 0; i < n && count < max_names; ++i) {
                int32_t item = doc.at(root, i);
                if (item < 0) continue;
                int32_t nm = doc.get(item, "name");
                if (nm < 0) continue;
                const char* s = doc.str(nm);
                if (!s[0]) continue;
                kstd::strcpy_safe(names[count], s, sizeof(names[count]));
                if (shas) {
                    shas[count][0] = 0;
                    int32_t sh = doc.get(item, "sha");
                    if (sh >= 0) kstd::strcpy_safe(shas[count], doc.str(sh), 41);
                }
                ++count;
            }
            return OpResult::OK;
        }
        int32_t tree = doc.get(root, "tree");
        if (tree < 0 || doc.type(tree) != json::Type::ARR) return OpResult::ERR_API;
        char prefix[192];
        path_for(tree_rel_, prefix, sizeof(prefix));
        size_t plen = kstd::strlen(prefix);
        uint32_t n = doc.count(tree);
        for (uint32_t i = 0; i < n && count < max_names; ++i) {
            int32_t item = doc.at(tree, i);
            if (item < 0) continue;
            int32_t ty = doc.get(item, "type");
            if (ty >= 0 && !kstd::streq(doc.str(ty), "blob")) continue;
            int32_t pa = doc.get(item, "path");
            if (pa < 0) continue;
            const char* p = doc.str(pa);
            bool pref = true;
            for (size_t k = 0; k < plen; ++k) if (p[k] != prefix[k]) { pref = false; break; }
            if (!pref || p[plen] != '/') continue;
            const char* base = p + plen + 1;
            bool nested = false;
            for (const char* q = base; *q; ++q) if (*q == '/') { nested = true; break; }
            if (!base[0] || nested) continue;  // so filhos diretos
            kstd::strcpy_safe(names[count], base, sizeof(names[count]));
            if (shas) {
                shas[count][0] = 0;
                int32_t sh = doc.get(item, "sha");
                if (sh >= 0) kstd::strcpy_safe(shas[count], doc.str(sh), 41);
            }
            ++count;
        }
        return OpResult::OK;
    }

    // ---- download (job, pair, chunk) ----
    bool begin_download(const char* rel) {
        if (!t_ || t_->busy()) return false;
        char path[256];
        path_for(rel, path, sizeof(path));
        if (!t_->start_get(path, "")) return false;
        op_ = Op::DOWNLOAD;
        return true;
    }
    OpResult poll_download(char* body, size_t cap, size_t& len) {
        len = 0;
        if (op_ != Op::DOWNLOAD || !t_) return OpResult::ERR_API;
        t_->poll();
        if (!t_->done()) return OpResult::IN_PROGRESS;
        op_ = Op::NONE;
        char etag[128] = "", ra[32] = "";
        int st = t_->finish(body, cap, len, etag, sizeof(etag), ra, sizeof(ra));
        last_status_ = st;
        last_retry_after_s_ = parse_retry_after(ra);
        if (st < 0) return OpResult::ERR_NET;
        if (st != 200) return OpResult::ERR_API;
        return OpResult::OK;
    }

    // ---- upload (resultado, heartbeat, chunk, manifest) ----
    bool begin_upload(const char* rel, const char* body, size_t body_len) {
        if (!t_ || t_->busy()) return false;
        char path[256];
        path_for(rel, path, sizeof(path));
        if (!t_->start_put(path, body, body_len)) return false;
        op_ = Op::UPLOAD;
        return true;
    }
    OpResult poll_upload() {
        if (op_ != Op::UPLOAD || !t_) return OpResult::ERR_API;
        t_->poll();
        if (!t_->done()) return OpResult::IN_PROGRESS;
        op_ = Op::NONE;
        char tmp[64];
        size_t tl = 0;
        char etag[128] = "", ra[32] = "";
        int st = t_->finish(tmp, sizeof(tmp), tl, etag, sizeof(etag), ra, sizeof(ra));
        last_status_ = st;
        last_retry_after_s_ = parse_retry_after(ra);
        if (st < 0) return OpResult::ERR_NET;
        if (st != 200 && st != 201) return OpResult::ERR_API;
        return OpResult::OK;
    }

    bool op_active() const { return op_ != Op::NONE; }
    // Cancela a operacao em voo (F2) e zera o estado do cliente.
    void cancel_active() {
        if (t_) t_->cancel();
        op_ = Op::NONE;
    }
    int64_t last_date_epoch() const { return t_ ? t_->last_date_epoch() : 0; }
    int last_status() const { return last_status_; }
    int last_retry_after_s() const { return last_retry_after_s_; }
    const char* last_etag() const { return last_etag_; }

    // Corpo PUT da API contents: {"content":"<b64>","message":"...","sha":"..."}.
    // `content_b64` ja vem codificado pelo chamador (b64_encode em kbuf ou
    // buffer proprio — nunca na pilha do kernel: um resultado pode ter
    // 64 KiB). `sha` (update) e opcional; "" = criacao.
    static size_t put_body(const char* message, const char* content_b64,
                           const char* sha, char* out, size_t cap) {
        char msg[256], sh[128];
        if (!json_str(message, msg, sizeof(msg))) return 0;
        // Ordem canonica: content, message, sha. Conteudo grande vai direto,
        // sem intermediario (o buffer de 256 B nao cabe base64 grande).
        out[0] = 0;
        kstd::strcpy_safe(out, "{\"content\":\"", cap);
        kstd::strcat_safe(out, content_b64, cap);
        kstd::strcat_safe(out, "\",\"message\":", cap);
        kstd::strcat_safe(out, msg, cap);
        if (sha && sha[0]) {
            if (!json_str(sha, sh, sizeof(sh))) return 0;
            kstd::strcat_safe(out, ",\"sha\":", cap);
            kstd::strcat_safe(out, sh, cap);
        }
        kstd::strcat_safe(out, "}", cap);
        return kstd::strlen(out);
    }

    // ---------------------------------------------------------------- chunks
    // `total` e em bytes crus; cada parte leva MAILBOX_CHUNK_RAW crus.
    // (Bug achado pelo teste do passo 4: dividia por 4096, o tamanho em
    // base64, e subcontava as partes.)
    static size_t chunk_count(size_t total) { return (total + MAILBOX_CHUNK_RAW - 1) / MAILBOX_CHUNK_RAW; }

    // Nome da parte NNNN: "chunks/<jobid>/0007.part".
    static void chunk_name(const char* job_id, size_t idx, char* out, size_t cap) {
        out[0] = 0;
        kstd::strcpy_safe(out, "chunks/", cap);
        kstd::strcat_safe(out, job_id, cap);
        kstd::strcat_safe(out, "/", cap);
        char n[8];
        kstd::u64_to_str(idx, n);
        size_t nl = kstd::strlen(n);
        for (size_t i = nl; i < 4; ++i) kstd::strcat_safe(out, "0", cap);
        kstd::strcat_safe(out, n, cap);
        kstd::strcat_safe(out, ".part", cap);
    }

    // manifest.json: {job_id, total_parts, chunk_bytes, sha256_total, format, width, height}
    static size_t manifest_json(const char* job_id, size_t total_parts, const char* sha256_total,
                                const char* format, uint32_t width, uint32_t height,
                                char* out, size_t cap) {
        char jid[128], sha[128], fmt[64], tp[24], cb[24], w[24], h[24];
        if (!json_str(job_id, jid, sizeof(jid)) || !json_str(sha256_total, sha, sizeof(sha)) ||
            !json_str(format, fmt, sizeof(fmt))) return 0;
        if (!json_num_u64(total_parts, tp, sizeof(tp)) || !json_num_u64(MAILBOX_CHUNK_RAW, cb, sizeof(cb)) ||
            !json_num_u64(width, w, sizeof(w)) || !json_num_u64(height, h, sizeof(h))) return 0;
        JsonPair p[7] = {
            {"job_id", jid}, {"total_parts", tp}, {"chunk_bytes", cb},
            {"sha256_total", sha}, {"format", fmt}, {"width", w}, {"height", h},
        };
        return json_object(p, 7, out, cap);
    }

    // Remonta partes ja decodificadas (cada parte = bytes crus, nao base64)
    // e confere o SHA-256 total. Retorna false se faltar parte ou o hash
    // divergir. `parts[i]` = bytes da parte i (ou nullptr = falta).
    static bool reassemble(const uint8_t* const* parts, const size_t* part_lens,
                           size_t total_parts, const char* sha256_total,
                           uint8_t* out, size_t out_cap, size_t& out_len) {
        out_len = 0;
        if (!parts || !part_lens || !sha256_total) return false;
        size_t total = 0;
        for (size_t i = 0; i < total_parts; ++i) {
            if (!parts[i]) return false;  // parte faltando
            total += part_lens[i];
        }
        if (total > out_cap) return false;
        size_t o = 0;
        for (size_t i = 0; i < total_parts; ++i) {
            memcpy(out + o, parts[i], part_lens[i]);
            o += part_lens[i];
        }
        char hex[65];
        sha256_hex(out, o, hex);
        if (!kstd::streq(hex, sha256_total)) return false;
        out_len = o;
        return true;
    }

    // Caminho no repo: gira-link/devices/<id>/<rel>.
    void path_for(const char* rel, char* out, size_t cap) const {
        out[0] = 0;
        kstd::strcpy_safe(out, "gira-link/devices/", cap);
        kstd::strcat_safe(out, device_id_, cap);
        kstd::strcat_safe(out, "/", cap);
        kstd::strcat_safe(out, rel, cap);
    }

private:
    static int parse_retry_after(const char* ra) {
        if (!ra || !ra[0]) return 0;
        int v = 0;
        for (const char* p = ra; *p >= '0' && *p <= '9'; ++p) v = v * 10 + (*p - '0');
        return v > 3600 ? 3600 : v;
    }

    enum class Op : uint8_t { NONE = 0, LIST, DOWNLOAD, UPLOAD, LIST_TREE };
    MailboxTransport* t_ = nullptr;
    char device_id_[33] = "";
    Op op_ = Op::NONE;
    char resp_[MAILBOX_RESP_MAX] = "";
    char tree_rel_[64] = "";
    char last_etag_[128] = "";
    int last_status_ = 0;
    int last_retry_after_s_ = 0;
};

} // namespace giralink
