#pragma once
// Camada de midia do GiraOS (usada pelo Revela): um unico jeito de abrir video,
// foto e audio, com acesso aleatorio a quadros e amostras.
//
//  * Video: GVQ (quadros QOI, acesso direto) e MP4/MOV/M4V com H.264 Baseline, Main ou
//    High (decodifica a partir do quadro-chave anterior; sequencial e barato). Com quadros B
//    a ordem de exibicao (pts, tabela ctts) difere da de decodificacao: o quadro f e o f-esimo
//    em pts, e os quadros decodificados antes da hora ficam guardados ate a vez deles.
//  * Foto: PNG, JPEG, BMP, QOI, PPM (reduzida para no maximo 1920x1080 ao abrir).
//  * Audio: WAV, MP3, FLAC, Ogg Vorbis e o audio de MP4/MOV (MP3, FLAC, PCM),
//    decodificado uma vez para PCM estereo de 48 kHz (edicao precisa de acesso
//    aleatorio) com picos para a forma de onda. AAC e recusado com aviso claro.
//
// Memoria: quadros de previa ("proxy") limitados a 960x540 num cache LRU com
// orcamento em bytes compartilhado por todas as fontes; a exportacao decodifica
// na resolucao cheia sem passar pelo cache.
#include "../image.hpp"
#include "../archive.hpp"
#include "../vfs.hpp"
#include "../audio/decoder.hpp"
#include "../audio/mp3.hpp"
#include "../audio/vorbis.hpp"
#include "../audio/aac.hpp"
#include "../audio/m4a.hpp"
#include "h264.hpp"
#include "mp4.hpp"

namespace media {

constexpr uint32_t RATE = 48000;                     // audio do projeto: 48 kHz estereo
constexpr int32_t PROXY_W = 960, PROXY_H = 540;      // quadros de previa
constexpr int32_t STILL_MAX_W = 1920, STILL_MAX_H = 1080;
constexpr double MAX_AUDIO_SEC = 8.0 * 60.0;         // audio decodificado por fonte (~92 MB)

enum class Kind : uint8_t { NONE, GVQ, MP4, IMAGE, AUDIO, GIF };

inline bool ends_ci(const char* s, const char* suf) { return archive::ends_with_ci(s, suf); }
inline bool is_video_name(const char* n) { return ends_ci(n, ".mp4") || ends_ci(n, ".mov") || ends_ci(n, ".m4v") || ends_ci(n, ".gvq"); }
inline bool is_audio_name(const char* n) {
    return ends_ci(n, ".wav") || ends_ci(n, ".mp3") || ends_ci(n, ".flac") || ends_ci(n, ".ogg") || ends_ci(n, ".aac") || ends_ci(n, ".m4a") || ends_ci(n, ".m4b");
}
inline bool sniff_video(const uint8_t* d, size_t n) {
    if (n >= 12 && memcmp(d, "GVQ1", 4) == 0) return true;
    return mp4::Demuxer::sniff(d, n) && n >= 8 && (memcmp(d + 4, "ftyp", 4) == 0 || memcmp(d + 4, "moov", 4) == 0 || memcmp(d + 4, "wide", 4) == 0 || memcmp(d + 4, "mdat", 4) == 0);
}

// Reducao por media de caixa (qualidade boa para reduzir; usada em fotos e proxies)
inline bool downscale(const img::Image& src, int32_t mw, int32_t mh, img::Image& out) {
    out.release();
    if (!src.px || src.w <= 0 || src.h <= 0) return false;
    int32_t w = src.w, h = src.h;
    if (w > mw || h > mh) {
        if (static_cast<int64_t>(w) * mh > static_cast<int64_t>(h) * mw) { h = static_cast<int32_t>(static_cast<int64_t>(h) * mw / w); w = mw; }
        else { w = static_cast<int32_t>(static_cast<int64_t>(w) * mh / h); h = mh; }
        if (w < 1) w = 1;
        if (h < 1) h = 1;
    }
    out.px = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
    if (!out.px) return false;
    out.w = w; out.h = h;
    if (w == src.w && h == src.h) { memcpy(out.px, src.px, static_cast<size_t>(w) * static_cast<size_t>(h) * 4); return true; }
    for (int32_t y = 0; y < h; ++y) {
        int32_t y0 = static_cast<int32_t>(static_cast<int64_t>(y) * src.h / h), y1 = static_cast<int32_t>(static_cast<int64_t>(y + 1) * src.h / h);
        if (y1 <= y0) y1 = y0 + 1;
        for (int32_t x = 0; x < w; ++x) {
            int32_t x0 = static_cast<int32_t>(static_cast<int64_t>(x) * src.w / w), x1 = static_cast<int32_t>(static_cast<int64_t>(x + 1) * src.w / w);
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int32_t yy = y0; yy < y1; ++yy)
                for (int32_t xx = x0; xx < x1; ++xx) {
                    uint32_t p = src.px[static_cast<size_t>(yy) * static_cast<size_t>(src.w) + static_cast<size_t>(xx)];
                    r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; ++n;
                }
            out.px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] = 0xFF000000u | ((r / n) << 16) | ((g / n) << 8) | (b / n);
        }
    }
    return true;
}

// ------------------------------------------------------------------ cache de quadros (LRU, orcamento em bytes)
class FrameCache {
public:
    static constexpr int SLOTS = 96;
    size_t budget = 48u << 20;
    size_t used = 0;
    uint64_t hits = 0, misses = 0;

    const img::Image* get(uint32_t src, int32_t frame) {
        for (auto& e : e_) if (e.img.px && e.src == src && e.frame == frame) { e.stamp = ++clock_; ++hits; return &e.img; }
        ++misses;
        return nullptr;
    }
    // guarda (assume a posse dos pixels de im)
    const img::Image* put(uint32_t src, int32_t frame, img::Image& im) {
        size_t bytes = static_cast<size_t>(im.w) * static_cast<size_t>(im.h) * 4;
        while (used + bytes > budget && evict_one()) {}
        Entry* slot = nullptr;
        for (auto& e : e_) if (!e.img.px) { slot = &e; break; }
        if (!slot) { evict_one(); for (auto& e : e_) if (!e.img.px) { slot = &e; break; } }
        if (!slot) { im.release(); return nullptr; }
        slot->img = im;
        im.px = nullptr;
        slot->src = src; slot->frame = frame; slot->stamp = ++clock_;
        used += bytes;
        return &slot->img;
    }
    void drop_source(uint32_t src) {
        for (auto& e : e_) if (e.img.px && e.src == src) { used -= static_cast<size_t>(e.img.w) * static_cast<size_t>(e.img.h) * 4; e.img.release(); }
    }
    void clear() { for (auto& e : e_) e.img.release(); used = 0; }
    int count() const { int n = 0; for (auto& e : e_) n += e.img.px != nullptr; return n; }

private:
    struct Entry { uint32_t src = 0; int32_t frame = 0; uint64_t stamp = 0; img::Image img{}; };
    Entry e_[SLOTS]{};
    uint64_t clock_ = 0;
    bool evict_one() {
        Entry* old = nullptr;
        for (auto& e : e_) if (e.img.px && (!old || e.stamp < old->stamp)) old = &e;
        if (!old) return false;
        used -= static_cast<size_t>(old->img.w) * static_cast<size_t>(old->img.h) * 4;
        old->img.release();
        return true;
    }
};

inline FrameCache& cache() { static constinit FrameCache c{}; return c; }

// ------------------------------------------------------------------ audio decodificado
struct Pcm {
    int16_t* d = nullptr;                // estereo intercalado, RATE
    uint32_t frames = 0;
    uint8_t* peaks = nullptr;            // pico (0..255) a cada 1/100 s
    uint32_t npeaks = 0;
    void release() { if (d) kfree(d); if (peaks) kfree(peaks); d = nullptr; peaks = nullptr; frames = npeaks = 0; }
    float peak_at(double sec) const {
        if (!peaks || sec < 0) return 0;
        uint32_t i = static_cast<uint32_t>(sec * 100.0);
        return i < npeaks ? peaks[i] / 255.0f : 0.0f;
    }
};

// Reamostragem linear para RATE (estereo). Qualidade suficiente para edicao.
class PcmBuilder {
public:
    Pcm* out = nullptr;
    uint32_t src_rate = RATE;
    uint32_t cap = 0;
    uint64_t pos = 0;                    // posicao em 32.32 na entrada
    int16_t pl = 0, pr = 0;
    bool have_prev = false, overflow = false;
    uint64_t in_count = 0;
    bool begin(Pcm& p, uint32_t rate, double seconds_hint) {
        out = &p; src_rate = rate ? rate : RATE;
        double s = seconds_hint > 0 ? seconds_hint : 10.0;
        if (s > MAX_AUDIO_SEC) s = MAX_AUDIO_SEC;
        cap = static_cast<uint32_t>(s * RATE) + RATE;
        p.d = static_cast<int16_t*>(kmalloc(static_cast<size_t>(cap) * 4));
        p.frames = 0;
        return p.d != nullptr;
    }
    bool grow() {
        if (static_cast<double>(cap) >= MAX_AUDIO_SEC * RATE) { overflow = true; return false; }
        uint32_t nc = cap + cap / 2 + RATE;
        auto* nd = static_cast<int16_t*>(kmalloc(static_cast<size_t>(nc) * 4));
        if (!nd) { overflow = true; return false; }
        memcpy(nd, out->d, static_cast<size_t>(out->frames) * 4);
        kfree(out->d);
        out->d = nd; cap = nc;
        return true;
    }
    // entrada estereo intercalada (ch 1 ou 2)
    void push(const int16_t* s, int n, uint32_t ch) {
        if (overflow) return;
        uint64_t step = (static_cast<uint64_t>(src_rate) << 32) / RATE;
        for (int i = 0; i < n; ++i) {
            int16_t l = s[static_cast<size_t>(i) * ch], r = ch > 1 ? s[static_cast<size_t>(i) * ch + 1] : l;
            if (!have_prev) { pl = l; pr = r; have_prev = true; ++in_count; continue; }
            // gera saidas entre (in_count-1) e in_count
            while ((pos >> 32) < in_count) {
                if (out->frames >= cap && !grow()) return;
                uint32_t frac = static_cast<uint32_t>(pos & 0xFFFFFFFFu) >> 16;   // 0..65535
                if ((pos >> 32) + 1 < in_count) frac = 65535;
                int32_t ol = pl + static_cast<int32_t>((static_cast<int64_t>(l - pl) * frac) >> 16);
                int32_t orr = pr + static_cast<int32_t>((static_cast<int64_t>(r - pr) * frac) >> 16);
                out->d[static_cast<size_t>(out->frames) * 2] = static_cast<int16_t>(ol);
                out->d[static_cast<size_t>(out->frames) * 2 + 1] = static_cast<int16_t>(orr);
                ++out->frames;
                pos += step;
            }
            pl = l; pr = r;
            ++in_count;
        }
    }
    void finish() {
        // picos
        Pcm& p = *out;
        p.npeaks = p.frames / (RATE / 100) + 1;
        p.peaks = static_cast<uint8_t*>(kmalloc(p.npeaks));
        if (!p.peaks) { p.npeaks = 0; return; }
        for (uint32_t k = 0; k < p.npeaks; ++k) {
            uint32_t a = k * (RATE / 100), b = a + RATE / 100;
            if (b > p.frames) b = p.frames;
            int m = 0;
            for (uint32_t i = a; i < b; ++i) {
                int v = p.d[i * 2] < 0 ? -p.d[i * 2] : p.d[i * 2];
                int w = p.d[i * 2 + 1] < 0 ? -p.d[i * 2 + 1] : p.d[i * 2 + 1];
                if (v > m) m = v;
                if (w > m) m = w;
            }
            p.peaks[k] = static_cast<uint8_t>(m >> 7);
        }
    }
};

// ------------------------------------------------------------------ fonte
class Source {
public:
    Kind kind = Kind::NONE;
    uint32_t id = 0;                     // chave do cache
    int node = -1;
    char name[64] = "";
    int32_t w = 0, h = 0;
    uint32_t fps_milli = 0;              // video
    int32_t frames = 0;
    double duration = 0;                 // segundos (0 = foto, sem limite)
    bool has_audio = false;
    const char* note = nullptr;          // aviso honesto (ex.: audio AAC)
    const char* error = nullptr;
    Pcm pcm{};
    bool audio_loaded = false;

    bool valid() const { return kind != Kind::NONE; }
    bool is_visual() const { return kind == Kind::GVQ || kind == Kind::MP4 || kind == Kind::IMAGE || kind == Kind::GIF; }
    double fps() const { return fps_milli / 1000.0; }

    bool open(OmniFS& fs, int nd, uint32_t uid) {
        release();
        if (!fs.is_valid(nd) || fs.node(nd).is_dir) return fail("arquivo invalido");
        fs_ = &fs; node = nd; id = uid;
        const OmniNode& n = fs.node(nd);
        kstd::strcpy_safe(name, n.name, sizeof(name));
        data_ = reinterpret_cast<const uint8_t*>(n.content);
        size_ = static_cast<size_t>(n.size_bytes);
        if (size_ >= 12 && memcmp(data_, "GVQ1", 4) == 0) return open_gvq();
        if (sniff_video(data_, size_)) return open_mp4();
        if (img::is_gif(data_, size_) && open_gif()) return true;          // GIF animado vira clipe; estatico e foto
        if (img::sniff(data_, size_)) return open_image();
        archive::Kind k = archive::detect(name, data_, size_).kind;
        if (k == archive::Kind::WAV || k == archive::Kind::MP3 || k == archive::Kind::FLAC || k == archive::Kind::OGG || k == archive::Kind::AAC) {
            kind = Kind::AUDIO; has_audio = true;
            if (!load_audio()) { kind = Kind::NONE; return false; }
            duration = static_cast<double>(pcm.frames) / RATE;
            return true;
        }
        return fail("formato nao suportado");
    }
    void release() {
        cache().drop_source(id);
        if (dec_) { dec_->~Decoder(); kfree(dec_); dec_ = nullptr; }
        for (auto& a : ahead_) { a.pic.release(); a.sample = -1; }
        pres_.release();
        mp4_.release();
        still_.release();
        if (gif_) { gif_->release(); kfree(gif_); gif_ = nullptr; }
        gif_start_.release();
        pcm.release();
        kind = Kind::NONE; frames = 0; w = h = 0; duration = 0; has_audio = false; audio_loaded = false;
        note = nullptr; error = nullptr; dec_pos_ = -1;
    }
    // O arquivo continua o mesmo (nao foi apagado nem regravado)?
    bool alive() const {
        if (!fs_ || !fs_->is_valid(node)) return false;
        const OmniNode& n = fs_->node(node);
        return n.used && reinterpret_cast<const uint8_t*>(n.content) == data_ && static_cast<size_t>(n.size_bytes) == size_;
    }
    // quadro de video no instante 'sec' (indice)
    int32_t frame_at(double sec) const {
        if (kind == Kind::IMAGE) return 0;
        if (frames <= 0) return 0;
        int32_t f = static_cast<int32_t>(sec * fps_milli / 1000.0 + 1e-6);
        return f < 0 ? 0 : f >= frames ? frames - 1 : f;
    }
    // Quadro de previa (proxy <= 960x540) pelo cache. Nulo se falhar.
    const img::Image* proxy(int32_t f) {
        if (!is_visual() || !alive()) return nullptr;
        if (kind == Kind::IMAGE) f = 0;
        if (kind == Kind::GIF) f = gif_start_[static_cast<size_t>(gif_frame_of(f))];   // um item de cache por quadro do GIF
        if (const img::Image* c = cache().get(id, f)) return c;
        img::Image full, small;
        if (!decode(f, full)) return nullptr;
        if (full.w <= PROXY_W && full.h <= PROXY_H) return cache().put(id, f, full);   // ja pequeno: o cache assume os pixels
        bool ok = downscale(full, PROXY_W, PROXY_H, small);
        full.release();
        if (!ok) return nullptr;
        return cache().put(id, f, small);
    }
    // Quadro na resolucao cheia (exportacao). out e do chamador.
    bool decode(int32_t f, img::Image& out) {
        out.release();
        if (!alive()) return fail("arquivo alterado ou apagado");
        if (kind == Kind::IMAGE) {
            if (!still_.px) return false;
            out.px = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(still_.w) * static_cast<size_t>(still_.h) * 4));
            if (!out.px) return false;
            memcpy(out.px, still_.px, static_cast<size_t>(still_.w) * static_cast<size_t>(still_.h) * 4);
            out.w = still_.w; out.h = still_.h;
            return true;
        }
        if (f < 0) f = 0;
        if (f >= frames) f = frames - 1;
        if (kind == Kind::GVQ) {
            size_t a = le32_at(12 + static_cast<size_t>(f) * 4), b = le32_at(12 + static_cast<size_t>(f + 1) * 4);
            const char* err = nullptr;
            return b > a && b <= size_ && img::decode_qoi(data_ + a, b - a, out, &err);
        }
        if (kind == Kind::MP4) return decode_mp4(f, out);
        if (kind == Kind::GIF) {
            if (!gif_->seek(gif_frame_of(f), &error) || !img::alloc(out, w, h, &error)) return false;
            memcpy(out.px, gif_->pixels(), static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
            out.has_alpha = gif_->transparent();
            return true;
        }
        return false;
    }
    // GIF: quadro do arquivo que esta na tela no quadro virtual f (centesimos)
    int gif_frame_of(int32_t f) const {
        if (kind != Kind::GIF || gif_start_.size < 2) return 0;
        size_t lo = 0, hi = gif_start_.size - 2;               // ultimo i com start[i] <= f
        while (lo < hi) {
            size_t mid = (lo + hi + 1) / 2;
            if (gif_start_[mid] <= f) lo = mid; else hi = mid - 1;
        }
        return static_cast<int>(lo);
    }
    // Decodifica o audio (uma vez) para PCM 48 kHz estereo.
    bool load_audio() {
        if (audio_loaded) return pcm.d != nullptr;
        audio_loaded = true;
        if (kind == Kind::AUDIO) return decode_audio_file(data_, size_);
        if (kind == Kind::MP4 && atrack_ >= 0) return decode_mp4_audio();
        return false;
    }
    // Pequeno resumo para a interface ("1280x720 · 30 qps · H.264 · audio MP3")
    void describe(char* o, size_t n) const {
        o[0] = 0;
        if (kind == Kind::AUDIO) { kstd::strcat_safe(o, "Áudio · ", n); cat_time(o, n, duration); return; }
        if (kind == Kind::IMAGE) { kstd::strcat_safe(o, "Foto · ", n); kstd::cat_u64(o, static_cast<uint64_t>(w), n); kstd::strcat_safe(o, "×", n); kstd::cat_u64(o, static_cast<uint64_t>(h), n); return; }
        if (kind == Kind::GIF) {
            kstd::strcat_safe(o, "GIF animado · ", n); kstd::cat_u64(o, static_cast<uint64_t>(w), n); kstd::strcat_safe(o, "×", n); kstd::cat_u64(o, static_cast<uint64_t>(h), n);
            kstd::strcat_safe(o, " · ", n); kstd::cat_u64(o, static_cast<uint64_t>(gif_ ? gif_->frame_count() : 0), n); kstd::strcat_safe(o, " quadros · ", n);
            cat_time(o, n, duration);
            return;
        }
        kstd::cat_u64(o, static_cast<uint64_t>(w), n); kstd::strcat_safe(o, "×", n); kstd::cat_u64(o, static_cast<uint64_t>(h), n);
        kstd::strcat_safe(o, " · ", n);
        kstd::cat_u64(o, fps_milli / 1000, n);
        if (fps_milli % 1000) { kstd::strcat_safe(o, ",", n); kstd::cat_u64(o, (fps_milli % 1000) / 10, n); }
        kstd::strcat_safe(o, " qps · ", n);
        kstd::strcat_safe(o, kind == Kind::GVQ ? "GVQ" : "H.264", n);
        if (has_audio) kstd::strcat_safe(o, " + áudio", n);
    }

private:
    OmniFS* fs_ = nullptr;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0;
    img::Image still_{};
    img::GifPlayer* gif_ = nullptr;
    kvec<int32_t> gif_start_{};          // inicio de cada quadro do GIF em centesimos (+ fim)
    mp4::Demuxer mp4_{};
    int vtrack_ = -1, atrack_ = -1;
    h264::Decoder* dec_ = nullptr;
    int32_t dec_pos_ = -1;               // ultima amostra decodificada (ordem de decodificacao)
    kvec<int32_t> pres_{};               // quadro (ordem de exibicao) -> amostra; vazio = mesma ordem
    // quadros decodificados antes de serem exibidos (quadros B): copia 4:2:0 recortada
    struct Ahead { int32_t sample = -1; uint64_t stamp = 0; h264::Picture pic{}; int32_t w = 0, h = 0, cx = 0, cy = 0; };
    static constexpr int AHEAD = 6;
    Ahead ahead_[AHEAD]{};
    uint64_t ahead_clock_ = 0;

    bool fail(const char* e) { error = e; return false; }
    size_t le32_at(size_t at) const { return at + 4 <= size_ ? img::le32(data_ + at) : 0; }
    static void cat_time(char* o, size_t n, double sec) {
        uint64_t s = static_cast<uint64_t>(sec + 0.5);
        kstd::cat_u64(o, s / 60, n); kstd::strcat_safe(o, ":", n);
        if (s % 60 < 10) kstd::strcat_safe(o, "0", n);
        kstd::cat_u64(o, s % 60, n);
    }

    bool open_gvq() {
        if (size_ < 12) return fail("GVQ curto");
        w = img::le16(data_ + 4); h = img::le16(data_ + 6);
        int32_t fps = img::le16(data_ + 8);
        frames = img::le16(data_ + 10);
        if (w <= 0 || h <= 0 || frames <= 0 || fps <= 0 || fps > 120 || 12 + static_cast<size_t>(frames + 1) * 4 > size_) return fail("GVQ invalido");
        for (int32_t i = 0; i <= frames; ++i) if (le32_at(12 + static_cast<size_t>(i) * 4) > size_) return fail("GVQ invalido");
        fps_milli = static_cast<uint32_t>(fps) * 1000;
        duration = static_cast<double>(frames) / fps;
        kind = Kind::GVQ;
        return true;
    }
    bool open_image() {
        img::Image full;
        const char* err = nullptr;
        if (!img::decode(data_, size_, full, &err)) return fail(err ? err : "imagem invalida");
        bool ok = downscale(full, STILL_MAX_W, STILL_MAX_H, still_);
        full.release();
        if (!ok) return fail("memoria insuficiente");
        w = still_.w; h = still_.h;
        kind = Kind::IMAGE;
        frames = 1;
        return true;
    }
    // GIF com mais de um quadro: clipe numa linha do tempo de centesimos (a unidade do
    // formato), com o atraso de cada quadro; o cache guarda um item por quadro do GIF.
    bool open_gif() {
        void* m = kmalloc(sizeof(img::GifPlayer));
        if (!m) return false;
        gif_ = new (m) img::GifPlayer();
        if (!gif_->open(data_, size_, nullptr) || gif_->frame_count() < 2) {
            gif_->release(); kfree(gif_); gif_ = nullptr;
            return false;
        }
        int32_t t = 0;
        for (int i = 0; i < gif_->frame_count(); ++i) {
            if (!gif_start_.push(t)) { release(); return fail("memoria insuficiente"); }
            t += gif_->frame_delay_ms(i) / 10;
        }
        if (!gif_start_.push(t)) { release(); return fail("memoria insuficiente"); }
        w = gif_->width(); h = gif_->height();
        frames = t;
        fps_milli = 100000;
        duration = t / 100.0;
        kind = Kind::GIF;
        return true;
    }
    bool open_mp4() {
        if (!mp4_.open(data_, size_)) return fail(mp4_.error ? mp4_.error : "MP4 invalido");
        vtrack_ = mp4_.video();
        atrack_ = mp4_.audio();
        if (vtrack_ < 0) {
            if (atrack_ >= 0 && mp4_.tracks[atrack_].supported()) {        // MP4 so de audio (.m4a com MP3/FLAC)
                kind = Kind::AUDIO; has_audio = true;
                bool ok = decode_mp4_audio();
                audio_loaded = true;
                duration = static_cast<double>(pcm.frames) / RATE;
                return ok || fail("audio do MP4 nao decodificou");
            }
            return fail(atrack_ >= 0 && mp4_.tracks[atrack_].note ? mp4_.tracks[atrack_].note : "MP4 sem video");
        }
        mp4::Track& t = mp4_.tracks[vtrack_];
        if (t.note) return fail(t.note);
        if (t.codec != mp4::Codec::H264) return fail("codec de video nao suportado");
        dec_ = static_cast<h264::Decoder*>(kmalloc(sizeof(h264::Decoder)));
        if (!dec_) return fail("memoria insuficiente");
        new (dec_) h264::Decoder();
        if (!dec_->set_avcc(t.cfg, t.cfg_len)) return fail(dec_->error ? dec_->error : "H.264 invalido");
        frames = static_cast<int32_t>(t.n);
        if (t.cto) {                                       // ordem de exibicao: amostras por pts (estavel)
            if (!pres_.resize(t.n)) return fail("memoria insuficiente");
            for (uint32_t i = 0; i < t.n; ++i) pres_[i] = static_cast<int32_t>(i);
            // insercao: os pts ja vem quase ordenados (so os quadros B trocam de lugar)
            for (uint32_t i = 1; i < t.n; ++i) {
                int32_t v = pres_[i];
                int64_t pv = t.pts(static_cast<uint32_t>(v));
                uint32_t j = i;
                while (j > 0 && t.pts(static_cast<uint32_t>(pres_[j - 1])) > pv) { pres_[j] = pres_[j - 1]; --j; }
                pres_[j] = v;
            }
        }
        fps_milli = t.fps_milli();
        if (!fps_milli) fps_milli = 24000;
        duration = t.timescale ? static_cast<double>(t.duration ? t.duration : static_cast<uint64_t>(t.dts[t.n - 1])) / t.timescale : frames / 24.0;
        if (duration <= 0) duration = frames * 1000.0 / fps_milli;
        // o primeiro quadro diz o tamanho (e valida o fluxo: entrelacado, 4:2:2 etc. sao recusados aqui)
        kind = Kind::MP4;
        img::Image first;
        if (!decode_mp4(0, first)) { kind = Kind::NONE; return fail(dec_->error ? dec_->error : "o primeiro quadro nao decodificou"); }
        w = first.w; h = first.h;
        first.release();
        if (atrack_ >= 0) {
            const mp4::Track& a = mp4_.tracks[atrack_];
            has_audio = a.supported();
            if (!has_audio) note = a.note ? a.note : "audio nao suportado";
        }
        return true;
    }
    bool decode_mp4(int32_t f, img::Image& out) {
        mp4::Track& t = mp4_.tracks[vtrack_];
        if (f < 0 || static_cast<uint32_t>(f) >= t.n) return false;
        const int32_t s = pres_.size ? pres_[static_cast<size_t>(f)] : f;          // amostra exibida no quadro f
        if (dec_pos_ != s) {
            for (auto& a : ahead_)
                if (a.sample == s) {                       // ja decodificado antes da hora
                    if (!img::alloc(out, a.w, a.h, &error)) return false;
                    h264::yuv_to_rgb(a.pic, a.cx, a.cy, a.w, a.h, out.px);
                    return true;
                }
            // continua se a amostra esta adiante no mesmo GOP; senao volta ao quadro-chave. Uma
            // imagem exibida antes do proprio quadro-chave (GOP aberto) usa o GOP anterior.
            int32_t k = static_cast<int32_t>(t.key_before(static_cast<uint32_t>(s)));
            if (k > 0 && t.pts(static_cast<uint32_t>(s)) < t.pts(static_cast<uint32_t>(k))) k = static_cast<int32_t>(t.key_before(static_cast<uint32_t>(k - 1)));
            int32_t from = (dec_pos_ >= k && dec_pos_ < s) ? dec_pos_ + 1 : k;
            const int64_t ps = t.pts(static_cast<uint32_t>(s));
            for (int32_t i = from; i <= s; ++i) {
                uint32_t len;
                const uint8_t* smp = mp4_.sample(t, static_cast<uint32_t>(i), len);
                dec_pos_ = i;
                if (!smp) continue;
                dec_->corrupt = false;
                bool got = dec_->decode_sample(smp, len);
                if (got && i != s && t.pts(static_cast<uint32_t>(i)) > ps) keep_ahead(i);   // exibido depois de f
            }
        }
        if (dec_->width() <= 0 || dec_->height() <= 0 || !dec_->output().buf) return false;
        out.px = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(dec_->width()) * static_cast<size_t>(dec_->height()) * 4));
        if (!out.px) return false;
        out.w = dec_->width(); out.h = dec_->height();
        dec_->to_rgb(out.px);
        return true;
    }
    // guarda a saida atual do decodificador (amostra 'sample') no lugar mais antigo
    void keep_ahead(int32_t sample) {
        const h264::Picture& p = dec_->output();
        if (!p.buf) return;
        Ahead* slot = nullptr;
        for (auto& a : ahead_) if (a.sample == sample) slot = &a;
        if (!slot) for (auto& a : ahead_) if (a.sample < 0) { slot = &a; break; }
        if (!slot) { slot = &ahead_[0]; for (auto& a : ahead_) if (a.stamp < slot->stamp) slot = &a; }
        slot->sample = -1;
        if (!slot->pic.alloc(p.w, p.h)) return;
        size_t n = static_cast<size_t>(p.w) * static_cast<size_t>(p.h);
        memcpy(slot->pic.buf, p.buf, n + n / 2);
        slot->sample = sample; slot->stamp = ++ahead_clock_;
        slot->w = dec_->width(); slot->h = dec_->height(); slot->cx = dec_->crop_x(); slot->cy = dec_->crop_y();
    }
    bool decode_audio_file(const uint8_t* d, size_t n) {
        archive::Kind k = archive::detect(name, d, n).kind;
        audio::Decoder* dec = nullptr;
        void* mem = nullptr;
        auto make = [&](size_t sz) { mem = kmalloc(sz); return mem; };
        switch (k) {
            case archive::Kind::WAV: if (make(sizeof(audio::WavDecoder))) dec = new (mem) audio::WavDecoder(); break;
            case archive::Kind::FLAC: if (make(sizeof(audio::FlacDecoder))) dec = new (mem) audio::FlacDecoder(); break;
            case archive::Kind::MP3: if (make(sizeof(audio::Mp3Decoder))) dec = new (mem) audio::Mp3Decoder(); break;
            case archive::Kind::OGG: if (make(sizeof(audio::VorbisDecoder))) dec = new (mem) audio::VorbisDecoder(); break;
            case archive::Kind::AAC: if (make(sizeof(audio::AacDecoder))) dec = new (mem) audio::AacDecoder(); break;
            default: break;
        }
        if (!dec) return fail("formato de audio nao suportado");
        bool ok = run_decoder(*dec, d, n, 0);
        dec->release();
        kfree(mem);
        return ok;
    }
    bool run_decoder(audio::Decoder& dec, const uint8_t* d, size_t n, uint64_t skip_frames, uint64_t max_frames = 0) {
        if (!dec.open(d, n)) return fail(dec.error());
        double secs = dec.total_frames() && dec.rate() ? static_cast<double>(dec.total_frames()) / dec.rate() : 60.0;
        PcmBuilder b;
        if (!b.begin(pcm, dec.rate(), secs)) return fail("memoria insuficiente");
        int16_t buf[2048 * 2];
        int got;
        uint32_t ch = dec.channels();
        if (ch < 1 || ch > 2) return fail("canais de audio invalidos");
        while ((got = dec.decode(buf, 2048)) > 0) {
            int off = 0;
            if (skip_frames) { uint64_t s = skip_frames < static_cast<uint64_t>(got) ? skip_frames : static_cast<uint64_t>(got); off = static_cast<int>(s); skip_frames -= s; }
            if (max_frames && got - off > 0 && static_cast<uint64_t>(got - off) > max_frames) got = off + static_cast<int>(max_frames);
            if (got > off) b.push(buf + static_cast<size_t>(off) * ch, got - off, ch);
            if (max_frames) { max_frames -= static_cast<uint64_t>(got - off); if (!max_frames) break; }
            if (b.overflow) { note = "audio longo demais: cortado em 8 minutos"; break; }
        }
        b.finish();
        has_audio = pcm.frames > 0;
        return true;
    }
    // Audio do MP4: monta um fluxo elementar (MP3 concatenado, FLAC com cabecalho, PCM)
    bool decode_mp4_audio() {
        const mp4::Track& t = mp4_.tracks[atrack_];
        if (!t.supported()) return false;
        kbuf es;
        bool ok = false;
        // amostras a pular (lista de edicao: atraso do codificador, ex. MP3 1105)
        uint64_t skip = t.media_start > 0 && t.timescale ? static_cast<uint64_t>(t.media_start) * t.rate / t.timescale : 0;
        if (t.codec == mp4::Codec::PCM) {
            PcmBuilder b;
            double secs = t.rate ? static_cast<double>(t.pcm_frames) / t.rate : 1;
            if (!b.begin(pcm, t.rate, secs)) return fail("memoria insuficiente");
            int16_t tmp[1024 * 2];
            uint32_t bps = t.bits / 8u, ch = t.channels, fb = bps * ch;
            for (uint32_t c = 0; c < t.n && !b.overflow; ++c) {
                uint32_t len;
                const uint8_t* s = mp4_.sample(t, c, len);
                if (!s) continue;
                uint32_t nf = len / fb, done = 0;
                while (done < nf) {
                    uint32_t k = nf - done < 1024 ? nf - done : 1024;
                    for (uint32_t i = 0; i < k; ++i)
                        for (uint32_t q = 0; q < 2; ++q) {
                            uint32_t cc = q < ch ? q : 0;
                            const uint8_t* p = s + static_cast<size_t>(done + i) * fb + static_cast<size_t>(cc) * bps;
                            int32_t v = 0;
                            if (t.is_float) {
                                uint32_t bits = t.big_endian ? mp4::be32(p) : img::le32(p);
                                float f = __builtin_bit_cast(float, bits);
                                v = static_cast<int32_t>((f < -1 ? -1 : f > 1 ? 1 : f) * 32767.0f);
                            } else if (bps == 1) v = (static_cast<int32_t>(p[0]) - 128) << 8;
                            else if (bps == 2) v = static_cast<int16_t>(t.big_endian ? (p[0] << 8 | p[1]) : (p[1] << 8 | p[0]));
                            else if (bps == 3) v = static_cast<int16_t>(t.big_endian ? (p[0] << 8 | p[1]) : (p[2] << 8 | p[1]));
                            else v = static_cast<int16_t>(t.big_endian ? (p[0] << 8 | p[1]) : (p[3] << 8 | p[2]));
                            tmp[i * 2 + q] = static_cast<int16_t>(v);
                        }
                    b.push(tmp, static_cast<int>(k), 2);
                    done += k;
                }
            }
            b.finish();
            has_audio = pcm.frames > 0;
            return true;
        }
        if (const char* e = audio::mp4_audio_es(mp4_, t, es)) { es.release(); return fail(e); }
        // duracao apresentada (lista de edicao): corta o enchimento do ultimo quadro AAC/MP3
        uint64_t limit = t.edit_dur > 0 && t.timescale ? static_cast<uint64_t>(t.edit_dur) * t.rate / t.timescale : 0;
        void* mem = nullptr;
        audio::Decoder* dec = nullptr;
        if (t.codec == mp4::Codec::MP3) { mem = kmalloc(sizeof(audio::Mp3Decoder)); if (mem) dec = new (mem) audio::Mp3Decoder(); }
        else if (t.codec == mp4::Codec::FLAC) { mem = kmalloc(sizeof(audio::FlacDecoder)); if (mem) dec = new (mem) audio::FlacDecoder(); }
        else if (t.codec == mp4::Codec::AAC) { mem = kmalloc(sizeof(audio::AacDecoder)); if (mem) dec = new (mem) audio::AacDecoder(); }
        if (dec) {
            ok = run_decoder(*dec, reinterpret_cast<const uint8_t*>(es.data), es.size, skip, limit);
            dec->release();
            kfree(mem);
        }
        es.release();
        return ok;
    }
};

} // namespace media

