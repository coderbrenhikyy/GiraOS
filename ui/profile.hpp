#pragma once
// Perfil do usuario (v1.2 / v1.4): nome, iniciais, foto estatica e GIF animado.
//
//  * Foto estatica: guardada quadrada (256 x 256, 0xFFRRGGBB) em /disco/usuario/foto.bmp;
//  * GIF animado (v1.4): quadros quadrados (160 x 160) com atrasos reais, tocando
//    na tela de bloqueio, menu Iniciar e Ajustes, salvo em /disco/usuario/foto.gif
//    (gravado de volta no volume de boot quando o firmware permite).
//  * Desenho redondo em qualquer tamanho: reducao por media de area e mascara
//    circular com antialias 4 x 4 em cache.
#include "app_base.hpp"
#include "../kernel/image.hpp"

struct UserProfile {
    static constexpr int SIZE = 256;
    static constexpr int ANIM_SIZE = 160;
    static constexpr int MAX_ANIM_FRAMES = 96;
    static constexpr const char* DIR = "/disco/usuario";
    static constexpr const char* FILE = "foto.bmp";
    static constexpr const char* GIF_FILE = "foto.gif";

    char     name[48] = "Administrador";
    char     initials[4] = "AD";
    uint32_t version = 0;                       // muda a cada foto/GIF novo (invalida caches)

    bool has_photo() const { return photo_ != nullptr; }
    bool is_animated() const { return anim_count_ > 1; }
    int  frame_count() const { return anim_count_ > 1 ? anim_count_ : (photo_ ? 1 : 0); }
    int  current_frame() const { return anim_count_ > 1 ? anim_cur_ : 0; }
    size_t gif_size_bytes() const { return gif_bytes_.size; }
    const uint32_t* photo() const { return photo_; }

    // Copia uma foto estatica SIZE x SIZE (remove animacao anterior).
    bool set_photo(const uint32_t* px) {
        clear_anim();
        if (!photo_) photo_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * SIZE * SIZE));
        if (!photo_) return false;
        for (int i = 0; i < SIZE * SIZE; ++i) photo_[i] = px[i] | 0xFF000000u;
        ++version;
        drop_cache();
        return true;
    }

    // Define um avatar GIF animado a partir de bytes GIF87a/89a (com recorte opcional).
    bool set_gif(const uint8_t* data, size_t len, int32_t cx = -1, int32_t cy = -1, int32_t side = -1) {
        if (!data || !len) return false;
        void* mem = kmalloc(sizeof(img::GifPlayer));
        if (!mem) return false;
        img::GifPlayer* gp = new (mem) img::GifPlayer();
        const char* err = nullptr;
        if (!gp->open(data, len, &err, false)) {
            gp->release();
            kfree(mem);
            return false;
        }
        int32_t gw = gp->width(), gh = gp->height();
        if (gw < 8 || gh < 8) {
            gp->release();
            kfree(mem);
            return false;
        }
        if (side <= 0) {
            side = kstd::min_i32(gw, gh);
            cx = gw / 2;
            cy = gh / 2;
        }
        int total = gp->frame_count();
        int step = total > MAX_ANIM_FRAMES ? (total + MAX_ANIM_FRAMES - 1) / MAX_ANIM_FRAMES : 1;
        int keep = 0;
        clear_anim();
        if (!photo_) photo_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * SIZE * SIZE));
        if (!photo_) { gp->release(); kfree(mem); return false; }

        img::GifEncoder enc;
        bool reencode = (cx != gw / 2 || cy != gh / 2 || side != gw || gw != gh || gw > ANIM_SIZE || step > 1);
        if (reencode) enc.begin(ANIM_SIZE, ANIM_SIZE, 0);

        for (int f = 0; f < total && keep < MAX_ANIM_FRAMES; ++f) {
            if (f > 0 && !gp->next(&err)) break;
            if (f % step != 0) continue;
            img::Image src{};
            src.px = const_cast<uint32_t*>(gp->pixels());
            src.w = gw; src.h = gh;
            if (keep == 0) crop_square_dim(src, cx, cy, side, photo_, SIZE);
            uint32_t* fr = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * ANIM_SIZE * ANIM_SIZE));
            if (!fr) break;
            crop_square_dim(src, cx, cy, side, fr, ANIM_SIZE);
            int32_t dms = gp->delay_ms() * step;
            if (dms < 30) dms = 80;
            anim_frames_[keep] = fr;
            anim_delays_[keep] = dms;
            if (reencode) enc.add_frame(fr, dms);
            ++keep;
        }
        gp->release();
        kfree(mem);

        if (keep <= 0) { enc.release(); clear_photo(); return false; }
        anim_count_ = keep;
        anim_cur_ = 0;
        anim_next_ms_ = 0;
        if (keep > 1) {
            if (reencode) {
                if (!enc.finish(gif_bytes_)) { enc.release(); clear_anim(); return false; }
            } else {
                gif_bytes_.clear();
                if (!gif_bytes_.append(data, len)) { clear_anim(); return false; }
            }
        } else {
            enc.release();
            clear_anim(); // GIF de 1 quadro vira foto estatica
        }
        ++version;
        drop_cache();
        return true;
    }

    // Define um avatar animado ja recortado e codificado (usado pelo conversor Video -> GIF).
    bool set_animated_frames(uint32_t* const* frames, const int32_t* delays, int count, int32_t dim, const kbuf& encoded_gif) {
        if (!frames || !delays || count <= 0 || dim < 16 || !encoded_gif.size) return false;
        clear_anim();
        if (!photo_) photo_ = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * SIZE * SIZE));
        if (!photo_) return false;
        img::Image f0{};
        f0.px = frames[0]; f0.w = dim; f0.h = dim;
        crop_square_dim(f0, dim / 2, dim / 2, dim, photo_, SIZE);

        int keep = count > MAX_ANIM_FRAMES ? MAX_ANIM_FRAMES : count;
        for (int i = 0; i < keep; ++i) {
            uint32_t* fr = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * ANIM_SIZE * ANIM_SIZE));
            if (!fr) break;
            img::Image src{};
            src.px = frames[i]; src.w = dim; src.h = dim;
            crop_square_dim(src, dim / 2, dim / 2, dim, fr, ANIM_SIZE);
            anim_frames_[anim_count_] = fr;
            anim_delays_[anim_count_] = delays[i] < 30 ? 80 : delays[i];
            ++anim_count_;
        }
        if (anim_count_ <= 1) { clear_anim(); ++version; drop_cache(); return true; }
        gif_bytes_.clear();
        if (!gif_bytes_.append(encoded_gif.data, encoded_gif.size)) { clear_anim(); return false; }
        anim_cur_ = 0;
        anim_next_ms_ = 0;
        ++version;
        drop_cache();
        return true;
    }

    // Avanca o quadro do GIF animado conforme o tempo real. Retorna true se mudou de quadro.
    bool tick(uint64_t now_ms) {
        if (anim_count_ <= 1) return false;
        int32_t d = anim_delays_[anim_cur_];
        if (d < 30) d = 80;
        if (!anim_next_ms_) { anim_next_ms_ = now_ms + static_cast<uint64_t>(d); return false; }
        if (now_ms < anim_next_ms_) return false;
        anim_cur_ = (anim_cur_ + 1) % anim_count_;
        int32_t nd = anim_delays_[anim_cur_];
        if (nd < 30) nd = 80;
        anim_next_ms_ = (now_ms - anim_next_ms_ > 300) ? (now_ms + static_cast<uint64_t>(nd)) : (anim_next_ms_ + static_cast<uint64_t>(nd));
        return true;
    }

    void clear_photo() {
        clear_anim();
        if (photo_) kfree(photo_);
        photo_ = nullptr;
        ++version;
        drop_cache();
    }

    // Recorte quadrado (cx, cy = centro; side = lado, em pixels da origem) -> out_dim x out_dim.
    static void crop_square_dim(const img::Image& src, int32_t cx, int32_t cy, int32_t side, uint32_t* out, int32_t out_dim) {
        int32_t x0 = cx - side / 2, y0 = cy - side / 2;
        for (int32_t y = 0; y < out_dim; ++y) {
            int32_t sy0 = y0 + static_cast<int32_t>(static_cast<int64_t>(y) * side / out_dim);
            int32_t sy1 = y0 + static_cast<int32_t>(static_cast<int64_t>(y + 1) * side / out_dim);
            if (sy1 <= sy0) sy1 = sy0 + 1;
            for (int32_t x = 0; x < out_dim; ++x) {
                int32_t sx0 = x0 + static_cast<int32_t>(static_cast<int64_t>(x) * side / out_dim);
                int32_t sx1 = x0 + static_cast<int32_t>(static_cast<int64_t>(x + 1) * side / out_dim);
                if (sx1 <= sx0) sx1 = sx0 + 1;
                uint32_t r = 0, g = 0, b = 0, n = 0;
                for (int32_t yy = sy0; yy < sy1; ++yy) {
                    int32_t cyy = kstd::clamp_i32(yy, 0, src.h - 1);
                    for (int32_t xx = sx0; xx < sx1; ++xx) {
                        uint32_t p = src.px[static_cast<size_t>(cyy) * static_cast<size_t>(src.w) + static_cast<size_t>(kstd::clamp_i32(xx, 0, src.w - 1))];
                        r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; ++n;
                    }
                }
                out[static_cast<size_t>(y) * static_cast<size_t>(out_dim) + static_cast<size_t>(x)] =
                    0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
            }
        }
    }

    static void crop_square(const img::Image& src, int32_t cx, int32_t cy, int32_t side, uint32_t* out) {
        crop_square_dim(src, cx, cy, side, out, SIZE);
    }

    // Foto/quadro atual redondo no tamanho pedido (ARGB com alfa = mascara). nullptr sem foto.
    const uint32_t* circle(int32_t size) {
        if (!photo_ || size <= 0 || size > 1024) return nullptr;
        int cur_f = anim_count_ > 1 ? anim_cur_ : 0;
        const uint32_t* src_px = (anim_count_ > 1 && anim_frames_[cur_f]) ? anim_frames_[cur_f] : photo_;
        int32_t src_dim = (anim_count_ > 1 && anim_frames_[cur_f]) ? ANIM_SIZE : SIZE;

        for (auto& c : cache_)
            if (c.px && c.size == size && c.version == version && c.frame == cur_f) return c.px;
        Cache* slot = &cache_[next_slot_++ % CACHE_SLOTS];
        for (auto& c : cache_) if (!c.px) { slot = &c; break; }
        if (slot->px) kfree(slot->px);
        slot->px = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * static_cast<size_t>(size) * static_cast<size_t>(size)));
        if (!slot->px) return nullptr;
        slot->size = size;
        slot->version = version;
        slot->frame = cur_f;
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
                int32_t sx0 = x * src_dim / size, sx1 = kstd::max_i32(sx0 + 1, (x + 1) * src_dim / size);
                int32_t sy0 = y * src_dim / size, sy1 = kstd::max_i32(sy0 + 1, (y + 1) * src_dim / size);
                uint32_t rr = 0, gg = 0, bb = 0, n = 0;
                for (int32_t yy = sy0; yy < sy1 && yy < src_dim; ++yy)
                    for (int32_t xx = sx0; xx < sx1 && xx < src_dim; ++xx) {
                        uint32_t p = src_px[static_cast<size_t>(yy) * static_cast<size_t>(src_dim) + static_cast<size_t>(xx)];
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
        int nb = fs.find_child(dir, FILE);
        int ng = fs.find_child(dir, GIF_FILE);
        auto delete_boot_avatar = [&](const char* fname) {
            char vpath[128];
            kstd::strcpy_safe(vpath, DIR, sizeof(vpath));
            kstd::strcat_safe(vpath, "/", sizeof(vpath));
            kstd::strcat_safe(vpath, fname, sizeof(vpath));
            delete_from_boot_volume(info, vpath);
        };
        if (!photo_) {
            if (nb >= 0) fs.remove(nb);
            if (ng >= 0) fs.remove(ng);
            delete_boot_avatar(FILE);
            delete_boot_avatar(GIF_FILE);
            return true;
        }
        if (is_animated() && gif_bytes_.size > 0) {
            if (nb >= 0) fs.remove(nb);
            if (ng < 0) ng = fs.create(dir, GIF_FILE, false, "");
            bool ok = ng >= 0 && fs.write_bin(ng, gif_bytes_.data, gif_bytes_.size, false) == FsError::OK;
            if (ok) {
                persist_to_boot_volume(fs, info, ng);
                delete_boot_avatar(FILE);
            }
            return ok;
        }
        if (ng >= 0) fs.remove(ng);
        kbuf bmp;
        bool ok = img::encode_bmp(photo_, SIZE, SIZE, bmp);
        if (ok) {
            if (nb < 0) nb = fs.create(dir, FILE, false, "");
            ok = nb >= 0 && fs.write_bin(nb, bmp.data, bmp.size, false) == FsError::OK;
            if (ok) {
                persist_to_boot_volume(fs, info, nb);
                delete_boot_avatar(GIF_FILE);
            }
        }
        bmp.release();
        return ok;
    }

    // Le a foto ou GIF animado salvo (GIF tem prioridade se existir).
    bool load(OmniFS& fs) {
        int dir = fs.resolve(DIR, OmniFS::ROOT);
        if (dir < 0) return false;
        int ng = fs.find_child(dir, GIF_FILE);
        if (ng >= 0) {
            const OmniNode& nd = fs.node(ng);
            if (nd.size_bytes > 0 && set_gif(reinterpret_cast<const uint8_t*>(nd.content), static_cast<size_t>(nd.size_bytes)))
                return true;
        }
        int n = fs.find_child(dir, FILE);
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
    static constexpr int CACHE_SLOTS = 8;
    struct Cache { uint32_t* px = nullptr; int32_t size = 0; uint32_t version = 0; int frame = -1; };
    void drop_cache() { for (auto& c : cache_) { if (c.px) kfree(c.px); c = Cache{}; } }
    void clear_anim() {
        for (int i = 0; i < anim_count_; ++i) { if (anim_frames_[i]) kfree(anim_frames_[i]); anim_frames_[i] = nullptr; }
        anim_count_ = 0;
        anim_cur_ = 0;
        anim_next_ms_ = 0;
        gif_bytes_.release();
    }
    uint32_t* photo_ = nullptr;
    uint32_t* anim_frames_[MAX_ANIM_FRAMES]{};
    int32_t   anim_delays_[MAX_ANIM_FRAMES]{};
    int       anim_count_ = 0;
    int       anim_cur_ = 0;
    uint64_t  anim_next_ms_ = 0;
    kbuf      gif_bytes_{};
    Cache     cache_[CACHE_SLOTS]{};
    uint32_t  next_slot_ = 0;
};

inline UserProfile& user_profile() {
    static constinit UserProfile p{};
    return p;
}

// Avatar redondo: foto ou GIF animado, ou iniciais sobre gradiente da cor de destaque.
inline void draw_avatar(Compositor& g, Rect r, Color accent, const Font& initials_font) {
    UserProfile& p = user_profile();
    if (const uint32_t* c = p.circle(r.w)) {
        g.blit_scaled(r, c, r.w, r.w, r.w, true);
        return;
    }
    g.fill_round_vgradient(r, r.w / 2, lighten(accent, 50), darken(accent, 40));
    g.text_center(r, p.initials, rgba(255, 255, 255), initials_font);
}
