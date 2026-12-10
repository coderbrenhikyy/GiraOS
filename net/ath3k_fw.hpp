#pragma once
// GiraOS Elite v4.6 — Carregador de firmware do Bluetooth Atheros AR3012 (protocolo "ath3k").
//
// Sequencia do AR3012 (0CF3:3004/311D/E005, Dell Inspiron 15 5558) ao ser ligado:
//   1. GETSTATE (req 0x05, 1 byte). Bit 0x80 = patch ja carregado; 0x40 = sysconfig ja carregado.
//   2. Sem patch: GETVERSION (req 0x09, 20 bytes: rom, build, ram LE32 + ref_clock), escolhe
//      "ar3k/AthrBT_0x<rom>.dfu", confere a cauda do arquivo (rom LE32 em size-8, build LE32 em size-4:
//      rom igual e build maior que o da ROM) e envia: 20 primeiros bytes por controle DNLOAD (req 0x01),
//      o resto pelo endpoint bulk OUT 0x02 em blocos de 4096.
//   3. Sem sysconfig: "ar3k/ramps_0x<rom>_<clk>.dfu", clk = 26/40/19 MHz pelo ref_clock; mesmo envio.
//   4. Modo normal (req 0x07) se (estado & 0x3F) != 0x0E; depois troca de PID (req 0x0A) e o
//      aparelho reenumera como controlador HCI comum.
// Protocolo conferido contra o driver ath3k do Linux (drivers/bluetooth/ath3k.c) de memoria:
// LIMITE: nunca executado contra um AR3012 real nem comparado linha a linha com a fonte; validar no
// hardware (tools/runbook/80-hardware-wifi-bt.md). O firmware (linux-firmware, ar3k/) NAO vem no GiraOS:
// chega pelo FwSource, que deve entregar o blob ja verificado por SHA-256 (net/fw_verify.hpp).
// Ainda nao ligado ao xHCI (arch/btusb.hpp XhciBtOps): falta o binding generico de classe/fabricante.
#include "../include/types.hpp"

namespace ath3k {

constexpr uint8_t REQ_DNLOAD = 0x01, REQ_GETSTATE = 0x05, REQ_SET_NORMAL = 0x07, REQ_GETVERSION = 0x09,
                  REQ_SWITCH_PID = 0x0A;
constexpr uint8_t MODE_MASK = 0x3F, NORMAL_MODE = 0x0E, PATCH_UPDATE = 0x80, SYSCFG_UPDATE = 0x40;
constexpr size_t  HDR = 20, BULK = 4096, NAME_LEN = 48;

struct Version { uint32_t rom = 0, build = 0, ram = 0; uint8_t ref_clock = 0; };

// Lado USB: controle de fabricante (bmRequestType 0xC0 entrada / 0x40 saida) e bulk OUT 0x02.
struct UsbOps {
    void* ctx = nullptr;
    bool (*control_in)(void* ctx, uint8_t req, uint16_t val, uint16_t idx, uint8_t* buf, uint16_t len) = nullptr;
    bool (*control_out)(void* ctx, uint8_t req, uint16_t val, uint16_t idx, const uint8_t* buf, uint16_t len) = nullptr;
    bool (*bulk_out)(void* ctx, const uint8_t* buf, uint16_t len) = nullptr;
};
// Fonte do firmware: devolve o blob (ja verificado) pelo nome, ou nullptr.
struct FwSource {
    void* ctx = nullptr;
    const uint8_t* (*get)(void* ctx, const char* name, size_t* len) = nullptr;
};

enum class Err : uint8_t { OK, USB, NO_PATCH, PATCH_VERSION, NO_SYSCFG, BAD_FILE };
inline const char* err_name(Err e) {
    switch (e) {
        case Err::OK: return "ok";
        case Err::USB: return "falha USB";
        case Err::NO_PATCH: return "patch ausente";
        case Err::PATCH_VERSION: return "patch de outra versao da ROM";
        case Err::NO_SYSCFG: return "sysconfig ausente";
        case Err::BAD_FILE: return "arquivo de firmware invalido";
    }
    return "?";
}

inline uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline bool get_state(const UsbOps& u, uint8_t& st) { return u.control_in && u.control_in(u.ctx, REQ_GETSTATE, 0, 0, &st, 1); }
inline bool get_version(const UsbOps& u, Version& v) {
    uint8_t b[HDR] = {};
    if (!u.control_in || !u.control_in(u.ctx, REQ_GETVERSION, 0, 0, b, HDR)) return false;
    v.rom = le32(b); v.build = le32(b + 4); v.ram = le32(b + 8); v.ref_clock = b[12];
    return true;
}

// prefixo + rom em 8 hex minusculos + sufixo (sem printf no kernel).
inline void make_name(char* out, const char* pre, uint32_t rom, const char* suf) {
    size_t n = 0;
    for (const char* s = pre; *s && n + 1 < NAME_LEN; ++s) out[n++] = *s;
    for (int i = 7; i >= 0 && n + 1 < NAME_LEN; --i) out[n++] = "0123456789abcdef"[(rom >> (i * 4)) & 0xF];
    for (const char* s = suf; *s && n + 1 < NAME_LEN; ++s) out[n++] = *s;
    out[n] = 0;
}
inline void patch_name(uint32_t rom, char out[NAME_LEN]) { make_name(out, "ar3k/AthrBT_0x", rom, ".dfu"); }
inline int clk_mhz(uint8_t ref) { return ref == 1 ? 40 : ref == 2 ? 19 : 26; }
inline void syscfg_name(uint32_t rom, uint8_t ref, char out[NAME_LEN]) {
    const int c = clk_mhz(ref);
    make_name(out, "ar3k/ramps_0x", rom, c == 40 ? "_40.dfu" : c == 19 ? "_19.dfu" : "_26.dfu");
}

// Envia um arquivo: cabecalho de 20 bytes por controle, o resto por bulk em blocos de 4096.
inline bool load_file(const UsbOps& u, const uint8_t* fw, size_t len) {
    if (!fw || len < HDR || !u.control_out || !u.bulk_out) return false;
    if (!u.control_out(u.ctx, REQ_DNLOAD, 0, 0, fw, HDR)) return false;
    for (size_t off = HDR; off < len;) {
        const size_t n = len - off < BULK ? len - off : BULK;
        if (!u.bulk_out(u.ctx, fw + off, static_cast<uint16_t>(n))) return false;
        off += n;
    }
    return true;
}

// Liga o AR3012: patch, sysconfig, modo normal, troca de PID. Pula o que o estado diz que ja foi feito.
inline Err bring_up(const UsbOps& u, const FwSource& src, Version* out_ver = nullptr) {
    uint8_t st = 0;
    Version v;
    char name[NAME_LEN];
    if (!get_state(u, st)) return Err::USB;
    if (!(st & PATCH_UPDATE)) {
        if (!get_version(u, v)) return Err::USB;
        patch_name(v.rom, name);
        size_t len = 0;
        const uint8_t* fw = src.get ? src.get(src.ctx, name, &len) : nullptr;
        if (!fw) return Err::NO_PATCH;
        if (len < HDR + 8) return Err::BAD_FILE;
        if (le32(fw + len - 8) != v.rom || le32(fw + len - 4) <= v.build) return Err::PATCH_VERSION;
        if (!load_file(u, fw, len)) return Err::USB;
    }
    if (!get_state(u, st)) return Err::USB;
    if (!(st & SYSCFG_UPDATE)) {
        if (!get_version(u, v)) return Err::USB;
        syscfg_name(v.rom, v.ref_clock, name);
        size_t len = 0;
        const uint8_t* fw = src.get ? src.get(src.ctx, name, &len) : nullptr;
        if (!fw) return Err::NO_SYSCFG;
        if (!load_file(u, fw, len)) return Err::USB;
    }
    if (!get_state(u, st)) return Err::USB;
    if ((st & MODE_MASK) != NORMAL_MODE && (!u.control_out || !u.control_out(u.ctx, REQ_SET_NORMAL, 0, 0, nullptr, 0)))
        return Err::USB;
    if (!u.control_out || !u.control_out(u.ctx, REQ_SWITCH_PID, 0, 0, nullptr, 0)) return Err::USB;
    if (out_ver) *out_ver = v;
    return Err::OK;
}

} // namespace ath3k
