// GiraLink L1 — passo 9: screenshot JPEG com fallback rgb565.
//
// Mede tempo e tamanho em host 1366x768 (ruido e xadrez 1 px), confere
// rgb565 byte a byte num frame 4x2 com valores conhecidos e prova o
// limite de 512 KiB (1920x1080 de ruido cai para rgb565). Os tamanhos
// JPEG sao deterministicos (mesma semente do probe): ruido q50 =
// 431.869 B, xadrez q80 = 507.334 B.
#include "../include/types.hpp"
#include "../kernel/heap.hpp"
#include "../net/giralink/screenshot.hpp"
#include <cstdio>
#include <cstring>
#include <ctime>  // clock(): <chrono> puxa <new> e conflita com o placement new da arvore (gif.hpp)

static int g_checks = 0, g_fails = 0;
#define CHECK(cond, msg) do { ++g_checks; if (cond) { printf("PASS: %s\n", msg); } else { ++g_fails; printf("FAIL: %s\n", msg); } } while (0)

static uint8_t g_arena[256u << 20];
static uint32_t g_px[1920u * 1080u];

static double encode_ms(const uint32_t* px, int w, int h, int q, kbuf& out) {
    clock_t t0 = clock();
    out.clear();
    bool ok = jpeg::encode(px, w, h, q, out);
    clock_t t1 = clock();
    (void)ok;
    return 1000.0 * static_cast<double>(t1 - t0) / static_cast<double>(CLOCKS_PER_SEC);
}

int main() {
    kheap().init(g_arena, sizeof(g_arena));

    // ---- rgb565 byte-exato (4x2) --------------------------------------
    {
        const uint32_t px[8] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF,
                                0x000000, 0x808080, 0x123456, 0xABCDEF};
        uint8_t out[16];
        CHECK(giralink::rgb565_encode(px, 8, out, sizeof(out)) == 16, "rgb565: 8 px -> 16 B");
        const uint8_t expect[16] = {0x00, 0xF8, 0xE0, 0x07, 0x1F, 0x00, 0xFF, 0xFF,
                                    0x00, 0x00, 0x10, 0x84, 0xAA, 0x11, 0x7D, 0xAE};
        CHECK(memcmp(out, expect, 16) == 0, "rgb565: bytes exatos (vermelho/verde/azul/branco/preto/cinza/0x123456/0xABCDEF)");
        CHECK(giralink::rgb565_encode(px, 8, out, 15) == 0, "rgb565: buffer curto recusa");
        CHECK(giralink::rgb565_encode(nullptr, 8, out, sizeof(out)) == 0, "rgb565: px nulo recusa");
    }

    // ---- 1366x768 ruido: q80 estoura, q50 cabe ------------------------
    uint64_t rng = 0x123456789abcdefULL;
    for (size_t i = 0; i < 1366u * 768u; ++i) {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        g_px[i] = static_cast<uint32_t>(rng >> 32) & 0xFFFFFF;
    }
    kbuf jpeg;
    double ms80 = encode_ms(g_px, 1366, 768, 80, jpeg);
    size_t size80 = jpeg.size;
    bool ok80 = size80 > 0;
    double ms50 = encode_ms(g_px, 1366, 768, 50, jpeg);
    size_t size50 = jpeg.size;
    printf("INFO: ruido 1366x768 JPEG q80 = %zu B em %.1f ms; q50 = %zu B em %.1f ms (limite %zu B)\n",
           size80, ms80, size50, ms50, giralink::SCREENSHOT_MAX);
    CHECK(ok80 && size80 == 702854, "jpeg: ruido q80 = 702.854 B (> 512 KiB)");
    CHECK(size50 == 431869, "jpeg: ruido q50 = 431.869 B (< 512 KiB)");
    CHECK(ms80 < 30000.0 && ms50 < 30000.0, "jpeg: codificacao 1366x768 termina (tempo medido, < 30 s)");
    CHECK(jpeg.size > 0 && jpeg.data[0] == static_cast<char>(0xFF) && jpeg.data[1] == static_cast<char>(0xD8),
          "jpeg: cabecalho SOI FF D8");
    {
        static uint8_t rgb[1366u * 768u * 2];
        giralink::ShotResult r = giralink::capture_shot(g_px, 1366, 768, 80, jpeg, rgb, sizeof(rgb));
        CHECK(r.ok && r.format == giralink::ShotFormat::JPEG && r.quality == 50 && r.bytes == 431869,
              "shot: ruido 1366x768 -> JPEG q50 (431.869 B)");
    }

    // ---- 1366x768 xadrez 1 px: q80 cabe --------------------------------
    for (int y = 0; y < 768; ++y)
        for (int x = 0; x < 1366; ++x)
            g_px[y * 1366 + x] = ((x + y) & 1) ? 0xFFFFFF : 0x000000;
    {
        static uint8_t rgb[1366u * 768u * 2];
        giralink::ShotResult r = giralink::capture_shot(g_px, 1366, 768, 80, jpeg, rgb, sizeof(rgb));
        CHECK(r.ok && r.format == giralink::ShotFormat::JPEG && r.quality == 80 && r.bytes == 507334,
              "shot: xadrez 1366x768 -> JPEG q80 (507.334 B)");
        // first_q=50: nao tenta q80, vai direto ao q50.
        giralink::ShotResult r50 = giralink::capture_shot(g_px, 1366, 768, 50, jpeg, rgb, sizeof(rgb));
        CHECK(r50.ok && r50.format == giralink::ShotFormat::JPEG && r50.quality == 50 && r50.bytes == 349077,
              "shot: xadrez com first_q=50 -> JPEG q50 (349.077 B)");
    }

    // ---- 1920x1080 ruido: JPEG estoura nos dois -> rgb565 -------------
    rng = 0x123456789abcdefULL;
    for (size_t i = 0; i < 1920u * 1080u; ++i) {
        rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
        g_px[i] = static_cast<uint32_t>(rng >> 32) & 0xFFFFFF;
    }
    {
        static uint8_t rgb[1920u * 1080u * 2];
        giralink::ShotResult r = giralink::capture_shot(g_px, 1920, 1080, 80, jpeg, rgb, sizeof(rgb));
        CHECK(r.ok && r.format == giralink::ShotFormat::RGB565 && r.quality == 0 && r.bytes == 1920u * 1080u * 2,
              "shot: ruido 1920x1080 -> rgb565 (4.147.200 B, JPEG q80/q50 acima de 512 KiB)");
        // rgb565 do 1o pixel confere com a conversao direta.
        uint8_t one[2];
        CHECK(giralink::rgb565_encode(g_px, 1, one, sizeof(one)) == 2 &&
              memcmp(rgb, one, 2) == 0, "shot: rgb565 1o pixel confere");
    }

    // ---- Limites --------------------------------------------------------
    {
        static uint8_t rgb[16];
        giralink::ShotResult r = giralink::capture_shot(nullptr, 100, 100, 80, jpeg, rgb, sizeof(rgb));
        CHECK(!r.ok, "shot: px nulo recusa");
        const uint32_t one[1] = {0xFF0000};
        r = giralink::capture_shot(one, 0, 100, 80, jpeg, rgb, sizeof(rgb));
        CHECK(!r.ok, "shot: largura 0 recusa");
        r = giralink::capture_shot(one, 1, 1, 80, jpeg, rgb, 1);
        CHECK(r.ok && r.format == giralink::ShotFormat::JPEG, "shot: 1x1 com rgb curto ainda vai de JPEG (rgb so e usado no fallback)");
        // rgb sem espaco no fallback: ruido 1920x1080 (JPEG estoura) + rgb_cap=1 -> recusa.
        // (g_px ainda tem o ruido 1920x1080 do bloco anterior.)
        r = giralink::capture_shot(g_px, 1920, 1080, 80, jpeg, rgb, 1);
        CHECK(!r.ok, "shot: rgb sem espaco no fallback recusa");
        // 1x1 vermelho cabe em JPEG (qualidade pedida fora do intervalo e limitada a 90).
        static uint8_t rgb1[2];
        r = giralink::capture_shot(one, 1, 1, 200, jpeg, rgb1, sizeof(rgb1));
        CHECK(r.ok && r.format == giralink::ShotFormat::JPEG, "shot: 1x1 com first_q=200 (limitado a 90) -> JPEG");
    }

    printf("RESULT: %s (%d checks, %d fails)\n", g_fails ? "FAIL" : "PASS", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
