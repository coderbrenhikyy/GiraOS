#pragma once
#include "decoder.hpp"
#include "mp3.hpp"
#include "vorbis.hpp"
#include "aac.hpp"
#include "m4a.hpp"
#include "sink.hpp"
#include "../vfs.hpp"
#include "../archive.hpp"

// GiraAudio — motor de reproducao: fila, play/pause/seek/volume, reamostragem
// linear para a taxa do dispositivo, canal mono -> estereo e analisador de
// espectro (FFT de 1024 pontos em 32 bandas logaritmicas).
namespace audio {

enum class PlayState : uint8_t { STOPPED, PLAYING, PAUSED };

class Player {
public:
    void init(OmniFS* fs, Sink* sink) { fs_ = fs; sink_ = sink; volume_ = 80; }
    void set_sink(Sink* s) { sink_ = s; }
    Sink* sink() const { return sink_; }

    static bool is_audio(const OmniFS& fs, int idx) {
        const OmniNode& n = fs.node(idx);
        if (n.is_dir) return false;
        archive::Kind k = archive::detect(n.name, reinterpret_cast<const uint8_t*>(n.content), n.size_bytes).kind;
        return k == archive::Kind::WAV || k == archive::Kind::MP3 || k == archive::Kind::FLAC || k == archive::Kind::OGG || k == archive::Kind::AAC ||
               k == archive::Kind::M4A;
    }

    // Adiciona um arquivo (ou todos os audios de uma pasta) a fila.
    int enqueue(int idx) {
        int added = 0;
        if (fs_->node(idx).is_dir) {
            kvec<int> kids;
            fs_->children_of(idx, kids);
            for (size_t i = 0; i < kids.size; ++i) if (is_audio(*fs_, kids[i])) { queue_.push(kids[i]); ++added; }
            kids.release();
        } else if (is_audio(*fs_, idx)) { queue_.push(idx); ++added; }
        return added;
    }

    void clear_queue() { stop(); queue_.clear(); current_ = -1; }

    bool play_index(int qi) {
        if (qi < 0 || static_cast<size_t>(qi) >= queue_.size) return false;
        close_decoder();
        current_ = qi;
        int node = queue_[static_cast<size_t>(qi)];
        const OmniNode& n = fs_->node(node);
        src_ = reinterpret_cast<const uint8_t*>(n.content);
        src_len_ = n.size_bytes;
        src_node_ = node;
        archive::Kind k = archive::detect(n.name, src_, src_len_).kind;
        switch (k) {
            case archive::Kind::WAV:  dec_ = make<WavDecoder>(); break;
            case archive::Kind::FLAC: dec_ = make<FlacDecoder>(); break;
            case archive::Kind::MP3:  dec_ = make<Mp3Decoder>(); break;
            case archive::Kind::OGG:  dec_ = make<VorbisDecoder>(); break;
            case archive::Kind::AAC:  dec_ = make<AacDecoder>(); break;
            case archive::Kind::M4A:  dec_ = make<M4aDecoder>(); break;
            default: dec_ = nullptr; break;
        }
        if (!dec_) { last_error_ = "formato de audio nao reconhecido"; return false; }
        if (!dec_->open(src_, src_len_)) { last_error_ = dec_->error(); close_decoder(); return false; }
        frac_ = 0;
        have_prev_ = false;
        buf_len_ = buf_pos_ = 0;
        state_ = PlayState::PLAYING;
        last_error_ = nullptr;
        return true;
    }

    bool play_node(int node) {
        for (size_t i = 0; i < queue_.size; ++i) if (queue_[i] == node) return play_index(static_cast<int>(i));
        if (!enqueue(node)) { last_error_ = "nao e um arquivo de audio"; return false; }
        return play_index(static_cast<int>(queue_.size) - 1);
    }

    void toggle() {
        if (state_ == PlayState::PLAYING) state_ = PlayState::PAUSED;
        else if (state_ == PlayState::PAUSED) state_ = PlayState::PLAYING;
        else if (queue_.size) play_index(current_ < 0 ? 0 : current_);
    }
    void stop() { close_decoder(); state_ = PlayState::STOPPED; }
    void next() { if (queue_.size) play_index(pick_next(true)); }
    void prev() {
        if (!queue_.size) return;
        // como nos players comuns: depois de 3 s, "anterior" volta ao inicio da faixa
        if (position_sec() >= 3 && dec_) { seek_seconds(0); return; }
        play_index(current_ <= 0 ? static_cast<int>(queue_.size) - 1 : current_ - 1);
    }

    // ---- aleatorio / repetir ----
    enum class Repeat : uint8_t { OFF, ALL, ONE };
    void set_shuffle(bool on) { shuffle_ = on; }
    bool shuffle() const { return shuffle_; }
    void cycle_repeat() { repeat_ = repeat_ == Repeat::OFF ? Repeat::ALL : (repeat_ == Repeat::ALL ? Repeat::ONE : Repeat::OFF); }
    Repeat repeat() const { return repeat_; }

    // ---- equalizador de 3 bandas (graves 100 Hz, medios 1 kHz, agudos 8 kHz), -12..+12 dB ----
    static constexpr int EQ_BANDS = 3;
    void set_eq(int band, int db) {
        if (band < 0 || band >= EQ_BANDS) return;
        eq_db_[band] = static_cast<int8_t>(kstd::clamp_i32(db, -12, 12));
        eq_dirty_ = true;
    }
    int eq(int band) const { return (band >= 0 && band < EQ_BANDS) ? eq_db_[band] : 0; }
    bool eq_flat() const { return !eq_db_[0] && !eq_db_[1] && !eq_db_[2]; }
    void set_volume(int v) { volume_ = kstd::clamp_i32(v, 0, 100); }
    int volume() const { return volume_; }

    void seek_seconds(uint32_t sec) {
        if (!dec_) return;
        uint64_t f = static_cast<uint64_t>(sec) * dec_->rate();
        if (dec_->total_frames()) f = kstd::min_u64(f, dec_->total_frames());
        dec_->seek(f);
        buf_len_ = buf_pos_ = 0;
        have_prev_ = false;
    }

    // Alimenta a saida (chamado a cada quadro do laco principal). Retorna quadros escritos.
    uint32_t pump() {
        if (!sink_ || !dec_ || state_ != PlayState::PLAYING) return 0;
        // Arquivo alterado/apagado durante a reproducao: para com seguranca.
        const OmniNode& n = fs_->node(src_node_);
        if (!n.used || reinterpret_cast<const uint8_t*>(n.content) != src_ || n.size_bytes != src_len_) { stop(); last_error_ = "arquivo alterado durante a reproducao"; return 0; }
        uint32_t room = sink_->writable();
        uint32_t written = 0;
        int16_t out[1024 * 2];
        uint32_t dst_rate = sink_->rate();
        uint64_t step = (static_cast<uint64_t>(dec_->rate()) << 32) / dst_rate;
        if (eq_dirty_ || eq_rate_ != dst_rate) design_eq(dst_rate);
        bool eq_on = !eq_flat();
        while (room > 0) {
            uint32_t chunk = room > 1024 ? 1024 : room;
            uint32_t made = 0;
            while (made < chunk) {
                // garante amostras de origem disponiveis (precisamos de s0 e s1)
                if (buf_pos_ + 1 >= buf_len_) {
                    // quadros a pular na proxima leitura (reducao de taxa com passo > 1)
                    uint32_t carry = (buf_len_ && buf_pos_ >= buf_len_ - 1) ? buf_pos_ - (buf_len_ - 1) : 0;
                    if (buf_len_ && buf_pos_ < buf_len_) { prev_l_ = buf_[buf_pos_ * 2]; prev_r_ = buf_[buf_pos_ * 2 + 1]; have_prev_ = true; }
                    int got = dec_->decode(dec_buf_, 1024);
                    if (got <= 0) { finished_ = true; break; }
                    uint32_t ch = dec_->channels();
                    buf_[0] = have_prev_ ? prev_l_ : dec_buf_[0];
                    buf_[1] = have_prev_ ? prev_r_ : dec_buf_[ch > 1 ? 1 : 0];
                    for (int i = 0; i < got; ++i) {
                        buf_[(i + 1) * 2] = dec_buf_[i * ch];
                        buf_[(i + 1) * 2 + 1] = dec_buf_[i * ch + (ch > 1 ? 1 : 0)];
                    }
                    buf_len_ = static_cast<uint32_t>(got) + 1;
                    buf_pos_ = carry < buf_len_ ? carry : buf_len_ - 1;
                    if (buf_pos_ + 1 >= buf_len_) continue;
                }
                uint32_t f = static_cast<uint32_t>(frac_ >> 16); // 16 bits de fracao
                for (int c = 0; c < 2; ++c) {
                    int32_t a = buf_[buf_pos_ * 2 + c], b = buf_[(buf_pos_ + 1) * 2 + c];
                    int32_t v = a + static_cast<int32_t>((static_cast<int64_t>(b - a) * f) >> 16);
                    if (eq_on) v = static_cast<int32_t>(eq_sample(c, static_cast<float>(v)));
                    out[made * 2 + c] = kmath::clip16((v * volume_) / 100);
                }
                ++made;
                frac_ += step;
                buf_pos_ += static_cast<uint32_t>(frac_ >> 32);
                frac_ &= 0xFFFFFFFFULL;
            }
            if (made) {
                sink_->write(out, made);
                for (uint32_t i = 0; i < made; ++i) {
                    spec_[spec_pos_] = static_cast<int16_t>((out[i * 2] + out[i * 2 + 1]) / 2);
                    spec_pos_ = (spec_pos_ + 1) & 1023;
                }
                written += made;
                total_out_ += made;
                room -= made;
            }
            if (finished_) {
                finished_ = false;
                int nx = pick_next(false);
                if (nx >= 0) play_index(nx);
                else { stop(); }
                break;
            }
        }
        return written;
    }

    // Espectro em 32 bandas (0..255) a partir das ultimas 1024 amostras.
    void spectrum(uint8_t* bands, int count) const {
        static float re[1024], im[1024];
        for (int i = 0; i < 1024; ++i) {
            float w = 0.5f - 0.5f * static_cast<float>(kmath::cos(2 * kmath::PI * i / 1023));
            re[i] = spec_[(spec_pos_ + i) & 1023] * w / 32768.0f;
            im[i] = 0;
        }
        kmath::fft(re, im, 1024);
        for (int b = 0; b < count; ++b) {
            // faixas logaritmicas de ~40 Hz ate ~20 kHz
            int lo = static_cast<int>(kmath::pow(2.0, 1 + 8.0 * b / count));
            int hi = static_cast<int>(kmath::pow(2.0, 1 + 8.0 * (b + 1) / count));
            if (hi <= lo) hi = lo + 1;
            if (hi > 512) hi = 512;
            float mx = 0;
            for (int k = lo; k < hi; ++k) { float m = re[k] * re[k] + im[k] * im[k]; if (m > mx) mx = m; }
            double db = 10 * kmath::log(mx + 1e-12) / kmath::log(10.0); // ~ -120..+30
            int v = static_cast<int>((db + 60) * 255 / 75);
            bands[b] = static_cast<uint8_t>(kstd::clamp_i32(v, 0, 255));
        }
    }

    PlayState state() const { return state_; }
    const Decoder* decoder() const { return dec_; }
    int current() const { return current_; }
    int current_node() const { return current_ >= 0 && static_cast<size_t>(current_) < queue_.size ? queue_[static_cast<size_t>(current_)] : -1; }
    const kvec<int>& queue() const { return queue_; }
    uint64_t total_output_frames() const { return total_out_; }
    const char* last_error() const { return last_error_; }
    uint32_t position_sec() const { return dec_ && dec_->rate() ? static_cast<uint32_t>(dec_->position() / dec_->rate()) : 0; }
    uint32_t duration_sec() const { return dec_ && dec_->rate() ? static_cast<uint32_t>(dec_->total_frames() / dec_->rate()) : 0; }

private:
    // Proxima faixa: respeita repetir/aleatorio. manual = pedido do usuario
    // (avanca mesmo com "repetir uma"). -1 = fim da fila.
    int pick_next(bool manual) {
        int n = static_cast<int>(queue_.size);
        if (n <= 0) return -1;
        if (!manual && repeat_ == Repeat::ONE && current_ >= 0) return current_;
        if (shuffle_ && n > 1) {
            rng_ = rng_ * 1103515245u + 12345u;
            int r = static_cast<int>((rng_ >> 8) % static_cast<uint32_t>(n - 1));
            return r >= current_ ? r + 1 : r;
        }
        if (current_ + 1 < n) return current_ + 1;
        return (manual || repeat_ == Repeat::ALL) ? 0 : -1;
    }

    // Biquads RBJ: prateleira de graves, pico nos medios, prateleira de agudos.
    struct Biquad { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; float z1[2] = {0, 0}, z2[2] = {0, 0}; };
    void design_eq(uint32_t rate) {
        eq_rate_ = rate; eq_dirty_ = false;
        static constexpr double FREQ[EQ_BANDS] = {100.0, 1000.0, 8000.0};
        for (int b = 0; b < EQ_BANDS; ++b) {
            double A = kmath::pow(10.0, eq_db_[b] / 40.0);
            double w0 = 2.0 * kmath::PI * FREQ[b] / (rate ? rate : 48000);
            double cs = kmath::cos(w0), sn = kmath::sin(w0);
            double b0, b1, b2, a0, a1, a2;
            if (b == 1) { // pico, Q = 0.9
                double alpha = sn / (2.0 * 0.9);
                b0 = 1 + alpha * A; b1 = -2 * cs; b2 = 1 - alpha * A;
                a0 = 1 + alpha / A; a1 = -2 * cs; a2 = 1 - alpha / A;
            } else {      // prateleiras, S = 1
                double alpha = sn / 2.0 * kmath::sqrt(2.0);
                double sq = 2.0 * kmath::sqrt(A) * alpha;
                if (b == 0) {
                    b0 = A * ((A + 1) - (A - 1) * cs + sq); b1 = 2 * A * ((A - 1) - (A + 1) * cs); b2 = A * ((A + 1) - (A - 1) * cs - sq);
                    a0 = (A + 1) + (A - 1) * cs + sq; a1 = -2 * ((A - 1) + (A + 1) * cs); a2 = (A + 1) + (A - 1) * cs - sq;
                } else {
                    b0 = A * ((A + 1) + (A - 1) * cs + sq); b1 = -2 * A * ((A - 1) + (A + 1) * cs); b2 = A * ((A + 1) + (A - 1) * cs - sq);
                    a0 = (A + 1) - (A - 1) * cs + sq; a1 = 2 * ((A - 1) - (A + 1) * cs); a2 = (A + 1) - (A - 1) * cs - sq;
                }
            }
            Biquad& q = eq_[b];
            q.b0 = static_cast<float>(b0 / a0); q.b1 = static_cast<float>(b1 / a0); q.b2 = static_cast<float>(b2 / a0);
            q.a1 = static_cast<float>(a1 / a0); q.a2 = static_cast<float>(a2 / a0);
        }
    }
    float eq_sample(int ch, float x) {
        for (Biquad& q : eq_) {   // forma direta II transposta
            float y = q.b0 * x + q.z1[ch];
            q.z1[ch] = q.b1 * x - q.a1 * y + q.z2[ch];
            q.z2[ch] = q.b2 * x - q.a2 * y;
            x = y;
        }
        return x;
    }

    template <typename T> Decoder* make() {
        void* mem = kmalloc(sizeof(T));
        if (!mem) return nullptr;
        return new (mem) T();
    }
    void close_decoder() {
        if (dec_) { dec_->release(); kfree(dec_); dec_ = nullptr; }
    }

    OmniFS* fs_ = nullptr;
    Sink* sink_ = nullptr;
    kvec<int> queue_{};
    int current_ = -1;
    Decoder* dec_ = nullptr;
    const uint8_t* src_ = nullptr;
    size_t src_len_ = 0;
    int src_node_ = -1;
    PlayState state_ = PlayState::STOPPED;
    int volume_ = 80;
    bool shuffle_ = false;
    Repeat repeat_ = Repeat::OFF;
    uint32_t rng_ = 0x9E3779B9u;
    int8_t eq_db_[EQ_BANDS] = {0, 0, 0};
    Biquad eq_[EQ_BANDS]{};
    bool eq_dirty_ = true;
    uint32_t eq_rate_ = 0;
    uint64_t frac_ = 0;
    int16_t dec_buf_[1024 * 2]{};
    int16_t buf_[(1024 + 1) * 2]{};
    uint32_t buf_len_ = 0, buf_pos_ = 0;
    int16_t prev_l_ = 0, prev_r_ = 0;
    bool have_prev_ = false, finished_ = false;
    int16_t spec_[1024]{};
    int spec_pos_ = 0;
    uint64_t total_out_ = 0;
    const char* last_error_ = nullptr;
};
} // namespace audio

