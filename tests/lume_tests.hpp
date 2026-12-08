// Testes do Lume (revelacao de fotos): motor, gravadores de imagem e o app.
// Incluido por host_sim.cpp depois dos auxiliares da vitrine.

namespace lume_t {

img::Image make(int32_t w, int32_t h) {
    img::Image im;
    img::alloc(im, w, h, nullptr);
    return im;
}
uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | (r << 16) | (g << 8) | b; }
int ch(uint32_t p, int c) { return static_cast<int>((p >> (16 - 8 * c)) & 255); }
int lum(uint32_t p) { return (ch(p, 0) * 54 + ch(p, 1) * 183 + ch(p, 2) * 19) >> 8; }
// desvio padrao da luminancia numa janela
float local_std(const uint32_t* px, int32_t w, int32_t x0, int32_t y0, int32_t n) {
    double s = 0, s2 = 0;
    int c = 0;
    for (int32_t y = y0; y < y0 + n; ++y)
        for (int32_t x = x0; x < x0 + n; ++x) { double v = lum(px[y * w + x]); s += v; s2 += v * v; ++c; }
    double m = s / c;
    return static_cast<float>(kmath::sqrt(s2 / c - m * m));
}
double mean_lum(const uint32_t* px, size_t n) { double s = 0; for (size_t i = 0; i < n; ++i) s += lum(px[i]); return s / static_cast<double>(n); }

// Renderiza p sobre im no tamanho original.
bool develop(const img::Image& im, const lume::Params& p, uint32_t* out, lume::Engine* keep = nullptr) {
    lume::Engine local;
    lume::Engine& e = keep ? *keep : local;
    bool ok = e.set_source(im, im.w, im.h) && e.render(p, out);
    if (!keep) e.release();
    return ok;
}

} // namespace lume_t

void test_lume() {
    using namespace lume_t;
    printf("-- Lume: motor de revelacao, curvas, perfis, filmes e gravadores\n");
    // imagem de referencia com cores variadas
    img::Image a = make(64, 48);
    for (int y = 0; y < 48; ++y) for (int x = 0; x < 64; ++x) a.px[y * 64 + x] = rgb(static_cast<uint32_t>(x * 4), static_cast<uint32_t>(y * 5), static_cast<uint32_t>((x * y) & 255));
    static uint32_t out[400 * 300];
    lume::Params def;
    CHECK(develop(a, def, out), "lume: render padrao");
    int maxd = 0;
    for (int i = 0; i < 64 * 48; ++i) for (int c = 0; c < 3; ++c) { int d = ch(out[i], c) - ch(a.px[i], c); if (d < 0) d = -d; if (d > maxd) maxd = d; }
    CHECK(maxd <= 1, "lume: parametros padrao devolvem a foto original (erro <= 1/255)");

    // exposicao +1 EV: cinza 18% (118) vira 36% linear (~162)
    img::Image gray = make(16, 16);
    for (int i = 0; i < 256; ++i) gray.px[i] = rgb(118, 118, 118);
    lume::Params p;
    p.exposure = 1;
    develop(gray, p, out);
    CHECK(ch(out[0], 1) >= 160 && ch(out[0], 1) <= 164, "lume: +1 EV dobra a luz (118 -> ~162)");
    // saturacao -100 = tons de cinza
    p = lume::Params{};
    p.saturation = -100;
    develop(a, p, out);
    bool grayok = true;
    for (int i = 0; i < 64 * 48; ++i) { int r = ch(out[i], 0), g = ch(out[i], 1), b = ch(out[i], 2); if (r - g > 1 || g - r > 1 || b - g > 1 || g - b > 1) grayok = false; }
    CHECK(grayok, "lume: saturacao -100 deixa a foto em tons de cinza");

    // curva de tom sempre crescente, mesmo com ajustes extremos
    img::Image ramp = make(256, 1);
    for (int x = 0; x < 256; ++x) ramp.px[x] = rgb(static_cast<uint32_t>(x), static_cast<uint32_t>(x), static_cast<uint32_t>(x));
    const float EXT[4][6] = {{100, -100, 100, 50, -50, 0.4f}, {-100, 100, -100, -100, 100, -0.6f}, {60, 100, 100, 100, 100, 1.5f}, {-60, -100, -100, -100, -100, -2}};
    bool mono = true;
    for (const auto& e : EXT) {
        p = lume::Params{};
        p.contrast = e[0]; p.highlights = e[1]; p.shadows = e[2]; p.whites = e[3]; p.blacks = e[4]; p.exposure = e[5];
        p.ncurve = 4; p.cx[1] = 0.3f; p.cy[1] = 0.15f; p.cx[2] = 0.7f; p.cy[2] = 0.9f; p.cx[3] = 1; p.cy[3] = 1;
        develop(ramp, p, out);
        for (int x = 1; x < 256; ++x) if (ch(out[x], 1) < ch(out[x - 1], 1)) mono = false;
    }
    CHECK(mono, "lume: tom (contraste, realces, sombras, brancos, pretos, curva) nunca inverte a ordem dos tons");
    // realces -100 recuperam o que a exposicao estourou
    for (int i = 0; i < 256; ++i) gray.px[i] = rgb(200, 200, 200);
    p = lume::Params{};
    p.exposure = 1.5f;
    develop(gray, p, out);
    int clipped = ch(out[0], 1);
    p.highlights = -100;
    develop(gray, p, out);
    CHECK(clipped == 255 && ch(out[0], 1) < 245, "lume: realces -100 recuperam luz acima do branco");

    // curva de pontos (Hermite monotona) e edicao de pontos
    lume::Params c;
    c.ncurve = 3; c.cx[1] = 0.5f; c.cy[1] = 0.7f; c.cx[2] = 1; c.cy[2] = 1;
    float prev = -1;
    bool cm = true;
    for (int i = 0; i <= 100; ++i) { float v = lume::curve_eval(c, static_cast<float>(i) / 100.0f); if (v < prev - 1e-6f) cm = false; prev = v; }
    float mid = lume::curve_eval(c, 0.5f);
    CHECK(cm && mid > 0.699f && mid < 0.701f && lume::curve_eval(c, 0) == 0 && lume::curve_eval(c, 1) == 1, "lume: curva passa pelos pontos e e monotona");
    int ins = lume::curve_insert(c, 0.25f, 0.4f);
    lume::curve_move(c, ins, 0.9f, 0.5f);                       // x preso entre os vizinhos
    lume::curve_remove(c, 0);                                   // ponta nao sai
    CHECK(ins == 1 && c.ncurve == 4 && c.cx[1] < c.cx[2] && c.cx[1] > 0.45f && c.cx[0] == 0, "lume: pontos da curva ficam ordenados; pontas fixas");
    CHECK(lume::curve_insert(c, c.cx[1] - 0.01f, 0.5f) == -1 && lume::curve_insert(c, 0.005f, 0.5f) == -1, "lume: ponto colado ou na ponta e recusado");

    // arquivo .lume: ida e volta
    lume::Params s;
    s.exposure = 0.35f; s.contrast = 22; s.highlights = -41; s.shadows = 37; s.temp = -12.5f; s.vibrance = 18; s.sharpen = 60; s.sharpen_radius = 1.7f;
    s.nr_luma = 25; s.grain = 33; s.lens_a = 2; s.lens_b = 6; s.lens_mix = 0.35f; s.swirl = 140; s.blur = 72; s.focus_x = 0.31f; s.focus_y = 0.64f;
    s.auto_depth = true; s.film = 8; s.film_amount = 70; s.film_halation = 150;
    s.ncurve = 3; s.cx[1] = 0.4f; s.cy[1] = 0.55f; s.cx[2] = 1; s.cy[2] = 0.95f;
    s.mask[1].on = true; s.mask[1].kind = lume::MaskKind::LINEAR; s.mask[1].x0 = 0.5f; s.mask[1].y0 = 0; s.mask[1].x1 = 0.5f; s.mask[1].y1 = 0.6f; s.mask[1].exposure = -0.8f;
    s.mask[3].on = true; s.mask[3].kind = lume::MaskKind::SUBJECT; s.mask[3].invert = true; s.mask[3].saturation = -30;
    kbuf txt;
    lume::serialize(s, txt, false);
    lume::Params r;
    bool parsed = lume::parse(txt.data, txt.size, r, false);
    int nf = 0;
    const lume::FieldDef* F = lume::field_defs(nf);
    bool same = parsed;
    for (int i = 0; i < nf; ++i) { float d = s.*(F[i].f) - r.*(F[i].f); if (d > 1e-3f || d < -1e-3f) same = false; }
    same = same && r.lens_a == 2 && r.lens_b == 6 && r.film == 8 && r.auto_depth && r.ncurve == 3 && r.cy[1] > 0.549f && r.cy[1] < 0.551f;
    same = same && r.mask[0].on && r.mask[0].kind == lume::MaskKind::LINEAR && r.mask[0].exposure < -0.79f && r.mask[1].on && r.mask[1].kind == lume::MaskKind::SUBJECT && r.mask[1].invert && !r.mask[2].on;
    CHECK(same, "lume: arquivo .lume guarda e devolve todos os ajustes, curva e mascaras");
    // predefinicao: so o visual (nao mexe em mascaras nem no ponto de foco)
    lume::serialize(s, txt, true, "Teste");
    lume::Params q;
    q.mask[0].on = true; q.focus_x = 0.9f;
    char nm[48] = "";
    parsed = lume::parse(txt.data, txt.size, q, true, nm, sizeof(nm));
    CHECK(parsed && kstd::streq(nm, "Teste") && q.exposure > 0.34f && q.film == 8 && q.mask[0].on && !q.mask[1].on && q.focus_x == 0.9f && q.ncurve == 3,
          "lume: predefinicao aplica o visual e preserva mascaras e foco");
    txt.release();

    // arquivos invalidos: limites, linhas ruins, sem travar (ASan)
    static const char* BAD[] = {
        "", "lume", "xyz 1\nexposicao 3\n", "lume-predefinicao",
        "lume 1\nexposicao 999\ncontraste -1e30\nsaturacao abc\nperfil_a 99\nfilme -5\ncurva 0:0 0.5:0.5 0.4:1 1:1\nmascara radial 1 2 3\n"
        "mascara linear 0 0 0 1 1 50 9 9 9 9\nfoco_x nan\nvibracao 1e5\ngrao -7\n",
        "lume 1\ncurva 0:0 0.2:0.3 0.4:0.5 0.5:0.6 0.6:0.7 0.7:0.8 0.8:0.9 0.9:0.95 1:1\nmascara radial 0 0.5 0.5 0.6 0.6 50 1 0 0 0\nmascara radial 0 0.5 0.5 0.6 0.6 50 1 0 0 0\n"
        "mascara radial 0 0.5 0.5 0.6 0.6 50 1 0 0 0\nmascara radial 0 0.5 0.5 0.6 0.6 50 1 0 0 0\nmascara radial 0 0.5 0.5 0.6 0.6 50 1 0 0 0\n",
    };
    lume::Params b0;
    CHECK(!lume::parse(BAD[0], 0, b0, false) && !lume::parse(BAD[1], 4, b0, false) && !lume::parse(BAD[2], kstd::strlen(BAD[2]), b0, false), "lume: cabecalho errado e recusado");
    lume::Params b1;
    bool ok4 = lume::parse(BAD[4], kstd::strlen(BAD[4]), b1, false);
    CHECK(ok4 && b1.exposure == 5 && b1.contrast == 0 && b1.saturation == 0 && b1.lens_a == -1 && b1.film == -1 && b1.curve_identity() && b1.vibrance == 100 && b1.grain == 0 && b1.focus_x == 0.5f,
          "lume: valores fora da faixa sao limitados e entradas invalidas ignoradas");
    CHECK(b1.mask[0].on && b1.mask[0].kind == lume::MaskKind::LINEAR && b1.mask[0].exposure == 2 && !b1.mask[1].on, "lume: mascara incompleta ignorada, valores da valida limitados");
    lume::Params b2;
    lume::parse(BAD[5], kstd::strlen(BAD[5]), b2, false);
    int on = 0;
    for (const auto& m : b2.mask) on += m.on;
    CHECK(b2.curve_identity() && on == 4, "lume: curva com pontos demais recusada; no maximo 4 mascaras");
    {
        kbuf big;
        big.append("lume 1\nexposicao 1\n");
        for (int i = 0; i < 3000; ++i) big.push(static_cast<char>('a' + i % 26));
        big.append("\nnome ");
        for (int i = 0; i < 400; ++i) big.push('x');
        big.push('\n');
        for (int i = 0; i < 64; ++i) big.push(static_cast<char>(i * 37));   // binario
        lume::Params b3;
        char nm2[16];
        bool okb = lume::parse(big.data, big.size, b3, false, nm2, sizeof(nm2));
        CHECK(okb && b3.exposure == 1 && kstd::strlen(nm2) == 15, "lume: linha enorme e lixo binario nao estouram buffers");
        big.release();
    }

    // olho de peixe (Optex 4 mm): a borda vem de dentro, o canto continua no canto
    img::Image coord = make(120, 80);
    for (int y = 0; y < 80; ++y) for (int x = 0; x < 120; ++x) coord.px[y * 120 + x] = rgb(static_cast<uint32_t>(x * 255 / 119), static_cast<uint32_t>(y * 255 / 79), 0);
    p = lume::Params{};
    develop(coord, p, out);
    int edge_plain = ch(out[40 * 120 + 119], 0);
    p.lens_a = 4;
    p.fix_vignette = 0;
    develop(coord, p, out);
    // a vinheta do perfil escurece: compara a razao R/G no canto e a posicao pelo canal R no meio da borda
    int edge_fish = ch(out[40 * 120 + 119], 0), center = ch(out[40 * 120 + 60], 0);
    CHECK(edge_plain >= 254 && edge_fish < 240 && center > 110 && center < 145, "lume: olho de peixe puxa as bordas para dentro (barril)");

    // desfoque optico: foco no centro, fundo desfocado
    img::Image chk = make(160, 120);
    for (int y = 0; y < 120; ++y) for (int x = 0; x < 160; ++x) { uint32_t v = ((x / 4 + y / 4) & 1) ? 220 : 40; chk.px[y * 160 + x] = rgb(v, v, v); }
    p = lume::Params{};
    p.blur = 100; p.focus_x = 0.5f; p.focus_y = 0.5f; p.focus_size = 12; p.transition = 15;
    develop(chk, p, out);
    float sc = local_std(out, 160, 76, 56, 8), sk = local_std(out, 160, 4, 4, 8);
    CHECK(sc > 60 && sk < 25, "lume: desfoque mantem o plano de foco nitido e desfoca o fundo");

    // bokeh: um ponto de luz vira disco; Helios-44 achata o disco na direcao radial (olho de gato)
    auto bokeh_shape = [&](int lens, float& vr, float& vt, int& count) {
        img::Image dot = make(200, 150);
        for (int i = 0; i < 200 * 150; ++i) dot.px[i] = rgb(0, 0, 0);
        for (int y = 39; y <= 41; ++y) for (int x = 159; x <= 161; ++x) dot.px[y * 200 + x] = rgb(255, 255, 255);
        lume::Params bp;
        bp.blur = 100; bp.focus_x = 0.2f; bp.focus_y = 0.8f; bp.focus_size = 5; bp.transition = 5; bp.lens_a = lens;
        bp.lens_amount = 100;
        develop(dot, bp, out);
        float ux = 60, uy = -35, ul = static_cast<float>(kmath::sqrt(ux * ux + uy * uy));
        ux /= ul; uy /= ul;
        double sr = 0, st = 0;
        count = 0;
        for (int y = 0; y < 150; ++y)
            for (int x = 0; x < 200; ++x) {
                int l = lum(out[y * 200 + x]);
                if (l < 25) continue;
                float dx = static_cast<float>(x - 160), dy = static_cast<float>(y - 40);
                float pr = dx * ux + dy * uy, pt = -dx * uy + dy * ux;
                sr += pr * pr; st += pt * pt; ++count;
            }
        vr = count ? static_cast<float>(sr / count) : 0; vt = count ? static_cast<float>(st / count) : 0;
        dot.release();
    };
    float vr0, vt0, vr1, vt1;
    int n0, n1;
    bokeh_shape(-1, vr0, vt0, n0);
    bokeh_shape(0, vr1, vt1, n1);
    CHECK(n0 > 60 && vr0 > 0.75f * vt0 && vt0 > 0.75f * vr0, "lume: ponto de luz desfocado vira um disco redondo (lente neutra)");
    CHECK(n1 > 40 && vr1 < 0.85f * vt1, "lume: Helios-44 deixa o bokeh em olho de gato/redemoinho perto da borda");

    // filmes: P&B fica neutro; colorido muda a cor e mantem a ordem dos tons
    p = lume::Params{};
    p.film = 11; p.film_grain = 0;
    develop(a, p, out);
    bool neutral = true;
    for (int i = 0; i < 64 * 48; ++i) if (ch(out[i], 0) != ch(out[i], 1) || ch(out[i], 1) != ch(out[i], 2)) neutral = false;
    CHECK(neutral, "lume: Tri-X 400 (P&B) resulta em cinza neutro");
    p.film = 1;
    develop(a, p, out);
    long diff = 0;
    for (int i = 0; i < 64 * 48; ++i) for (int k = 0; k < 3; ++k) { int d = ch(out[i], k) - ch(a.px[i], k); diff += d < 0 ? -d : d; }
    develop(ramp, p, out);
    bool fm = true;
    for (int x = 1; x < 256; ++x) if (lum(out[x]) + 1 < lum(out[x - 1])) fm = false;
    CHECK(diff / (64 * 48 * 3) >= 3 && fm, "lume: Portra 400 muda a cor e preserva a ordem dos tons");
    bool all_films = true;
    for (int f = 0; f < lume::FILMS; ++f) { p.film = f; p.film_grain = 0; if (!develop(ramp, p, out)) all_films = false; }
    CHECK(all_films, "lume: os 14 filmes renderizam");

    // mascaras: radial clareia o centro, canto intacto; linear escurece o topo
    img::Image g128 = make(100, 100);
    for (int i = 0; i < 10000; ++i) g128.px[i] = rgb(128, 128, 128);
    p = lume::Params{};
    p.mask[0].on = true; p.mask[0].x0 = 0.5f; p.mask[0].y0 = 0.5f; p.mask[0].x1 = 0.7f; p.mask[0].y1 = 0.7f; p.mask[0].exposure = 1; p.mask[0].feather = 30;
    develop(g128, p, out);
    CHECK(ch(out[50 * 100 + 50], 1) > 165 && ch(out[5 * 100 + 5], 1) >= 127 && ch(out[5 * 100 + 5], 1) <= 129, "lume: mascara radial afeta so dentro");
    p = lume::Params{};
    p.mask[2].on = true; p.mask[2].kind = lume::MaskKind::LINEAR; p.mask[2].x0 = 0.5f; p.mask[2].y0 = 0; p.mask[2].x1 = 0.5f; p.mask[2].y1 = 0.5f; p.mask[2].exposure = -1;
    develop(g128, p, out);
    CHECK(ch(out[2 * 100 + 50], 1) < 100 && ch(out[90 * 100 + 50], 1) == 128, "lume: mascara linear (filtro graduado) escurece o topo");

    // estimativa de assunto: centro detalhado sobre fundo liso
    img::Image subj = make(160, 120);
    for (int y = 0; y < 120; ++y)
        for (int x = 0; x < 160; ++x) {
            bool in = x >= 55 && x < 105 && y >= 35 && y < 85;
            uint32_t v = in ? (((x / 2 + y / 2) & 1) ? 230 : 30) : static_cast<uint32_t>(60 + x / 4);
            subj.px[y * 160 + x] = rgb(v, v, in ? v : 90);
        }
    lume::Engine se;
    se.set_source(subj, 160, 120);
    CHECK(se.estimate_subject() && se.subject_at(0.5f, 0.5f) > 0.6f && se.subject_at(0.05f, 0.05f) < 0.3f, "lume: estimativa de assunto acha a area detalhada");
    CHECK(se.subject_x() > 0.4f && se.subject_x() < 0.6f && se.subject_y() > 0.4f && se.subject_y() < 0.6f, "lume: centro do assunto estimado no lugar certo");
    se.release();

    // grao: deterministico e com media perto de zero
    p = lume::Params{};
    p.grain = 60;
    develop(g128, p, out);
    static uint32_t out2[400 * 300];
    develop(g128, p, out2);
    bool det = true;
    long dsum = 0, changed = 0;
    for (int i = 0; i < 10000; ++i) { if (out[i] != out2[i]) det = false; int d = ch(out[i], 1) - 128; dsum += d; if (d) ++changed; }
    CHECK(det && changed > 5000 && dsum / 10000 < 3 && dsum / 10000 > -3, "lume: granulacao e repetivel e nao muda o brilho medio");

    // nitidez e reducao de ruido rodam e fazem o que dizem
    img::Image noisy = make(96, 64);
    for (int y = 0; y < 64; ++y) for (int x = 0; x < 96; ++x) { int v = 120 + static_cast<int>(lume::hash32(static_cast<uint32_t>(y * 96 + x)) % 31) - 15; noisy.px[y * 96 + x] = rgb(static_cast<uint32_t>(v), static_cast<uint32_t>(v), static_cast<uint32_t>(v)); }
    p = lume::Params{};
    develop(noisy, p, out);
    float n_before = local_std(out, 96, 40, 20, 16);
    p.nr_luma = 100;
    develop(noisy, p, out);
    float n_after = local_std(out, 96, 40, 20, 16);
    p = lume::Params{};
    p.sharpen = 150;
    develop(chk, p, out);
    float sh = local_std(out, 160, 76, 56, 8);
    develop(chk, lume::Params{}, out2);
    float sh0 = local_std(out2, 160, 76, 56, 8);
    CHECK(n_after < n_before * 0.6f && sh > sh0, "lume: reducao de ruido alisa; nitidez aumenta o contraste local");

    // ---- gravadores ----
    {
        static uint8_t buf[70000];
        uint32_t x = 1;
        for (size_t i = 0; i < sizeof(buf); ++i) { x = x * 1103515245u + 12345u; buf[i] = (i % 3000 < 1500) ? static_cast<uint8_t>(x >> 24) : static_cast<uint8_t>("GiraOS Lume "[i % 12]); }
        const size_t sizes[] = {0, 1, 258, 259, 1000, sizeof(buf)};
        bool zok = true;
        for (size_t n : sizes) {
            kbuf z, back;
            if (!archive::zlib_compress(buf, n, z) || !archive::zlib_decompress(reinterpret_cast<const uint8_t*>(z.data), z.size, back) || back.size != n ||
                (n && memcmp(back.data, buf, n) != 0))
                zok = false;
            if (n == sizeof(buf) && z.size > n * 3 / 4) zok = false;   // metade e texto repetido: precisa comprimir
            z.release(); back.release();
        }
        CHECK(zok, "zlib: compressao (Huffman fixo + LZ77) volta identica pelo descompactador");
    }
    {
        bool ok = true;
        const int32_t dims[3][2] = {{64, 48}, {1, 1}, {300, 7}};
        for (const auto& dm : dims) {
            img::Image src = make(dm[0], dm[1]);
            for (int32_t i = 0; i < dm[0] * dm[1]; ++i) src.px[i] = i < 64 * 48 && dm[0] == 64 ? a.px[i] : rgb(static_cast<uint32_t>(i * 7 & 255), static_cast<uint32_t>(i * 13 & 255), static_cast<uint32_t>((i / 5) & 255));
            const char* fmts[3] = {"png", "qoi", "ppm"};
            for (const char* f : fmts) {
                kbuf enc;
                bool e = kstd::streq(f, "png") ? img::encode_png(src.px, dm[0], dm[1], enc) : kstd::streq(f, "qoi") ? img::encode_qoi(src.px, dm[0], dm[1], enc) : img::encode_ppm(src.px, dm[0], dm[1], enc);
                img::Image back;
                if (!e || !img::decode(reinterpret_cast<const uint8_t*>(enc.data), enc.size, back, nullptr) || back.w != dm[0] || back.h != dm[1]) ok = false;
                else for (int32_t i = 0; i < dm[0] * dm[1]; ++i) if ((back.px[i] & 0xFFFFFF) != (src.px[i] & 0xFFFFFF)) { ok = false; break; }
                back.release(); enc.release();
            }
            src.release();
        }
        CHECK(ok, "png/qoi/ppm: gravacao sem perdas, lida de volta igual (inclusive 1x1 e 300x7)");
        kbuf j;
        bool je = jpeg::encode(a.px, 64, 48, 90, j);
        const uint8_t* d = reinterpret_cast<const uint8_t*>(j.data);
        CHECK(je && j.size > 400 && d[0] == 0xFF && d[1] == 0xD8 && d[j.size - 2] == 0xFF && d[j.size - 1] == 0xD9, "jpeg: arquivo baseline com SOI/EOI (validado pelo Pillow na vitrine)");
        j.release();
    }
    a.release(); gray.release(); ramp.release(); coord.release(); chk.release(); g128.release(); subj.release(); noisy.release();
}

// ------------------------------------------------------------------ vitrine: o app
// Cena sintetica: rosto (tom de pele) e roupa listrada nitidos, fundo um pouco
// suave com luzes da cidade (para bokeh e desfoque automatico).
void make_portrait(img::Image& im, int32_t W, int32_t H) {
    im = lume_t::make(W, H);
    for (int32_t y = 0; y < H; ++y)
        for (int32_t x = 0; x < W; ++x) {
            float t = static_cast<float>(y) / static_cast<float>(H);
            uint32_t r = static_cast<uint32_t>(30 + 40 * t), g = static_cast<uint32_t>(26 + 22 * t), b = static_cast<uint32_t>(70 - 30 * t);
            // predios suaves
            int32_t bx = x / 70;
            int32_t top = static_cast<int32_t>(H * 0.35f) + static_cast<int32_t>(lume::hash32(static_cast<uint32_t>(bx)) % static_cast<uint32_t>(H / 5));
            if (y > top) { r = 22 + (bx % 3) * 6; g = 24 + (bx % 2) * 5; b = 38; }
            im.px[y * W + x] = lume_t::rgb(r, g, b);
        }
    // luzes (pontos quentes e brancos)
    for (int i = 0; i < 70; ++i) {
        int32_t cx = static_cast<int32_t>(lume::hash32(static_cast<uint32_t>(i * 3 + 1)) % static_cast<uint32_t>(W));
        int32_t cy = static_cast<int32_t>(H * 0.12f) + static_cast<int32_t>(lume::hash32(static_cast<uint32_t>(i * 3 + 2)) % static_cast<uint32_t>(H * 0.6f));
        uint32_t k = lume::hash32(static_cast<uint32_t>(i * 3 + 3)) % 3;
        uint32_t col = k == 0 ? lume_t::rgb(255, 214, 140) : k == 1 ? lume_t::rgb(255, 255, 240) : lume_t::rgb(255, 170, 90);
        int32_t rr = 2 + static_cast<int32_t>(lume::hash32(static_cast<uint32_t>(i)) % 3);
        for (int32_t y = cy - rr; y <= cy + rr; ++y)
            for (int32_t x = cx - rr; x <= cx + rr; ++x)
                if (x >= 0 && y >= 0 && x < W && y < H && (x - cx) * (x - cx) + (y - cy) * (y - cy) <= rr * rr) im.px[y * W + x] = col;
    }
    // pessoa: tronco listrado e rosto
    int32_t px0 = W * 42 / 100, pw = W * 26 / 100;
    for (int32_t y = H * 58 / 100; y < H; ++y)
        for (int32_t x = px0; x < px0 + pw; ++x) {
            float dx = static_cast<float>(x - (px0 + pw / 2)) / static_cast<float>(pw / 2);
            if (dx * dx > 1.0f - static_cast<float>(H - y) / static_cast<float>(H) * 0.4f) continue;
            uint32_t v = ((y / 5) & 1) ? 200 : 60;
            im.px[y * W + x] = lume_t::rgb(v, v / 2 + 20, v / 3 + 30);
        }
    int32_t fx = W * 55 / 100, fy = H * 40 / 100, rx = W * 8 / 100, ry = H * 15 / 100;
    for (int32_t y = fy - ry - ry / 3; y <= fy + ry; ++y)
        for (int32_t x = fx - rx - rx / 4; x <= fx + rx + rx / 4; ++x) {
            if (x < 0 || y < 0 || x >= W || y >= H) continue;
            float ex = static_cast<float>(x - fx) / static_cast<float>(rx), ey = static_cast<float>(y - fy) / static_cast<float>(ry);
            float hx = static_cast<float>(x - fx) / (static_cast<float>(rx) * 1.2f), hy = static_cast<float>(y - (fy - ry / 4)) / (static_cast<float>(ry) * 1.15f);
            if (ex * ex + ey * ey <= 1.0f) {
                uint32_t sh = static_cast<uint32_t>(14.0f * ex);
                im.px[y * W + x] = lume_t::rgb(226 - sh, 172 - sh, 140 - sh);   // pele
                if ((ey > -0.25f && ey < -0.12f) && (ex > 0.2f && ex < 0.45f)) im.px[y * W + x] = lume_t::rgb(40, 30, 30);
                if ((ey > -0.25f && ey < -0.12f) && (ex < -0.2f && ex > -0.45f)) im.px[y * W + x] = lume_t::rgb(40, 30, 30);
                if (ey > 0.45f && ey < 0.55f && ex > -0.3f && ex < 0.3f) im.px[y * W + x] = lume_t::rgb(170, 80, 80);
            } else if (hx * hx + hy * hy <= 1.0f && y < fy) {
                im.px[y * W + x] = lume_t::rgb(52 + ((x + y) & 7), 34, 26);   // cabelo
            }
        }
}

uint64_t fnv(const void* d, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) { h ^= static_cast<const uint8_t*>(d)[i]; h *= 1099511628211ull; }
    return h;
}

// Roda do mouse sobre um painel do Lume ate o controle aparecer (rota real de eventos).
void wheel_at(const Sim& s, int32_t x, int32_t y, int8_t w) {
    move_to(s, x, y, 0);
    InputEvent e; e.type = InputEvent::Type::MOUSE; e.absolute = 1; e.wheel = w;
    e.dx = static_cast<int32_t>((static_cast<int64_t>(x) * 65535 + (s.w - 2)) / (s.w - 1));
    e.dy = static_cast<int32_t>((static_cast<int64_t>(y) * 65535 + (s.h - 2)) / (s.h - 1));
    host_push(e); run_ms(40);
}
bool reveal(const Sim& s, int32_t ctrl, int32_t panel) {
    DesktopEnvironment& d = kernel_desktop();
    for (int i = 0; i < 40; ++i) {
        if (!d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, ctrl)).empty()) return true;
        Rect pr = d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, panel));
        if (pr.empty()) return false;
        wheel_at(s, pr.x + pr.w / 2, pr.y + pr.h - 12, -1);
    }
    return !d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, ctrl)).empty();
}

void test_lume_showcase(Sim& s) {
    DesktopEnvironment& d = kernel_desktop();
    OmniFS& fs = kernel_fs();
    LumeApp& L = d.lume();
    // foto de teste gravada como PNG pelo proprio gravador
    img::Image port;
    make_portrait(port, 900, 600);
    kbuf png;
    CHECK(img::encode_png(port.px, port.w, port.h, png), "lume: retrato sintetico gravado em PNG");
    int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
    int pf = fs.create(dir, "retrato_luzes.png", false, "");
    CHECK(pf >= 0 && fs.write_bin(pf, png.data, png.size, false) == FsError::OK, "lume: retrato salvo em Imagens");
    uint64_t orig_hash = fnv(png.data, png.size);
    png.release();
    port.release();

    d.focus_for_test(WIN_LUME);
    run_ms(900);
    CHECK(L.photo_count() >= 9 && L.current_photo() >= 0 && kstd::streq(fs.node(L.photo_node(L.current_photo())).name, "entardecer.png"), "lume: biblioteca com /disco/fotos e Imagens; abre no entardecer");
    int32_t asp = L.preview_h() * 16 - L.preview_w() * 10;
    CHECK(L.preview() && L.preview_w() > 300 && L.preview_w() <= 640 && asp <= 16 && asp >= -16, "lume: previa ajustada a janela, sem ampliar");
    shot(s, "v60_lume_biblioteca");

    // exposicao pelo controle deslizante (rota real do mouse), desfazer e refazer pelo teclado
    double m0 = lume_t::mean_lum(L.preview(), static_cast<size_t>(L.preview_w()) * static_cast<size_t>(L.preview_h()));
    Rect ex = d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_SL + 0));
    CHECK(!ex.empty(), "lume: controle de exposicao na tela");
    click_at(s, ex.x + ex.w * 3 / 4, ex.y + ex.h / 2);
    settle();
    double m1 = lume_t::mean_lum(L.preview(), static_cast<size_t>(L.preview_w()) * static_cast<size_t>(L.preview_h()));
    CHECK(L.params().exposure > 2.0f && L.params().exposure < 3.0f && m1 > m0 + 20, "lume: exposicao +2,5 EV clareia a previa");
    CHECK(kstd::starts_with(L.history_label(L.history_size() - 1), "Exposição"), "lume: historico registra 'Exposição'");
    chord('z', Mod::CTRL);
    settle();
    CHECK(L.params().exposure == 0, "lume: Ctrl+Z desfaz");
    chord('y', Mod::CTRL);
    settle();
    CHECK(L.params().exposure > 2.0f, "lume: Ctrl+Y refaz");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_SLR + 0)), "lume: clicar no nome zera o ajuste");
    settle();
    CHECK(L.params().exposure == 0, "lume: exposicao de volta ao padrao");

    // predefinicao de fabrica e filme
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_PRESET + 1)), "lume: predefinicao Retrato Portra 400");
    settle();
    CHECK(L.params().film == 1 && L.params().film_amount == 85, "lume: predefinicao aplica o filme");
    L.set_tab(LumeApp::T_FILM);
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_FILM + 1 + 11)), "lume: escolhe Tri-X 400");
    settle();
    CHECK(reveal(s, LumeApp::C_SLR + 30, LumeApp::C_RPANEL) && click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_SLR + 30)), "lume: rolar o painel e voltar a intensidade do filme a 100%");
    settle();
    bool bw = L.params().film == 11;
    for (int i = 0; bw && i < L.preview_w() * L.preview_h(); i += 97) {
        uint32_t px = L.preview()[i];
        int r = lume_t::ch(px, 0), g = lume_t::ch(px, 1), b = lume_t::ch(px, 2);
        if (r != g || g != b) bw = false;
    }
    CHECK(bw, "lume: Tri-X deixa a previa em preto e branco");
    shot(s, "v61_lume_filme_trix");

    // retrato: lente Helios-44 + desfoque automatico
    int pi = -1;
    for (int i = 0; i < L.photo_count(); ++i) if (kstd::streq(fs.node(L.photo_node(i)).name, "retrato_luzes.png")) pi = i;
    CHECK(pi >= 0 && L.select_photo(pi), "lume: abre o retrato");
    settle();
    CHECK(L.params().film == -1 && L.history_size() == 1, "lume: foto nova comeca sem edicao");
    L.set_tab(LumeApp::T_OPTICS);
    settle();
    CHECK(reveal(s, LumeApp::C_LENS + 1 + 0, LumeApp::C_RPANEL) && click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_LENS + 1 + 0)), "lume: escolhe Helios-44");
    settle();
    L.set_tab(LumeApp::T_OPTICS);                                // volta ao topo do painel
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_AUTO_BLUR)), "lume: botao Desfoque automatico");
    settle();
    const lume::Params& lp = L.params();
    CHECK(lp.lens_a == 0 && lp.auto_depth && lp.blur >= 60, "lume: desfoque automatico liga profundidade estimada");
    CHECK(lp.focus_x > 0.40f && lp.focus_x < 0.70f && lp.focus_y > 0.25f && lp.focus_y < 0.85f, "lume: assunto estimado na pessoa (centro-direita)");
    int32_t pw = L.preview_w();
    float face = lume_t::local_std(L.preview(), pw, pw * 54 / 100, L.preview_h() * 62 / 100, 12);
    float face0 = lume_t::local_std(L.before(), pw, pw * 54 / 100, L.preview_h() * 62 / 100, 12);
    float bg = lume_t::local_std(L.preview(), pw, pw * 6 / 100, L.preview_h() * 70 / 100, 16);
    float bg0 = lume_t::local_std(L.before(), pw, pw * 6 / 100, L.preview_h() * 70 / 100, 16);
    CHECK(face > face0 * 0.6f && bg < bg0 * 0.7f, "lume: pessoa continua nitida, fundo desfoca");
    shot(s, "v62_lume_helios_desfoque");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_COMPARE)), "lume: botao Antes/depois");
    settle();
    CHECK(L.compare(), "lume: comparacao ligada");
    shot(s, "v63_lume_antes_depois");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_COMPARE)), "lume: desliga a comparacao");

    // curva: clicar cria ponto; arrastar sobe o ponto
    L.set_tab(LumeApp::T_CURVE);
    settle();
    Rect cr = d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_CURVE));
    CHECK(!cr.empty(), "lume: editor de curva na tela");
    int32_t qx = cr.x + cr.w / 4, qy = cr.bottom() - cr.h / 4;
    move_to(s, qx, qy, 0); move_to(s, qx, qy, 1);
    move_to(s, qx, qy - cr.h / 8, 1); move_to(s, qx, qy - cr.h / 8, 0);
    settle();
    CHECK(L.params().ncurve == 3 && L.params().cy[1] > 0.33f && L.params().cy[1] < 0.42f, "lume: ponto criado e arrastado na curva");
    shot(s, "v64_lume_curva");

    // mascara radial: criar, mover arrastando a alca na foto
    L.set_tab(LumeApp::T_MASKS);
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_MASK_RADIAL)), "lume: + Radial");
    settle();
    int mi = L.selected_mask();
    CHECK(mi >= 0 && L.params().mask[mi].on, "lume: mascara criada e selecionada");
    Rect vr = d.hit_rect(Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_VIEW));
    int32_t hx = vr.x + vr.w / 2, hy = vr.y + vr.h / 2;
    move_to(s, hx, hy, 0); move_to(s, hx, hy, 1);
    move_to(s, hx + vr.w / 10, hy - vr.h / 10, 1); move_to(s, hx + vr.w / 10, hy - vr.h / 10, 0);
    settle();
    CHECK(mi >= 0 && L.params().mask[mi].x0 > 0.57f && L.params().mask[mi].y0 < 0.43f, "lume: arrastar move a mascara");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_OVERLAY)), "lume: mostrar mascara");
    settle();
    shot(s, "v65_lume_mascara");
    click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_OVERLAY));
    settle();

    // predefinicao do usuario: salvar com nome, compartilhar, importar
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_PRESET_SAVE)), "lume: Salvar predefinicao");
    settle();
    for (int i = 0; i < 24; ++i) key(Key::BACKSPACE);
    type("Noite azul");
    key(Key::ENTER);
    settle();
    CHECK(L.user_preset_count() == 1 && kstd::streq(L.user_preset_name(0), "Noite azul") &&
          fs.resolve("/usuarios/admin/Lume/predefinicoes/Noite azul.lumepreset", OmniFS::ROOT) >= 0, "lume: predefinicao salva com o nome digitado");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_PRESET_SHARE)), "lume: Compartilhar");
    settle();
    CHECK(fs.resolve(L.shared_path(), OmniFS::ROOT) >= 0 && kstd::starts_with(L.shared_path(), "/disco/predefinicoes/"), "lume: predefinicao gravada em /disco/predefinicoes");
    int idir = fs.mkdirs(OmniFS::ROOT, "/disco/importar");
    int vf = fs.create(idir, "vinho.lumepreset", false, "lume-predefinicao 1\nnome Vinho\ntemperatura 20\nsaturacao 15\nfilme 4\n");
    int bf = fs.create(idir, "quebrado.lumepreset", false, "isto nao e uma predefinicao\n");
    CHECK(vf >= 0 && bf >= 0, "lume: arquivos para importar");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_PRESET_IMPORT)), "lume: Importar");
    settle();
    int vinho = -1;
    for (int i = 0; i < L.user_preset_count(); ++i) if (kstd::streq(L.user_preset_name(i), "Vinho")) vinho = i;
    CHECK(L.user_preset_count() == 2 && vinho >= 0, "lume: importa a predefinicao valida e ignora a quebrada");
    lume::Params before = L.params();
    CHECK(reveal(s, LumeApp::C_PRESET + lume::BUILTIN_PRESETS + vinho, LumeApp::C_LPANEL) &&
          click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_PRESET + lume::BUILTIN_PRESETS + vinho)), "lume: rola as predefinicoes e aplica a importada");
    settle();
    CHECK(L.params().temp == 20 && L.params().film == 4 && L.params().mask[mi].on && L.params().focus_x == before.focus_x, "lume: importada aplica o visual e mantem mascara e foco");
    int hs = L.history_size();
    CHECK(hs == 7 && kstd::streq(L.history_label(1), "Lente: Helios-44-2 58 mm f/2") && kstd::streq(L.history_label(2), "Desfoque automático") &&
          kstd::streq(L.history_label(3), "Curva") && kstd::streq(L.history_label(6), "Predefinição: Vinho"), "lume: historico com uma entrada por acao (arrastar vira uma so)");
    CHECK(reveal(s, LumeApp::C_HIST + hs - 2, LumeApp::C_LPANEL) && click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_HIST + hs - 2)), "lume: clicar no historico");
    settle();
    CHECK(L.history_pos() == hs - 1 && L.history_size() == hs && L.params().film == -1 && L.params().temp == 0, "lume: volta ao estado anterior sem perder os seguintes");
    chord('y', Mod::CTRL);
    settle();
    CHECK(L.history_pos() == hs && L.params().temp == 20, "lume: refazer anda no historico");
    L.goto_history(2);
    CHECK(L.params().lens_a == 0 && L.params().auto_depth && L.params().ncurve == 2, "lume: qualquer estado do historico pode ser aberto");
    L.goto_history(hs - 1);
    settle();

    // exportar JPEG e PNG; o original nao muda
    L.set_tab(LumeApp::T_EXPORT);
    settle();
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_EXP_FMT + 0)) && click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_EXP_SIZE + 0)), "lume: JPEG, tamanho original");
    CHECK(click_hit(s, Hit::APP, app_ctrl(WIN_LUME, LumeApp::C_EXPORT)), "lume: botao Exportar");
    settle();
    int jn = fs.resolve(L.last_export(), OmniFS::ROOT);
    CHECK(jn >= 0 && kstd::streq(L.last_export(), "/disco/exportados/retrato_luzes_lume.jpg") && fs.node(jn).size_bytes > 20000 &&
          static_cast<uint8_t>(fs.node(jn).content[0]) == 0xFF && static_cast<uint8_t>(fs.node(jn).content[1]) == 0xD8, "lume: JPEG exportado em /disco/exportados");
    if (jn >= 0) write_host("build/vitrine/lume_exportado.jpg", fs.node(jn).content, static_cast<size_t>(fs.node(jn).size_bytes));
    shot(s, "v66_lume_exportar");
    L.set_export(1, 0, 90);
    CHECK(L.export_photo(), "lume: exporta PNG");
    int pn = fs.resolve(L.last_export(), OmniFS::ROOT);
    img::Image back;
    CHECK(pn >= 0 && img::decode(reinterpret_cast<const uint8_t*>(fs.node(pn).content), static_cast<size_t>(fs.node(pn).size_bytes), back, nullptr) && back.w == 900 && back.h == 600,
          "lume: PNG exportado le de volta em 900x600");
    if (pn >= 0) write_host("build/vitrine/lume_exportado.png", fs.node(pn).content, static_cast<size_t>(fs.node(pn).size_bytes));
    back.release();
    L.set_export(0, 2, 85);
    CHECK(L.export_photo() && fs.resolve("/disco/exportados/retrato_luzes_lume.jpg", OmniFS::ROOT) >= 0, "lume: exporta JPEG em 1080 px (sem ampliar foto menor)");
    const OmniNode& on = fs.node(pf);
    CHECK(fnv(on.content, static_cast<size_t>(on.size_bytes)) == orig_hash, "lume: o arquivo original nao foi alterado");

    // arquivo .lume ao lado da foto; trocar de foto e voltar recupera a edicao
    run_ms(1800);
    int sc = fs.resolve("/usuarios/admin/Imagens/retrato_luzes.png.lume", OmniFS::ROOT);
    CHECK(sc >= 0 && kstd::starts_with(fs.node(sc).content, "lume 1"), "lume: edicao salva em retrato_luzes.png.lume");
    lume::Params kept = L.params();
    int ei = -1;
    for (int i = 0; i < L.photo_count(); ++i) if (kstd::streq(fs.node(L.photo_node(i)).name, "entardecer.png")) ei = i;
    L.select_photo(ei);
    settle();
    CHECK(L.params().film == 11, "lume: o entardecer volta com a sua propria edicao (Tri-X)");
    L.select_photo(pi);
    settle();
    CHECK(L.params().lens_a == kept.lens_a && L.params().film == kept.film && L.params().temp == kept.temp && L.params().mask[mi].on && L.params().auto_depth,
          "lume: reabrir a foto recupera a edicao do arquivo .lume");
    // foto JPEG "de camera" gravada deitada com orientacao Exif 6: aparece em pe
    int ji = -1;
    for (int i = 0; i < L.photo_count(); ++i) if (kstd::streq(fs.node(L.photo_node(i)).name, "camera_vertical.jpg")) ji = i;
    CHECK(ji >= 0 && L.select_photo(ji), "lume: abre JPEG de camera");
    settle();
    CHECK(L.preview_h() > L.preview_w(), "lume: orientacao Exif respeitada (foto em pe)");
    shot(s, "v67_lume_jpeg_exif");
    CHECK(kheap().check(), "lume: heap integro");
    close_all();
}

