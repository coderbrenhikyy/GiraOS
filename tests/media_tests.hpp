// Testes de midia: decodificador H.264 (bit a bit contra a decodificacao do ffmpeg),
// leitor MP4 (video e audio MP3/FLAC/PCM/AAC-LC), codificador H.264 e FLAC
// (ida e volta), fontes do Revela com cache de quadros, e arquivos corrompidos sob ASan.

namespace media_t {
// Compara o quadro atual do decodificador (recortado) com o quadro 'frame' do .yuv de referencia.
// Retorna o numero de amostras diferentes (0 = identico); -1 se a referencia acabou.
static long diff_frame(const h264::Decoder& d, const kbuf& ref, int frame) {
    const h264::Picture& p = d.output();
    int W = d.width(), H = d.height(), cx = d.crop_x(), cy = d.crop_y();
    size_t fs = static_cast<size_t>(W) * static_cast<size_t>(H) * 3 / 2;
    if ((static_cast<size_t>(frame) + 1) * fs > ref.size) return -1;
    const uint8_t* r = reinterpret_cast<const uint8_t*>(ref.data) + fs * static_cast<size_t>(frame);
    long bad = 0;
    for (int pl = 0; pl < 3; ++pl) {
        int w = pl ? W / 2 : W, h = pl ? H / 2 : H, ox = pl ? cx / 2 : cx, oy = pl ? cy / 2 : cy, S = pl ? p.w / 2 : p.w;
        const uint8_t* src = pl == 0 ? p.y : pl == 1 ? p.u : p.v;
        const uint8_t* rr = r + (pl == 0 ? 0 : pl == 1 ? static_cast<size_t>(W) * H : static_cast<size_t>(W) * H * 5 / 4);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) bad += src[static_cast<size_t>(y + oy) * static_cast<size_t>(S) + static_cast<size_t>(x + ox)] != rr[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
    }
    return bad;
}
static h264::Decoder* new_decoder() { void* m = kmalloc(sizeof(h264::Decoder)); return m ? new (m) h264::Decoder() : nullptr; }
static void free_decoder(h264::Decoder* d) { if (d) { d->~Decoder(); kfree(d); } }
static double psnr_y(const uint8_t* a, const uint8_t* b, int w, int h, int sa, int sb) {
    double se = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { int d = a[y * sa + x] - b[y * sb + x]; se += d * d; }
    double mse = se / (static_cast<double>(w) * h);
    return mse <= 0 ? 99.0 : 10.0 * kmath::log(255.0 * 255.0 / mse) / kmath::log(10.0);
}
} // namespace media_t

void test_media() {
    printf("-- Midia: H.264 Baseline x ffmpeg, MP4, codificadores H.264/FLAC e fontes do Revela\n");
    // ---------------------------------------------------------------- 1) decodificador x ffmpeg
    static const char* V[] = {"basico", "refs_fatias", "qp_baixo", "qp_alto", "desbloqueio", "sem_desbloqueio", "intra_restrito", "particoes", "mandelbrot"};
    bool all = true, any = false;
    int frames_total = 0;
    char line[512] = "  quadros identicos ao ffmpeg:";
    for (const char* nm : V) {
        char p1[64] = "h264/", p2[64] = "h264/";
        kstd::strcat_safe(p1, nm, sizeof(p1)); kstd::strcat_safe(p1, ".mp4", sizeof(p1));
        kstd::strcat_safe(p2, nm, sizeof(p2)); kstd::strcat_safe(p2, ".yuv", sizeof(p2));
        kbuf f, ref;
        if (!host_read(p1, f) || !host_read(p2, ref)) { all = false; continue; }
        any = true;
        mp4::Demuxer m;
        h264::Decoder* d = media_t::new_decoder();
        int n = 0, good = 0;
        if (m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.video() >= 0) {
            mp4::Track& t = m.tracks[m.video()];
            if (d->set_avcc(t.cfg, t.cfg_len))
                for (uint32_t k = 0; k < t.n; ++k) {
                    uint32_t len;
                    const uint8_t* s = m.sample(t, k, len);
                    if (!s || !d->decode_sample(s, len)) continue;
                    good += media_t::diff_frame(*d, ref, n) == 0;
                    ++n;
                }
        }
        int want = d && d->width() > 0 ? static_cast<int>(ref.size / (static_cast<size_t>(d->width()) * static_cast<size_t>(d->height()) * 3 / 2)) : -1;
        if (n == 0 || good != n || n != want) { all = false; printf("  [h264] %s: %d/%d quadros iguais (ref %d) %s\n", nm, good, n, want, d->error ? d->error : ""); }
        frames_total += n;
        char t[48] = " ";
        kstd::strcat_safe(t, nm, sizeof(t)); kstd::strcat_safe(t, "=", sizeof(t)); kstd::cat_u64(t, static_cast<uint64_t>(good), sizeof(t));
        kstd::strcat_safe(line, t, sizeof(line));
        media_t::free_decoder(d);
        m.release(); f.release(); ref.release();
    }
    printf("%s\n", line);
    CHECK(any && all, "h264: 9 fluxos do libx264 (fatias, 4 referencias, QP 2 e 51, desbloqueio, intra restrito, particoes 4x4) iguais bit a bit ao ffmpeg");
    {   // Annex B (codigos de inicio, sem MP4)
        kbuf f, ref;
        int n = 0, good = 0;
        if (host_read("h264/basico.264", f) && host_read("h264/basico.yuv", ref)) {
            h264::Decoder* d = media_t::new_decoder();
            d->decode_annexb(reinterpret_cast<const uint8_t*>(f.data), f.size, [&](h264::Decoder& dd) { good += media_t::diff_frame(dd, ref, n) == 0; ++n; });
            media_t::free_decoder(d);
        }
        CHECK(n == 24 && good == 24, "h264: fluxo Annex B (.264) decodifica os 24 quadros iguais ao ffmpeg");
        f.release(); ref.release();
    }
    {   // perfil High: recusado com mensagem clara (sem travar)
        kbuf f;
        bool refused = false;
        if (host_read("h264/high.mp4", f)) {
            mp4::Demuxer m;
            h264::Decoder* d = media_t::new_decoder();
            if (m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.video() >= 0) {
                mp4::Track& t = m.tracks[m.video()];
                d->set_avcc(t.cfg, t.cfg_len);
                uint32_t len;
                const uint8_t* s = m.sample(t, 0, len);
                refused = s && !d->decode_sample(s, len) && d->error && kstd::contains(d->error, "CABAC");
            }
            media_t::free_decoder(d);
            m.release();
        }
        CHECK(refused, "h264: perfil High (CABAC) recusado com mensagem clara");
        f.release();
    }
    // ---------------------------------------------------------------- 2) audio dentro do MP4/MOV
    {
        struct A { const char* file; mp4::Codec codec; };
        const A cases[] = {{"h264/com_mp3.mp4", mp4::Codec::MP3}, {"h264/com_flac.mp4", mp4::Codec::FLAC}, {"h264/com_pcm.mov", mp4::Codec::PCM}};
        int ok = 0;
        for (const A& a : cases) {
            kbuf f;
            if (!host_read(a.file, f)) continue;
            mp4::Demuxer m;
            bool good = m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.audio() >= 0 && m.tracks[m.audio()].codec == a.codec && m.tracks[m.audio()].supported() &&
                        m.tracks[m.audio()].rate == 44100 && m.tracks[m.audio()].channels == 2 && m.video() >= 0 && m.tracks[m.video()].n == 36;
            ok += good;
            if (!good) printf("  [mp4] %s: %s\n", a.file, m.error ? m.error : "faixa de audio inesperada");
            m.release(); f.release();
        }
        CHECK(ok == 3, "mp4: faixas de audio MP3 (esds 0x6B), FLAC (dfLa) e PCM (sowt no .mov) reconhecidas, 36 quadros de video");
        kbuf f;
        bool aac = false;
        if (host_read("h264/com_aac.mp4", f)) {
            mp4::Demuxer m;
            aac = m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.audio() >= 0 && m.tracks[m.audio()].codec == mp4::Codec::AAC && m.tracks[m.audio()].supported() &&
                  m.tracks[m.audio()].media_start == 1024 && m.tracks[m.audio()].edit_dur > 0 && m.video() >= 0;
            // perfis que o decodificador nao cobre continuam recusados com motivo
            const uint8_t main_asc[2] = {0x0A, 0x10}, he_asc[5] = {0x2B, 0x92, 0x08, 0x00, 0x00}, lc960[2] = {0x12, 0x14};
            audio::aacd::Asc a1 = audio::aacd::parse_asc(main_asc, 2), a2 = audio::aacd::parse_asc(he_asc, 5), a3 = audio::aacd::parse_asc(lc960, 2);
            aac = aac && a1.err && kstd::contains(a1.err, "Main") && !a2.err && a2.sbr && a2.aot == 2 && a3.err && kstd::contains(a3.err, "960");
            m.release();
        }
        CHECK(aac, "mp4: faixa AAC-LC aceita (esds, atraso de 1024 da lista de edicao); AAC Main e quadros de 960 recusados; HE-AAC le a camada base");
        f.release();
    }
    {   // FLAC e PCM dentro do contêiner, decodificados, contra o PCM do ffmpeg
        OmniFS& fs = ufs();
        struct S { const char* host; const char* name; const char* ref; double min_snr; };
        const S cases[] = {{"h264/com_flac.mp4", "com_flac.mp4", "h264/com_flac.mp4.s16", 90}, {"h264/com_pcm.mov", "com_pcm.mov", "h264/com_pcm.mov.s16", 90},
                           {"h264/com_mp3.mp4", "com_mp3.mp4", "h264/com_mp3.mp4.s16", 25}, {"h264/com_aac.mp4", "com_aac.mp4", "h264/com_aac.mp4.s16", 80}};
        int good = 0;
        int dir = fs.mkdirs(OmniFS::ROOT, "/teste_midia");
        for (const S& c : cases) {
            kbuf f, ref;
            if (!host_read(c.host, f) || !host_read(c.ref, ref)) continue;
            int nd = fs.create_bin(dir, c.name, false, f.data, f.size);
            media::Source src;
            bool ok = nd >= 0 && src.open(fs, nd, 900 + static_cast<uint32_t>(good)) && src.kind == media::Kind::MP4 && src.has_audio && src.load_audio();
            // a fonte reamostra para 48 kHz: compara contra a referencia (44,1 kHz) reamostrada aqui do mesmo jeito
            double snr = -1;
            if (ok) {
                media::Pcm rp{};
                media::PcmBuilder b;
                const int16_t* rd = reinterpret_cast<const int16_t*>(ref.data);
                if (b.begin(rp, 44100, static_cast<double>(ref.size / 4) / 44100.0)) { b.push(rd, static_cast<int>(ref.size / 4), 2); b.finish(); }
                int lag = 0;
                snr = snr_db(src.pcm.d, static_cast<size_t>(src.pcm.frames) * 2, rp.d, static_cast<size_t>(rp.frames) * 2, 2, &lag);
                rp.release();
                ok = snr >= c.min_snr && src.duration > 1.4 && src.duration < 1.6;
            }
            if (!ok) printf("  [fonte] %s: snr %.1f, %s\n", c.name, snr, src.error ? src.error : "-");
            good += ok;
            src.release(); f.release(); ref.release();
        }
        CHECK(good == 4, "fontes: audio FLAC e PCM do contêiner iguais ao ffmpeg (>= 90 dB), AAC-LC >= 80 dB apos reamostrar; MP3 do MP4 coerente");
    }
    // ---------------------------------------------------------------- 3) codificador H.264 (ida e volta)
    {
        const int W = 176, H = 100, N = 20;
        void* em = kmalloc(sizeof(h264::Encoder));
        h264::Encoder* enc = em ? new (em) h264::Encoder() : nullptr;
        h264::Encoder::Config c;
        c.width = W; c.height = H; c.qp = 24; c.gop = 8; c.fps_num = 24;
        bool ok = enc && enc->begin(c);
        uint32_t* rgb = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(W) * H * 4));
        mp4::Writer wr;
        kbuf av, sample, file;
        int vt = -1;
        if (ok) { enc->avcc(av); vt = wr.add_video(W, H, 90000, reinterpret_cast<const uint8_t*>(av.data), av.size); }
        double worst = 99;
        int keys = 0;
        for (int f = 0; ok && f < N; ++f) {
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    int r = 40 + x, gg = 30 + y * 2, b = 120 + ((x + y) & 31);
                    int dx = x - (20 + f * 6), dy = y - 50;
                    if (dx * dx + dy * dy < 220) { r = 250; gg = 220; b = 60; }
                    if (((x / 8) + (y / 8) + f) % 7 == 0) { r /= 2; gg /= 2; }
                    rgb[y * W + x] = 0xFF000000u | static_cast<uint32_t>(kstd::clamp_i32(r, 0, 255)) << 16 | static_cast<uint32_t>(kstd::clamp_i32(gg, 0, 255)) << 8 | static_cast<uint32_t>(b);
                }
            bool key;
            ok = enc->encode_rgb(rgb, W, sample, key) && wr.add_sample(vt, sample.data, sample.size, 3750, key);
            keys += key;
            // PSNR de luma da reconstrucao (o que qualquer decodificador mostra) contra a fonte convertida
            const h264::Picture& o = enc->decoder().output();
            uint8_t* src_y = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(W) * H));
            for (int i = 0; i < W * H; ++i) { uint32_t p = rgb[i]; int R = (p >> 16) & 255, G = (p >> 8) & 255, B = p & 255; src_y[i] = static_cast<uint8_t>(((66 * R + 129 * G + 25 * B + 128) >> 8) + 16); }
            double ps = media_t::psnr_y(src_y, o.y, W, H, W, o.w);
            if (ps < worst) worst = ps;
            kfree(src_y);
        }
        ok = ok && wr.finish(file);
        // relendo o MP4 gerado com o leitor do GiraOS
        int frames = 0;
        if (ok) {
            mp4::Demuxer m;
            h264::Decoder* d = media_t::new_decoder();
            if (m.open(reinterpret_cast<const uint8_t*>(file.data), file.size) && m.video() >= 0) {
                mp4::Track& t = m.tracks[m.video()];
                if (d->set_avcc(t.cfg, t.cfg_len) && t.width == W && t.height == H && t.fps_milli() == 24000)
                    for (uint32_t k = 0; k < t.n; ++k) { uint32_t len; const uint8_t* s = m.sample(t, k, len); frames += s && d->decode_sample(s, len) && !d->corrupt && d->width() == W && d->height() == H; }
            }
            media_t::free_decoder(d);
            m.release();
        }
        printf("  codificador H.264: %d quadros (%d chave), %zu bytes, pior PSNR(Y) %.1f dB\n", N, keys, file.size, worst);
        CHECK(ok && frames == N && keys == 3 && worst > 36.0, "h264: codificador gera MP4 que o leitor relê (176x100 recortado, I a cada 8, PSNR > 36 dB)");
        if (enc) { enc->~Encoder(); kfree(enc); }
        if (rgb) kfree(rgb);
        wr.release(); av.release(); sample.release(); file.release();
    }
    {   // erros de configuracao
        void* em = kmalloc(sizeof(h264::Encoder));
        h264::Encoder* enc = new (em) h264::Encoder();
        h264::Encoder::Config c;
        c.width = 33; c.height = 20;
        bool odd = !enc->begin(c);
        c.width = 8; c.height = 8;
        bool tiny = !enc->begin(c);
        enc->~Encoder(); kfree(em);
        CHECK(odd && tiny, "h264: codificador recusa tamanho impar ou menor que um macrobloco");
    }
    // ---------------------------------------------------------------- 4) FLAC (ida e volta)
    {
        const int N = 30000;
        int16_t* pcm = static_cast<int16_t*>(kmalloc(sizeof(int16_t) * N * 2));
        uint32_t seed = 9;
        for (int i = 0; i < N; ++i) {
            seed = seed * 1664525u + 1013904223u;
            int noise = static_cast<int>((seed >> 22) % 64) - 32;
            int l = static_cast<int>(8000 * kmath::sin(i * 0.0627)) + noise, r = static_cast<int>(6000 * kmath::sin(i * 0.0411 + 1)) + noise / 2;
            if (i > 10000 && i < 15000) { l = 0; r = 0; }
            if (i > 20000 && i < 21000) { l = (seed & 1) ? 32767 : -32768; r = -l; }
            pcm[2 * i] = static_cast<int16_t>(l); pcm[2 * i + 1] = static_cast<int16_t>(r);
        }
        flac::Encoder e;
        e.begin(48000, 2);
        kbuf frames, file;
        for (int i = 0; i < N; i += flac::Encoder::BLOCK) e.frame(pcm + 2 * i, N - i < flac::Encoder::BLOCK ? N - i : flac::Encoder::BLOCK, frames);
        e.file_header(file);
        file.append(frames.data, frames.size);
        audio::FlacDecoder d;
        bool ok = d.open(reinterpret_cast<const uint8_t*>(file.data), file.size);
        int16_t buf[8192];
        long got = 0, bad = 0;
        int n;
        while (ok && (n = d.decode(buf, 4096)) > 0) { for (int i = 0; i < n * 2 && got * 2 + i < N * 2; ++i) bad += buf[i] != pcm[got * 2 + i]; got += n; }
        printf("  FLAC: %zu bytes (%.0f%% do PCM), %ld amostras de volta\n", file.size, 100.0 * file.size / (N * 4.0), got);
        CHECK(ok && got == N && bad == 0 && d.rate() == 48000, "flac: codificador sem perdas (preditores fixos, Rice, M/S, constante, verbatim) relido igual");
        d.release(); e.release(); kfree(pcm); frames.release(); file.release();
    }
    // ---------------------------------------------------------------- 5) fontes e cache de quadros
    {
        OmniFS& fs = ufs();
        media::Source v, g, im, a;
        int nv = fs.resolve("/disco/videos/mar_ao_entardecer.mp4", OmniFS::ROOT), ng = fs.resolve("/disco/videos/por_do_sol.gvq", OmniFS::ROOT);
        int ni = fs.resolve("/disco/fotos/entardecer.png", OmniFS::ROOT), na = fs.resolve("/disco/musicas/wav_s16_estereo.wav", OmniFS::ROOT);
        bool ov = nv >= 0 && v.open(fs, nv, 1001) && v.kind == media::Kind::MP4 && v.w == 320 && v.h == 180 && v.frames == 72 && v.fps_milli == 24000 && v.has_audio;
        bool og = ng >= 0 && g.open(fs, ng, 1002) && g.kind == media::Kind::GVQ && g.frames == 48;
        bool oi = ni >= 0 && im.open(fs, ni, 1003) && im.kind == media::Kind::IMAGE && im.w == 640;
        bool oa = na >= 0 && a.open(fs, na, 1004) && a.kind == media::Kind::AUDIO && a.pcm.frames > 48000 && a.pcm.peaks;
        CHECK(ov && og && oi && oa, "fontes: MP4 (320x180, 72 quadros, 24 qps, com audio), GVQ, foto e WAV (PCM 48 kHz + forma de onda)");
        // acesso aleatorio: o quadro 40 decodificado direto e igual ao obtido em sequencia
        img::Image q1, q2;
        bool seq = true;
        for (int f = 0; f <= 40 && seq; ++f) { q1.release(); seq = v.decode(f, q1); }
        media::Source v2;
        bool rnd = v2.open(fs, nv, 1005) && v2.decode(40, q2);
        bool same = seq && rnd && q1.w == q2.w && q1.h == q2.h && memcmp(q1.px, q2.px, static_cast<size_t>(q1.w) * q1.h * 4) == 0;
        CHECK(same, "fontes: quadro 40 por acesso aleatorio (desde o quadro-chave) igual ao decodificado em sequencia");
        q1.release(); q2.release(); v2.release();
        // cache com orcamento: muitos quadros nao passam do limite e os recentes ficam
        media::FrameCache& c = media::cache();
        size_t old_budget = c.budget;
        c.clear();
        c.budget = 2u << 20;                          // 2 MB (~9 quadros 320x180)
        for (int f = 0; f < 30; ++f) v.proxy(f);
        bool within = c.used <= c.budget && c.count() >= 5 && c.count() <= 10;
        uint64_t h0 = c.hits;
        bool hit = v.proxy(29) && c.hits == h0 + 1;
        c.drop_source(v.id);
        bool dropped = c.count() == 0 && c.used == 0;
        c.budget = old_budget;
        CHECK(within && hit && dropped, "cache de quadros: respeita o orcamento (LRU), acerta o recente e solta a fonte fechada");
        v.release(); g.release(); im.release(); a.release();
        // GIF animado como clipe: linha do tempo em centesimos com o atraso de cada quadro
        // (o ffmpeg alterna 8 e 9 cs a 12 qps); o quadro mostrado em cada instante e o do tocador
        media::Source gs;
        int ngif = fs.resolve("/disco/fotos/fractal_animado.gif", OmniFS::ROOT);
        bool og2 = ngif >= 0 && gs.open(fs, ngif, 1006) && gs.kind == media::Kind::GIF && gs.w == 200 && gs.h == 150 && gs.fps_milli == 100000;
        void* pm = kmalloc(sizeof(img::GifPlayer));
        img::GifPlayer* pl = new (pm) img::GifPlayer();
        bool popen = ngif >= 0 && pl->open(reinterpret_cast<const uint8_t*>(fs.node(ngif).content), static_cast<size_t>(fs.node(ngif).size_bytes), nullptr);
        int32_t total = 0;
        bool map_ok = og2 && popen && pl->frame_count() == 16;
        for (int i = 0; map_ok && i < pl->frame_count(); ++i) {
            int32_t d = pl->frame_delay_ms(i) / 10;
            for (int32_t k = 0; k < d; ++k) if (gs.gif_frame_of(total + k) != i) map_ok = false;
            total += d;
        }
        map_ok = map_ok && gs.frames == total && total >= 120 && total <= 140 && gs.duration > total / 100.0 - 0.001 && gs.duration < total / 100.0 + 0.001;
        // conteudo: adiante e depois de volta no tempo, igual ao tocador no mesmo quadro
        bool px_ok = map_ok;
        static constexpr int32_t AT[] = {50, 132, 17, 0, 90};
        for (int32_t f : AT) {
            img::Image q;
            if (!px_ok || !gs.decode(f, q) || !pl->seek(gs.gif_frame_of(f), nullptr) || q.w != 200 || memcmp(q.px, pl->pixels(), 200 * 150 * 4) != 0) px_ok = false;
            q.release();
        }
        // previa: um item de cache por quadro do GIF (dois instantes do mesmo quadro = mesmo item)
        int32_t s2 = gs.gif_frame_of(20) == gs.gif_frame_of(21) ? 20 : 30;
        const img::Image* p1 = gs.proxy(s2);
        const img::Image* p2 = gs.proxy(s2 + 1);
        char desc[96];
        gs.describe(desc, sizeof(desc));
        printf("  GIF como clipe: %s (%d centesimos)\n", desc, total);
        CHECK(map_ok && px_ok && p1 && p1 == p2 && has_c(desc, "GIF animado"),
              "fontes: GIF animado vira clipe com o atraso de cada quadro (8/9 cs) e o quadro certo em cada instante, adiante e de volta");
        c.drop_source(gs.id);
        pl->release(); kfree(pm);
        gs.release();
    }
    // ---------------------------------------------------------------- 6) arquivos corrompidos (ASan/UBSan)
    {
        static const char* F[] = {"h264/basico.mp4", "h264/particoes.mp4", "h264/intra_restrito.mp4", "h264/com_mp3.mp4", "h264/refs_fatias.mp4"};
        uint32_t seed = 77;
        auto rnd = [&]() { seed = seed * 1664525u + 1013904223u; return seed >> 8; };
        int iters = 0, frames = 0;
        for (const char* fn : F) {
            kbuf f;
            if (!host_read(fn, f)) continue;
            for (int it = 0; it < 60; ++it) {
                kbuf g;
                g.append(f.data, f.size);
                int mode = it % 3, flips = 1 + static_cast<int>(rnd() % 40);
                for (int k = 0; k < flips; ++k) {
                    size_t pos = rnd() % g.size;
                    if (mode == 0) g.data[pos] = static_cast<char>(g.data[pos] ^ (1 << (rnd() % 8)));
                    else if (mode == 1) g.data[pos] = static_cast<char>(rnd());
                    else if (pos > 64) { g.size = pos; break; }
                }
                mp4::Demuxer m;
                if (m.open(reinterpret_cast<const uint8_t*>(g.data), g.size) && m.video() >= 0 && m.tracks[m.video()].codec == mp4::Codec::H264) {
                    h264::Decoder* d = media_t::new_decoder();
                    mp4::Track& t = m.tracks[m.video()];
                    if (d->set_avcc(t.cfg, t.cfg_len))
                        for (uint32_t k = 0; k < t.n; ++k) {
                            uint32_t len;
                            const uint8_t* s = m.sample(t, k, len);
                            if (s && d->decode_sample(s, len)) {
                                ++frames;
                                uint32_t* px = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(d->width()) * d->height() * 4 + 4));
                                if (px) { d->to_rgb(px); kfree(px); }
                            }
                        }
                    media_t::free_decoder(d);
                }
                m.release();
                g.release();
                ++iters;
            }
            f.release();
        }
        printf("  %d arquivos MP4/H.264 corrompidos, %d quadros produzidos sem falha de memoria\n", iters, frames);
        CHECK(iters == 300, "h264/mp4: 300 arquivos com bits trocados, bytes aleatorios e truncados sem travar (ASan/UBSan)");
    }
    (void)frames_total;
}
