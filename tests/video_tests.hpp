#pragma once
// Testes do editor de video high-end (estilo host_sim: usa a macro CHECK
// definida pelo executor; frames sinteticos pequenos, sem codecs externos).
//
// O executor e run_video_tests.cpp (na raiz de impl-video):
//   g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -o /tmp/run_video_tests run_video_tests.cpp && /tmp/run_video_tests
#include "../kernel/media/editor.hpp"
#include "../kernel/media/color.hpp"
#include "../kernel/media/fx.hpp"
#include "../kernel/media/render.hpp"
#include "../ui/apps/app_video_editor.hpp"

static bool near_f(float a, float b, float eps) { return a > b - eps && a < b + eps; }

static veditor::Clip make_clip(int32_t src, int64_t start, int64_t in, int64_t out) {
    veditor::Clip c;
    c.src = src;
    c.kind = veditor::TrackKind::VIDEO;
    kstd::strcpy_safe(c.name, "clipe", sizeof(c.name));
    c.start = start; c.in = in; c.out = out;
    return c;
}

// FrameFn de teste: preenche o quadro com um gradiente deterministico e
// conta as chamadas; pode ser instruido a falhar ou a pedir cancelamento.
struct TestFrameCtx {
    int calls = 0;
    int fail_at = -1;
    int cancel_at = -1;
    vrender::RenderJob* job = nullptr;
};
static bool test_frame_fn(void* ctx, int64_t frame, uint32_t* rgb, int32_t w, int32_t h) {
    auto* c = static_cast<TestFrameCtx*>(ctx);
    ++c->calls;
    if (c->fail_at >= 0 && c->calls > c->fail_at) return false;
    if (c->cancel_at >= 0 && c->calls >= c->cancel_at && c->job) c->job->request_cancel();
    for (int32_t y = 0; y < h; ++y)
        for (int32_t x = 0; x < w; ++x) {
            uint32_t v = static_cast<uint32_t>((frame * 7 + x + y) & 0xFF);
            rgb[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)] =
                0xFF000000u | (v << 16) | (v << 8) | v;
        }
    return true;
}

void test_video() {
    // ---------------------------------------------------------- timecode
    {
        veditor::Timebase tb{24, 1};
        char tc[16];
        CHECK(veditor::format_timecode(tb, 0, tc, sizeof(tc)) && kstd::streq(tc, "00:00:00:00"), "timecode: quadro 0");
        CHECK(veditor::format_timecode(tb, 24 * 61 + 12, tc, sizeof(tc)) && kstd::streq(tc, "00:01:01:12"), "timecode: 1m1s12f a 24 qps");
        int64_t f = -1;
        CHECK(veditor::parse_timecode(tb, "00:01:01:12", f) && f == 24 * 61 + 12, "timecode: parse volta ao quadro");
        CHECK(!veditor::parse_timecode(tb, "00:00:00:24", f), "timecode: FF=24 invalido a 24 qps");
        CHECK(!veditor::parse_timecode(tb, "xx", f), "timecode: texto invalido rejeitado");
        CHECK(near_f(static_cast<float>(tb.frames_to_seconds(48)), 2.0f, 0.001f), "timecode: 48 quadros = 2 s a 24 qps");
        veditor::Timebase ntsc{30000, 1001};
        CHECK(ntsc.fps_nominal() == 30, "timecode: nominal de 30000/1001 e 30");
    }
    // ---------------------------------------------------------- keyframes / easing
    {
        CHECK(near_f(veditor::apply_ease(veditor::Ease::LINEAR, 0.5f), 0.5f, 1e-6f), "easing: linear(0.5)=0.5");
        CHECK(near_f(veditor::apply_ease(veditor::Ease::SMOOTHSTEP, 0.5f), 0.5f, 1e-6f), "easing: smoothstep(0.5)=0.5");
        CHECK(veditor::apply_ease(veditor::Ease::EASE_IN, 0.5f) < 0.5f, "easing: ease-in(0.5)<0.5");
        CHECK(veditor::apply_ease(veditor::Ease::EASE_OUT, 0.5f) > 0.5f, "easing: ease-out(0.5)>0.5");
        CHECK(near_f(veditor::apply_ease(veditor::Ease::EASE_IN_OUT, 0.5f), 0.5f, 1e-6f), "easing: ease-in-out(0.5)=0.5");
        CHECK(near_f(veditor::apply_ease(veditor::Ease::SMOOTHSTEP, 0.0f), 0.0f, 1e-6f) &&
              near_f(veditor::apply_ease(veditor::Ease::SMOOTHSTEP, 1.0f), 1.0f, 1e-6f), "easing: extremos 0 e 1");
        veditor::KeyTrack kt;
        kt.default_milli = 500;
        CHECK(near_f(kt.eval(10), 0.5f, 1e-6f), "keyframe: vazio devolve o padrao");
        CHECK(kt.set(0, 0) && kt.set(100, 1000, veditor::Ease::LINEAR), "keyframe: inserir dois pontos");
        CHECK(near_f(kt.eval(50), 0.5f, 1e-6f), "keyframe: linear interpola o meio");
        CHECK(near_f(kt.eval(-5), 0.0f, 1e-6f) && near_f(kt.eval(500), 1.0f, 1e-6f), "keyframe: fora do intervalo prende nas pontas");
        CHECK(kt.set(50, 250, veditor::Ease::HOLD), "keyframe: inserir ponto HOLD");
        CHECK(near_f(kt.eval(75), 0.25f, 1e-6f), "keyframe: HOLD mantem o valor ate o proximo");
        CHECK(kt.remove_at(50) && near_f(kt.eval(50), 0.5f, 1e-6f), "keyframe: remover restaura a interpolacao");
        veditor::KeyTrack full;
        bool filled = true;
        for (int i = 0; i < veditor::KeyTrack::MAX_KEYS; ++i) filled = filled && full.set(i * 10, i * 100);
        CHECK(filled && !full.set(10000, 0), "keyframe: capacidade maxima respeitada (32)");
    }
    // ---------------------------------------------------------- transicoes
    {
        CHECK(near_f(veditor::transition_mix(veditor::TransitionKind::DISSOLVE, 5, 10), 0.5f, 1e-6f), "transicao: dissolve no meio = 0.5");
        CHECK(near_f(veditor::transition_mix(veditor::TransitionKind::DISSOLVE, 0, 10), 0.0f, 1e-6f), "transicao: dissolve no inicio = 0");
        CHECK(near_f(veditor::transition_mix(veditor::TransitionKind::CUT, 0, 10), 1.0f, 1e-6f), "transicao: corte salta para 1");
        CHECK(veditor::transition_mix(veditor::TransitionKind::FADE_BLACK, 10, 10) == 1.0f, "transicao: fade no fim = 1");
    }
    // ---------------------------------------------------------- timeline
    {
        veditor::Timeline tl;
        tl.tb = {24, 1};
        tl.width = 1920; tl.height = 1080;
        CHECK(tl.add_track(veditor::TrackKind::VIDEO, "V1") && tl.add_track(veditor::TrackKind::AUDIO, "A1") &&
              tl.add_track(veditor::TrackKind::TEXT, "T1"), "timeline: criar 3 faixas");
        int32_t id1 = 0, id2 = 0, id3 = 0;
        CHECK(tl.add_clip(0, make_clip(0, 0, 0, 48), id1) && id1 == 1, "timeline: adicionar clipe 1 (48 quadros)");
        CHECK(tl.add_clip(0, make_clip(1, 48, 100, 148), id2) && id2 == 2, "timeline: adicionar clipe 2 adjacente");
        CHECK(!tl.add_clip(0, make_clip(2, 24, 0, 24), id3), "timeline: sobreposicao rejeitada");
        CHECK(tl.error != nullptr, "timeline: erro de sobreposicao registrado");
        veditor::Clip audio = make_clip(0, 0, 0, 48);
        audio.kind = veditor::TrackKind::AUDIO;
        CHECK(tl.add_clip(1, audio, id3) && id3 == 3, "timeline: clipe de audio na faixa de audio");
        CHECK(!tl.add_clip(1, make_clip(0, 100, 0, 24), id3), "timeline: video na faixa de audio rejeitado");
        CHECK(tl.duration_frames() == 96, "timeline: duracao = fim do ultimo clipe (96)");
        const veditor::Clip* at = tl.video_at(60, nullptr);
        CHECK(at && at->id == 2, "timeline: video_at(60) e o clipe 2");
        CHECK(tl.video_at(200) == nullptr, "timeline: video_at fora da timeline e nulo");
        // Dividir o clipe 2 no quadro 72 (meio: origem 100+24=124).
        int32_t nid = 0;
        CHECK(tl.split_clip(0, 72, nid) && nid == 4, "timeline: dividir clipe no cursor");
        const veditor::Clip* first = tl.tracks[0].find_id(2);
        const veditor::Clip* second = tl.tracks[0].find_id(4);
        CHECK(first && first->out == 124 && second && second->in == 124 && second->start == 72, "timeline: corte preserva a origem (124)");
        CHECK(!tl.split_clip(0, 48, nid), "timeline: cortar exatamente na borda rejeitado");
        // Aparar a segunda metade: [72,96) -> [80,96).
        CHECK(tl.trim_clip(0, 4, 80, 96), "timeline: aparar borda esquerda");
        second = tl.tracks[0].find_id(4);
        CHECK(second && second->in == 132 && second->len_frames() == 16, "timeline: aparagem move o in (132) e encurta");
        CHECK(!tl.trim_clip(0, 4, 60, 96), "timeline: aparar sobre outro clipe rejeitado");
        // Velocidade: clipe 2x (500) tem metade da duracao na timeline.
        veditor::Clip fast = make_clip(5, 200, 0, 48);
        fast.speed_milli = 500;
        int32_t idf = 0;
        CHECK(tl.add_clip(0, fast, idf) && tl.tracks[0].find_id(idf)->len_frames() == 96, "timeline: 2x dura 96 quadros na timeline p/ 48 de origem");
        CHECK(tl.tracks[0].find_id(idf)->src_frame_at(48) == 24, "timeline: src_frame_at respeita a velocidade");
        // Fade.
        veditor::Clip* fc = tl.tracks[0].find_id_mut(idf);
        fc->fade_in = 10; fc->fade_out = 10;
        CHECK(near_f(fc->fade_factor(0), 0.0f, 1e-6f) && near_f(fc->fade_factor(50), 1.0f, 1e-6f), "timeline: fade-in/out");
        // Ripple delete: remover o clipe 1 (48 quadros) fecha o buraco.
        CHECK(tl.ripple_delete(0, 1), "timeline: ripple delete do clipe 1");
        CHECK(tl.tracks[0].clips[0].start == 0 && tl.tracks[0].clips[0].id == 2, "timeline: ripple moveu o clipe 2 para 0");
        // Marcadores.
        CHECK(tl.add_marker(10, "inicio") && tl.add_marker(50, "meio"), "timeline: marcadores");
        CHECK(tl.next_marker(10) == 50 && tl.prev_marker(50) == 10, "timeline: proximo/anterior marcador");
        CHECK(tl.next_marker(1000) == -1, "timeline: sem proximo marcador");
        CHECK(tl.validate() == nullptr, "timeline: projeto valido apos as edicoes");
        // Faixa travada.
        tl.tracks[0].locked = true;
        CHECK(!tl.add_clip(0, make_clip(9, 500, 0, 24), id3), "timeline: faixa travada rejeita clipe");
        tl.tracks[0].locked = false;
    }
    // ---------------------------------------------------------- historico
    {
        veditor::Timeline tl;
        tl.tb = {24, 1};
        tl.add_track(veditor::TrackKind::VIDEO, "V1");
        veditor::History h;
        int32_t id = 0;
        veditor::Clip c = make_clip(0, 0, 0, 48);
        CHECK(tl.add_clip(0, c, id), "historico: adicionar clipe");
        veditor::EditOp add{veditor::EditOp::Kind::ADD, 0, *tl.tracks[0].find_id(id), {}, 0, 0, 0, false};
        h.record(add);
        CHECK(tl.undo(h) && tl.tracks[0].nclips == 0, "historico: desfazer ADD remove o clipe");
        CHECK(tl.redo(h) && tl.tracks[0].nclips == 1, "historico: refazer ADD recoloca o clipe");
        // MOVE com desfazer.
        veditor::EditOp mv{veditor::EditOp::Kind::MOVE, 0, *tl.tracks[0].find_id(id), {}, 0, 0, 0, false};
        mv.old_start = 0;
        CHECK(tl.move_clip(0, id, 100), "historico: mover clipe para 100");
        mv.clip = *tl.tracks[0].find_id(id);
        h.record(mv);
        CHECK(tl.undo(h) && tl.tracks[0].find_id(id)->start == 0, "historico: desfazer MOVE volta para 0");
        CHECK(tl.redo(h) && tl.tracks[0].find_id(id)->start == 100, "historico: refazer MOVE volta para 100");
        // DELETE com desfazer.
        veditor::EditOp del{veditor::EditOp::Kind::DELETE, 0, *tl.tracks[0].find_id(id), {}, 0, 0, 0, false};
        veditor::Clip removed;
        CHECK(tl.remove_clip(0, id, &removed), "historico: remover clipe");
        h.record(del);
        CHECK(tl.undo(h) && tl.tracks[0].nclips == 1, "historico: desfazer DELETE restaura o clipe");
        CHECK(tl.undo(h) && tl.tracks[0].find_id(id)->start == 0, "historico: segundo desfazer volta o MOVE");
    }
    // ---------------------------------------------------------- serializacao .vedit
    {
        veditor::Timeline tl;
        tl.tb = {25, 1};
        tl.width = 1280; tl.height = 720;
        tl.add_track(veditor::TrackKind::VIDEO, "V1");
        tl.add_track(veditor::TrackKind::AUDIO, "A1");
        int32_t a = 0, b = 0;
        veditor::Clip ca = make_clip(3, 10, 5, 55);
        kstd::strcpy_safe(ca.name, "Abertura cena 1", sizeof(ca.name));
        CHECK(tl.add_clip(0, ca, a), "vedit: clipe com nome com espacos");
        veditor::Clip cb = make_clip(4, 0, 0, 25);
        cb.kind = veditor::TrackKind::AUDIO;
        CHECK(tl.add_clip(1, cb, b), "vedit: clipe de audio");
        CHECK(tl.add_marker(25, "corte"), "vedit: marcador");
        char buf[4096];
        size_t needed = 0;
        CHECK(veditor::serialize(tl, buf, sizeof(buf), needed), "vedit: serializar");
        veditor::Timeline tl2;
        CHECK(veditor::parse(buf, tl2), "vedit: reler o proprio arquivo");
        CHECK(tl2.tb.fps_num == 25 && tl2.width == 1280 && tl2.ntracks == 2, "vedit: cabecalho relido");
        const veditor::Clip* r = tl2.tracks[0].find_id(a);
        CHECK(r && r->src == 3 && r->start == 10 && r->in == 5 && r->out == 55 &&
              kstd::streq(r->name, "Abertura cena 1"), "vedit: clipe relido com nome e origem");
        CHECK(tl2.nmarkers == 1 && tl2.markers[0].frame == 25, "vedit: marcador relido");
        CHECK(tl2.validate() == nullptr, "vedit: projeto relido e valido");
        CHECK(!veditor::parse("nao e um projeto", tl2), "vedit: texto invalido rejeitado");
        // Linha de clipe corrompida (sobreposicao) e ignorada, nao trava.
        char bad[4096];
        kstd::strcpy_safe(bad, buf, sizeof(bad));
        kstd::strcat_safe(bad, "clip 0 99 0 0 10 0 25 1000 0 0 1000 0 -1 0 0 sobreposto\n", sizeof(bad));
        veditor::Timeline tl3;
        CHECK(veditor::parse(bad, tl3) && tl3.tracks[0].nclips == 1, "vedit: clipe sobreposto no arquivo e ignorado");
    }
    // ---------------------------------------------------------- multicam / sync de audio
    {
        // Dois sinais iguais, b atrasado de 37 amostras em relacao a a.
        static int16_t sig_a[2048], sig_b[2048];
        for (int i = 0; i < 2048; ++i) {
            float t = static_cast<float>(i) / 48000.0f;
            float burst = (i > 200 && i < 1200) ? 1.0f : 0.0f;
            float s = 0;
            // Rajada com duas frequencias (evita ambiguidade de periodo).
            s = burst * (0.7f * vmath::sinf_(t * 440.0f * 6.2831853f) + 0.3f * vmath::sinf_(t * 977.0f * 6.2831853f));
            sig_a[i] = static_cast<int16_t>(s * 12000.0f);
            int j = i - 37;
            sig_b[i] = (j >= 0) ? sig_a[j] : 0;
        }
        int32_t lag = 0;
        float corr = 0;
        // Convencao: lag e o deslocamento a aplicar em b para alinhar com
        // a (b[i+lag] ~= a[i]); b atrasado de 37 -> lag = +37.
        CHECK(veditor::audio_sync_offset(sig_a, 2048, sig_b, 2048, 200, lag, corr) && lag == 37,
              "multicam: sync de audio acha o atraso de +37 amostras");
        CHECK(corr > 0.9f, "multicam: correlacao do sinal sincronizado > 0.9");
        // Sinais sem relacao nao sincronizam.
        static int16_t noise[2048];
        for (int i = 0; i < 2048; ++i) noise[i] = static_cast<int16_t>(vmath::noise_at(i, 7, 3, 99) * 12000.0f);
        CHECK(!veditor::audio_sync_offset(sig_a, 2048, noise, 2048, 200, lag, corr), "multicam: ruido sem relacao nao sincroniza");
        veditor::MulticamGroup mc;
        mc.angles[0] = {0, 0, 0, "CAM A"};
        mc.angles[1] = {1, 12, 0, "CAM B"};
        mc.nangles = 2;
        CHECK(mc.timeline_frame(1, 100) == 112, "multicam: angulo 1 deslocado pelo offset de timecode");
        CHECK(mc.set_active(1) && mc.active == 1, "multicam: troca de angulo");
        CHECK(!mc.set_active(5), "multicam: angulo inexistente rejeitado");
    }
    // ---------------------------------------------------------- cor: LUT / curvas / rodas
    {
        vcolor::Lut3D lut;
        lut.build_identity();
        vcolor::Rgb c{0.25f, 0.5f, 0.75f};
        vcolor::Rgb g = lut.sample(c);
        CHECK(near_f(g.r, 0.25f, 0.002f) && near_f(g.g, 0.5f, 0.002f) && near_f(g.b, 0.75f, 0.002f), "cor: LUT identidade nao muda o pixel");
        vcolor::Lut3D teal;
        teal.build(vcolor::lut_fn_teal_orange);
        vcolor::Rgb shadow{0.1f, 0.1f, 0.1f};
        vcolor::Rgb sh = teal.sample(shadow);
        CHECK(sh.b > sh.r, "cor: teal-orange empurra as sombras para o azul");
        vcolor::Rgb hi{0.9f, 0.9f, 0.9f};
        vcolor::Rgb hg = teal.sample(hi);
        CHECK(hg.r > hg.b, "cor: teal-orange empurra os realces para o laranja");
        vcolor::Lut3D noir;
        noir.build(vcolor::lut_fn_noir);
        vcolor::Rgb ng = noir.sample(vcolor::Rgb{0.8f, 0.2f, 0.2f});
        CHECK(near_f(ng.r, ng.g, 0.01f) && near_f(ng.g, ng.b, 0.01f), "cor: noir devolve cinza (r=g=b)");
        // Curva identidade e curva S.
        vcolor::Curve cv;
        cv.set_identity();
        CHECK(near_f(cv.eval(0.37f), 0.37f, 0.01f), "cor: curva identidade");
        float xs[3] = {0, 0.5f, 1}, ys[3] = {0, 0.6f, 1};
        CHECK(cv.set_points(xs, ys, 3), "cor: curva de 3 pontos");
        CHECK(cv.eval(0.5f) > 0.5f && cv.eval(0.5f) < 0.65f, "cor: curva S levanta os meios-tons");
        CHECK(cv.eval(0.0f) == 0.0f && cv.eval(1.0f) == 1.0f, "cor: curva preserva preto e branco");
        // Rodas: lift levanta o preto, gain escala, gamma escurece os meios.
        vcolor::Wheels w;
        w.lift[0] = w.lift[1] = w.lift[2] = 0.2f;
        vcolor::Rgb black = vcolor::apply_wheels(vcolor::Rgb{0, 0, 0}, w);
        CHECK(black.r > 0.15f && black.r < 0.25f, "cor: lift levanta o preto (~0.2)");
        vcolor::Wheels wg;
        wg.gain[0] = wg.gain[1] = wg.gain[2] = 1.0f;  // x2
        vcolor::Rgb mid = vcolor::apply_wheels(vcolor::Rgb{0.25f, 0.25f, 0.25f}, wg);
        CHECK(near_f(mid.r, 0.5f, 0.02f), "cor: gain x2 dobra o meio-tom");
        // Balanco de branco: temperatura positiva aquece.
        vcolor::Rgb wb = vcolor::apply_white_balance(vcolor::Rgb{0.5f, 0.5f, 0.5f}, 100, 0);
        CHECK(wb.r > 0.5f && wb.b < 0.5f, "cor: temperatura positiva aquece (R sobe, B desce)");
        // Grao deterministico e limitado.
        float g1 = vcolor::grain_value(10, 20, 5, 42);
        float g2 = vcolor::grain_value(10, 20, 5, 42);
        float g3 = vcolor::grain_value(10, 20, 6, 42);
        CHECK(g1 == g2, "cor: grao deterministico (mesma semente, mesmo valor)");
        CHECK(g1 != g3, "cor: grao muda de quadro");
        CHECK(g1 >= -1.0f && g1 <= 1.0f, "cor: grao dentro de [-1,1]");
        vcolor::Rgb grained = vcolor::apply_grain(vcolor::Rgb{0.5f, 0.5f, 0.5f}, 3, 4, 1, 7, 1.0f);
        CHECK(grained.r >= 0.4f && grained.r <= 0.6f, "cor: grao com quantidade 1 move o meio-tom no maximo ~0.09");
        // Grade completa nao estoura o intervalo.
        vcolor::GradeParams gp = vcolor::preset_warm_film();
        gp.lut = &teal;
        gp.lut_amount = 0.5f;
        vcolor::Rgb out = vcolor::apply_grade(vcolor::Rgb{0.2f, 0.4f, 0.6f}, gp, 0, 0, 0);
        CHECK(out.r >= 0 && out.r <= 1 && out.g >= 0 && out.g <= 1 && out.b >= 0 && out.b <= 1, "cor: grade completa dentro de [0,1]");
        // Estatisticas do quadro.
        static uint32_t frame[16];
        for (int i = 0; i < 16; ++i) frame[i] = 0xFF808080u;
        frame[0] = 0xFFFFFFFFu;
        frame[1] = 0xFF000000u;
        vcolor::FrameStats st = vcolor::frame_stats(frame, 4, 4);
        CHECK(st.clipped_hi == 1 && st.clipped_lo == 1, "cor: contagem de estouro (1 branco, 1 preto)");
        CHECK(st.avg_luma > 120 && st.avg_luma < 135, "cor: luminancia media ~128");
        // Bloom: quadro todo preto nao muda; realce isolado espalha.
        static uint32_t bloom[64];
        for (int i = 0; i < 64; ++i) bloom[i] = 0xFF000000u;
        static float scratch[64 * 3];
        CHECK(vcolor::apply_bloom(bloom, 8, 8, 0.7f, 1.0f, 0.0f, scratch, 64 * 3), "cor: bloom no preto nao falha");
        CHECK(bloom[0] == 0xFF000000u, "cor: bloom nao cria luz onde nao ha");
        bloom[27] = 0xFFFFFFFFu;
        CHECK(vcolor::apply_bloom(bloom, 8, 8, 0.7f, 1.0f, 0.0f, scratch, 64 * 3), "cor: bloom no realce nao falha");
        CHECK(bloom[27] == 0xFFFFFFFFu, "cor: bloom preserva o pixel mais claro");
        uint32_t before = bloom[26];
        CHECK(vcolor::apply_bloom(bloom, 8, 8, 0.7f, 1.0f, 0.5f, scratch, 64 * 3), "cor: bloom com halation nao falha");
        (void)before;
        CHECK(!vcolor::apply_bloom(bloom, 8, 8, 0.7f, 1.0f, 0.0f, scratch, 10), "cor: bloom com scratch pequeno falha com seguranca");
    }
    // ---------------------------------------------------------- fx: blends / transform / key / estabilizacao
    {
        auto px = [](uint32_t r, uint32_t g, uint32_t b) {
            return 0xFF000000u | (r << 16) | (g << 8) | b;
        };
        uint32_t m = vfx::blend_pixel(px(128, 128, 128), px(128, 128, 128), vfx::Blend::MULTIPLY, 1000);
        CHECK(((m >> 16) & 0xFF) >= 62 && ((m >> 16) & 0xFF) <= 66, "fx: multiply 0.5*0.5 ~= 0.25 (64)");
        uint32_t s = vfx::blend_pixel(px(128, 128, 128), px(128, 128, 128), vfx::Blend::SCREEN, 1000);
        CHECK(((s >> 16) & 0xFF) >= 190 && ((s >> 16) & 0xFF) <= 192, "fx: screen 0.5/0.5 ~= 0.75 (191)");
        uint32_t o = vfx::blend_pixel(px(200, 200, 200), px(100, 100, 100), vfx::Blend::OVERLAY, 1000);
        CHECK(((o >> 16) & 0xFF) > 150, "fx: overlay com base clara clareia");
        uint32_t n = vfx::blend_pixel(px(10, 20, 30), px(200, 210, 220), vfx::Blend::NORMAL, 0);
        CHECK(n == px(10, 20, 30), "fx: opacidade 0 mantem a base");
        uint32_t half = vfx::blend_pixel(px(0, 0, 0), px(255, 255, 255), vfx::Blend::NORMAL, 500);
        CHECK(((half >> 16) & 0xFF) >= 126 && ((half >> 16) & 0xFF) <= 129, "fx: normal a 50% = meio cinza");
        // Transformacao identidade copia; escala 2x amplia o centro.
        static uint32_t src[16], dst[16];
        for (int i = 0; i < 16; ++i) src[i] = px(static_cast<uint32_t>(i * 16), 0, 0);
        for (int i = 0; i < 16; ++i) dst[i] = 0xFF000000u;
        vfx::TransformValue id;
        CHECK(vfx::transform_blit(src, 4, 4, dst, 4, 4, id, 1000), "fx: blit identidade");
        CHECK(dst[5] == src[5], "fx: blit identidade copia o pixel");
        for (int i = 0; i < 16; ++i) dst[i] = 0xFF000000u;
        vfx::TransformValue zoom;
        zoom.scale = 2.0f;
        CHECK(vfx::transform_blit(src, 4, 4, dst, 4, 4, zoom, 1000), "fx: blit com zoom 2x");
        CHECK(dst[5] != 0xFF000000u, "fx: zoom preenche o centro");
        // Keyframes de transformacao.
        vfx::Transform tr;
        CHECK(tr.x.set(0, 0) && tr.x.set(24, 24000), "fx: keyframe de posicao X");
        CHECK(near_f(tr.eval(12).x, 12.0f, 0.01f), "fx: posicao interpola (12 qps = meio)");
        CHECK(near_f(tr.eval(0).scale, 1.0f, 1e-6f), "fx: escala padrao 1.0 sem keyframes");
        // Chroma key: verde some, vermelho fica.
        vfx::ChromaKey ck;
        CHECK(near_f(vfx::key_alpha(vcolor::Rgb{0, 1, 0}, ck), 0.0f, 0.01f), "fx: verde puro e fundo (alfa 0)");
        CHECK(near_f(vfx::key_alpha(vcolor::Rgb{1, 0, 0}, ck), 1.0f, 0.01f), "fx: vermelho e assunto (alfa 1)");
        float mid_a = vfx::key_alpha(vcolor::Rgb{0.2f, 0.8f, 0.2f}, ck);
        CHECK(mid_a > 0.0f && mid_a < 1.0f, "fx: verde parcial tem alfa intermediario (borda suave)");
        vcolor::Rgb spill = vfx::spill_suppress(vcolor::Rgb{0.4f, 0.9f, 0.4f}, ck, 0.0f);
        CHECK(spill.g < 0.9f, "fx: spill suppression reduz o verde vazado");
        // Estabilizacao: padrao deslocado de (+3, +1) e recuperado.
        // Quadro 64x48: a grade de blocos 8x8 precisa de margem para o
        // deslocamento maximo (o estimador recusa quadros pequenos demais).
        static uint32_t prev[64 * 48], cur[64 * 48];
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) {
                uint32_t v = static_cast<uint32_t>(((x * 37 + y * 91) % 200) + 20);
                prev[static_cast<size_t>(y) * 64 + static_cast<size_t>(x)] = 0xFF000000u | (v << 16) | (v << 8) | v;
            }
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) {
                int sx = x - 3, sy = y - 1;
                uint32_t v = 0;
                if (sx >= 0 && sy >= 0) v = prev[static_cast<size_t>(sy) * 64 + static_cast<size_t>(sx)] & 0xFF;
                cur[static_cast<size_t>(y) * 64 + static_cast<size_t>(x)] = 0xFF000000u | (v << 16) | (v << 8) | v;
            }
        int32_t dx = 0, dy = 0;
        float conf = 0;
        CHECK(vfx::estimate_shift(prev, cur, 64, 48, 5, dx, dy, conf), "fx: estabilizacao estima o deslocamento");
        CHECK(dx == 3 && dy == 1, "fx: deslocamento (+3,+1) recuperado");
        CHECK(conf > 0.5f, "fx: confianca alta no padrao texturizado");
        // Quadro liso nao tem o que casar.
        static uint32_t flat[64 * 48];
        for (int i = 0; i < 64 * 48; ++i) flat[i] = 0xFF808080u;
        CHECK(vfx::estimate_shift(flat, flat, 64, 48, 5, dx, dy, conf) && conf == 0.0f, "fx: quadro liso tem confianca zero");
        // Quadro pequeno demais e recusado com seguranca.
        static uint32_t tiny[16 * 16];
        CHECK(!vfx::estimate_shift(tiny, tiny, 16, 16, 5, dx, dy, conf), "fx: quadro 16x16 recusado (sem grade valida)");
        // Suavizacao de trajetoria.
        int32_t ix[5] = {0, 10, 0, 10, 0}, iy[5] = {0, 0, 0, 0, 0}, ox[5] = {}, oy[5] = {};
        vfx::smooth_path(ix, iy, 5, 3, ox, oy);
        CHECK(ox[2] == 6, "fx: media movel suaviza o tremor ((10+0+10)/3 = 6 no meio)");
        // Titulos.
        char lines[4][64];
        int nl = vfx::title_wrap("Ola mundo do video", 8, lines, 4);
        CHECK(nl == 3, "fx: quebra de titulo em 3 linhas com 8 caracteres");
        CHECK(kstd::streq(lines[0], "Ola") && kstd::streq(lines[1], "mundo") && kstd::streq(lines[2], "do video"), "fx: quebra respeita palavras");
        vfx::TitleStyle ts;
        vfx::TitleBox tb = vfx::title_box(1920, 1080, ts, lines, nl);
        CHECK(tb.w > 0 && tb.h > 0 && tb.x >= 0 && tb.y >= 0, "fx: caixa do titulo dentro do quadro");
        CHECK(near_f(vfx::title_fade(0, 48, 12, 12), 0.0f, 1e-6f), "fx: titulo comeca invisivel (fade-in)");
        CHECK(near_f(vfx::title_fade(24, 48, 12, 12), 1.0f, 1e-6f), "fx: titulo visivel no meio");
        CHECK(near_f(vfx::title_fade(48, 48, 12, 12), 0.0f, 1e-6f), "fx: titulo some no fim");
    }
    // ---------------------------------------------------------- render
    {
        const char* reason = nullptr;
        CHECK(vrender::preset_supported(vrender::preset_1080p(), reason), "render: preset 1080p suportado");
        CHECK(!vrender::preset_supported(vrender::preset_4k_request(), reason) && reason != nullptr, "render: 4K recusado com motivo");
        vrender::ExportPreset odd = vrender::preset_720p();
        odd.width = 1279;
        CHECK(!vrender::preset_supported(odd, reason), "render: largura impar recusada (macrobloco)");
        int64_t est = vrender::estimate_output_bytes(vrender::preset_720p(), 10.0, true);
        CHECK(est > 4000000 && est < 8000000, "render: estimativa de 10 s em 720p entre 4 e 8 MB");
        vrender::RenderJob job;
        job.preset = vrender::preset_480p();
        job.total_frames = 24;
        job.measured_fps = 12.0;
        job.state = vrender::JobState::RUNNING;
        CHECK(near_f(static_cast<float>(job.progress()), 0.0f, 1e-6f), "render: progresso inicial 0");
        CHECK(near_f(static_cast<float>(job.eta_seconds()), 2.0f, 0.01f), "render: ETA 24 quadros a 12 qps = 2 s");
        CHECK(near_f(static_cast<float>(job.progress()), 0.0f, 1e-6f), "render: progresso ainda 0 antes de renderizar");
        // Execucao completa com frames sinteticos.
        static uint32_t scratch[854 * 480 / 16];  // quadro pequeno de teste: usa-se 64x36 abaixo
        static uint32_t small[64 * 36];
        (void)scratch;
        TestFrameCtx ctx;
        vrender::RenderJob j2;
        j2.preset = vrender::preset_360p();
        j2.preset.width = 64; j2.preset.height = 36;
        j2.total_frames = 10;
        ctx.job = &j2;
        CHECK(vrender::run_job(j2, test_frame_fn, &ctx, small) && j2.state == vrender::JobState::DONE &&
              j2.done_frames == 10 && ctx.calls == 10, "render: 10 quadros sinteticos renderizados");
        CHECK(near_f(static_cast<float>(j2.progress()), 1.0f, 1e-6f), "render: progresso final 1.0");
        // Cancelamento cooperativo no quadro 4.
        TestFrameCtx ctx2;
        vrender::RenderJob j3;
        j3.preset = vrender::preset_360p();
        j3.preset.width = 64; j3.preset.height = 36;
        j3.total_frames = 10;
        ctx2.job = &j3;
        ctx2.cancel_at = 4;
        // Cancelamento cooperativo: o pedido chega na 4a chamada, apos 4
        // quadros concluidos; o loop para antes do 5o quadro.
        CHECK(!vrender::run_job(j3, test_frame_fn, &ctx2, small) && j3.state == vrender::JobState::CANCELLED &&
              j3.done_frames == 4, "render: cancelamento para o trabalho (4 quadros feitos)");
        // Falha do produtor de quadros.
        TestFrameCtx ctx3;
        vrender::RenderJob j4;
        j4.preset = vrender::preset_360p();
        j4.preset.width = 64; j4.preset.height = 36;
        j4.total_frames = 10;
        ctx3.fail_at = 2;
        CHECK(!vrender::run_job(j4, test_frame_fn, &ctx3, small) && j4.state == vrender::JobState::FAILED, "render: falha do produtor marca FAILED");
        // Fila.
        vrender::RenderQueue q;
        vrender::RenderJob qj;
        qj.preset = vrender::preset_720p();
        qj.total_frames = 48;
        CHECK(q.add(qj) && q.next_queued() != nullptr, "render: fila aceita trabalho 720p");
        vrender::RenderJob bad;
        bad.preset = vrender::preset_4k_request();
        bad.total_frames = 48;
        CHECK(!q.add(bad), "render: fila rejeita trabalho 4K");
        // 3D basico: sem rotacao, os cantos sao o quadro; com rotacao Y, comprime em X.
        vrender::Card3D card;
        vrender::ProjectedCard pc = vrender::project_card(200, 100, card);
        CHECK(!pc.any_behind && near_f(pc.x[0], -100.0f, 0.5f) && near_f(pc.x[1], 100.0f, 0.5f), "render3d: cartao sem rotacao tem os cantos do quadro");
        vrender::Card3D rot;
        rot.rot_y_deg = 45;
        vrender::ProjectedCard pr = vrender::project_card(200, 100, rot);
        CHECK(!pr.any_behind && pr.x[1] < 100.0f && pr.x[1] > 50.0f, "render3d: rotacao Y 45 comprime a largura");
        vrender::Affine2D af = vrender::card_affine_approx(200, 100, pc);
        CHECK(near_f(af.a, 1.0f, 0.01f) && near_f(af.d, 1.0f, 0.01f), "render3d: afim do cartao reto e identidade");
        vrender::Card3D behind;
        behind.pos_z = -1199.0f;  // quase na camera (focal 1200)
        vrender::ProjectedCard pb = vrender::project_card(200, 100, behind);
        CHECK(pb.any_behind, "render3d: cartao atras da camera e sinalizado");
    }
    // ---------------------------------------------------------- app (layout / atalhos / acoes)
    {
        veditor_app::Layout l = veditor_app::compute_layout(1280, 800);
        CHECK(!l.preview.empty() && !l.timeline.empty() && !l.library.empty() && !l.inspector.empty(), "app: layout 1280x800 tem todos os paineis");
        CHECK(l.preview.y == 36 && l.timeline.y > l.preview.y, "app: timeline abaixo do preview");
        CHECK(l.library.x == 0 && l.inspector.x > l.preview.x, "app: biblioteca a esquerda, inspetor a direita");
        veditor_app::Layout small = veditor_app::compute_layout(600, 400);
        CHECK(small.library.empty() && !small.preview.empty() && !small.timeline.empty(), "app: janela estreita esconde os laterais");
        CHECK(veditor_app::shortcut_action(32, false, false, false) == veditor_app::Action::PLAY_PAUSE, "app: espaco = reproduzir/pausar");
        CHECK(veditor_app::shortcut_action('s', false, false, false) == veditor_app::Action::SPLIT, "app: S = dividir");
        CHECK(veditor_app::shortcut_action('z', true, false, false) == veditor_app::Action::UNDO, "app: Ctrl+Z = desfazer");
        CHECK(veditor_app::shortcut_action('z', true, true, false) == veditor_app::Action::REDO, "app: Ctrl+Shift+Z = refazer");
        CHECK(veditor_app::shortcut_action('q', false, false, false) == veditor_app::Action::NONE, "app: tecla sem acao = NONE");
        CHECK(veditor_app::shortcut_action('1', true, false, false) == veditor_app::Action::NONE, "app: Ctrl+1 nao e atalho de multicam");
        veditor_app::State st;
        veditor_app::default_project(st);
        CHECK(st.tl.ntracks == 5 && st.tl.width == 1920, "app: projeto padrao tem 5 faixas, 1920x1080");
        CHECK(veditor_app::apply_action(st, veditor_app::Action::PLAY_PAUSE) && st.play == veditor_app::PlayState::PLAYING, "app: play/pausa alterna");
        CHECK(veditor_app::apply_action(st, veditor_app::Action::MARK_IN) && st.mark_in == 0, "app: marcar entrada no playhead");
        st.playhead = 48;
        CHECK(veditor_app::apply_action(st, veditor_app::Action::ADD_MARKER) && st.tl.nmarkers == 1, "app: adicionar marcador pelo atalho");
        CHECK(!veditor_app::apply_action(st, veditor_app::Action::SPLIT), "app: dividir sem clipe falha com erro");
        CHECK(st.error != nullptr, "app: erro de divisao registrado no estado");
        CHECK(veditor_app::open_file_action("vedit") != nullptr && veditor_app::open_file_action("mp4") != nullptr &&
              veditor_app::open_file_action("txt") == nullptr, "app: acoes de abertura por extensao");
        CHECK(veditor_app::queue_job(st, vrender::preset_720p(), 48, "Teste") && st.queue.njobs == 1, "app: enfileirar exportacao");
        CHECK(!veditor_app::queue_job(st, vrender::preset_4k_request(), 48, "4K"), "app: exportacao 4K recusada na fila");
    }
    printf("-- editor de video high-end (timeline, multicam, cor, fx, render, app) OK\n");
}
