#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.3 — Pacotes .gpkg Assinados com Rollback Atomico (Fase 4).
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/ecc.hpp"

namespace gpkg {

// [T-08] Pacote .gpkg assinado assimetricamente com ECDSA P-256 + SHA-256.
// O kernel/gerenciador contem APENAS a verificacao por chave publica (65 bytes: 0x04 || X || Y).
struct PackageHeader {
    static constexpr uint32_t MAGIC = 0x47504B47u; // "GPKG"
    uint32_t magic = MAGIC;
    uint32_t version = 2; // v2 = ECDSA P-256 + SHA-256
    char     name[32]{};
    char     semver[16]{};
    uint32_t payload_size = 0;
    uint8_t  payload_sha256[32]{};
    uint8_t  sig_r[32]{};
    uint8_t  sig_s[32]{};

    // Mensagem canonica assinada (84 bytes): name(32) || semver(16) || payload_size_le(4) || payload_sha256(32).
    size_t signing_message(uint8_t out[84]) const {
        memcpy(out, name, 32);
        memcpy(out + 32, semver, 16);
        out[48] = static_cast<uint8_t>(payload_size & 0xFF);
        out[49] = static_cast<uint8_t>((payload_size >> 8) & 0xFF);
        out[50] = static_cast<uint8_t>((payload_size >> 16) & 0xFF);
        out[51] = static_cast<uint8_t>((payload_size >> 24) & 0xFF);
        memcpy(out + 52, payload_sha256, 32);
        return 84;
    }
};

inline bool has_nul(const char* s, size_t n) {
    for (size_t i = 0; i < n; ++i) if (s[i] == '\0') return true;
    return false;
}

inline bool verify_package(const PackageHeader& h, const uint8_t* payload, size_t len, const uint8_t pubkey_p256[65]) {
    if (h.magic != PackageHeader::MAGIC || h.version != 2 || !payload || !pubkey_p256 || len != h.payload_size || len == 0) return false;
    if (!has_nul(h.name, sizeof(h.name)) || !has_nul(h.semver, sizeof(h.semver))) return false;
    uint8_t digest[32]{};
    crypto::Sha256::hash(payload, len, digest);
    if (!crypto::ct_equal(digest, h.payload_sha256, 32)) return false;
    uint8_t msg[84]{};
    size_t mlen = h.signing_message(msg);
    uint8_t msg_hash[32]{};
    crypto::Sha256::hash(msg, mlen, msg_hash);
    crypto::Curve p256;
    if (!p256.p256()) return false;
    return crypto::ecdsa_verify(p256, pubkey_p256, 65, msg_hash, 32, h.sig_r, 32, h.sig_s, 32);
}

struct InstalledEntry {
    char name[32]{};
    char semver[16]{};
    char prev_semver[16]{};
    bool active = false;
};

struct PackageManager {
    static constexpr size_t MAX_PKGS = 16;
    InstalledEntry pkgs[MAX_PKGS]{};
    size_t         count = 0;

    bool install(const PackageHeader& h, const uint8_t* payload, size_t len, const uint8_t pubkey_p256[65]) {
        if (!verify_package(h, payload, len, pubkey_p256)) return false;
        for (size_t i = 0; i < count; ++i) {
            if (kstd::streq(pkgs[i].name, h.name)) {
                kstd::strcpy_safe(pkgs[i].prev_semver, pkgs[i].semver, sizeof(pkgs[i].prev_semver));
                kstd::strcpy_safe(pkgs[i].semver, h.semver, sizeof(pkgs[i].semver));
                pkgs[i].active = true;
                return true;
            }
        }
        if (count >= MAX_PKGS) return false;
        kstd::strcpy_safe(pkgs[count].name, h.name, sizeof(pkgs[count].name));
        kstd::strcpy_safe(pkgs[count].semver, h.semver, sizeof(pkgs[count].semver));
        pkgs[count].prev_semver[0] = '\0';
        pkgs[count].active = true;
        ++count;
        return true;
    }

    bool rollback(const char* name) {
        for (size_t i = 0; i < count; ++i) {
            if (kstd::streq(pkgs[i].name, name) && pkgs[i].prev_semver[0]) {
                kstd::strcpy_safe(pkgs[i].semver, pkgs[i].prev_semver, sizeof(pkgs[i].semver));
                pkgs[i].prev_semver[0] = '\0';
                return true;
            }
        }
        return false;
    }
};

}  // namespace gpkg
