#pragma once
// GiraOS Elite v2.1 — nucleo de edicao de video high-end (kernel/media/editor.hpp).
//
// Namespace veditor:: — timeline multitrilha, multicam, transicoes,
// keyframes com easing, marcadores e historico de desfazer/refazer.
//
// O que este arquivo E: a logica da edicao (o que o Revela, em
// ui/apps/app_revela.hpp, faz com 4 faixas fixas, aqui generalizado para N
// faixas, com multicam e historico). O que NAO e: decodificacao (H.264 em
// kernel/media/h264.hpp), leitura de MP4 (kernel/media/mp4.hpp) nem
// renderizacao de pixels (kernel/media/render.hpp + color.hpp + fx.hpp).
// A ligacao com as fontes de midia esta documentada em INTEGRACAO.md.
//
// Representacao de tempo: tudo em QUADROS (int64_t) na taxa do projeto
// (fps_num/fps_den, ex.: 24/1 ou 30000/1001). Nada de float para posicao na
// timeline: quadro e exato, segundo e derivado. Velocidade de clipe e
// ponto fixo em milesimos (1000 = 1x); opacidade tambem (1000 = 100%).
// Valores de keyframe sao ponto fixo em milesimos.
//
// Limites (fixos, sem alocacao dinamica — o kernel nao tem new/std::vector):
//  * 16 faixas, 64 clipes por faixa, 128 marcadores, 8 angulos de multicam,
//    32 keyframes por pista de keyframe, 64 operacoes de historico.
//  * Um projeto maior que isso e recusado com erro, nunca truncado em
//    silencio: toda funcao que pode falhar devolve bool e preenche `error`.
#include "../../include/types.hpp"
#include "vmath.hpp"

namespace veditor {

// ------------------------------------------------------------------ tempo
struct Timebase {
    int32_t fps_num = 24;   // ex.: 24, 25, 30000
    int32_t fps_den = 1;    // ex.: 1, 1001
    double fps() const { return fps_den ? static_cast<double>(fps_num) / fps_den : 24.0; }
    // Quadros por segundo arredondado (para exibir FF no timecode).
    int32_t fps_nominal() const { return fps_den ? (fps_num + fps_den / 2) / fps_den : 24; }
    double frames_to_seconds(int64_t f) const {
        return fps_num ? static_cast<double>(f) * fps_den / fps_num : 0.0;
    }
    int64_t seconds_to_frames(double s) const {
        return fps_den ? static_cast<int64_t>(s * fps_num / fps_den + 0.5) : 0;
    }
    bool valid() const { return fps_num > 0 && fps_num <= 240 && fps_den > 0 && fps_den <= 1001; }
};

// Timecode nao-drop "HH:MM:SS:FF". Para 30000/1001 o FF usa o nominal 30 e
// o valor e aproximado (sem compensacao drop-frame): documentado, nao
// fingimos que existe timecode drop-frame. `out` precisa de >= 12 bytes.
inline bool format_timecode(const Timebase& tb, int64_t frame, char* out, size_t cap) {
    if (!out || cap < 12 || frame < 0) return false;
    int32_t fn = tb.fps_nominal();
    if (fn <= 0) fn = 24;
    int64_t total_s = frame / fn;
    int ff = static_cast<int>(frame % fn);
    int ss = static_cast<int>(total_s % 60);
    int mm = static_cast<int>((total_s / 60) % 60);
    int hh = static_cast<int>(total_s / 3600);
    if (hh > 99) return false;
    out[0] = static_cast<char>('0' + hh / 10); out[1] = static_cast<char>('0' + hh % 10);
    out[2] = ':'; out[3] = static_cast<char>('0' + mm / 10); out[4] = static_cast<char>('0' + mm % 10);
    out[5] = ':'; out[6] = static_cast<char>('0' + ss / 10); out[7] = static_cast<char>('0' + ss % 10);
    out[8] = ':'; out[9] = static_cast<char>('0' + ff / 10); out[10] = static_cast<char>('0' + ff % 10);
    out[11] = 0;
    return true;
}
// "HH:MM:SS:FF" -> quadros. Aceita tambem "MM:SS:FF" e "SS:FF".
inline bool parse_timecode(const Timebase& tb, const char* s, int64_t& frame) {
    if (!s) return false;
    int32_t fn = tb.fps_nominal();
    if (fn <= 0) fn = 24;
    int parts[4] = {0, 0, 0, 0};
    int n = 0;
    const char* p = s;
    while (*p && n < 4) {
        if (*p < '0' || *p > '9') return false;
        int v = 0, digits = 0;
        while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); ++p; ++digits; }
        if (digits == 0 || digits > 2 || v > 99) return false;
        parts[n++] = v;
        if (*p == ':') ++p;
        else if (*p) return false;
    }
    if (n < 2) return false;
    int ff = parts[n - 1], ss = parts[n - 2];
    int mm = n >= 3 ? parts[n - 3] : 0, hh = n >= 4 ? parts[n - 4] : 0;
    if (ff >= fn || ss >= 60 || mm >= 60) return false;
    frame = (static_cast<int64_t>(hh) * 3600 + mm * 60 + ss) * fn + ff;
    return true;
}

// ------------------------------------------------------------------ easing / keyframes
enum class Ease : uint8_t { LINEAR = 0, SMOOTHSTEP, EASE_IN, EASE_OUT, EASE_IN_OUT, HOLD };
// Aplica a curva de easing a t em [0,1]. HOLD ignora t (valor do keyframe
// anterior ate o proximo — tratado em KeyTrack::eval, nao aqui).
inline float apply_ease(Ease e, float t) {
    t = vmath::clampf(t, 0.0f, 1.0f);
    switch (e) {
        case Ease::SMOOTHSTEP: return t * t * (3.0f - 2.0f * t);
        case Ease::EASE_IN: return t * t * t;
        case Ease::EASE_OUT: { float u = 1.0f - t; return 1.0f - u * u * u; }
        case Ease::EASE_IN_OUT: {
            // Cubica exata (sem pow aproximado): 4t^3 | 1-(-2t+2)^3/2.
            if (t < 0.5f) return 4.0f * t * t * t;
            float u = -2.0f * t + 2.0f;
            return 1.0f - (u * u * u) / 2.0f;
        }
        case Ease::HOLD:
        case Ease::LINEAR:
        default: return t;
    }
}

struct Key {
    int64_t frame = 0;
    int32_t value_milli = 0;   // valor em milesimos (1000 = 1.0)
    Ease ease = Ease::LINEAR;  // easing do segmento QUE SAI deste keyframe
};

struct KeyTrack {
    static constexpr int MAX_KEYS = 32;
    Key keys[MAX_KEYS];
    int nkeys = 0;
    int32_t default_milli = 0;
    void clear() { nkeys = 0; }
    // Insere mantendo a ordem por quadro; se ja existir keyframe no quadro,
    // substitui o valor. false se cheio.
    bool set(int64_t frame, int32_t value_milli, Ease ease = Ease::LINEAR) {
        int i = 0;
        while (i < nkeys && keys[i].frame < frame) ++i;
        if (i < nkeys && keys[i].frame == frame) { keys[i].value_milli = value_milli; keys[i].ease = ease; return true; }
        if (nkeys >= MAX_KEYS) return false;
        for (int k = nkeys; k > i; --k) keys[k] = keys[k - 1];
        keys[i] = Key{frame, value_milli, ease};
        ++nkeys;
        return true;
    }
    bool remove_at(int64_t frame) {
        for (int i = 0; i < nkeys; ++i) {
            if (keys[i].frame == frame) {
                for (int k = i; k + 1 < nkeys; ++k) keys[k] = keys[k + 1];
                --nkeys;
                return true;
            }
        }
        return false;
    }
    // Valor interpolado no quadro (milesimos, como float 0..1 = milli/1000).
    // Antes do primeiro: primeiro valor (ou padrao, se vazio). Depois do
    // ultimo: ultimo valor. HOLD: valor do keyframe anterior, sem interpolar.
    float eval(int64_t frame) const {
        if (nkeys == 0) return static_cast<float>(default_milli) / 1000.0f;
        if (frame <= keys[0].frame) return static_cast<float>(keys[0].value_milli) / 1000.0f;
        if (frame >= keys[nkeys - 1].frame) return static_cast<float>(keys[nkeys - 1].value_milli) / 1000.0f;
        int i = 0;
        while (i + 1 < nkeys && keys[i + 1].frame <= frame) ++i;
        const Key& a = keys[i];
        const Key& b = keys[i + 1];
        if (a.ease == Ease::HOLD || b.frame == a.frame) return static_cast<float>(a.value_milli) / 1000.0f;
        float t = static_cast<float>(frame - a.frame) / static_cast<float>(b.frame - a.frame);
        float e = apply_ease(a.ease, t);
        return (static_cast<float>(a.value_milli) +
                (static_cast<float>(b.value_milli) - static_cast<float>(a.value_milli)) * e) / 1000.0f;
    }
};

// ------------------------------------------------------------------ transicoes
enum class TransitionKind : uint8_t { CUT = 0, DISSOLVE, WIPE, FADE_BLACK, SLIDE };
// Fator de mistura 0..1 do clipe B sobre o A, dado o deslocamento dentro da
// transicao (0 = so A, 1 = so B). CUT nao tem mistura (salto em 0).
inline float transition_mix(TransitionKind kind, int64_t offset, int64_t duration) {
    if (duration <= 0) return 1.0f;
    if (kind == TransitionKind::CUT) return offset >= 0 ? 1.0f : 0.0f;
    float t = vmath::clampf(static_cast<float>(offset) / static_cast<float>(duration), 0.0f, 1.0f);
    switch (kind) {
        case TransitionKind::DISSOLVE: return t;
        case TransitionKind::WIPE: return t;
        case TransitionKind::FADE_BLACK: return t < 0.5f ? t * 2.0f : 1.0f;  // 0->1: A some; o preto e o meio
        case TransitionKind::SLIDE: return apply_ease(Ease::EASE_IN_OUT, t);
        case TransitionKind::CUT:
        default: return t;
    }
}

// ------------------------------------------------------------------ clipes e faixas
enum class TrackKind : uint8_t { VIDEO = 0, AUDIO, TEXT, EFFECT };
inline const char* track_kind_name(TrackKind k) {
    switch (k) {
        case TrackKind::VIDEO: return "video";
        case TrackKind::AUDIO: return "audio";
        case TrackKind::TEXT: return "texto";
        case TrackKind::EFFECT: return "efeito";
    }
    return "video";
}

struct Clip {
    // Maximo de int64 sem depender de <cstdint> (header freestanding).
    static constexpr int64_t kInt64Max = 0x7FFFFFFFFFFFFFFFLL;
    int32_t id = 0;            // unico no projeto (0 = invalido)
    int32_t src = -1;          // indice da midia na biblioteca (media::Source)
    TrackKind kind = TrackKind::VIDEO;
    char name[48] = {};
    int64_t start = 0;         // quadro na timeline (inicio)
    int64_t in = 0;            // quadro de origem (inicio do trecho usado)
    int64_t out = 0;           // quadro de origem (fim, exclusivo)
    int32_t speed_milli = 1000;  // 250..4000 (0,25x..4x, como o Revela)
    int32_t fade_in = 0;       // quadros de entrada suave (audio/video)
    int32_t fade_out = 0;      // quadros de saida suave
    int32_t opacity_milli = 1000;
    bool muted = false;
    int32_t link = -1;         // id do clipe ligado (audio<->video) ou -1
    TransitionKind transition = TransitionKind::CUT;
    int32_t transition_len = 0;  // quadros da transicao no INICIO do clipe

    int64_t len_frames() const {
        if (out <= in || speed_milli <= 0) return 0;
        // [SEGURANCA-v2.2 2026-12-06] S-10: (out - in) * 1000 estourava
        // int64 (ex.: trecho de ~292 milhoes de anos a 30 fps) e o
        // resultado enrolava para negativo. Saturacao em __int128
        // (mesma tecnica de kernel/media/broadcast.hpp, S-02).
        // [v2.5] portatil (ARMv7 nao tem __int128): a*b/c saturado.
        int64_t d;
        if (__builtin_sub_overflow(out, in, &d)) return kInt64Max;
        return sat_muldiv(d, 1000, speed_milli);
    }
    // a*b/c (a,b >= 0, c > 0) saturado em INT64_MAX, sem __int128.
    static int64_t sat_muldiv(int64_t a, int64_t b, int64_t c) {
        if (a <= 0 || b <= 0 || c <= 0) return 0;
        int64_t q = a / c, r = a % c, hi, lo;
        if (__builtin_mul_overflow(q, b, &hi)) return kInt64Max;
        int64_t rb;
        if (__builtin_mul_overflow(r, b, &rb)) return kInt64Max;
        lo = rb / c;
        int64_t v;
        if (__builtin_add_overflow(hi, lo, &v)) return kInt64Max;
        return v;
    }
    int64_t end() const {
        // [SEGURANCA-v2.2] S-10: start + len_frames() tambem enrolava; satura.
        int64_t e;
        if (__builtin_add_overflow(start, len_frames(), &e)) return kInt64Max;
        return e;
    }
    bool contains(int64_t frame) const { return frame >= start && frame < end(); }
    // Quadro de origem exibido no quadro `local` (0 = inicio do clipe).
    int64_t src_frame_at(int64_t local) const {
        // [SEGURANCA-v2.2 2026-12-06] S-10: local * speed_milli estourava
        // int64 do mesmo jeito; local negativo nao tem sentido (antes
        // devolvia um quadro ANTES de 'in'). Satura e prende em [in, +inf).
        if (local <= 0) return in;
        int64_t v;
        if (__builtin_add_overflow(in, sat_muldiv(local, speed_milli, 1000), &v)) return kInt64Max;
        return v;
    }
    // Fator de fade (0..1) no quadro local: 0 no comeco do fade-in, 1 fora.
    float fade_factor(int64_t local) const {
        float f = 1.0f;
        int64_t len = len_frames();
        if (fade_in > 0 && local < fade_in) f = static_cast<float>(local) / fade_in;
        if (fade_out > 0 && local > len - fade_out) {
            float g = static_cast<float>(len - local) / fade_out;
            if (g < f) f = g;
        }
        return vmath::clampf(f, 0.0f, 1.0f);
    }
    bool valid() const {
        return id > 0 && out > in && in >= 0 && start >= 0 && len_frames() > 0 &&
               speed_milli >= 250 && speed_milli <= 4000 &&
               opacity_milli >= 0 && opacity_milli <= 1000 &&
               fade_in >= 0 && fade_out >= 0 && fade_in + fade_out <= len_frames();
    }
};

struct Marker {
    int64_t frame = 0;
    char name[32] = {};
    uint32_t color = 0xFFE8B93C;  // amarelo Gira, 0xAARRGGBB
};

struct Track {
    static constexpr int MAX_CLIPS = 64;
    TrackKind kind = TrackKind::VIDEO;
    char name[24] = {};
    bool muted = false;
    bool locked = false;
    bool solo = false;
    Clip clips[MAX_CLIPS];
    int nclips = 0;
    // Indice do clipe que cobre `frame`, ou -1.
    int clip_at(int64_t frame) const {
        for (int i = 0; i < nclips; ++i) if (clips[i].contains(frame)) return i;
        return -1;
    }
    // Ha sobreposicao com [start, end) ignorando o clipe `except` (-1 = nenhum)?
    bool overlaps(int64_t start, int64_t end, int except = -1) const {
        for (int i = 0; i < nclips; ++i) {
            if (i == except) continue;
            if (start < clips[i].end() && end > clips[i].start) return true;
        }
        return false;
    }
    const Clip* find_id(int32_t id) const {
        for (int i = 0; i < nclips; ++i) if (clips[i].id == id) return &clips[i];
        return nullptr;
    }
    Clip* find_id_mut(int32_t id) {
        for (int i = 0; i < nclips; ++i) if (clips[i].id == id) return &clips[i];
        return nullptr;
    }
};

// ------------------------------------------------------------------ multicam
struct CamAngle {
    int32_t src = -1;          // indice da midia na biblioteca
    int64_t offset = 0;        // deslocamento em quadros p/ alinhar ao angulo 0
    int64_t audio_offset = 0;  // deslocamento em amostras de audio (mesma ideia)
    char name[24] = {};
};
// Sincronizacao por correlacao de audio (mono, int16, mesma taxa de
// amostragem). Busca o atraso `lag` (amostras de b em relacao a a) que
// maximiza a correlacao normalizada, em duas passadas: grossa (passo 4) e
// fina (passo 1, +-4 ao redor do melhor). Devolve false se nao houver
// amostras suficientes ou se a melhor correlacao for fraca (< 0.3 —
// sinais sem relacao, silencio ou ruido puro nao sincronizam e o retorno
// diz isso, em vez de inventar um atraso).
// Limites: sinais periodicos puros (seno continuo) tem varios picos iguais
// e o atraso e ambiguo; o algoritmo escolhe o menor |lag| entre os picos
// empatados. Nao ha analise de timecode aqui: timecode e o caminho
// primario (offset direto); o audio e o fallback.
inline bool audio_sync_offset(const int16_t* a, size_t na, const int16_t* b, size_t nb,
                              int max_lag, int32_t& lag_out, float& corr_out) {
    lag_out = 0; corr_out = 0;
    if (!a || !b || na < 64 || nb < 64 || max_lag <= 0) return false;
    size_t n = na < nb ? na : nb;
    if (n < 64) return false;
    auto corr_at = [&](int lag) -> float {
        // Sobreposicao [lo, hi) de a com b deslocado de lag.
        int64_t lo = lag < 0 ? -static_cast<int64_t>(lag) : 0;
        int64_t hi = static_cast<int64_t>(n);
        if (lag > 0) hi = static_cast<int64_t>(n) - lag;
        if (hi - lo < 32) return 0;
        double sa = 0, sb = 0, sab = 0, aa = 0, bb = 0;
        int64_t cnt = 0;
        for (int64_t i = lo; i < hi; ++i) {
            double x = a[static_cast<size_t>(i)];
            double y = b[static_cast<size_t>(i + lag)];
            sa += x; sb += y; ++cnt;
        }
        double ma = sa / cnt, mb = sb / cnt;
        for (int64_t i = lo; i < hi; ++i) {
            double x = a[static_cast<size_t>(i)] - ma;
            double y = b[static_cast<size_t>(i + lag)] - mb;
            sab += x * y; aa += x * x; bb += y * y;
        }
        if (aa <= 0 || bb <= 0) return 0;
        return static_cast<float>(sab / vmath::sqrtf_(static_cast<float>(aa * bb)));
    };
    float best = -2.0f;
    int best_lag = 0;
    for (int lag = -max_lag; lag <= max_lag; lag += 4) {
        float c = corr_at(lag);
        if (c > best + 1e-6f || (c > best - 1e-6f && (lag < 0 ? -lag : lag) < (best_lag < 0 ? -best_lag : best_lag))) {
            best = c; best_lag = lag;
        }
    }
    for (int lag = best_lag - 4; lag <= best_lag + 4; ++lag) {
        if (lag < -max_lag || lag > max_lag) continue;
        float c = corr_at(lag);
        if (c > best + 1e-6f) { best = c; best_lag = lag; }
    }
    if (best < 0.3f) return false;
    lag_out = best_lag; corr_out = best;
    return true;
}

struct MulticamGroup {
    static constexpr int MAX_ANGLES = 8;
    CamAngle angles[MAX_ANGLES];
    int nangles = 0;
    int active = 0;            // indice do angulo exibido agora
    // Alinha todos os angulos ao angulo 0 pelo timecode gravado (offsets ja
    // conhecidos, ex.: lidos do MP4). O audio e sincronizado por
    // audio_sync_offset() e o resultado vai para audio_offset.
    int64_t timeline_frame(int angle, int64_t frame) const {
        if (angle < 0 || angle >= nangles) return frame;
        return frame + angles[angle].offset - angles[0].offset;
    }
    bool set_active(int angle) {
        if (angle < 0 || angle >= nangles) return false;
        active = angle;
        return true;
    }
};

// ------------------------------------------------------------------ historico (desfazer/refazer)
struct EditOp {
    enum class Kind : uint8_t { ADD, DELETE, MOVE, TRIM, SPLIT };
    Kind kind = Kind::ADD;
    int32_t track = -1;
    Clip clip;                 // clipe afetado (copia completa p/ ADD/DELETE)
    Clip second;               // SPLIT: segunda metade criada
    int64_t old_start = 0;     // MOVE: inicio anterior
    int64_t old_in = 0, old_out = 0;  // TRIM: in/out anteriores
    bool has_second = false;
};

struct History {
    static constexpr int MAX_OPS = 64;
    EditOp undo_stack[MAX_OPS];
    int nundo = 0;
    EditOp redo_stack[MAX_OPS];
    int nredo = 0;
    void record(const EditOp& op) {
        if (nundo >= MAX_OPS) {
            for (int i = 1; i < MAX_OPS; ++i) undo_stack[i - 1] = undo_stack[i];
            --nundo;
        }
        undo_stack[nundo++] = op;
        nredo = 0;  // nova edicao invalida o refazer
    }
    bool can_undo() const { return nundo > 0; }
    bool can_redo() const { return nredo > 0; }
    void clear() { nundo = 0; nredo = 0; }
};

// ------------------------------------------------------------------ timeline
struct Timeline {
    static constexpr int MAX_TRACKS = 16;
    static constexpr int MAX_MARKERS = 128;
    Timebase tb;
    int32_t width = 1920, height = 1080;
    char name[64] = {};
    Track tracks[MAX_TRACKS];
    int ntracks = 0;
    Marker markers[MAX_MARKERS];
    int nmarkers = 0;
    MulticamGroup multicam;
    int32_t next_clip_id = 1;
    const char* error = nullptr;

    bool add_track(TrackKind kind, const char* name) {
        error = nullptr;
        if (ntracks >= MAX_TRACKS) { error = "faixas demais (max 16)"; return false; }
        Track& t = tracks[ntracks];
        t = Track{};
        t.kind = kind;
        kstd::strcpy_safe(t.name, name ? name : track_kind_name(kind), sizeof(t.name));
        ++ntracks;
        return true;
    }
    // Duracao total: fim do ultimo clipe de qualquer faixa.
    int64_t duration_frames() const {
        int64_t d = 0;
        for (int t = 0; t < ntracks; ++t)
            for (int i = 0; i < tracks[t].nclips; ++i)
                if (tracks[t].clips[i].end() > d) d = tracks[t].clips[i].end();
        return d;
    }
    double duration_seconds() const { return tb.frames_to_seconds(duration_frames()); }

    bool add_clip(int track_idx, const Clip& in_clip, int32_t& id_out) {
        error = nullptr;
        id_out = 0;
        if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
        Track& t = tracks[track_idx];
        if (t.locked) { error = "faixa travada"; return false; }
        if (t.nclips >= Track::MAX_CLIPS) { error = "clipes demais na faixa (max 64)"; return false; }
        Clip c = in_clip;
        c.id = next_clip_id;
        if (!c.valid()) { error = "clipe invalido (in/out, velocidade ou fade fora da faixa)"; return false; }
        if (c.kind != t.kind) { error = "clipe de tipo diferente da faixa"; return false; }
        if (t.overlaps(c.start, c.end())) { error = "clipe sobrepoe outro na faixa"; return false; }
        t.clips[t.nclips++] = c;
        id_out = next_clip_id++;
        return true;
    }
    // Remove o clipe (sem ripple). Devolve a copia removida em `removed`.
    bool remove_clip(int track_idx, int32_t id, Clip* removed = nullptr) {
        error = nullptr;
        if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
        Track& t = tracks[track_idx];
        if (t.locked) { error = "faixa travada"; return false; }
        for (int i = 0; i < t.nclips; ++i) {
            if (t.clips[i].id != id) continue;
            if (removed) *removed = t.clips[i];
            for (int k = i; k + 1 < t.nclips; ++k) t.clips[k] = t.clips[k + 1];
            --t.nclips;
            return true;
        }
        error = "clipe nao encontrado";
        return false;
    }
    // Exclui e fecha o buraco: clipes depois do removido andam para tras.
    bool ripple_delete(int track_idx, int32_t id, Clip* removed = nullptr) {
        int64_t len = 0;
        int64_t start = 0;
        {
            if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
            const Clip* c = tracks[track_idx].find_id(id);
            if (!c) { error = "clipe nao encontrado"; return false; }
            len = c->len_frames(); start = c->start;
        }
        if (!remove_clip(track_idx, id, removed)) return false;
        Track& t = tracks[track_idx];
        for (int i = 0; i < t.nclips; ++i)
            if (t.clips[i].start >= start + len) t.clips[i].start -= len;
        return true;
    }
    // Divide o clipe que cobre `frame` em dois (o corte precisa ser
    // estritamente dentro do clipe). O segundo clipe recebe novo id.
    bool split_clip(int track_idx, int64_t frame, int32_t& new_id) {
        error = nullptr;
        new_id = 0;
        if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
        Track& t = tracks[track_idx];
        if (t.locked) { error = "faixa travada"; return false; }
        int idx = t.clip_at(frame);
        if (idx < 0) { error = "nenhum clipe no cursor"; return false; }
        Clip& c = t.clips[idx];
        int64_t local = frame - c.start;
        if (local <= 0 || local >= c.len_frames()) { error = "corte fora do clipe"; return false; }
        if (t.nclips >= Track::MAX_CLIPS) { error = "clipes demais na faixa (max 64)"; return false; }
        int64_t src_cut = c.src_frame_at(local);
        Clip second = c;
        second.id = next_clip_id;
        second.start = frame;
        second.in = src_cut;
        second.fade_in = 0;
        second.transition = TransitionKind::CUT;
        second.transition_len = 0;
        c.out = src_cut;
        c.fade_out = 0;
        // Insere a segunda metade logo depois da primeira.
        for (int k = t.nclips; k > idx + 1; --k) t.clips[k] = t.clips[k - 1];
        t.clips[idx + 1] = second;
        ++t.nclips;
        new_id = next_clip_id++;
        return true;
    }
    // Aparar: move a borda esquerda (novo inicio + novo in) ou direita.
    bool trim_clip(int track_idx, int32_t id, int64_t new_start, int64_t new_end) {
        error = nullptr;
        if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
        Track& t = tracks[track_idx];
        if (t.locked) { error = "faixa travada"; return false; }
        Clip* c = t.find_id_mut(id);
        if (!c) { error = "clipe nao encontrado"; return false; }
        if (new_start < 0 || new_end <= new_start) { error = "intervalo invalido"; return false; }
        int64_t d_start = new_start - c->start;
        int64_t new_len = new_end - new_start;
        if (new_len <= 0) { error = "duracao invalida"; return false; }
        // O trecho aparado precisa caber na origem: in + len*speed/1000 <= out.
        int64_t new_in = c->in + d_start * c->speed_milli / 1000;
        int64_t new_out = new_in + new_len * c->speed_milli / 1000;
        if (new_in < c->in || new_out > c->out) { error = "aparagem alem da origem"; return false; }
        if (t.overlaps(new_start, new_end, static_cast<int>(c - t.clips))) { error = "aparagem sobrepoe outro clipe"; return false; }
        c->start = new_start;
        c->in = new_in;
        c->out = new_out;
        if (c->fade_in + c->fade_out > c->len_frames()) { c->fade_in = 0; c->fade_out = 0; }
        return true;
    }
    bool move_clip(int track_idx, int32_t id, int64_t new_start) {
        error = nullptr;
        if (track_idx < 0 || track_idx >= ntracks) { error = "faixa invalida"; return false; }
        Track& t = tracks[track_idx];
        if (t.locked) { error = "faixa travada"; return false; }
        Clip* c = t.find_id_mut(id);
        if (!c) { error = "clipe nao encontrado"; return false; }
        if (new_start < 0) { error = "posicao invalida"; return false; }
        int idx = static_cast<int>(c - t.clips);
        if (t.overlaps(new_start, new_start + c->len_frames(), idx)) { error = "destino ocupado"; return false; }
        c->start = new_start;
        return true;
    }
    // Clipe de video visivel no quadro (faixa de video mais alta primeiro).
    const Clip* video_at(int64_t frame, int* track_out = nullptr) const {
        for (int t = ntracks - 1; t >= 0; --t) {
            if (tracks[t].kind != TrackKind::VIDEO || tracks[t].muted) continue;
            int i = tracks[t].clip_at(frame);
            if (i >= 0) {
                if (track_out) *track_out = t;
                return &tracks[t].clips[i];
            }
        }
        return nullptr;
    }
    bool add_marker(int64_t frame, const char* name, uint32_t color = 0xFFE8B93C) {
        error = nullptr;
        if (nmarkers >= MAX_MARKERS) { error = "marcadores demais (max 128)"; return false; }
        if (frame < 0) { error = "quadro invalido"; return false; }
        Marker& m = markers[nmarkers++];
        m.frame = frame;
        m.color = color;
        kstd::strcpy_safe(m.name, name ? name : "", sizeof(m.name));
        return true;
    }
    // Proximo marcador depois de `frame` (ou -1).
    int64_t next_marker(int64_t frame) const {
        int64_t best = -1;
        for (int i = 0; i < nmarkers; ++i)
            if (markers[i].frame > frame && (best < 0 || markers[i].frame < best)) best = markers[i].frame;
        return best;
    }
    int64_t prev_marker(int64_t frame) const {
        int64_t best = -1;
        for (int i = 0; i < nmarkers; ++i)
            if (markers[i].frame < frame && markers[i].frame > best) best = markers[i].frame;
        return best;
    }
    // Valida o projeto inteiro: ids unicos, sem sobreposicao, faixas validas.
    const char* validate() const {
        for (int t = 0; t < ntracks; ++t) {
            if (tracks[t].nclips < 0 || tracks[t].nclips > Track::MAX_CLIPS) return "faixa com contagem invalida";
            for (int i = 0; i < tracks[t].nclips; ++i) {
                const Clip& c = tracks[t].clips[i];
                if (!c.valid()) return "clipe invalido na timeline";
                if (c.kind != tracks[t].kind) return "clipe no tipo errado de faixa";
                for (int j = i + 1; j < tracks[t].nclips; ++j)
                    if (tracks[t].clips[j].id == c.id) return "id de clipe duplicado";
                if (tracks[t].overlaps(c.start, c.end(), i)) return "clipes sobrepostos";
            }
        }
        return nullptr;
    }

    // ---- desfazer/refazer (History guarda copias; a app registra ANTES de
    // ---- mutar; undo()/redo() aplicam a operacao inversa) ----
    bool undo(History& h) {
        error = nullptr;
        if (!h.can_undo()) { error = "nada a desfazer"; return false; }
        EditOp op = h.undo_stack[--h.nundo];
        bool ok = false;
        switch (op.kind) {
            case EditOp::Kind::ADD: {
                Clip removed;
                ok = remove_clip(op.track, op.clip.id, &removed);
                break;
            }
            case EditOp::Kind::DELETE: {
                int32_t id = 0;
                // Reinsere a copia guardada (com o id original).
                if (op.track < 0 || op.track >= ntracks) { ok = false; break; }
                Track& t = tracks[op.track];
                if (t.nclips >= Track::MAX_CLIPS || t.overlaps(op.clip.start, op.clip.end())) { ok = false; break; }
                t.clips[t.nclips++] = op.clip;
                if (op.clip.id >= next_clip_id) next_clip_id = op.clip.id + 1;
                id = op.clip.id;
                ok = id != 0;
                break;
            }
            case EditOp::Kind::MOVE: {
                Clip* c = (op.track >= 0 && op.track < ntracks) ? tracks[op.track].find_id_mut(op.clip.id) : nullptr;
                if (c) { c->start = op.old_start; ok = true; }
                break;
            }
            case EditOp::Kind::TRIM: {
                Clip* c = (op.track >= 0 && op.track < ntracks) ? tracks[op.track].find_id_mut(op.clip.id) : nullptr;
                if (c) {
                    // Reconstroi start a partir de in/out antigos e da velocidade.
                    c->in = op.old_in; c->out = op.old_out;
                    c->start = op.old_start;
                    ok = true;
                }
                break;
            }
            case EditOp::Kind::SPLIT: {
                // Remove a segunda metade e restaura o out da primeira.
                Clip removed;
                if (remove_clip(op.track, op.second.id, &removed)) {
                    Clip* c = tracks[op.track].find_id_mut(op.clip.id);
                    if (c) { c->out = op.old_out; c->fade_out = op.clip.fade_out; ok = true; }
                }
                break;
            }
        }
        if (!ok) { error = "nao foi possivel desfazer"; return false; }
        if (h.nredo < History::MAX_OPS) h.redo_stack[h.nredo++] = op;
        return true;
    }
    bool redo(History& h) {
        error = nullptr;
        if (!h.can_redo()) { error = "nada a refazer"; return false; }
        EditOp op = h.redo_stack[--h.nredo];
        bool ok = false;
        switch (op.kind) {
            case EditOp::Kind::ADD: {
                if (op.track < 0 || op.track >= ntracks) break;
                Track& t = tracks[op.track];
                if (t.nclips >= Track::MAX_CLIPS || t.overlaps(op.clip.start, op.clip.end())) break;
                t.clips[t.nclips++] = op.clip;
                if (op.clip.id >= next_clip_id) next_clip_id = op.clip.id + 1;
                ok = true;
                break;
            }
            case EditOp::Kind::DELETE: {
                Clip removed;
                ok = remove_clip(op.track, op.clip.id, &removed);
                break;
            }
            case EditOp::Kind::MOVE: {
                Clip* c = (op.track >= 0 && op.track < ntracks) ? tracks[op.track].find_id_mut(op.clip.id) : nullptr;
                if (c) { c->start = op.clip.start; ok = true; }
                break;
            }
            case EditOp::Kind::TRIM: {
                Clip* c = (op.track >= 0 && op.track < ntracks) ? tracks[op.track].find_id_mut(op.clip.id) : nullptr;
                if (c) { c->in = op.clip.in; c->out = op.clip.out; c->start = op.clip.start; ok = true; }
                break;
            }
            case EditOp::Kind::SPLIT: {
                int32_t nid = 0;
                ok = split_clip(op.track, op.clip.start + (op.second.start - op.clip.start), nid);
                break;
            }
        }
        if (!ok) { error = "nao foi possivel refazer"; return false; }
        if (h.nundo < History::MAX_OPS) h.undo_stack[h.nundo++] = op;
        return true;
    }

    // ---- serializacao de projeto (.vedit, texto) ----
    // Formato (uma linha por item; nome do clipe/marcador vai por ultimo,
    // sem limite de espacos internos):
    //   vedit 1
    //   fps 24 1
    //   size 1920 1080
    //   track video V1
    //   clip <faixa> <id> <src> <tipo> <start> <in> <out> <vel> <fi> <fo> <opac> <mudo> <link> <trans> <trans_len> <nome>
    //   marker <quadro> <cor_hex> <nome>
    // Numeros sao inteiros decimais (nada de float no arquivo).
};

// Formata inteiro decimal num buffer (sem printf, para o kernel).
inline void fmt_i64(char* out, size_t cap, int64_t v) {
    if (!out || cap < 2) return;
    char tmp[24];
    kstd::i64_to_str(v, tmp);
    kstd::strcpy_safe(out, tmp, cap);
}

// Serializa a timeline num buffer de texto. `out` precisa ter espaco; se
// nao couber, devolve false e `needed` diz quantos bytes seriam necessarios.
inline bool serialize(const Timeline& tl, char* out, size_t cap, size_t& needed) {
    needed = 0;
    if (!out || cap == 0) return false;
    out[0] = 0;
    size_t len = 0;
    auto put = [&](const char* s) -> bool {
        size_t n = kstd::strlen(s);
        needed += n;
        if (len + n + 1 > cap) return false;
        for (size_t i = 0; i < n; ++i) out[len++] = s[i];
        out[len] = 0;
        return true;
    };
    auto put_i = [&](int64_t v) -> bool {
        char b[24];
        fmt_i64(b, sizeof(b), v);
        return put(b);
    };
    bool ok = true;
    ok = put("vedit 1\n") && ok;
    // [INTEGRACAO v2.2] O nome do projeto nao era serializado: o round-trip
    // perdia o nome (parse() zera a Timeline). Linha opcional — arquivos
    // antigos sem ela continuam validos (o parse ignora chaves
    // desconhecidas e o nome fica vazio, como antes).
    ok = put("name ") && put(tl.name) && put("\n") && ok;
    ok = put("fps ") && ok;
    ok = put_i(tl.tb.fps_num) && ok;
    ok = put(" ") && ok;
    ok = put_i(tl.tb.fps_den) && ok;
    ok = put("\nsize ") && ok;
    ok = put_i(tl.width) && ok;
    ok = put(" ") && ok;
    ok = put_i(tl.height) && ok;
    ok = put("\ntrack-count ") && ok;
    ok = put_i(tl.ntracks) && ok;
    ok = put("\n") && ok;
    for (int t = 0; t < tl.ntracks && ok; ++t) {
        ok = put("track ") && put(track_kind_name(tl.tracks[t].kind)) && put(" ") &&
             put(tl.tracks[t].name) && put("\n");
        for (int i = 0; i < tl.tracks[t].nclips && ok; ++i) {
            const Clip& c = tl.tracks[t].clips[i];
            ok = put("clip ") && put_i(t) && put(" ") && put_i(c.id) && put(" ") && put_i(c.src) &&
                 put(" ") && put_i(static_cast<int64_t>(c.kind)) && put(" ") && put_i(c.start) &&
                 put(" ") && put_i(c.in) && put(" ") && put_i(c.out) && put(" ") &&
                 put_i(c.speed_milli) && put(" ") && put_i(c.fade_in) && put(" ") &&
                 put_i(c.fade_out) && put(" ") && put_i(c.opacity_milli) && put(" ") &&
                 put_i(c.muted ? 1 : 0) && put(" ") && put_i(c.link) && put(" ") &&
                 put_i(static_cast<int64_t>(c.transition)) && put(" ") && put_i(c.transition_len) &&
                 put(" ") && put(c.name) && put("\n");
        }
    }
    for (int i = 0; i < tl.nmarkers && ok; ++i) {
        char hex[16];
        kstd::u64_to_hex(tl.markers[i].color, hex, 8);
        ok = put("marker ") && put_i(tl.markers[i].frame) && put(" ") && put(hex) && put(" ") &&
             put(tl.markers[i].name) && put("\n");
    }
    return ok;
}

// Leitura do formato acima. Linhas desconhecidas sao ignoradas; valores
// fora da faixa invalidam o clipe (nao sao corrigidos em silencio).
inline bool parse(const char* text, Timeline& tl) {
    if (!text || !kstd::starts_with(text, "vedit 1")) return false;
    tl = Timeline{};
    const char* p = text;
    auto next_line = [&](char* line, size_t cap) -> bool {
        if (!*p) return false;
        size_t k = 0;
        while (*p && *p != '\n') { if (k + 1 < cap) line[k++] = *p; ++p; }
        if (*p == '\n') ++p;
        line[k] = 0;
        if (k && line[k - 1] == '\r') line[--k] = 0;
        return true;
    };
    // Le um inteiro decimal e avanca o ponteiro (kstd::parse_i64 exige a
    // string inteira, nao serve para campos no meio da linha).
    auto next_i64 = [&](const char*& s, int64_t& v) -> bool {
        while (*s == ' ') ++s;
        bool neg = false;
        if (*s == '-' || *s == '+') { neg = (*s == '-'); ++s; }
        if (*s < '0' || *s > '9') return false;
        int64_t x = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            x = x * 10 + (*s - '0');
            if (x > 1000000000000LL) return false;
            ++s; ++digits;
        }
        if (digits == 0) return false;
        v = neg ? -x : x;
        return true;
    };
    char line[512];
    while (next_line(line, sizeof(line))) {
        const char* s = line;
        char key[16] = {};
        size_t kk = 0;
        while (*s && *s != ' ' && kk + 1 < sizeof(key)) key[kk++] = *s++;
        key[kk] = 0;
        if (kstd::streq(key, "fps")) {
            int64_t a = 0, b = 1;
            if (next_i64(s, a) && next_i64(s, b)) {
                tl.tb.fps_num = static_cast<int32_t>(a);
                tl.tb.fps_den = static_cast<int32_t>(b);
            }
        } else if (kstd::streq(key, "size")) {
            int64_t a = 0, b = 0;
            if (next_i64(s, a) && next_i64(s, b)) { tl.width = static_cast<int32_t>(a); tl.height = static_cast<int32_t>(b); }
        } else if (kstd::streq(key, "name")) {
            // [INTEGRACAO v2.2] Nome do projeto (linha opcional, ver serialize).
            while (*s == ' ') ++s;
            kstd::strcpy_safe(tl.name, s, sizeof(tl.name));
        } else if (kstd::streq(key, "track")) {
            while (*s == ' ') ++s;
            TrackKind kind = TrackKind::VIDEO;
            if (kstd::starts_with(s, "audio")) { kind = TrackKind::AUDIO; s += 5; }
            else if (kstd::starts_with(s, "texto")) { kind = TrackKind::TEXT; s += 5; }
            else if (kstd::starts_with(s, "efeito")) { kind = TrackKind::EFFECT; s += 6; }
            else if (kstd::starts_with(s, "video")) { kind = TrackKind::VIDEO; s += 5; }
            else continue;
            while (*s == ' ') ++s;
            tl.add_track(kind, s);
        } else if (kstd::streq(key, "clip")) {
            int64_t v[15] = {};
            int n = 0;
            while (n < 15 && next_i64(s, v[n])) ++n;
            if (n < 15) continue;
            while (*s == ' ') ++s;
            int ti = static_cast<int>(v[0]);
            if (ti < 0 || ti >= tl.ntracks) continue;
            Clip c;
            c.id = static_cast<int32_t>(v[1]);
            c.src = static_cast<int32_t>(v[2]);
            c.kind = static_cast<TrackKind>(v[3] < 0 || v[3] > 3 ? 0 : v[3]);
            c.start = v[4]; c.in = v[5]; c.out = v[6];
            c.speed_milli = static_cast<int32_t>(v[7]);
            c.fade_in = static_cast<int32_t>(v[8]);
            c.fade_out = static_cast<int32_t>(v[9]);
            c.opacity_milli = static_cast<int32_t>(v[10]);
            c.muted = v[11] != 0;
            c.link = static_cast<int32_t>(v[12]);
            c.transition = static_cast<TransitionKind>(v[13] < 0 || v[13] > 4 ? 0 : v[13]);
            c.transition_len = static_cast<int32_t>(v[14]);
            kstd::strcpy_safe(c.name, s, sizeof(c.name));
            if (!c.valid() || c.kind != tl.tracks[ti].kind) continue;
            Track& t = tl.tracks[ti];
            if (t.nclips >= Track::MAX_CLIPS || t.overlaps(c.start, c.end())) continue;
            t.clips[t.nclips++] = c;
            if (c.id >= tl.next_clip_id) tl.next_clip_id = c.id + 1;
        } else if (kstd::streq(key, "marker")) {
            int64_t f = 0;
            if (!next_i64(s, f)) continue;
            while (*s == ' ') ++s;
            uint32_t col = 0xFFE8B93C;
            if (kstd::starts_with(s, "0x")) {
                uint64_t v = 0;
                s += 2;
                while ((*s >= '0' && *s <= '9') || (*s >= 'A' && *s <= 'F') || (*s >= 'a' && *s <= 'f')) {
                    int d = *s >= '0' && *s <= '9' ? *s - '0' : (*s >= 'A' && *s <= 'F' ? *s - 'A' + 10 : *s - 'a' + 10);
                    v = v * 16 + static_cast<uint64_t>(d);
                    ++s;
                }
                col = static_cast<uint32_t>(v);
            }
            while (*s == ' ') ++s;
            tl.add_marker(f, s, col);
        }
    }
    return tl.tb.valid() && tl.width > 0 && tl.height > 0;
}

} // namespace veditor
