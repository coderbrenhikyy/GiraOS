#pragma once
// Perfil do usuario (v1.2): nome, iniciais e foto.
//
// A foto e guardada quadrada (256 x 256, 0xFFRRGGBB) e desenhada redonda em
// qualquer tamanho: reducao por media de area (sem serrilhado) e mascara
// circular com antialias por supersampling 4 x 4 (sem raiz quadrada). Cada
// tamanho fica em cache ate a foto mudar.
//
// Arquivo: /disco/usuario/foto.bmp (BMP 24 bits). Gravado de volta no volume
// de boot quando o firmware permite (modo firmware); no modo nativo vale ate
// desligar.
#include "app_base.hpp"
#include "../kernel/image.hpp"

struct UserProfile {
    static constexpr int SIZE = 256;
    static constexpr const char* DIR = "/disco/usuario";
    static constexpr const char* FILE = "foto.bmp";

    char     name[48] = "Administrador";
    char     initials[4] = "AD";
    uint32_t version = 0;                       // muda a cada foto nova (invalida caches)

    bool has_photo() const { return photo_ != nullptr; }
    const uint32_t* photo() const { return photo_; }

    // Copia uma foto SIZE x SIZE.
    bool set_photo(const uint32_t* px) {
        if (!photo_) photo_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * SIZE * SIZE));
        if (!photo_) return false;
        for (int i = 0; i < SIZE * SIZE; ++i) photo_[i] = px[i] | 0xFF000000u;
        ++version;
        drop_cache();
        return true;
    }
    void clear_photo() {
        if (photo_) kfree(photo_);
        photo_ = nullptr;
        ++version;
        drop_cache();
    }

    // Recorte quadrado (cx, cy = centro; side = lado, em pixels da origem) -> SIZE x SIZE.
    static void crop_square(const img::Image& src, int32_t cx, int32_t cy, int32_t side, uint32_t* out) {
        int32_t x0 = cx - side / 2, y0 = cy - side / 2;
        for (int32_t y = 0; y < SIZE; ++y) {
            int32_t sy0 = y0 + static_cast<int32_t>(static_cast<int64_t>(y) * side / SIZE);
            int32_t sy1 = y0 + static_cast<int32_t>(static_cast<int64_t>(y + 1) * side / SIZE);
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (int32_t x = 0; x < SIZE; ++x) {
                int32_t sx0 = x0 + static_cast<int32_t>(static_cast<int64_t>(x) * side / SIZE);
                int32_t sx1 = x0 + static_cast<int32_t>(static_cast<int64_t>(x + 1) * side / SIZE);
                if (sx1 <= sx0) sx1 = sx0 + 1;
                uint32_t r = 0, g = 0, b = 0, n = 0;
                for (int32_t yy = sy0; yy < sy1; ++yy) {
                    int32_t cyy = kstd::clamp_i32(yy, 0, src.h - 1);
                    for (int32_t xx = sx0; xx < sx1; ++xx) {
                        uint32_t p = src.px[static_cast<size_t>(cyy) * static_cast<size_t>(src.w) + static_cast<size_t>(kstd::clamp_i32(xx, 0, src.w - 1))];
                        r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; ++n;
                    }
                }
                out[y * SIZE + x] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
            }
        }
    }

    // Foto redonda no tamanho pedido (ARGB com alfa = mascara). nullptr sem foto.
    const uint32_t* circle(int32_t size) {
        if (!photo_ || size <= 0 || size > 1024) return nullptr;
        for (auto& c : cache_) if (c.px && c.size == size && c.version == version) return c.px;
        Cache* slot = &cache_[0];
        for (auto& c : cache_) if (!c.px) { slot = &c; break; }
        if (slot->px) kfree(slot->px);
        slot->px = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(size) * static_cast<size_t>(size)));
        if (!slot->px) return nullptr;
        slot->size = size;
        slot->version = version;
        int64_t r2 = static_cast<int64_t>(size) * size * 4;      // raio^2 em unidades de 1/4 de pixel (x16)
        for (int32_t y = 0; y < size; ++y) {
            for (int32_t x = 0; x < size; ++x) {
                int cover = 0;                                  // 4 x 4 amostras dentro do circulo
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        int64_t dx = static_cast<int64_t>(x) * 8 + sx * 2 + 1 - static_cast<int64_t>(size) * 4;
                        int64_t dy = static_cast<int64_t>(y) * 8 + sy * 2 + 1 - static_cast<int64_t>(size) * 4;
                        if (dx * dx + dy * dy <= r2 * 4) ++cover;
                    }
                uint32_t a = static_cast<uint32_t>(cover * 255 / 16);
                // amostra da foto por media de area
                int32_t sx0 = x * SIZE / size, sx1 = kstd::max_i32(sx0 + 1, (x + 1) * SIZE / size);
                int32_t sy0 = y * SIZE / size, sy1 = kstd::max_i32(sy0 + 1, (y + 1) * SIZE / size);
                uint32_t rr = 0, gg = 0, bb = 0, n = 0;
                for (int32_t yy = sy0; yy < sy1 && yy < SIZE; ++yy)
                    for (int32_t xx = sx0; xx < sx1 && xx < SIZE; ++xx) {
                        uint32_t p = photo_[yy * SIZE + xx];
                        rr += (p >> 16) & 255; gg += (p >> 8) & 255; bb += p & 255; ++n;
                    }
                if (!n) n = 1;
                slot->px[static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)] = (a << 24) | ((rr / n) << 16) | ((gg / n) << 8) | (bb / n);
            }
        }
        return slot->px;
    }

    bool save(OmniFS& fs, const BootInfo* info) {
        int dir = fs.mkdirs(OmniFS::ROOT, DIR);
        if (dir < 0) return false;
        int n = fs.find_child(dir, FILE);
        if (!photo_) { if (n >= 0) fs.remove(n); return true; }
        kbuf bmp;
        bool ok = img::encode_bmp(photo_, SIZE, SIZE, bmp);
        if (ok) {
            if (n < 0) n = fs.create(dir, FILE, false, "");
            ok = n >= 0 && fs.write_bin(n, bmp.data, bmp.size, false) == FsError::OK;
            if (ok) persist_to_boot_volume(fs, info, n);
        }
        bmp.release();
        return ok;
    }

    // Le a foto salva (qualquer tamanho: recorta o centro e ajusta para SIZE).
    bool load(OmniFS& fs) {
        int dir = fs.resolve(DIR, OmniFS::ROOT);
        int n = dir >= 0 ? fs.find_child(dir, FILE) : -1;
        if (n < 0) return false;
        const OmniNode& nd = fs.node(n);
        img::Image im;
        if (!img::decode(reinterpret_cast<const uint8_t*>(nd.content), static_cast<size_t>(nd.size_bytes), im, nullptr)) return false;
        uint32_t* tmp = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * SIZE * SIZE));
        bool ok = tmp != nullptr;
        if (ok) {
            crop_square(im, im.w / 2, im.h / 2, kstd::min_i32(im.w, im.h), tmp);
            ok = set_photo(tmp);
            kfree(tmp);
        }
        im.release();
        return ok;
    }

private:
    struct Cache { uint32_t* px = nullptr; int32_t size = 0; uint32_t version = 0; };
    void drop_cache() { for (auto& c : cache_) { if (c.px) kfree(c.px); c = Cache{}; } }
    uint32_t* photo_ = nullptr;
    Cache     cache_[4]{};
};

inline UserProfile& user_profile() {
    static constinit UserProfile p{};
    return p;
}

// Avatar redondo: a foto, ou as iniciais sobre um gradiente da cor de destaque.
inline void draw_avatar(Compositor& g, Rect r, Color accent, const Font& initials_font) {
    UserProfile& p = user_profile();
    if (const uint32_t* c = p.circle(r.w)) {
        g.blit_scaled(r, c, r.w, r.w, r.w, true);
        return;
    }
    g.fill_round_vgradient(r, r.w / 2, lighten(accent, 50), darken(accent, 40));
    g.text_center(r, p.initials, rgba(255, 255, 255), initials_font);
}
