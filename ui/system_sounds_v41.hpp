#pragma once
// GiraOS Elite v4.1 — Sintetizador Autoral de Sons do Sistema em PCM int16_t.
// 100% freestanding (zero libc/libm), aritmetica inteira em ponto fixo (Q15/Q16)
// com envelope ADSR sem cliques para: abertura/boot, notificacao, clique sutil e alerta/erro.

#include "../include/types.hpp"

namespace system_sounds_v41 {

enum class SoundId : uint8_t {
    Boot         = 0, // Acorde arpejado acolhedor de abertura
    Notification = 1, // Duas notas limpas e suaves
    Click        = 2, // Pulso tonal sutil de interface
    Alert        = 3, // Alerta/erro contido em duas notas descendentes
    Count        = 4
};

struct NoteEvent {
    uint16_t freq_hz;       // Frequencia fundamental em Hz
    uint16_t start_ms;      // Inicio relativo ao disparo do som
    uint16_t attack_ms;     // Rampa de ataque (sempre >= 3 ms para zero clique)
    uint16_t decay_ms;      // Rampa de decaimento ate sustain
    uint16_t sustain_ms;    // Duracao em sustain
    uint16_t release_ms;    // Rampa de liberacao suave ate zero
    uint16_t sustain_q15;   // Nivel de sustain em Q15 (0..32767)
    uint16_t gain_q15;      // Ganho da nota em Q15 (0..32767)
    uint16_t harm2_q15;     // 2o harmonico sutil em Q15 (calor acustico sem aspereza)
};

struct SoundPreset {
    const char*      name_ptbr;
    uint8_t          note_count;
    uint16_t         total_ms;
    const NoteEvent* notes;
};

namespace detail {

// Quarto de seno em Q15 (65 pontos -> 0..pi/2) + interpolacao linear -> 1024 passos efetivos.
static constexpr int16_t SIN_Q15_QTR[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

// Fase Q32 (0..2^32-1 = 1 ciclo completo) -> seno interpolado Q15 em [-32767..32767].
inline int32_t sin_q15_phase(uint32_t phase_q32) {
    // Top 2 bits = quadrante, proximos 6 bits = indice (0..63), proximos 8 bits = fracao.
    const uint32_t quad = phase_q32 >> 30;
    const uint32_t idx  = (phase_q32 >> 24) & 63u;
    const uint32_t frac = (phase_q32 >> 16) & 255u;

    int32_t s0 = 0;
    int32_t s1 = 0;
    bool neg = false;
    switch (quad) {
        case 0: s0 = SIN_Q15_QTR[idx];      s1 = SIN_Q15_QTR[idx + 1u]; break;
        case 1: s0 = SIN_Q15_QTR[64u - idx]; s1 = SIN_Q15_QTR[63u - idx]; break;
        case 2: s0 = SIN_Q15_QTR[idx];      s1 = SIN_Q15_QTR[idx + 1u]; neg = true; break;
        default: s0 = SIN_Q15_QTR[64u - idx]; s1 = SIN_Q15_QTR[63u - idx]; neg = true; break;
    }
    const int32_t val = s0 + (((s1 - s0) * static_cast<int32_t>(frac)) >> 8);
    return neg ? -val : val;
}

inline int16_t clamp_i16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return static_cast<int16_t>(v);
}

// Envelope ADSR em Q15 (0..32767) avaliado no sample local da nota; garante 0 nas bordas.
inline int32_t adsr_q15(uint32_t sample_idx, uint32_t sr, const NoteEvent& n) {
    const uint32_t a_s = (static_cast<uint32_t>(n.attack_ms)  * sr) / 1000u;
    const uint32_t d_s = (static_cast<uint32_t>(n.decay_ms)   * sr) / 1000u;
    const uint32_t s_s = (static_cast<uint32_t>(n.sustain_ms) * sr) / 1000u;
    const uint32_t r_s = (static_cast<uint32_t>(n.release_ms) * sr) / 1000u;

    const uint32_t total = a_s + d_s + s_s + r_s;
    if (total == 0u || sample_idx >= total) return 0;

    if (sample_idx < a_s) {
        if (a_s == 0u) return 32767;
        return static_cast<int32_t>((static_cast<uint64_t>(sample_idx) * 32767u) / a_s);
    }
    uint32_t t = sample_idx - a_s;
    if (t < d_s) {
        const int32_t drop = 32767 - static_cast<int32_t>(n.sustain_q15);
        return 32767 - static_cast<int32_t>((static_cast<uint64_t>(t) * static_cast<uint64_t>(drop)) / d_s);
    }
    t -= d_s;
    if (t < s_s) {
        return static_cast<int32_t>(n.sustain_q15);
    }
    t -= s_s;
    if (t < r_s) {
        if (r_s <= 1u) return 0;
        const uint32_t rem = (r_s - 1u) - t;
        return static_cast<int32_t>((static_cast<uint64_t>(rem) * static_cast<uint64_t>(n.sustain_q15)) / (r_s - 1u));
    }
    return 0;
}

// Presets autorais do GiraOS Elite v4.1
static constexpr NoteEvent NOTES_BOOT[4] = {
    // C5 -> E5 -> G5 -> C6 (arpejo quente e sereno, total 680 ms)
    {523u,   0u, 18u, 70u, 120u, 220u, 22000u, 11000u, 2400u},
    {659u,  90u, 18u, 70u, 110u, 220u, 22000u, 10500u, 2200u},
    {784u, 180u, 18u, 70u, 110u, 230u, 22000u, 10500u, 2000u},
    {1047u,270u, 20u, 80u, 100u, 210u, 20000u,  9500u, 1600u},
};

static constexpr NoteEvent NOTES_NOTIFICATION[2] = {
    // E5 -> B5 (duas notas cristalinas e curtas, total 240 ms)
    {659u,   0u, 10u, 45u,  30u,  80u, 20000u, 14000u, 1800u},
    {988u,  75u, 10u, 45u,  30u,  80u, 19000u, 13000u, 1400u},
};

static constexpr NoteEvent NOTES_CLICK[1] = {
    // Pulso macio de 28 ms sem clique de borda
    {980u,   0u,  4u,  6u,   2u,  16u, 18000u, 11000u,    0u},
};

static constexpr NoteEvent NOTES_ALERT[2] = {
    // A4 -> F4 (alerta claro e nao estridente, total 300 ms)
    {440u,   0u, 10u, 40u,  45u,  65u, 22000u, 15000u, 2600u},
    {349u, 130u, 10u, 45u,  45u,  70u, 21000u, 15000u, 2600u},
};

static constexpr SoundPreset PRESETS[4] = {
    {"Abertura GiraOS", 4u, 680u, NOTES_BOOT},
    {"Notificação",     2u, 240u, NOTES_NOTIFICATION},
    {"Clique sutil",    1u,  28u, NOTES_CLICK},
    {"Alerta",          2u, 300u, NOTES_ALERT},
};

} // namespace detail

inline const SoundPreset& get_preset(SoundId id) {
    const uint8_t idx = static_cast<uint8_t>(id);
    return detail::PRESETS[idx < static_cast<uint8_t>(SoundId::Count) ? idx : 0u];
}

// Sintetiza um som completo em lote (mono PCM int16_t) e devolve o numero de frames escritos.
inline size_t synthesize_clip(SoundId id, int16_t* out_pcm, size_t max_frames,
                              uint32_t sample_rate = 48000u, uint8_t volume_pct = 85u) {
    if (!out_pcm || max_frames == 0u || sample_rate < 8000u) return 0u;
    const SoundPreset& p = get_preset(id);
    const size_t needed = (static_cast<size_t>(p.total_ms) * static_cast<size_t>(sample_rate)) / 1000u;
    const size_t frames = (needed < max_frames) ? needed : max_frames;
    const uint32_t vol = (volume_pct > 100u) ? 100u : volume_pct;

    for (size_t i = 0; i < frames; ++i) out_pcm[i] = 0;
    if (vol == 0u) return frames;

    for (uint8_t ni = 0; ni < p.note_count; ++ni) {
        const NoteEvent& n = p.notes[ni];
        const size_t start_f = (static_cast<size_t>(n.start_ms) * static_cast<size_t>(sample_rate)) / 1000u;
        const size_t dur_ms  = static_cast<size_t>(n.attack_ms) + n.decay_ms + n.sustain_ms + n.release_ms;
        const size_t dur_f   = (dur_ms * static_cast<size_t>(sample_rate)) / 1000u;
        if (start_f >= frames || dur_f == 0u) continue;

        const uint32_t phase_inc = static_cast<uint32_t>(
            (static_cast<uint64_t>(n.freq_hz) << 32) / static_cast<uint64_t>(sample_rate));
        uint32_t phase = 0u;

        const size_t end_f = (start_f + dur_f < frames) ? (start_f + dur_f) : frames;
        for (size_t f = start_f; f < end_f; ++f) {
            const uint32_t local = static_cast<uint32_t>(f - start_f);
            const int32_t env = detail::adsr_q15(local, sample_rate, n);
            if (env > 0) {
                int32_t osc = detail::sin_q15_phase(phase);
                if (n.harm2_q15 > 0u) {
                    const int32_t h2 = detail::sin_q15_phase(phase << 1);
                    osc += (h2 * static_cast<int32_t>(n.harm2_q15)) >> 15;
                }
                // osc (Q15) * env (Q15) >> 15 -> Q15; * gain (Q15) >> 15 -> int16 range
                const int32_t amp = static_cast<int32_t>((static_cast<int64_t>(osc) * env) >> 15);
                const int32_t note_s = static_cast<int32_t>((static_cast<int64_t>(amp) * n.gain_q15) >> 15);
                const int32_t scaled = (note_s * static_cast<int32_t>(vol)) / 100;
                out_pcm[f] = detail::clamp_i16(static_cast<int32_t>(out_pcm[f]) + scaled);
            }
            phase += phase_inc;
        }
    }
    return frames;
}

// Motor streaming polifonico leve (ate 4 sons simultaneos, zero alocacao dinamica).
class SystemSoundEngine {
public:
    static constexpr size_t MAX_VOICES = 4u;

    explicit SystemSoundEngine(uint32_t sample_rate = 48000u) : sr_(sample_rate >= 8000u ? sample_rate : 48000u) {}

    void set_sample_rate(uint32_t sr) {
        if (sr < 8000u) return;
        sr_ = sr;
        for (size_t i = 0; i < MAX_VOICES; ++i) {
            if (voices_[i].active) precompute_voice(voices_[i], get_preset(voices_[i].id));
        }
    }
    uint32_t sample_rate() const { return sr_; }

    void set_volume(uint8_t pct) { volume_pct_ = (pct > 100u) ? 100u : pct; }
    uint8_t volume() const { return volume_pct_; }

    void set_muted(bool muted) { muted_ = muted; }
    bool is_muted() const { return muted_; }

    void stop_all() {
        for (size_t i = 0; i < MAX_VOICES; ++i) voices_[i].active = false;
    }

    bool trigger(SoundId id) {
        if (static_cast<uint8_t>(id) >= static_cast<uint8_t>(SoundId::Count)) return false;
        size_t slot = 0u;
        bool found = false;
        for (size_t i = 0; i < MAX_VOICES; ++i) {
            if (!voices_[i].active) { slot = i; found = true; break; }
        }
        if (!found) {
            // Reutiliza voz mais antiga
            uint32_t max_pos = 0u;
            for (size_t i = 0; i < MAX_VOICES; ++i) {
                if (voices_[i].cursor >= max_pos) { max_pos = voices_[i].cursor; slot = i; }
            }
        }
        const SoundPreset& p = get_preset(id);
        Voice& v = voices_[slot];
        v.active = true;
        v.id = id;
        v.cursor = 0u;
        for (size_t k = 0; k < 4u; ++k) v.phases[k] = 0u;
        precompute_voice(v, p);
        return true;
    }

    size_t active_voices() const {
        size_t c = 0u;
        for (size_t i = 0; i < MAX_VOICES; ++i) if (voices_[i].active) ++c;
        return c;
    }

    // Renderiza `frame_count` frames (1=mono, 2=estereo intercalado) em PCM int16_t.
    void render(int16_t* out_pcm, size_t frame_count, uint8_t channels = 1u) {
        if (!out_pcm || frame_count == 0u) return;
        const uint8_t ch = (channels == 2u) ? 2u : 1u;
        const uint32_t vol = muted_ ? 0u : static_cast<uint32_t>(volume_pct_);

        for (size_t f = 0; f < frame_count; ++f) {
            int32_t mix = 0;
            for (size_t vi = 0; vi < MAX_VOICES; ++vi) {
                Voice& v = voices_[vi];
                if (!v.active) continue;
                if (v.cursor >= v.total_frames) {
                    v.active = false;
                    continue;
                }
                const SoundPreset& p = get_preset(v.id);
                for (uint8_t ni = 0; ni < p.note_count && ni < 4u; ++ni) {
                    const NoteEvent& n = p.notes[ni];
                    const uint32_t start_f = v.start_frames[ni];
                    if (v.cursor < start_f) continue;
                    const uint32_t local = v.cursor - start_f;
                    const int32_t env = detail::adsr_q15(local, sr_, n);
                    if (env > 0) {
                        int32_t osc = detail::sin_q15_phase(v.phases[ni]);
                        if (n.harm2_q15 > 0u) {
                            const int32_t h2 = detail::sin_q15_phase(v.phases[ni] << 1);
                            osc += (h2 * static_cast<int32_t>(n.harm2_q15)) >> 15;
                        }
                        const int32_t amp = static_cast<int32_t>((static_cast<int64_t>(osc) * env) >> 15);
                        mix += static_cast<int32_t>((static_cast<int64_t>(amp) * n.gain_q15) >> 15);
                        v.phases[ni] += v.phase_inc[ni];
                    }
                }
                ++v.cursor;
                if (v.cursor >= v.total_frames) v.active = false;
            }
            const int16_t sample = detail::clamp_i16((mix * static_cast<int32_t>(vol)) / 100);
            if (ch == 1u) {
                out_pcm[f] = sample;
            } else {
                out_pcm[f * 2u]     = sample;
                out_pcm[f * 2u + 1u] = sample;
            }
        }
    }

private:
    struct Voice {
        bool     active       = false;
        SoundId  id           = SoundId::Click;
        uint32_t cursor       = 0u;
        uint32_t total_frames = 0u;
        uint32_t phases[4]{};
        uint32_t phase_inc[4]{};
        uint32_t start_frames[4]{};
    };

    void precompute_voice(Voice& v, const SoundPreset& p) const {
        v.total_frames = static_cast<uint32_t>((static_cast<uint64_t>(p.total_ms) * sr_) / 1000u);
        for (size_t k = 0; k < 4u; ++k) {
            v.phase_inc[k] = 0u;
            v.start_frames[k] = 0u;
        }
        for (uint8_t ni = 0; ni < p.note_count && ni < 4u; ++ni) {
            const NoteEvent& n = p.notes[ni];
            v.phase_inc[ni] = static_cast<uint32_t>(
                (static_cast<uint64_t>(n.freq_hz) << 32) / static_cast<uint64_t>(sr_));
            v.start_frames[ni] = static_cast<uint32_t>(
                (static_cast<uint64_t>(n.start_ms) * sr_) / 1000u);
        }
    }

    uint32_t sr_         = 48000u;
    uint8_t  volume_pct_ = 85u;
    bool     muted_      = false;
    Voice    voices_[MAX_VOICES]{};
};

} // namespace system_sounds_v41
