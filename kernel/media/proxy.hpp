#pragma once
// GiraOS Elite v2.1 — proxies e fila de render do Editor de Video.
// (modules/editores/kernel/media/proxy.hpp)
//
// O que este header FAZ (e o que NAO faz):
//  * Workflow de proxy (Premiere/DaVinci): presets 480p/720p/1080p com
//    fator de escala e nome de arquivo do proxy (sem tocar no disco —
//    so constrói o caminho; a leitura/escrita e do VFS do integrador).
//  * Fila de render com ate 4 trabalhos, progresso e ETA a partir da
//    taxa medida (quadros/segundo), cancelamento cooperativo e estados
//    explicitos. A codificacao de fato continua sendo
//    kernel/media/h264_enc.hpp + mp4::Writer (impl-video documenta o
//    ponto de integracao `FrameFn`); aqui esta a fila, nao o codificador.
//  * Tiling consciente de cache: o tamanho do tile e derivado do L1
//    informado pelo modulo impl-cache (arch/cache_topo.hpp) — o tile
//    cabe no L1 com folga para 3 planos. Sem o valor do L1, usa o
//    padrao conservador de 128 px. O tile NAO e medido aqui; e uma
//    regra de dimensionamento documentada.
//  * Nomes e textos em buffers fixos, sem alocacao.
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "ed_math.hpp"

namespace edproxy {

enum class ProxyRes : uint8_t { P480 = 0, P720, P1080, ORIG };
struct ProxyPreset {
    ProxyRes res = ProxyRes::P720;
    int32_t width = 1280, height = 720;
    float scale = 0.5f;  // fracao da resolucao original (para 1080p->720p)
    const char* tag = "720p";
};
inline ProxyPreset proxy_preset(ProxyRes r, int32_t src_w, int32_t src_h) {
    ProxyPreset p;
    p.res = r;
    switch (r) {
        case ProxyRes::P480:
            p.width = 854;
            p.height = 480;
            p.tag = "480p";
            break;
        case ProxyRes::P720:
            p.width = 1280;
            p.height = 720;
            p.tag = "720p";
            break;
        case ProxyRes::P1080:
            p.width = 1920;
            p.height = 1080;
            p.tag = "1080p";
            break;
        case ProxyRes::ORIG:
            p.width = src_w;
            p.height = src_h;
            p.tag = "orig";
            break;
    }
    p.scale = src_w > 0 ? edmath::minf(1.0f, static_cast<float>(p.width) / static_cast<float>(src_w)) : 1.0f;
    if (src_h > 0) {
        float sh = static_cast<float>(p.height) / static_cast<float>(src_h);
        if (sh < p.scale) p.scale = sh;
    }
    return p;
}

// Constroi "<dir>/<base>_proxy_<tag>.mp4" em out (tamanho out_sz).
// Retorna false se nao couber ou os parametros forem invalidos.
inline bool proxy_path(const char* dir, const char* base, const char* tag,
                       char* out, int32_t out_sz) {
    if (!dir || !base || !tag || !out || out_sz <= 0) return false;
    int32_t n = 0;
    auto put = [&](char c) -> bool {
        if (n + 1 >= out_sz) return false;
        out[n++] = c;
        return true;
    };
    for (const char* p = dir; *p && *p != '\0'; ++p)
        if (!put(*p)) return false;
    if (n > 0 && out[n - 1] != '/')
        if (!put('/')) return false;
    for (const char* p = base; *p && *p != '\0'; ++p)
        if (!put(*p)) return false;
    const char* suf = "_proxy_";
    for (const char* p = suf; *p; ++p)
        if (!put(*p)) return false;
    for (const char* p = tag; *p; ++p)
        if (!put(*p)) return false;
    const char* ext = ".mp4";
    for (const char* p = ext; *p; ++p)
        if (!put(*p)) return false;
    out[n] = '\0';
    return true;
}

// Tamanho do tile (lado, em pixels) para caber no L1 com 3 planos float
// (RGB) e folga de 25%: lado = sqrt(L1 * 0.75 / 12). Limitado a 64..512
// e arredondado para multiplo de 16. l1_bytes = 0 -> padrao 128.
inline int32_t tile_size_for_l1(int32_t l1_bytes) {
    if (l1_bytes <= 0) return 128;
    float side = edmath::sqrtf_(static_cast<float>(l1_bytes) * 0.75f / 12.0f);
    int32_t t = (static_cast<int32_t>(side) / 16) * 16;
    if (t < 64) t = 64;
    if (t > 512) t = 512;
    return t;
}

// ---------------------------------------------------------------- fila
enum class JobState : uint8_t { QUEUED = 0, RUNNING, DONE, CANCELLED, FAILED };
struct RenderJob {
    char name[64] = {0};
    int32_t width = 1920, height = 1080;
    int32_t total_frames = 0;
    int32_t done_frames = 0;
    JobState state = JobState::QUEUED;
    float fps_measured = 0.0f;  // quadros/segundo medidos
    bool cancel_requested = false;
    float progress() const {
        return total_frames > 0 ? static_cast<float>(done_frames) / static_cast<float>(total_frames) : 0.0f;
    }
    // ETA em segundos a partir da taxa medida; -1 = sem estimativa.
    float eta_seconds() const {
        if (state != JobState::RUNNING || fps_measured <= 0.0f) return -1.0f;
        return static_cast<float>(total_frames - done_frames) / fps_measured;
    }
};

struct RenderQueue {
    static constexpr int32_t MAX_JOBS = 4;
    RenderJob jobs[MAX_JOBS];
    int32_t count = 0;
    bool enqueue(const RenderJob& j) {
        if (count >= MAX_JOBS || j.total_frames <= 0) return false;
        jobs[count++] = j;
        return true;
    }
    // Inicia o proximo trabalho em fila. Retorna o indice ou -1.
    int32_t start_next() {
        for (int32_t i = 0; i < count; ++i) {
            if (jobs[i].state == JobState::QUEUED) {
                jobs[i].state = JobState::RUNNING;
                return i;
            }
        }
        return -1;
    }
    // Avanca um trabalho em execucao: soma quadros e atualiza a taxa
    // medida (media movel simples). dt_seconds > 0. Retorna false se o
    // trabalho nao estiver em execucao. Cancelamento: se cancel_requested,
    // o estado vira CANCELLED e nao avanca mais.
    bool advance(int32_t idx, int32_t frames_done, float dt_seconds) {
        if (idx < 0 || idx >= count) return false;
        RenderJob& j = jobs[idx];
        if (j.state != JobState::RUNNING) return false;
        if (j.cancel_requested) {
            j.state = JobState::CANCELLED;
            return true;
        }
        if (frames_done < 0) frames_done = 0;
        j.done_frames += frames_done;
        if (j.done_frames > j.total_frames) j.done_frames = j.total_frames;
        if (dt_seconds > 0.0f && frames_done > 0) {
            float rate = static_cast<float>(frames_done) / dt_seconds;
            j.fps_measured = j.fps_measured <= 0.0f ? rate : j.fps_measured * 0.7f + rate * 0.3f;
        }
        if (j.done_frames >= j.total_frames) j.state = JobState::DONE;
        return true;
    }
    void request_cancel(int32_t idx) {
        if (idx >= 0 && idx < count) jobs[idx].cancel_requested = true;
    }
    int32_t running_count() const {
        int32_t n = 0;
        for (int32_t i = 0; i < count; ++i)
            if (jobs[i].state == JobState::RUNNING) ++n;
        return n;
    }
};

}  // namespace edproxy
