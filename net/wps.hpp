#pragma once
// GiraOS Elite — WPS (Wi-Fi Simple Config 2.0), LADO ENROLLEE, modulo puro (fase N3, Wi-Fi).
//
// ESCOPO: codificacao TLV WSC, primitivas do registro WPS (DH grupo 5, KDF, PSK parcial,
// E-Hash/R-Hash, KWA, Authenticator, Encrypted Settings) e a maquina de estados do enrollee
// para o fluxo PIN (M1..M8) e o fluxo PBC (Device Password ID 4, sem hashes), mais DONE.
// NAO inclui: EAP/EAPOL (o chamador transporta os corpos WSC), associacao 802.11, o lado
// Registrar, nem persistencia de credenciais. O chamador entrega os bytes de cada mensagem.
//
// REAL (testado em host por tests/wps_test.cpp):
//   checksum do PIN; DH grupo 5 (RFC 3526); DHKey, KDK e KDF; PSK parcial; E-Hash/R-Hash;
//   KWA; Authenticator; Encrypted Settings (AES-128-CBC + PKCS#5); fluxo do enrollee.
//   A verificacao e de CONSISTENCIA INTERNA (um Registrar simulado no teste usa estas mesmas
//   primitivas) e de CRUZAMENTO COM PYTHON (hashlib/hmac/pow) e com FIPS-197 e NIST SP 800-38A.
// SIMULADO: o Registrar, que existe apenas no teste. O RNG e injetado pelo chamador.
// PENDENTE HARDWARE / NAO VALIDADO: interoperabilidade com qualquer AP ou roteador real.
//   Nao ha vetor oficial do WSC aqui. Os fatos foram conferidos contra o codigo de referencia
//   do hostap (BSD, lido, nao copiado) e contra o RFC 3526.
// NAO CONFIRMADO / NAO IMPLEMENTADO:
//   - E-Bootstrap e R-Bootstrap: nao implementados. Os codigos de atributo nao aparecem no
//     wps_defs.h do hostap, e nao vou inventar codigos.
//   - M1 emite um subconjunto dos campos que o hostap emite (wps_enrollee.c, build_m1): NAO
//     emite Connection Type Flags, Manufacturer, Model Name, Model Number, Serial Number,
//     Primary Device Type, Device Name, RF Bands, Association State, Configuration Error,
//     OS Version, nem as extensoes WFA/vendor (Version2 etc.). Um registrar real pode recusar M1.
//   - PBC: sem E-Hash/R-Hash. A troca de R-SNonce/E-SNonce em M4..M7 foi mantida sem
//     verificacao. O formato de M3..M7 em PBC NAO foi confirmado no hostap lido (o build_m3
//     dele exige senha).
//   - Chave privada DH de 192 bytes aleatorios, como o hostap (dh_init usa prime_len).
// RISCO CONHECIDO (declarado, NAO mitigado):
//   - Mont::pow de kernel/crypto/bignum.hpp NAO e tempo constante (ramos sobre os bits do
//     expoente). O expoente DH privado e segredo. Um atacante com medicao de tempo local pode
//     obter vazamento parcial. Corrigir exige aritmetica de tempo constante, fora desta
//     entrega (kernel/crypto esta fora de escopo).
// SEGREDOS: PIN, chave privada DH, segredos E-S, PSK, AuthKey, KeyWrapKey e EMSK sao apagados
//   com crypto::secure_zero em reset(), ao falhar e ao concluir. Nenhuma mensagem de erro
//   contem material secreto.
//
// FONTES (fatos; codigo autoral): RFC 3526 §2 (primo do grupo 5 e g=2); hostap
//   src/wps/wps_defs.h (codigos de atributos e tipos de mensagem, Device Password ID, enums de
//   Request/Response Type, valores de Auth/Encr); src/wps/wps_common.c (KDF com rotulo
//   "Wi-Fi Easy and Secure Key Derivation", PSK parcial, PKCS#5); src/wps/wps_enrollee.c
//   (E-Hash1/2, R-Hash1, ordem de concatenacao); src/wps/wps_attr_build.c (KWA, Authenticator
//   truncado em 8 bytes, Encrypted Settings = IV || AES-CBC); src/wps/wps_registrar.c (M2, M4,
//   M6, M8); src/crypto/dh_groups.c (tabela do grupo 5). Referencia de fatos: w1.fi/hostap.
//
// DEPENDENCIAS (somente o que o projeto ja tem): kernel/crypto/bignum.hpp (Mont, pow),
//   sha2.hpp (SHA-256, HMAC, ct_equal, secure_zero), aes.hpp (bloco AES), aes_cbc.hpp
//   (decifragem CBC + unpad PKCS#7). Nao usa kernel/crypto/random.hpp (depende de hal::entropy):
//   o RNG entra por set_rng().
//
// LIMITES: mensagens WSC de ate kMaxMsg (1024) bytes; Encrypted Settings de ate 1024 bytes.
// Freestanding: sem <cstring>, sem excecoes, sem RTTI, sem new/delete.

#include "../include/types.hpp"
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/aes_cbc.hpp"
#include "../kernel/crypto/bignum.hpp"
#include "../kernel/crypto/sha2.hpp"

namespace wps {

// ---------------------------------------------------------------- limites e tamanhos
constexpr size_t kDhLen = 192;        // grupo 5: 1536 bits
constexpr size_t kNonceLen = 16;      // Enrollee/Registrar Nonce
constexpr size_t kSecretLen = 16;     // E-S1, E-S2, R-S1, R-S2
constexpr size_t kMacLen = 6;
constexpr size_t kUuidLen = 16;
constexpr size_t kPskLen = 16;        // PSK1/PSK2 (truncado em 128 bits)
constexpr size_t kAuthKeyLen = 32;
constexpr size_t kKwkLen = 16;        // KeyWrapKey (AES-128)
constexpr size_t kEmskLen = 32;
constexpr size_t kHashLen = 32;       // E-Hash/R-Hash: HMAC-SHA256 completo
constexpr size_t kAuthLen = 8;        // Authenticator: 64 bits
constexpr size_t kKwaLen = 8;         // Key Wrap Auth: 64 bits
constexpr size_t kMaxMsg = 1024;      // fronteira: corpo WSC maior e recusado
constexpr size_t kMaxSsid = 32;
constexpr size_t kMaxNetKey = 64;

// ---------------------------------------------------------------- erros, estados e busca
enum class Err : uint8_t {
    None,
    BadArgs,
    BadPin,                 // checksum do PIN invalido ou formato errado
    Rng,                    // RNG nao configurado ou falhou
    BadMessage,             // TLV malformado, duplicado ou faltando atributo obrigatorio
    BadVersion,
    UnexpectedMsg,          // tipo de mensagem fora de ordem
    RegistrarRejected,      // Registrar enviou M2D (rejeicao)
    Nacked,                 // Registrar enviou WSC_NACK
    NonceMismatch,          // Enrollee Nonce ecoado nao confere
    BadPublicKey,           // chave publica do Registrar fora da faixa
    DhFailure,
    AuthenticatorMismatch,  // Authenticator nao confere com AuthKey
    SettingsMalformed,      // Encrypted Settings com tamanho/padding invalido
    KeyWrapAuth,            // KWA nao confere (inclui cifra adulterada, quase sempre)
    HashMismatch,           // E-Hash/R-Hash nao confere (PIN errado)
    BadCredential,
    OutputTooSmall,
};

enum class State : uint8_t { Idle, WaitM2, WaitM4, WaitM6, WaitM8, Done, Failed };

enum class Find : uint8_t { Found, Missing, Bad };

// Atributos WSC (codigos de wps_defs.h do hostap, conferidos).
namespace attr {
constexpr uint16_t AP_CHANNEL = 0x1001;      // (nao usado)
constexpr uint16_t AUTH_TYPE = 0x1003;
constexpr uint16_t AUTH_TYPE_FLAGS = 0x1004;
constexpr uint16_t AUTHENTICATOR = 0x1005;
constexpr uint16_t CONFIG_METHODS = 0x1008;
constexpr uint16_t CREDENTIAL = 0x100E;
constexpr uint16_t ENCR_TYPE = 0x100F;
constexpr uint16_t ENCR_TYPE_FLAGS = 0x1010;
constexpr uint16_t DEV_PASSWORD_ID = 0x1012;
constexpr uint16_t E_HASH1 = 0x1014;
constexpr uint16_t E_HASH2 = 0x1015;
constexpr uint16_t E_SNONCE1 = 0x1016;
constexpr uint16_t E_SNONCE2 = 0x1017;
constexpr uint16_t ENCR_SETTINGS = 0x1018;
constexpr uint16_t ENROLLEE_NONCE = 0x101A;
constexpr uint16_t KEY_WRAP_AUTH = 0x101E;
constexpr uint16_t MAC_ADDR = 0x1020;
constexpr uint16_t MSG_TYPE = 0x1022;
constexpr uint16_t NETWORK_INDEX = 0x1026;
constexpr uint16_t NETWORK_KEY = 0x1027;
constexpr uint16_t PUBLIC_KEY = 0x1032;
constexpr uint16_t REGISTRAR_NONCE = 0x1039;
constexpr uint16_t REQUEST_TYPE = 0x103A;
constexpr uint16_t RESPONSE_TYPE = 0x103B;
constexpr uint16_t R_HASH1 = 0x103D;
constexpr uint16_t R_HASH2 = 0x103E;
constexpr uint16_t R_SNONCE1 = 0x103F;
constexpr uint16_t R_SNONCE2 = 0x1040;
constexpr uint16_t WPS_STATE = 0x1044;
constexpr uint16_t SSID = 0x1045;
constexpr uint16_t UUID_E = 0x1047;
constexpr uint16_t UUID_R = 0x1048;
constexpr uint16_t VERSION = 0x104A;
}  // namespace attr

// Tipos de mensagem WSC (wps_defs.h do hostap).
namespace mt {
constexpr uint8_t M1 = 0x04;
constexpr uint8_t M2 = 0x05;
constexpr uint8_t M2D = 0x06;
constexpr uint8_t M3 = 0x07;
constexpr uint8_t M4 = 0x08;
constexpr uint8_t M5 = 0x09;
constexpr uint8_t M6 = 0x0A;
constexpr uint8_t M7 = 0x0B;
constexpr uint8_t M8 = 0x0C;
constexpr uint8_t ACK = 0x0D;
constexpr uint8_t NACK = 0x0E;
constexpr uint8_t DONE = 0x0F;
}  // namespace mt

// ---------------------------------------------------------------- TLV (big-endian)
inline uint16_t get_u16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

// Localiza o atributo 'type' no corpo. Found = exatamente um, bem formado.
// Duplicado ou TLV truncado devolve Bad (WSC nao define ambiguidade: recusar).
inline Find tlv_find(const uint8_t* b, size_t n, uint16_t type, const uint8_t*& val, size_t& len) {
    Find res = Find::Missing;
    size_t pos = 0;
    while (pos < n) {
        if (n - pos < 4) return Find::Bad;
        uint16_t t = get_u16(b + pos);
        size_t l = get_u16(b + pos + 2);
        if (l > n - pos - 4) return Find::Bad;
        if (t == type) {
            if (res == Find::Found) return Find::Bad;
            res = Find::Found;
            val = b + pos + 4;
            len = l;
        }
        pos += 4 + l;
    }
    return res;
}

// Corpo inteiro e uma sequencia TLV bem formada?
inline bool tlv_wellformed(const uint8_t* b, size_t n) {
    if (!b && n) return false;
    size_t pos = 0;
    while (pos < n) {
        if (n - pos < 4) return false;
        size_t l = get_u16(b + pos + 2);
        if (l > n - pos - 4) return false;
        pos += 4 + l;
    }
    return true;
}

// Atributo presente, unico e com tamanho esperado.
inline bool need_attr(const uint8_t* b, size_t n, uint16_t t, size_t len, const uint8_t*& v) {
    size_t l = 0;
    return tlv_find(b, n, t, v, l) == Find::Found && l == len;
}

// Escritor de TLV em buffer fixo. Overflow marca ok() = false; nunca escreve fora de cap.
class Writer {
public:
    Writer(uint8_t* buf, size_t cap) : buf_(buf), cap_(cap) {}

    void put(uint16_t type, const void* v, size_t n) {
        if (!ok_ || n > 0xFFFF || (n && !v) || len_ + 4 + n > cap_) { ok_ = false; return; }
        buf_[len_++] = static_cast<uint8_t>(type >> 8);
        buf_[len_++] = static_cast<uint8_t>(type);
        buf_[len_++] = static_cast<uint8_t>(n >> 8);
        buf_[len_++] = static_cast<uint8_t>(n);
        if (n) memcpy(buf_ + len_, v, n);
        len_ += n;
    }
    void put_u8(uint16_t type, uint8_t v) { put(type, &v, 1); }
    void put_u16(uint16_t type, uint16_t v) {
        uint8_t b[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)};
        put(type, b, 2);
    }
    // Acrescenta bytes ja formados (TLVs prontos).
    void raw(const void* v, size_t n) {
        if (!ok_ || (n && !v) || len_ + n > cap_) { ok_ = false; return; }
        if (n) memcpy(buf_ + len_, v, n);
        len_ += n;
    }
    size_t size() const { return len_; }
    bool ok() const { return ok_; }
    const uint8_t* data() const { return buf_; }

private:
    uint8_t* buf_;
    size_t cap_;
    size_t len_ = 0;
    bool ok_ = true;
};

// ---------------------------------------------------------------- PIN (WSC)
// Checksum sobre os 7 primeiros digitos: pesos 3,1,3,1,3,1,3 (da esquerda para a direita).
inline int checksum7(const char* p) {
    unsigned acc = 0;
    for (int i = 0; i < 7; ++i) {
        unsigned d = static_cast<unsigned>(p[i] - '0');
        acc += (i % 2 == 0) ? 3u * d : d;
    }
    return static_cast<int>((10u - acc % 10u) % 10u);
}

// Digito verificador de um PIN de 7 digitos (sem o oitavo). -1 se o formato estiver errado.
// Os digitos sao lidos ANTES do terminador: '\0' nao e digito, entao uma string curta
// reprova sem ler alem do fim (ASan pegou a ordem invertida).
inline int pin_checksum(const char* pin7) {
    if (!pin7) return -1;
    for (int i = 0; i < 7; ++i) if (pin7[i] < '0' || pin7[i] > '9') return -1;
    if (pin7[7] != '\0') return -1;
    return checksum7(pin7);
}

// PIN de 8 digitos com digito verificador valido.
inline bool pin_valid(const char* pin8) {
    if (!pin8) return false;
    for (int i = 0; i < 8; ++i) if (pin8[i] < '0' || pin8[i] > '9') return false;
    if (pin8[8] != '\0') return false;
    return checksum7(pin8) == pin8[7] - '0';
}

// ---------------------------------------------------------------- DH grupo 5 (RFC 3526 §2)
// Primo p = 2^1536 - 2^1472 - 1 + 2^64 * ( floor(2^1406 * pi) + 741804 ), em 48 palavras de
// 32 bits, big-endian (como no RFC). Conferido em Python: formula == hex do RFC == tabela do
// hostap; primo (Miller-Rabin); p-1 = 2*q com q primo; ordem de 2 = q.
constexpr uint32_t kGroup5Words[48] = {
    // RFC 3526 §2, 1536-bit MODP (grupo 5), big-endian, 6 palavras por linha
    0xFFFFFFFFU, 0xFFFFFFFFU, 0xC90FDAA2U, 0x2168C234U, 0xC4C6628BU, 0x80DC1CD1U,
    0x29024E08U, 0x8A67CC74U, 0x020BBEA6U, 0x3B139B22U, 0x514A0879U, 0x8E3404DDU,
    0xEF9519B3U, 0xCD3A431BU, 0x302B0A6DU, 0xF25F1437U, 0x4FE1356DU, 0x6D51C245U,
    0xE485B576U, 0x625E7EC6U, 0xF44C42E9U, 0xA637ED6BU, 0x0BFF5CB6U, 0xF406B7EDU,
    0xEE386BFBU, 0x5A899FA5U, 0xAE9F2411U, 0x7C4B1FE6U, 0x49286651U, 0xECE45B3DU,
    0xC2007CB8U, 0xA163BF05U, 0x98DA4836U, 0x1C55D39AU, 0x69163FA8U, 0xFD24CF5FU,
    0x83655D23U, 0xDCA3AD96U, 0x1C62F356U, 0x208552BBU, 0x9ED52907U, 0x7096966DU,
    0x670C354EU, 0x4ABC9804U, 0xF1746C08U, 0xCA237327U, 0xFFFFFFFFU, 0xFFFFFFFFU,
};

// g = 2.
constexpr uint8_t kGenerator = 2;

inline bool dh_prime(uint8_t out[kDhLen]) {
    for (size_t i = 0; i < 48; ++i) {
        uint32_t w = kGroup5Words[i];
        out[4 * i] = static_cast<uint8_t>(w >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(w >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(w >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(w);
    }
    return true;
}

// out = g^priv mod p. priv: big-endian, 1..192 bytes, nao zero.
inline bool dh_public(const uint8_t* priv, size_t plen, uint8_t out[kDhLen]) {
    if (!priv || plen == 0 || plen > kDhLen) return false;
    uint8_t pb[kDhLen];
    crypto::Mont mt;
    if (!dh_prime(pb) || !mt.init(pb, kDhLen)) return false;
    uint32_t e[crypto::BN_MAX] = {};
    uint32_t base[crypto::BN_MAX] = {kGenerator};
    uint32_t bm[crypto::BN_MAX] = {};
    uint32_t rm[crypto::BN_MAX] = {};
    uint32_t res[crypto::BN_MAX] = {};
    bool ok = false;
    if (crypto::bn_from_be(e, mt.n, priv, plen)) {
        int bits = crypto::bn_bits(e, mt.n);
        if (bits > 0) {
            mt.to(bm, base);
            mt.pow(rm, bm, e, bits);
            mt.from(res, rm);
            crypto::bn_to_be(out, kDhLen, res, mt.n);
            ok = true;
        }
    }
    crypto::secure_zero(e, sizeof e);
    crypto::secure_zero(rm, sizeof rm);
    return ok;
}

// out = peer^priv mod p. Rejeita peer fora de [2, p-2] (inclui 0, 1 e p-1) e resultado 0 ou 1.
inline bool dh_shared(const uint8_t* priv, size_t plen, const uint8_t peer[kDhLen], uint8_t out[kDhLen]) {
    if (!priv || plen == 0 || plen > kDhLen || !peer) return false;
    uint8_t pb[kDhLen];
    crypto::Mont mt;
    if (!dh_prime(pb) || !mt.init(pb, kDhLen)) return false;
    uint32_t y[crypto::BN_MAX] = {};
    uint32_t two[crypto::BN_MAX] = {2};
    uint32_t pm2[crypto::BN_MAX] = {};
    uint32_t e[crypto::BN_MAX] = {};
    uint32_t ym[crypto::BN_MAX] = {};
    uint32_t sm[crypto::BN_MAX] = {};
    uint32_t res[crypto::BN_MAX] = {};
    uint32_t one[crypto::BN_MAX] = {1};
    bool ok = false;
    crypto::bn_sub(pm2, mt.m, two, mt.n);                  // p - 2
    if (crypto::bn_from_be(y, mt.n, peer, kDhLen) &&
        crypto::bn_cmp(y, two, mt.n) >= 0 && crypto::bn_cmp(y, pm2, mt.n) <= 0 &&
        crypto::bn_from_be(e, mt.n, priv, plen)) {
        int bits = crypto::bn_bits(e, mt.n);
        if (bits > 0) {
            mt.to(ym, y);
            mt.pow(sm, ym, e, bits);
            mt.from(res, sm);
            if (!crypto::bn_is_zero(res, mt.n) && crypto::bn_cmp(res, one, mt.n) != 0) {
                crypto::bn_to_be(out, kDhLen, res, mt.n);
                ok = true;
            }
        }
    }
    crypto::secure_zero(e, sizeof e);
    crypto::secure_zero(sm, sizeof sm);
    return ok;
}

// ---------------------------------------------------------------- derivacao de chaves
struct Keys {
    uint8_t authkey[kAuthKeyLen];
    uint8_t kwk[kKwkLen];       // KeyWrapKey
    uint8_t emsk[kEmskLen];
};

// DHKey = SHA-256(g^xy mod p, 192 bytes); KDK = HMAC(DHKey, N1 || MAC_E || N2);
// KDF: T_i = HMAC(KDK, i(32 bits) || "Wi-Fi Easy and Secure Key Derivation" || 640(32 bits));
// saida = AuthKey(32) || KeyWrapKey(16) || EMSK(32) = 80 bytes (3 blocos, o ultimo parcial).
inline void derive_keys(const uint8_t shared[kDhLen], const uint8_t n1[kNonceLen], const uint8_t mac_e[kMacLen],
                        const uint8_t n2[kNonceLen], Keys& k) {
    static constexpr char kLabel[] = "Wi-Fi Easy and Secure Key Derivation";
    constexpr size_t kLabelLen = sizeof kLabel - 1;
    uint8_t dhkey[32];
    uint8_t kdk[32];
    uint8_t out[80];
    crypto::Sha256::hash(shared, kDhLen, dhkey);
    crypto::Hmac<crypto::Sha256> h;
    h.init(dhkey, sizeof dhkey);
    h.update(n1, kNonceLen);
    h.update(mac_e, kMacLen);
    h.update(n2, kNonceLen);
    h.final(kdk);
    const uint8_t bits[4] = {0x00, 0x00, 0x02, 0x80};   // 640
    for (uint32_t i = 1; i <= 3; ++i) {
        uint8_t ib[4] = {static_cast<uint8_t>(i >> 24), static_cast<uint8_t>(i >> 16),
                         static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i)};
        uint8_t blk[32];
        crypto::Hmac<crypto::Sha256> hk;
        hk.init(kdk, sizeof kdk);
        hk.update(ib, sizeof ib);
        hk.update(kLabel, kLabelLen);
        hk.update(bits, sizeof bits);
        hk.final(blk);
        size_t off = (i - 1) * 32;
        size_t take = (80 - off < 32) ? (80 - off) : 32;
        memcpy(out + off, blk, take);
        crypto::secure_zero(blk, sizeof blk);
    }
    memcpy(k.authkey, out, kAuthKeyLen);
    memcpy(k.kwk, out + 32, kKwkLen);
    memcpy(k.emsk, out + 48, kEmskLen);
    crypto::secure_zero(dhkey, sizeof dhkey);
    crypto::secure_zero(kdk, sizeof kdk);
    crypto::secure_zero(out, sizeof out);
}

// PSK parcial = primeiros 128 bits de HMAC(AuthKey, metade do PIN em ASCII).
// PIN de 7 digitos (sem checksum): metade 1 = 4 digitos, metade 2 = 3 digitos.
inline void psk_half(const uint8_t authkey[kAuthKeyLen], const char* digits, size_t n, uint8_t psk[kPskLen]) {
    uint8_t full[32];
    crypto::Hmac<crypto::Sha256>::mac(authkey, kAuthKeyLen, digits, n, full);
    memcpy(psk, full, kPskLen);
    crypto::secure_zero(full, sizeof full);
}

// E-Hash1/2 e R-Hash1/2 = HMAC(AuthKey, segredo || PSK || PKE || PKR), 32 bytes.
inline void hash_secret(const uint8_t authkey[kAuthKeyLen], const uint8_t secret[kSecretLen],
                        const uint8_t psk[kPskLen], const uint8_t pke[kDhLen], const uint8_t pkr[kDhLen],
                        uint8_t out[kHashLen]) {
    crypto::Hmac<crypto::Sha256> h;
    h.init(authkey, kAuthKeyLen);
    h.update(secret, kSecretLen);
    h.update(psk, kPskLen);
    h.update(pke, kDhLen);
    h.update(pkr, kDhLen);
    h.final(out);
}

// HMAC-SHA256(key, a || b) truncado em 8 bytes. Usado por Authenticator e por KWA.
inline void hmac8(const uint8_t key[kAuthKeyLen], const uint8_t* a, size_t na, const uint8_t* b, size_t nb,
                  uint8_t out[kAuthLen]) {
    crypto::Hmac<crypto::Sha256> h;
    h.init(key, kAuthKeyLen);
    if (na) h.update(a, na);
    if (nb) h.update(b, nb);
    uint8_t full[32];
    h.final(full);
    memcpy(out, full, kAuthLen);
    crypto::secure_zero(full, sizeof full);
}

// Authenticator = HMAC(AuthKey, M_prev || M*), onde M* e a mensagem SEM o atributo Authenticator.
// Confere em tempo constante. Falha se o atributo estiver ausente, duplicado ou com tamanho errado.
inline bool verify_authenticator(const uint8_t authkey[kAuthKeyLen], const uint8_t* prev, size_t prev_len,
                                 const uint8_t* msg, size_t msg_len) {
    const uint8_t* v = nullptr;
    size_t vl = 0;
    if (tlv_find(msg, msg_len, attr::AUTHENTICATOR, v, vl) != Find::Found || vl != kAuthLen) return false;
    size_t off = static_cast<size_t>(v - msg) - 4;          // inicio do TLV do Authenticator
    size_t tail = off + 4 + kAuthLen;
    uint8_t expect[kAuthLen];
    crypto::Hmac<crypto::Sha256> h;
    h.init(authkey, kAuthKeyLen);
    if (prev && prev_len) h.update(prev, prev_len);
    if (off) h.update(msg, off);
    if (msg_len > tail) h.update(msg + tail, msg_len - tail);
    uint8_t full[32];
    h.final(full);
    memcpy(expect, full, kAuthLen);
    crypto::secure_zero(full, sizeof full);
    bool ok = crypto::ct_equal(expect, v, kAuthLen);
    crypto::secure_zero(expect, sizeof expect);
    return ok;
}

// ---------------------------------------------------------------- Encrypted Settings
// Valor do atributo = IV(16) || AES-128-CBC_KWK(texto || PKCS#7), com IV informado pelo chamador.
// encrypt_padded cifra o texto como esta; encrypt_settings acrescenta antes o atributo KWA
// (HMAC(AuthKey, texto)[0..8)) e cifra o resultado.
inline bool encrypt_padded(const uint8_t kwk[kKwkLen], const uint8_t iv[16], const uint8_t* plain, size_t n,
                           uint8_t* out, size_t cap, size_t& out_len) {
    out_len = 0;
    if (!kwk || !iv || (n && !plain) || !out || n > kMaxMsg) return false;
    size_t padlen = 16 - (n % 16);                       // 1..16 (PKCS#7 sempre adiciona)
    size_t total = n + padlen;
    if (cap < 16 + total) return false;
    crypto::Aes aes;
    if (!aes.set_key(kwk, kKwkLen)) return false;
    memcpy(out, iv, 16);
    if (n) memcpy(out + 16, plain, n);
    for (size_t i = 0; i < padlen; ++i) out[16 + n + i] = static_cast<uint8_t>(padlen);
    uint8_t prev[16];
    memcpy(prev, iv, 16);
    for (size_t off = 0; off < total; off += 16) {
        uint8_t blk[16];
        uint8_t* p = out + 16 + off;
        for (int i = 0; i < 16; ++i) blk[i] = static_cast<uint8_t>(p[i] ^ prev[i]);
        aes.encrypt(blk, p);
        memcpy(prev, p, 16);
        crypto::secure_zero(blk, sizeof blk);
    }
    crypto::secure_zero(prev, sizeof prev);
    out_len = 16 + total;
    return true;
}

inline bool encrypt_settings(const uint8_t kwk[kKwkLen], const uint8_t authkey[kAuthKeyLen], const uint8_t iv[16],
                             const uint8_t* plain, size_t n, uint8_t* out, size_t cap, size_t& out_len) {
    out_len = 0;
    if (n > kMaxMsg || (n && !plain)) return false;
    uint8_t buf[kMaxMsg + 16];
    uint8_t kwa[kKwaLen];
    hmac8(authkey, plain, n, nullptr, 0, kwa);
    Writer w(buf, sizeof buf);
    w.raw(plain, n);
    w.put(attr::KEY_WRAP_AUTH, kwa, kKwaLen);
    bool ok = w.ok() && encrypt_padded(kwk, iv, buf, w.size(), out, cap, out_len);
    crypto::secure_zero(buf, sizeof buf);
    crypto::secure_zero(kwa, sizeof kwa);
    return ok;
}

// Decifra o valor do atributo Encrypted Settings e confere o KWA (que deve ser o ultimo TLV).
// Devolve o texto SEM o KWA. Ordem: tamanho, decifragem, padding, presenca do KWA, HMAC.
inline Err decrypt_settings(const uint8_t kwk[kKwkLen], const uint8_t authkey[kAuthKeyLen], const uint8_t* enc,
                            size_t n, uint8_t* plain, size_t cap, size_t& plain_len) {
    plain_len = 0;
    if (!kwk || !authkey || !enc || !plain || n < 32 || n % 16 != 0 || n > kMaxMsg) return Err::SettingsMalformed;
    crypto::AesCbcDecryptor dec;
    if (!dec.set_key(kwk, kKwkLen)) return Err::SettingsMalformed;
    uint8_t buf[kMaxMsg];
    uint8_t iv[16];
    size_t body = n - 16;
    memcpy(iv, enc, 16);
    memcpy(buf, enc + 16, body);
    Err res = Err::SettingsMalformed;
    if (dec.decrypt(buf, body, iv)) {
        size_t un = crypto::AesCbcDecryptor::pkcs7_unpad(buf, body);
        if (un != static_cast<size_t>(-1) && un >= 12) {
            size_t kp = un - 12;
            const uint8_t* kw = buf + kp;
            if (kw[0] != 0x10 || kw[1] != 0x1E || kw[2] != 0x00 || kw[3] != kKwaLen) {
                res = Err::KeyWrapAuth;                  // KWA ausente
            } else {
                uint8_t expect[kKwaLen];
                hmac8(authkey, buf, kp, nullptr, 0, expect);
                if (crypto::ct_equal(expect, kw + 4, kKwaLen) && kp <= cap) {
                    memcpy(plain, buf, kp);
                    plain_len = kp;
                    res = Err::None;
                } else if (!crypto::ct_equal(expect, kw + 4, kKwaLen)) {
                    res = Err::KeyWrapAuth;
                } else {
                    res = Err::SettingsMalformed;        // saida pequena demais
                }
                crypto::secure_zero(expect, sizeof expect);
            }
        }
    }
    crypto::secure_zero(buf, sizeof buf);
    crypto::secure_zero(iv, sizeof iv);
    return res;
}

// ---------------------------------------------------------------- Credential
struct Credential {
    uint8_t ssid[kMaxSsid];
    uint8_t ssid_len;
    uint8_t net_key[kMaxNetKey];
    uint8_t net_key_len;
    uint16_t auth_type;     // 0x0020 WPA2-PSK, 0x0002 WPA-PSK (wps_defs.h)
    uint16_t encr_type;     // 0x0008 AES, 0x0004 TKIP
    uint8_t net_index;
    bool present;
};

// ---------------------------------------------------------------- enrollee
using RngFn = bool (*)(void* ctx, uint8_t* out, size_t n);

struct Identity {
    uint8_t uuid_e[kUuidLen];
    uint8_t mac[kMacLen];
    uint16_t config_methods;    // Config Methods (0x1008)
    uint16_t auth_flags;        // Authentication Type Flags (0x1004)
    uint16_t encr_flags;        // Encryption Type Flags (0x1010)
};

class Enrollee {
public:
    Enrollee() = default;
    ~Enrollee() { reset(); }
    // Copia e mover por valor: o Qca95xxPcieDriver e devolvido por valor (make_driver).
    // Os segredos de uma copia sao apagados pelo proprio destrutor/reset() de cada uma.

    void set_rng(RngFn fn, void* ctx) {
        rng_ = fn;
        rng_ctx_ = ctx;
    }

    // Inicia o fluxo PIN. pin8 = 8 digitos com checksum valido. out recebe M1 (>= kMaxMsg bytes).
    bool start_pin(const Identity& id, const char* pin8, uint8_t* out, size_t& out_len);
    // Inicia o fluxo PBC (Device Password ID 4). out recebe M1 (>= kMaxMsg bytes).
    bool start_pbc(const Identity& id, uint8_t* out, size_t& out_len);
    // Processa a mensagem do Registrar (corpo WSC). Se houver resposta, grava em out (>= kMaxMsg).
    // out_len = 0 quando nao ha resposta. Falha => false e error() diz o motivo.
    bool handle(const uint8_t* in, size_t in_len, uint8_t* out, size_t& out_len);

    State state() const { return state_; }
    Err error() const { return err_; }
    bool done() const { return state_ == State::Done; }
    const Credential& credential() const { return cred_; }

    // Apaga todos os segredos e volta a Idle. Chamar antes de reutilizar o objeto.
    void reset();

private:
    bool rnd(uint8_t* out, size_t n) const { return rng_ != nullptr && rng_(rng_ctx_, out, n); }
    bool begin(const Identity& id, uint16_t dev_pw_id, uint8_t* out, size_t& out_len);
    bool send(const Writer& w, uint8_t* out, size_t& out_len, State next);
    bool fail(Err e);
    void wipe_secrets();
    bool on_m2(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len);
    bool on_m4(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len);
    bool on_m6(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len);
    bool on_m8(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len);

    RngFn rng_ = nullptr;
    void* rng_ctx_ = nullptr;
    State state_ = State::Idle;
    Err err_ = Err::None;
    bool pbc_ = false;
    Identity id_{};
    uint8_t pin_[7] = {};          // 7 digitos (checksum descartado apos validar)
    uint8_t priv_[kDhLen] = {};    // chave privada DH do enrollee
    uint8_t pke_[kDhLen] = {};     // chave publica do enrollee (PKE)
    uint8_t pkr_[kDhLen] = {};     // chave publica do registrar (PKR)
    uint8_t nonce_e_[kNonceLen] = {};
    uint8_t nonce_r_[kNonceLen] = {};
    uint8_t es_[32] = {};          // E-S1 || E-S2
    uint8_t psk1_[kPskLen] = {};
    uint8_t psk2_[kPskLen] = {};
    uint8_t rhash1_[kHashLen] = {};
    uint8_t rhash2_[kHashLen] = {};
    Keys keys_{};
    Credential cred_{};
    uint8_t last_[kMaxMsg] = {};   // M_prev: ultima mensagem trocada (para o Authenticator)
    size_t last_len_ = 0;
};

// ---------------------------------------------------------------- implementacao
inline void Enrollee::wipe_secrets() {
    crypto::secure_zero(pin_, sizeof pin_);
    crypto::secure_zero(priv_, sizeof priv_);
    crypto::secure_zero(es_, sizeof es_);
    crypto::secure_zero(psk1_, sizeof psk1_);
    crypto::secure_zero(psk2_, sizeof psk2_);
    crypto::secure_zero(rhash1_, sizeof rhash1_);
    crypto::secure_zero(rhash2_, sizeof rhash2_);
    crypto::secure_zero(&keys_, sizeof keys_);
}

inline void Enrollee::reset() {
    wipe_secrets();
    crypto::secure_zero(&cred_, sizeof cred_);
    crypto::secure_zero(last_, sizeof last_);
    last_len_ = 0;
    state_ = State::Idle;
    err_ = Err::None;
    pbc_ = false;
}

inline bool Enrollee::fail(Err e) {
    err_ = e;
    state_ = State::Failed;
    wipe_secrets();
    return false;
}

inline bool Enrollee::send(const Writer& w, uint8_t* out, size_t& out_len, State next) {
    if (!w.ok() || w.size() > kMaxMsg) return fail(Err::OutputTooSmall);
    memcpy(out, w.data(), w.size());
    out_len = w.size();
    memcpy(last_, out, out_len);
    last_len_ = out_len;
    state_ = next;
    return true;
}

inline bool Enrollee::start_pin(const Identity& id, const char* pin8, uint8_t* out, size_t& out_len) {
    out_len = 0;
    reset();
    if (!out) return fail(Err::BadArgs);
    if (!pin8 || !pin_valid(pin8)) {
        err_ = Err::BadPin;                       // nao chega a Failed: nada foi iniciado
        return false;
    }
    memcpy(pin_, pin8, 7);
    pbc_ = false;
    return begin(id, 0x0001, out, out_len);       // Device Password ID: user-specified
}

inline bool Enrollee::start_pbc(const Identity& id, uint8_t* out, size_t& out_len) {
    out_len = 0;
    reset();
    if (!out) return fail(Err::BadArgs);
    pbc_ = true;
    return begin(id, 0x0004, out, out_len);       // Device Password ID: PushButton
}

inline bool Enrollee::begin(const Identity& id, uint16_t dev_pw_id, uint8_t* out, size_t& out_len) {
    id_ = id;
    if (!rnd(nonce_e_, kNonceLen) || !rnd(priv_, kDhLen)) return fail(Err::Rng);
    if (!dh_public(priv_, kDhLen, pke_)) return fail(Err::DhFailure);
    Writer w(out, kMaxMsg);
    w.put_u8(attr::VERSION, 0x10);                // WSC 1.0; extensao WFA (Version2) nao emitida
    w.put_u8(attr::MSG_TYPE, mt::M1);
    w.put(attr::UUID_E, id.uuid_e, kUuidLen);
    w.put(attr::MAC_ADDR, id.mac, kMacLen);
    w.put(attr::ENROLLEE_NONCE, nonce_e_, kNonceLen);
    w.put(attr::PUBLIC_KEY, pke_, kDhLen);
    w.put_u16(attr::AUTH_TYPE_FLAGS, id.auth_flags);
    w.put_u16(attr::ENCR_TYPE_FLAGS, id.encr_flags);
    w.put_u16(attr::CONFIG_METHODS, id.config_methods);
    w.put_u8(attr::WPS_STATE, 0x01);              // Not configured
    w.put_u8(attr::REQUEST_TYPE, 0x01);           // Enrollee
    w.put_u16(attr::DEV_PASSWORD_ID, dev_pw_id);
    return send(w, out, out_len, State::WaitM2);
}

inline bool Enrollee::handle(const uint8_t* in, size_t in_len, uint8_t* out, size_t& out_len) {
    out_len = 0;
    if (state_ == State::Failed || state_ == State::Idle) return false;
    if (!in || in_len == 0 || in_len > kMaxMsg || !out || !tlv_wellformed(in, in_len)) return fail(Err::BadMessage);
    const uint8_t* v = nullptr;
    size_t vl = 0;
    if (tlv_find(in, in_len, attr::VERSION, v, vl) != Find::Found || vl != 1 || (v[0] >> 4) != 1) {
        return fail(Err::BadVersion);
    }
    if (tlv_find(in, in_len, attr::MSG_TYPE, v, vl) != Find::Found || vl != 1) return fail(Err::BadMessage);
    uint8_t t = v[0];
    if (state_ == State::Done) {
        return t == mt::ACK ? true : fail(Err::UnexpectedMsg);
    }
    if (t == mt::NACK) return fail(Err::Nacked);
    if (t == mt::M2D) return fail(Err::RegistrarRejected);
    switch (state_) {
        case State::WaitM2:
            if (t != mt::M2) return fail(Err::UnexpectedMsg);
            return on_m2(in, in_len, out, out_len);
        case State::WaitM4:
            if (t != mt::M4) return fail(Err::UnexpectedMsg);
            return on_m4(in, in_len, out, out_len);
        case State::WaitM6:
            if (t != mt::M6) return fail(Err::UnexpectedMsg);
            return on_m6(in, in_len, out, out_len);
        case State::WaitM8:
            if (t != mt::M8) return fail(Err::UnexpectedMsg);
            return on_m8(in, in_len, out, out_len);
        default:
            return fail(Err::UnexpectedMsg);
    }
}

// M2 (R -> E): confere nonce, deriva as chaves e o Authenticator; responde M3.
inline bool Enrollee::on_m2(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len) {
    const uint8_t* v = nullptr;
    if (!need_attr(in, n, attr::ENROLLEE_NONCE, kNonceLen, v) || !crypto::ct_equal(v, nonce_e_, kNonceLen)) {
        return fail(Err::NonceMismatch);
    }
    if (!need_attr(in, n, attr::REGISTRAR_NONCE, kNonceLen, v)) return fail(Err::BadMessage);
    memcpy(nonce_r_, v, kNonceLen);
    if (!need_attr(in, n, attr::PUBLIC_KEY, kDhLen, v)) return fail(Err::BadMessage);
    memcpy(pkr_, v, kDhLen);

    uint8_t shared[kDhLen];
    if (!dh_shared(priv_, kDhLen, pkr_, shared)) return fail(Err::BadPublicKey);
    derive_keys(shared, nonce_e_, id_.mac, nonce_r_, keys_);
    crypto::secure_zero(shared, sizeof shared);

    if (!verify_authenticator(keys_.authkey, last_, last_len_, in, n)) return fail(Err::AuthenticatorMismatch);
    memcpy(last_, in, n);
    last_len_ = n;

    if (!rnd(es_, sizeof es_)) return fail(Err::Rng);
    Writer w(out, kMaxMsg);
    w.put_u8(attr::VERSION, 0x10);
    w.put_u8(attr::MSG_TYPE, mt::M3);
    w.put(attr::REGISTRAR_NONCE, nonce_r_, kNonceLen);
    if (!pbc_) {
        psk_half(keys_.authkey, reinterpret_cast<const char*>(pin_), 4, psk1_);
        psk_half(keys_.authkey, reinterpret_cast<const char*>(pin_ + 4), 3, psk2_);
        crypto::secure_zero(pin_, sizeof pin_);
        uint8_t eh1[kHashLen], eh2[kHashLen];
        hash_secret(keys_.authkey, es_, psk1_, pke_, pkr_, eh1);                  // E-S1
        hash_secret(keys_.authkey, es_ + 16, psk2_, pke_, pkr_, eh2);             // E-S2
        w.put(attr::E_HASH1, eh1, kHashLen);
        w.put(attr::E_HASH2, eh2, kHashLen);
        crypto::secure_zero(eh1, sizeof eh1);
        crypto::secure_zero(eh2, sizeof eh2);
    }
    uint8_t auth[kAuthLen];
    hmac8(keys_.authkey, last_, last_len_, w.data(), w.size(), auth);
    w.put(attr::AUTHENTICATOR, auth, kAuthLen);
    return send(w, out, out_len, State::WaitM4);
}

// M4 (R -> E): confere Authenticator, decifra R-SNonce1, confere R-Hash1 (PIN); responde M5.
inline bool Enrollee::on_m4(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len) {
    const uint8_t* v = nullptr;
    if (!need_attr(in, n, attr::ENROLLEE_NONCE, kNonceLen, v) || !crypto::ct_equal(v, nonce_e_, kNonceLen)) {
        return fail(Err::NonceMismatch);
    }
    if (!verify_authenticator(keys_.authkey, last_, last_len_, in, n)) return fail(Err::AuthenticatorMismatch);
    memcpy(last_, in, n);
    last_len_ = n;
    if (!pbc_) {
        if (!need_attr(in, n, attr::R_HASH1, kHashLen, v)) return fail(Err::BadMessage);
        memcpy(rhash1_, v, kHashLen);
        if (!need_attr(in, n, attr::R_HASH2, kHashLen, v)) return fail(Err::BadMessage);
        memcpy(rhash2_, v, kHashLen);
    }
    size_t enc_len = 0;
    if (tlv_find(in, n, attr::ENCR_SETTINGS, v, enc_len) != Find::Found) return fail(Err::SettingsMalformed);
    uint8_t plain[256];
    size_t pl = 0;
    Err ce = decrypt_settings(keys_.kwk, keys_.authkey, v, enc_len, plain, sizeof plain, pl);
    if (ce != Err::None) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(ce);
    }
    if (!need_attr(plain, pl, attr::R_SNONCE1, kSecretLen, v)) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(Err::BadMessage);
    }
    if (!pbc_) {
        uint8_t h[kHashLen];
        hash_secret(keys_.authkey, v, psk1_, pke_, pkr_, h);
        bool match = crypto::ct_equal(h, rhash1_, kHashLen);
        crypto::secure_zero(h, sizeof h);
        if (!match) {
            crypto::secure_zero(plain, sizeof plain);
            return fail(Err::HashMismatch);
        }
    }
    crypto::secure_zero(plain, sizeof plain);

    // M5 (E -> R): Encrypted Settings com E-SNonce1 e KWA.
    uint8_t ptxt[64];
    Writer pw(ptxt, sizeof ptxt);
    pw.put(attr::E_SNONCE1, es_, kSecretLen);
    uint8_t iv[16];
    uint8_t enc[128];
    size_t enc_out = 0;
    if (!rnd(iv, sizeof iv)) return fail(Err::Rng);
    if (!encrypt_settings(keys_.kwk, keys_.authkey, iv, ptxt, pw.size(), enc, sizeof enc, enc_out)) {
        return fail(Err::OutputTooSmall);
    }
    crypto::secure_zero(ptxt, sizeof ptxt);
    Writer w(out, kMaxMsg);
    w.put_u8(attr::VERSION, 0x10);
    w.put_u8(attr::MSG_TYPE, mt::M5);
    w.put(attr::REGISTRAR_NONCE, nonce_r_, kNonceLen);
    w.put(attr::ENCR_SETTINGS, enc, enc_out);
    uint8_t auth[kAuthLen];
    hmac8(keys_.authkey, last_, last_len_, w.data(), w.size(), auth);
    w.put(attr::AUTHENTICATOR, auth, kAuthLen);
    return send(w, out, out_len, State::WaitM6);
}

// M6 (R -> E): confere Authenticator, decifra R-SNonce2, confere R-Hash2 (PIN); responde M7.
inline bool Enrollee::on_m6(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len) {
    const uint8_t* v = nullptr;
    if (!need_attr(in, n, attr::ENROLLEE_NONCE, kNonceLen, v) || !crypto::ct_equal(v, nonce_e_, kNonceLen)) {
        return fail(Err::NonceMismatch);
    }
    if (!verify_authenticator(keys_.authkey, last_, last_len_, in, n)) return fail(Err::AuthenticatorMismatch);
    memcpy(last_, in, n);
    last_len_ = n;
    size_t enc_len = 0;
    if (tlv_find(in, n, attr::ENCR_SETTINGS, v, enc_len) != Find::Found) return fail(Err::SettingsMalformed);
    uint8_t plain[256];
    size_t pl = 0;
    Err ce = decrypt_settings(keys_.kwk, keys_.authkey, v, enc_len, plain, sizeof plain, pl);
    if (ce != Err::None) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(ce);
    }
    if (!need_attr(plain, pl, attr::R_SNONCE2, kSecretLen, v)) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(Err::BadMessage);
    }
    if (!pbc_) {
        uint8_t h[kHashLen];
        hash_secret(keys_.authkey, v, psk2_, pke_, pkr_, h);
        bool match = crypto::ct_equal(h, rhash2_, kHashLen);
        crypto::secure_zero(h, sizeof h);
        if (!match) {
            crypto::secure_zero(plain, sizeof plain);
            return fail(Err::HashMismatch);
        }
    }
    crypto::secure_zero(plain, sizeof plain);

    // M7 (E -> R): Encrypted Settings com E-SNonce2 e KWA.
    uint8_t ptxt[64];
    Writer pw(ptxt, sizeof ptxt);
    pw.put(attr::E_SNONCE2, es_ + 16, kSecretLen);
    uint8_t iv[16];
    uint8_t enc[128];
    size_t enc_out = 0;
    if (!rnd(iv, sizeof iv)) return fail(Err::Rng);
    if (!encrypt_settings(keys_.kwk, keys_.authkey, iv, ptxt, pw.size(), enc, sizeof enc, enc_out)) {
        return fail(Err::OutputTooSmall);
    }
    crypto::secure_zero(ptxt, sizeof ptxt);
    Writer w(out, kMaxMsg);
    w.put_u8(attr::VERSION, 0x10);
    w.put_u8(attr::MSG_TYPE, mt::M7);
    w.put(attr::REGISTRAR_NONCE, nonce_r_, kNonceLen);
    w.put(attr::ENCR_SETTINGS, enc, enc_out);
    uint8_t auth[kAuthLen];
    hmac8(keys_.authkey, last_, last_len_, w.data(), w.size(), auth);
    w.put(attr::AUTHENTICATOR, auth, kAuthLen);
    return send(w, out, out_len, State::WaitM8);
}

// Sub-atributos do Credential (0x100E). Exige SSID; chave de rede opcional, mas, com WPA-PSK
// ou WPA2-PSK, de 8 a 64 bytes (regra do IEEE 802.11i para passphrase).
inline Err parse_credential(const uint8_t* v, size_t l, Credential& c) {
    const uint8_t* x = nullptr;
    size_t xl = 0;
    Credential tmp{};
    if (!tlv_wellformed(v, l)) return Err::BadCredential;
    Find f = tlv_find(v, l, attr::NETWORK_INDEX, x, xl);
    if (f == Find::Bad || (f == Find::Found && xl != 1)) return Err::BadCredential;
    if (f == Find::Found) tmp.net_index = x[0];
    if (tlv_find(v, l, attr::SSID, x, xl) != Find::Found || xl < 1 || xl > kMaxSsid) return Err::BadCredential;
    memcpy(tmp.ssid, x, xl);
    tmp.ssid_len = static_cast<uint8_t>(xl);
    if (tlv_find(v, l, attr::AUTH_TYPE, x, xl) != Find::Found || xl != 2) return Err::BadCredential;
    tmp.auth_type = get_u16(x);
    if (tlv_find(v, l, attr::ENCR_TYPE, x, xl) != Find::Found || xl != 2) return Err::BadCredential;
    tmp.encr_type = get_u16(x);
    f = tlv_find(v, l, attr::NETWORK_KEY, x, xl);
    if (f == Find::Bad || xl > kMaxNetKey) return Err::BadCredential;
    if (f == Find::Found) {
        memcpy(tmp.net_key, x, xl);
        tmp.net_key_len = static_cast<uint8_t>(xl);
    }
    if ((tmp.auth_type & 0x0022) && (tmp.net_key_len < 8)) return Err::BadCredential;
    tmp.present = true;
    c = tmp;
    crypto::secure_zero(&tmp, sizeof tmp);
    return Err::None;
}

// M8 (R -> E): confere Authenticator, decifra a credencial (KWA), grava e responde DONE.
inline bool Enrollee::on_m8(const uint8_t* in, size_t n, uint8_t* out, size_t& out_len) {
    const uint8_t* v = nullptr;
    if (!need_attr(in, n, attr::ENROLLEE_NONCE, kNonceLen, v) || !crypto::ct_equal(v, nonce_e_, kNonceLen)) {
        return fail(Err::NonceMismatch);
    }
    if (!verify_authenticator(keys_.authkey, last_, last_len_, in, n)) return fail(Err::AuthenticatorMismatch);
    memcpy(last_, in, n);
    last_len_ = n;
    size_t enc_len = 0;
    if (tlv_find(in, n, attr::ENCR_SETTINGS, v, enc_len) != Find::Found) return fail(Err::SettingsMalformed);
    uint8_t plain[256];
    size_t pl = 0;
    Err ce = decrypt_settings(keys_.kwk, keys_.authkey, v, enc_len, plain, sizeof plain, pl);
    if (ce != Err::None) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(ce);
    }
    size_t cl = 0;
    if (tlv_find(plain, pl, attr::CREDENTIAL, v, cl) != Find::Found) {
        crypto::secure_zero(plain, sizeof plain);
        return fail(Err::BadCredential);
    }
    Err pc = parse_credential(v, cl, cred_);
    crypto::secure_zero(plain, sizeof plain);
    if (pc != Err::None) return fail(pc);

    Writer w(out, kMaxMsg);
    w.put_u8(attr::VERSION, 0x10);
    w.put_u8(attr::MSG_TYPE, mt::DONE);
    w.put(attr::ENROLLEE_NONCE, nonce_e_, kNonceLen);
    w.put(attr::REGISTRAR_NONCE, nonce_r_, kNonceLen);
    bool ok = send(w, out, out_len, State::Done);
    wipe_secrets();                  // chaves e PSK nao sao mais necessarios
    return ok;
}

}  // namespace wps
