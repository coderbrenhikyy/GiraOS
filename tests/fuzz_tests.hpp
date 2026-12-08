// Fuzzing dos leitores de arquivo: cada semente real (fixtures) e mutada de seis jeitos
// (bits trocados, bytes aleatorios, truncamento, campos de 32 bits com valores extremos,
// trecho removido, trecho duplicado) e entregue ao leitor. Roda sob ASan/UBSan com o heap
// do kernel envenenado (heap.hpp): qualquer leitura ou escrita fora do lugar derruba o teste.
// Deterministico (semente fixa), para que uma falha seja sempre reproduzivel.

namespace fuzz {
struct Rng {
    uint32_t s;
    uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
    uint32_t below(uint32_t n) { return n ? next() % n : 0; }
};
// muta g (ja com o conteudo da semente); 'hot' limita onde mexer (cabecalhos), 0 = arquivo todo
inline void mutate(kbuf& g, Rng& r, size_t hot = 0) {
    if (!g.size) return;
    size_t span = hot && hot < g.size ? hot : g.size;
    int mode = static_cast<int>(r.below(6));
    if (mode == 0) {
        int k = 1 + static_cast<int>(r.below(16));
        for (int i = 0; i < k; ++i) { size_t p = r.below(static_cast<uint32_t>(span)); g.data[p] = static_cast<char>(g.data[p] ^ (1 << r.below(8))); }
    } else if (mode == 1) {
        int k = 1 + static_cast<int>(r.below(24));
        for (int i = 0; i < k; ++i) g.data[r.below(static_cast<uint32_t>(span))] = static_cast<char>(r.next());
    } else if (mode == 2) {
        size_t p = r.below(static_cast<uint32_t>(g.size));
        g.size = p < 4 ? 4 : p;
        if (g.size > g.cap) g.size = g.cap;
    } else if (mode == 3) {
        static constexpr uint32_t EXT[] = {0, 1, 0xFF, 0x7FFF, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFFFFFEu};
        int k = 1 + static_cast<int>(r.below(4));
        for (int i = 0; i < k && span >= 4; ++i) {
            size_t p = r.below(static_cast<uint32_t>(span - 3));
            uint32_t v = EXT[r.below(sizeof(EXT) / sizeof(EXT[0]))];
            bool be = r.below(2);
            for (int b = 0; b < 4; ++b) g.data[p + static_cast<size_t>(b)] = static_cast<char>(be ? (v >> (24 - 8 * b)) : (v >> (8 * b)));
        }
    } else if (mode == 4 && g.size > 16) {
        size_t a = r.below(static_cast<uint32_t>(span)), len = 1 + r.below(static_cast<uint32_t>(kstd::min_u64(512, g.size - a)));
        if (a + len > g.size) len = g.size - a;
        memmove(g.data + a, g.data + a + len, g.size - a - len);
        g.size -= len;
    } else {
        size_t a = r.below(static_cast<uint32_t>(span)), len = 1 + r.below(static_cast<uint32_t>(kstd::min_u64(256, g.size - a)));
        if (a + len > g.size) len = g.size - a;
        kbuf tmp;
        tmp.append(g.data + a, len);
        size_t old = g.size;
        if (g.reserve(old + len)) {
            memmove(g.data + a + len, g.data + a, old - a);
            memcpy(g.data + a + len, tmp.data, len);
            g.size = old + len;
        }
        tmp.release();
    }
}
// decodifica um audio inteiro (no maximo 'cap' quadros)
template <class D> inline int run_audio(const kbuf& g, int cap) {
    void* m = kmalloc(sizeof(D));
    if (!m) return -1;
    D* d = new (m) D();
    int total = -1;
    if (d->open(reinterpret_cast<const uint8_t*>(g.data), g.size)) {
        total = 0;
        int16_t buf[4096];
        int n;
        while (total < cap && (n = d->decode(buf, 1024)) > 0) total += n;
        // busca no meio (caminho de seek dos decodificadores)
        if (d->total_frames() > 10) { d->seek(d->total_frames() / 2); d->decode(buf, 512); }
    }
    d->release();
    kfree(m);
    return total;
}
} // namespace fuzz

void test_fuzz() {
    // GIRAOS_FUZZ_SEED / GIRAOS_FUZZ_MULT permitem rodadas mais longas e com outra semente
    const char* es = getenv("GIRAOS_FUZZ_SEED");
    const char* em = getenv("GIRAOS_FUZZ_MULT");
    auto num = [](const char* p) { uint64_t v = 0; while (*p >= '0' && *p <= '9') v = v * 10 + static_cast<uint64_t>(*p++ - '0'); return v; };
    uint32_t seed = es ? static_cast<uint32_t>(num(es)) : 20261202u;
    int M = em ? kstd::clamp_i32(static_cast<int>(num(em)), 1, 100) : 1;
    printf("-- Fuzzing: imagens, audio, compactados, volumes FAT e executaveis (sementes reais mutadas; semente %u, x%d)\n", seed, M);
    fuzz::Rng r{seed};
    // ---------------------------------------------------------------- imagens
    {
        static const char* S[] = {"disk/fotos/entardecer.png", "disk/fotos/entardecer_adam7.png", "disk/fotos/paleta_4bits.png", "disk/fotos/cinza_16bits.png",
                                  "disk/fotos/circulos_transparentes.png", "disk/fotos/degrade.bmp", "disk/fotos/xadrez.ppm", "disk/fotos/teste.qoi",
                                  "disk/fotos/camera_vertical.jpg", "jpeg/q90_420.jpg", "jpeg/progressivo.jpg", "jpeg/reinicio.jpg", "jpeg/q95_444.jpg",
                                  "gif/descartes.gif", "gif/ffmpeg_animado.gif", "gif/pillow_animado.gif"};
        int iters = 0, decoded = 0, gif_frames = 0;
        bool sane = true;
        for (const char* fn : S) {
            kbuf f;
            if (!host_read(fn, f)) continue;
            for (int it = 0; it < 90 * M; ++it) {
                kbuf g;
                g.append(f.data, f.size);
                fuzz::mutate(g, r, it % 3 == 0 ? 512 : 0);
                img::Image im;
                const char* err = nullptr;
                if (img::decode(reinterpret_cast<const uint8_t*>(g.data), g.size, im, &err)) {
                    ++decoded;
                    if (im.w <= 0 || im.h <= 0 || !im.px || static_cast<int64_t>(im.w) * im.h > img::MAX_PIXELS) sane = false;
                    else { volatile uint32_t sink = im.px[static_cast<size_t>(im.w) * static_cast<size_t>(im.h) - 1]; (void)sink; }
                }
                im.release();
                // GIF: a animacao inteira (descartes, paletas locais, laco) duas voltas
                if (img::is_gif(reinterpret_cast<const uint8_t*>(g.data), g.size)) {
                    void* m = kmalloc(sizeof(img::GifPlayer));
                    img::GifPlayer* pl = new (m) img::GifPlayer();
                    if (pl->open(reinterpret_cast<const uint8_t*>(g.data), g.size, nullptr)) {
                        for (int k = 0; k < 2 * pl->frame_count() && k < 64; ++k) {
                            if (!pl->next(nullptr)) break;
                            ++gif_frames;
                            volatile uint32_t sink = pl->pixels()[static_cast<size_t>(pl->width()) * static_cast<size_t>(pl->height()) - 1]; (void)sink;
                        }
                    }
                    pl->release();
                    kfree(m);
                }
                g.release();
                ++iters;
            }
            f.release();
        }
        printf("  imagens: %d arquivos mutados (PNG, PNG Adam7, paleta, 16 bits, alfa, BMP, PPM, QOI, JPEG baseline/progressivo/reinicio, GIF animado), %d ainda decodificaram, %d quadros GIF percorridos\n", iters, decoded, gif_frames);
        CHECK(iters == 16 * 90 * M && sane, "fuzz: 1440 imagens corrompidas (inclusive GIF animado quadro a quadro) sem falha de memoria e sem dimensoes absurdas");
    }
    // ---------------------------------------------------------------- audio
    {
        struct A { const char* fn; int kind; };
        const A S[] = {{"disk/musicas/wav_s16_estereo.wav", 0}, {"disk/musicas/wav_u8_mono.wav", 0}, {"disk/musicas/wav_f32_estereo.wav", 0},
                       {"disk/musicas/flac_16_estereo.flac", 1}, {"disk/musicas/flac_24_mono.flac", 1}, {"disk/musicas/mp3_128k_estereo.mp3", 2},
                       {"disk/musicas/mp3_vbr_mono.mp3", 2}, {"disk/musicas/ogg_vorbis_estereo.ogg", 3}, {"disk/musicas/aac_lc_estereo.aac", 4},
                       {"aac/canais51.aac", 4}, {"aac/pulsos.aac", 4}, {"disk/musicas/m4a_aac_estereo.m4a", 5}};
        int iters = 0, opened = 0;
        for (const A& a : S) {
            kbuf f;
            if (!host_read(a.fn, f)) continue;
            for (int it = 0; it < 40 * M; ++it) {
                kbuf g;
                g.append(f.data, f.size);
                fuzz::mutate(g, r, it % 2 ? 1024 : 0);
                int n = a.kind == 0 ? fuzz::run_audio<audio::WavDecoder>(g, 60000) : a.kind == 1 ? fuzz::run_audio<audio::FlacDecoder>(g, 60000)
                      : a.kind == 2 ? fuzz::run_audio<audio::Mp3Decoder>(g, 60000) : a.kind == 3 ? fuzz::run_audio<audio::VorbisDecoder>(g, 60000)
                      : a.kind == 4 ? fuzz::run_audio<audio::AacDecoder>(g, 60000) : fuzz::run_audio<audio::M4aDecoder>(g, 60000);
                opened += n >= 0;
                g.release();
                ++iters;
            }
            f.release();
        }
        printf("  audio: %d arquivos mutados (WAV 8/16/float, FLAC 16/24, MP3 CBR/VBR, Ogg Vorbis, AAC estereo/5.1/pulsos, M4A), %d ainda abriram\n", iters, opened);
        CHECK(iters == 12 * 40 * M, "fuzz: 480 audios corrompidos decodificados (e com busca) sem falha de memoria");
    }
    // ---------------------------------------------------------------- compactados
    {
        static const char* S[] = {"disk/compactados/pacote.zip", "disk/compactados/cli.zip", "disk/compactados/fonte.tar", "disk/compactados/fonte.tar.gz",
                                  "disk/compactados/texto.txt.gz", "disk/compactados/armazenado4.rar", "disk/compactados/armazenado5.rar"};
        int iters = 0, listed = 0, extracted = 0;
        for (const char* fn : S) {
            kbuf f;
            if (!host_read(fn, f)) continue;
            const char* name = fn + kstd::strlen("disk/compactados/");
            for (int it = 0; it < 120 * M; ++it) {
                kbuf g;
                g.append(f.data, f.size);
                fuzz::mutate(g, r);
                archive::Listing L;
                kbuf scratch;
                const uint8_t* base = nullptr;
                size_t blen = 0;
                if (archive::list_any(name, reinterpret_cast<const uint8_t*>(g.data), g.size, L, scratch, base, blen)) {
                    ++listed;
                    for (size_t i = 0; i < L.entries.size && i < 64; ++i) {
                        kbuf out;
                        const char* err = nullptr;
                        if (!L.entries[i].is_dir && archive::extract_entry(base, blen, L.kind, L.entries[i], out, &err)) ++extracted;
                        out.release();
                    }
                }
                L.release();
                scratch.release();
                g.release();
                ++iters;
            }
            f.release();
        }
        printf("  compactados: %d arquivos mutados (ZIP, TAR, TAR.GZ, GZIP, RAR 4/5), %d listados, %d entradas extraidas\n", iters, listed, extracted);
        CHECK(iters == 7 * 120 * M, "fuzz: 840 compactados corrompidos listados e extraidos sem falha de memoria");
    }
    {   // inflate direto (fluxo DEFLATE puro, sem contêiner)
        kbuf f, z;
        int iters = 0;
        if (host_read("disk/compactados/fonte.tar", f) && archive::zlib_compress(reinterpret_cast<const uint8_t*>(f.data), f.size, z)) {
            for (int it = 0; it < 300 * M; ++it) {
                kbuf g;
                g.append(z.data, z.size);
                fuzz::mutate(g, r);
                kbuf out;
                archive::zlib_decompress(reinterpret_cast<const uint8_t*>(g.data), g.size, out, nullptr);
                out.release();
                g.release();
                ++iters;
            }
        }
        CHECK(iters == 300 * M, "fuzz: 300 fluxos zlib/DEFLATE corrompidos sem falha de memoria");
        f.release(); z.release();
    }
    // ---------------------------------------------------------------- volumes FAT (so os metadados sao mutados)
    {
        OmniFS& fs = ufs();
        static const char* S[] = {"disk/imagens/volume_fat16.img", "disk/imagens/volume_fat32.img"};
        int iters = 0, mounted = 0;
        int root = fs.mkdirs(OmniFS::ROOT, "/teste_fuzz_fat");
        for (const char* fn : S) {
            kbuf f;
            if (!host_read(fn, f)) continue;
            const size_t HOT = kstd::min_u64(f.size, 192u * 1024u);        // BPB, FATs e diretorio raiz
            kbuf orig;
            orig.append(f.data, HOT);
            for (int it = 0; it < 60 * M; ++it) {
                size_t keep = f.size;
                kbuf g;
                g.append(f.data, HOT);
                fuzz::mutate(g, r);
                // aplica a mutacao do cabecalho na imagem inteira (sem copiar 35 MB a cada vez)
                size_t m = kstd::min_u64(g.size, HOT);
                memcpy(f.data, g.data, m);
                if (g.size < HOT && it % 7 == 0) f.size = g.size;            // de vez em quando: imagem truncada
                fat::Volume v;
                const char* err = nullptr;
                if (v.open(reinterpret_cast<const uint8_t*>(f.data), f.size, err)) {
                    ++mounted;
                    int d = fs.create(root, "m", true);
                    if (d >= 0) {
                        fat::MountResult mr;
                        v.import_into(fs, d, mr);
                        fs.remove_tree(d);
                    }
                }
                memcpy(f.data, orig.data, HOT);
                f.size = keep;
                g.release();
                ++iters;
            }
            orig.release();
            f.release();
        }
        fs.remove_tree(root);
        printf("  volumes FAT: %d imagens com metadados corrompidos (FAT16, FAT32), %d ainda montaram\n", iters, mounted);
        CHECK(iters == 2 * 60 * M && kheap().check(), "fuzz: 120 volumes FAT16/FAT32 corrompidos montados e importados sem falha de memoria");
    }
    // ---------------------------------------------------------------- executaveis (inspecao)
    {
        static const char* S[] = {"disk/binarios/linux_x86_64.elf", "disk/binarios/linux_arm64.elf", "disk/binarios/windows_x64.exe", "disk/binarios/macos_arm64.macho", "disk/binarios/macos_x86_64.macho"};
        int iters = 0;
        for (const char* fn : S) {
            kbuf f;
            if (!host_read(fn, f)) continue;
            const char* name = fn + kstd::strlen("disk/binarios/");
            for (int it = 0; it < 150 * M; ++it) {
                kbuf g;
                g.append(f.data, f.size);
                fuzz::mutate(g, r, it % 2 ? 256 : 0);
                kbuf out;
                compat::inspect(name, reinterpret_cast<const uint8_t*>(g.data), g.size, out);
                out.release();
                g.release();
                ++iters;
            }
            f.release();
        }
        CHECK(iters == 5 * 150 * M, "fuzz: 750 executaveis ELF/PE/Mach-O corrompidos inspecionados sem falha de memoria");
    }
}

// HTML: paginas reais mutadas (bytes e pedacos de marcacao quebrada) entregues ao Navegador
// de verdade, que interpreta, monta o layout e desenha cada uma.
void test_browser_fuzz(Sim& s) {
    (void)s;
    DesktopEnvironment& d = kernel_desktop();
    OmniFS& fs = kernel_fs();
    close_all();
    d.focus_for_test(WIN_BROWSER);
    BrowserApp& b = d.browser();
    int dir = fs.mkdirs(OmniFS::ROOT, "/tmp/fuzz_html");
    static const char* seeds[] = {"/disco/site/index.html", "/disco/site/sobre.html"};
    static const char* TOK[] = {"<b>", "</b>", "<table><tr><td>", "</table>", "<a href=\"", "<a href=x>", "&#", "&amp", "&#99999999;", "<!--", "-->", "<pre>",
                                "<ul><li>", "</li></ul>", "<h1>", "<br", "<img src=\"img/a.png\">", "\"", "<", ">", "<script>", "</script>", "<style>", "<p align=", "\0"};
    fuzz::Rng r{4242u};
    int iters = 0;
    for (const char* sp : seeds) {
        int sn = fs.resolve(sp, OmniFS::ROOT);
        if (sn < 0 || dir < 0) continue;
        kbuf f;
        f.append(fs.node(sn).content, static_cast<size_t>(fs.node(sn).size_bytes));
        for (int it = 0; it < 40; ++it) {
            kbuf g;
            g.append(f.data, f.size);
            if (it % 2) fuzz::mutate(g, r);
            else {                                             // insere pedacos de marcacao em lugares aleatorios
                int k = 1 + static_cast<int>(r.below(12));
                for (int i = 0; i < k; ++i) {
                    const char* t = TOK[r.below(sizeof(TOK) / sizeof(TOK[0]))];
                    size_t tl = *t ? kstd::strlen(t) : 1, at = r.below(static_cast<uint32_t>(g.size + 1));
                    kbuf h;
                    h.append(g.data, at);
                    h.append(t, tl);
                    h.append(g.data + at, g.size - at);
                    g.release();
                    g = h;
                }
            }
            int nd = fs.find_child(dir, "p.html");
            if (nd < 0) nd = fs.create(dir, "p.html", false);
            if (nd >= 0 && fs.write_bin(nd, g.data, g.size, false) == FsError::OK) { b.open_node(nd); run_ms(40); }
            g.release();
            ++iters;
        }
        f.release();
    }
    fs.remove_tree(dir);
    CHECK(iters == 80 && kheap().check(), "fuzz: 80 paginas HTML corrompidas interpretadas, diagramadas e desenhadas pelo Navegador sem falha de memoria");
    close_all();
}

