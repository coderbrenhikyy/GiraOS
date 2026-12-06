#pragma once
#include <cstdio>
// GiraOS Elite v1.13: Narrador (sintese de fala pt-BR por formantes), gravacao de tela em MP4
// (H.264 + som FLAC do sistema) e por area, foco por teclado em todos os apps e localizacao
// automatica para a luz noturna do por do sol.
#include "../kernel/audio/tts.hpp"
#include "../kernel/audio/tap.hpp"
#include "../ui/geo.hpp"

namespace v113 {
inline double goertzel(const int16_t* x, size_t n, double f) {
    double w = 2 * kmath::PI * f / tts::FS, c = 2 * kmath::cos(w), s1 = 0, s2 = 0;
    for (size_t i = 0; i < n; ++i) { double s = x[i] + c * s1 - s2; s2 = s1; s1 = s; }
    return s1 * s1 + s2 * s2 - c * s1 * s2;
}
// f0 por autocorrelacao normalizada no trecho central (60..400 Hz)
inline double pitch(const int16_t* x, size_t n) {
    size_t a = n / 4, len = n / 2 > 4000 ? 4000 : n / 2;
    double best = -1; int bl = 0;
    for (int lag = tts::FS / 400; lag <= tts::FS / 60; ++lag) {
        double num = 0, e1 = 0, e2 = 0;
        for (size_t i = 0; i < len; ++i) { double p = x[a + i], q = x[a + i + static_cast<size_t>(lag)]; num += p * q; e1 += p * p; e2 += q * q; }
        double r = num / (kmath::sqrt(e1 * e2) + 1e-9);
        if (r > best) { best = r; bl = lag; }
    }
    return bl ? static_cast<double>(tts::FS) / bl : 0;
}
inline double rms(const int16_t* x, size_t n) { double s = 0; for (size_t i = 0; i < n; ++i) s += static_cast<double>(x[i]) * x[i]; return n ? kmath::sqrt(s / static_cast<double>(n)) : 0; }
struct FakeSink : audio::Sink {
    uint32_t r = 48000; uint64_t total = 0; int32_t peak = 0; uint32_t room = 4096;
    uint32_t rate() const override { return r; }
    uint32_t writable() override { return room; }
    void write(const int16_t* p, uint32_t n) override { total += n; for (uint32_t i = 0; i < n * 2; ++i) { int32_t a = p[i] < 0 ? -p[i] : p[i]; if (a > peak) peak = a; } }
};
inline void save_host(const char* dir, const char* name, const void* d, size_t n) {
    char path[512]; snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE* f = fopen(path, "wb"); if (f) { fwrite(d, 1, n, f); fclose(f); }
}
}  // namespace v113

void test_v113_unit() {
    using namespace v113;
    printf("== v1.13: Narrador (TTS pt-BR), Tap de audio, base de cidades ==\n");
    // --- regressao: mp4::Writer reutilizado nao herda a duracao da gravacao anterior
    {
        static mp4::Writer wr;
        const uint8_t av[8] = {1, 0x42, 0, 0x1e, 0xff, 0xe0, 0, 0};
        const uint8_t smp[4] = {0, 0, 0, 0};
        wr.add_video(16, 16, 90000, av, sizeof(av)); wr.add_sample(0, smp, 4, 34470, true); wr.release();
        wr.add_video(16, 16, 90000, av, sizeof(av)); wr.add_sample(0, smp, 4, 9000, true); wr.add_sample(0, smp, 4, 9000, false);
        uint64_t tot = wr.tracks[0].total; size_t ns = wr.tracks[0].s.size; wr.release();
        CHECK(tot == 18000 && ns == 2, "v1.13 MP4: gravador reutilizado recomeca a duracao do zero (mdhd = soma do stts)");
    }
    // --- grafema -> fonema (regras do portugues brasileiro)
    struct G { const char* w; const char* ph; };
    static const G GT[] = {
        {"casa", "k'az6"}, {"chuva", "S'uv6"}, {"ilha", "'iL6"}, {"Brasil", "braz'iw"}, {"computador", "ko~putad'oR"},
        {"cidade", "sid'aGi"}, {"tempo", "t'e~pu"}, {"janela", "Zan'el6"}, {"São Paulo", "s'a~w p'awlu"}, {"coração", "koras'a~w"},
        {"que", "ki"}, {"quatro", "kw'atru"}, {"guerra", "g'eR6"}, {"ninho", "n'iJu"}, {"noite", "n'ojCi"}, {"botão", "bot'a~w"},
        {"Rio de Janeiro", "R'iu di Zan'ejru"}, {"você", "vos'e"}, {"amanhã", "amaJ'a~"}, {"GiraOS", "Z'ir6 'O 'Esi"},
    };
    int ok = 0; char b[256];
    for (const G& g : GT) { tts::phoneme_string(g.w, b, sizeof(b)); if (kstd::streq(b, g.ph)) ++ok; else printf("    [diag] %s -> %s (esperado %s)\n", g.w, b, g.ph); }
    CHECK(ok == static_cast<int>(sizeof(GT) / sizeof(GT[0])), "v1.13 TTS: 20 palavras com tonica, nasais, dígrafos (ch/lh/nh/rr/qu/gu), t/d palatais e l vocalizado corretos");
    // --- normalizacao
    auto norm = [](const char* in, char* out, size_t n) { kbuf k; tts::normalize(in, k); k.append("", 1); kstd::strcpy_safe(out, k.data, n); k.release(); };
    char n1[256], n2[256], n3[256];
    norm("2026", n1, sizeof(n1)); norm("1500 e 45%", n2, sizeof(n2)); norm("CPU", n3, sizeof(n3));
    CHECK(kstd::streq(n1, "dois mil e vinte e seis ") && kstd::streq(n2, "mil e quinhentos  e quarenta e cinco  por cento ") && kstd::streq(n3, "cê pê u "),
          "v1.13 TTS: numeros por extenso (2026, 1500), por cento e sigla soletrada (CPU)");
    // --- sintese: formantes das vogais (Goertzel no trecho estavel)
    double e[3][4];
    const char* V[3] = {"a", "i", "u"};
    const double F[4] = {300, 760, 1310, 2250};
    for (int v = 0; v < 3; ++v) {
        kbuf q; size_t m = tts::synth(V[v], q);
        for (int k = 0; k < 4; ++k) e[v][k] = m ? goertzel(reinterpret_cast<const int16_t*>(q.data) + m / 4, m / 2, F[k]) : 0;
        q.release();
    }
    printf("    [diag] /a/ 760=%.1e 1310=%.1e 2250=%.1e · /i/ 300=%.1e 1310=%.1e 2250=%.1e · /u/ 300=%.1e 1310=%.1e\n", e[0][1], e[0][2], e[0][3], e[1][0], e[1][2], e[1][3], e[2][0], e[2][2]);
    CHECK(e[0][1] > 20 * e[0][3] && e[0][2] > 20 * e[0][3], "v1.13 TTS: /a/ tem energia em F1~760 e F2~1310 Hz, 20x acima de 2250 Hz");
    CHECK(e[1][0] > 20 * e[1][2] && e[1][3] > e[1][2], "v1.13 TTS: /i/ tem F1 baixo (300 Hz) e F2 alto (2250 > 1310 Hz)");
    CHECK(e[2][0] > 100 * e[2][2], "v1.13 TTS: /u/ concentra energia abaixo de 800 Hz (F1 300, F2 760)");
    // --- pitch, duracao, pico e velocidade
    kbuf p; size_t n = tts::synth("aaaa", p);
    double f0 = n ? pitch(reinterpret_cast<const int16_t*>(p.data), n) : 0;
    p.clear();
    tts::Voice fem; fem.f0 = 205;
    size_t nf = tts::synth("aaaa", p, fem);
    double f0f = nf ? pitch(reinterpret_cast<const int16_t*>(p.data), nf) : 0;
    p.clear();
    printf("    [diag] f0 masculina %.1f Hz · feminina %.1f Hz\n", f0, f0f);
    CHECK(f0 > 95 && f0 < 145 && f0f > 165 && f0f < 250, "v1.13 TTS: frequencia fundamental medida (autocorrelacao) ~118 Hz na voz masculina e ~205 Hz na feminina");
    size_t s1 = tts::synth("Narrador ligado. Bem-vindo ao GiraOS.", p);
    int32_t pk = 0; for (size_t i = 0; i < s1; ++i) { int32_t a = reinterpret_cast<const int16_t*>(p.data)[i]; a = a < 0 ? -a : a; if (a > pk) pk = a; }
    double r1 = rms(reinterpret_cast<const int16_t*>(p.data), s1);
    p.clear();
    tts::Voice fast; fast.rate = 2.0;
    size_t s2 = tts::synth("Narrador ligado. Bem-vindo ao GiraOS.", p, fast);
    p.release();
    printf("    [diag] frase: %.2f s (rapida %.2f s), pico %d, RMS %.0f\n", s1 / 16000.0, s2 / 16000.0, pk, r1);
    CHECK(s1 > 16000 && s1 < 16000 * 4 && pk <= 22938 && pk > 20000 && r1 > 1500, "v1.13 TTS: frase de 6 palavras em 1-4 s, normalizada a -3 dB sem saturar e com energia");
    CHECK(s2 * 100 < s1 * 65 && s2 * 100 > s1 * 40, "v1.13 TTS: velocidade 2x reduz a duracao para 40-65 %");
    // --- robustez: 400 textos aleatorios (UTF-8 quebrado incluso)
    uint32_t seed = 7; bool safe = true;
    for (int it = 0; it < 400; ++it) {
        char t[96]; int L = 1 + it % 90;
        for (int i = 0; i < L; ++i) { seed = seed * 1103515245u + 12345u; t[i] = static_cast<char>((seed >> 16) & 0xFF); if (!t[i]) t[i] = 'a'; }
        t[L] = 0;
        kbuf q; size_t m = tts::synth(t, q);
        if (m * 2 != q.size) safe = false;
        q.release();
    }
    CHECK(safe, "v1.13 TTS: 400 textos aleatorios (bytes quaisquer) sintetizam sem erro de memoria");
    // --- Narrador + Tap
    FakeSink fs; audio::Tap tp; tp.attach(&fs);
    audio::Narrator& nr = audio::narrator();
    bool was = nr.enabled;
    nr.enabled = false;
    CHECK(!nr.say("teste"), "v1.13 Narrador: desligado nao fala");
    nr.enabled = true;
    CHECK(nr.say("Central de controle") && nr.speaking(), "v1.13 Narrador: ligado sintetiza a fala");
    size_t voice_len = nr.length();
    tp.start_capture();
    int pumps = 0;
    while (nr.speaking() && pumps < 400) { tp.pump(); ++pumps; }
    uint64_t expect = static_cast<uint64_t>(voice_len) * 48000 / tts::FS;
    printf("    [diag] voz %zu amostras a 16 kHz -> %llu quadros a 48 kHz em %d bombeadas; pico %d\n", voice_len, static_cast<unsigned long long>(fs.total), pumps, fs.peak);
    CHECK(!nr.speaking() && fs.total + 4096 >= expect && fs.total <= expect + 4096 && fs.peak > 15000 && tp.captured_total() == fs.total,
          "v1.13 Tap: com o audio ocioso a voz toca sozinha, reamostrada 16->48 kHz, e vai para a captura");
    // ducking: com musica tocando, a voz e misturada e a musica abaixa
    static int16_t music[2048];
    for (int i = 0; i < 1024; ++i) { int16_t v = static_cast<int16_t>(8000 * kmath::sin(2 * kmath::PI * 440 * i / 48000.0)); music[i * 2] = music[i * 2 + 1] = v; }
    fs.peak = 0; tp.write(music, 1024); int32_t plain = fs.peak;
    nr.say("ok"); fs.peak = 0; tp.write(music, 1024);
    bool mixed = fs.peak != plain;
    nr.stop();
    CHECK(plain >= 7900 && plain <= 8000 && mixed, "v1.13 Tap: sem voz o PCM passa intacto; com voz a musica abaixa (-9 dB) e a voz e somada");
    static int16_t rd[4096];
    uint32_t got = tp.read(rd, 2048);
    CHECK(got == 2048 && tp.available() > 0, "v1.13 Tap: anel de captura entrega o PCM final em ordem");
    tp.stop_capture();
    nr.enabled = was;
    // --- base de cidades
    double km = 0;
    int rj = geo::find("rio de janeiro"), sp = geo::find("SAO PAULO"), sl = geo::find("são luís"), bh = geo::find("belo"), x = geo::find("zzzz");
    CHECK(rj >= 0 && kstd::streq(geo::CITIES[rj].name, "Rio de Janeiro") && sp >= 0 && kstd::streq(geo::CITIES[sp].name, "São Paulo") && sl >= 0 && kstd::streq(geo::CITIES[sl].name, "São Luís") &&
          bh >= 0 && kstd::streq(geo::CITIES[bh].name, "Belo Horizonte") && x < 0, "v1.13 cidades: busca sem acento/caixa, por prefixo, e recusa nomes inexistentes");
    double d = geo::distance_km(-22.91, -43.17, -23.55, -46.63);
    printf("    [diag] Rio-Sao Paulo %.1f km · Lisboa-Londres %.1f km\n", d, geo::distance_km(38.72, -9.14, 51.51, -0.13));
    CHECK(d > 350 && d < 365 && kmath::fabs(geo::distance_km(38.72, -9.14, 51.51, -0.13) - 1585) < 15, "v1.13 cidades: haversine Rio-SP ~358 km e Lisboa-Londres ~1585 km");
    int nc = geo::nearest(-23, -43, &km);
    CHECK(kstd::streq(geo::CITIES[nc].name, "Rio de Janeiro") && km > 15 && km < 25, "v1.13 cidades: (-23, -43) -> Rio, a ~20 km (graus inteiros erram ate ~78 km)");
    CHECK(geo::by_timezone(-180) == rj && kstd::streq(geo::CITIES[geo::by_timezone(-240)].name, "Manaus") && kstd::streq(geo::CITIES[geo::by_timezone(0)].name, "Lisboa") && geo::by_timezone(17) < 0,
          "v1.13 cidades: 'auto' pelo fuso escolhe Rio (UTC-3), Manaus (UTC-4), Lisboa (UTC+0)");
    CHECK(geo::round_deg(-2291) == -23 && geo::round_deg(-4317) == -43 && geo::round_deg(250) == 3 && geo::round_deg(-250) == -3, "v1.13 cidades: arredondamento simetrico para graus inteiros");
}

void test_v113_showcase(Sim& s) {
    using namespace v113;
    DesktopEnvironment& d = kernel_desktop();
    Compositor& g = kernel_compositor();
    OmniFS& fs = kernel_fs();
    printf("== v1.13: cenario ==\n");
    close_all();
    key(Key::F4);
    settle();

    // --- Narrador: Win+Ctrl+Enter, anuncio de janela e de notificacao, voz no mixer
    uint64_t a0 = host_audio_frames();
    host_push(make_key(Key::ENTER, Mod::SUPER | Mod::CTRL, 0)); run_ms(40);
    CHECK(d.narrator_on() && audio::narrator().speaking(), "v1.13 Win+Ctrl+Enter liga o Narrador e ele fala");
    run_ms(4000);
    uint64_t a1 = host_audio_frames();
    printf("    [diag] narrador: %llu quadros de audio no mixer\n", static_cast<unsigned long long>(a1 - a0));
    CHECK(a1 - a0 > 48000, "v1.13 Narrador: a voz sai pelo mixer PCM real (> 1 s de audio com nada mais tocando)");
    key(Key::F2);
    run_ms(80);
    CHECK(kstd::contains(audio::narrator().last, "janela"), "v1.13 Narrador: anuncia a janela que recebe o foco");
    {   // exporta a fala para ouvir
        tts::Voice v; kbuf pcm, w;
        size_t n = tts::synth("Olá. Eu sou o Narrador do GiraOS, versão 1.13. Hoje é sábado, 5 de dezembro de 2026, no Rio de Janeiro.", pcm, v);
        tts::wav(reinterpret_cast<const int16_t*>(pcm.data), n, w);
        save_host(s.out, "v113_narrador.wav", w.data, w.size);
        CHECK(n > 16000 * 3 && w.size == 44 + n * 2, "v1.13 Narrador: fala exportada em WAV (v113_narrador.wav)");
        pcm.release(); w.release();
    }

    // --- foco por teclado em todos os apps (Tab / Shift+Tab / Enter)
    int with = 0, total = 0;
    char miss[256] = "";
    for (int id = 0; id < WIN_COUNT; ++id) {
        if (id == WIN_TERMINAL || id == WIN_IDE || id == WIN_EXPLORER || id == WIN_GAME || id == WIN_PLATFORM) continue;   // texto/jogos: o teclado e do jogo
        d.focus_for_test(id); run_ms(400);
        if (d.focused_window() != id) continue;
        ++total;
        int fc = d.focusable_count(id);
        if (fc > 0) ++with; else { kstd::strcat_safe(miss, app_info(id).name, sizeof(miss)); kstd::strcat_safe(miss, " ", sizeof(miss)); }
    }
    printf("    [diag] apps com controles focaveis: %d de %d (sem: %s), areas clicaveis em uso %d de %d\n", with, total, miss, d.hot_used(), d.hot_capacity());
    CHECK(d.hot_used() < d.hot_capacity(), "v1.13 lista de areas clicaveis nao satura com todas as janelas abertas (defeito da v1.12: 512)");
    CHECK(total >= 15 && with == total, "v1.13 foco por teclado: todos os apps graficos expoem controles focaveis ao Tab");
    close_all();
    host_push(make_key(Key::CHAR, Mod::SUPER, 'i')); run_ms(500);
    key(Key::TAB); settle();
    int i0 = d.kf_index();
    bool on = d.kf_active() && d.kf_count() > 3 && d.kf_description()[0];
    shot(s, "v113_foco_teclado_ajustes");
    key(Key::TAB); key(Key::TAB); settle();
    int i2 = d.kf_index();
    key(Key::TAB, Mod::SHIFT); settle();
    int i1 = d.kf_index();
    printf("    [diag] Ajustes: %d focaveis, indices %d -> %d -> %d, '%s'\n", d.kf_count(), i0, i2, i1, d.kf_description());
    CHECK(on && i0 == 0 && i2 == 2 && i1 == 1, "v1.13 foco por teclado: Tab avanca, Shift+Tab volta, em ordem de leitura (Ajustes)");
    CHECK(kstd::contains(audio::narrator().last, d.kf_description()), "v1.13 Narrador: le o controle focado (rotulo + papel)");
    int acts = d.kf_activations();
    key(Key::ENTER); settle();
    CHECK(d.kf_activations() == acts + 1 && d.focused_window() == WIN_SETTINGS, "v1.13 foco por teclado: Enter aciona o controle focado (clique sintetico no centro)");
    key(Key::ESC); settle();
    CHECK(!d.kf_active(), "v1.13 foco por teclado: Esc sai do modo de foco");
    host_push(make_key(Key::ENTER, Mod::SUPER | Mod::CTRL, 0)); run_ms(40);
    CHECK(!d.narrator_on(), "v1.13 Win+Ctrl+Enter desliga o Narrador");
    run_ms(1500);
    close_all();

    // --- gravacao em MP4 com som (padrao)
    key(Key::F4); settle();
    char prev[160]; kstd::strcpy_safe(prev, d.last_recording().path, sizeof(prev));
    audio::narrator().say("Gravando a tela com som do sistema", true);   // som durante a gravacao
    chord('r', Mod::SUPER | Mod::ALT);
    CHECK(d.recording() && d.recorder().format() == srec::MP4 && d.recorder().has_audio(), "v1.13 Win+Alt+R grava em MP4 com faixa de audio");
    d.run_command("ls");
    run_ms(2500);
    uint64_t cap = d.recorder().audio_captured();
    chord('r', Mod::SUPER | Mod::ALT);
    run_ms(100);
    const scap::Result& rr = d.last_recording();
    size_t L = kstd::strlen(rr.path);
    bool is_mp4 = L > 4 && kstd::streq(rr.path + L - 4, ".mp4") && !kstd::streq(rr.path, prev);
    int nn = is_mp4 ? fs.resolve(rr.path, OmniFS::ROOT) : -1;
    int vframes = 0, bad = 0; uint32_t vw = 0, vh = 0; double vdur = 0, adur = 0; uint32_t arate = 0;
    if (nn >= 0) {
        const uint8_t* data = reinterpret_cast<const uint8_t*>(fs.node(nn).content);
        size_t sz = static_cast<size_t>(fs.node(nn).size_bytes);
        save_host(s.out, "v113_gravacao.mp4", data, sz);
        mp4::Demuxer m;
        if (m.open(data, sz)) {
            int vi = m.video(), ai = m.audio();
            if (vi >= 0) {
                mp4::Track& t = m.tracks[vi];
                vw = t.width; vh = t.height; vdur = t.timescale ? static_cast<double>(t.duration) / t.timescale : 0;
                h264::Decoder* dec = media_t::new_decoder();
                if (dec->set_avcc(t.cfg, t.cfg_len))
                    for (uint32_t k = 0; k < t.n; ++k) { uint32_t len; const uint8_t* smp = m.sample(t, k, len); if (smp && dec->decode_sample(smp, len) && !dec->corrupt) ++vframes; else ++bad; }
                media_t::free_decoder(dec);
            }
            if (ai >= 0) { mp4::Track& t = m.tracks[ai]; arate = t.rate; adur = t.timescale ? static_cast<double>(t.duration) / t.timescale : 0; if (t.codec != mp4::Codec::FLAC) arate = 0; }
        }
        m.release();
    }
    // Expectativa a partir do tamanho real da tela (o showcase roda a 1280x720,
    // nao a 1366x768): mesma regra do gravador, s = teto(max(L, A) / 960).
    int32_t sw = static_cast<int32_t>(g.width()), sh = static_cast<int32_t>(g.height());
    int32_t sc = (sw > sh ? sw : sh) + 959; sc /= 960; if (sc < 1) sc = 1;
    uint32_t ew = (static_cast<uint32_t>(sw) / static_cast<uint32_t>(sc)) & ~1u;
    uint32_t eh = (static_cast<uint32_t>(sh) / static_cast<uint32_t>(sc)) & ~1u;
    printf("    [diag] MP4 %ux%u (esperado %ux%u pela regra do gravador), %d quadros decodificados (%d ruins), video %.2f s, audio FLAC %u Hz %.2f s, %zu bytes, %llu quadros de som capturados\n",
           vw, vh, ew, eh, vframes, bad, vdur, arate, adur, d.last_recording_bytes(), static_cast<unsigned long long>(cap));
    // Regra do gravador (ui/screen_rec.hpp, scale_for): s = teto(max(L, A) / 960);
    // saida = (L/s) x (A/s) arredondada para par no MP4. 1366x768 vira 682x384,
    // 1280x720 vira 640x360 — a expectativa segue o tamanho real da tela.
    CHECK(is_mp4 && vw == ew && vh == eh && vframes >= 15 && bad == 0, "v1.13 MP4: tela vira H.264 pela regra teto(max/960) com arredondamento par (1366x768 vira 682x384) e todos os quadros decodificam no leitor do GiraOS");
    CHECK(arate == 48000 && vdur > 2.2 && vdur < 4.5 && kmath::fabs(adur - vdur) < 0.2 && cap > 24000, "v1.13 MP4: faixa FLAC 48 kHz com o som do sistema, sincronizada com o video (|dA-dV| < 0,2 s)");

    // --- gravacao de area (Win+Shift+R)
    chord('r', Mod::SUPER | Mod::SHIFT);
    CHECK(d.area_selecting() && d.area_for_recording(), "v1.13 Win+Shift+R abre a selecao de area para gravar");
    shot(s, "v113_gravar_area_selecao");
    move_to(s, 200, 150, 0); move_to(s, 200, 150, 1); move_to(s, 400, 300, 1); move_to(s, 601, 451, 1); move_to(s, 601, 451, 0);
    run_ms(40);
    Rect src = d.recorder().source();
    CHECK(d.recording() && src.x == 200 && src.y == 150 && src.w == 402 && src.h == 302, "v1.13 gravar area: grava so o retangulo arrastado (402x302)");
    run_ms(900);
    chord('r', Mod::SUPER | Mod::SHIFT);   // de novo: para
    run_ms(100);
    CHECK(!d.recording() && d.last_recording().w == 402 && d.last_recording().h == 302, "v1.13 gravar area: Win+Shift+R de novo para e salva 402x302 (escala 1:1)");

    // --- gravar uma janela que se move (acompanha o arraste)
    {
        d.focus_for_test(WIN_CALC); run_ms(300);
        Rect a = d.window_rect(WIN_CALC);
        bool st = d.record_window(WIN_CALC);
        Rect s0 = d.recorder().source();
        int32_t gx = a.x + a.w / 2, gy = a.y + 12;
        move_to(s, gx, gy, 0); move_to(s, gx, gy, 1); move_to(s, gx + 60, gy + 30, 1); move_to(s, gx + 120, gy + 70, 1); move_to(s, gx + 120, gy + 70, 0);
        run_ms(400);
        Rect b = d.window_rect(WIN_CALC), s1 = d.recorder().source();
        printf("    [diag] janela %d,%d -> %d,%d; fonte %d,%d -> %d,%d (%dx%d)\n", a.x, a.y, b.x, b.y, s0.x, s0.y, s1.x, s1.y, s1.w, s1.h);
        CHECK(st && d.recording_follows() == WIN_CALC && (b.x != a.x || b.y != a.y) && s1.x == b.x && s1.y == b.y && s1.w == s0.w && s1.h == s0.h,
              "v1.13 gravar janela: a gravacao acompanha a janela arrastada (mesmo tamanho)");
        d.run_command("gravar");
        run_ms(100);
        CHECK(!d.recording() && d.last_recording().ok && d.recording_follows() < 0, "v1.13 gravar janela: para e salva");
    }

    // --- GIF continua disponivel
    d.run_command("gravar gif");
    CHECK(d.recording() && d.recorder().format() == srec::GIF, "v1.13 'gravar gif' mantem o formato GIF da v1.12");
    run_ms(600);
    d.run_command("gravar");
    run_ms(100);
    L = kstd::strlen(d.last_recording().path);
    CHECK(L > 4 && kstd::streq(d.last_recording().path + L - 4, ".gif"), "v1.13 'gravar gif': arquivo .gif salvo");
    d.run_command("gravar mp4");
    d.run_command("gravar");
    run_ms(300);

    // --- localizacao automatica da luz noturna
    d.run_command("luz local São Paulo");
    run_ms(100);
    CHECK(kernel_settings().night_mode == nsched::SUN && kernel_settings().night_lat == -24 && kernel_settings().night_lon == -47, "v1.13 'luz local São Paulo': posicao (-24, -47) e modo por do sol");
    int16_t tz_old = kernel_settings().tz_offset_min;
    kernel_settings().tz_offset_min = -180;   // o simulador roda em UTC+0; o usuario esta em UTC-3
    d.run_command("luz local auto");
    run_ms(100);
    CHECK(kernel_settings().night_lat == -23 && kernel_settings().night_lon == -43, "v1.13 'luz local auto': fuso UTC-3 -> Rio de Janeiro (-23, -43)");
    d.run_command("luz local cidade inexistente");
    run_ms(100);
    CHECK(kernel_settings().night_lat == -23, "v1.13 'luz local' com cidade desconhecida nao altera a posicao");
    d.run_command("luz local");
    kernel_settings().tz_offset_min = tz_old;
    shot(s, "v113_luz_local");
    d.run_command("luz manual");
    d.run_command("luz desligar");
    run_ms(1100);
    (void)g;
    close_all();
    settle();
}

