#pragma once
// Estudio — sintese, sequenciador e mixagem (v1.2).
//
// Musica = andamento + compassos (4/4, 16 passos por compasso) + ate 6 faixas.
// Cada faixa tem um instrumento sintetizado aqui mesmo:
//   - Sintetizador subtrativo: 2 osciladores (serra/quadrada com polyBLEP,
//     triangulo, seno), filtro passa-baixas de estado variavel com
//     ressonancia e envelope, ADSR;
//   - Trautonio: inspirado no Mixtur-Trautonium (Trautwein/Sala): oscilador
//     dente de serra mais subharmonicos f/2, f/3, f/4, f/5 (divisores de
//     frequencia), dois ressonadores de formante e portamento entre notas.
//     Aproximacao do principio do instrumento, nao modelagem do circuito;
//   - Piano: aditivo, 8 parciais com inarmonicidade de corda e decaimento
//     por parcial, mais ruido de martelo;
//   - Baixo: serra + sub-oitava quadrada com filtro e envelope;
//   - Bateria: bumbo, caixa, chimbal fechado/aberto e palmas sintetizados.
// Mixer: volume, pan (potencia constante), mudo/solo, envios para delay
// (pingue-pongue sincronizado ao andamento) e reverb (Schroeder/Freeverb:
// 4 filtros pente amortecidos + 2 passa-tudo por canal); limitador suave no
// mestre. A renderizacao e offline (PCM 16 bits estereo 44,1 kHz): tocar e
// exportar usam o mesmo WAV.
#include "../heap.hpp"
#include "../kmath.hpp"

namespace studio {

constexpr int SR = 44100;
constexpr int MAX_TRACKS = 6, MAX_NOTES = 256, STEPS_PER_BAR = 16, DRUM_VOICES = 5;
enum class Inst : uint8_t { SYNTH = 0, TRAUTONIUM, PIANO, BASS, DRUMS, COUNT };
inline const char* inst_name(Inst i) {
    static constexpr const char* N[5] = {"Sintetizador", "Trautônio", "Piano", "Baixo", "Bateria"};
    return N[static_cast<int>(i) % 5];
}
inline const char* drum_name(int v) {
    static constexpr const char* N[DRUM_VOICES] = {"Bumbo", "Caixa", "Chimbal", "Chimbal aberto", "Palmas"};
    return N[v % DRUM_VOICES];
}

struct Note { uint16_t step; uint8_t len, pitch, vel; };   // passo de 1/16; pitch MIDI (bateria: voz 0..4)

struct Track {
    char  name[24] = "Faixa";
    Inst  inst = Inst::SYNTH;
    float vol = 0.8f, pan = 0, rev = 0.15f, dly = 0;
    bool  mute = false, solo = false;
    uint8_t wave = 0;                                       // 0 serra 1 quadrada 2 triangulo 3 seno
    float cutoff = 0.62f, reso = 0.25f, attack = 0.01f, decay = 0.25f, sustain = 0.6f, release = 0.25f, detune = 0.08f, env_amt = 0.4f;
    float sub[4] = {0.7f, 0.45f, 0.3f, 0.0f};               // trautonio: f/2 f/3 f/4 f/5
    float formant = 0.45f, glide = 0.06f, drive = 0;
    Note  notes[MAX_NOTES] = {};
    int   nnotes = 0;

    int find(int step, int pitch) const {
        for (int i = 0; i < nnotes; ++i) if (notes[i].pitch == pitch && step >= notes[i].step && step < notes[i].step + notes[i].len) return i;
        return -1;
    }
    bool add(int step, int len, int pitch, int vel = 100) {
        if (nnotes >= MAX_NOTES || step < 0 || len < 1 || pitch < 0 || pitch > 127 || find(step, pitch) >= 0) return false;
        notes[nnotes++] = Note{static_cast<uint16_t>(step), static_cast<uint8_t>(len > 64 ? 64 : len), static_cast<uint8_t>(pitch), static_cast<uint8_t>(vel < 1 ? 1 : vel > 127 ? 127 : vel)};
        return true;
    }
    void remove(int i) { if (i < 0 || i >= nnotes) return; for (int k = i; k + 1 < nnotes; ++k) notes[k] = notes[k + 1]; --nnotes; }
};

struct Song {
    char  name[48] = "Minha música";
    float bpm = 112;
    int   bars = 4;
    float master = 0.85f, rev_size = 0.65f, dly_beats = 0.75f, dly_fb = 0.35f;
    Track tracks[MAX_TRACKS] = {};
    int   ntracks = 0;
    int   steps() const { return bars * STEPS_PER_BAR; }
    double step_frames() const { return static_cast<double>(SR) * 60.0 / static_cast<double>(bpm) / 4.0; }
    size_t frames() const { return static_cast<size_t>(step_frames() * steps() + 0.5); }
};

inline float midi_hz(int p) { return static_cast<float>(440.0 * kmath::pow(2.0, (p - 69) / 12.0)); }

// Tabela de seno (4096 pontos) para os osciladores e parciais.
// [SEGURANCA-v2.2 2026-12-06] P-02: a guarda 'static bool ready' era uma race
// (mesmo padrao de A-06 em kernel/audio/mp3.hpp): duas threads podiam
// construir a tabela ao mesmo tempo e uma terceira podia ler a tabela ainda
// pela metade. Mesmo spinlock atomico (__atomic_*) de A-06: a construcao
// acontece sob o lock e 'ready' so e lido/escrito sob o lock.
inline void sine_table_lock_acquire(uint32_t& lk) {
    while (__atomic_exchange_n(&lk, 1u, __ATOMIC_ACQUIRE)) {
        while (__atomic_load_n(&lk, __ATOMIC_RELAXED)) { }
    }
}
inline void sine_table_lock_release(uint32_t& lk) { __atomic_store_n(&lk, 0u, __ATOMIC_RELEASE); }
inline const float* sine_table() {
    static float t[4097];
    static uint32_t lk = 0;
    static bool ready = false;
    sine_table_lock_acquire(lk);
    if (!ready) { for (int i = 0; i <= 4096; ++i) t[i] = static_cast<float>(kmath::sin(2.0 * kmath::PI * i / 4096.0)); ready = true; }
    sine_table_lock_release(lk);
    return t;
}
inline float sin01(float ph) {                              // fase em ciclos (0..1)
    const float* t = sine_table();
    ph -= static_cast<float>(static_cast<int>(ph));
    if (ph < 0) ph += 1;
    float f = ph * 4096.0f;
    int i = static_cast<int>(f);
    return t[i] + (t[i + 1] - t[i]) * (f - static_cast<float>(i));
}
inline float blep(float t, float dt) {
    if (t < dt) { t /= dt; return t + t - t * t - 1.0f; }
    if (t > 1.0f - dt) { t = (t - 1.0f) / dt; return t * t + t + t + 1.0f; }
    return 0;
}
inline float osc(uint8_t wave, float ph, float dt) {
    switch (wave) {
        case 0: return 2.0f * ph - 1.0f - blep(ph, dt);
        case 1: { float p2 = ph + 0.5f; if (p2 >= 1) p2 -= 1; return (ph < 0.5f ? 1.0f : -1.0f) + blep(ph, dt) - blep(p2, dt); }
        case 2: return 4.0f * (ph < 0.5f ? ph : 1.0f - ph) - 1.0f;
        default: return sin01(ph);
    }
}
struct Svf {                                                // filtro de estado variavel (Chamberlin)
    float lp = 0, bp = 0;
    float run(float x, float f, float q) { float hp = x - lp - q * bp; bp += f * hp; lp += f * bp; return lp; }
};
inline float svf_coef(float hz) { if (hz > SR * 0.22f) hz = SR * 0.22f; return 2.0f * sin01(hz / (2.0f * SR)); }
inline float env_adsr(float t, float dur, float a, float d, float s, float r) {
    if (a < 0.001f) a = 0.001f;
    float v;
    if (t < a) v = t / a;
    else if (t < a + d) v = 1.0f - (1.0f - s) * (t - a) / (d > 0.001f ? d : 0.001f);
    else v = s;
    if (t > dur) {
        float lv = dur < a ? dur / a : (dur < a + d ? 1.0f - (1.0f - s) * (dur - a) / (d > 0.001f ? d : 0.001f) : s);
        float rt = (t - dur) / (r > 0.005f ? r : 0.005f);
        v = rt >= 1 ? 0 : lv * (1.0f - rt);
    }
    return v;
}

class Renderer {
public:
    // Renderiza a musica 'repeat' vezes (mais a cauda do reverb). Saida: PCM 16 bits estereo (kmalloc).
    static bool render(const Song& s, int repeat, int16_t*& out, size_t& frames, float* peak = nullptr) {
        out = nullptr; frames = 0;
        if (s.bpm < 20 || s.bpm > 300 || s.bars < 1 || s.bars > 64 || repeat < 1 || repeat > 16) return false;
        size_t song = s.frames();
        size_t total = song * static_cast<size_t>(repeat) + SR * 2;
        if (total > static_cast<size_t>(SR) * 600) return false;
        float* L = alloc(total); float* R = alloc(total); float* rev = alloc(total); float* dly = alloc(total); float* tr = alloc(total);
        bool ok = L && R && rev && dly && tr;
        bool solo = false;
        for (int i = 0; i < s.ntracks; ++i) if (s.tracks[i].solo) solo = true;
        for (int ti = 0; ok && ti < s.ntracks; ++ti) {
            const Track& t = s.tracks[ti];
            if (t.mute || (solo && !t.solo)) continue;
            for (size_t i = 0; i < total; ++i) tr[i] = 0;
            for (int rep = 0; rep < repeat; ++rep) synth_track(s, t, tr, total, static_cast<double>(rep) * static_cast<double>(song));
            float pan = t.pan < -1 ? -1 : t.pan > 1 ? 1 : t.pan;
            float gl = t.vol * static_cast<float>(kmath::cos((pan + 1) * kmath::PI / 4)), gr = t.vol * static_cast<float>(kmath::sin((pan + 1) * kmath::PI / 4));
            for (size_t i = 0; i < total; ++i) {
                float x = tr[i];
                if (t.drive > 0) { float k = 1.0f + t.drive * 8.0f; x = x * k / (1.0f + (x < 0 ? -x : x) * k); }
                L[i] += x * gl; R[i] += x * gr;
                rev[i] += x * t.rev * t.vol; dly[i] += x * t.dly * t.vol;
            }
        }
        if (ok) { delay(s, dly, L, R, total); reverb(s, rev, L, R, total); }
        if (ok) out = static_cast<int16_t*>(kmalloc(total * 2 * sizeof(int16_t)));
        ok = ok && out;
        float pk = 0;
        for (size_t i = 0; ok && i < total; ++i) {
            float a = limit(L[i] * s.master), b = limit(R[i] * s.master);
            float m = (a < 0 ? -a : a) > (b < 0 ? -b : b) ? (a < 0 ? -a : a) : (b < 0 ? -b : b);
            if (m > pk) pk = m;
            out[i * 2] = static_cast<int16_t>(a * 32767.0f);
            out[i * 2 + 1] = static_cast<int16_t>(b * 32767.0f);
        }
        if (peak) *peak = pk;
        if (L) kfree(L);
        if (R) kfree(R);
        if (rev) kfree(rev);
        if (dly) kfree(dly);
        if (tr) kfree(tr);
        if (!ok) { if (out) kfree(out); out = nullptr; return false; }
        frames = total;
        return true;
    }

    static bool wav(const int16_t* pcm, size_t frames, kbuf& out) {
        out.clear();
        size_t bytes = frames * 4;
        if (bytes > 0x7FFFFFF0u || !out.reserve(44 + bytes)) return false;
        uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0};
        auto w32 = [&](int o, uint32_t v) { h[o] = static_cast<uint8_t>(v); h[o + 1] = static_cast<uint8_t>(v >> 8); h[o + 2] = static_cast<uint8_t>(v >> 16); h[o + 3] = static_cast<uint8_t>(v >> 24); };
        w32(4, static_cast<uint32_t>(36 + bytes));
        w32(24, SR); w32(28, SR * 4);
        h[32] = 4; h[34] = 16;
        h[36] = 'd'; h[37] = 'a'; h[38] = 't'; h[39] = 'a';
        w32(40, static_cast<uint32_t>(bytes));
        out.append(h, 44);
        for (size_t i = 0; i < frames * 2; ++i) { uint8_t b[2] = {static_cast<uint8_t>(pcm[i]), static_cast<uint8_t>(static_cast<uint16_t>(pcm[i]) >> 8)}; out.append(b, 2); }
        return true;
    }

private:
    static float* alloc(size_t n) { float* p = static_cast<float*>(kmalloc(n * sizeof(float))); if (p) for (size_t i = 0; i < n; ++i) p[i] = 0; return p; }
    static float limit(float x) { if (x > 1.5f) x = 1.5f; if (x < -1.5f) x = -1.5f; float y = x - x * x * x * (4.0f / 27.0f); return y > 1 ? 1 : y < -1 ? -1 : y; }
    static uint32_t& noise_state() { static uint32_t s = 22222u; return s; }
    static float noise() { uint32_t& s = noise_state(); s = s * 1664525u + 1013904223u; return static_cast<float>((s >> 8) & 0xFFFF) / 32767.5f - 1.0f; }

    static void synth_track(const Song& s, const Track& t, float* buf, size_t total, double offset) {
        double sf = s.step_frames();
        int maxstep = s.steps();
        if (t.inst == Inst::TRAUTONIUM) { trautonium(s, t, buf, total, offset); return; }
        for (int ni = 0; ni < t.nnotes; ++ni) {
            const Note& n = t.notes[ni];
            if (n.step >= maxstep) continue;
            size_t n0 = static_cast<size_t>(offset + n.step * sf);
            float dur = static_cast<float>(n.len * sf / SR);
            float vel = static_cast<float>(n.vel) / 127.0f;
            if (t.inst == Inst::DRUMS) drum(n.pitch, vel, buf, total, n0);
            else if (t.inst == Inst::PIANO) piano(t, n.pitch, vel, dur, buf, total, n0);
            else subtractive(t, n.pitch, vel, dur, buf, total, n0, t.inst == Inst::BASS);
        }
    }
    static void subtractive(const Track& t, int pitch, float vel, float dur, float* buf, size_t total, size_t n0, bool bass) {
        float f = midi_hz(pitch), f2 = f * (1.0f + t.detune * 0.02f), fs = f * 0.5f;
        float len = dur + t.release;
        size_t n = static_cast<size_t>(len * SR);
        float p1 = 0, p2 = 0.37f, p3 = 0;
        Svf flt;
        float coef = 0;
        float q = 1.9f - t.reso * 1.75f;
        float base_hz = 60.0f * static_cast<float>(kmath::pow(2.0, t.cutoff * 8.0));
        for (size_t i = 0; i < n && n0 + i < total; ++i) {
            float tt = static_cast<float>(i) / SR;
            float e = env_adsr(tt, dur, t.attack, t.decay, t.sustain, t.release);
            float x;
            if (bass) x = osc(0, p1, f / SR) * 0.7f + osc(1, p3, fs / SR) * 0.5f;
            else x = osc(t.wave, p1, f / SR) * 0.6f + osc(t.wave, p2, f2 / SR) * 0.4f;
            p1 += f / SR; if (p1 >= 1) p1 -= 1;
            p2 += f2 / SR; if (p2 >= 1) p2 -= 1;
            p3 += fs / SR; if (p3 >= 1) p3 -= 1;
            if ((i & 31) == 0) coef = svf_coef(base_hz * (1.0f + t.env_amt * 3.0f * e));
            float y = (t.wave == 3 && !bass && t.cutoff >= 0.99f) ? x : flt.run(x, coef, q);
            buf[n0 + i] += y * e * vel * 0.32f;
        }
    }
    // Monofonico com portamento: as notas sao tocadas em ordem e a frequencia desliza.
    static void trautonium(const Song& s, const Track& t, float* buf, size_t total, double offset) {
        int order[MAX_NOTES];
        int n = 0;
        for (int i = 0; i < t.nnotes; ++i) if (t.notes[i].step < s.steps()) order[n++] = i;
        for (int a = 1; a < n; ++a) { int v = order[a], b = a - 1; while (b >= 0 && t.notes[order[b]].step > t.notes[v].step) { order[b + 1] = order[b]; --b; } order[b + 1] = v; }
        double sf = s.step_frames();
        float freq = n ? midi_hz(t.notes[order[0]].pitch) : 440;
        float ph = 0, sp[4] = {0, 0, 0, 0};
        Svf f1, f2;
        float form1 = 300.0f + 900.0f * t.formant, form2 = 1100.0f + 1900.0f * t.formant;
        float c1 = svf_coef(form1), c2 = svf_coef(form2);
        float glide_k = t.glide > 0.001f ? 1.0f - static_cast<float>(kmath::exp(-1.0 / (t.glide * SR))) : 1.0f;
        for (int k = 0; k < n; ++k) {
            const Note& nt = t.notes[order[k]];
            size_t n0 = static_cast<size_t>(offset + nt.step * sf);
            float dur = static_cast<float>(nt.len * sf / SR);
            size_t nend = static_cast<size_t>((dur + t.release) * SR);
            size_t next = k + 1 < n ? static_cast<size_t>(offset + t.notes[order[k + 1]].step * sf) : total;
            if (n0 + nend > next) nend = next > n0 ? next - n0 : 0;   // monofonico: a proxima corta esta
            float target = midi_hz(nt.pitch), vel = static_cast<float>(nt.vel) / 127.0f;
            for (size_t i = 0; i < nend && n0 + i < total; ++i) {
                freq += (target - freq) * glide_k;
                float tt = static_cast<float>(i) / SR;
                float e = env_adsr(tt, dur, t.attack, t.decay, t.sustain, t.release);
                float x = 2.0f * ph - 1.0f - blep(ph, freq / SR);
                for (int h = 0; h < 4; ++h) {
                    float fh = freq / static_cast<float>(h + 2);
                    x += t.sub[h] * (2.0f * sp[h] - 1.0f - blep(sp[h], fh / SR)) * 0.8f;
                    sp[h] += fh / SR; if (sp[h] >= 1) sp[h] -= 1;
                }
                ph += freq / SR; if (ph >= 1) ph -= 1;
                f1.run(x, c1, 0.18f);
                f2.run(x, c2, 0.22f);
                float y = 0.7f * x + 0.9f * f1.bp + 0.6f * f2.bp;
                buf[n0 + i] += y * e * vel * 0.16f;
            }
        }
    }
    static void piano(const Track& t, int pitch, float vel, float dur, float* buf, size_t total, size_t n0) {
        float f = midi_hz(pitch);
        float len = dur + t.release + 0.4f;
        size_t n = static_cast<size_t>(len * SR);
        float ph[8] = {}, fk[8], mk[8], ak[8];
        int np = 0;
        for (int k = 1; k <= 8; ++k) {
            float fq = f * static_cast<float>(k) * static_cast<float>(kmath::sqrt(1.0 + 0.0004 * k * k));
            if (fq > SR * 0.45f) break;
            fk[np] = fq / SR;
            mk[np] = static_cast<float>(kmath::exp(-(1.2 + 0.5 * k) / SR));   // decaimento por amostra
            ak[np] = 1.0f / static_cast<float>(kmath::pow(k, 1.2));
            ++np;
        }
        for (size_t i = 0; i < n && n0 + i < total; ++i) {
            float tt = static_cast<float>(i) / SR;
            float x = 0;
            for (int k = 0; k < np; ++k) {
                x += ak[k] * sin01(ph[k]);
                ak[k] *= mk[k];
                ph[k] += fk[k]; if (ph[k] >= 1) ph[k] -= 1;
            }
            float att = tt < 0.003f ? tt / 0.003f : 1.0f;
            float rel = tt > dur ? 1.0f - (tt - dur) / (t.release + 0.4f) : 1.0f;
            if (rel < 0) rel = 0;
            float ham = tt < 0.012f ? noise() * (1.0f - tt / 0.012f) * 0.25f : 0;
            buf[n0 + i] += (x * att * rel + ham) * vel * 0.22f;
        }
    }
    static void drum(int voice, float vel, float* buf, size_t total, size_t n0) {
        float lenS = voice == 3 ? 0.5f : voice == 0 ? 0.45f : 0.3f;
        size_t n = static_cast<size_t>(lenS * SR);
        float ph = 0, lp = 0, lp2 = 0;
        // envelopes e^(-k t) por multiplicacao (sem exp por amostra)
        static constexpr float RATES[6] = {35, 7, 22, 30, 60, 8};
        float m[6], e[6];
        for (int k = 0; k < 6; ++k) { m[k] = static_cast<float>(kmath::exp(-RATES[k] / SR)); e[k] = 1; }
        float mc = static_cast<float>(kmath::exp(-80.0 / SR)), mt = static_cast<float>(kmath::exp(-18.0 / SR));
        float clap[3] = {0, 0, 0}, tail = 1;
        for (size_t i = 0; i < n && n0 + i < total; ++i) {
            float tt = static_cast<float>(i) / SR, y = 0;
            float nz = noise();
            lp += (nz - lp) * 0.25f;
            float hp = nz - lp;
            switch (voice) {
                case 0: {                                       // bumbo: seno com queda de afinacao
                    float f = 45.0f + 110.0f * e[0];
                    y = sin01(ph) * e[1] * 1.1f + (tt < 0.002f ? nz * 0.3f : 0);
                    ph += f / SR;
                    break;
                }
                case 1:                                         // caixa: ruido + tom
                    y = (nz - lp * 0.5f) * e[2] * 0.6f + sin01(ph) * e[3] * 0.5f;
                    ph += 185.0f / SR;
                    break;
                case 2: y = hp * e[4] * 0.5f; break;
                case 3: y = hp * e[5] * 0.35f; break;
                default: {                                      // palmas: 3 estalos e cauda
                    float env = 0;
                    for (int k = 0; k < 3; ++k) {
                        if (i == static_cast<size_t>(k) * (SR / 100)) clap[k] = 1;
                        env += clap[k];
                        clap[k] *= mc;
                    }
                    env += tail * 0.4f;
                    tail *= mt;
                    lp2 += (hp - lp2) * 0.5f;
                    y = lp2 * env * 0.6f;
                    break;
                }
            }
            for (int k = 0; k < 6; ++k) e[k] *= m[k];
            buf[n0 + i] += y * vel;
        }
    }
    // Delay pingue-pongue sincronizado ao andamento.
    static void delay(const Song& s, const float* in, float* L, float* R, size_t total) {
        size_t d = static_cast<size_t>(s.dly_beats * 60.0f / s.bpm * SR);
        if (d < 1 || d >= total) return;
        float fb = s.dly_fb < 0 ? 0 : s.dly_fb > 0.9f ? 0.9f : s.dly_fb;
        float* a = alloc(total);
        float* b = alloc(total);
        if (!a || !b) { if (a) kfree(a); if (b) kfree(b); return; }
        for (size_t i = d; i < total; ++i) {
            a[i] = in[i - d] + b[i - d] * fb;                 // esquerda: entrada atrasada + volta da direita
            b[i] = a[i - d] * fb;
            L[i] += a[i] * 0.6f; R[i] += b[i] * 0.6f;
        }
        kfree(a); kfree(b);
    }
    // Reverb de Schroeder/Freeverb (4 pentes amortecidos + 2 passa-tudo por canal).
    static void reverb(const Song& s, const float* in, float* L, float* R, size_t total) {
        static constexpr int CL[4] = {1116, 1188, 1277, 1356}, AP[2] = {556, 441};
        float fb = 0.7f + 0.27f * (s.rev_size < 0 ? 0 : s.rev_size > 1 ? 1 : s.rev_size), damp = 0.25f;
        for (int ch = 0; ch < 2; ++ch) {
            float* dst = ch ? R : L;
            int spread = ch ? 23 : 0;
            float* comb[4] = {};
            float* ap[2] = {};
            bool ok = true;
            for (int k = 0; k < 4; ++k) { comb[k] = alloc(static_cast<size_t>(CL[k] + spread)); ok = ok && comb[k]; }
            for (int k = 0; k < 2; ++k) { ap[k] = alloc(static_cast<size_t>(AP[k] + spread)); ok = ok && ap[k]; }
            int ci[4] = {}, ai[2] = {};
            float store[4] = {};
            for (size_t i = 0; ok && i < total; ++i) {
                float x = in[i] * 0.015f, y = 0;
                for (int k = 0; k < 4; ++k) {
                    int len = CL[k] + spread;
                    float o = comb[k][ci[k]];
                    store[k] = o * (1 - damp) + store[k] * damp;
                    comb[k][ci[k]] = x + store[k] * fb;
                    if (++ci[k] >= len) ci[k] = 0;
                    y += o;
                }
                for (int k = 0; k < 2; ++k) {
                    int len = AP[k] + spread;
                    float bo = ap[k][ai[k]];
                    float o = -y + bo;
                    ap[k][ai[k]] = y + bo * 0.5f;
                    if (++ai[k] >= len) ai[k] = 0;
                    y = o;
                }
                dst[i] += y * 3.0f;
            }
            for (auto* p : comb) if (p) kfree(p);
            for (auto* p : ap) if (p) kfree(p);
        }
    }
};

// ------------------------------------------------------------------ projeto (texto)
inline void save_text(const Song& s, kbuf& b) {
    b.clear();
    auto f = [&](float v) { char t[24]; int64_t m = static_cast<int64_t>(v * 1000.0f + (v < 0 ? -0.5f : 0.5f)); kstd::i64_to_str(m, t); b.append(t); b.push(' '); };
    b.append("estudio 1\nnome "); b.append(s.name); b.append("\nmusica "); f(s.bpm); f(static_cast<float>(s.bars)); f(s.master); f(s.rev_size); f(s.dly_beats); f(s.dly_fb); b.push('\n');
    for (int i = 0; i < s.ntracks; ++i) {
        const Track& t = s.tracks[i];
        b.append("faixa "); f(static_cast<float>(static_cast<int>(t.inst))); f(t.vol); f(t.pan); f(t.rev); f(t.dly); f(t.mute ? 1 : 0); f(t.solo ? 1 : 0); f(t.wave);
        f(t.cutoff); f(t.reso); f(t.attack); f(t.decay); f(t.sustain); f(t.release); f(t.detune); f(t.env_amt);
        for (float v : t.sub) f(v);
        f(t.formant); f(t.glide); f(t.drive);
        b.append("| "); b.append(t.name); b.push('\n');
        for (int k = 0; k < t.nnotes; ++k) { b.append("nota "); const Note& n = t.notes[k]; f(n.step); f(n.len); f(n.pitch); f(n.vel); b.push('\n'); }
    }
}
// Leitura tolerante: linhas invalidas sao ignoradas e todo valor e limitado.
inline bool load_text(const char* txt, size_t n, Song& s) {
    if (!txt || n < 9 || !kstd::starts_with(txt, "estudio 1")) return false;
    kstd::strcpy_safe(s.name, "Minha música", sizeof(s.name));
    s.bpm = 112; s.bars = 4; s.master = 0.85f; s.rev_size = 0.65f; s.dly_beats = 0.75f; s.dly_fb = 0.35f; s.ntracks = 0;
    for (int ti = 0; ti < MAX_TRACKS; ++ti) s.tracks[ti] = Track{};
    size_t i = 0;
    char line[400];
    while (i < n) {
        size_t k = 0;
        while (i < n && txt[i] != '\n') { if (k + 1 < sizeof(line)) line[k++] = txt[i]; ++i; }
        ++i;
        line[k] = 0;
        float v[32];
        int nv = 0;
        const char* p = line;
        while (*p && *p != ' ') ++p;
        const char* rest = p;
        while (nv < 32) {
            while (*p == ' ') ++p;
            if (!*p || *p == '|') break;
            int64_t x = 0;
            const char* q = p;
            bool neg = *q == '-';
            if (neg) ++q;
            if (*q < '0' || *q > '9') break;
            while (*q >= '0' && *q <= '9') { if (x < 100000000000LL) x = x * 10 + (*q - '0'); ++q; }
            v[nv++] = static_cast<float>(neg ? -x : x) / 1000.0f;
            p = q;
        }
        auto cl = [](float x, float a, float b) { return x < a ? a : x > b ? b : x; };
        if (kstd::starts_with(line, "nome ")) kstd::strcpy_safe(s.name, line + 5, sizeof(s.name));
        else if (kstd::starts_with(line, "musica ") && nv >= 6) {
            s.bpm = cl(v[0], 40, 240); s.bars = static_cast<int>(cl(v[1], 1, 16)); s.master = cl(v[2], 0, 1.5f);
            s.rev_size = cl(v[3], 0, 1); s.dly_beats = cl(v[4], 0.125f, 2); s.dly_fb = cl(v[5], 0, 0.9f);
        } else if (kstd::starts_with(line, "faixa ") && nv >= 23 && s.ntracks < MAX_TRACKS) {
            Track& t = s.tracks[s.ntracks++];
            t = Track{};
            t.inst = static_cast<Inst>(static_cast<int>(cl(v[0], 0, 4)));
            t.vol = cl(v[1], 0, 1.5f); t.pan = cl(v[2], -1, 1); t.rev = cl(v[3], 0, 1); t.dly = cl(v[4], 0, 1);
            t.mute = v[5] != 0; t.solo = v[6] != 0; t.wave = static_cast<uint8_t>(cl(v[7], 0, 3));
            t.cutoff = cl(v[8], 0, 1); t.reso = cl(v[9], 0, 1); t.attack = cl(v[10], 0, 2); t.decay = cl(v[11], 0, 3); t.sustain = cl(v[12], 0, 1);
            t.release = cl(v[13], 0, 3); t.detune = cl(v[14], 0, 1); t.env_amt = cl(v[15], 0, 1);
            for (int h = 0; h < 4; ++h) t.sub[h] = cl(v[16 + h], 0, 1);
            t.formant = cl(v[20], 0, 1); t.glide = cl(v[21], 0, 1); t.drive = cl(v[22], 0, 1);
            const char* bar = rest;
            while (*bar && *bar != '|') ++bar;
            if (*bar == '|' && bar[1] == ' ') kstd::strcpy_safe(t.name, bar + 2, sizeof(t.name));
        } else if (kstd::starts_with(line, "nota ") && nv >= 4 && s.ntracks > 0) {
            Track& t = s.tracks[s.ntracks - 1];
            t.add(static_cast<int>(cl(v[0], 0, 1023)), static_cast<int>(cl(v[1], 1, 64)), static_cast<int>(cl(v[2], 0, 127)), static_cast<int>(cl(v[3], 1, 127)));
        }
    }
    return true;
}

// Musica de demonstracao: La menor (Am - F - C - G), 112 BPM, 4 compassos.
inline void demo(Song& s) {
    s = Song{};
    kstd::strcpy_safe(s.name, "Vale dos Ventos (demo)", sizeof(s.name));
    s.ntracks = 4;
    Track& d = s.tracks[0];
    kstd::strcpy_safe(d.name, "Bateria", sizeof(d.name)); d.inst = Inst::DRUMS; d.vol = 0.9f; d.rev = 0.08f;
    for (int bar = 0; bar < 4; ++bar) {
        int b0 = bar * 16;
        d.add(b0 + 0, 1, 0); d.add(b0 + 6, 1, 0, 90); d.add(b0 + 8, 1, 0);
        d.add(b0 + 4, 1, 1); d.add(b0 + 12, 1, 1);
        for (int st = 0; st < 16; st += 2) d.add(b0 + st, 1, st == 14 ? 3 : 2, st % 4 ? 70 : 100);
        if (bar == 3) d.add(b0 + 12, 1, 4);
    }
    Track& b = s.tracks[1];
    kstd::strcpy_safe(b.name, "Baixo", sizeof(b.name)); b.inst = Inst::BASS; b.vol = 0.75f; b.cutoff = 0.45f; b.reso = 0.3f; b.decay = 0.2f; b.sustain = 0.5f; b.release = 0.08f; b.rev = 0.05f;
    static constexpr int ROOT[4] = {33, 29, 36, 31};
    static constexpr int BST[5] = {0, 3, 6, 10, 12};
    for (int bar = 0; bar < 4; ++bar) for (int st : BST) b.add(bar * 16 + st, 2, ROOT[bar] + (st == 12 ? 12 : 0));
    Track& p = s.tracks[2];
    kstd::strcpy_safe(p.name, "Piano", sizeof(p.name)); p.inst = Inst::PIANO; p.vol = 0.55f; p.pan = -0.25f; p.rev = 0.3f; p.release = 0.3f;
    static constexpr int CH[4][3] = {{57, 60, 64}, {53, 57, 60}, {55, 60, 64}, {55, 59, 62}};
    static constexpr int PST[2] = {0, 8};
    for (int bar = 0; bar < 4; ++bar) for (int st : PST) for (int k = 0; k < 3; ++k) p.add(bar * 16 + st, 6, CH[bar][k], 80);
    Track& t = s.tracks[3];
    kstd::strcpy_safe(t.name, "Trautônio", sizeof(t.name)); t.inst = Inst::TRAUTONIUM; t.vol = 0.6f; t.pan = 0.2f; t.rev = 0.35f; t.dly = 0.25f;
    t.attack = 0.03f; t.decay = 0.3f; t.sustain = 0.75f; t.release = 0.2f; t.glide = 0.06f;
    static constexpr int MEL[][3] = {{0, 4, 76}, {4, 2, 74}, {6, 2, 72}, {8, 4, 74}, {12, 4, 76}, {16, 6, 77}, {22, 2, 76}, {24, 4, 74}, {28, 4, 72},
                                     {32, 4, 76}, {36, 4, 79}, {40, 4, 76}, {44, 4, 72}, {48, 8, 74}, {56, 4, 71}, {60, 4, 69}};
    for (const auto& m : MEL) t.add(m[0], m[1], m[2], 100);
}

} // namespace studio

