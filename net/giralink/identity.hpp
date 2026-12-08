#pragma once
// GiraLink L1 — identidade do aparelho (passo 2).
//
//   device_key  : segredo de 32 B gerado no 1o boot. Guardado na FAT, fora
//                 do slot de boot, e NUNCA transmitido nem escrito no repo
//                 (PROTOCOL.md 2.1, mailbox.md 4.1). Em claro no arquivo de
//                 identidade — ver R6 abaixo.
//   priv/pub    : par X25519 estatico do aparelho. A publica vai para
//                 device.json (repo); a privada fica SELADA em disco.
//   codigo      : 6 digitos, vale uma vez, expira em 10 min. So existe na
//                 tela e na memoria — nunca em arquivo, nunca em log.
//   session_key : 32 B, gerada no pareamento, vale 8 h, SELADA em disco.
//
// R6 (decisao documentada): sem TPM, nao ha raiz de confianca fora da FAT
// para selar a propria device_key — qualquer chave que a selasse estaria
// na mesma FAT. Por isso a device_key fica em claro no arquivo local (o
// que a especificacao ja preve: "guardado na particao FAT") e a selagem
// protege priv/session_key/PAT: um vazamento de um blob isolado (backup,
// repo por engano) nao revela o segredo sem a device_key. Um atacante com
// leitura TOTAL da FAT tem acesso total — igual ao proprio SO. A seguranca
// do canal nao depende disso: jobs exigem session_key (8 h) + codigo
// fora de banda, e nada disso vai ao repo em claro. Segredos nunca em log.
#include "../../include/types.hpp"
#include "../../kernel/crypto/sha2.hpp"
#include "../../kernel/crypto/x25519.hpp"
#include "../../kernel/data_at_rest.hpp"
#include "sealed.hpp"

namespace giralink {

inline constexpr uint64_t PAIRING_CODE_TTL_MS = 10ULL * 60 * 1000;       // 10 min
inline constexpr uint64_t SESSION_TTL_MS = 8ULL * 60 * 60 * 1000;        // 8 h
inline constexpr char IDENTITY_AAD[] = "gira-link/identity/v1";

struct Identity {
    char     device_id[33] = "";
    uint8_t  device_key[32]{};
    uint8_t  priv[32]{};
    uint8_t  pub[32]{};
    uint32_t pairing_code = 0;        // 000000 e valido; "sem codigo" = code_expires_ms == 0
    uint64_t code_expires_ms = 0;
    uint8_t  session_key[32]{};
    uint64_t session_expires_ms = 0;
    bool     paired = false;
    bool     has_session = false;
};

// Vault key (32 B) derivada da device_key via HKDF-SHA256. Sela priv,
// session_key e PAT. A device_key em si NAO e selada (ver R6 acima).
inline void vault_key_from(const uint8_t device_key[32], uint8_t out[32]) {
    uint8_t prk[32]{};
    static constexpr char SALT[] = "gira-link/vault-salt/v1";
    static constexpr char INFO[] = "gira-link/vault-key/v1";
    crypto::hkdf_extract<crypto::Sha256>(SALT, sizeof(SALT) - 1, device_key, 32, prk);
    crypto::hkdf_expand<crypto::Sha256>(prk, 32, INFO, sizeof(INFO) - 1, out, 32);
    crypto::wipe(prk, sizeof(prk));
}

// Gera device_key + par X25519. Falha se a entropia falhar (nunca gera
// identidade com entropia fraca — o chamador de producao usa
// crypto::rng().fill_long_term_key, que recusa entropia WEAK/NONE).
inline bool identity_generate(EntropyFill fill, const char* device_id, Identity& id) {
    if (!fill || !device_id || !device_id[0]) return false;
    Identity tmp{};
    kstd::strcpy_safe(tmp.device_id, device_id, sizeof(tmp.device_id));
    if (!fill(tmp.device_key, sizeof(tmp.device_key))) return false;
    if (!fill(tmp.priv, sizeof(tmp.priv))) {
        crypto::wipe(tmp.device_key, sizeof(tmp.device_key));
        return false;
    }
    crypto::x25519_base(tmp.pub, tmp.priv);
    id = tmp;
    crypto::wipe(&tmp, sizeof(tmp));
    return true;
}

// Novo codigo de 6 digitos (0..999999, amostragem por rejeicao para nao
// viciar o ultimo digito). Expira em 10 min a partir de now_ms.
inline bool identity_new_code(EntropyFill fill, uint64_t now_ms, Identity& id) {
    if (!fill) return false;
    for (int attempt = 0; attempt < 8; ++attempt) {
        uint8_t b[4]{};
        if (!fill(b, sizeof(b))) return false;
        uint32_t v = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
                     (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
        crypto::wipe(b, sizeof(b));
        if (v < 4294000000u) {  // maior multiplo de 1e6 abaixo de 2^32
            id.pairing_code = v % 1000000u;
            id.code_expires_ms = now_ms + PAIRING_CODE_TTL_MS;
            return true;
        }
    }
    return false;
}

inline bool identity_code_valid(const Identity& id, uint64_t now_ms) {
    // 000000 e um codigo valido; "sem codigo" e code_expires_ms == 0.
    return id.code_expires_ms != 0 && now_ms < id.code_expires_ms;
}
inline bool identity_code_matches(const Identity& id, uint32_t code, uint64_t now_ms) {
    if (!identity_code_valid(id, now_ms)) return false;
    return crypto::ct_equal(&id.pairing_code, &code, sizeof(uint32_t));
}

// "482913" (6 digitos, zero a esquerda) ou "482 913" (com espaco, p/ tela).
inline void format_code(uint32_t code, char out[8], bool spaced) {
    char d[7];
    for (int i = 5; i >= 0; --i) { d[i] = static_cast<char>('0' + (code % 10)); code /= 10; }
    d[6] = 0;
    if (!spaced) {
        for (int i = 0; i < 7; ++i) out[i] = d[i];
        return;
    }
    out[0] = d[0]; out[1] = d[1]; out[2] = d[2]; out[3] = ' ';
    out[4] = d[3]; out[5] = d[4]; out[6] = d[5]; out[7] = 0;
}

// ---------------------------------------------------------------- disco
// Layout persistido (tamanho fixo, sem ponteiros). A device_key vai em
// claro (R6); priv e session_key vao seladas (SealedKeyBlob, ChaChaPoly).
struct IdentityDisk {
    static constexpr uint32_t MAGIC = 0x44494C47u;  // "GLID"
    uint32_t magic = MAGIC;
    uint32_t version = 1;
    char     device_id[32]{};
    uint8_t  pub[32]{};
    uint8_t  device_key[32]{};
    data_at_rest::SealedKeyBlob sealed_priv{};
    data_at_rest::SealedKeyBlob sealed_session{};
    uint64_t session_expires_ms = 0;
    uint8_t  has_session = 0;
    uint8_t  reserved[7]{};
};

inline bool identity_save(const Identity& id, EntropyFill fill, IdentityDisk& disk) {
    if (!fill) return false;
    disk = IdentityDisk{};
    kstd::strcpy_safe(disk.device_id, id.device_id, sizeof(disk.device_id));
    memcpy(disk.pub, id.pub, 32);
    memcpy(disk.device_key, id.device_key, 32);
    uint8_t vault[32]{};
    vault_key_from(id.device_key, vault);
    uint8_t nonce[12]{};
    bool ok = fill(nonce, sizeof(nonce));
    if (ok) ok = data_at_rest::seal_key_aead(vault, nonce, id.priv, 32,
                                             reinterpret_cast<const uint8_t*>(IDENTITY_AAD),
                                             sizeof(IDENTITY_AAD) - 1, disk.sealed_priv);
    if (ok && id.has_session) {
        if (!fill(nonce, sizeof(nonce))) ok = false;
        else ok = data_at_rest::seal_key_aead(vault, nonce, id.session_key, 32,
                                              reinterpret_cast<const uint8_t*>(IDENTITY_AAD),
                                              sizeof(IDENTITY_AAD) - 1, disk.sealed_session);
    }
    crypto::wipe(vault, sizeof(vault));
    crypto::wipe(nonce, sizeof(nonce));
    if (!ok) {
        crypto::wipe(&disk, sizeof(disk));
        return false;
    }
    disk.session_expires_ms = id.session_expires_ms;
    disk.has_session = id.has_session ? 1 : 0;
    return true;
}

inline bool identity_load(const IdentityDisk& disk, Identity& id) {
    if (disk.magic != IdentityDisk::MAGIC || disk.version != 1 || !disk.device_id[0]) return false;
    Identity tmp{};
    kstd::strcpy_safe(tmp.device_id, disk.device_id, sizeof(tmp.device_id));
    memcpy(tmp.pub, disk.pub, 32);
    memcpy(tmp.device_key, disk.device_key, 32);
    uint8_t vault[32]{};
    vault_key_from(tmp.device_key, vault);
    uint8_t priv[32]{};
    bool ok = data_at_rest::unseal_key_aead(vault, disk.sealed_priv,
                                            reinterpret_cast<const uint8_t*>(IDENTITY_AAD),
                                            sizeof(IDENTITY_AAD) - 1, priv, sizeof(priv));
    if (ok) {
        uint8_t expect_pub[32]{};
        crypto::x25519_base(expect_pub, priv);
        ok = crypto::ct_equal(expect_pub, tmp.pub, 32);  // privada bate com a publica?
        crypto::wipe(expect_pub, sizeof(expect_pub));
    }
    if (ok) {
        memcpy(tmp.priv, priv, 32);
        // F9 (DECISAO REGISTRADA, L1-CORRECOES): a sessao NAO sobrevive a
        // reboot. PROTOCOL.md §7 e mailbox.md §7 dizem "Recuperacao de
        // sessao apos reboot: nao existe — e novo pareamento"; a L1
        // original restaurava a sessao selada do disco (e o teste do passo
        // 2 exigia isso). A especificacao vence: o load descarta a sessao
        // persistida (session_key zerada, has_session=false, paired=false)
        // e o agente volta a UNPAIRED com codigo novo. O blob selado da
        // sessao continua sendo gravado por identity_save (uso dentro do
        // mesmo boot), mas nunca e restaurado aqui.
        (void)disk;
        tmp.has_session = false;
        tmp.paired = false;
        tmp.session_expires_ms = 0;
    }
    crypto::wipe(vault, sizeof(vault));
    crypto::wipe(priv, sizeof(priv));
    if (!ok) {
        crypto::wipe(&tmp, sizeof(tmp));
        return false;
    }
    id = tmp;
    crypto::wipe(&tmp, sizeof(tmp));
    return true;
}

// Apaga a sessao da memoria (expiracao / kill switch). Nunca so zerar o flag.
inline void identity_clear_session(Identity& id) {
    crypto::wipe(id.session_key, sizeof(id.session_key));
    id.session_expires_ms = 0;
    id.has_session = false;
    id.paired = false;
}

inline bool identity_session_valid(const Identity& id, uint64_t now_ms) {
    return id.has_session && id.paired && now_ms < id.session_expires_ms;
}

} // namespace giralink
