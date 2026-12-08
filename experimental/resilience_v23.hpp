#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.3 — Blindagem e Resiliencia (Fase 2):
//   - Manifesto de firmware assinado (SHA-256 + ECDSA P-256; apenas verificacao no kernel)
//   - Crash Dumps em disco com CRC-32C por hardware
//   - Bit-rot scrubbing com verificacao e reparo por replica
//   - Modo Seguro automatico (3 falhas consecutivas de boot)
//   - Limpeza segura de RAM no bloqueio rapido (Win+L)
// Freestanding C++20: zero alocacao dinamica obrigatoria, zero libc.
#include "../include/types.hpp"
#include "../include/versao.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/ecc.hpp"
#include "../kernel/crc32_hw.hpp"

namespace resilience {

// ============================================================ 1. Manifesto de Firmware Assinado
// [T-08] Manifesto assinado com ECDSA P-256 + SHA-256 (assinatura feita offline por tools/gira_sign.py).
// O kernel contem APENAS verificacao por chave publica (65 bytes: 0x04 || X || Y); nenhuma chave privada no binario.
struct SignedFwManifest {
    static constexpr uint32_t MAGIC = 0x46575347u;  // "GSWF"
    uint32_t magic = MAGIC;
    uint32_t version = 2; // v2 = ECDSA P-256 + SHA-256
    char     driver_name[32]{};
    uint32_t payload_size = 0;
    uint8_t  payload_sha256[32]{};
    uint8_t  sig_r[32]{};
    uint8_t  sig_s[32]{};

    // Mensagem canonica assinada: driver_name(32) || payload_size_le(4) || payload_sha256(32) = 68 bytes.
    size_t signing_message(uint8_t out[68]) const {
        memcpy(out, driver_name, 32);
        out[32] = static_cast<uint8_t>(payload_size & 0xFF);
        out[33] = static_cast<uint8_t>((payload_size >> 8) & 0xFF);
        out[34] = static_cast<uint8_t>((payload_size >> 16) & 0xFF);
        out[35] = static_cast<uint8_t>((payload_size >> 24) & 0xFF);
        memcpy(out + 36, payload_sha256, 32);
        return 68;
    }
};

inline bool verify_signed_firmware(const SignedFwManifest& m,
                                   const uint8_t* payload, size_t payload_len,
                                   const uint8_t pubkey_p256[65]) {
    if (m.magic != SignedFwManifest::MAGIC || !payload || !pubkey_p256) return false;
    if (payload_len != m.payload_size || payload_len == 0) return false;
    uint8_t digest[32]{};
    crypto::Sha256::hash(payload, payload_len, digest);
    if (!crypto::ct_equal(digest, m.payload_sha256, 32)) return false;
    uint8_t msg[68]{};
    size_t mlen = m.signing_message(msg);
    uint8_t msg_hash[32]{};
    crypto::Sha256::hash(msg, mlen, msg_hash);
    crypto::Curve p256;
    if (!p256.p256()) return false;
    return crypto::ecdsa_verify(p256, pubkey_p256, 65, msg_hash, 32, m.sig_r, 32, m.sig_s, 32);
}

// ============================================================ 2. Crash Dumps em Disco
struct CrashDump {
    static constexpr uint32_t MAGIC = 0x504D4447u;  // "GDMP"
    uint32_t magic = MAGIC;
    uint16_t version = 1;
    uint16_t arch_id = 1;       // 1=x86_64, 2=arm64, 3=armv7, 4=riscv64
    uint64_t uptime_ms = 0;
    uint64_t ip = 0;            // RIP / ELR
    uint64_t sp = 0;            // RSP / SP
    uint64_t fault_addr = 0;    // CR2 / FAR
    uint64_t fault_code = 0;    // err / ESR
    uint64_t backtrace[8]{};
    uint8_t  bt_depth = 0;
    char     reason[64]{};
    char     os_version[16]{};
    uint32_t crc32c = 0;
};

inline uint32_t compute_dump_crc(const CrashDump& d) {
    // CRC-32C de tudo antes do campo crc32c
    size_t len = __builtin_offsetof(CrashDump, crc32c); // [T-23] exclui padding indefinido
    return crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&d), len, 0);
}

inline void finalize_crash_dump(CrashDump& d, const char* reason, uint64_t ip, uint64_t sp, uint64_t fault_addr, uint64_t code) {
    d.magic = CrashDump::MAGIC;
    d.version = 1;
    d.ip = ip;
    d.sp = sp;
    d.fault_addr = fault_addr;
    d.fault_code = code;
    kstd::strcpy_safe(d.reason, reason ? reason : "panic", sizeof(d.reason));
    kstd::strcpy_safe(d.os_version, GIRAOS_VERSAO, sizeof(d.os_version));
    d.crc32c = compute_dump_crc(d);
}

inline bool validate_crash_dump(const CrashDump& d) {
    if (d.magic != CrashDump::MAGIC || d.version != 1) return false;
    return compute_dump_crc(d) == d.crc32c;
}

// ============================================================ 3. Bit-Rot Scrubbing (CRC-32C HW)
struct ScrubStats {
    uint32_t blocks_checked = 0;
    uint32_t corrupted = 0;
    uint32_t repaired = 0;
    uint32_t unrecoverable = 0;
};

inline ScrubStats scrub_blocks(uint8_t* primary, const uint8_t* replica,
                               const uint32_t* expected_crcs,
                               size_t nblocks, size_t block_size) {
    ScrubStats st{};
    if (!primary || !expected_crcs || block_size == 0) return st;
    for (size_t i = 0; i < nblocks; ++i) {
        ++st.blocks_checked;
        uint8_t* blk = primary + i * block_size;
        uint32_t got = crc32hw::crc32c(blk, block_size, 0);
        if (got == expected_crcs[i]) continue;
        ++st.corrupted;
        if (replica) {
            const uint8_t* rblk = replica + i * block_size;
            if (crc32hw::crc32c(rblk, block_size, 0) == expected_crcs[i]) {
                memcpy(blk, rblk, block_size);
                ++st.repaired;
                continue;
            }
        }
        ++st.unrecoverable;
    }
    return st;
}

// ============================================================ 4. Modo Seguro Automatico
struct SafeModeGuard {
    static constexpr uint8_t THRESHOLD = 3;
    uint8_t strikes = 0;
    bool    safe_mode_active = false;

    // Chamado no inicio do boot (incrementa contador persistente antes de carregar drivers extras).
    bool begin_boot() {
        if (strikes < 255) ++strikes;
        safe_mode_active = (strikes >= THRESHOLD);
        return safe_mode_active;
    }
    // Chamado quando o desktop sobe saudavel e estavel.
    void confirm_healthy_boot() {
        strikes = 0;
        safe_mode_active = false;
    }
};

// ============================================================ 5. Limpeza Segura de RAM no Win+L
inline size_t wipe_sensitive_buffers(void* const* ptrs, const size_t* lens, size_t count) {
    size_t total = 0;
    if (!ptrs || !lens) return 0;
    for (size_t i = 0; i < count; ++i) {
        if (ptrs[i] && lens[i] > 0) {
            secure_zero(ptrs[i], lens[i]);
            total += lens[i];
        }
    }
    return total;
}

}  // namespace resilience
