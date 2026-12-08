#pragma once
// GiraOS Elite v1.11: captura de tela (Ctrl+Shift+3 tela inteira, Ctrl+Shift+4 janela em foco,
// Win+Shift+S, comando "captura"). PNG sem o ponteiro e sem a luz noturna/filtros
// (sai do backbuffer, como no macOS), em /usuarios/admin/Imagens/Capturas e, se houver
// volume gravavel, tambem em /disco/imagens/capturas.
#include "compositor.hpp"
#include "app_base.hpp"
#include "../kernel/image.hpp"

namespace scap {

struct Result { bool ok = false; bool persisted = false; int node = -1; int32_t w = 0, h = 0; size_t bytes = 0; char path[160] = ""; };

inline void two(char* s, uint32_t v, size_t cap) { if (v < 10) kstd::strcat_safe(s, "0", cap); kstd::cat_u64(s, v, cap); }

// Nome no estilo do macOS: "Captura 2026-12-05 as 20.31.07.png" (com sufixo -2, -3 se repetir).
inline void file_name(const wallclock::DateTime& dt, uint32_t dup, char* out, size_t cap, const char* prefix = "Captura ", const char* ext = ".png") {
    out[0] = 0;
    kstd::strcat_safe(out, prefix, cap); kstd::cat_u64(out, static_cast<uint64_t>(dt.year), cap); kstd::strcat_safe(out, "-", cap);
    two(out, dt.month, cap); kstd::strcat_safe(out, "-", cap); two(out, dt.day, cap); kstd::strcat_safe(out, " às ", cap);
    two(out, dt.hour, cap); kstd::strcat_safe(out, ".", cap); two(out, dt.minute, cap); kstd::strcat_safe(out, ".", cap); two(out, dt.second, cap);
    if (dup > 1) { kstd::strcat_safe(out, "-", cap); kstd::cat_u64(out, dup, cap); }
    kstd::strcat_safe(out, ext, cap);
}

// v1.12: grava bytes ja codificados com nome unico em user_dir (e copia em disk_dir no volume
// de boot, se gravavel). Usado pela captura (PNG) e pela gravacao de tela (GIF).
inline bool save_named(OmniFS& fs, const BootInfo* info, const char* user_dir, const char* disk_dir,
                       const char* prefix, const char* ext, const wallclock::DateTime& dt,
                       const uint8_t* data, size_t size, Result& res) {
    int dir = fs.mkdirs(OmniFS::ROOT, user_dir);
    if (dir < 0) return false;
    char name[96];
    for (uint32_t i = 1; i < 100; ++i) { file_name(dt, i, name, sizeof(name), prefix, ext); if (fs.find_child(dir, name) < 0) break; }
    res.node = fs.create_bin(dir, name, false, data, size);
    if (res.node < 0) return false;
    res.ok = true; res.bytes = size;
    kstd::strcpy_safe(res.path, user_dir, sizeof(res.path));
    kstd::strcat_safe(res.path, "/", sizeof(res.path));
    kstd::strcat_safe(res.path, name, sizeof(res.path));
    if (info && disk_dir && hal::can_write_boot_volume()) {
        int dd = fs.mkdirs(OmniFS::ROOT, disk_dir);
        int dn = dd >= 0 ? fs.create_bin(dd, name, false, data, size) : -1;
        res.persisted = dn >= 0 && persist_to_boot_volume(fs, info, dn);
    }
    return true;
}

// Captura o retangulo r (coordenadas logicas) do quadro atual.
inline Result capture(OmniFS& fs, const BootInfo* info, const Compositor& g, Rect r, const wallclock::DateTime& dt) {
    Result res;
    r = r.intersect(g.screen());
    if (r.w <= 0 || r.h <= 0 || !g.double_buffered()) return res;
    size_t n = static_cast<size_t>(r.w) * static_cast<size_t>(r.h);
    auto* px = static_cast<uint32_t*>(kmalloc(n * 4));
    if (!px) return res;
    for (int32_t y = 0; y < r.h; ++y)
        for (int32_t x = 0; x < r.w; ++x) px[static_cast<size_t>(y) * r.w + x] = g.pixel_raw(r.x + x, r.y + y) | 0xFF000000u;
    kbuf out;
    bool enc = img::encode_png(px, r.w, r.h, out);
    kfree(px);
    if (!enc) { out.release(); return res; }
    if (save_named(fs, info, "/usuarios/admin/Imagens/Capturas", "/disco/imagens/capturas", "Captura ", ".png", dt,
                   reinterpret_cast<const uint8_t*>(out.data), out.size, res)) { res.w = r.w; res.h = r.h; }
    out.release();
    return res;
}

}  // namespace scap

