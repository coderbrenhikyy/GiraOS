#pragma once
// GiraOS Elite v1.9 — reamostragem linear continua Decoder -> Sink.
// Passo em ponto fixo Q32: step = (r_src << 32) / r_dst. A cada amostra de saida,
// y = a + (b - a) * f, com f = frac >> 16 (Q16), a = x[i], b = x[i+1]. O ultimo
// quadro de cada bloco decodificado e mantido como x[0] do bloco seguinte, de modo que
// a interpolacao e continua entre blocos (sem estalos na fronteira). Erro de fase
// acumulado: |e| <= 2^-32 amostra por amostra de saida (a parte inteira e exata).
#include "decoder.hpp"
#include "sink.hpp"
#include "../kmath.hpp"

namespace audio {

class Resampler {
public:
    static constexpr int BLOCK = 1024;
    void reset() { len_ = pos_ = 0; frac_ = 0; }
    // Escreve o quanto couber na saida. Devolve quadros escritos; starved = o decoder nao
    // tinha dados (subfluxo).
    uint32_t pump(Decoder& dec, Sink& sink, int volume, bool& starved, uint32_t max_frames = 0xFFFFFFFFu) {
        starved = false;
        if (!dec.rate()) return 0;
        uint32_t room = sink.writable();
        if (room > max_frames) room = max_frames;
        uint32_t dst = sink.rate() ? sink.rate() : 48000;
        uint64_t step = (static_cast<uint64_t>(dec.rate()) << 32) / dst;
        uint32_t total = 0;
        while (room) {
            uint32_t chunk = room > BLOCK ? BLOCK : room, made = 0;
            while (made < chunk) {
                if (pos_ + 1 >= len_) {
                    uint32_t keep = 0;
                    if (len_) { buf_[0] = buf_[(len_ - 1) * 2]; buf_[1] = buf_[(len_ - 1) * 2 + 1]; pos_ -= len_ - 1; keep = 1; }
                    int got = dec.decode(dec_, BLOCK);
                    if (got <= 0) { starved = true; len_ = keep; break; }
                    uint32_t ch = dec.channels() ? dec.channels() : 1;
                    for (int i = 0; i < got; ++i) {
                        buf_[(keep + i) * 2]     = dec_[i * ch];
                        buf_[(keep + i) * 2 + 1] = dec_[i * ch + (ch > 1 ? 1 : 0)];
                    }
                    len_ = keep + static_cast<uint32_t>(got);
                    if (pos_ + 1 >= len_) continue;
                }
                uint32_t f = static_cast<uint32_t>(frac_ >> 16);
                for (int c = 0; c < 2; ++c) {
                    int32_t a = buf_[pos_ * 2 + c], b = buf_[(pos_ + 1) * 2 + c];
                    int32_t v = a + static_cast<int32_t>((static_cast<int64_t>(b - a) * f) >> 16);
                    out_[made * 2 + c] = kmath::clip16((v * volume) / 100);
                }
                ++made;
                frac_ += step;
                pos_ += static_cast<uint32_t>(frac_ >> 32);
                frac_ &= 0xFFFFFFFFULL;
            }
            if (made) { sink.write(out_, made); total += made; room -= made; }
            if (starved || !made) break;
        }
        return total;
    }
private:
    int16_t  dec_[BLOCK * 2]{};
    int16_t  buf_[(BLOCK + 1) * 2]{};
    int16_t  out_[BLOCK * 2]{};
    uint32_t len_ = 0, pos_ = 0;
    uint64_t frac_ = 0;
};

} // namespace audio

