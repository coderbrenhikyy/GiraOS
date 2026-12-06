// Testes dos apps novos: Pipo (plataforma), Estudio (musica), Camera, Tempo de uso e o companheiro.

namespace apps_t {

// ---- jogo
void flat_map(plat::World& w, int width) {
    w.w = width;
    for (int y = 0; y < plat::ROWS; ++y) for (int x = 0; x < plat::MAX_W; ++x) w.map[y][x] = y >= 14 ? '#' : '.';
    w.nenemies = 0; w.result = plat::World::NONE; w.lives = 3; w.seeds = 0; w.leaf = false;
    w.cp_x = 3 * plat::TILE + 8; w.cp_y = 14 * plat::TILE;
    w.respawn(); w.invuln = 0;
}
void settle_world(plat::World& w) { plat::Input in; for (int i = 0; i < 60; ++i) w.step(in); }
float jump_height(plat::World& w, int hold_frames) {
    float y0 = w.py, top = w.py;
    for (int i = 0; i < 240; ++i) { plat::Input in; in.jump = i < hold_frames; w.step(in); if (w.py < top) top = w.py; }
    return y0 - top;
}
// Robo simples: anda para a direita e pula diante de parede, buraco, espinho ou besouro.
bool bot_level(plat::World& w, int level, float max_s, int* deaths = nullptr) {
    w.load(level); w.lives = 9;
    bool last_jump = false;
    int d = 0;
    for (int i = 0; i < static_cast<int>(max_s * 120); ++i) {
        plat::Input in; in.right = true;
        int tx = static_cast<int>((w.px + 12) / plat::TILE), ty = static_cast<int>((w.py - 1) / plat::TILE);
        bool wall = plat::World::solid(w.tile(tx, ty)) || plat::World::solid(w.tile(tx, ty - 1));
        bool gap = !plat::World::solid(w.tile(tx, ty + 1)) && w.tile(tx, ty + 1) != '-';
        bool spike = w.tile(tx, ty) == '^' || w.tile(tx + 1, ty) == '^';
        bool enemy = false;
        for (int k = 0; k < w.nenemies; ++k) if (w.enemies[k].alive && w.enemies[k].x > w.px && w.enemies[k].x - w.px < 44 && w.enemies[k].y - w.py < 20 && w.py - w.enemies[k].y < 20) enemy = true;
        bool want = w.on_ground && (wall || gap || spike || enemy);
        in.jump = want ? !(last_jump && w.on_ground && w.vy == 0 && !want) : (!w.on_ground && w.vy < 0);
        if (want && last_jump) in.jump = false;                   // solta um quadro para o proximo pulo
        last_jump = in.jump;
        w.step(in);
        if (w.result == plat::World::CLEAR) { if (deaths) *deaths = d; return true; }
        if (w.result == plat::World::DIED) { ++d; w.result = plat::World::NONE; w.respawn(); }
        if (w.result == plat::World::GAME_OVER) break;
    }
    if (deaths) *deaths = d;
    return false;
}

// ---- som
double goertzel(const int16_t* pcm, size_t from, size_t n, float hz) {
    double k = 2.0 * kmath::cos(2.0 * kmath::PI * hz / studio::SR), s1 = 0, s2 = 0;
    for (size_t i = 0; i < n; ++i) { double s0 = pcm[(from + i) * 2] / 32768.0 + k * s1 - s2; s2 = s1; s1 = s0; }
    return s1 * s1 + s2 * s2 - k * s1 * s2;
}
double rms(const int16_t* pcm, size_t from, size_t n, int ch) {
    double s = 0;
    for (size_t i = 0; i < n; ++i) { double v = pcm[(from + i) * 2 + ch] / 32768.0; s += v * v; }
    return kmath::sqrt(s / static_cast<double>(n ? n : 1));
}
studio::Song one_note(studio::Inst inst, int pitch, int len_steps) {
    studio::Song s;
    s.bpm = 120; s.bars = 1; s.ntracks = 1;
    studio::Track& t = s.tracks[0];
    t.inst = inst; t.rev = 0; t.dly = 0; t.vol = 1; t.attack = 0.005f; t.sustain = 0.9f;
    t.add(0, len_steps, pitch, 110);
    return s;
}

// ---- camera
double frame_noise(const camera::Frame& a, const camera::Frame& b) {
    double s = 0, s2 = 0;
    size_t n = 0;
    for (int32_t y = a.h / 20; y < a.h / 4; ++y)
        for (int32_t x = a.w / 3; x < a.w * 2 / 3; ++x) {
            size_t i = (static_cast<size_t>(y) * static_cast<size_t>(a.w) + static_cast<size_t>(x)) * 3 + 1;
            double d = a.p[i] - b.p[i];
            s += d; s2 += d * d; ++n;
        }
    double m = s / static_cast<double>(n);
    return kmath::sqrt(s2 / static_cast<double>(n) - m * m) / kmath::sqrt(2.0);
}
void stack(camera::Shot s, int n, int32_t W, int32_t H, camera::Frame& out, uint32_t seed0) {
    camera::Frame t;
    out.alloc(W, H);
    size_t c = static_cast<size_t>(W) * static_cast<size_t>(H) * 3;
    for (size_t i = 0; i < c; ++i) out.p[i] = 0;
    for (int k = 0; k < n; ++k) { s.seed = seed0 + static_cast<uint32_t>(k); camera::expose(s, W, H, t); for (size_t i = 0; i < c; ++i) out.p[i] += t.p[i] / static_cast<float>(n); }
    t.release();
}

} // namespace apps_t

void test_apps_unit() {
    using namespace apps_t;
    printf("-- Apps novos: Pipo, Estudio, Camera, Tempo de uso e companheiro\n");
    // ================= Pipo
    static plat::World w;
    flat_map(w, 40);
    settle_world(w);
    CHECK(w.on_ground && w.py == 14 * plat::TILE, "pipo: fica de pe no chao");
    float hfull = jump_height(w, 200);
    settle_world(w);
    float hshort = jump_height(w, 2);
    CHECK(hfull > 82 && hfull < 96 && hshort < hfull * 0.45f, "pipo: pulo alto segurando (~5,6 blocos) e curto soltando cedo");
    // tempo de coiote: pula logo depois de sair da beirada, nao depois de 0,2 s
    auto coyote_try = [&](int wait) {
        flat_map(w, 40);
        for (int x = 10; x < 40; ++x) for (int y = 14; y < plat::ROWS; ++y) w.map[y][x] = '.';
        w.px = 9 * plat::TILE + 2; w.py = 14 * plat::TILE; settle_world(w);
        plat::Input r; r.right = true;
        int guard = 0;
        while (w.on_ground && guard++ < 200) w.step(r);
        for (int i = 0; i < wait; ++i) { plat::Input n; w.step(n); }
        plat::Input j; j.jump = true;
        w.step(j);
        return w.vy < 0;
    };
    CHECK(coyote_try(6) && !coyote_try(30), "pipo: tempo de coiote (pula 50 ms depois da beirada, nao 250 ms)");
    flat_map(w, 40);
    for (int y = 11; y < 14; ++y) w.map[y][12] = '=';
    { plat::Input r; r.right = true; for (int i = 0; i < 240; ++i) w.step(r); }
    CHECK(w.px <= 12 * plat::TILE - plat::PW / 2 + 0.01f, "pipo: parede segura o personagem");
    flat_map(w, 40);
    w.map[13][6] = 'o'; w.map[13][7] = 'o';
    { plat::Input r; r.right = true; for (int i = 0; i < 120; ++i) w.step(r); }
    CHECK(w.seeds == 2, "pipo: pega sementes no caminho");
    flat_map(w, 40);
    w.map[10][3] = '?';
    settle_world(w);
    jump_height(w, 200);
    CHECK(w.map[10][3] == 'u' && w.seeds == 1 && w.bonus_hits == 1, "pipo: bloco-surpresa vira usado e da semente");
    flat_map(w, 40);
    for (int x = 2; x < 6; ++x) w.map[11][x] = '-';
    settle_world(w);
    jump_height(w, 200);
    { plat::Input n; for (int i = 0; i < 60; ++i) w.step(n); }
    CHECK(w.on_ground && w.py == 11 * plat::TILE, "pipo: atravessa plataforma de mao unica por baixo e para em cima");
    flat_map(w, 40);
    w.enemies[0] = plat::Enemy{}; w.enemies[0].alive = true; w.enemies[0].x = w.px; w.enemies[0].y = 14 * plat::TILE; w.nenemies = 1;
    w.py = 10 * plat::TILE; w.vy = 200; w.on_ground = false;
    { plat::Input n; for (int i = 0; i < 40 && w.enemies[0].alive; ++i) w.step(n); }
    CHECK(!w.enemies[0].alive && w.stomps == 1 && w.lives == 3, "pipo: pisar no besouro o derrota e quica");
    flat_map(w, 40);
    w.enemies[0] = plat::Enemy{}; w.enemies[0].alive = true; w.enemies[0].x = w.px + 20; w.enemies[0].y = 14 * plat::TILE; w.enemies[0].vx = -36; w.nenemies = 1;
    settle_world(w);
    CHECK(w.lives == 2 && w.result == plat::World::DIED, "pipo: encostar de lado no besouro custa uma vida");
    flat_map(w, 40);
    w.map[13][6] = 'G';
    { plat::Input r; r.right = true; for (int i = 0; i < 120 && w.result == plat::World::NONE; ++i) w.step(r); }
    CHECK(w.result == plat::World::CLEAR, "pipo: portal de vento conclui a fase");
    int deaths = 0;
    CHECK(bot_level(w, 0, 90, &deaths), "pipo: um robo simples (anda e pula obstaculos) completa a fase 1");
    bool loads = true;
    for (int i = 0; i < plat::LEVELS; ++i) {
        loads = loads && w.load(i) && w.w == plat::level_def(i).w;
        int starts = 0, goals = 0;
        for (int y = 0; y < plat::ROWS; ++y) for (int x = 0; x < plat::level_def(i).w; ++x) { char c = plat::level_def(i).rows[y][x]; starts += c == 'P'; goals += c == 'G'; }
        loads = loads && starts == 1 && goals >= 1;
    }
    CHECK(loads, "pipo: as 3 fases carregam, com um inicio e um portal cada");

    // ================= Estudio
    int16_t* pcm = nullptr;
    size_t frames = 0;
    studio::Song s = one_note(studio::Inst::SYNTH, 69, 16);
    s.tracks[0].wave = 3; s.tracks[0].cutoff = 1.0f;
    CHECK(studio::Renderer::render(s, 1, pcm, frames), "estudio: renderiza uma nota");
    int cross = 0;
    for (size_t i = studio::SR / 5; i + 1 < studio::SR * 6 / 5; ++i) if ((pcm[i * 2] < 0) != (pcm[(i + 1) * 2] < 0)) ++cross;
    CHECK(cross / 2 >= 437 && cross / 2 <= 443, "estudio: La 4 sai em 440 Hz (cruzamentos por zero)");
    kfree(pcm);
    s = one_note(studio::Inst::TRAUTONIUM, 69, 16);
    s.tracks[0].sub[0] = 0.8f; s.tracks[0].sub[1] = 0.6f; s.tracks[0].sub[2] = 0; s.tracks[0].sub[3] = 0;
    studio::Renderer::render(s, 1, pcm, frames);
    double f0 = goertzel(pcm, studio::SR / 4, studio::SR / 2, 440), f2 = goertzel(pcm, studio::SR / 4, studio::SR / 2, 220), f3 = goertzel(pcm, studio::SR / 4, studio::SR / 2, 440.0f / 3);
    kfree(pcm);
    s.tracks[0].sub[0] = s.tracks[0].sub[1] = 0;
    studio::Renderer::render(s, 1, pcm, frames);
    double g0 = goertzel(pcm, studio::SR / 4, studio::SR / 2, 440), g2 = goertzel(pcm, studio::SR / 4, studio::SR / 2, 220);
    kfree(pcm);
    if (!(f2 > f0 * 0.05 && f3 > f0 * 0.02 && g2 < g0 * 0.01)) printf("    [diag] f0=%g f2=%g f3=%g g0=%g g2=%g\n", f0, f2, f3, g0, g2);
    CHECK(f2 > f0 * 0.05 && f3 > f0 * 0.02 && g2 < g0 * 0.01, "estudio: Trautonio gera subharmonicos f/2 e f/3 (e nao gera sem eles)");
    s = one_note(studio::Inst::DRUMS, 0, 4);
    studio::Renderer::render(s, 1, pcm, frames);
    double lo = goertzel(pcm, 0, studio::SR / 5, 60), hi = goertzel(pcm, 0, studio::SR / 5, 3000);
    kfree(pcm);
    s = one_note(studio::Inst::DRUMS, 2, 1);
    studio::Renderer::render(s, 1, pcm, frames);
    double hh = goertzel(pcm, 0, studio::SR / 20, 9000), hl = goertzel(pcm, 0, studio::SR / 20, 120);
    kfree(pcm);
    CHECK(lo > hi * 10 && hh > hl * 4, "estudio: bumbo grave e chimbal agudo");
    studio::Song demo;
    studio::demo(demo);
    float peak = 0;
    CHECK(studio::Renderer::render(demo, 1, pcm, frames, &peak), "estudio: musica de demonstracao renderiza");
    size_t clipped = 0;
    for (size_t i = 0; i < frames * 2; ++i) if (pcm[i] >= 32767 || pcm[i] <= -32767) ++clipped;
    CHECK(peak <= 1.0f && peak > 0.2f && clipped < frames / 500, "estudio: mixagem com limitador (sem corte)");
    double tail_rev = rms(pcm, demo.frames() + studio::SR / 4, studio::SR / 2, 0);
    kfree(pcm);
    for (auto& t : demo.tracks) { t.rev = 0; t.dly = 0; }
    studio::Renderer::render(demo, 1, pcm, frames);
    double tail_dry = rms(pcm, demo.frames() + studio::SR / 4, studio::SR / 2, 0);
    kfree(pcm);
    CHECK(tail_rev > tail_dry * 5 && tail_rev > 0.002, "estudio: reverb e delay deixam cauda depois da musica");
    studio::demo(demo);
    for (int i = 0; i < demo.ntracks; ++i) demo.tracks[i].mute = true;
    studio::Renderer::render(demo, 1, pcm, frames);
    bool silent = true;
    for (size_t i = 0; i < frames * 2; ++i) if (pcm[i]) { silent = false; break; }
    kfree(pcm);
    s = one_note(studio::Inst::PIANO, 60, 8);
    s.tracks[0].pan = -1;
    studio::Renderer::render(s, 1, pcm, frames);
    double rl = rms(pcm, 0, studio::SR / 2, 0), rr = rms(pcm, 0, studio::SR / 2, 1);
    kbuf wav;
    bool wv = studio::Renderer::wav(pcm, frames, wav);
    kfree(pcm);
    CHECK(silent && rl > 0.01 && rr < rl * 0.01, "estudio: mudo silencia; pan todo a esquerda deixa a direita vazia");
    const uint8_t* wd = reinterpret_cast<const uint8_t*>(wav.data);
    CHECK(wv && wav.size == 44 + frames * 4 && memcmp(wd, "RIFF", 4) == 0 && memcmp(wd + 8, "WAVEfmt ", 8) == 0 && wd[22] == 2 && (wd[24] | (wd[25] << 8)) == 44100 && wd[34] == 16,
          "estudio: WAV PCM 16 bits estereo 44,1 kHz");
    wav.release();
    studio::demo(demo);
    demo.tracks[3].sub[2] = 0.77f; demo.tracks[1].pan = -0.4f; demo.tracks[0].mute = true;
    kbuf proj;
    studio::save_text(demo, proj);
    studio::Song back;
    bool lt = studio::load_text(proj.data, proj.size, back);
    bool eq = lt && back.ntracks == demo.ntracks && back.bpm == demo.bpm;
    for (int i = 0; eq && i < demo.ntracks; ++i) {
        eq = back.tracks[i].nnotes == demo.tracks[i].nnotes && back.tracks[i].inst == demo.tracks[i].inst && kstd::streq(back.tracks[i].name, demo.tracks[i].name);
        float dsub = back.tracks[i].sub[2] - demo.tracks[i].sub[2], dpan = back.tracks[i].pan - demo.tracks[i].pan;
        eq = eq && dsub < 0.002f && dsub > -0.002f && dpan < 0.002f && dpan > -0.002f && back.tracks[i].mute == demo.tracks[i].mute;
    }
    CHECK(eq, "estudio: projeto .gstudio ida e volta (faixas, notas, parametros, nomes)");
    proj.release();
    static const char* BADP[] = {"", "estudio 1", "estudio 1\nmusica 99999999 -5000 9000 9000 9000 9000\nnota 1000 2000 3000 4000\nfaixa 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 9000 | x\nnota 999999000 0 500000 0\n",
                                 "estudio 1\nfaixa 1\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\n"
                                 "faixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\nfaixa 0 1 0 0 0 0 0 0 1 0 0 0 1 0 0 0 0 0 0 0 0 0 0\n"};
    studio::Song bs;
    bool r0 = !studio::load_text(BADP[0], 0, bs);
    bool r2 = studio::load_text(BADP[2], kstd::strlen(BADP[2]), bs) && bs.bpm == 240 && bs.bars == 1 && bs.ntracks == 1 && bs.tracks[0].inst == studio::Inst::DRUMS &&
              bs.tracks[0].nnotes == 1 && bs.tracks[0].notes[0].pitch == 127 && bs.tracks[0].vol <= 1.5f;
    bool r3 = studio::load_text(BADP[3], kstd::strlen(BADP[3]), bs) && bs.ntracks == studio::MAX_TRACKS;
    if (!(r0 && r2 && r3)) printf("    [diag] r0=%d r2=%d r3=%d bpm=%g bars=%d nt=%d\n", r0, r2, r3, static_cast<double>(bs.bpm), bs.bars, bs.ntracks);
    CHECK(r0 && r2 && r3, "estudio: projeto invalido recusado; valores fora da faixa limitados; no maximo 6 faixas");

    // ================= Camera
    camera::Caps cp = camera::virtual_caps();
    CHECK(camera::probe_real_devices() == 0 && !cp.real && cp.iso && cp.shutter && cp.focus && !cp.aperture && !cp.flash && !cp.stabilization && !cp.optical_zoom && !cp.panorama && !cp.gestures,
          "camera: nenhuma camera real; a virtual declara so o que simula");
    camera::Frame fr;
    camera::Shot sh;
    sh.scene = camera::Scene::DAY;
    for (int i = 0; i < 16; ++i) { sh.seed = static_cast<uint32_t>(i + 1); camera::expose(sh, 160, 120, fr); camera::auto_expose(fr.mean, sh.shutter, sh.iso); }
    camera::expose(sh, 160, 120, fr);
    float day_mean = fr.mean;
    int32_t day_iso = sh.iso;
    camera::Shot nt;
    nt.scene = camera::Scene::NIGHT;
    for (int i = 0; i < 20; ++i) { nt.seed = static_cast<uint32_t>(i + 1); camera::expose(nt, 160, 120, fr); camera::auto_expose(fr.mean, nt.shutter, nt.iso, 0.12f); }
    camera::expose(nt, 160, 120, fr);
    CHECK(day_mean > 0.12f && day_mean < 0.26f && day_iso <= 200 && fr.mean > 0.05f && fr.mean < 0.22f && (nt.iso >= 800 || nt.shutter >= 1.0f / 30),
          "camera: exposicao automatica acerta o dia (ISO baixo) e a noite (ISO/obturador altos)");
    camera::Shot m = sh;
    m.iso = 100; m.seed = 5; camera::expose(m, 160, 120, fr); float a400 = fr.mean;
    m.iso = 400; m.seed = 6; camera::expose(m, 160, 120, fr); float a1600 = fr.mean;
    if (!(a1600 > a400 * 2.2f)) printf("    [diag] a400=%g a1600=%g shutter=%g\n", static_cast<double>(a400), static_cast<double>(a1600), static_cast<double>(m.shutter));
    CHECK(a1600 > a400 * 2.2f, "camera: ISO manual 4x mais alto clareia a imagem (sem estourar)");
    // HDR: menos estourado e sombras mais claras que uma exposicao so
    camera::Frame hf[3], hdr;
    const float ev[3] = {0.25f, 1.0f, 4.0f};
    for (int k = 0; k < 3; ++k) { camera::Shot b = sh; b.shutter *= ev[k]; b.seed = static_cast<uint32_t>(40 + k); camera::expose(b, 200, 150, hf[k]); }
    camera::merge_hdr(hf, ev, 3, hdr);
    // ruido relativo nas sombras: duas fusoes independentes x dois quadros unicos
    camera::Frame hf2[3], hdr2, single2;
    for (int k = 0; k < 3; ++k) { camera::Shot b = sh; b.shutter *= ev[k]; b.seed = static_cast<uint32_t>(70 + k); camera::expose(b, 200, 150, hf2[k]); }
    camera::merge_hdr(hf2, ev, 3, hdr2);
    { camera::Shot b = sh; b.seed = 99; camera::expose(b, 200, 150, single2); }
    auto rel_noise = [](const camera::Frame& p, const camera::Frame& q) {
        double s = 0, s2 = 0, m = 0; int n = 0;
        for (int32_t y = 125; y < 150; ++y) for (int32_t x = 20; x < 180; ++x) { size_t i = (static_cast<size_t>(y) * 200 + static_cast<size_t>(x)) * 3 + 1; double d = p.p[i] - q.p[i]; s += d; s2 += d * d; m += p.p[i]; ++n; }
        double mean = m / n, mu = s / n;
        return kmath::sqrt(s2 / n - mu * mu) / (mean > 1e-6 ? mean : 1e-6);
    };
    double hdr_noise = rel_noise(hdr, hdr2), single_noise = rel_noise(hf[1], single2);
    for (auto& x : hf2) x.release();
    hdr2.release(); single2.release();
    size_t c1 = 0, ch = 0;
    double sh1 = 0, shh = 0;
    for (size_t i = 0, n = 200 * 150 * 3; i < n; ++i) { c1 += hf[1].p[i] >= 0.98f; ch += hdr.p[i] >= 0.98f; }
    for (int32_t y = 120; y < 150; ++y) for (int32_t x = 0; x < 200; ++x) { size_t i = (static_cast<size_t>(y) * 200 + static_cast<size_t>(x)) * 3 + 1; sh1 += hf[1].p[i]; shh += hdr.p[i]; }
    if (!(ch * 2 < c1 + 1 && hdr_noise < single_noise * 0.75)) printf("    [diag] clip1=%zu cliphdr=%zu ruido hdr=%g unico=%g sh=%g/%g\n", c1, ch, hdr_noise, single_noise, shh, sh1);
    CHECK(ch * 2 < c1 + 1 && hdr_noise < single_noise * 0.75, "camera: HDR recupera realces estourados e tem menos ruido nas sombras");
    for (auto& x : hf) x.release();
    hdr.release();
    // noite: empilhar 8 quadros reduz o ruido ~sqrt(8)
    camera::Shot ns;
    ns.scene = camera::Scene::NIGHT; ns.iso = 3200; ns.shutter = 1.0f / 15;
    camera::Frame a1, a2, s1, s2;
    ns.seed = 101; camera::expose(ns, 200, 150, a1);
    ns.seed = 202; camera::expose(ns, 200, 150, a2);
    double n1 = frame_noise(a1, a2);
    stack(ns, 8, 200, 150, s1, 300);
    stack(ns, 8, 200, 150, s2, 900);
    double n8 = frame_noise(s1, s2);
    CHECK(n8 < n1 * 0.5 && n1 > 0, "camera: modo Noite (8 quadros) corta o ruido pela metade ou mais");
    camera::Shot as = ns;
    as.shutter = 1.0f; as.iso = 3200;
    stack(as, 16, 200, 150, s1, 500);
    int stars = 0;
    for (int32_t y = 0; y < 60; ++y) for (int32_t x = 0; x < 200; ++x) if (s1.p[(static_cast<size_t>(y) * 200 + static_cast<size_t>(x)) * 3 + 1] > 0.6f) ++stars;
    CHECK(stars >= 8, "camera: astrofotografia empilhada mostra estrelas");
    a1.release(); a2.release(); s1.release(); s2.release();
    // rostos e lente suja no quadro processado
    camera::Shot ps;
    ps.scene = camera::Scene::PORTRAIT; ps.focus_m = 1.2f;
    camera::Isp isp;
    for (int i = 0; i < 16; ++i) { ps.seed = static_cast<uint32_t>(i + 3); camera::expose(ps, 320, 240, fr); camera::auto_expose(fr.mean, ps.shutter, ps.iso); }
    camera::auto_wb(fr, isp.wb);
    static uint32_t px[320 * 240];
    camera::process(fr, isp, px);
    camera::Face faces[4];
    int nf = camera::detect_faces(px, 320, 240, faces, 4);
    bool face_ok = false;
    for (int i = 0; i < nf; ++i) if (faces[i].u > 0.4f && faces[i].u < 0.6f && faces[i].v > 0.25f && faces[i].v < 0.5f) face_ok = true;
    if (!face_ok) { printf("    [diag] faces=%d iso=%d sh=%g mean=%g\n", nf, ps.iso, static_cast<double>(ps.shutter), static_cast<double>(fr.mean)); for (int i = 0; i < nf; ++i) printf("      face %g %g %g %g\n", static_cast<double>(faces[i].u), static_cast<double>(faces[i].v), static_cast<double>(faces[i].w), static_cast<double>(faces[i].h));
        uint32_t c = px[96 * 320 + 160]; printf("      px rosto = %u %u %u\n", (c >> 16) & 255, (c >> 8) & 255, c & 255); }
    CHECK(face_ok, "camera: detecta o rosto (tom de pele) no retrato");
    bool clean = !camera::dirty_lens(px, 320, 240);
    ps.dirty_lens = true;
    camera::expose(ps, 320, 240, fr);
    camera::process(fr, isp, px);
    bool dirty = camera::dirty_lens(px, 320, 240);
    camera::Shot dd = sh;                                         // dia limpo tambem nao dispara
    dd.seed = 77;
    camera::expose(dd, 320, 240, fr);
    camera::Isp isp2;
    camera::auto_wb(fr, isp2.wb);
    camera::process(fr, isp2, px);
    clean = clean && !camera::dirty_lens(px, 320, 240);
    if (!(clean && dirty)) printf("    [diag] clean=%d dirty=%d dark25=%g\n", clean, dirty, static_cast<double>(camera::dark_channel_p25(px, 320, 240)));
    CHECK(clean && dirty, "camera: aviso de lente suja so com a lente suja");
    fr.release();

    // ================= Tempo de uso e companheiro
    static UsageTracker u;
    u.reset(); u.limit_min = 0;
    for (int i = 0; i < 90; ++i) u.tick(20000, WIN_CALC, 0);
    for (int i = 0; i < 30; ++i) u.tick(20000, -1, 0);
    u.tick(20000, WIN_CALC, 600000);                              // ocioso: nao conta e encerra a sessao
    CHECK(u.today_secs(WIN_CALC) == 90 && u.today_secs(-1) == 30 && u.days[0].total == 120 && u.session_secs == 0, "uso: conta por app, ignora ocioso, zera a sessao");
    u.tick(20002, WIN_NOTES, 0);
    CHECK(u.days[0].day == 20002 && u.days[2].day == 20000 && u.days[2].total == 120 && u.days[1].day < 0 && u.today_secs(WIN_NOTES) == 1, "uso: troca de dia preserva o historico");
    u.limit_min = 1;
    bool warned = false;
    for (int i = 0; i < 70; ++i) warned = u.tick(20002, WIN_NOTES, 0) || warned;
    CHECK(warned && u.limit_warned, "uso: avisa quando passa do limite diario");
    kbuf ub;
    u.serialize(ub);
    static UsageTracker u2;
    if (!(u2.parse(ub.data, ub.size) && u2.today_secs(WIN_NOTES) == u.today_secs(WIN_NOTES) && u2.days[2].total == 120)) printf("    [diag] uso:\n%s\n    hoje=%u/%u d2=%u lim=%u\n", ub.data, u2.today_secs(WIN_NOTES), u.today_secs(WIN_NOTES), u2.days[2].total, u2.limit_min);
    CHECK(u2.parse(ub.data, ub.size) && u2.today_secs(WIN_NOTES) == u.today_secs(WIN_NOTES) && u2.days[2].total == 120 && u2.limit_min == 1, "uso: arquivo de uso ida e volta");
    ub.release();
    CHECK(!u2.parse("uso 2\n", 6) && u2.parse("uso 1\ndia -5 1:99999999 x\ndia 3 999:5 1:-4 2:40\nlimite 99999\n", 47), "uso: arquivo ruim recusado ou limitado");
    static Companion c;
    c = Companion{};
    InputEvent hk = make_key(Key::F11, Mod::SHIFT);
    InputEvent hk2 = make_key(Key::CHAR, Mod::SHIFT, 'G');
    CHECK(c.matches_hotkey(hk) && !c.matches_hotkey(make_key(Key::F11)) && !c.matches_hotkey(hk2), "companheiro: Shift+F11 liga; F11 sozinho e Shift+letra nao");
    c.cfg.hotkey = 1;
    CHECK(!c.matches_hotkey(hk) && c.matches_hotkey(make_key(Key::F12, Mod::SHIFT)), "companheiro: tecla do atalho configuravel");
    Rect wa = {0, 40, 1280, 600};
    c.set_enabled(true, wa);
    uint64_t t = 1000;
    float x0 = c.x;
    for (int i = 0; i < 60; ++i) c.update(t += 50, wa, 600, 300, 0, 0, 100);
    CHECK(c.active() && (c.x != x0) && c.nprints > 0, "companheiro: anda e deixa pegadas");
    c.cfg.footprints = false; c.nprints = 0;
    c.paused = true;
    float px0 = c.x, py0 = c.y;
    for (int i = 0; i < 40; ++i) c.update(t += 50, wa, 600, 300, 0, 0, 100);
    CHECK(c.x == px0 && c.y == py0 && c.nprints == 0, "companheiro: pausado fica parado; sem pegadas quando desligado");
    c.paused = false;
    c.bring_note("Teste: hora de alongar.");
    for (int i = 0; i < 800 && c.notes_open() == 0; ++i) c.update(t += 50, wa, 600, 300, 0, 0, 100);
    CHECK(c.notes_open() == 1 && kstd::streq(c.notes[0].text, "Teste: hora de alongar.") && wa.contains(c.notes[0].x, c.notes[0].y), "companheiro: busca e entrega um bilhete na tela");
    for (int i = 0; i < 40; ++i) c.update(t += 50, wa, 600, 300, 70000, 0, 100);
    for (int i = 0; i < 400 && !(c.st == Companion::SLEEP); ++i) c.update(t += 50, wa, 600, 300, 70000, 0, 100);
    CHECK(c.st == Companion::SLEEP, "companheiro: dorme quando ninguem mexe no computador");
    c.update(t += 50, wa, 600, 300, 0, 0, 100);
    CHECK(c.st != Companion::SLEEP, "companheiro: acorda com atividade");
    int32_t bx = static_cast<int32_t>(c.x), by = static_cast<int32_t>(c.y) - 20;
    CHECK(c.hit(bx, by, 100) && !c.hit(bx + 200, by, 100), "companheiro: clique so pega em cima dele");
    c.poke();
    CHECK(c.st == Companion::FLEE, "companheiro: clicado, foge");
    c.cfg.notes = true; c.cfg.break_minutes = 50; c.last_note = 0;
    int before = c.notes_open();
    for (int i = 0; i < 1200 && c.notes_open() == before; ++i) c.update(t += 50, wa, 600, 300, 0, 55, 100);
    CHECK(c.notes_open() == before + 1, "companheiro: depois de 50 min de uso continuo traz um bilhete de pausa");
    kbuf cb;
    c.serialize(cb);
    static Companion c2;
    c2 = Companion{};
    CHECK(c2.parse(cb.data, cb.size) && c2.cfg.enabled && c2.cfg.hotkey == 1 && !c2.cfg.footprints, "companheiro: preferencias ida e volta");
    cb.release();
}

// ------------------------------------------------------------------ vitrine
void test_apps_showcase(Sim& s) {
    DesktopEnvironment& d = kernel_desktop();
    OmniFS& fs = kernel_fs();
    // ---------- Camera
    CameraApp& cam = d.camera();
    d.clear_toasts();                                   // avisos anteriores cobririam o painel
    d.focus_for_test(WIN_CAMERA);
    run_ms(500);
    CHECK(!cam.virtual_on() && d.hit_rect(Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_ISO)).empty(), "camera: sem fonte, sem controles ativos");
    shot(s, "v68_camera_sem_camera");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_VIRTUAL)), "camera: liga a camera virtual");
    run_ms(900);
    if (!(cam.virtual_on() && cam.preview())) printf("    [diag] virtual=%d preview=%p foco=%d\n", cam.virtual_on(), static_cast<const void*>(cam.preview()), d.focused_window());
    CHECK(cam.virtual_on() && cam.preview(), "camera: previa ao vivo da camera virtual");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_SCENE + 1)) && click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_MODE + static_cast<int32_t>(CameraApp::M_PORTRAIT))), "camera: cena retrato, modo Retrato");
    run_ms(1500);
    if (!(cam.faces() >= 1 && cam.shot().focus_m > 0.7f && cam.shot().focus_m < 2.1f)) printf("    [diag] faces=%d foco=%g iso=%d modo=%d cena=%d\n", cam.faces(), static_cast<double>(cam.shot().focus_m), cam.shot().iso, static_cast<int>(cam.mode()), static_cast<int>(cam.shot().scene));
    CHECK(cam.faces() >= 1 && cam.shot().focus_m > 0.7f && cam.shot().focus_m < 2.1f, "camera: rosto detectado e foco automatico na pessoa (~1,2 m)");
    shot(s, "v69_camera_retrato");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_SHUTTER)), "camera: disparo");
    run_ms(300);
    int cf = fs.resolve(cam.last_capture(), OmniFS::ROOT);
    img::Image ci;
    CHECK(cam.captures() == 1 && cf >= 0 && img::decode(reinterpret_cast<const uint8_t*>(fs.node(cf).content), static_cast<size_t>(fs.node(cf).size_bytes), ci, nullptr) && ci.w == 800 && ci.h == 600,
          "camera: foto JPEG salva em /disco/fotos/camera e legivel (800x600)");
    ci.release();
    CHECK(d.hit_rect(Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_MODE + static_cast<int32_t>(CameraApp::M_PANO))).empty(), "camera: Panoramica indisponivel (sem sensor de movimento)");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_TIMER)) && click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_SHUTTER)), "camera: temporizador 3 s");
    run_ms(400);
    CHECK(cam.countdown() >= 2 && cam.captures() == 1, "camera: contagem regressiva em andamento");
    run_ms(3200);
    CHECK(cam.captures() == 2, "camera: foto tirada ao fim do temporizador");
    click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_TIMER));
    click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_TIMER));     // volta a "sem timer"
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_MODE + static_cast<int32_t>(CameraApp::M_BURST))) && click_hit(s, Hit::APP, app_ctrl(WIN_CAMERA, CameraApp::C_SHUTTER)), "camera: sequencia");
    run_ms(300);
    CHECK(cam.captures() == 7, "camera: sequencia salva 5 fotos");
    cam.set_mode(CameraApp::M_NIGHT);
    cam.set_scene(camera::Scene::NIGHT);
    run_ms(1500);
    shot(s, "v70_camera_noite");
    cam.set_virtual(false);
    close_all();

    // ---------- Estudio
    d.clear_toasts();
    StudioApp& st = d.music_studio();
    d.focus_for_test(WIN_STUDIO);
    run_ms(500);
    CHECK(st.song().ntracks == 4 && st.song().tracks[3].inst == studio::Inst::TRAUTONIUM, "estudio: abre com a demo (bateria, baixo, piano, trautonio)");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_TRACK + 3)), "estudio: seleciona o Trautonio");
    settle();
    Rect gr = d.hit_rect(Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_GRID));
    int before = st.song().tracks[3].nnotes;
    int32_t gx = gr.x + gr.w * 61 / 64 + 2, gy = gr.y + gr.h / 48 + 1;   // ultimo passo, nota mais aguda (vazia)
    click_at(s, gx, gy);
    settle();
    int after = st.song().tracks[3].nnotes;
    click_at(s, gx, gy);
    settle();
    CHECK(!gr.empty() && after == before + 1 && st.song().tracks[3].nnotes == before, "estudio: clique no piano roll cria e apaga nota");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_TRACK + 0)), "estudio: seleciona a bateria");
    settle();
    Rect dg = d.hit_rect(Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_GRID));
    int db = st.song().tracks[0].nnotes;
    click_at(s, dg.x + dg.w * 3 / 64 + 2, dg.y + dg.h * 9 / 10);          // palmas no passo 3
    settle();
    CHECK(st.song().tracks[0].nnotes == db + 1, "estudio: grade de bateria liga um passo");
    shot(s, "v71_estudio_bateria");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_TRACK + 3)), "estudio: volta ao Trautonio");
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_PLAY)), "estudio: Tocar");
    run_ms(600);
    CHECK(st.playing() && st.playhead_step() >= 0 && st.last_frames() > 44100 * 8, "estudio: toca a musica (previa renderizada e enviada ao player)");
    shot(s, "v72_estudio_trautonio");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_PLAY)), "estudio: Parar");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_STUDIO, StudioApp::C_EXPORT)), "estudio: Exportar WAV");
    settle();
    int ew = fs.resolve(st.last_export(), OmniFS::ROOT);
    CHECK(ew >= 0 && fs.node(ew).size_bytes > 44 + 44100 * 4 * 8 && kstd::starts_with(fs.node(ew).content, "RIFF"), "estudio: WAV exportado em /disco/exportados");
    if (ew >= 0) write_host("build/vitrine/estudio_exportado.wav", fs.node(ew).content, static_cast<size_t>(fs.node(ew).size_bytes));
    close_all();

    // ---------- Pipo (com teclas soltas de verdade)
    PlatformApp& pg = d.platform();
    d.focus_for_test(WIN_PLATFORM);
    run_ms(400);
    CHECK(pg.screen() == PlatformApp::TITLE, "pipo: tela de titulo");
    shot(s, "v73_pipo_titulo");
    key(Key::ENTER);
    run_ms(200);
    CHECK(pg.screen() == PlatformApp::PLAY, "pipo: Enter comeca a fase 1");
    float x0 = pg.world().px;
    host_push(make_key(Key::RIGHT)); run_ms(700);
    float x1 = pg.world().px;
    InputEvent up = make_key(Key::RIGHT); up.released = 1;
    host_push(up); run_ms(500);
    float x2 = pg.world().px;
    run_ms(300);
    CHECK(x1 > x0 + 40 && pg.release_seen() && pg.world().px - x2 < 1.0f, "pipo: anda segurando a seta e para ao soltar");
    host_push(make_key(Key::CHAR, 0, ' ')); run_ms(250);
    float yj = pg.world().py;
    InputEvent su = make_key(Key::CHAR, 0, ' '); su.released = 1;
    host_push(su); run_ms(600);
    CHECK(yj < 14 * plat::TILE - 30 && pg.world().on_ground, "pipo: pula com Espaco e volta ao chao");
    host_push(make_key(Key::RIGHT)); run_ms(900);
    shot(s, "v74_pipo_fase1");
    host_push(up); run_ms(100);
    key(Key::ESC);
    CHECK(pg.screen() == PlatformApp::PAUSE, "pipo: Esc pausa");
    key(Key::ESC);
    close_all();

    // ---------- Tempo de uso e companheiro
    d.focus_for_test(WIN_CALC);
    uint32_t c0 = d.usage().today_secs(WIN_CALC);
    run_ms(2300);
    CHECK(d.usage().today_secs(WIN_CALC) >= c0 + 2, "uso: conta o tempo do app em foco");
    close_all();
    CHECK(!d.pet().cfg.enabled, "companheiro: desligado por padrao");
    key(Key::F11, Mod::SHIFT);
    run_ms(1800);
    Companion& pet = d.pet();
    CHECK(pet.cfg.enabled && pet.active() && pet.nprints > 0, "companheiro: Shift+F11 chama o Gaspar, que anda e deixa pegadas");
    int cfgf = fs.resolve("/disco/uso/companheiro.txt", OmniFS::ROOT);
    CHECK(cfgf >= 0 && kstd::starts_with(fs.node(cfgf).content, "companheiro 1\nativo 1"), "companheiro: preferencia gravada em /disco/uso");
    pet.bring_note("Você está há 50 min no computador. Que tal uma pausa para esticar as pernas?");
    for (int i = 0; i < 900 && pet.notes_open() == 0; ++i) pet.update(pet.now + 50, Rect{0, 40, 1280, 580}, 600, 300, 0, 0, 100);
    run_ms(200);
    CHECK(pet.notes_open() == 1, "companheiro: bilhete de pausa entregue");
    shot(s, "v75_companheiro_bilhete");
    Rect xr = pet.note_close(0, 100);
    click_at(s, xr.x + xr.w / 2, xr.y + xr.h / 2);
    run_ms(100);
    CHECK(pet.notes_open() == 0, "companheiro: o × fecha o bilhete");
    int32_t pxp = static_cast<int32_t>(pet.x), pyp = static_cast<int32_t>(pet.y) - 22;
    click_at(s, pxp, pyp);
    CHECK(pet.st == Companion::FLEE, "companheiro: clicado, foge (e o clique nao vai para o que esta atras)");
    d.clear_toasts();
    d.focus_for_test(WIN_USAGE);
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_USAGE, UsageApp::C_TAB + static_cast<int32_t>(UsageApp::T_PET))), "uso: aba Companheiro");
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_USAGE, UsageApp::C_PET_KEY + 1)), "uso: muda o atalho para Shift+F12");
    settle();
    shot(s, "v76_tempo_de_uso_companheiro");
    key(Key::F11, Mod::SHIFT);
    CHECK(pet.cfg.enabled, "companheiro: Shift+F11 nao faz mais nada");
    key(Key::F12, Mod::SHIFT);
    run_ms(100);
    CHECK(!pet.cfg.enabled, "companheiro: Shift+F12 dispensa o Gaspar");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_USAGE, UsageApp::C_TAB + static_cast<int32_t>(UsageApp::T_TODAY))), "uso: aba Hoje");
    settle();
    shot(s, "v77_tempo_de_uso_hoje");
    d.save_usage();
    int uf = fs.resolve("/disco/uso/tempo.txt", OmniFS::ROOT);
    CHECK(uf >= 0 && kstd::starts_with(fs.node(uf).content, "uso 1"), "uso: dados gravados em /disco/uso/tempo.txt");
    close_all();
}

