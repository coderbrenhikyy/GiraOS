// Testes do leitor GIF: vetores de tres gravadores (um codificador proprio que exercita
// cada detalhe do formato, o do Pillow e o do ffmpeg) comparados quadro a quadro com a
// decodificacao do Pillow — pixel a pixel, com atrasos e contagem de repeticao. Tambem:
// laco da animacao, copia propria dos bytes, arquivos truncados e cabecalhos hostis.

namespace gif_t {
struct Ref {
    int w = 0, h = 0, n = 0, loop = -2;
    int delays[64];
};
inline bool parse_ref(const kbuf& t, Ref& r) {
    const char* p = t.data;
    const char* e = t.data + t.size;
    auto num = [&](int& out) -> bool {
        while (p < e && (*p == ' ' || *p == '\n' || *p == '\r')) ++p;
        bool neg = false;
        if (p < e && *p == '-') { neg = true; ++p; }
        if (p >= e || *p < '0' || *p > '9') return false;
        int v = 0;
        while (p < e && *p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
        out = neg ? -v : v;
        return true;
    };
    if (!num(r.w) || !num(r.h) || !num(r.n) || !num(r.loop) || r.n <= 0 || r.n > 64) return false;
    for (int i = 0; i < r.n; ++i)
        if (!num(r.delays[i])) return false;
    return true;
}
// pixels diferentes entre a tela do leitor (0xAARRGGBB) e um quadro RGBA do Pillow
inline int diff(const uint32_t* px, const uint8_t* ref, size_t n) {
    int bad = 0;
    for (size_t k = 0; k < n; ++k) {
        uint32_t e = (static_cast<uint32_t>(ref[k * 4 + 3]) << 24) | (static_cast<uint32_t>(ref[k * 4]) << 16) | (static_cast<uint32_t>(ref[k * 4 + 1]) << 8) | ref[k * 4 + 2];
        if (px[k] != e) ++bad;
    }
    return bad;
}
inline img::GifPlayer* make() {
    void* m = kmalloc(sizeof(img::GifPlayer));
    return m ? new (m) img::GifPlayer() : nullptr;
}
inline void drop(img::GifPlayer* g) {
    if (!g) return;
    g->release();
    kfree(g);
}
} // namespace gif_t

void test_gif() {
    printf("-- GIF: LZW, entrelacamento, paletas locais, transparencia e descarte comparados ao Pillow\n");
    static const char* NAMES[] = {"descartes", "lzw_cheio", "gif87a", "pillow_estatico", "pillow_transparente", "pillow_animado", "ffmpeg_animado"};
    int files = 0, frames = 0, exact = 0, loops_ok = 0, firsts = 0;
    bool all = true;
    for (const char* nm : NAMES) {
        char pg[64] = "gif/", pr[64] = "gif/", pt[64] = "gif/";
        kstd::strcat_safe(pg, nm, sizeof(pg)); kstd::strcat_safe(pg, ".gif", sizeof(pg));
        kstd::strcat_safe(pr, nm, sizeof(pr)); kstd::strcat_safe(pr, ".rgba", sizeof(pr));
        kstd::strcat_safe(pt, nm, sizeof(pt)); kstd::strcat_safe(pt, ".txt", sizeof(pt));
        kbuf g, r, t;
        gif_t::Ref ref;
        if (!host_read(pg, g) || !host_read(pr, r) || !host_read(pt, t) || !gif_t::parse_ref(t, ref)) {
            all = false;
            printf("  [gif] %s: vetor ausente\n", nm);
            g.release(); r.release(); t.release();
            continue;
        }
        ++files;
        const size_t np = static_cast<size_t>(ref.w) * static_cast<size_t>(ref.h);
        const uint8_t* rd = reinterpret_cast<const uint8_t*>(r.data);
        img::GifPlayer* pl = gif_t::make();
        const char* err = nullptr;
        // copia propria: o buffer do arquivo e liberado antes de tocar a animacao
        bool ok = pl && pl->open(reinterpret_cast<const uint8_t*>(g.data), g.size, &err, true);
        if (!ok || pl->width() != ref.w || pl->height() != ref.h || pl->frame_count() != ref.n || pl->loops() != ref.loop || r.size != np * 4 * static_cast<size_t>(ref.n)) {
            all = false;
            printf("  [gif] %s: %s (%dx%d, %d quadros, repeticao %d; esperado %dx%d, %d, %d)\n", nm, err ? err : "cabecalho", pl ? pl->width() : 0, pl ? pl->height() : 0,
                   pl ? pl->frame_count() : 0, pl ? pl->loops() : 0, ref.w, ref.h, ref.n, ref.loop);
        } else {
            kbuf keep;
            keep.append(g.data, g.size);
            g.release();
            for (int i = 0; i < ref.n && ok; ++i) {
                if (i > 0) ok = pl->next(&err);
                ++frames;
                int bad = ok ? gif_t::diff(pl->pixels(), rd + np * 4 * static_cast<size_t>(i), np) : -1;
                if (ok && !bad && pl->delay_ms() == ref.delays[i] && pl->frame_delay_ms(i) == ref.delays[i] && pl->frame_index() == i) ++exact;
                else {
                    all = false;
                    printf("  [gif] %s quadro %d: %d pixels diferentes, atraso %d ms (Pillow %d), indice %d\n", nm, i, bad, ok ? pl->delay_ms() : -1, ref.delays[i], ok ? pl->frame_index() : -1);
                }
            }
            // depois do ultimo quadro a animacao recomeca identica ao primeiro
            if (ok && pl->next(&err) && pl->frame_index() == 0 && !gif_t::diff(pl->pixels(), rd, np)) ++loops_ok;
            else all = false;
            g.release();
            g.append(keep.data, keep.size);
            keep.release();
        }
        gif_t::drop(pl);
        // decode() comum: primeiro quadro, formato e alfa
        img::Image im;
        if (img::decode(reinterpret_cast<const uint8_t*>(g.data), g.size, im, &err) && im.w == ref.w && im.h == ref.h && !gif_t::diff(im.px, rd, np) &&
            kstd::streq(im.format, ref.n > 1 ? "GIF animado" : "GIF"))
            ++firsts;
        else all = false;
        im.release();
        g.release(); r.release(); t.release();
    }
    printf("  %d arquivos, %d quadros identicos ao Pillow pixel a pixel (com atraso), %d lacos, %d primeiros quadros via img::decode\n", files, exact, loops_ok, firsts);
    CHECK(all && files == 7 && exact == frames && frames >= 30 && loops_ok == 7 && firsts == 7,
          "gif: quadros de 7 arquivos (codificador proprio com descartes 1/2/3, paletas locais, entrelacamento, CLEAR no meio e tabela cheia; Pillow; ffmpeg) identicos ao Pillow");

    // arquivos truncados e hostis: nada de leitura fora do buffer (ASan) nem tela inconsistente
    {
        kbuf g;
        bool ok = host_read("gif/descartes.gif", g);
        int opened = 0, steps = 0;
        bool sane = ok;
        for (int cut = 14; ok && cut < static_cast<int>(g.size); cut += 37) {
            img::GifPlayer* pl = gif_t::make();
            const char* err = nullptr;
            // copia exata do pedaco: o ASan pega qualquer leitura alem do corte
            uint8_t* part = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(cut)));
            memcpy(part, g.data, static_cast<size_t>(cut));
            if (pl->open(part, static_cast<size_t>(cut), &err)) {
                ++opened;
                if (pl->frame_count() < 1 || pl->frame_count() > 7 || !pl->pixels()) sane = false;
                for (int k = 0; k < 20; ++k) {
                    if (!pl->next(&err)) break;
                    ++steps;
                    if (pl->frame_index() < 0 || pl->frame_index() >= pl->frame_count()) sane = false;
                }
            }
            gif_t::drop(pl);
            kfree(part);
        }
        static const uint8_t HDR_ONLY[] = {'G', 'I', 'F', '8', '9', 'a', 4, 0, 4, 0, 0, 0, 0, 0x3B};
        static const uint8_t ZERO_DIM[] = {'G', 'I', 'F', '8', '9', 'a', 0, 0, 4, 0, 0, 0, 0, 0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0, 2, 2, 0x4C, 0x01, 0, 0x3B};
        // quadro gigante dentro de uma tela pequena: so desenha dentro da tela
        static const uint8_t BIG_RECT[] = {'G', 'I', 'F', '8', '9', 'a', 2, 0, 2, 0, 0x80, 0, 0, 255, 0, 0, 0, 0, 255, 0x2C, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 2, 2, 0x4C, 0x01, 0, 0x3B};
        img::Image im;
        const char* e1 = nullptr; const char* e2 = nullptr;
        bool hdr = !img::decode(HDR_ONLY, sizeof(HDR_ONLY), im, &e1) && e1;
        im.release();
        bool zero = !img::decode(ZERO_DIM, sizeof(ZERO_DIM), im, &e2) && e2;
        im.release();
        bool big = img::decode(BIG_RECT, sizeof(BIG_RECT), im, nullptr) && im.w == 2 && im.h == 2;
        im.release();
        printf("  truncados: %d de %d cortes ainda abriram, %d quadros percorridos; so cabecalho: \"%s\"; tela 0x4: \"%s\"\n", opened, ok ? static_cast<int>((g.size - 14 + 36) / 37) : 0, steps,
               e1 ? e1 : "-", e2 ? e2 : "-");
        CHECK(ok && sane && opened > 0 && hdr && zero && big && kheap().check(), "gif: arquivos truncados, sem quadros, tela vazia e quadro maior que a tela tratados sem falha de memoria");
        g.release();
    }
    CHECK(img::is_image_name("ANIMACAO.GIF") && img::sniff(reinterpret_cast<const uint8_t*>("GIF87a\x01\x00\x01\x00"), 10) && !img::sniff(reinterpret_cast<const uint8_t*>("GIF90a\x01\x00"), 8),
          "gif: extensao .gif e assinaturas GIF87a/GIF89a reconhecidas");
}

