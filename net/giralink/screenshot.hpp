#pragma once
// GiraLink L1 — screenshot (passo 9, PROTOCOL.md 4).
// Framebuffer GOP (0x00RRGGBB por pixel) -> JPEG q80 (jpeg::encode existe;
// a correcao do analisador: agent_spec.md 3.5 dizia que nao havia JPEG) com
// queda para q50 e, por ultimo, rgb565 cru declarado. Limite do protocolo:
// 512 KiB. O agente nunca envia framebuffer cru sem declarar o formato.
#include "../../include/types.hpp"
#include "../../kernel/heap.hpp"
#include "../../kernel/photo/jpeg.hpp"

namespace giralink {

inline constexpr size_t SCREENSHOT_MAX = 512 * 1024;  // PROTOCOL.md 3

enum class ShotFormat : uint8_t { JPEG = 0, RGB565 = 1 };

// Converte ARGB32 (0x00RRGGBB) para rgb565 little-endian, 2 bytes/px.
// Retorna bytes escritos ou 0 (buffer curto).
inline size_t rgb565_encode(const uint32_t* px, size_t count, uint8_t* out, size_t cap) {
    if (!px || !out || count * 2 > cap) return 0;
    for (size_t i = 0; i < count; ++i) {
        uint32_t p = px[i];
        uint16_t v = static_cast<uint16_t>((((p >> 16) & 0xFF) >> 3) << 11 |
                                           (((p >> 8) & 0xFF) >> 2) << 5 |
                                           ((p & 0xFF) >> 3));
        out[2 * i] = static_cast<uint8_t>(v & 0xFF);
        out[2 * i + 1] = static_cast<uint8_t>(v >> 8);
    }
    return count * 2;
}

struct ShotResult {
    ShotFormat format = ShotFormat::JPEG;
    int32_t    quality = 0;   // qualidade JPEG usada (0 = rgb565)
    size_t     bytes = 0;     // bytes em `out` (jpeg em kbuf, rgb565 em buf)
    bool       ok = false;
};

// Tenta JPEG na qualidade pedida (1..90; padrao 80), depois q50; se falhar
// ou estourar 512 KiB, cai para rgb565 (o chamador fornece `rgb` com
// w*h*2 bytes). `jpeg_out` e um kbuf do chamador (requer heap inicializado).
// Retorna o formato final.
inline ShotResult capture_shot(const uint32_t* px, int32_t w, int32_t h, int first_q,
                               kbuf& jpeg_out, uint8_t* rgb, size_t rgb_cap) {
    ShotResult r{};
    if (!px || w <= 0 || h <= 0) return r;
    if (first_q < 1) first_q = 1;
    if (first_q > 90) first_q = 90;
    const int tries[2] = {first_q, 50};
    for (int i = 0; i < 2; ++i) {
        int q = tries[i];
        if (i && q == tries[0]) continue;  // qualidade pedida ja era 50
        jpeg_out.clear();
        if (jpeg::encode(px, w, h, q, jpeg_out) && jpeg_out.size > 0 &&
            jpeg_out.size <= SCREENSHOT_MAX) {
            r.format = ShotFormat::JPEG;
            r.quality = q;
            r.bytes = jpeg_out.size;
            r.ok = true;
            return r;
        }
    }
    jpeg_out.clear();
    size_t n = rgb565_encode(px, static_cast<size_t>(w) * static_cast<size_t>(h), rgb, rgb_cap);
    if (n > 0) {
        r.format = ShotFormat::RGB565;
        r.quality = 0;
        r.bytes = n;
        r.ok = true;
    }
    return r;
}

} // namespace giralink
