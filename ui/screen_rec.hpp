#pragma once
// GiraOS Elite v1.12/v1.13: gravacao de tela.
//
//  v1.13 (padrao): MP4 com video H.264 (codificador nativo, perfil Baseline) e som do
//  sistema em FLAC (o que toca no leitor, radio/TV e a voz do Narrador, capturado pelo
//  audio::Tap). Tela inteira (Win+Alt+R) ou area (Win+Shift+R). Ate 5 minutos.
//   * Reducao por media de caixa s x s, s = teto(max(L, A) / 960) -> 1366x768 vira 682x384.
//   * Taxa de quadros variavel: cada amostra de video dura o tempo real ate a proxima
//     (escala 90 kHz), entao o MP4 toca na velocidade real mesmo se o laco atrasar.
//   * Sincronia A/V: o audio e completado com silencio ate t * taxa amostras quando nada
//     toca, entao a faixa de audio tem a duracao do video (+- 1 bloco FLAC de 85 ms).
//  v1.12 ("gravar gif"): GIF animado de ate 120 quadros, alvo de 640 px.
//  Ambos gravam a partir do backbuffer (sem filtros de cor/luz noturna, como a captura).
#include "screenshot.hpp"
#include "../kernel/gif_enc.hpp"
#include "../kernel/media/h264_enc.hpp"
#include "../kernel/media/mp4.hpp"
#include "../kernel/audio/flac_enc.hpp"
#include "../kernel/audio/tap.hpp"

namespace srec {

constexpr int32_t TARGET = 640;
constexpr int32_t TARGET_MP4 = 960;
constexpr uint64_t FRAME_MS = 100;
constexpr uint64_t MP4_MAX_MS = 5ull * 60 * 1000;
enum Format : uint8_t { GIF = 0, MP4 = 1 };

inline int32_t scale_for(int32_t w, int32_t h, int32_t target = TARGET) {
    int32_t m = w > h ? w : h;
    int32_t s = (m + target - 1) / target;
    return s < 1 ? 1 : s;
}

// Media de caixa s x s do retangulo r para dst (dw x dh). Exposta para teste.
inline void downscale(const Compositor& g, Rect r, int32_t s, uint32_t* dst, int32_t dw, int32_t dh) {
    uint32_t n = static_cast<uint32_t>(s * s);
    for (int32_t y = 0; y < dh; ++y)
        for (int32_t x = 0; x < dw; ++x) {
            uint32_t sr = 0, sg = 0, sb = 0;
            for (int32_t j = 0; j < s; ++j)
                for (int32_t i = 0; i < s; ++i) {
                    uint32_t v = g.pixel_raw(r.x + x * s + i, r.y + y * s + j);
                    sr += (v >> 16) & 255; sg += (v >> 8) & 255; sb += v & 255;
                }
            dst[static_cast<size_t>(y) * dw + x] = 0xFF000000u | (((sr + n / 2) / n) << 16) | (((sg + n / 2) / n) << 8) | ((sb + n / 2) / n);
        }
}

class Recorder {
public:
    bool active() const { return active_; }
    Format format() const { return fmt_; }
    int frames() const { return fmt_ == GIF ? enc_.frame_count() : vframes_; }
    uint64_t elapsed_ms(uint64_t now) const { return active_ && now > t0_ ? now - t0_ : 0; }
    int32_t out_w() const { return dw_; }
    int32_t out_h() const { return dh_; }
    Rect source() const { return r_; }
    // v1.13: gravacao que acompanha uma janela: move a origem mantendo o tamanho
    // (a saida tem dimensoes fixas), presa dentro da tela.
    void move_source(const Compositor& g, int32_t x, int32_t y) {
        if (!active_) return;
        Rect sc = g.screen();
        int32_t mx = sc.x + sc.w - r_.w, my = sc.y + sc.h - r_.h;
        r_.x = x < sc.x ? sc.x : (x > mx ? mx : x);
        r_.y = y < sc.y ? sc.y : (y > my ? my : y);
    }
    bool has_audio() const { return at_ >= 0; }
    uint64_t audio_frames() const { return afed_; }
    uint64_t audio_captured() const { return acap_; }
    uint32_t audio_rate() const { return arate_; }
    uint64_t video_ms() const { return vms_; }
    size_t bytes() const { return bytes_; }

    bool start(const Compositor& g, Rect r, uint64_t now, Format f = GIF, audio::Tap* tap = nullptr) {
        stop_discard();
        r = r.intersect(g.screen());
        if (r.w < 16 || r.h < 16 || !g.double_buffered()) return false;
        fmt_ = f;
        s_ = scale_for(r.w, r.h, f == MP4 ? TARGET_MP4 : TARGET);
        dw_ = r.w / s_; dh_ = r.h / s_;
        if (f == MP4) { dw_ &= ~1; dh_ &= ~1; }
        if (dw_ < 16 || dh_ < 16) return false;
        buf_ = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(dw_) * dh_ * 4));
        if (!buf_) return false;
        if (f == GIF) {
            if (!enc_.begin(dw_, dh_, 0)) { release_buf(); return false; }
        } else if (!begin_mp4(tap)) { release_mp4(); release_buf(); return false; }
        r_ = r; active_ = true; t0_ = now; last_ = 0; full_ = false;
        return true;
    }
    // Chamado a cada tick. Retorna true quando o limite foi atingido (o chamador salva).
    bool tick(const Compositor& g, uint64_t now) {
        if (!active_ || full_) return full_;
        if (fmt_ == MP4) pull_audio(now, false);
        if (last_ && now - last_ < FRAME_MS) return false;
        if (last_) pending_delay_ = static_cast<int32_t>(now - last_);
        grab(g, now);
        if (fmt_ == MP4 && now - t0_ >= MP4_MAX_MS) full_ = true;
        return full_;
    }
    // Encerra e devolve o arquivo. false se nada foi gravado.
    bool finish(const Compositor& g, uint64_t now, kbuf& out) {
        if (!active_) return false;
        if (!full_ && buf_) {   // quadro final com o estado atual (e o atraso do ultimo quadro pendente)
            if (last_ && now - last_ >= 20) { pending_delay_ = static_cast<int32_t>(now - last_); grab(g, now); }
        }
        bool ok;
        if (fmt_ == GIF) {
            flush_pending(FRAME_MS);
            ok = enc_.finish(out);
        } else {
            flush_pending(FRAME_MS);
            if (vframes_ == 0) ok = false;
            else {
                pull_audio(t0_ + vms_, true);
                if (at_ >= 0) { wr_.tracks[at_].cfg.clear(); fenc_->streaminfo(wr_.tracks[at_].cfg, true); }
                ok = wr_.finish(out);
            }
            if (ok) bytes_ = out.size;
            release_mp4();
        }
        release_buf();
        active_ = false;
        return ok;
    }
    void stop_discard() {
        if (active_ && fmt_ == GIF) enc_.release();
        if (fmt_ == MP4) release_mp4();
        release_buf(); active_ = false; full_ = false; have_frame_ = false;
    }

private:
    // GIF e MP4 guardam a duracao junto do quadro; como so sabemos quanto o quadro durou
    // quando chega o proximo, cada quadro fica pendente ate a captura seguinte.
    void grab(const Compositor& g, uint64_t now) {
        flush_pending(pending_delay_);
        if (full_) return;
        downscale(g, r_, s_, buf_, dw_, dh_);
        if (fmt_ == MP4) {
            bool key = false;
            sample_.clear();
            if (!h264_->encode_rgb(buf_, dw_, sample_, key)) { full_ = true; return; }
            key_ = key;
        }
        have_frame_ = true;
        last_ = now;
    }
    void flush_pending(int32_t delay) {
        if (!have_frame_) return;
        have_frame_ = false;
        if (fmt_ == MP4) {
            if (delay < 1) delay = 1;
            if (!wr_.add_sample(vt_, sample_.data, sample_.size, static_cast<uint32_t>(delay) * 90u, key_)) { full_ = true; return; }
            ++vframes_; vms_ += static_cast<uint64_t>(delay);
            bytes_ += sample_.size;
            if (bytes_ > (192u << 20)) full_ = true;
            return;
        }
        if (!enc_.add_frame(buf_, delay)) { full_ = true; return; }
        if (enc_.frame_count() >= img::GifEncoder::MAX_FRAMES - 1) full_ = true;   // deixa 1 vaga para o quadro final
    }
    bool begin_mp4(audio::Tap* tap) {
        void* em = kmalloc(sizeof(h264::Encoder));
        if (!em) return false;
        h264_ = new (em) h264::Encoder();
        h264::Encoder::Config c;
        c.width = dw_; c.height = dh_; c.fps_num = 10; c.fps_den = 1; c.qp = 27; c.gop = 50; c.range = 8;
        if (!h264_->begin(c)) return false;
        kbuf av;
        h264_->avcc(av);
        vt_ = wr_.add_video(static_cast<uint16_t>(dw_), static_cast<uint16_t>(dh_), 90000, reinterpret_cast<const uint8_t*>(av.data), av.size);
        av.release();
        if (vt_ < 0) return false;
        vframes_ = 0; vms_ = 0; bytes_ = 0; afed_ = 0; acap_ = 0; at_ = -1; tap_ = nullptr;
        if (tap && tap->real() && tap->start_capture()) {
            void* fm = kmalloc(sizeof(flac::Encoder));
            if (fm) fenc_ = new (fm) flac::Encoder();
            arate_ = tap->rate();
            pcm_ = static_cast<int16_t*>(kmalloc(sizeof(int16_t) * 2 * flac::Encoder::BLOCK));
            if (fenc_ && pcm_ && fenc_->begin(arate_, 2)) {
                kbuf si;
                fenc_->streaminfo(si, true);
                at_ = wr_.add_flac(arate_, 2, reinterpret_cast<const uint8_t*>(si.data), si.size);
                si.release();
            }
            if (at_ >= 0) tap_ = tap; else tap->stop_capture();
            npcm_ = 0;
        }
        return true;
    }
    // Drena o anel do Tap em blocos FLAC de 4096; completa com silencio ate o relogio.
    void pull_audio(uint64_t now, bool final) {
        if (at_ < 0 || !tap_) return;
        uint64_t want = (now > t0_ ? now - t0_ : 0) * arate_ / 1000;     // amostras que deveriam existir ate agora
        for (;;) {
            uint32_t room = static_cast<uint32_t>(flac::Encoder::BLOCK) - npcm_;
            uint32_t got = tap_->read(pcm_ + npcm_ * 2, room);
            npcm_ += got; acap_ += got;
            if (!got) {
                // nada tocando: silencio ate 'want' (com folga de 1/10 s para nao cortar audio atrasado)
                uint64_t have = afed_ + npcm_;
                uint64_t slack = final ? 0 : arate_ / 10;
                if (have + slack < want) {
                    uint64_t gap = want - slack - have;
                    uint32_t k = static_cast<uint32_t>(gap < room ? gap : room);
                    for (uint32_t i = 0; i < k * 2; ++i) pcm_[(npcm_ * 2) + i] = 0;
                    npcm_ += k;
                } else if (!final || npcm_ == 0) break;
            }
            if (npcm_ == static_cast<uint32_t>(flac::Encoder::BLOCK) || (final && npcm_ && afed_ + npcm_ >= want)) {
                fl_.clear();
                if (!fenc_->frame(pcm_, static_cast<int>(npcm_), fl_) || !wr_.add_sample(at_, fl_.data, fl_.size, npcm_, true)) { at_ = -1; return; }
                afed_ += npcm_; bytes_ += fl_.size;
                npcm_ = 0;
                if (final && afed_ >= want) break;
            }
        }
    }
    void release_mp4() {
        if (h264_) { h264_->~Encoder(); kfree(h264_); h264_ = nullptr; }
        if (fenc_) { fenc_->~Encoder(); kfree(fenc_); fenc_ = nullptr; }
        if (pcm_) { kfree(pcm_); pcm_ = nullptr; }
        if (tap_) { tap_->stop_capture(); tap_ = nullptr; }
        wr_.release();
        sample_.release(); fl_.release();
        at_ = -1; vt_ = -1;
    }
    void release_buf() { if (buf_) { kfree(buf_); buf_ = nullptr; } have_frame_ = false; }

    img::GifEncoder enc_{};
    h264::Encoder* h264_ = nullptr;
    flac::Encoder* fenc_ = nullptr;
    mp4::Writer wr_{};
    kbuf sample_{}, fl_{};
    audio::Tap* tap_ = nullptr;
    int16_t* pcm_ = nullptr;
    uint32_t npcm_ = 0, arate_ = 48000;
    int vt_ = -1, at_ = -1, vframes_ = 0;
    uint64_t vms_ = 0, afed_ = 0, acap_ = 0;
    size_t bytes_ = 0;
    bool key_ = false;
    Format fmt_ = GIF;
    uint32_t* buf_ = nullptr;
    Rect r_{0, 0, 0, 0};
    int32_t s_ = 1, dw_ = 0, dh_ = 0, pending_delay_ = static_cast<int32_t>(FRAME_MS);
    uint64_t t0_ = 0, last_ = 0;
    bool active_ = false, full_ = false, have_frame_ = false;
};

}  // namespace srec

