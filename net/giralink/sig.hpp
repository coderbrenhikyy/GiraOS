#pragma once
// GiraLink L1 — HMAC-SHA256 + SHA-256 canonico (mailbox.md 4.4).
//
//   sha256(args_json) -> hex: o `sha256` do job, sobre o JSON canonico de args.
//   sig do job      : HMAC(session_key, canonico({v,type,id,seq,device_id,op,args,sha256}))
//   sig do resultado: HMAC(session_key, canonico({v,type,id,seq,device_id,ok,error,data}))
// `args`, `error` e `data` entram como fragmentos JSON ja renderizados
// (objeto canonico, ou "null" para error ausente). O HMAC e incremental:
// `args`/`data` podem ter dezenas de KiB e nunca sao copiados para um
// buffer intermediario. A comparacao usa ct_equal sobre os 32 bytes
// decodificados do hex.
#include "../../include/types.hpp"
#include "../../kernel/crypto/sha2.hpp"
#include "json_min.hpp"

namespace giralink {

inline void hmac_sha256_hex(const uint8_t key[32], const char* msg, char out[65]) {
    uint8_t m[32]{};
    crypto::Hmac<crypto::Sha256>::mac(key, 32, msg, kstd::strlen(msg), m);
    hex_encode(m, 32, out, 65);
    crypto::wipe(m, sizeof(m));
}

inline bool hmac_hex_equal(const char* a, const char* b) {
    uint8_t da[32]{}, db[32]{};
    if (!hex_decode(a, 64, da, sizeof(da)) || !hex_decode(b, 64, db, sizeof(db))) return false;
    bool ok = crypto::ct_equal(da, db, 32);
    crypto::wipe(da, sizeof(da));
    crypto::wipe(db, sizeof(db));
    return ok;
}

// sha256 hex do JSON canonico de args (PROTOCOL.md 2.3).
inline void args_sha256_hex(const char* args_json, char out[65]) {
    sha256_hex(args_json, kstd::strlen(args_json), out);
}

namespace detail {
// Construtor incremental de HMAC sobre um objeto canonico. As chaves devem
// ser alimentadas em ordem alfabetica; valores crus (fragmentos JSON) vao
// direto, sem copia intermediaria.
struct CanonHmac {
    crypto::Hmac<crypto::Sha256> h;
    bool first = true;
    void init(const uint8_t key[32]) { h.init(key, 32); h.update("{", 1); }
    void sep() {
        if (!first) h.update(",", 1);
        first = false;
    }
    void field_raw(const char* key, const char* fragment) {
        sep();
        char kb[128];
        json_str(key, kb, sizeof(kb));
        h.update(kb, kstd::strlen(kb));
        h.update(":", 1);
        h.update(fragment, kstd::strlen(fragment));
    }
    void field_str(const char* key, const char* value) {
        char vb[256];
        if (!json_str(value, vb, sizeof(vb))) { vb[0] = 0; }
        field_raw(key, vb);
    }
    void field_num(const char* key, const char* num) { field_raw(key, num); }
    void field_bool(const char* key, bool b) { field_raw(key, b ? "true" : "false"); }
    void finish(char out[65]) {
        h.update("}", 1);
        uint8_t m[32]{};
        h.final(m);
        hex_encode(m, 32, out, 65);
        crypto::wipe(m, sizeof(m));
    }
};
} // namespace detail

// Assina um job. Ordem canonica: args, device_id, id, op, seq, sha256, type, v.
inline bool sign_job(const uint8_t session_key[32], const char* v, const char* type,
                     const char* id, const char* seq_num, const char* device_id,
                     const char* op, const char* args_json, const char* sha256_hex_str,
                     char sig_out[65]) {
    detail::CanonHmac c;
    c.init(session_key);
    c.field_raw("args", args_json);
    c.field_str("device_id", device_id);
    c.field_str("id", id);
    c.field_str("op", op);
    c.field_num("seq", seq_num);
    c.field_str("sha256", sha256_hex_str);
    c.field_str("type", type);
    c.field_str("v", v);
    c.finish(sig_out);
    return true;
}

// Assina um resultado. Ordem canonica: data, device_id, error, id, ok, seq, type, v.
// `error_json` = objeto {"code":...,"message":...} ou "null".
inline bool sign_result(const uint8_t session_key[32], const char* v, const char* type,
                        const char* id, const char* seq_num, const char* device_id,
                        const char* ok_str, const char* error_json, const char* data_json,
                        char sig_out[65]) {
    detail::CanonHmac c;
    c.init(session_key);
    c.field_raw("data", data_json);
    c.field_str("device_id", device_id);
    c.field_raw("error", error_json);
    c.field_str("id", id);
    c.field_bool("ok", ok_str[0] == 't');
    c.field_num("seq", seq_num);
    c.field_str("type", type);
    c.field_str("v", v);
    c.finish(sig_out);
    return true;
}

} // namespace giralink
