#pragma once
// GiraOS Elite v1.13: derivacao da saida de audio (Tap) + voz do Narrador.
//
// O Tap e um audio::Sink que fica entre os produtores (leitor de musica, radio/TV, Estudio)
// e o driver real (HDA/AC'97/virtio-snd/mixer do simulador). Ele:
//   1. mistura a voz do Narrador (16 kHz mono -> taxa do driver, estereo) por cima do que
//      estiver tocando, com "ducking" de -9 dB na musica enquanto a voz fala;
//   2. quando nada mais toca, empurra a voz sozinho (pump() a cada tick da area de trabalho);
//   3. copia o PCM final para um anel de captura usado pela gravacao de tela em MP4.
// Reamostragem linear 16 kHz -> R: posicao fracionaria em ponto fixo 32.32.
#include "sink.hpp"
#include "tts.hpp"

namespace audio {

class Narrator {
public:
    bool enabled = false;
    tts::Voice voice{};
    int spoken = 0;                        // falas sintetizadas (estatistica/testes)
    char last[160] = "";

    void release() { pcm_.release(); len_ = pos_ = 0; }   // sem destrutor: objeto global do kernel
    // Fala 'text' interrompendo a fala anterior (como os leitores de tela fazem).
    bool say(const char* text, bool force = false) {
        if ((!enabled && !force) || !text || !*text) return false;
        if (kstd::streq(text, last) && pos_ < len_) return true;      // mesma fala ainda em curso
        kstd::strcpy_safe(last, text, sizeof(last));
        pcm_.clear();
        len_ = tts::synth(text, pcm_, voice);
        pos_ = 0; frac_ = 0;
        if (len_) ++spoken;
        return len_ > 0;
    }
    void stop() { pos_ = len_; }
    bool speaking() const { return pos_ < len_; }
    size_t length() const { return len_; }
    const int16_t* samples() const { return reinterpret_cast<const int16_t*>(pcm_.data); }
    // Soma a voz a 'n' quadros estereo a 'rate' Hz. Retorna true se havia voz.
    bool mix(int16_t* st, uint32_t n, uint32_t rate, int gain_q8 = 256) {
        if (pos_ >= len_ || !rate) return false;
        const int16_t* v = samples();
        uint64_t step = (static_cast<uint64_t>(tts::FS) << 32) / rate;
        for (uint32_t i = 0; i < n && pos_ < len_; ++i) {
            int32_t a = v[pos_], b = pos_ + 1 < len_ ? v[pos_ + 1] : 0;
            int32_t s = a + static_cast<int32_t>((static_cast<int64_t>(b - a) * static_cast<int64_t>(frac_ >> 16)) >> 16);
            s = s * gain_q8 >> 8;
            for (int c = 0; c < 2; ++c) {
                int32_t m = st[i * 2 + c] + s;
                st[i * 2 + c] = static_cast<int16_t>(m > 32767 ? 32767 : m < -32768 ? -32768 : m);
            }
            frac_ += step;
            pos_ += static_cast<size_t>(frac_ >> 32);
            frac_ &= 0xFFFFFFFFull;
        }
        return true;
    }

private:
    kbuf pcm_{};
    size_t len_ = 0, pos_ = 0;
    uint64_t frac_ = 0;
};

inline Narrator& narrator() { static constinit Narrator n{}; return n; }

class Tap : public Sink {
public:
    static constexpr uint32_t RING = 1u << 17;          // 131072 quadros (2,7 s a 48 kHz)
    void attach(Sink* real) { real_ = real; }
    Sink* real() const { return real_; }
    const char* name() const override { return real_ ? real_->name() : "nenhuma"; }
    uint32_t rate() const override { return real_ ? real_->rate() : 48000; }
    uint32_t writable() override { return real_ ? real_->writable() : 0; }
    void stop() override { if (real_) real_->stop(); }
    bool running() const override { return real_ && real_->running(); }
    uint64_t frames_played() const override { return real_ ? real_->frames_played() : 0; }
    void write(const int16_t* pcm, uint32_t n) override {
        if (!real_) return;
        wrote_ = true;
        while (n) {
            uint32_t k = n > CH ? CH : n;
            for (uint32_t i = 0; i < k * 2; ++i) tmp_[i] = pcm[i];
            if (narrator().speaking()) {           // ducking: musica a ~35 % enquanto a voz fala
                for (uint32_t i = 0; i < k * 2; ++i) tmp_[i] = static_cast<int16_t>(tmp_[i] * 90 / 256);
                narrator().mix(tmp_, k, rate());
            }
            real_->write(tmp_, k);
            capture(tmp_, k);
            pcm += k * 2; n -= k;
        }
    }
    // Sem outro produtor ativo, toca a voz sozinha. Chamado a cada tick.
    void pump() {
        bool w = wrote_;
        wrote_ = false;
        if (!real_ || w || !narrator().speaking()) return;
        uint32_t can = real_->writable();
        if (can > CH) can = CH;
        if (!can) return;
        for (uint32_t i = 0; i < can * 2; ++i) tmp_[i] = 0;
        narrator().mix(tmp_, can, rate());
        real_->write(tmp_, can);
        capture(tmp_, can);
    }
    // ---- captura para a gravacao de tela
    bool start_capture() {
        if (!ring_) ring_ = static_cast<int16_t*>(kmalloc(static_cast<size_t>(RING) * 4));
        if (!ring_) return false;
        head_ = tail_ = 0; capturing_ = true; dropped_ = 0;
        return true;
    }
    void stop_capture() { capturing_ = false; if (ring_) { kfree(ring_); ring_ = nullptr; } }
    bool capturing() const { return capturing_; }
    uint32_t available() const { return static_cast<uint32_t>(head_ - tail_); }
    uint32_t read(int16_t* dst, uint32_t n) {
        uint32_t a = available();
        if (n > a) n = a;
        for (uint32_t i = 0; i < n; ++i) { uint32_t p = static_cast<uint32_t>((tail_ + i) & (RING - 1)); dst[i * 2] = ring_[p * 2]; dst[i * 2 + 1] = ring_[p * 2 + 1]; }
        tail_ += n;
        return n;
    }
    uint64_t captured_total() const { return head_; }
    uint64_t dropped() const { return dropped_; }
    // Teste: injeta PCM como se viesse de um produtor
    void inject_for_test(const int16_t* pcm, uint32_t n) { capture(pcm, n); }

private:
    static constexpr uint32_t CH = 1024;
    void capture(const int16_t* p, uint32_t n) {
        if (!capturing_ || !ring_) return;
        for (uint32_t i = 0; i < n; ++i) {
            if (head_ - tail_ >= RING) { ++tail_; ++dropped_; }          // anel cheio: descarta o mais antigo
            uint32_t q = static_cast<uint32_t>(head_ & (RING - 1));
            ring_[q * 2] = p[i * 2]; ring_[q * 2 + 1] = p[i * 2 + 1];
            ++head_;
        }
    }
    Sink* real_ = nullptr;
    int16_t tmp_[CH * 2]{};
    int16_t* ring_ = nullptr;
    uint64_t head_ = 0, tail_ = 0, dropped_ = 0;
    bool wrote_ = false, capturing_ = false;
};

inline Tap& tap() { static constinit Tap t{}; return t; }

}  // namespace audio

