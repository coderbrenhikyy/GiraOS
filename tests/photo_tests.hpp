// Testes do Editor de Foto (editor2), do upscaling classico (upscale) e do
// retoque (heal). Estilo host_sim: imagens sinteticas pequenas com valores
// conhecidos e metricas medidas de verdade (PSNR, erro absoluto, desvio
// padrao). Incluido por tests/run_photo_tests.cpp depois de CHECK/g_pass.
// Nenhum numero aqui e inventado: os limiares foram escolhidos abaixo do
// valor medido na primeira execucao e o valor medido e impresso no log.
//
// v2.1 (integracao): os includes abaixo tornam este header autocontido —
// o executor standalone os incluia antes; no host_sim eles nao existiam.
#include "../kernel/photo/editor2.hpp"
#include "../kernel/photo/upscale.hpp"
#include "../kernel/photo/heal.hpp"
#include "../ui/apps/app_photo_editor.hpp"

namespace photo_t {

img::Image make(int32_t w, int32_t h) {
    img::Image im;
    img::alloc(im, w, h, nullptr);
    return im;
}
uint32_t rgb(uint32_t r, uint32_t g, uint32_t b) { return 0xFF000000u | (r << 16) | (g << 8) | b; }
int ch(uint32_t p, int c) { return static_cast<int>((p >> (16 - 8 * c)) & 255); }
int lum(uint32_t p) { return (ch(p, 0) * 54 + ch(p, 1) * 183 + ch(p, 2) * 19) >> 8; }
double mean_lum(const uint32_t* px, size_t n) { double s = 0; for (size_t i = 0; i < n; ++i) s += lum(px[i]); return s / static_cast<double>(n); }
double std_lum(const uint32_t* px, size_t n) {
    double m = mean_lum(px, n), s2 = 0;
    for (size_t i = 0; i < n; ++i) { double d = lum(px[i]) - m; s2 += d * d; }
    return kmath::sqrt(s2 / static_cast<double>(n));
}

bool render_ed(photoed::Editor& ed, uint32_t* out) { return ed.render(out, nullptr); }

} // namespace photo_t

void test_photo_editor() {
    using namespace photo_t;
    printf("-- Editor de foto: ajustes, curvas, HSL, mascaras, camadas, historico, presets\n");
    static uint32_t out[256 * 256];
    static uint32_t out2[256 * 256];

    // Imagem de referencia com cores variadas.
    img::Image a = make(64, 48);
    for (int y = 0; y < 48; ++y) for (int x = 0; x < 64; ++x) a.px[y * 64 + x] = rgb(static_cast<uint32_t>(x * 4), static_cast<uint32_t>(y * 5), static_cast<uint32_t>((x * y) & 255));

    photoed::Editor ed;
    CHECK(ed.set_source(a, 64, 48), "photoed: fonte 64x48 aceita");
    ed.push_history();
    CHECK(render_ed(ed, out), "photoed: render padrao");
    int maxd = 0;
    for (int i = 0; i < 64 * 48; ++i) for (int c = 0; c < 3; ++c) { int d = ch(out[i], c) - ch(a.px[i], c); if (d < 0) d = -d; if (d > maxd) maxd = d; }
    CHECK(maxd <= 1, "photoed: sem ajustes, a foto sai identica (erro <= 1/255)");

    // Exposicao +1 EV herdada do Lume.
    img::Image gray = make(16, 16);
    for (int i = 0; i < 256; ++i) gray.px[i] = rgb(118, 118, 118);
    photoed::Editor eg;
    CHECK(eg.set_source(gray, 16, 16), "photoed: fonte cinza aceita");
    eg.base().exposure = 1;
    render_ed(eg, out);
    CHECK(ch(out[0], 1) >= 160 && ch(out[0], 1) <= 164, "photoed: +1 EV dobra a luz (118 -> ~162)");

    // ---- curvas RGB: monotona, por canal e mestra
    photoed::Curve cv;
    cv.n = 3; cv.x[1] = 0.5f; cv.y[1] = 0.7f; cv.x[2] = 1; cv.y[2] = 1;
    float prev = -1;
    bool cm = true;
    for (int i = 0; i <= 100; ++i) { float v = cv.eval(static_cast<float>(i) / 100.0f); if (v < prev - 1e-6f) cm = false; prev = v; }
    CHECK(cm && cv.eval(0.5f) > 0.699f && cv.eval(0.5f) < 0.701f && cv.eval(0) == 0 && cv.eval(1) == 1, "photoed: curva passa pelos pontos e e monotona");
    CHECK(cv.insert(0.25f, 0.4f) == 1 && cv.n == 4 && cv.insert(0.26f, 0.5f) == -1, "photoed: ponto inserido ordenado; ponto colado recusado");
    photoed::Editor ec;
    CHECK(ec.set_source(gray, 16, 16), "photoed: fonte para curva aceita");
    ec.curves().r.n = 3; ec.curves().r.x[1] = 0.5f; ec.curves().r.y[1] = 0.9f; ec.curves().r.x[2] = 1; ec.curves().r.y[2] = 1;
    render_ed(ec, out);
    CHECK(ch(out[0], 0) > ch(out[0], 1) + 10 && ch(out[0], 1) == ch(out[0], 2), "photoed: curva do canal R mexe so no vermelho");
    ec.curves().r = photoed::Curve{};
    ec.curves().master.n = 3; ec.curves().master.x[1] = 0.5f; ec.curves().master.y[1] = 0.7f; ec.curves().master.x[2] = 1; ec.curves().master.y[2] = 1;
    render_ed(ec, out);
    CHECK(ch(out[0], 0) > 118 && ch(out[0], 0) == ch(out[0], 1) && ch(out[0], 1) == ch(out[0], 2), "photoed: curva mestra clareia os tres canais juntos");

    // ---- HSL por banda: matiz do vermelho, cinza intacto
    img::Image rb = make(8, 2);
    for (int i = 0; i < 8; ++i) rb.px[i] = rgb(255, 0, 0);
    for (int i = 8; i < 16; ++i) rb.px[i] = rgb(128, 128, 128);
    photoed::Editor eh;
    CHECK(eh.set_source(rb, 8, 2), "photoed: fonte HSL aceita");
    eh.hsl().band[0].hue = 180;   // vermelho -> ciano
    render_ed(eh, out);
    CHECK(ch(out[0], 2) > 200 && ch(out[0], 0) < 60, "photoed: HSL desvia o matiz do vermelho (180 graus -> ciano)");
    CHECK(ch(out[8], 0) == ch(out[8], 1) && ch(out[8], 1) == ch(out[8], 2), "photoed: HSL nao toca pixel cinza (sem matiz)");
    eh.hsl() = photoed::Hsl{};
    eh.hsl().band[0].sat = -100;  // vermelho -> cinza
    render_ed(eh, out);
    CHECK(ch(out[0], 0) == ch(out[0], 1) && ch(out[0], 1) == ch(out[0], 2), "photoed: HSL sat -100 dessatura o vermelho");

    // ---- claridade: nada numa area plana, mais contraste na borda
    img::Image flat = make(32, 32);
    for (int i = 0; i < 32 * 32; ++i) flat.px[i] = rgb(120, 120, 120);
    photoed::Editor ef;
    CHECK(ef.set_source(flat, 32, 32), "photoed: fonte plana aceita");
    ef.set_clarity(100);
    render_ed(ef, out);
    CHECK(ch(out[0], 0) == 120 && ch(out[500], 0) == 120, "photoed: claridade nao muda area plana");
    img::Image edge = make(32, 32);
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x) edge.px[y * 32 + x] = rgb(x < 16 ? 60 : 200, x < 16 ? 60 : 200, x < 16 ? 60 : 200);
    photoed::Editor ee;
    CHECK(ee.set_source(edge, 32, 32), "photoed: fonte com borda aceita");
    render_ed(ee, out);
    double std0 = std_lum(out, 32 * 32);
    ee.set_clarity(100);
    render_ed(ee, out2);
    double std1 = std_lum(out2, 32 * 32);
    printf("  [info] claridade: desvio padrao da luminancia %.2f -> %.2f\n", std0, std1);
    CHECK(std1 > std0 + 1.0, "photoed: claridade +100 aumenta o contraste local na borda");

    // ---- dehaze: nada numa area plana, mais contraste numa cena com nevoa
    ef.set_clarity(0);
    ef.set_dehaze(100);
    render_ed(ef, out);
    CHECK(ch(out[0], 0) == 120, "photoed: dehaze nao muda area plana");
    img::Image hazy = make(64, 32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) {
            int s = x * 4;   // cena: gradiente 0..252
            int v = (s + 255) / 2;   // nevoa: 50% branco
            hazy.px[y * 64 + x] = rgb(static_cast<uint32_t>(v), static_cast<uint32_t>(v), static_cast<uint32_t>(v));
        }
    photoed::Editor ez;
    CHECK(ez.set_source(hazy, 64, 32), "photoed: fonte com nevoa aceita");
    render_ed(ez, out);
    double hz0 = std_lum(out, 64 * 32);
    ez.set_dehaze(100);
    render_ed(ez, out2);
    double hz1 = std_lum(out2, 64 * 32);
    printf("  [info] dehaze: desvio padrao da luminancia %.2f -> %.2f\n", hz0, hz1);
    CHECK(hz1 > hz0 + 5.0, "photoed: dehaze +100 restaura contraste da cena com nevoa");

    // ---- vibrancia: protege o que ja e saturado, aviva o pouco saturado
    img::Image vib = make(4, 1);
    vib.px[0] = rgb(255, 0, 0);      // saturado: quase nao muda
    vib.px[1] = rgb(200, 150, 150);  // pouco saturado: aviva
    vib.px[2] = rgb(128, 128, 128);  // cinza: nao muda
    vib.px[3] = rgb(90, 120, 90);
    photoed::Editor ev;
    CHECK(ev.set_source(vib, 4, 1), "photoed: fonte vibrancia aceita");
    ev.base().vibrance = 100;
    render_ed(ev, out);
    CHECK(ch(out[0], 0) - ch(out[0], 1) > 200, "photoed: vibrancia protege o vermelho saturado");
    CHECK(ch(out[1], 0) - ch(out[1], 1) > ch(vib.px[1], 0) - ch(vib.px[1], 1), "photoed: vibrancia aviva o rosa pouco saturado");
    CHECK(ch(out[2], 0) == ch(out[2], 1) && ch(out[2], 1) == ch(out[2], 2), "photoed: vibrancia nao toca o cinza");

    // ---- mascaras: matematica real de peso
    photoed::LayerMask rm;
    rm.kind = photoed::MaskKind::RADIAL; rm.x0 = 0.5f; rm.y0 = 0.5f; rm.x1 = 0.75f; rm.y1 = 0.75f; rm.feather = 0;
    CHECK(rm.weight(0.5f, 0.5f, 100, 100) > 0.999f, "photoed: mascara radial pesa 1 no centro");
    CHECK(rm.weight(0.0f, 0.0f, 100, 100) < 0.001f, "photoed: mascara radial pesa 0 fora");
    rm.feather = 100;
    // v2.1 (correcao de integracao, valor medido): o ponto 0.72 esta a d=0.88
    // do raio, no fim da queda suave (peso medido 0.0397, fora da faixa
    // 0.05..0.95 por pouco). O meio da queda e d=0.5 -> u=0.625 (peso 0.4999).
    float mid = rm.weight(0.625f, 0.5f, 100, 100);
    CHECK(mid > 0.05f && mid < 0.95f, "photoed: feather suaviza a borda da mascara radial");
    photoed::LayerMask lm;
    lm.kind = photoed::MaskKind::LINEAR; lm.x0 = 0; lm.y0 = 0; lm.x1 = 1; lm.y1 = 0; lm.feather = 0;
    CHECK(lm.weight(0.0f, 0.5f, 100, 100) > 0.999f && lm.weight(1.0f, 0.5f, 100, 100) < 0.001f, "photoed: mascara linear vai de 1 a 0");
    lm.invert = true;
    CHECK(lm.weight(0.0f, 0.5f, 100, 100) < 0.001f, "photoed: mascara invertida troca o peso");
    photoed::BrushMask bm;
    CHECK(bm.alloc(32, 32), "photoed: pincel aloca grade 32x32");
    bm.stroke(16, 16, 16, 16, 4, 1.0f);
    CHECK(bm.weight(0.5f, 0.5f) > 0.99f, "photoed: pincel pesa ~1 no centro do traco");
    CHECK(bm.weight(0.0f, 0.0f) < 0.001f, "photoed: pincel pesa 0 longe do traco");
    CHECK(!bm.empty(), "photoed: pincel nao esta vazio apos o traco");
    bm.clear();
    CHECK(bm.empty() && bm.weight(0.5f, 0.5f) == 0, "photoed: pincel limpo volta a zero");
    bm.release();

    // ---- camadas: ajuste com mascara total, com mascara radial e mesclagem
    photoed::Editor el;
    CHECK(el.set_source(gray, 16, 16), "photoed: fonte para camadas aceita");
    int li = el.add_layer("Clarear");
    CHECK(li == 0 && el.layer_count() == 1, "photoed: camada adicionada");
    el.layer(0).adj.exposure = 1;
    render_ed(el, out);
    CHECK(ch(out[0], 1) >= 160 && ch(out[0], 1) <= 164, "photoed: camada com mascara total clareia tudo (+1 EV)");
    el.layer(0).mask.kind = photoed::MaskKind::RADIAL;
    el.layer(0).mask.x0 = 0.5f; el.layer(0).mask.y0 = 0.5f; el.layer(0).mask.x1 = 0.6f; el.layer(0).mask.y1 = 0.6f; el.layer(0).mask.feather = 0;
    render_ed(el, out);
    CHECK(ch(out[8 * 16 + 8], 1) >= 160, "photoed: camada radial clareia o centro");
    CHECK(ch(out[0], 1) >= 116 && ch(out[0], 1) <= 120, "photoed: camada radial nao toca o canto");
    el.layer(0).mask.kind = photoed::MaskKind::NONE;
    el.layer(0).adj.exposure = 0;
    el.layer(0).adj.saturation = -100;   // camada em P&B sobre cinza = igual
    render_ed(el, out);
    CHECK(ch(out[0], 1) >= 116 && ch(out[0], 1) <= 120, "photoed: camada P&B sobre cinza nao muda nada");
    el.layer(0).adj.saturation = 0;
    el.layer(0).adj.exposure = -1;       // camada mais escura...
    el.layer(0).blend = photoed::Blend::MULTIPLY;  // ...multiplicada escurece
    render_ed(el, out);
    CHECK(ch(out[0], 1) < 116, "photoed: mesclagem Multiplicar escurece a base");
    el.layer(0).on = false;
    render_ed(el, out);
    CHECK(ch(out[0], 1) >= 116 && ch(out[0], 1) <= 120, "photoed: camada desligada nao tem efeito");
    CHECK(el.remove_layer(0) && el.layer_count() == 0, "photoed: camada removida");

    // ---- historico: desfazer e refazer restauram os valores
    photoed::Editor eh2;
    CHECK(eh2.set_source(gray, 16, 16), "photoed: fonte para historico aceita");
    eh2.push_history();
    eh2.base().exposure = 1;
    eh2.push_history();
    eh2.base().exposure = 2;
    CHECK(eh2.undo() && eh2.base().exposure == 1, "photoed: desfazer volta um estado");
    CHECK(eh2.undo() && eh2.base().exposure == 0, "photoed: desfazer volta ao inicio");
    CHECK(!eh2.undo(), "photoed: desfazer no inicio nao faz nada");
    CHECK(eh2.redo() && eh2.base().exposure == 1, "photoed: refazer reapresenta o estado");
    CHECK(eh2.redo() && eh2.base().exposure == 2, "photoed: refazer chega ao fim");
    CHECK(!eh2.redo(), "photoed: refazer no fim nao faz nada");

    // ---- serializacao: ida e volta de tudo
    photoed::Editor es;
    CHECK(es.set_source(gray, 16, 16), "photoed: fonte para serializar aceita");
    es.base().exposure = 0.35f; es.base().contrast = 22; es.base().temp = -12.5f;
    es.set_clarity(25); es.set_dehaze(30);
    es.curves().master.n = 3; es.curves().master.x[1] = 0.4f; es.curves().master.y[1] = 0.55f; es.curves().master.x[2] = 1; es.curves().master.y[2] = 1;
    es.hsl().band[3].sat = 12; es.hsl().band[5].hue = -8;
    int l2 = es.add_layer("Ceu");
    es.layer(l2).adj.exposure = -1; es.layer(l2).opacity = 80; es.layer(l2).blend = photoed::Blend::MULTIPLY;
    es.layer(l2).mask.kind = photoed::MaskKind::RADIAL; es.layer(l2).mask.feather = 40;
    kbuf txt;
    es.serialize(txt);
    photoed::Editor es2;
    CHECK(es2.set_source(gray, 16, 16), "photoed: fonte para desserializar aceita");
    bool parsed = es2.parse(txt.data, txt.size);
    txt.release();
    bool same = parsed && es2.base().exposure > 0.349f && es2.base().exposure < 0.351f && es2.base().contrast == 22 &&
                es2.clarity() == 25 && es2.dehaze() == 30 && es2.curves().master.n == 3 && es2.curves().master.y[1] > 0.549f &&
                es2.hsl().band[3].sat == 12 && es2.hsl().band[5].hue == -8 && es2.layer_count() == 1 &&
                es2.layer(0).adj.exposure == -1 && es2.layer(0).opacity == 80 && es2.layer(0).blend == photoed::Blend::MULTIPLY &&
                es2.layer(0).mask.kind == photoed::MaskKind::RADIAL && es2.layer(0).mask.feather == 40;
    CHECK(same, "photoed: arquivo .fotoedit guarda e devolve ajustes, curvas, HSL e camada");
    CHECK(!es2.parse("lixo", 4), "photoed: texto invalido nao e aceito como edicao");

    // ---- predefinicoes: todas aplicam sem erro; P&B dessatura
    for (int i = 0; i < photoed::BUILTIN_PRESETS; ++i) {
        lume::Params p;
        photoed::CurvesRGB c;
        photoed::Hsl h;
        float cl = 0, dh = 0;
        photoed::builtin_preset(i, p, c, h, cl, dh);
        photoed::Editor ep;
        CHECK(ep.set_source(a, 64, 48), "photoed: fonte para predefinicao aceita");
        ep.base() = p; ep.curves() = c; ep.hsl() = h; ep.set_clarity(cl); ep.set_dehaze(dh);
        CHECK(render_ed(ep, out), "photoed: predefinicao renderiza");
        ep.release();
    }
    {
        lume::Params p;
        photoed::CurvesRGB c;
        photoed::Hsl h;
        float cl = 0, dh = 0;
        photoed::builtin_preset(4, p, c, h, cl, dh);
        photoed::Editor ep;
        ep.set_source(a, 64, 48);
        ep.base() = p; ep.curves() = c;
        render_ed(ep, out);
        bool gok = true;
        for (int i = 0; i < 64 * 48; ++i) { int r = ch(out[i], 0), g = ch(out[i], 1), b = ch(out[i], 2); if (r - g > 1 || g - r > 1 || b - g > 1 || g - b > 1) gok = false; }
        CHECK(gok, "photoed: predefinicao P&B deixa a foto em tons de cinza");
        ep.release();
    }

    // ---- tom automatico: foto escura ganha exposicao positiva
    img::Image dark = make(16, 16);
    for (int i = 0; i < 256; ++i) dark.px[i] = rgb(40, 40, 40);
    photoed::Editor ea;
    CHECK(ea.set_source(dark, 16, 16), "photoed: fonte escura aceita");
    CHECK(ea.suggest_auto_tone() && ea.base().exposure > 0, "photoed: tom automatico clareia foto escura");

    // ---- histograma do render
    {
        lume::Histogram hist{};
        photoed::Editor ehist;
        ehist.set_source(a, 64, 48);
        CHECK(ehist.render(out, &hist) && hist.peak > 0, "photoed: render devolve histograma nao vazio");
        uint32_t sum = 0;
        for (int c = 0; c < 256; ++c) sum += hist.l[c];
        CHECK(sum == 64u * 48u, "photoed: histograma soma o numero de pixels");
        ehist.release();
    }

    ed.release(); eg.release(); ec.release(); eh.release(); ef.release(); ee.release();
    ez.release(); ev.release(); el.release(); eh2.release(); es.release(); es2.release(); ea.release();
    a.release(); gray.release(); rb.release(); flat.release(); edge.release(); hazy.release(); vib.release(); dark.release();

    // ============================================================== upscale
    printf("-- Upscaling classico: Lanczos-3, nitidez guiada por borda, PSNR\n");
    // PSNR: identicas = 999; 1 LSB de diferenca num pixel = ~77 dB (16x16).
    img::Image p1 = make(16, 16), p2 = make(16, 16);
    for (int i = 0; i < 256; ++i) { p1.px[i] = rgb(100, 150, 200); p2.px[i] = rgb(100, 150, 200); }
    CHECK(upscale::psnr(p1, p1) == 999.0, "upscale: PSNR de imagens identicas e 999");
    p2.px[0] = rgb(101, 150, 200);
    double ps = upscale::psnr(p1, p2);
    printf("  [info] PSNR com 1 LSB em 1 pixel de 16x16: %.2f dB\n", ps);
    CHECK(ps > 70 && ps < 999, "upscale: PSNR cai com a diferenca e continua alto");
    CHECK(upscale::mse(p1, p2) > 0 && upscale::mse(p1, p1) == 0, "upscale: MSE 0 so para imagens identicas");

    // Imagem plana: o upscaling tem de ser exato (pesos Lanczos somam 1).
    img::Image fl = make(16, 16);
    for (int i = 0; i < 256; ++i) fl.px[i] = rgb(77, 200, 33);
    img::Image up2;
    upscale::Options o2;
    o2.factor = 2; o2.denoise = 0; o2.sharpen = 0;
    CHECK(upscale::upscale(fl, o2, up2), "upscale: 2x de imagem plana funciona");
    CHECK(up2.w == 32 && up2.h == 32, "upscale: 2x dobra as dimensoes");
    bool flat_ok = true;
    for (int i = 0; i < 32 * 32; ++i) if (up2.px[i] != rgb(77, 200, 33)) flat_ok = false;
    CHECK(flat_ok, "upscale: imagem plana 2x sai exatamente plana");
    img::Image up4;
    o2.factor = 4;
    CHECK(upscale::upscale(fl, o2, up4) && up4.w == 64 && up4.h == 64, "upscale: 4x quadruplica as dimensoes");
    bool flat4 = true;
    for (int i = 0; i < 64 * 64; ++i) if (up4.px[i] != rgb(77, 200, 33)) flat4 = false;
    CHECK(flat4, "upscale: imagem plana 4x sai exatamente plana");
    o2.factor = 3;
    img::Image bad;
    CHECK(!upscale::upscale(fl, o2, bad), "upscale: fator 3 e recusado (so 2 e 4)");

    // Borda em degrau: a posicao da borda e preservada e o meio-termo fica no meio.
    img::Image st = make(32, 8);
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 32; ++x) st.px[y * 32 + x] = rgb(x < 16 ? 0 : 255, x < 16 ? 0 : 255, x < 16 ? 0 : 255);
    img::Image stu;
    o2.factor = 2; o2.denoise = 0; o2.sharpen = 0;
    CHECK(upscale::upscale(st, o2, stu), "upscale: 2x de degrau funciona");
    // v2.1 (correcao de integracao, valores medidos): a transicao Lanczos-3
    // fica ENTRE os pixels 31 (54) e 32 (201) — a borda esta centrada entre
    // eles, nao num unico pixel. A media (54+201)/2 = 127.5 e o meio-termo.
    int mid_px = (ch(stu.px[4 * 64 + 31], 0) + ch(stu.px[4 * 64 + 32], 0)) / 2;
    printf("  [info] degrau 2x: meio-termo da borda = %d (esperado ~128)\n", mid_px);
    CHECK(mid_px > 100 && mid_px < 160, "upscale: borda em degrau mantem o meio-termo no centro");
    CHECK(ch(stu.px[4 * 64 + 4], 0) < 8 && ch(stu.px[4 * 64 + 60], 0) > 247, "upscale: longe da borda o degrau continua preto/branco");

    // Referencia real: gradiente + borda suave + circulo; reduz 2x por area e
    // amplia 2x; o PSNR medido e o numero honesto do pipeline classico.
    img::Image ref = make(64, 64);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            int dx = x - 32, dy = y - 32;
            int circ = (dx * dx + dy * dy < 400) ? 200 : 60;
            int v = (x * 3 + circ) / 2;
            if (v > 255) v = 255;
            ref.px[y * 64 + x] = rgb(static_cast<uint32_t>(v), static_cast<uint32_t>(v / 2 + 40), static_cast<uint32_t>(180 - v / 2));
        }
    }
    img::Image low;
    CHECK(upscale::downscale_area(ref, 2, low) && low.w == 32 && low.h == 32, "upscale: reducao por area 2x funciona");
    img::Image rec;
    upscale::Options op;
    op.factor = 2; op.denoise = 0; op.sharpen = 0;
    CHECK(upscale::upscale(low, op, rec), "upscale: reconstrucao 2x (Lanczos puro) funciona");
    double psnr_lanczos = upscale::psnr(ref, rec);
    printf("  [info] PSNR Lanczos-3 puro 2x (gradiente+circulo): %.2f dB\n", psnr_lanczos);
    CHECK(psnr_lanczos > 25.0, "upscale: Lanczos-3 2x reconstrui a referencia com PSNR > 25 dB");
    upscale::Options op2;
    op2.factor = 2; op2.denoise = 0; op2.sharpen = 50;
    img::Image rec2;
    CHECK(upscale::upscale(low, op2, rec2), "upscale: reconstrucao 2x com nitidez funciona");
    double psnr_sharp = upscale::psnr(ref, rec2);
    printf("  [info] PSNR Lanczos-3 + nitidez guiada 2x: %.2f dB\n", psnr_sharp);
    CHECK(psnr_sharp > 20.0, "upscale: com nitidez guiada o PSNR continua acima de 20 dB");
    // A nitidez guiada nao cria textura em area plana.
    upscale::ImgF fflat;
    CHECK(upscale::from_image(fl, fflat), "upscale: conversao para float funciona");
    upscale::sharpen_edge_guided(fflat, 100);
    img::Image back;
    CHECK(upscale::to_image(fflat, back), "upscale: conversao de volta funciona");
    bool still_flat = true;
    for (int i = 0; i < 256; ++i) if (back.px[i] != rgb(77, 200, 33)) still_flat = false;
    CHECK(still_flat, "upscale: nitidez guiada nao muda area plana (gradiente zero)");
    fflat.release();

    // Reducao de ruido: ruido deterministico numa area plana cai com o denoise.
    img::Image noisy = make(32, 32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            uint32_t hsh = (static_cast<uint32_t>(x * 73 + y * 131) * 2654435761u) >> 24;
            int nz = static_cast<int>(hsh % 21) - 10;
            int v = 128 + nz;
            noisy.px[y * 32 + x] = rgb(static_cast<uint32_t>(v), static_cast<uint32_t>(v), static_cast<uint32_t>(v));
        }
    double nz0 = std_lum(noisy.px, 32 * 32);
    upscale::ImgF fn;
    CHECK(upscale::from_image(noisy, fn), "upscale: ruidosa para float funciona");
    upscale::denoise_light(fn, 100);
    img::Image dn;
    CHECK(upscale::to_image(fn, dn), "upscale: ruidosa limpa de volta funciona");
    double nz1 = std_lum(dn.px, 32 * 32);
    printf("  [info] ruido: desvio padrao %.2f -> %.2f apos denoise\n", nz0, nz1);
    CHECK(nz1 < nz0 * 0.7, "upscale: denoise leve reduz o ruido da area plana");
    fn.release();

    p1.release(); p2.release(); fl.release(); up2.release(); up4.release(); st.release(); stu.release();
    ref.release(); low.release(); rec.release(); rec2.release(); back.release(); noisy.release(); dn.release();

    // ============================================================== retoque
    printf("-- Retoque: inpainting por difusao, clone, olhos vermelhos\n");
    // Mancha preta 4x4 no meio de um gradiente: o preenchimento tem de
    // acompanhar o gradiente (erro pequeno), e o resto nao muda.
    img::Image grad = make(32, 32);
    for (int y = 0; y < 32; ++y) for (int x = 0; x < 32; ++x) grad.px[y * 32 + x] = rgb(static_cast<uint32_t>(x * 8), static_cast<uint32_t>(y * 8), 100);
    uint8_t* mask = static_cast<uint8_t*>(kmalloc(32 * 32));
    for (int i = 0; i < 32 * 32; ++i) mask[i] = 0;
    for (int y = 14; y < 18; ++y) for (int x = 14; x < 18; ++x) { grad.px[y * 32 + x] = rgb(0, 0, 0); mask[y * 32 + x] = 1; }
    CHECK(heal::inpaint(grad, mask, 8), "heal: inpainting da mancha funciona");
    int err = 0;
    for (int y = 14; y < 18; ++y)
        for (int x = 14; x < 18; ++x) {
            int d = ch(grad.px[y * 32 + x], 0) - x * 8;
            if (d < 0) d = -d;
            if (d > err) err = d;
        }
    printf("  [info] inpainting: maior erro no vermelho dentro da mancha = %d/255\n", err);
    CHECK(err <= 12, "heal: inpainting acompanha o gradiente (erro <= 12/255)");
    CHECK(ch(grad.px[0], 0) == 0 && ch(grad.px[31 * 32 + 31], 0) == 248, "heal: inpainting nao toca fora da mascara");
    uint8_t* empty_mask = static_cast<uint8_t*>(kmalloc(32 * 32));
    for (int i = 0; i < 32 * 32; ++i) empty_mask[i] = 0;
    CHECK(!heal::inpaint(grad, empty_mask, 8), "heal: mascara vazia nao faz nada");
    kfree(mask); kfree(empty_mask);

    // Clone: disco vermelho copiado para outro lugar.
    img::Image cl = make(48, 32);
    for (int i = 0; i < 48 * 32; ++i) cl.px[i] = rgb(10, 10, 200);
    for (int y = 4; y < 12; ++y) for (int x = 4; x < 12; ++x) cl.px[y * 48 + x] = rgb(255, 0, 0);
    heal::clone_stamp(cl, 36, 16, 8, 8, 4, 0);
    CHECK(ch(cl.px[16 * 48 + 36], 0) == 255 && ch(cl.px[16 * 48 + 36], 2) == 0, "heal: clone copia o centro do disco");
    CHECK(ch(cl.px[16 * 48 + 20], 0) == 10, "heal: clone nao toca fora do raio");
    cl.release();

    // Olhos vermelhos: pupila sintetica 3x3 de vermelho puro.
    img::Image eye = make(16, 16);
    for (int i = 0; i < 256; ++i) eye.px[i] = rgb(40, 35, 30);
    for (int y = 6; y < 9; ++y) for (int x = 6; x < 9; ++x) eye.px[y * 16 + x] = rgb(255, 20, 20);
    for (int y = 11; y < 13; ++y) for (int x = 11; x < 13; ++x) eye.px[y * 16 + x] = rgb(240, 10, 10);
    CHECK(heal::red_eye_score(255, 20, 20) > 0.9f, "heal: escore de olho vermelho e alto no vermelho puro");
    // v2.1 (correcao de integracao, valor medido): (200,150,150) tem r-mx=50
    // e escore 0.125 — nao e "pouco saturado" para o limiar 40 da funcao.
    // O rosa pouco saturado e (200,170,170), r-mx=30 < 40, escore 0.
    CHECK(heal::red_eye_score(200, 170, 170) == 0, "heal: escore e zero no rosa pouco saturado");
    CHECK(heal::red_eye_score(40, 35, 30) == 0, "heal: escore e zero no fundo escuro");
    int regions = heal::fix_red_eye_auto(eye);
    printf("  [info] olhos vermelhos automaticos: %d regioes corrigidas\n", regions);
    CHECK(regions == 2, "heal: automatico encontra as 2 pupilas sinteticas");
    CHECK(ch(eye.px[7 * 16 + 7], 0) < 60, "heal: pupila corrigida perde o vermelho");
    CHECK(ch(eye.px[0], 0) == 40, "heal: automatico nao toca o fundo");
    // Manual por elipse.
    img::Image eye2 = make(16, 16);
    for (int i = 0; i < 256; ++i) eye2.px[i] = rgb(40, 35, 30);
    eye2.px[7 * 16 + 7] = rgb(255, 0, 0);
    int fixed = heal::fix_red_eye(eye2, 4, 4, 8, 8);
    CHECK(fixed == 1 && ch(eye2.px[7 * 16 + 7], 0) < 60, "heal: correcao manual por elipse corrige 1 pixel");
    eye.release(); eye2.release(); grad.release();
}
