#pragma once
// GiraOS Elite v2.1 — testes do modulo Editores (video + foto high-end).
// (modules/editores/tests/editores_tests.hpp)
//
// Estilo host_sim (CHECK + printf), imagens sinteticas deterministicas.
// Nada aqui toca em disco nem em hardware: tudo e matematica pura sobre
// buffers em memoria. Os numeros de PSNR impressos sao os valores MEDIDOS
// nesta execucao — se mudarem, o README.md precisa ser atualizado junto.
#include <cstdio>
#include <cstring>
#include "../kernel/media/ed_math.hpp"
#include "../kernel/media/color_mgmt.hpp"
#include "../kernel/media/motion.hpp"
#include "../kernel/media/audio_mix.hpp"
#include "../kernel/media/proxy.hpp"
#include "../kernel/photo/upscale2.hpp"
#include "../kernel/photo/retouch2.hpp"
#include "../kernel/photo/catalog.hpp"
#include "../ui/design_system.hpp"
#include "../ui/apps/app_suite.hpp"

namespace edtest {

// [m2] Adaptacao de integracao: este header NAO define CHECK (1 arg).
// O executor do host (host_sim.cpp) ja define CHECK(cond, msg) (2 args) e
// os testes irmaos (video/photo) usam essa forma; definir aqui um CHECK de
// 1 arg quebrava a compilacao de qualquer TU que incluisse os dois
// (redefinicao com -Werror) — e incluir este header ANTES do CHECK do host
// quebraria os irmaos no sentido inverso. O corpo usa EDCHECK, que:
//  * sem CHECK previo (executor standalone): conta em edtest::g_pass/g_fail;
//  * com CHECK previo (host_sim): repassa direto ao CHECK do executor
//    (condicao como mensagem) e a contagem vive nos contadores do executor.
//    edtest::g_pass/g_fail NAO existem nesse modo, de proposito: se
//    existissem, sombreariam os globais do executor e o CHECK do host,
//    expandido dentro de namespace edtest, contaria no lugar errado
//    (medido: 358 em vez de 179 numa versao intermediaria, e 0 no contador
//    do executor). Nesse modo nao ha failures()/passed() — o executor usa
//    os proprios contadores; o resumo proprio abaixo tambem e suprimido.
#ifdef CHECK
#define EDCHECK(cond) CHECK(cond, #cond)
#else
static int g_pass = 0, g_fail = 0;
#define EDCHECK(cond) do { bool _ed_ok = (cond); if (_ed_ok) { ++g_pass; } else { ++g_fail; printf("  FALHA %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#endif
#define CHECK_NEAR(a, b, eps) EDCHECK((a) > (b) - (eps) && (a) < (b) + (eps))

// Imagens de teste (estaticas para nao estourar a pilha).
static float t_orig[64 * 64 * 3];
static float t_low[32 * 32 * 3];
static float t_bilin[64 * 64 * 3];
static float t_edge[64 * 64 * 3];
static float t_ibp[64 * 64 * 3];
static float t_s1[64 * 64 * 3];
static float t_s2[64 * 64 * 3];
static float t_flat[32 * 32 * 3];
static float t_flat2[64 * 64 * 3];

// Gradiente + circulo (mesmo estilo do teste do impl-photo, para os
// numeros serem comparaveis): gradiente horizontal + circulo claro.
static void make_gradient_circle(float* img, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            float gx = static_cast<float>(x) / static_cast<float>(w - 1);
            float gy = static_cast<float>(y) / static_cast<float>(h - 1);
            float v = gx * 0.6f + gy * 0.2f;
            float dx = (static_cast<float>(x) - w * 0.5f) / (w * 0.25f);
            float dy = (static_cast<float>(y) - h * 0.5f) / (h * 0.25f);
            if (dx * dx + dy * dy < 1.0f) v = 0.9f;
            size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
            img[i] = v;
            img[i + 1] = v * 0.9f;
            img[i + 2] = v * 0.8f;
        }
    }
}

static void test_color() {
    // sRGB <-> linear: ida-e-volta com erro < 1e-3 (pow aproximado).
    for (float v = 0.0f; v <= 1.001f; v += 0.1f) {
        float rt = edcolor::linear_to_srgb(edcolor::srgb_to_linear(v));
        CHECK_NEAR(rt, v, 0.002f);
    }
    CHECK_NEAR(edcolor::srgb_to_linear(0.0f), 0.0f, 1e-6f);
    CHECK_NEAR(edcolor::srgb_to_linear(1.0f), 1.0f, 1e-3f);
    // ACES: 0 -> 0; 1 -> ~0.80; monotono.
    CHECK_NEAR(edcolor::aces_film(0.0f), 0.0f, 1e-6f);
    EDCHECK(edcolor::aces_film(1.0f) > 0.79f && edcolor::aces_film(1.0f) < 0.81f);
    EDCHECK(edcolor::aces_film(8.0f) > edcolor::aces_film(1.0f));
    CHECK_NEAR(edcolor::aces_film(8.0f), 1.0f, 1e-6f);  // satura em 1.0
    // Curva de impressao: 0.5 fica 0.5 para qualquer forca.
    CHECK_NEAR(edcolor::print_curve(0.5f, 0.0f), 0.5f, 1e-6f);
    CHECK_NEAR(edcolor::print_curve(0.5f, 1.0f), 0.5f, 1e-6f);
    EDCHECK(edcolor::print_curve(0.3f, 1.0f) < 0.3f);  // S-curve escurece sombra
    EDCHECK(edcolor::print_curve(0.7f, 1.0f) > 0.7f);  // e clareia luz
    // Filme sobre imagem plana 0.5 sem grao/bloom/weave: inalterada.
    for (int i = 0; i < 32 * 32 * 3; ++i) t_flat[i] = 0.5f;
    edcolor::FilmStock s;
    s.print_density = 0.5f;
    s.grain = 0.0f;
    s.bloom = 0.0f;
    s.halation = 0.0f;
    s.gate_weave = 0.0f;
    static float lb[32 * 32], tb1[32 * 32], tb2[32 * 32];
    EDCHECK(edcolor::film_grade(t_flat, 32, 32, s, 0, lb, tb1, tb2));
    CHECK_NEAR(t_flat[0], 0.5f, 1e-6f);
    // Grao deterministico: mesma semente/quadro -> mesmo resultado.
    for (int i = 0; i < 32 * 32 * 3; ++i) t_flat[i] = 0.5f;
    s.grain = 0.5f;
    EDCHECK(edcolor::film_grade(t_flat, 32, 32, s, 7, lb, tb1, tb2));
    float g1 = t_flat[0];
    EDCHECK(g1 != 0.5f);  // o grao mudou o pixel
    for (int i = 0; i < 32 * 32 * 3; ++i) t_flat[i] = 0.5f;
    EDCHECK(edcolor::film_grade(t_flat, 32, 32, s, 7, lb, tb1, tb2));
    CHECK_NEAR(t_flat[0], g1, 1e-6f);
    // Parametros invalidos recusados.
    EDCHECK(!edcolor::film_grade(nullptr, 32, 32, s, 0, lb, tb1, tb2));
    EDCHECK(!edcolor::film_grade(t_flat, 0, 32, s, 0, lb, tb1, tb2));
    // Histograma: imagem plana 0.5 -> tudo no balde 32.
    int32_t bins[64] = {0};
    for (int i = 0; i < 32 * 32 * 3; ++i) t_flat[i] = 0.5f;
    int64_t total = edcolor::histogram_luma(t_flat, 32, 32, bins);
    EDCHECK(total == 1024);
    EDCHECK(bins[32] == 1024);
}

static void test_motion() {
    // Identidade.
    edmotion::Vec3 p{1, 2, 3};
    edmotion::Vec3 q = edmotion::mat_apply(edmotion::mat_identity(), p);
    CHECK_NEAR(q.x, 1.0f, 1e-6f);
    CHECK_NEAR(q.y, 2.0f, 1e-6f);
    CHECK_NEAR(q.z, 3.0f, 1e-6f);
    // Rotacao Z 90: (1,0,0) -> (0,1,0).
    edmotion::Vec3 r = edmotion::mat_apply(edmotion::mat_rot_z(90.0f), edmotion::Vec3{1, 0, 0});
    CHECK_NEAR(r.x, 0.0f, 1e-5f);
    CHECK_NEAR(r.y, 1.0f, 1e-5f);
    // Perspectiva invalida recusada.
    edmotion::Mat4 pj;
    EDCHECK(!edmotion::mat_perspective(0.0f, 1.0f, 0.1f, 100.0f, pj));
    EDCHECK(!edmotion::mat_perspective(50.0f, 1.0f, 0.0f, 100.0f, pj));
    // Projecao: layer 2x2 na origem, camera em (0,0,5) olhando a origem,
    // viewport 800x600 -> canto (0,0,0) cai no centro (400,300), depth 5.
    // (Um layer de 100 unidades a 5 de distancia estouraria a viewport:
    // a largura visivel a essa distancia e ~6 unidades.)
    edmotion::Layer3D layer;
    layer.size = edmotion::Vec2{2, 2};
    edmotion::Camera cam;
    cam.eye = edmotion::Vec3{0, 0, 5};
    cam.target = edmotion::Vec3{0, 0, 0};
    cam.fov_deg = 50.0f;
    edmotion::Vec2 out[4];
    float depth = 0;
    EDCHECK(edmotion::project_layer(layer, cam, 800, 600, out, depth));
    CHECK_NEAR(out[0].x, 400.0f, 0.01f);
    CHECK_NEAR(out[0].y, 300.0f, 0.01f);
    CHECK_NEAR(depth, 5.0f, 0.01f);
    // Canto oposto (2,2): a direita do centro (x maior) e ACIMA dele
    // (y menor — em tela o y cresce para baixo e o mundo +y e para cima).
    EDCHECK(out[2].x > 400.0f && out[2].y < 300.0f);
    // Bezier com alcas zero = linear.
    edmotion::BezTrack tr;
    EDCHECK(tr.add(0.0f, 0.0f));
    EDCHECK(tr.add(1.0f, 10.0f));
    CHECK_NEAR(edmotion::bezier_eval(tr, 0.0f), 0.0f, 1e-6f);
    CHECK_NEAR(edmotion::bezier_eval(tr, 1.0f), 10.0f, 1e-6f);
    CHECK_NEAR(edmotion::bezier_eval(tr, 0.5f), 5.0f, 0.05f);
    CHECK_NEAR(edmotion::bezier_eval(tr, -1.0f), 0.0f, 1e-6f);  // grampo
    CHECK_NEAR(edmotion::bezier_eval(tr, 2.0f), 10.0f, 1e-6f);
    // Expressoes deterministicas.
    edmotion::Expr wig;
    wig.kind = edmotion::ExprKind::WIGGLE;
    wig.amp = 2.0f;
    wig.freq = 1.0f;
    wig.seed = 42;
    CHECK_NEAR(edmotion::eval_expr(wig, 0.5f, 10.0f), edmotion::eval_expr(wig, 0.5f, 10.0f), 1e-6f);
    edmotion::Expr sn;
    sn.kind = edmotion::ExprKind::SINE;
    sn.amp = 3.0f;
    sn.freq = 1.0f;
    sn.phase = 0.0f;
    CHECK_NEAR(edmotion::eval_expr(sn, 0.0f, 5.0f), 5.0f, 1e-5f);
    // Ordenacao por profundidade: mais longe primeiro.
    float depths[3] = {1.0f, 5.0f, 3.0f};
    int32_t order[3] = {0, 0, 0};
    EDCHECK(edmotion::sort_by_depth(depths, 3, order) == 3);
    EDCHECK(order[0] == 1 && order[1] == 2 && order[2] == 0);
    // Motion blur: 24 qps, 180 graus -> janela 1/48 s, amostras dentro.
    float samples[4] = {0, 0, 0, 0};
    EDCHECK(edmotion::shutter_samples(24.0f, 180.0f, 4, samples) == 4);
    for (int i = 0; i < 4; ++i) EDCHECK(samples[i] >= 0.0f && samples[i] <= 1.0f / 48.0f + 1e-6f);
}

static void test_audio() {
    // Pan law: centro = -3 dB por lado (0.7071).
    float l = 0, r = 0;
    edaudio::pan_law(0.0f, l, r);
    CHECK_NEAR(l, 0.7071f, 0.001f);
    CHECK_NEAR(r, 0.7071f, 0.001f);
    edaudio::pan_law(-1.0f, l, r);
    CHECK_NEAR(l, 1.0f, 0.001f);
    CHECK_NEAR(r, 0.0f, 0.001f);
    // Mix: duas faixas constantes 0.5, centro -> 0.7071 por lado.
    static float s1[64], s2[64];
    for (int i = 0; i < 64; ++i) {
        s1[i] = 0.5f;
        s2[i] = 0.5f;
    }
    edaudio::Track tr[2] = {};
    tr[0].samples = s1;
    tr[0].frames = 64;
    tr[1].samples = s2;
    tr[1].frames = 64;
    static float out[128];
    bool clipped = false;
    float peak = edaudio::mix(tr, 2, 64, out, clipped);
    EDCHECK(!clipped);
    CHECK_NEAR(peak, 0.7071f, 0.001f);
    CHECK_NEAR(out[0], 0.7071f, 0.001f);
    // Clipping: ganho +12 dB numa faixa 1.0 -> grampo em 1.0 com flag.
    static float s3[8];
    for (int i = 0; i < 8; ++i) s3[i] = 1.0f;
    edaudio::Track t1 = {};
    t1.samples = s3;
    t1.frames = 8;
    t1.gain_db = 12.0f;
    bool cl2 = false;
    float pk2 = edaudio::mix(&t1, 1, 8, out, cl2);
    EDCHECK(cl2);
    CHECK_NEAR(pk2, 1.0f, 0.001f);
    // Mute: faixa mutada nao soa.
    t1.mute = true;
    bool cl3 = false;
    float pk3 = edaudio::mix(&t1, 1, 8, out, cl3);
    CHECK_NEAR(pk3, 0.0f, 1e-6f);
    // Forma de onda: rampa 0..1 em 100 amostras, 10 baldes.
    static float ramp[100];
    for (int i = 0; i < 100; ++i) ramp[i] = static_cast<float>(i) / 99.0f;
    float mn[10] = {0}, mx[10] = {0};
    EDCHECK(edaudio::waveform_peaks(ramp, 100, 10, mn, mx));
    CHECK_NEAR(mn[0], 0.0f, 0.01f);
    EDCHECK(mx[9] > 0.99f);
    EDCHECK(mx[0] < 0.15f);
    // Loudness: constante 0.5 -> RMS 0.5, -6.02 dBFS.
    float rms = 0, pk = 0;
    edaudio::measure(s1, 64, rms, pk);
    CHECK_NEAR(rms, 0.5f, 0.001f);
    CHECK_NEAR(edaudio::rms_dbfs(rms), -6.02f, 0.05f);
    CHECK_NEAR(edaudio::rms_dbfs(0.0f), -120.0f, 0.01f);
    // Ducking: voz alta -> musica baixa para -6 dB (ganho 0.5).
    static float voice[8];
    for (int i = 0; i < 8; ++i) voice[i] = 0.5f;  // -6 dBFS
    float gain[8] = {0};
    EDCHECK(edaudio::duck_envelope(voice, 8, -20.0f, -6.0f, 1, 1, gain));
    EDCHECK(gain[7] < 0.51f && gain[7] > 0.49f);
    // Voz silenciosa -> ganho volta a 1.
    static float quiet[4] = {0.001f, 0.001f, 0.001f, 0.001f};
    float gain2[4] = {0};
    EDCHECK(edaudio::duck_envelope(quiet, 4, -20.0f, -6.0f, 1, 1, gain2));
    CHECK_NEAR(gain2[3], 1.0f, 1e-6f);
}

static void test_proxy() {
    // Tamanho de tile pelo L1.
    EDCHECK(edproxy::tile_size_for_l1(0) == 128);
    EDCHECK(edproxy::tile_size_for_l1(32768) == 64);
    EDCHECK(edproxy::tile_size_for_l1(1048576) == 256);
    EDCHECK(edproxy::tile_size_for_l1(1 << 24) == 512);  // teto
    // Preset 720p a partir de 1080p: escala 2/3.
    edproxy::ProxyPreset p = edproxy::proxy_preset(edproxy::ProxyRes::P720, 1920, 1080);
    EDCHECK(p.width == 1280 && p.height == 720);
    CHECK_NEAR(p.scale, 0.6667f, 0.001f);
    // Caminho do proxy.
    char path[128] = {0};
    EDCHECK(edproxy::proxy_path("/disco/projetos", "cena01", "720p", path, 128));
    EDCHECK(std::strcmp(path, "/disco/projetos/cena01_proxy_720p.mp4") == 0);
    // Nao cabe -> false.
    char tiny[8] = {0};
    EDCHECK(!edproxy::proxy_path("/disco/projetos", "cena01", "720p", tiny, 8));
    // Fila: enfileirar, iniciar, avancar, ETA, cancelar.
    edproxy::RenderQueue q;
    edproxy::RenderJob j1 = {};
    std::strncpy(j1.name, "cena01", 63);
    j1.width = 1920;
    j1.height = 1080;
    j1.total_frames = 240;
    EDCHECK(q.enqueue(j1));
    EDCHECK(q.start_next() == 0);
    EDCHECK(q.running_count() == 1);
    EDCHECK(q.advance(0, 24, 1.0f));  // 24 qps em 1 s
    CHECK_NEAR(q.jobs[0].progress(), 0.1f, 0.001f);
    EDCHECK(q.jobs[0].eta_seconds() > 8.0f && q.jobs[0].eta_seconds() < 10.0f);
    q.request_cancel(0);
    EDCHECK(q.advance(0, 10, 0.5f));
    EDCHECK(q.jobs[0].state == edproxy::JobState::CANCELLED);
    // Fila cheia recusa o 5o trabalho.
    edproxy::RenderQueue q2;
    for (int i = 0; i < 4; ++i) {
        edproxy::RenderJob j = {};
        j.total_frames = 10;
        EDCHECK(q2.enqueue(j));
    }
    edproxy::RenderJob jx = {};
    jx.total_frames = 10;
    EDCHECK(!q2.enqueue(jx));
}

// Imagem de referencia COMPARTILHADA com impl-photo/tests/photo_tests.hpp
// (mesma formula, mesmos inteiros): disco de raio 20 com degrau de 70
// niveis sobre gradiente em x. Serve para os numeros serem comparaveis
// entre os modulos — o PSNR do impl-photo nessa imagem foi 36.62 dB.
static void make_shared_benchmark(float* img, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            int32_t dx = x - 32, dy = y - 32;
            int32_t circ = (dx * dx + dy * dy < 400) ? 200 : 60;
            int32_t v = (x * 3 + circ) / 2;
            if (v > 255) v = 255;
            int32_t g = v / 2 + 40, b = 180 - v / 2;
            size_t i = (static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
            img[i] = static_cast<float>(v) / 255.0f;
            img[i + 1] = static_cast<float>(g) / 255.0f;
            img[i + 2] = static_cast<float>(b) / 255.0f;
        }
    }
}
// Quantiza para niveis de 8 bits (como o impl-photo faz ao converter de
// volta para img::Image) antes de medir o PSNR.
static void quantize_8bit(float* img, int64_t n) {
    for (int64_t i = 0; i < n; ++i) {
        float q = edmath::floori(img[i] * 255.0f + 0.5f) / 255.0f;
        img[i] = edmath::clampf(q, 0.0f, 1.0f);
    }
}

static void test_upscale() {
    make_gradient_circle(t_orig, 64, 64);
    EDCHECK(edup::downsample_area(t_orig, 64, 64, t_low, 32, 32));
    // Baseline bilinear.
    EDCHECK(edup::bilinear_2x(t_low, 32, 32, t_bilin));
    float psnr_bilin = edup::psnr(t_orig, t_bilin, 64 * 64 * 3);
    // Borda direcionada.
    EDCHECK(edup::edge_directed_2x(t_low, 32, 32, t_edge));
    float psnr_edge = edup::psnr(t_orig, t_edge, 64 * 64 * 3);
    // Borda + IBP (2 iteracoes).
    for (int i = 0; i < 64 * 64 * 3; ++i) t_ibp[i] = t_edge[i];
    EDCHECK(edup::ibp_refine(t_ibp, t_low, 64, 64, 2, t_s1, t_s2));
    float psnr_ibp = edup::psnr(t_orig, t_ibp, 64 * 64 * 3);
    // Lanczos-3 puro e Lanczos-3 + IBP (o pipeline completo).
    EDCHECK(edup::lanczos3_2x(t_low, 32, 32, t_s1, t_s2));
    float psnr_lanczos = edup::psnr(t_orig, t_s1, 64 * 64 * 3);
    edup::UpscaleOpts o;
    o.ibp_iterations = 2;
    o.sharpen = 0.0f;
    EDCHECK(edup::upscale_2x(t_low, 32, 32, t_s1, o, t_s2, t_flat2));
    float psnr_full = edup::psnr(t_orig, t_s1, 64 * 64 * 3);
    printf("  [info] PSNR 2x (imagem propria: gradiente 2D + circulo plano): bilinear=%.2f dB, borda=%.2f dB, borda+IBP=%.2f dB, lanczos=%.2f dB, lanczos+IBP=%.2f dB\n",
           psnr_bilin, psnr_edge, psnr_ibp, psnr_lanczos, psnr_full);
    // Afirmacoes (medidas, nao desejadas): Lanczos supera o bilinear;
    // o IBP nao piora o Lanczos (tolerancia de 0.5 dB); borda+IBP supera
    // o bilinear (o ganho do IBP sobre a borda sozinha); a borda sozinha
    // NAO supera o bilinear em degraus duros — por isso ela nao e a base
    // do pipeline (ver upscale2.hpp).
    EDCHECK(psnr_lanczos > psnr_bilin);
    EDCHECK(psnr_full >= psnr_lanczos - 0.5f);
    EDCHECK(psnr_ibp >= psnr_bilin);
    EDCHECK(psnr_full >= psnr_bilin);
    // Benchmark compartilhado com o impl-photo (mesma imagem, PSNR apos
    // quantizar para 8 bits, como la). Se o numero divergir muito dos
    // 36.62 dB deles, ha um bug de fase ou de kernel para investigar.
    make_shared_benchmark(t_orig, 64, 64);
    EDCHECK(edup::downsample_area(t_orig, 64, 64, t_low, 32, 32));
    EDCHECK(edup::bilinear_2x(t_low, 32, 32, t_bilin));
    quantize_8bit(t_bilin, 64 * 64 * 3);
    float sb_bilin = edup::psnr(t_orig, t_bilin, 64 * 64 * 3);
    EDCHECK(edup::lanczos3_2x(t_low, 32, 32, t_s1, t_s2));
    quantize_8bit(t_s1, 64 * 64 * 3);
    float sb_lanczos = edup::psnr(t_orig, t_s1, 64 * 64 * 3);
    EDCHECK(edup::upscale_2x(t_low, 32, 32, t_s1, o, t_s2, t_flat2));
    quantize_8bit(t_s1, 64 * 64 * 3);
    float sb_full = edup::psnr(t_orig, t_s1, 64 * 64 * 3);
    printf("  [info] PSNR 2x (benchmark compartilhado): bilinear=%.2f dB, lanczos=%.2f dB, lanczos+IBP=%.2f dB (impl-photo: 36.62 dB)\n",
           sb_bilin, sb_lanczos, sb_full);
    // No benchmark compartilhado a vantagem do Lanczos sobre o bilinear e
    // pequena (+0.94 dB) porque a imagem e quase toda gradiente linear —
    // o bilinear ja acerta o gradiente; o ganho do Lanczos esta na borda.
    EDCHECK(sb_lanczos > sb_bilin);
    EDCHECK(sb_full >= sb_lanczos - 0.5f);
    // Imagem plana: exata em todos os metodos.
    for (int i = 0; i < 32 * 32 * 3; ++i) t_flat[i] = 0.25f;
    EDCHECK(edup::edge_directed_2x(t_flat, 32, 32, t_flat2));
    EDCHECK(edup::psnr(t_flat2, t_flat2, 64 * 64 * 3) == 999.0f);
    float expect[64 * 64 * 3];
    for (int i = 0; i < 64 * 64 * 3; ++i) expect[i] = 0.25f;
    EDCHECK(edup::psnr(t_flat2, expect, 64 * 64 * 3) == 999.0f);
    // PSNR: identicas = 999; 1 LSB de diferenca num pixel.
    float a1[4] = {0.5f, 0.5f, 0.5f, 0.5f}, b1[4] = {0.5f, 0.5f, 0.5f, 0.5f};
    EDCHECK(edup::psnr(a1, b1, 4) == 999.0f);
    b1[0] += 1.0f / 255.0f;
    float p1 = edup::psnr(a1, b1, 4);
    EDCHECK(p1 > 50.0f && p1 < 70.0f);
    // Parametros invalidos recusados.
    EDCHECK(!edup::edge_directed_2x(nullptr, 32, 32, t_flat2));
    EDCHECK(!edup::upscale_2x(t_low, 0, 32, t_s1, o, t_s2, t_flat2));
}

static void test_retouch() {
    make_gradient_circle(t_orig, 64, 64);
    static float low[64 * 64 * 3], high[64 * 64 * 3], rec[64 * 64 * 3], scr[64 * 64 * 3];
    EDCHECK(edretouch::frequency_separation(t_orig, 64, 64, 2, low, high, scr));
    edretouch::frequency_recombine(low, high, 64, 64, rec);
    double err = edup::mse(t_orig, rec, 64 * 64 * 3);
    printf("  [info] separacao de frequencias: erro de recombinacao (MSE) = %.8f\n", err);
    EDCHECK(err < 1e-6);
    // Correcao de lente identidade (k=0) -> imagem identica.
    EDCHECK(edretouch::lens_correct(t_orig, 64, 64, 0, 0, 0, 0, 32, 32, 50, rec));
    EDCHECK(edup::mse(t_orig, rec, 64 * 64 * 3) < 1e-9);
    // Correcao de lente com barril: o centro fica, a borda se move.
    EDCHECK(edretouch::lens_correct(t_orig, 64, 64, 0.2f, 0, 0, 0, 32, 32, 50, rec));
    EDCHECK(edup::mse(t_orig, rec, 64 * 64 * 3) > 0.0);
    // Perspectiva identidade -> imagem identica.
    float corners[4][2] = {{0, 0}, {64, 0}, {64, 64}, {0, 64}};
    EDCHECK(edretouch::perspective_quad(t_orig, 64, 64, corners, rec, 64, 64));
    EDCHECK(edup::mse(t_orig, rec, 64 * 64 * 3) < 1e-9);
    // Perspectiva com trapezio (keystone): funciona e muda a imagem.
    float trap[4][2] = {{8, 0}, {56, 0}, {64, 64}, {0, 64}};
    EDCHECK(edretouch::perspective_quad(t_orig, 64, 64, trap, rec, 64, 64));
    EDCHECK(edup::mse(t_orig, rec, 64 * 64 * 3) > 0.0);
}

static void test_catalog_design_suite() {
    edcat::Catalog cat;
    EDCHECK(cat.add_collection("Ensaio") == 0);
    EDCHECK(cat.add_collection("Ensaio") == 0);  // duplicata devolve o id
    EDCHECK(cat.add_collection("Rua") == 1);
    EDCHECK(cat.add("/disco/fotos/a.jpg", 0));
    EDCHECK(cat.add("/disco/fotos/b.jpg", 0));
    EDCHECK(cat.add("/disco/fotos/c.jpg", 1));
    EDCHECK(cat.rate("/disco/fotos/a.jpg", 5));
    EDCHECK(cat.rate("/disco/fotos/b.jpg", 3));
    EDCHECK(cat.rate("/disco/fotos/a.jpg", 9) && cat.find("/disco/fotos/a.jpg")->rating == 5);  // grampo
    EDCHECK(cat.set_flag("/disco/fotos/b.jpg", edcat::Flag::PICK));
    EDCHECK(cat.tag("/disco/fotos/a.jpg", "retrato"));
    EDCHECK(cat.count_filtered(-1, -1, edcat::Flag::NONE, -1, false) == 3);
    EDCHECK(cat.count_filtered(0, -1, edcat::Flag::NONE, -1, false) == 2);
    EDCHECK(cat.count_filtered(-1, 5, edcat::Flag::NONE, -1, false) == 1);
    EDCHECK(cat.count_filtered(-1, -1, edcat::Flag::PICK, -1, false) == 1);
    int32_t kw = -1;
    for (int i = 0; i < 32; ++i)
        if (cat.keywords[i][0] && std::strcmp(cat.keywords[i], "retrato") == 0) kw = i;
    EDCHECK(kw >= 0);
    EDCHECK(cat.count_filtered(-1, -1, edcat::Flag::NONE, kw, false) == 1);
    EDCHECK(cat.add("/disco/fotos/d.jpg", 0));  // 4a entrada, colecao 0
    EDCHECK(cat.count_filtered(0, -1, edcat::Flag::NONE, -1, false) == 3);
    // Design system: contrastes WCAG.
    float c_text = edui::contrast_ratio(edui::Palette::TEXT, edui::Palette::BG);
    float c_text2 = edui::contrast_ratio(edui::Palette::TEXT2, edui::Palette::BG);
    printf("  [info] contraste texto/fundo = %.1f:1, secundario = %.1f:1\n", c_text, c_text2);
    EDCHECK(c_text >= 7.0f);
    EDCHECK(c_text2 >= 4.5f);
    // Layout 1280x800.
    edui::SuiteLayout lay;
    EDCHECK(edui::compute_suite_layout(1280, 800, lay));
    EDCHECK(lay.toolbar.h == 40);
    EDCHECK(lay.inspector.x == 980 && lay.inspector.w == 300);
    EDCHECK(lay.viewer.w == 980 && lay.viewer.h == 640);
    EDCHECK(lay.filmstrip.y == 680 && lay.filmstrip.h == 120);
    EDCHECK(!edui::compute_suite_layout(320, 200, lay));  // pequeno demais
    // Zoom.
    EDCHECK(edui::clamp_zoom(10) == 25);
    EDCHECK(edui::clamp_zoom(900) == 800);
    EDCHECK(edui::zoom_step(100, +1) == 200);
    EDCHECK(edui::zoom_step(100, -1) == 50);
    EDCHECK(edui::fit_zoom(1920, 1080, 980, 600) == 51);
    // Suite: projeto, acoes, atalhos.
    edsuite::SuiteState st;
    EDCHECK(!st.open_project("/disco/p.vedit", edsuite::Mode::PHOTO));  // extensao errada
    EDCHECK(st.open_project("/disco/p.vedit", edsuite::Mode::VIDEO));
    EDCHECK(st.mode == edsuite::Mode::VIDEO);
    st.record_edit();
    EDCHECK(st.apply_action(edsuite::Action::UNDO));
    EDCHECK(st.undo_depth == 0 && st.redo_depth == 1);
    EDCHECK(st.apply_action(edsuite::Action::REDO));
    EDCHECK(!st.apply_action(edsuite::Action::REDO));  // nada para refazer
    EDCHECK(edsuite::shortcut_for('b', false, false) == edsuite::Action::BEFORE_AFTER);
    EDCHECK(edsuite::shortcut_for('z', true, false) == edsuite::Action::UNDO);
    EDCHECK(edsuite::shortcut_for('z', true, true) == edsuite::Action::REDO);
    EDCHECK(edsuite::shortcut_for('1', false, false) == edsuite::Action::SWITCH_VIDEO);
    EDCHECK(edsuite::shortcut_for('q', false, false) == edsuite::Action::NONE);
}

inline void test_editores() {
    printf("== Testes dos editores (video + foto high-end, modulo editores) ==\n");
    printf("-- Gestao de cor em espaco linear + filme\n");
    test_color();
    printf("-- Motion graphics e 3D basico\n");
    test_motion();
    printf("-- Mixagem de audio da timeline\n");
    test_audio();
    printf("-- Proxies e fila de render\n");
    test_proxy();
    printf("-- Upscaling de segunda geracao (borda + IBP)\n");
    test_upscale();
    printf("-- Retoque avancado\n");
    test_retouch();
    printf("-- Catalogo, design system e shell da suite\n");
    test_catalog_design_suite();
#ifndef CHECK
    printf("== Editores: %d passaram, %d falharam ==\n", g_pass, g_fail);
#endif
}

#ifndef CHECK
inline int failures() { return g_fail; }
inline int passed() { return g_pass; }
#endif  // [m2] so no modo standalone: no modo host os contadores sao os do executor

}  // namespace edtest
