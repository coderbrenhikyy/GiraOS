#pragma once
// GiraOS Elite - WPS sobre 802.1X: enquadramento EAP-WSC (so transporte).
//
// A logica do WPS (M1..M8, chaves, PIN, credencial) fica em net/wps.hpp. Aqui
// so ha o envelope que o Wi-Fi exige para carregar essas mensagens:
//   EAPOL (versao, tipo 0 = EAP-Packet, tamanho) -> EAP (codigo, id, tamanho)
//   -> tipo EAP 254 (Expanded) com vendor-id 00:37:2A e vendor-type 1
//   -> opcode WSC (1 Start, 2 ACK, 3 NACK, 4 MSG, 5 DONE) -> flags -> TLVs.
//
// Limites deliberados: sem fragmentacao (flag M recusada na entrada; mensagens
// de saida cabem num quadro EAPOL), sem flag L na saida. Referencia: IEEE
// 802.1X-2010 e Wi-Fi Simple Config 2.0, secao 8 (EAP-WSC). NAO validado contra
// um AP real: so contra o Registrar simulado de tests/wps_registrar_sim.hpp.

#include "../include/types.hpp"

namespace wpseap {

constexpr uint8_t kEapolEapPacket = 0x00;     // tipo EAPOL: EAP-Packet
constexpr uint8_t kEapRequest = 1;
constexpr uint8_t kEapResponse = 2;
constexpr uint8_t kEapSuccess = 3;
constexpr uint8_t kEapFailure = 4;
constexpr uint8_t kEapTypeIdentity = 1;
constexpr uint8_t kEapTypeExpanded = 254;     // EAP-WSC usa o tipo Expanded
constexpr uint8_t kVendorWfa[3] = {0x00, 0x37, 0x2A};
constexpr uint32_t kVendorTypeSimpleConfig = 1;

constexpr uint8_t kOpStart = 0x01;
constexpr uint8_t kOpAck = 0x02;
constexpr uint8_t kOpNack = 0x03;
constexpr uint8_t kOpMsg = 0x04;
constexpr uint8_t kOpDone = 0x05;

constexpr uint8_t kFlagMore = 0x40;           // fragmentacao (nao suportada aqui)
constexpr uint8_t kFlagLength = 0x80;         // campo de tamanho presente (so 1o fragmento)

// Identidade do enrollee no EAP-Response/Identity (WFA-SimpleConfig-Enrollee-1-0).
constexpr char kEnrolleeIdentity[] = "WFA-SimpleConfig-Enrollee-1-0";
constexpr size_t kEnrolleeIdentityLen = sizeof(kEnrolleeIdentity) - 1;

// Quadro EAP ja decodificado (aponta para dentro do buffer de entrada).
struct EapView {
    uint8_t code = 0;
    uint8_t id = 0;
    bool has_type = false;
    uint8_t type = 0;
    const uint8_t* data = nullptr;     // dados depois do tipo
    size_t dlen = 0;
};

// Mensagem WSC decodificada (msg aponta para os TLVs).
struct WscView {
    uint8_t opcode = 0;
    uint8_t flags = 0;
    const uint8_t* msg = nullptr;
    size_t mlen = 0;
};

inline uint16_t be16(const uint8_t* p) {
    return static_cast<uint16_t>((p[0] << 8) | p[1]);
}

// Le um EAPOL. Devolve false se nao for EAP-Packet bem formado.
inline bool parse_eap(const uint8_t* eapol, size_t n, EapView& v) {
    if (!eapol || n < 4) return false;
    if (eapol[1] != kEapolEapPacket) return false;
    const size_t elen = be16(eapol + 2);
    if (elen < 4 || elen > n - 4) return false;
    const uint8_t* e = eapol + 4;
    v.code = e[0];
    v.id = e[1];
    if (be16(e + 2) != elen) return false;
    if (elen == 4) {                     // Success/Failure: sem tipo nem dados
        v.has_type = false;
        v.type = 0;
        v.data = nullptr;
        v.dlen = 0;
        return v.code == kEapSuccess || v.code == kEapFailure;
    }
    v.has_type = true;
    v.type = e[4];
    v.data = e + 5;
    v.dlen = elen - 5;
    return true;
}

// Le o envelope WSC de um EAP tipo Expanded. Recusa fragmentacao e vendor/tipo estranhos.
inline bool parse_wsc(const EapView& v, WscView& w) {
    if (!v.has_type || v.type != kEapTypeExpanded) return false;
    if (v.dlen < 9) return false;
    if (v.data[0] != kVendorWfa[0] || v.data[1] != kVendorWfa[1] || v.data[2] != kVendorWfa[2]) return false;
    const uint32_t vt = (static_cast<uint32_t>(v.data[3]) << 24) | (static_cast<uint32_t>(v.data[4]) << 16) |
                        (static_cast<uint32_t>(v.data[5]) << 8) | static_cast<uint32_t>(v.data[6]);
    if (vt != kVendorTypeSimpleConfig) return false;
    w.opcode = v.data[7];
    w.flags = v.data[8];
    if (w.flags & kFlagMore) return false;      // fragmentado: nao suportado
    size_t off = 9;
    size_t mlen = v.dlen - off;
    if (w.flags & kFlagLength) {
        if (v.dlen < off + 2) return false;
        mlen = be16(v.data + off);
        off += 2;
        if (mlen > v.dlen - off) return false;
    }
    w.msg = v.data + off;
    w.mlen = v.dlen - off;
    return true;
}

// Monta um EAPOL-EAP-Packet (cabecalho EAPOL + EAP). type_present=false para Success/Failure.
inline size_t put_eapol_eap(uint8_t code, uint8_t id, bool type_present, uint8_t type,
                            const uint8_t* data, size_t dlen, uint8_t* out, size_t cap) {
    const size_t elen = type_present ? 5 + dlen : 4;
    if (!out || elen > 0xFFFF || cap < 4 + elen) return 0;
    out[0] = 0x01;                              // versao 802.1X-2004
    out[1] = kEapolEapPacket;
    out[2] = static_cast<uint8_t>(elen >> 8);
    out[3] = static_cast<uint8_t>(elen & 0xFF);
    out[4] = code;
    out[5] = id;
    out[6] = static_cast<uint8_t>(elen >> 8);
    out[7] = static_cast<uint8_t>(elen & 0xFF);
    if (type_present) {
        out[8] = type;
        if (dlen) memcpy(out + 9, data, dlen);
    }
    return 4 + elen;
}

// EAP-Response/Identity com a identidade do enrollee.
inline size_t build_response_identity(uint8_t id, uint8_t* out, size_t cap) {
    return put_eapol_eap(kEapResponse, id, true, kEapTypeIdentity,
                         reinterpret_cast<const uint8_t*>(kEnrolleeIdentity), kEnrolleeIdentityLen, out, cap);
}

// EAP-Request ou EAP-Response com EAP-WSC (opcode e mensagem; msg pode ser vazia).
// Sem fragmentacao e sem flag de tamanho: cabe num quadro EAPOL.
inline size_t build_wsc(uint8_t code, uint8_t id, uint8_t opcode, const uint8_t* msg, size_t mlen,
                        uint8_t* out, size_t cap) {
    constexpr size_t kPrefix = 9;               // vendor-id(3) + vendor-type(4) + opcode(1) + flags(1)
    if (mlen > 1100) return 0;
    uint8_t body[kPrefix + 1100];
    memcpy(body, kVendorWfa, 3);
    body[3] = 0x00; body[4] = 0x00; body[5] = 0x00; body[6] = 0x01;
    body[7] = opcode;
    body[8] = 0x00;                             // flags: nada de fragmentacao
    if (mlen) memcpy(body + kPrefix, msg, mlen);
    return put_eapol_eap(code, id, true, kEapTypeExpanded, body, kPrefix + mlen, out, cap);
}

inline size_t build_response_wsc(uint8_t id, uint8_t opcode, const uint8_t* msg, size_t mlen,
                                 uint8_t* out, size_t cap) {
    return build_wsc(kEapResponse, id, opcode, msg, mlen, out, cap);
}

// Tipo da mensagem WSC (atributo 0x1022) dentro de um bloco de TLVs.
inline bool wsc_message_type(const uint8_t* m, size_t n, uint8_t& type) {
    size_t off = 0;
    while (off + 4 <= n) {
        const uint16_t t = be16(m + off);
        const uint16_t l = be16(m + off + 2);
        off += 4;
        if (l > n - off) return false;
        if (t == 0x1022 && l == 1) {
            type = m[off];
            return true;
        }
        off += l;
    }
    return false;
}

} // namespace wpseap
