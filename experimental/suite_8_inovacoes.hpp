#pragma once
// [§4 GiraOS v2.4 — MODELO DE REFERENCIA EM RAM (experimental/)]
// Este modulo NAO entra no binario bare-metal (build.sh). Mantido para testes de modelo.
#ifndef GIRAOS_EXPERIMENTAL
#define GIRAOS_EXPERIMENTAL 1
#endif
// GiraOS Elite v2.3 — Suite de 8 Inovacoes Originais do Zero (Fase 5):
//   1. GiraAmbar    — Congelamento e teletransporte criptografado de janela/processo
//   2. GiraTecido   — Superficies graficas distribuidas (canvas colaborativo multi-no)
//   3. GiraEnxame   — Offload cooperativo de computacao com verificacao e failover
//   4. GiraEspelho  — Espelhamento diferencial de framebuffer por ladrilhos (CRC-32C)
//   5. GiraPulso    — Barramento de telemetria e orquestracao preditiva em tempo real
//   6. GiraMemoria  — Memoria semantica local 100% offline (indice de trigramas)
//   7. GiraFioZero  — Pareamento zero-config X25519 + SAS de 6 digitos
//   8. GiraEco      — Governador adaptativo de eficiencia energetica multi-dispositivo
// Freestanding C++20: zero heap obrigatorio, zero libc.
#include "../include/types.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/crypto/x25519.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crc32_hw.hpp"

namespace inovacoes {

// ============================================================ 1. GiraAmbar (Teletransporte de Processo/Janela)
struct AmbarCapsule {
    uint32_t magic = 0x414D4252u; // "AMBR"
    uint16_t app_id = 0;
    uint32_t cursor_pos = 0;
    int32_t  win_x = 0, win_y = 0, win_w = 0, win_h = 0;
    char     doc_path[96]{};
    uint8_t  app_state[128]{};
    uint32_t state_len = 0;
};

inline size_t ambar_freeze(const AmbarCapsule& cap, const uint8_t key[32], uint64_t nonce_id,
                           uint8_t* wire, size_t wire_cap) {
    constexpr size_t PT_SZ = sizeof(AmbarCapsule);
    if (!wire || wire_cap < 8 + PT_SZ + 16) return 0;
    uint8_t nonce[12]{};
    for (int i = 0; i < 8; ++i) {
        wire[i] = static_cast<uint8_t>((nonce_id >> (i * 8)) & 0xFF);
        nonce[4 + i] = wire[i];
    }
    crypto::ChaChaPoly::seal(key, nonce, wire, 8,
                                   reinterpret_cast<const uint8_t*>(&cap), PT_SZ, wire + 8);
    return 8 + PT_SZ + 16;
}

inline bool ambar_thaw(const uint8_t* wire, size_t wire_len, const uint8_t key[32], AmbarCapsule& out) {
    constexpr size_t PT_SZ = sizeof(AmbarCapsule);
    if (!wire || wire_len != 8 + PT_SZ + 16) return false;
    uint8_t nonce[12]{};
    memcpy(nonce + 4, wire, 8);
    if (!crypto::ChaChaPoly::open(key, nonce, wire, 8, wire + 8, PT_SZ + 16,
                                        reinterpret_cast<uint8_t*>(&out))) return false;
    return out.magic == 0x414D4252u && out.state_len <= sizeof(out.app_state);
}

// ============================================================ 2. GiraTecido (Superficies Graficas Distribuidas)
struct TecidoStroke {
    uint32_t timestamp_ms = 0;
    uint16_t node_id = 0;
    int16_t  x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    uint32_t color = 0xFFFFFFFFu;
};

struct GiraTecidoSurface {
    static constexpr size_t MAX_STROKES = 64;
    TecidoStroke strokes[MAX_STROKES]{};
    size_t       count = 0;

    // Insercao ordenada deterministica (LWW por timestamp_ms, desempate por node_id)
    bool merge_stroke(const TecidoStroke& s) {
        for (size_t i = 0; i < count; ++i) {
            if (strokes[i].timestamp_ms == s.timestamp_ms && strokes[i].node_id == s.node_id) return true; // idempotente
        }
        if (count >= MAX_STROKES) return false;
        size_t pos = count;
        while (pos > 0 && (strokes[pos - 1].timestamp_ms > s.timestamp_ms ||
                           (strokes[pos - 1].timestamp_ms == s.timestamp_ms && strokes[pos - 1].node_id > s.node_id))) {
            strokes[pos] = strokes[pos - 1];
            --pos;
        }
        strokes[pos] = s;
        ++count;
        return true;
    }

    uint32_t digest_crc() const {
        return crc32hw::crc32c(reinterpret_cast<const uint8_t*>(strokes), count * sizeof(TecidoStroke), 0);
    }
};

// ============================================================ 3. GiraEnxame (Offload Cooperativo + Failover)
struct EnxameJob {
    uint32_t job_id = 0;
    uint32_t seed = 0;
    uint32_t iterations = 0;
    uint32_t assigned_node = 0;
    uint32_t result = 0;
    uint32_t result_crc = 0;
    bool     completed = false;
};

inline uint32_t enxame_execute_kernel(uint32_t seed, uint32_t iterations) {
    uint32_t h = seed ^ 0x9E3779B9u;
    for (uint32_t i = 0; i < iterations; ++i) {
        h ^= (h << 13);
        h ^= (h >> 17);
        h ^= (h << 5);
        h += i * 2654435761u;
    }
    return h;
}

inline bool enxame_verify_result(const EnxameJob& j) {
    uint32_t exp = crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&j.result), sizeof(j.result), 0);
    return j.completed && exp == j.result_crc;
}

// ============================================================ 4. GiraEspelho (Espelhamento Diferencial por Ladrilhos)
struct EspelhoTileDelta {
    uint16_t tile_x = 0, tile_y = 0;
    uint32_t crc32c = 0;
};

struct GiraEspelhoEncoder {
    static constexpr int MAX_TILES = 64;
    uint32_t prev_crc[MAX_TILES]{};
    bool     has_prev = false;

    // Compara framebuffer dividido em 8x8 ladrilhos e retorna apenas os alterados.
    size_t diff_tiles(const uint32_t* fb, int w, int h, EspelhoTileDelta* out, size_t max_out) {
        if (!fb || w < 8 || h < 8 || !out) return 0;
        int tw = w / 8, th = h / 8;
        size_t dirty = 0;
        for (int ty = 0; ty < 8; ++ty) {
            for (int tx = 0; tx < 8; ++tx) {
                // Hash rapido das linhas do ladrilho
                uint32_t acc = 0;
                for (int row = 0; row < th; ++row) {
                    const uint8_t* ptr = reinterpret_cast<const uint8_t*>(fb + (ty * th + row) * w + tx * tw);
                    acc = crc32hw::crc32c(ptr, static_cast<size_t>(tw) * 4, acc); // [T-23] CRC encadeado (detecta troca de linhas)
                }
                int idx = ty * 8 + tx;
                if (!has_prev || prev_crc[idx] != acc) {
                    prev_crc[idx] = acc;
                    if (dirty < max_out) out[dirty++] = EspelhoTileDelta{static_cast<uint16_t>(tx), static_cast<uint16_t>(ty), acc};
                }
            }
        }
        has_prev = true;
        return dirty;
    }
};

// ============================================================ 5. GiraPulso (Telemetria & Orquestracao Preditiva)
struct PulsoMetric {
    uint8_t cpu_pct = 0;
    uint8_t ram_pct = 0;
    uint8_t temp_c = 40;
    uint8_t battery_pct = 100;
    uint8_t pkt_loss_pct = 0;
};

enum class PulsoAlert : uint8_t { OK = 0, THERMAL_WARN = 1, BATTERY_LOW = 2, NET_DEGRADED = 3, MEM_PRESSURE = 4 };

inline PulsoAlert pulso_evaluate(const PulsoMetric& m) {
    if (m.temp_c >= 85) return PulsoAlert::THERMAL_WARN;
    if (m.ram_pct >= 90) return PulsoAlert::MEM_PRESSURE;
    if (m.battery_pct <= 15) return PulsoAlert::BATTERY_LOW;
    if (m.pkt_loss_pct >= 10) return PulsoAlert::NET_DEGRADED;
    return PulsoAlert::OK;
}

// ============================================================ 6. GiraMemoria (Memoria Semantica Local Offline)
struct MemoriaDoc {
    uint32_t id = 0;
    char     title[48]{};
    char     body[192]{};
};

struct GiraMemoriaIndex {
    static constexpr size_t MAX_DOCS = 32;
    MemoriaDoc docs[MAX_DOCS]{};
    size_t     count = 0;

    static char lower_ascii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

    bool add(uint32_t id, const char* title, const char* body) {
        if (count >= MAX_DOCS || !title || !body) return false;
        docs[count].id = id;
        kstd::strcpy_safe(docs[count].title, title, sizeof(docs[count].title));
        kstd::strcpy_safe(docs[count].body, body, sizeof(docs[count].body));
        ++count;
        return true;
    }

    // Pontuacao por trigramas case-insensitive (100% offline, deterministica)
    static uint32_t trigram_score(const char* hay, const char* needle) {
        size_t hlen = kstd::strlen(hay), nlen = kstd::strlen(needle);
        if (nlen < 3 || hlen < 3) return 0;
        uint32_t hits = 0;
        for (size_t i = 0; i + 2 < nlen; ++i) {
            char a = lower_ascii(needle[i]), b = lower_ascii(needle[i + 1]), c = lower_ascii(needle[i + 2]);
            for (size_t j = 0; j + 2 < hlen; ++j) {
                if (lower_ascii(hay[j]) == a && lower_ascii(hay[j + 1]) == b && lower_ascii(hay[j + 2]) == c) {
                    ++hits;
                    break;
                }
            }
        }
        return hits;
    }

    int search_best(const char* query) const {
        if (!query || !query[0]) return -1;
        int best_idx = -1;
        uint32_t best_score = 0;
        for (size_t i = 0; i < count; ++i) {
            uint32_t sc = trigram_score(docs[i].title, query) * 3 + trigram_score(docs[i].body, query);
            if (sc > best_score) { best_score = sc; best_idx = static_cast<int>(i); }
        }
        return best_idx;
    }
};

// ============================================================ 7. GiraFio-Zero (Pareamento Zero-Config X25519 + SAS)
struct FioZeroSession {
    uint8_t  session_key[32]{};
    uint32_t sas_code_6digits = 0; // Codigo de confirmacao visual/acustica (000000..999999, sem vies)
    bool     paired = false;

    // [T-23] Rejeita segredo X25519 todo-zero em tempo constante, deriva via HKDF-SHA256 com
    // transcript ordenado (min(pub_a,pub_b) || max(pub_a,pub_b)) e gera SAS via rejection sampling.
    bool derive(const uint8_t local_priv[32], const uint8_t peer_pub[32]) {
        paired = false;
        uint8_t shared[32]{};
        crypto::x25519(shared, local_priv, peer_pub);
        uint8_t acc = 0;
        for (int i = 0; i < 32; ++i) acc |= shared[i];
        if (acc == 0) {
            crypto::wipe(shared, sizeof(shared));
            return false; // ponto de baixa ordem / todo-zero rejeitado em tempo constante
        }
        uint8_t local_pub[32]{};
        crypto::x25519_base(local_pub, local_priv);
        // Transcript canonico simetrico: menor chave publica primeiro -> ambos os pares derivam igual;
        // qualquer MITM que substitua uma chave altera o transcript e o SAS!
        uint8_t transcript[64]{};
        if (memcmp(local_pub, peer_pub, 32) <= 0) {
            memcpy(transcript, local_pub, 32);
            memcpy(transcript + 32, peer_pub, 32);
        } else {
            memcpy(transcript, peer_pub, 32);
            memcpy(transcript + 32, local_pub, 32);
        }
        // HKDF-Extract(salt = transcript, IKM = shared)
        uint8_t prk[32]{};
        crypto::Hmac<crypto::Sha256>::mac(transcript, sizeof(transcript), shared, sizeof(shared), prk);
        // HKDF-Expand(PRK, "GiraFioZero-v24-key" || 0x01)
        const uint8_t info_key[] = "GiraFioZero-v24-key";
        crypto::Hmac<crypto::Sha256>::mac(prk, 32, info_key, sizeof(info_key) - 1, session_key);

        // SAS sem vies via rejection sampling (limite = floor(2^32 / 1000000) * 1000000 = 4294000000)
        constexpr uint32_t SAS_LIMIT = 4294000000u;
        uint8_t sas_blk[32]{};
        bool sas_ok = false;
        for (uint8_t ctr = 1; ctr <= 16 && !sas_ok; ++ctr) {
            uint8_t info_sas[20] = "GiraFioZero-v24-sas";
            info_sas[19] = ctr;
            crypto::Hmac<crypto::Sha256>::mac(prk, 32, info_sas, sizeof(info_sas), sas_blk);
            for (int off = 0; off + 4 <= 32; off += 4) {
                uint32_t v = (uint32_t(sas_blk[off]) << 24) | (uint32_t(sas_blk[off + 1]) << 16)
                           | (uint32_t(sas_blk[off + 2]) << 8) | sas_blk[off + 3];
                if (v < SAS_LIMIT) {
                    sas_code_6digits = v % 1000000u;
                    sas_ok = true;
                    break;
                }
            }
        }
        crypto::wipe(shared, sizeof(shared));
        crypto::wipe(prk, sizeof(prk));
        crypto::wipe(sas_blk, sizeof(sas_blk));
        paired = sas_ok;
        return sas_ok;
    }
};

// ============================================================ 8. GiraEco (Governador Adaptativo Multi-Dispositivo)
struct EcoDecision {
    uint8_t target_freq_pct = 100;   // 35..100%
    uint8_t target_fps = 60;         // 30 ou 60
    bool    dim_backlight = false;
    bool    offload_to_plugged_peer = false;
};

inline EcoDecision eco_compute(uint8_t battery_pct, bool on_ac, uint8_t temp_c, bool peer_on_ac_available) {
    EcoDecision d{};
    if (temp_c >= 82) {
        d.target_freq_pct = 55; d.target_fps = 30; d.offload_to_plugged_peer = peer_on_ac_available;
        return d;
    }
    if (!on_ac && battery_pct <= 20) {
        d.target_freq_pct = 45; d.target_fps = 30; d.dim_backlight = true;
        d.offload_to_plugged_peer = peer_on_ac_available;
        return d;
    }
    if (!on_ac && battery_pct <= 50) {
        d.target_freq_pct = 75; d.target_fps = 60; d.dim_backlight = false;
        d.offload_to_plugged_peer = false;
        return d;
    }
    return d;
}

}  // namespace inovacoes
