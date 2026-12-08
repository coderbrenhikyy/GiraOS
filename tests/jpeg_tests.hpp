// Testes do leitor JPEG: vetores gravados pelo Pillow (libjpeg-turbo) e
// comparados com a decodificacao do proprio Pillow; arquivos truncados,
// bytes trocados e cabecalhos hostis rodam sob ASan sem travar.

namespace jpeg_t {
double psnr(const img::Image& a, const img::Image& b) {
    if (a.w != b.w || a.h != b.h || !a.px || !b.px) return -1;
    double se = 0;
    size_t n = static_cast<size_t>(a.w) * static_cast<size_t>(a.h);
    for (size_t i = 0; i < n; ++i)
        for (int c = 0; c < 3; ++c) {
            int d = static_cast<int>((a.px[i] >> (16 - 8 * c)) & 255) - static_cast<int>((b.px[i] >> (16 - 8 * c)) & 255);
            se += d * d;
        }
    double mse = se / (static_cast<double>(n) * 3);
    return mse <= 0 ? 99.0 : 10.0 * kmath::log(255.0 * 255.0 / mse) / kmath::log(10.0);
}
} // namespace jpeg_t

void test_jpeg_decode() {
    printf("-- JPEG: leitor baseline e progressivo comparado ao Pillow\n");
    static const char* NAMES[] = {"q90_420", "q95_444", "q75_422", "q100", "cinza", "reinicio", "impar", "progressivo", "progressivo_444", "exif6"};
    bool all = true, any = false;
    char line[512] = "  PSNR x Pillow:";
    for (const char* nm : NAMES) {
        char p1[64] = "jpeg/", p2[64] = "jpeg/";
        kstd::strcat_safe(p1, nm, sizeof(p1)); kstd::strcat_safe(p1, ".jpg", sizeof(p1));
        kstd::strcat_safe(p2, nm, sizeof(p2)); kstd::strcat_safe(p2, ".ppm", sizeof(p2));
        kbuf jb, rb;
        if (!host_read(p1, jb) || !host_read(p2, rb)) { all = false; continue; }
        any = true;
        img::Image a, r;
        const char* err = nullptr;
        bool ok = img::decode(reinterpret_cast<const uint8_t*>(jb.data), jb.size, a, &err) && img::decode(reinterpret_cast<const uint8_t*>(rb.data), rb.size, r, nullptr);
        double q = ok ? jpeg_t::psnr(a, r) : -1;
        if (!ok || q < 36.0) { all = false; printf("  [jpeg] %s: %s, PSNR %.1f dB\n", nm, err ? err : (ok ? "dimensoes/qualidade" : "falhou"), q); }
        char t[48] = " ";
        kstd::strcat_safe(t, nm, sizeof(t));
        kstd::strcat_safe(t, "=", sizeof(t));
        kstd::cat_u64(t, static_cast<uint64_t>(q > 0 ? q : 0), sizeof(t));
        kstd::strcat_safe(line, t, sizeof(line));
        a.release(); r.release(); jb.release(); rb.release();
    }
    printf("%s dB\n", line);
    CHECK(any && all, "jpeg: 4:2:0, 4:4:4, 4:2:2, q100, cinza, reinicio, tamanho impar, progressivo e Exif iguais ao Pillow (>= 36 dB)");

    kbuf jb;
    bool have = host_read("jpeg/exif6.jpg", jb);
    img::Image e6;
    CHECK(have && img::decode(reinterpret_cast<const uint8_t*>(jb.data), jb.size, e6, nullptr) && e6.w == 100 && e6.h == 160, "jpeg: orientacao Exif 6 gira a foto (160x100 -> 100x160)");
    e6.release();
    jb.release();

    // robustez: truncado em varios pontos, bytes trocados, cabecalhos hostis
    kbuf base;
    if (host_read("jpeg/q90_420.jpg", base) && host_read("jpeg/progressivo.jpg", jb)) {
        const kbuf* srcs[2] = {&base, &jb};
        int decoded = 0, refused = 0;
        static uint8_t buf[200000];
        for (const kbuf* sb : srcs) {
            size_t n = sb->size < sizeof(buf) ? sb->size : sizeof(buf);
            for (size_t cut = 0; cut < n; cut += 23) {
                img::Image t;
                const char* err = nullptr;
                if (img::decode(reinterpret_cast<const uint8_t*>(sb->data), cut, t, &err)) ++decoded; else ++refused;
                t.release();
            }
            uint32_t x = 12345;
            for (int it = 0; it < 300; ++it) {
                memcpy(buf, sb->data, n);
                int flips = 1 + it % 4;
                for (int k = 0; k < flips; ++k) {
                    x = x * 1664525u + 1013904223u;
                    size_t pos = 2 + (x >> 8) % (n - 2);
                    buf[pos] = static_cast<uint8_t>(buf[pos] ^ (1u << ((x >> 3) & 7)) ^ ((it & 1) ? 0xFF : 0));
                }
                img::Image t;
                if (img::decode(buf, n, t, nullptr)) ++decoded; else ++refused;
                t.release();
            }
        }
        CHECK(decoded + refused > 600 && refused > 10, "jpeg: 600+ arquivos truncados ou corrompidos sem travar nem ler fora (ASan)");
        // cabecalhos hostis
        auto with_sof = [&](uint8_t* d, size_t n, uint16_t hh, uint16_t ww) {
            for (size_t i = 0; i + 9 < n; ++i)
                if (d[i] == 0xFF && (d[i + 1] == 0xC0 || d[i + 1] == 0xC2)) { d[i + 5] = static_cast<uint8_t>(hh >> 8); d[i + 6] = static_cast<uint8_t>(hh); d[i + 7] = static_cast<uint8_t>(ww >> 8); d[i + 8] = static_cast<uint8_t>(ww); return true; }
            return false;
        };
        size_t n = base.size < sizeof(buf) ? base.size : sizeof(buf);
        memcpy(buf, base.data, n);
        img::Image t;
        const char* err = nullptr;
        bool sof = with_sof(buf, n, 65535, 65535);
        bool big = img::decode(buf, n, t, &err);
        CHECK(sof && !big && err && kstd::starts_with(err, "dimensoes invalidas ou grandes demais"), "jpeg: 65535x65535 recusado antes de alocar");
        t.release();
        memcpy(buf, base.data, n);
        with_sof(buf, n, 0, 100);
        CHECK(!img::decode(buf, n, t, &err), "jpeg: altura zero recusada");
        t.release();
        memcpy(buf, base.data, n);
        bool dht = false;
        // primeira tabela (DC luminancia: 0,1,5 codigos de 1,2,3 bits) vira 1,2,3: mesmo total, codigos demais
        for (size_t i = 0; i + 8 < n; ++i) if (buf[i] == 0xFF && buf[i + 1] == 0xC4) { buf[i + 5] = 1; buf[i + 6] = 2; buf[i + 7] = 3; dht = true; break; }
        CHECK(dht && !img::decode(buf, n, t, &err) && err && kstd::streq(err, "tabela de Huffman invalida"), "jpeg: tabela de Huffman impossivel recusada");
        t.release();
        static const uint8_t TINY[][12] = {
            {0xFF, 0xD8, 0xFF, 0xD9}, {0xFF, 0xD8, 0xFF, 0xDA, 0x00, 0x02}, {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x03, 0x08}, {0xFF, 0xD8, 0xFF, 0xC4, 0xFF, 0xFF, 0x00},
            {0xFF, 0xD8, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x01}, {0xFF, 0xD8, 0xFF, 0xC3, 0x00, 0x0B, 0x08, 0, 1, 0, 1, 1},
        };
        int ok_refused = 0;
        for (const auto& tv : TINY) { if (!img::decode(tv, sizeof(tv), t, &err)) ++ok_refused; t.release(); }
        CHECK(ok_refused == 6, "jpeg: arquivos minimos invalidos recusados com erro");
    } else {
        CHECK(false, "jpeg: vetores de robustez ausentes");
    }
    base.release(); jb.release();
    CHECK(img::is_image_name("FOTO.JPG") && img::is_image_name("a.jpeg") && !img::is_image_name("a.jpgx"), "jpeg: .jpg/.jpeg reconhecidos como imagem");
}

