#pragma once
// GiraOS Elite v2.1 — mixagem de audio da timeline do Editor de Video.
// (modules/editores/kernel/media/audio_mix.hpp)
//
// O que este header FAZ (e o que NAO faz):
//  * Mixagem de ate 8 faixas mono para estereo, com lei de panorama de
//    potencia constante, ganho em dB, fades de entrada/saida, mute/solo e
//    deteccao de clipping (com flag, sem limitar em silencio — o
//    limitador e responsabilidade do estagio de exportacao).
//  * Forma de onda por picos min/max por balde (para desenhar a timeline).
//  * Medicao de loudness: RMS e pico, em dBFS. E uma medicao RMS simples,
//    NAO e LUFS (que exige ponderacao K e gating) — o valor e rotulado
//    como RMS/dBFS em todo lugar para nao confundir.
//  * Ducking: envelope de ganho da musica quando a voz passa do limiar.
//  * Tudo opera em float, buffers do chamador, sem alocacao. A
//    decodificacao das fontes continua sendo kernel/media/source.hpp; a
//    saida aqui e o mix pronto para o codificador (FLAC/PCM).
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "ed_math.hpp"

namespace edaudio {

// Lei de panorama de potencia constante: L=cos(a), R=sin(a), a em 0..90.
inline void pan_law(float pan, float& left, float& right) {
    float a = (edmath::clampf(pan, -1.0f, 1.0f) + 1.0f) * 0.78539816f;  // 0..pi/2
    left = edmath::cosf_(a);
    right = edmath::sinf_(a);
}

struct Track {
    const float* samples = nullptr;  // mono, frames amostras, buffer externo
    int32_t frames = 0;
    float gain_db = 0.0f;   // -60..+12
    float pan = 0.0f;       // -1 (esq) .. +1 (dir)
    int32_t fade_in = 0;    // quadros de fade de entrada (0 = sem fade)
    int32_t fade_out = 0;   // quadros de fade de saida
    bool mute = false;
    bool solo = false;
};

// Mistura `count` faixas em `out` (estereo intercalado, 2*frames floats).
// Retorna o pico absoluto do mix (0..inf). `clipped` = true se algum
// sample passou de |1.0| (o valor e grampeado em [-1,1] na saida).
// Faixas solo: se alguma faixa tem solo=true, so elas soam.
inline float mix(const Track* tracks, int32_t count, int32_t frames, float* out, bool& clipped) {
    clipped = false;
    if (!tracks || !out || count <= 0 || frames <= 0) return 0.0f;
    bool any_solo = false;
    for (int32_t i = 0; i < count; ++i)
        if (tracks[i].solo) any_solo = true;
    float peak = 0.0f;
    for (int32_t f = 0; f < frames; ++f) {
        float l = 0.0f, r = 0.0f;
        for (int32_t i = 0; i < count; ++i) {
            const Track& t = tracks[i];
            if (t.mute || (any_solo && !t.solo)) continue;
            if (!t.samples || f >= t.frames) continue;
            float g = edmath::powf_(10.0f, edmath::clampf(t.gain_db, -60.0f, 12.0f) / 20.0f);
            if (t.fade_in > 0 && f < t.fade_in) g *= static_cast<float>(f) / static_cast<float>(t.fade_in);
            if (t.fade_out > 0 && f >= frames - t.fade_out) {
                int32_t rem = frames - f;
                g *= static_cast<float>(rem) / static_cast<float>(t.fade_out);
            }
            float pl, pr;
            pan_law(t.pan, pl, pr);
            float s = t.samples[f] * g;
            l += s * pl;
            r += s * pr;
        }
        if (l > 1.0f || l < -1.0f || r > 1.0f || r < -1.0f) clipped = true;
        l = edmath::clampf(l, -1.0f, 1.0f);
        r = edmath::clampf(r, -1.0f, 1.0f);
        out[static_cast<size_t>(f) * 2] = l;
        out[static_cast<size_t>(f) * 2 + 1] = r;
        float p = edmath::maxf(edmath::absf(l), edmath::absf(r));
        if (p > peak) peak = p;
    }
    return peak;
}

// Forma de onda: min/max por balde. buckets <= 4096. out_min/out_max tem
// `buckets` entradas. Retorna false se os parametros forem invalidos.
inline bool waveform_peaks(const float* samples, int32_t frames, int32_t buckets,
                           float* out_min, float* out_max) {
    if (!samples || !out_min || !out_max || frames <= 0 || buckets <= 0 || buckets > 4096) return false;
    for (int32_t b = 0; b < buckets; ++b) {
        int32_t s0 = static_cast<int32_t>((static_cast<int64_t>(b) * frames) / buckets);
        int32_t s1 = static_cast<int32_t>((static_cast<int64_t>(b + 1) * frames) / buckets);
        if (s1 <= s0) s1 = s0 + 1;
        if (s1 > frames) s1 = frames;
        float mn = 1.0f, mx = -1.0f;
        for (int32_t i = s0; i < s1; ++i) {
            if (samples[i] < mn) mn = samples[i];
            if (samples[i] > mx) mx = samples[i];
        }
        out_min[b] = mn;
        out_max[b] = mx;
    }
    return true;
}

// RMS (0..1) e pico absoluto de um buffer mono.
inline void measure(const float* samples, int32_t frames, float& rms, float& peak) {
    rms = 0.0f;
    peak = 0.0f;
    if (!samples || frames <= 0) return;
    double acc = 0.0;
    for (int32_t i = 0; i < frames; ++i) {
        double s = samples[i];
        acc += s * s;
        float a = edmath::absf(samples[i]);
        if (a > peak) peak = a;
    }
    rms = static_cast<float>(edmath::sqrtf_(static_cast<float>(acc / frames)));
}
// RMS em dBFS (20*log10(rms)); silencio (-inf) e representado por -120.
inline float rms_dbfs(float rms) {
    if (rms <= 1e-6f) return -120.0f;
    return 20.0f * edmath::fast_log2(rms) * 0.30103f;  // log10 = log2 * log10(2)
}

// Ducking: calcula o ganho da musica (0..1) quadro a quadro a partir do
// nivel da voz. voice_rms: RMS da voz por bloco (blocos de block_frames).
// threshold_db: acima dele a musica baixa; duck_db: quanto baixa (negativo).
// attack/release em blocos. out_gain tem `blocks` entradas.
inline bool duck_envelope(const float* voice_rms, int32_t blocks, float threshold_db,
                          float duck_db, int32_t attack_blocks, int32_t release_blocks,
                          float* out_gain) {
    if (!voice_rms || !out_gain || blocks <= 0) return false;
    float target = 1.0f;
    float cur = 1.0f;
    float duck_gain = edmath::powf_(10.0f, duck_db / 20.0f);
    for (int32_t b = 0; b < blocks; ++b) {
        float db = rms_dbfs(voice_rms[b]);
        target = db > threshold_db ? duck_gain : 1.0f;
        if (target < cur) {
            float step = attack_blocks > 0 ? (cur - target) / static_cast<float>(attack_blocks) : (cur - target);
            cur -= step;
            if (cur < target) cur = target;
        } else if (target > cur) {
            float step = release_blocks > 0 ? (target - cur) / static_cast<float>(release_blocks) : (target - cur);
            cur += step;
            if (cur > target) cur = target;
        }
        out_gain[b] = cur;
    }
    return true;
}

}  // namespace edaudio
