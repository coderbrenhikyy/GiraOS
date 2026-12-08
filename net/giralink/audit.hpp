#pragma once
// GiraLink L1 — auditoria append-only (passo 7, PROTOCOL.md 5).
// Uma linha JSONL por evento; o arquivo nunca e apagado nem reescrito
// pelo agente (o append e do Volume::append_file, nao um write_file).
// NENHUM segredo entra na linha: device_key, session_key, pairing_code e
// PAT nunca sao argumentos aqui — o teste do passo 7 varre o arquivo e
// falha se encontrar qualquer um deles.
#include "../../include/types.hpp"
#include "json_min.hpp"

namespace giralink {

// Uma linha JSONL. `ok` = 1 (ok), 0 (falha), -1 (nulo, ex. job recebido).
// Retorna tamanho escrito (sem NUL) ou 0.
inline size_t audit_line(uint64_t ts_ms, const char* dir, const char* device_id,
                         const char* type, const char* job_id, const char* op,
                         int ok, char* out, size_t cap) {
    char tsb[24], dirs[64], devs[128], tys[64], jids[128], ops[64];
    if (!json_num_u64(ts_ms, tsb, sizeof(tsb))) return 0;
    if (!json_str(dir, dirs, sizeof(dirs)) || !json_str(device_id, devs, sizeof(devs)) ||
        !json_str(type, tys, sizeof(tys)) || !json_str(job_id, jids, sizeof(jids)) ||
        !json_str(op, ops, sizeof(ops))) return 0;
    const char* oks = ok < 0 ? "null" : (ok ? "true" : "false");
    JsonPair p[7] = {
        {"ts_ms", tsb}, {"dir", dirs}, {"device_id", devs}, {"type", tys},
        {"job_id", jids}, {"op", ops}, {"ok", oks},
    };
    size_t n = json_object(p, 7, out, cap);
    if (!n) return 0;
    if (n + 1 >= cap) return 0;
    out[n++] = '\n';
    out[n] = 0;
    return n;
}

// Escritor sobre um append do chamador (Volume::append_file em producao).
// `append` recebe (ctx, bytes, n) e retorna false em erro de E/S.
using AuditAppend = bool (*)(void* ctx, const char* data, size_t n);

struct AuditLog {
    void* ctx = nullptr;
    AuditAppend append = nullptr;
    uint64_t lines = 0;

    bool write(uint64_t ts_ms, const char* dir, const char* device_id,
               const char* type, const char* job_id, const char* op, int ok) {
        if (!append) return false;
        char line[512];
        size_t n = audit_line(ts_ms, dir, device_id, type, job_id, op, ok, line, sizeof(line));
        if (!n) return false;
        if (!append(ctx, line, n)) return false;
        ++lines;
        return true;
    }
};

} // namespace giralink
