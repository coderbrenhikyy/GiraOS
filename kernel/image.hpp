#pragma once
// Decodificadores de imagem do GiraOS Elite 1.0 (sem bibliotecas externas):
//   PNG  — todos os tipos de cor (cinza, RGB, paleta, cinza+alfa, RGBA),
//          profundidades 1/2/4/8/16, tRNS e entrelacamento Adam7;
//   BMP  — 8 (paleta), 24 e 32 bits, ascendente/descendente;
//   PPM  — P6 binario e P3 texto;  QOI — formato "Quite OK Image";
//   JPEG — baseline/progressivo (jpeg_decode.hpp);  GIF — 87a/89a, animado (gif.hpp).
// Saida: pixels 0xAARRGGBB alocados no KHeap (liberar com Image::release).
#include "archive.hpp"

namespace img {

struct Image {
    uint32_t* px = nullptr;
    int32_t   w = 0, h = 0;
    const char* format = "";
    bool has_alpha = false;
    void release() { if (px) kfree(px); px = nullptr; w = h = 0; }
};

constexpr int64_t MAX_PIXELS = 24LL * 1000 * 1000;

inline uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3]; }
inline uint32_t le32(const uint8_t* p) { return p[0] | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }
inline uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

inline bool dims_valid(uint64_t w, uint64_t h, uint64_t* out_pixels = nullptr, uint64_t* out_bytes = nullptr) {
    if (w == 0 || h == 0 || w > 32768u || h > 32768u) return false;
    uint64_t pixels = w * h;
    if (pixels == 0 || pixels > static_cast<uint64_t>(MAX_PIXELS)) return false;
    uint64_t bytes = pixels * 4u;
    if (bytes / 4u != pixels || bytes > static_cast<uint64_t>(MAX_PIXELS) * 4u) return false;
    if (out_pixels) *out_pixels = pixels;
    if (out_bytes) *out_bytes = bytes;
    return true;
}

inline bool alloc(Image& im, int64_t w, int64_t h, const char** err) {
    uint64_t bytes = 0;
    if (w <= 0 || h <= 0 || !dims_valid(static_cast<uint64_t>(w), static_cast<uint64_t>(h), nullptr, &bytes)) {
        if (err) *err = "dimensoes invalidas ou grandes demais";
        return false;
    }
    im.px = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(bytes)));
    if (!im.px) { if (err) *err = "memoria insuficiente"; return false; }
    im.w = static_cast<int32_t>(w); im.h = static_cast<int32_t>(h);
    return true;
}

// ------------------------------------------------------------------ PNG
inline uint8_t paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
    return static_cast<uint8_t>(pb <= pc ? b : c);
}

inline bool png_unfilter(uint8_t* data, size_t avail, int32_t w, int32_t h, int32_t bpp_bits, int32_t bpp_bytes, size_t& consumed) {
    if (w <= 0 || h <= 0 || bpp_bits <= 0 || bpp_bytes <= 0) return false;
    uint64_t row_bits = static_cast<uint64_t>(w) * static_cast<uint64_t>(bpp_bits);
    uint64_t stride64 = (row_bits + 7u) / 8u;
    uint64_t need64 = (stride64 + 1u) * static_cast<uint64_t>(h);
    if (need64 > avail) return false;
    size_t stride = static_cast<size_t>(stride64);
    size_t need = static_cast<size_t>(need64);
    uint8_t* prev = nullptr;
    for (int32_t y = 0; y < h; ++y) {
        uint8_t* row = data + static_cast<size_t>(y) * (stride + 1);
        uint8_t ft = row[0];
        uint8_t* cur = row + 1;
        for (size_t x = 0; x < stride; ++x) {
            int a = x >= static_cast<size_t>(bpp_bytes) ? cur[x - bpp_bytes] : 0;
            int b = prev ? prev[x] : 0;
            int c = (prev && x >= static_cast<size_t>(bpp_bytes)) ? prev[x - bpp_bytes] : 0;
            switch (ft) {
                case 0: break;
                case 1: cur[x] = static_cast<uint8_t>(cur[x] + a); break;
                case 2: cur[x] = static_cast<uint8_t>(cur[x] + b); break;
                case 3: cur[x] = static_cast<uint8_t>(cur[x] + ((a + b) >> 1)); break;
                case 4: cur[x] = static_cast<uint8_t>(cur[x] + paeth(a, b, c)); break;
                default: return false;
            }
        }
        prev = cur;
    }
    consumed = need;
    return true;
}

struct PngInfo { int32_t w, h, depth, ctype, channels; uint32_t pal[256]; int32_t npal; bool trns_key; uint16_t tr, tg, tb; };

inline uint32_t png_pixel(const PngInfo& in, const uint8_t* row, int32_t x) {
    auto sample = [&](int ch) -> uint32_t {
        if (in.depth == 8) return row[x * in.channels + ch];
        if (in.depth == 16) return row[(x * in.channels + ch) * 2]; // byte mais significativo
        int32_t bit = x * in.depth;
        uint32_t v = (row[bit >> 3] >> (8 - in.depth - (bit & 7))) & ((1u << in.depth) - 1);
        if (in.ctype == 3) return v;
        return v * 255 / ((1u << in.depth) - 1);
    };
    auto raw16 = [&](int ch) -> uint16_t {
        if (in.depth == 16) return static_cast<uint16_t>((row[(x * in.channels + ch) * 2] << 8) | row[(x * in.channels + ch) * 2 + 1]);
        if (in.depth == 8) return row[x * in.channels + ch];
        int32_t bit = x * in.depth;
        return static_cast<uint16_t>((row[bit >> 3] >> (8 - in.depth - (bit & 7))) & ((1u << in.depth) - 1));
    };
    uint32_t r, g, b, a = 255;
    switch (in.ctype) {
        case 0: r = g = b = sample(0); if (in.trns_key && raw16(0) == in.tr) a = 0; break;
        case 2: r = sample(0); g = sample(1); b = sample(2); if (in.trns_key && raw16(0) == in.tr && raw16(1) == in.tg && raw16(2) == in.tb) a = 0; break;
        case 3: { uint32_t i = sample(0); return i < static_cast<uint32_t>(in.npal) ? in.pal[i] : 0xFF000000u; }
        case 4: r = g = b = sample(0); a = sample(1); break;
        default: r = sample(0); g = sample(1); b = sample(2); a = sample(3); break;
    }
    return (a << 24) | (r << 16) | (g << 8) | b;
}

inline bool decode_png(const uint8_t* d, size_t n, Image& im, const char** err) {
    static constexpr uint8_t SIG[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n < 33 || memcmp(d, SIG, 8) != 0) { if (err) *err = "assinatura PNG invalida"; return false; }
    PngInfo in{};
    int interlace = 0;
    kbuf idat;
    size_t p = 8;
    bool have_hdr = false;
    while (p + 12 <= n) {
        uint32_t len = be32(d + p);
        const uint8_t* type = d + p + 4;
        if (len > n - p - 12) { if (err) *err = "bloco PNG truncado"; idat.release(); return false; }
        const uint8_t* body = d + p + 8;
        uint32_t crc = be32(body + len);
        if (archive::crc32(d + p + 4, len + 4) != crc) { if (err) *err = "CRC de bloco PNG invalido"; idat.release(); return false; }
        if (memcmp(type, "IHDR", 4) == 0) {
            if (len != 13) { if (err) *err = "IHDR PNG invalido"; idat.release(); return false; }
            uint32_t rw = be32(body), rh = be32(body + 4);
            if (!dims_valid(rw, rh)) { if (err) *err = "dimensoes PNG invalidas ou grandes demais"; idat.release(); return false; }
            in.w = static_cast<int32_t>(rw); in.h = static_cast<int32_t>(rh);
            in.depth = body[8]; in.ctype = body[9]; interlace = body[12];
            if (body[10] != 0 || body[11] != 0 || interlace > 1) { if (err) *err = "metodo PNG desconhecido"; idat.release(); return false; }
            static constexpr int CH[7] = {1, 0, 3, 1, 2, 0, 4};
            if (in.ctype > 6 || CH[in.ctype] == 0) { if (err) *err = "tipo de cor PNG invalido"; idat.release(); return false; }
            in.channels = CH[in.ctype];
            bool okd = in.depth == 8 || in.depth == 16 || ((in.ctype == 0 || in.ctype == 3) && (in.depth == 1 || in.depth == 2 || in.depth == 4));
            if (!okd || (in.ctype == 3 && in.depth == 16)) { if (err) *err = "profundidade PNG invalida"; idat.release(); return false; }
            have_hdr = true;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            in.npal = static_cast<int32_t>(kstd::min_u64(256, len / 3));
            for (int32_t i = 0; i < in.npal; ++i) in.pal[i] = 0xFF000000u | (static_cast<uint32_t>(body[i * 3]) << 16) | (static_cast<uint32_t>(body[i * 3 + 1]) << 8) | body[i * 3 + 2];
        } else if (memcmp(type, "tRNS", 4) == 0) {
            if (in.ctype == 3) { for (uint32_t i = 0; i < len && i < 256; ++i) in.pal[i] = (in.pal[i] & 0x00FFFFFFu) | (static_cast<uint32_t>(body[i]) << 24); }
            else if (in.ctype == 0 && len >= 2) { in.trns_key = true; in.tr = static_cast<uint16_t>((body[0] << 8) | body[1]); }
            else if (in.ctype == 2 && len >= 6) { in.trns_key = true; in.tr = static_cast<uint16_t>((body[0] << 8) | body[1]); in.tg = static_cast<uint16_t>((body[2] << 8) | body[3]); in.tb = static_cast<uint16_t>((body[4] << 8) | body[5]); }
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (len > (64u << 20) || idat.size > (64u << 20) - len) { if (err) *err = "IDAT PNG grande demais"; idat.release(); return false; }
            if (!idat.append(body, len)) { if (err) *err = "memoria insuficiente"; idat.release(); return false; }
        } else if (memcmp(type, "IEND", 4) == 0) break;
        p += 12 + len;
    }
    if (!have_hdr || !idat.size) { if (err) *err = "PNG sem IHDR/IDAT"; idat.release(); return false; }
    kbuf raw;
    const char* zerr = nullptr;
    if (!archive::zlib_decompress(reinterpret_cast<const uint8_t*>(idat.data), idat.size, raw, &zerr)) { if (err) *err = zerr ? zerr : "zlib invalido"; idat.release(); raw.release(); return false; }
    idat.release();
    if (!alloc(im, in.w, in.h, err)) { raw.release(); return false; }
    int32_t bits = in.depth * in.channels;
    int32_t bpp = kstd::max_i32(1, bits / 8);
    auto* data = reinterpret_cast<uint8_t*>(raw.data);
    size_t avail = raw.size, off = 0, used = 0;
    bool ok = true;
    if (!interlace) {
        ok = png_unfilter(data, avail, in.w, in.h, bits, bpp, used);
        size_t stride = (static_cast<size_t>(in.w) * bits + 7) / 8;
        for (int32_t y = 0; ok && y < in.h; ++y) {
            const uint8_t* row = data + y * (stride + 1) + 1;
            for (int32_t x = 0; x < in.w; ++x) im.px[static_cast<size_t>(y) * in.w + x] = png_pixel(in, row, x);
        }
    } else {
        static constexpr int X0[7] = {0, 4, 0, 2, 0, 1, 0}, Y0[7] = {0, 0, 4, 0, 2, 0, 1}, DX[7] = {8, 8, 4, 4, 2, 2, 1}, DY[7] = {8, 8, 8, 4, 4, 2, 2};
        for (int pass = 0; ok && pass < 7; ++pass) {
            int32_t pw = (in.w - X0[pass] + DX[pass] - 1) / DX[pass], ph = (in.h - Y0[pass] + DY[pass] - 1) / DY[pass];
            if (pw <= 0 || ph <= 0) continue;
            ok = png_unfilter(data + off, avail - off, pw, ph, bits, bpp, used);
            if (!ok) break;
            size_t stride = (static_cast<size_t>(pw) * bits + 7) / 8;
            for (int32_t y = 0; y < ph; ++y) {
                const uint8_t* row = data + off + y * (stride + 1) + 1;
                for (int32_t x = 0; x < pw; ++x)
                    im.px[static_cast<size_t>(Y0[pass] + y * DY[pass]) * in.w + X0[pass] + x * DX[pass]] = png_pixel(in, row, x);
            }
            off += used;
        }
    }
    raw.release();
    if (!ok) { if (err) *err = "dados PNG corrompidos"; im.release(); return false; }
    im.format = interlace ? "PNG (Adam7)" : "PNG";
    im.has_alpha = in.ctype == 4 || in.ctype == 6 || in.trns_key || in.ctype == 3;
    return true;
}

// ------------------------------------------------------------------ BMP
inline bool decode_bmp(const uint8_t* d, size_t n, Image& im, const char** err) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') { if (err) *err = "BMP invalido"; return false; }
    uint32_t off = le32(d + 10), hs = le32(d + 14);
    if (hs < 40 || hs > n - 14) { if (err) *err = "cabecalho BMP nao suportado"; return false; }
    int32_t w = static_cast<int32_t>(le32(d + 18)), h = static_cast<int32_t>(le32(d + 22));
    uint16_t bpp = le16(d + 28);
    uint32_t comp = le32(d + 30);
    // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-03: h == INT32_MIN (-2147483648) fazia -h estourar int com
    // sinal (UB, confirmado por UBSan). Largura negativa tambem e invalida
    // no BMP e so era barrada depois, apos o calculo de stride com size_t.
    if (w <= 0 || h == 0 || h == -2147483647 - 1) { if (err) *err = "dimensoes BMP invalidas"; return false; }
    bool top_down = h < 0;
    if (h < 0) h = -h;
    if (!dims_valid(static_cast<uint64_t>(w), static_cast<uint64_t>(h))) { if (err) *err = "dimensoes BMP invalidas ou grandes demais"; return false; }
    if ((bpp != 24 && bpp != 32 && bpp != 8) || (comp != 0 && !(comp == 3 && bpp == 32))) { if (err) *err = "BMP comprimido ou de profundidade nao suportada"; return false; }
    uint64_t stride64 = ((static_cast<uint64_t>(w) * static_cast<uint64_t>(bpp) + 31u) / 32u) * 4u;
    uint64_t need64 = stride64 * static_cast<uint64_t>(h);
    if (off > n || need64 > static_cast<uint64_t>(n - off)) { if (err) *err = "BMP truncado"; return false; }
    size_t stride = static_cast<size_t>(stride64);
    if (!alloc(im, w, h, err)) return false;
    size_t pal_off = 14u + static_cast<size_t>(hs);
    const uint8_t* pal = d + pal_off;
    for (int32_t y = 0; y < h; ++y) {
        const uint8_t* row = d + off + static_cast<size_t>(top_down ? y : h - 1 - y) * stride;
        uint32_t* out = im.px + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int32_t x = 0; x < w; ++x) {
            if (bpp == 24) out[x] = 0xFF000000u | (static_cast<uint32_t>(row[x * 3 + 2]) << 16) | (static_cast<uint32_t>(row[x * 3 + 1]) << 8) | row[x * 3];
            else if (bpp == 32) out[x] = 0xFF000000u | (static_cast<uint32_t>(row[x * 4 + 2]) << 16) | (static_cast<uint32_t>(row[x * 4 + 1]) << 8) | row[x * 4];
            else {
                size_t i = row[x];
                if (pal_off > n || i * 4u + 4u > n - pal_off) { out[x] = 0xFF000000u; continue; }
                out[x] = 0xFF000000u | (static_cast<uint32_t>(pal[i * 4 + 2]) << 16) | (static_cast<uint32_t>(pal[i * 4 + 1]) << 8) | pal[i * 4];
            }
        }
    }
    im.format = "BMP";
    return true;
}

// ------------------------------------------------------------------ PPM
inline bool decode_ppm(const uint8_t* d, size_t n, Image& im, const char** err) {
    if (n < 8 || d[0] != 'P' || (d[1] != '6' && d[1] != '3')) { if (err) *err = "PPM invalido"; return false; }
    bool ascii = d[1] == '3';
    size_t p = 2;
    auto num = [&](int64_t& v) {
        for (;;) {
            while (p < n && (d[p] == ' ' || d[p] == '\n' || d[p] == '\r' || d[p] == '\t')) ++p;
            if (p < n && d[p] == '#') { while (p < n && d[p] != '\n') ++p; continue; }
            break;
        }
        v = 0;
        bool any = false;
        while (p < n && d[p] >= '0' && d[p] <= '9') { v = v * 10 + (d[p++] - '0'); any = true; if (v > 1000000) return false; }
        return any;
    };
    int64_t w, h, mx;
    if (!num(w) || !num(h) || !num(mx) || mx <= 0 || mx > 255) { if (err) *err = "cabecalho PPM invalido"; return false; }
    uint64_t pixels = 0;
    if (w <= 0 || h <= 0 || !dims_valid(static_cast<uint64_t>(w), static_cast<uint64_t>(h), &pixels)) { if (err) *err = "dimensoes PPM invalidas ou grandes demais"; return false; }
    ++p;
    if (!ascii && pixels * 3u > static_cast<uint64_t>(n - kstd::min_u64(p, n))) { if (err) *err = "PPM truncado"; return false; }
    if (!alloc(im, w, h, err)) return false;
    for (int64_t i = 0; i < w * h; ++i) {
        uint32_t c[3];
        for (int k = 0; k < 3; ++k) {
            if (ascii) { int64_t v; if (!num(v)) { im.release(); if (err) *err = "PPM truncado"; return false; } c[k] = static_cast<uint32_t>(v * 255 / mx); }
            else c[k] = static_cast<uint32_t>(d[p + i * 3 + k]) * 255 / static_cast<uint32_t>(mx);
        }
        im.px[i] = 0xFF000000u | (c[0] << 16) | (c[1] << 8) | c[2];
    }
    im.format = "PPM";
    return true;
}

// ------------------------------------------------------------------ QOI
inline bool decode_qoi(const uint8_t* d, size_t n, Image& im, const char** err) {
    if (n < 22 || memcmp(d, "qoif", 4) != 0) { if (err) *err = "QOI invalido"; return false; }
    uint64_t w64 = be32(d + 4), h64 = be32(d + 8);
    uint64_t total = 0;
    if (!dims_valid(w64, h64, &total)) { if (err) *err = "dimensoes QOI invalidas ou grandes demais"; return false; }
    if (!alloc(im, static_cast<int64_t>(w64), static_cast<int64_t>(h64), err)) return false;
    uint32_t idx[64]{};
    uint8_t r = 0, g = 0, b = 0, a = 255;
    size_t p = 14;
    uint64_t i = 0;
    while (i < total) {
        if (p >= n) break;
        uint8_t b1 = p < n ? d[p++] : 0;
        int run = 0;
        if (b1 == 0xFE && p + 3 <= n) { r = d[p]; g = d[p + 1]; b = d[p + 2]; p += 3; }
        else if (b1 == 0xFF && p + 4 <= n) { r = d[p]; g = d[p + 1]; b = d[p + 2]; a = d[p + 3]; p += 4; }
        else if ((b1 & 0xC0) == 0x00) { uint32_t c = idx[b1]; a = static_cast<uint8_t>(c >> 24); r = static_cast<uint8_t>(c >> 16); g = static_cast<uint8_t>(c >> 8); b = static_cast<uint8_t>(c); }
        else if ((b1 & 0xC0) == 0x40) { r = static_cast<uint8_t>(r + ((b1 >> 4) & 3) - 2); g = static_cast<uint8_t>(g + ((b1 >> 2) & 3) - 2); b = static_cast<uint8_t>(b + (b1 & 3) - 2); }
        else if ((b1 & 0xC0) == 0x80 && p < n) { int dg = (b1 & 0x3F) - 32; uint8_t b2 = d[p++]; r = static_cast<uint8_t>(r + dg - 8 + ((b2 >> 4) & 15)); g = static_cast<uint8_t>(g + dg); b = static_cast<uint8_t>(b + dg - 8 + (b2 & 15)); }
        else if ((b1 & 0xC0) == 0xC0) run = b1 & 0x3F;
        else break;
        uint32_t c = (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | b;
        idx[(r * 3 + g * 5 + b * 7 + a * 11) % 64] = c;
        for (int k = 0; k <= run && i < total; ++k) im.px[i++] = c;
    }
    if (i < total) { im.release(); if (err) *err = "QOI truncado"; return false; }
    im.format = "QOI";
    im.has_alpha = true;
    return true;
}

} // namespace img
#include "jpeg_decode.hpp"
#include "gif.hpp"
#include "gif_enc.hpp"
namespace img {

inline bool is_image_name(const char* name) {
    return archive::ends_with_ci(name, ".png") || archive::ends_with_ci(name, ".bmp") || archive::ends_with_ci(name, ".ppm") || archive::ends_with_ci(name, ".qoi") ||
           archive::ends_with_ci(name, ".jpg") || archive::ends_with_ci(name, ".jpeg") || archive::ends_with_ci(name, ".gif");
}
inline bool is_gif(const uint8_t* d, size_t n) { return n >= 6 && (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0); }

inline bool sniff(const uint8_t* d, size_t n) {
    return (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') || (n >= 2 && d[0] == 'B' && d[1] == 'M') ||
           (n >= 2 && d[0] == 'P' && (d[1] == '6' || d[1] == '3')) || (n >= 4 && memcmp(d, "qoif", 4) == 0) ||
           (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) || is_gif(d, n);
}

inline bool decode(const uint8_t* d, size_t n, Image& im, const char** err) {
    im.release();
    if (n >= 8 && d[0] == 0x89 && d[1] == 'P') return decode_png(d, n, im, err);
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return decode_bmp(d, n, im, err);
    if (n >= 2 && d[0] == 'P') return decode_ppm(d, n, im, err);
    if (n >= 4 && memcmp(d, "qoif", 4) == 0) return decode_qoi(d, n, im, err);
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return decode_jpeg(d, n, im, err);
    if (is_gif(d, n)) return decode_gif(d, n, im, err);
    if (err) *err = "formato de imagem nao reconhecido (PNG, JPEG, GIF, BMP, PPM, QOI)";
    return false;
}

// BMP 24 bits (gravacao do app Desenho).
inline bool encode_bmp(const uint32_t* px, int32_t w, int32_t h, kbuf& out) {
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    size_t stride = ((static_cast<size_t>(w) * 3 + 3) / 4) * 4;
    size_t size = 54 + stride * static_cast<size_t>(h);
    out.clear();
    if (!out.reserve(size)) return false;
    uint8_t hdr[54] = {'B', 'M'};
    auto w32 = [&](int o, uint32_t v) { hdr[o] = static_cast<uint8_t>(v); hdr[o + 1] = static_cast<uint8_t>(v >> 8); hdr[o + 2] = static_cast<uint8_t>(v >> 16); hdr[o + 3] = static_cast<uint8_t>(v >> 24); };
    w32(2, static_cast<uint32_t>(size)); w32(10, 54); w32(14, 40); w32(18, static_cast<uint32_t>(w)); w32(22, static_cast<uint32_t>(h));
    hdr[26] = 1; hdr[28] = 24; w32(34, static_cast<uint32_t>(stride * h)); w32(38, 2835); w32(42, 2835);
    out.append(hdr, 54);
    uint8_t row[3 * 8192 + 4];
    if (w > 8192) return false;
    for (int32_t y = h - 1; y >= 0; --y) {
        memset(row, 0, stride);
        for (int32_t x = 0; x < w; ++x) { uint32_t p = px[static_cast<size_t>(y) * w + x]; row[x * 3] = static_cast<uint8_t>(p); row[x * 3 + 1] = static_cast<uint8_t>(p >> 8); row[x * 3 + 2] = static_cast<uint8_t>(p >> 16); }
        out.append(row, stride);
    }
    return true;
}
// PNG RGB 8 bits (Lume, exportacao): filtro escolhido por linha (menor soma
// de |residuo|, a heuristica usual) e zlib com DEFLATE de Huffman fixo.
inline bool encode_png(const uint32_t* px, int32_t w, int32_t h, kbuf& out) {
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return false;
    size_t stride = static_cast<size_t>(w) * 3;
    kbuf raw;
    if (!raw.reserve((stride + 1) * static_cast<size_t>(h))) return false;
    uint8_t* cur = static_cast<uint8_t*>(kmalloc(stride));
    uint8_t* prv = static_cast<uint8_t*>(kmalloc(stride));
    uint8_t* cand = static_cast<uint8_t*>(kmalloc(stride * 5));
    bool ok = cur && prv && cand;
    if (ok) memset(prv, 0, stride);
    for (int32_t y = 0; ok && y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
            cur[x * 3] = static_cast<uint8_t>(p >> 16); cur[x * 3 + 1] = static_cast<uint8_t>(p >> 8); cur[x * 3 + 2] = static_cast<uint8_t>(p);
        }
        uint64_t best_sum = ~0ull;
        int best = 0;
        for (int f = 0; f < 5; ++f) {
            uint8_t* o = cand + stride * static_cast<size_t>(f);
            uint64_t sum = 0;
            for (size_t i = 0; i < stride; ++i) {
                int a = i >= 3 ? cur[i - 3] : 0, b = prv[i], c = i >= 3 ? prv[i - 3] : 0;
                int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? b : f == 3 ? (a + b) / 2 : paeth(a, b, c);
                o[i] = static_cast<uint8_t>(cur[i] - pred);
                sum += o[i] < 128 ? o[i] : 256 - o[i];
            }
            if (sum < best_sum) { best_sum = sum; best = f; }
        }
        raw.push(static_cast<char>(best));
        raw.append(cand + stride * static_cast<size_t>(best), stride);
        uint8_t* t = prv; prv = cur; cur = t;
    }
    if (cur) kfree(cur);
    if (prv) kfree(prv);
    if (cand) kfree(cand);
    kbuf z;
    ok = ok && archive::zlib_compress(reinterpret_cast<const uint8_t*>(raw.data), raw.size, z);
    raw.release();
    out.clear();
    auto chunk = [&](const char* type, const uint8_t* d, size_t n) {
        uint8_t len[4] = {static_cast<uint8_t>(n >> 24), static_cast<uint8_t>(n >> 16), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(n)};
        out.append(len, 4);
        out.append(type, 4);
        if (n) out.append(d, n);
        uint32_t crc = archive::crc32_update(archive::crc32_update(0, reinterpret_cast<const uint8_t*>(type), 4), d, n);
        uint8_t c[4] = {static_cast<uint8_t>(crc >> 24), static_cast<uint8_t>(crc >> 16), static_cast<uint8_t>(crc >> 8), static_cast<uint8_t>(crc)};
        out.append(c, 4);
    };
    if (ok) {
        static constexpr uint8_t SIG[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
        out.append(SIG, 8);
        uint8_t ihdr[13] = {static_cast<uint8_t>(w >> 24), static_cast<uint8_t>(w >> 16), static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w),
                            static_cast<uint8_t>(h >> 24), static_cast<uint8_t>(h >> 16), static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h), 8, 2, 0, 0, 0};
        chunk("IHDR", ihdr, 13);
        chunk("IDAT", reinterpret_cast<const uint8_t*>(z.data), z.size);
        chunk("IEND", nullptr, 0);
    }
    z.release();
    return ok;
}

// QOI (qoiformat.org), RGB.
inline bool encode_qoi(const uint32_t* px, int32_t w, int32_t h, kbuf& out) {
    uint64_t bytes = 0;
    if (w <= 0 || h <= 0 || !dims_valid(static_cast<uint64_t>(w), static_cast<uint64_t>(h), nullptr, &bytes)) return false;
    out.clear();
    if (!out.reserve(14 + static_cast<size_t>(bytes) + 8)) return false;
    uint8_t hdr[14] = {'q', 'o', 'i', 'f', static_cast<uint8_t>(w >> 24), static_cast<uint8_t>(w >> 16), static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w),
                       static_cast<uint8_t>(h >> 24), static_cast<uint8_t>(h >> 16), static_cast<uint8_t>(h >> 8), static_cast<uint8_t>(h), 3, 0};
    out.append(hdr, 14);
    uint32_t index[64] = {};
    uint32_t prev = 0xFF000000u;
    int run = 0;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    for (size_t i = 0; i < n; ++i) {
        uint32_t p = px[i] | 0xFF000000u;
        if (p == prev) {
            if (++run == 62 || i + 1 == n) { out.push(static_cast<char>(0xC0 | (run - 1))); run = 0; }
            continue;
        }
        if (run) { out.push(static_cast<char>(0xC0 | (run - 1))); run = 0; }
        uint32_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        uint32_t hi = (r * 3 + g * 5 + b * 7 + 255 * 11) % 64;
        if (index[hi] == p) { out.push(static_cast<char>(hi)); }
        else {
            index[hi] = p;
            int dr = static_cast<int>(r) - static_cast<int>((prev >> 16) & 255);
            int dg = static_cast<int>(g) - static_cast<int>((prev >> 8) & 255);
            int db = static_cast<int>(b) - static_cast<int>(prev & 255);
            dr = static_cast<int8_t>(dr); dg = static_cast<int8_t>(dg); db = static_cast<int8_t>(db);
            int dr_dg = dr - dg, db_dg = db - dg;
            if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1)
                out.push(static_cast<char>(0x40 | ((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2)));
            else if (dg >= -32 && dg <= 31 && dr_dg >= -8 && dr_dg <= 7 && db_dg >= -8 && db_dg <= 7) {
                out.push(static_cast<char>(0x80 | (dg + 32)));
                out.push(static_cast<char>(((dr_dg + 8) << 4) | (db_dg + 8)));
            } else {
                uint8_t rgb[4] = {0xFE, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)};
                out.append(rgb, 4);
            }
        }
        prev = p;
    }
    static constexpr uint8_t END[8] = {0, 0, 0, 0, 0, 0, 0, 1};
    out.append(END, 8);
    return true;
}

// PPM binario (P6).
inline bool encode_ppm(const uint32_t* px, int32_t w, int32_t h, kbuf& out) {
    if (w <= 0 || h <= 0) return false;
    out.clear();
    out.append("P6\n"); out.append_u64(static_cast<uint64_t>(w)); out.push(' '); out.append_u64(static_cast<uint64_t>(h)); out.append("\n255\n");
    for (size_t i = 0, n = static_cast<size_t>(w) * static_cast<size_t>(h); i < n; ++i) {
        uint8_t rgb[3] = {static_cast<uint8_t>(px[i] >> 16), static_cast<uint8_t>(px[i] >> 8), static_cast<uint8_t>(px[i])};
        if (!out.append(rgb, 3)) return false;
    }
    return true;
}
} // namespace img

