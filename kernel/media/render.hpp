#pragma once
// GiraOS Elite v2.1 — renderizacao e exportacao de video (kernel/media/render.hpp).
//
// Namespace vrender:: — fila de render, presets de exportacao, progresso e
// cancelamento, e "3D basico" (cartao 2D em espaco 3D).
//
// O que este arquivo FAZ: gerencia o trabalho de exportar (o que renderizar,
// em que ordem, com que progresso, quando parar) e projeta camadas 3D
// simples. O que NAO faz: decodificar fontes nem codificar H.264 — isso e
// de kernel/media/h264_enc.hpp (codificador) + kernel/media/mp4.hpp
// (gravador), ja usados pelo Revela. A ligacao exata esta em INTEGRACAO.md:
// o loop aqui chama um callback FrameFn que o integrador implementa com
// decodificacao + composicao (fx/color) + codificacao.
//
// 3D BASICO — documentado sem rodeios: nao ha motor 3D, malha, luz ou
// Blender aqui. O que existe e a projecao em perspectiva dos 4 cantos de
// um cartao retangular (uma camada de video/foto) rotacionado em X/Y/Z e
// transladado em Z. A amostragem do cartao usa uma aproximacao afim (3
// cantos) — a perspectiva DENTRO do cartao nao e reproduzida. Para
// rotacoes pequenas (< 30 graus) o erro e de poucos pixels; para rotacoes
// grandes, use como previzualizacao, nao como render final fiel.
//
// Sem alocacao dinamica: fila de ate 4 trabalhos, tudo em arrays fixos.
// Sem relogio proprio: o chamador informa a taxa (quadros/segundo) medida;
// a ETA e derivada dela. Sem threads aqui: o cancelamento e cooperativo
// (verificado a cada quadro).
#include "../../include/types.hpp"
#include "vmath.hpp"
#include "editor.hpp"

namespace vrender {

enum class Codec : uint8_t { H264 = 0, GVQ, PNG_SEQ, WAV_ONLY };
enum class AudioCodec : uint8_t { FLAC = 0, PCM, NONE };

struct ExportPreset {
    const char* name = "";
    int32_t width = 1280, height = 720;
    int32_t fps_num = 24, fps_den = 1;
    Codec codec = Codec::H264;
    int32_t qp = 26;                 // H.264: 0..51 (menor = melhor)
    AudioCodec audio = AudioCodec::FLAC;
    int32_t video_kbps = 0;          // 0 = estimado pela resolucao/qp
    double fps() const { return fps_den ? static_cast<double>(fps_num) / fps_den : 24.0; }
};
// Presets que o codificador atual suporta (o Revela exporta ate 1080p;
// 4K nao e listado: o h264_enc nao foi validado acima de 1080p — ver
// INTEGRACAO.md. Nao inventamos um preset 4K "suportado").
inline ExportPreset preset_360p() { return {"360p", 640, 360, 24, 1, Codec::H264, 28, AudioCodec::FLAC, 1200}; }
inline ExportPreset preset_480p() { return {"480p", 854, 480, 24, 1, Codec::H264, 27, AudioCodec::FLAC, 2000}; }
inline ExportPreset preset_720p() { return {"720p", 1280, 720, 24, 1, Codec::H264, 26, AudioCodec::FLAC, 4500}; }
inline ExportPreset preset_1080p() { return {"1080p", 1920, 1080, 24, 1, Codec::H264, 25, AudioCodec::FLAC, 9000}; }
// 4K existe como DADO (para a UI mostrar "indisponivel"), nao como preset valido.
inline ExportPreset preset_4k_request() { return {"4K (indisponivel)", 3840, 2160, 24, 1, Codec::H264, 24, AudioCodec::FLAC, 35000}; }
// Regra de suporte do codificador atual: ate 1920x1080, dimensoes pares
// (macroblocos 16x16 do H.264), qp 0..51, fps 1..120.
inline bool preset_supported(const ExportPreset& p, const char*& reason) {
    reason = nullptr;
    if (p.width <= 0 || p.height <= 0 || p.width > 1920 || p.height > 1080) { reason = "resolucao acima de 1080p (codificador nao validado)"; return false; }
    if ((p.width & 1) || (p.height & 1)) { reason = "dimensoes precisam ser pares (macrobloco H.264)"; return false; }
    if (p.qp < 0 || p.qp > 51) { reason = "qp fora de 0..51"; return false; }
    double f = p.fps();
    if (f < 1 || f > 120) { reason = "fps fora de 1..120"; return false; }
    if (p.codec == Codec::WAV_ONLY && p.audio == AudioCodec::NONE) { reason = "WAV sem audio nao faz sentido"; return false; }
    return true;
}
// Estimativa de tamanho (bytes) — MODELO, nao medicao: video = kbps *
// segundos (kbps do preset ou estimado por resolucao/qp) + audio FLAC
// ~55% de 16 bits/48 kHz estereo. O tamanho real varia com o conteudo;
// a UI deve dizer "estimativa".
inline int64_t estimate_output_bytes(const ExportPreset& p, double seconds, bool has_audio) {
    if (seconds <= 0) return 0;
    int64_t kbps = p.video_kbps;
    if (kbps <= 0) {
        double px = static_cast<double>(p.width) * p.height;
        double base = px * p.fps() * 0.06;  // ~0.06 bit/px a qp 26, 24 qps
        kbps = static_cast<int64_t>(base * (26.0 / (p.qp > 0 ? p.qp : 26)) / 1000.0);
        if (kbps < 200) kbps = 200;
    }
    int64_t video = static_cast<int64_t>(kbps * 1000.0 / 8.0 * seconds);
    int64_t audio = 0;
    if (has_audio) {
        if (p.audio == AudioCodec::FLAC) audio = static_cast<int64_t>(48000.0 * 2 * 2 * 0.55 * seconds);
        else if (p.audio == AudioCodec::PCM) audio = static_cast<int64_t>(48000.0 * 2 * 2 * seconds);
    }
    if (p.codec == Codec::GVQ) video = static_cast<int64_t>(static_cast<double>(p.width) * p.height * 1.6 * p.fps() * seconds);
    if (p.codec == Codec::PNG_SEQ) video = static_cast<int64_t>(static_cast<double>(p.width) * p.height * 3 * 0.5 * p.fps() * seconds);
    return video + audio;
}

// ------------------------------------------------------------------ trabalho de render
enum class JobState : uint8_t { IDLE = 0, QUEUED, RUNNING, DONE, CANCELLED, FAILED };
struct RenderJob {
    char name[64] = {};
    ExportPreset preset;
    int64_t total_frames = 0;
    int64_t done_frames = 0;
    JobState state = JobState::IDLE;
    const char* error = nullptr;
    double measured_fps = 0;   // informado pelo chamador (quadros/s reais)
    bool cancel_requested = false;

    double progress() const {
        if (total_frames <= 0) return state == JobState::DONE ? 1.0 : 0.0;
        double p = static_cast<double>(done_frames) / static_cast<double>(total_frames);
        return p < 0 ? 0 : (p > 1 ? 1 : p);
    }
    // Segundos estimados para terminar (-1 = sem dados de taxa ainda).
    double eta_seconds() const {
        if (state != JobState::RUNNING || measured_fps <= 0 || total_frames <= done_frames) return -1;
        return static_cast<double>(total_frames - done_frames) / measured_fps;
    }
    void request_cancel() { cancel_requested = true; }
    bool cancelled() const { return cancel_requested; }
    // Quadro da timeline correspondente ao quadro de saida `out_frame`
    // (a saida comeca no quadro 0 da timeline; o integrador pode somar um
    // offset de regiao in/out — aqui o mapeamento e identidade, documentado).
    int64_t timeline_frame(int64_t out_frame) const { return out_frame; }
};

struct RenderQueue {
    static constexpr int MAX_JOBS = 4;
    RenderJob jobs[MAX_JOBS];
    int njobs = 0;
    const char* error = nullptr;
    bool add(const RenderJob& job) {
        error = nullptr;
        if (njobs >= MAX_JOBS) { error = "fila cheia (max 4 trabalhos)"; return false; }
        const char* reason = nullptr;
        if (!preset_supported(job.preset, reason)) { error = reason; return false; }
        if (job.total_frames <= 0) { error = "trabalho sem quadros"; return false; }
        jobs[njobs] = job;
        jobs[njobs].state = JobState::QUEUED;
        ++njobs;
        return true;
    }
    RenderJob* next_queued() {
        for (int i = 0; i < njobs; ++i)
            if (jobs[i].state == JobState::QUEUED) return &jobs[i];
        return nullptr;
    }
    double total_progress() const {
        int64_t tot = 0, done = 0;
        for (int i = 0; i < njobs; ++i) {
            tot += jobs[i].total_frames;
            done += jobs[i].done_frames;
        }
        return tot ? static_cast<double>(done) / static_cast<double>(tot) : 0;
    }
    int running_count() const {
        int n = 0;
        for (int i = 0; i < njobs; ++i) if (jobs[i].state == JobState::RUNNING) ++n;
        return n;
    }
};

// Produz um quadro RGBA8888 de saida. Implementado pelo integrador: ele
// decodifica as fontes no tempo pedido, compoe (fx/color) e devolve o
// quadro em `rgb` (w*h). Devolve false para abortar o trabalho com erro.
typedef bool (*FrameFn)(void* ctx, int64_t timeline_frame, uint32_t* rgb, int32_t w, int32_t h);
// Executa o trabalho: chama frame_fn quadro a quadro, atualiza o progresso
// e verifica o cancelamento a cada quadro. Nao codifica nada aqui — o
// frame_fn (ou um wrapper dele) entrega o quadro ao codificador.
// `scratch` e o buffer do quadro, fornecido pelo chamador.
inline bool run_job(RenderJob& job, FrameFn fn, void* ctx, uint32_t* scratch) {
    if (!fn || !scratch || job.total_frames <= 0) {
        job.state = JobState::FAILED;
        job.error = "trabalho invalido (sem funcao de quadro ou sem quadros)";
        return false;
    }
    job.state = JobState::RUNNING;
    job.done_frames = 0;
    job.error = nullptr;
    for (int64_t f = 0; f < job.total_frames; ++f) {
        if (job.cancel_requested) {
            job.state = JobState::CANCELLED;
            return false;
        }
        if (!fn(ctx, job.timeline_frame(f), scratch, job.preset.width, job.preset.height)) {
            job.state = JobState::FAILED;
            job.error = "a producao do quadro falhou";
            return false;
        }
        job.done_frames = f + 1;
    }
    job.state = JobState::DONE;
    return true;
}

// ------------------------------------------------------------------ 3D basico (cartao em perspectiva)
struct Vec3 { float x = 0, y = 0, z = 0; };
struct Card3D {
    float pos_x = 0, pos_y = 0, pos_z = 0;  // translacao (px; z>0 afasta)
    float rot_x_deg = 0, rot_y_deg = 0, rot_z_deg = 0;
    float focal = 1200.0f;  // distancia focal em px (projecao perspectiva)
};
// Projeta os 4 cantos do cartao (ordem: TL, TR, BR, BL) em coordenadas de
// tela relativas ao centro do quadro. Rotacao: Rx * Ry * Rz (ordem Z, depois
// Y, depois X — a mesma convencao de camadas 3D do After Effects para um
// cartao). Perspectiva: x' = x * f / (f + z), com z apos a rotacao +
// pos_z. Se f+z <= 1, o canto esta atras da camera: o canto e marcado com
// o flag `behind` (o chamador decide: recortar ou abortar o cartao).
struct ProjectedCard {
    float x[4] = {}, y[4] = {};
    bool behind[4] = {};
    bool any_behind = false;
};
inline ProjectedCard project_card(int32_t w, int32_t h, const Card3D& c) {
    ProjectedCard out;
    float rx = c.rot_x_deg * 3.14159265358979323846f / 180.0f;
    float ry = c.rot_y_deg * 3.14159265358979323846f / 180.0f;
    float rz = c.rot_z_deg * 3.14159265358979323846f / 180.0f;
    float cx = vmath::cosf_(rx), sx = vmath::sinf_(rx);
    float cy = vmath::cosf_(ry), sy = vmath::sinf_(ry);
    float cz = vmath::cosf_(rz), sz = vmath::sinf_(rz);
    float hw = static_cast<float>(w) / 2.0f, hh = static_cast<float>(h) / 2.0f;
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    for (int i = 0; i < 4; ++i) {
        float x = corners[i][0], y = corners[i][1], z = 0;
        // Rz
        float x1 = cz * x - sz * y, y1 = sz * x + cz * y, z1 = z;
        // Ry
        float x2 = cy * x1 + sy * z1, y2 = y1, z2 = -sy * x1 + cy * z1;
        // Rx
        float x3 = x2, y3 = cx * y2 - sx * z2, z3 = sx * y2 + cx * z2;
        float px = x3 + c.pos_x, py = y3 + c.pos_y, pz = z3 + c.pos_z;
        float denom = c.focal + pz;
        if (denom <= 1.0f) {
            out.behind[i] = true;
            out.any_behind = true;
            out.x[i] = px; out.y[i] = py;
            continue;
        }
        float s = c.focal / denom;
        out.x[i] = px * s;
        out.y[i] = py * s;
    }
    return out;
}
// Aproximacao afim do cartao projetado (a partir de 3 cantos: TL, TR, BL):
// devolve a matriz 2x3 [a b tx; c d ty] que mapeia (u,v) do cartao para a
// tela. Ignora a perspectiva dentro do cartao — documentado no cabecalho.
struct Affine2D { float a = 1, b = 0, tx = 0, c = 0, d = 1, ty = 0; };
inline Affine2D card_affine_approx(int32_t w, int32_t h, const ProjectedCard& p) {
    Affine2D m;
    if (p.any_behind || w <= 0 || h <= 0) return m;
    // Mapeia (0,0)->TL, (w,0)->TR, (0,h)->BL.
    m.a = (p.x[1] - p.x[0]) / static_cast<float>(w);
    m.b = (p.x[3] - p.x[0]) / static_cast<float>(h);
    m.tx = p.x[0];
    m.c = (p.y[1] - p.y[0]) / static_cast<float>(w);
    m.d = (p.y[3] - p.y[0]) / static_cast<float>(h);
    m.ty = p.y[0];
    return m;
}

} // namespace vrender
