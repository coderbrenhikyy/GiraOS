#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Verificacao de firmware para drivers sem fio e de TV/radio.
//
// Regra de seguranca (vale para Wi-Fi, Bluetooth e sintonizadores que exigem blob):
//   * o firmware vive em /disco/firmware/<arquivo> (fallback: /firmware/<arquivo>);
//   * o GiraOS NAO embute firmware proprietario nem baixa blob sem ordem do usuario;
//   * o arquivo so e aceito se existir, tiver tamanho > 0 e o SHA-256 calculado
//     for IGUAL ao hash fixado (pinned) na tabela do driver;
//   * sem hash fixado, o firmware e RECUSADO (estado UNPINNED): nunca se carrega
//     um blob so porque o nome bate — o nome nao prova nada.
//   * o nome do arquivo e um caminho relativo dentro do diretorio (pode
//     ter subdiretorio, ex.: "intel/ibt-0041-0041.sfi"); caminho absoluto,
//     ".." e barra invertida sao recusados antes de qualquer leitura.
//
// Este header e freestanding (so "../include/types.hpp") e nao conhece o OmniFS:
// quem chama injeta um leitor de arquivo e uma funcao SHA-256. No kernel, o
// leitor e `wpa2::load_firmware` (v2.0, net/wpa2.hpp — ja faz SHA-256) e o hash
// vem de `crypto::Sha256::hash` (kernel/crypto/sha2.hpp). Nos testes do host, o
// leitor e um arquivo em memoria e o hash e o mesmo crypto::Sha256.

#include "../include/types.hpp"

namespace fwverify {

// Diretorios procurados, nesta ordem. O primeiro que existir vence.
inline constexpr const char* DIR_PRIMARY   = "/disco/firmware/";
inline constexpr const char* DIR_FALLBACK  = "/firmware/";
inline constexpr size_t      MAX_FILE_LEN  = 64;   // nome de arquivo, sem diretorio

enum class Status : uint8_t {
    OK = 0,             // arquivo lido e SHA-256 confere com o hash fixado
    MISSING,            // nao existe em nenhum dos diretorios
    EMPTY,              // existe mas tem 0 bytes
    TOO_BIG,            // maior que o buffer oferecido (nunca truncado)
    HASH_MISMATCH,      // existe mas o SHA-256 difere do fixado (corrompido/trocado)
    UNPINNED,           // nao ha hash fixado para este firmware: recusado por politica
    NO_READER,          // nenhum leitor de arquivo injetado
    NO_HASHER,          // nenhuma funcao SHA-256 injetada
    BAD_NAME            // nome com '/' ou "..": recusado antes de qualquer leitura
};

inline const char* status_name(Status s) {
    switch (s) {
        case Status::OK:            return "firmware OK (SHA-256 confere)";
        case Status::MISSING:       return "firmware ausente";
        case Status::EMPTY:         return "firmware vazio (0 bytes)";
        case Status::TOO_BIG:       return "firmware maior que o buffer";
        case Status::HASH_MISMATCH: return "firmware corrompido (SHA-256 difere)";
        case Status::UNPINNED:      return "firmware sem hash fixado (recusado)";
        case Status::NO_READER:     return "sem leitor de arquivo";
        case Status::NO_HASHER:     return "sem funcao SHA-256";
        default:                    return "nome de firmware invalido";
    }
}

// Leitor de arquivo injetado. Contrato:
//   * devolve true e *out_len = bytes lidos quando o arquivo coube no buffer;
//   * devolve false e *out_len = tamanho do arquivo quando ele existe mas nao
//     cabe no buffer (o chamador decide se aumenta o buffer ou recusa);
//   * devolve false e *out_len = 0 quando o arquivo nao existe.
struct Reader {
    void* ctx = nullptr;
    bool (*read)(void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out_len) = nullptr;
};

using Sha256Fn = void (*)(const uint8_t* data, size_t len, uint8_t out[32]);

// Nomes de firmware sao caminhos RELATIVOS dentro de /disco/firmware/
// (ex.: "intel/ibt-0041-0041.sfi", "rtw88/rtw8822b_fw.bin"): subdiretorios
// sao legitimos. O que e recusado: caminho absoluto, ".." como componente
// (subir de diretorio), barra invertida e caracteres de controle.
inline bool name_ok(const char* name) {
    if (!name || !*name) return false;
    if (name[0] == '/' || name[0] == '\\') return false;
    size_t n = kstd::strlen(name);
    if (n > MAX_FILE_LEN) return false;
    if (name[n - 1] == '/') return false;   // diretorio, nao arquivo
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        if (c == '\\' || static_cast<uint8_t>(c) < 0x20) return false;
        if (c == '.' && (i == 0 || name[i - 1] == '/') && i + 1 < n && name[i + 1] == '.' &&
            (i + 2 == n || name[i + 2] == '/')) return false;
    }
    return true;
}

// Comparacao em tempo constante (nao vaza onde os bytes diferem).
inline bool ct_equal32(const uint8_t a[32], const uint8_t b[32]) {
    uint8_t d = 0;
    for (int i = 0; i < 32; ++i) d |= static_cast<uint8_t>(a[i] ^ b[i]);
    return d == 0;
}

// Le o firmware (tenta DIR_PRIMARY, depois DIR_FALLBACK) e verifica o SHA-256.
//   expected_sha256 == nullptr  -> UNPINNED (recusa por politica, sem ler o arquivo).
//   buf/out_len: bytes lidos quando OK (nunca parcialmente: TOO_BIG nao escreve nada).
//   tried_path: recebe o ultimo caminho tentado ("" quando nada foi tentado).
inline Status verify(const char* filename, const uint8_t expected_sha256[32],
                     const Reader* reader, Sha256Fn sha256,
                     uint8_t* buf, size_t buf_cap, size_t* out_len,
                     char* tried_path, size_t tried_cap) {
    if (out_len) *out_len = 0;
    if (tried_path && tried_cap) tried_path[0] = 0;
    if (!name_ok(filename)) return Status::BAD_NAME;
    if (!reader || !reader->read) return Status::NO_READER;
    if (!expected_sha256) return Status::UNPINNED;
    if (!sha256) return Status::NO_HASHER;
    if (!buf || buf_cap == 0) return Status::TOO_BIG;

    const char* dirs[2] = {DIR_PRIMARY, DIR_FALLBACK};
    char path[160];
    bool found = false;
    size_t len = 0;
    bool too_big = false;
    for (int d = 0; d < 2 && !found; ++d) {
        path[0] = 0;
        kstd::strcpy_safe(path, dirs[d], sizeof(path));
        kstd::strcat_safe(path, filename, sizeof(path));
        if (tried_path && tried_cap) kstd::strcpy_safe(tried_path, path, tried_cap);
        size_t got = 0;
        if (reader->read(reader->ctx, path, buf, buf_cap, &got)) { found = true; len = got; }
        else if (got > 0) too_big = true;   // existe, mas nao cabe no buffer
    }
    if (!found) return too_big ? Status::TOO_BIG : Status::MISSING;
    if (len == 0) return Status::EMPTY;
    uint8_t digest[32];
    sha256(buf, len, digest);
    if (!ct_equal32(digest, expected_sha256)) return Status::HASH_MISMATCH;
    if (out_len) *out_len = len;
    return Status::OK;
}


// ---- Extensao do modulo drivers (fundido em integrate-m1) -------------
// O verify() original (Status, por nome+hash) fica intacto — e o que a
// suite integrada tests/drivers_tests.hpp usa. O que se acrescenta e a
// API do modulo drivers: manifesto (Pinned/Reason/VerifyResult), nomes
// mais estritos (valid_name) e parse_manifest_line. O verify() por
// Pinned usa o MESMO contrato de Reader da v2.1 (read devolve false +
// *out_len = tamanho real quando o arquivo nao cabe); nao usa a
// leitura em duas passadas com buf==nullptr do modulo.
using HashFn = Sha256Fn;

enum class Reason : uint8_t {
    OK = 0,
    MISSING,       // arquivo nao encontrado em nenhum dos dois caminhos
    EMPTY,         // arquivo de 0 bytes
    TOO_BIG,       // acima de MAX_FIRMWARE_BYTES / max_bytes / scratch
    UNPINNED,      // manifesto nao fixa hash para este arquivo
    HASH_MISMATCH, // conteudo diferente do hash fixado
    BAD_PATH,      // caminho invalido (absoluto, "..", '\\', ':', vazio)
    READ_ERROR     // leitor falhou apos encontrar o arquivo
};

inline const char* reason_name(Reason r) {
    switch (r) {
        case Reason::OK: return "OK";
        case Reason::MISSING: return "firmware ausente";
        case Reason::EMPTY: return "firmware vazio";
        case Reason::TOO_BIG: return "firmware grande demais";
        case Reason::UNPINNED: return "sem hash fixado no manifesto";
        case Reason::HASH_MISMATCH: return "hash SHA-256 diferente do manifesto";
        case Reason::BAD_PATH: return "caminho de firmware invalido";
        case Reason::READ_ERROR: return "erro de leitura do firmware";
        default: return "desconhecido";
    }
}

inline Reason reason_for_status(Status s) {
    switch (s) {
        case Status::OK: return Reason::OK;
        case Status::MISSING: return Reason::MISSING;
        case Status::EMPTY: return Reason::EMPTY;
        case Status::TOO_BIG: return Reason::TOO_BIG;
        case Status::HASH_MISMATCH: return Reason::HASH_MISMATCH;
        case Status::UNPINNED: return Reason::UNPINNED;
        case Status::BAD_NAME: return Reason::BAD_PATH;
        default: return Reason::READ_ERROR;
    }
}

inline constexpr size_t MAX_FIRMWARE_BYTES = 16u * 1024u * 1024u;
inline constexpr size_t MAX_PATH = 160;

// Valida o NOME do firmware (nao o caminho completo). Aceita subdiretorio
// ("intel/ibt-20-1-3.sfi"). Recusa: vazio, absoluto, ".." em qualquer
// componente, '\\', ':' e NUL. Mais estrito que name_ok() (que permite
// ':'); os dois coexistem — name_ok() continua sendo o do verify() Status.
inline bool valid_name(const char* name) {
    if (!name || !*name) return false;
    if (name[0] == '/') return false;
    for (const char* p = name; *p; ++p) {
        if (*p == '\\' || *p == ':') return false;
        if (p[0] == '.' && p[1] == '.' && (p[2] == '/' || p[2] == 0)) return false;
    }
    return kstd::strlen(name) < MAX_PATH;
}

inline bool join_path(const char* base, const char* name, char* out, size_t cap) {
    if (!base || !out || cap == 0 || !valid_name(name)) return false;
    const size_t need = kstd::strlen(base) + kstd::strlen(name);
    if (need >= cap) return false;
    kstd::strcpy_safe(out, base, cap);
    kstd::strcat_safe(out, name, cap);
    return true;
}

// Entrada do manifesto: um arquivo, um hash fixado, um tamanho maximo
// esperado (0 = nao conferir tamanho, so o hash).
struct Pinned {
    char name[MAX_PATH] = "";
    uint8_t sha256[32] = {};
    bool has_sha = false;
    uint32_t max_bytes = 0; // 0 = sem limite alem de MAX_FIRMWARE_BYTES
};

struct VerifyResult {
    Reason reason = Reason::MISSING;
    uint32_t size_bytes = 0;
    uint8_t actual_sha256[32] = {};
    bool has_actual_sha = false;
};

// Verifica um firmware contra o manifesto. `scratch` e o buffer onde o
// arquivo e lido por inteiro antes do hash (nunca truncado: arquivo maior
// que o scratch e TOO_BIG). Uma unica passada por caminho, no contrato de
// Reader da v2.1.
inline VerifyResult verify(const Pinned& pin, const Reader* reader, HashFn hash_fn,
                           uint8_t* scratch, size_t scratch_cap) {
    VerifyResult res{};
    if (!pin.has_sha) { res.reason = Reason::UNPINNED; return res; }
    if (!valid_name(pin.name) || !reader || !reader->read || !hash_fn ||
        !scratch || scratch_cap == 0) {
        res.reason = Reason::BAD_PATH;
        return res;
    }
    const char* dirs[2] = {"/disco/firmware/", "/firmware/"};
    for (int d = 0; d < 2; ++d) {
        char path[MAX_PATH];
        if (!join_path(dirs[d], pin.name, path, sizeof(path))) {
            res.reason = Reason::BAD_PATH;
            return res;
        }
        size_t got = 0;
        if (!reader->read(reader->ctx, path, scratch, scratch_cap, &got)) {
            if (got > 0) { res.reason = Reason::TOO_BIG; return res; }
            continue;  // nao existe neste diretorio: tenta o proximo
        }
        if (got == 0) { res.reason = Reason::EMPTY; return res; }
        if (got > MAX_FIRMWARE_BYTES) { res.reason = Reason::TOO_BIG; return res; }
        if (pin.max_bytes && got > pin.max_bytes) { res.reason = Reason::TOO_BIG; return res; }
        hash_fn(scratch, got, res.actual_sha256);
        res.has_actual_sha = true;
        res.size_bytes = static_cast<uint32_t>(got);
        if (!ct_equal32(res.actual_sha256, pin.sha256)) {
            res.reason = Reason::HASH_MISMATCH;
            return res;
        }
        res.reason = Reason::OK;
        return res;
    }
    res.reason = Reason::MISSING;
    return res;
}

// Hex (64 digitos minusculos ou maiusculos) -> 32 bytes. false se curto
// ou com caractere fora de [0-9a-fA-F]. (O modulo usava
// drvsha::Sha256::parse_hex; aqui o parse e local para fw_verify nao
// depender de kernel/crypto/sha256.hpp, que nao existe na v2.1.)
inline bool fw_parse_hex64(const char* s, uint8_t out[32]) {
    if (!s) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (int i = 0; i < 32; ++i) {
        int hi = nib(s[2 * i]), lo = nib(s[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

// Uma linha do manifesto: "<64 hex>  [<tamanho>]  <nome>".
// Linhas em branco e iniciadas por '#' sao ignoradas (false, sem tocar
// em `out`). false tambem para hash curto, tamanho fora de uint32 e nome
// invalido (o chamador conta e registra, sem abortar o manifesto).
inline bool parse_manifest_line(const char* line, Pinned& out) {
    if (!line) return false;
    while (*line == ' ' || *line == '\t') ++line;
    if (!*line || *line == '#') return false;
    out = Pinned{};
    if (!fw_parse_hex64(line, out.sha256)) return false;
    out.has_sha = true;
    const char* p = line + 64;
    while (*p == ' ' || *p == '\t') ++p;
    if (*p >= '0' && *p <= '9') {
        uint64_t v = 0;
        const char* q = p;
        while (*q >= '0' && *q <= '9') {
            v = v * 10 + static_cast<uint64_t>(*q - '0');
            if (v > 0xFFFFFFFFull) return false;
            ++q;
        }
        if (*q == ' ' || *q == '\t') {
            out.max_bytes = static_cast<uint32_t>(v);
            p = q;
            while (*p == ' ' || *p == '\t') ++p;
        }
    }
    if (!valid_name(p)) return false;
    kstd::strcpy_safe(out.name, p, sizeof(out.name));
    size_t n = kstd::strlen(out.name);
    while (n && (out.name[n - 1] == '\n' || out.name[n - 1] == '\r')) out.name[--n] = 0;
    return out.name[0] != 0;
}

} // namespace fwverify
