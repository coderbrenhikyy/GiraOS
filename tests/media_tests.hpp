// Testes de midia: decodificador H.264 Baseline/Main/High (bit a bit contra a decodificacao do ffmpeg),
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
// Copia o quadro atual do decodificador (recortado, 4:2:0 planar) para dst
static void copy_frame(const h264::Decoder& d, uint8_t* dst) {
    const h264::Picture& p = d.output();
    int W = d.width(), H = d.height(), cx = d.crop_x(), cy = d.crop_y();
    for (int pl = 0; pl < 3; ++pl) {
        int w = pl ? W / 2 : W, h = pl ? H / 2 : H, ox = pl ? cx / 2 : cx, oy = pl ? cy / 2 : cy, S = pl ? p.w / 2 : p.w;
        const uint8_t* src = pl == 0 ? p.y : pl == 1 ? p.u : p.v;
        uint8_t* o = dst + (pl == 0 ? 0 : pl == 1 ? static_cast<size_t>(W) * H : static_cast<size_t>(W) * H * 5 / 4);
        for (int y = 0; y < h; ++y) memcpy(o + static_cast<size_t>(y) * static_cast<size_t>(w), src + static_cast<size_t>(y + oy) * static_cast<size_t>(S) + static_cast<size_t>(ox), static_cast<size_t>(w));
    }
}
// Decodifica um MP4 inteiro e compara em ORDEM DE EXIBICAO (pts do MP4) com o .yuv do ffmpeg.
// good: quadros identicos; n: quadros produzidos; want: quadros da referencia.
static void decode_display_order(const kbuf& f, const kbuf& ref, int& good, int& n, int& want, const char*& err) {
    good = n = 0; want = -1; err = nullptr;
    mp4::Demuxer m;
    h264::Decoder* d = new_decoder();
    if (d && m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.video() >= 0) {
        mp4::Track& t = m.tracks[m.video()];
        uint8_t* store = nullptr;
        int64_t* pts = nullptr;
        size_t fs = 0;
        if (d->set_avcc(t.cfg, t.cfg_len))
            for (uint32_t k = 0; k < t.n; ++k) {
                uint32_t len;
                const uint8_t* s = m.sample(t, k, len);
                if (!s || !d->decode_sample(s, len)) continue;
                if (!store) {
                    fs = static_cast<size_t>(d->width()) * static_cast<size_t>(d->height()) * 3 / 2;
                    store = static_cast<uint8_t*>(kmalloc(fs * t.n));
                    pts = static_cast<int64_t*>(kmalloc(sizeof(int64_t) * t.n));
                    if (!store || !pts) break;
                    want = static_cast<int>(ref.size / fs);
                }
                copy_frame(*d, store + fs * static_cast<size_t>(n));
                pts[n++] = t.pts(k);
            }
        // ordena por pts (insercao: so os quadros B trocam de lugar) e compara
        int* ord = n ? static_cast<int*>(kmalloc(sizeof(int) * static_cast<size_t>(n))) : nullptr;
        if (ord) {
            for (int i = 0; i < n; ++i) ord[i] = i;
            for (int i = 1; i < n; ++i) { int v = ord[i], j = i - 1; while (j >= 0 && pts[ord[j]] > pts[v]) { ord[j + 1] = ord[j]; --j; } ord[j + 1] = v; }
            for (int i = 0; i < n && i < want; ++i) good += memcmp(store + fs * static_cast<size_t>(ord[i]), ref.data + fs * static_cast<size_t>(i), fs) == 0;
            kfree(ord);
        }
        if (store) kfree(store);
        if (pts) kfree(pts);
    }
    err = d ? d->error : "memoria";
    free_decoder(d);
    m.release();
}
static double psnr_y(const uint8_t* a, const uint8_t* b, int w, int h, int sa, int sb) {
    double se = 0;
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) { int d = a[y * sa + x] - b[y * sb + x]; se += d * d; }
    double mse = se / (static_cast<double>(w) * h);
    return mse <= 0 ? 99.0 : 10.0 * kmath::log(255.0 * 255.0 / mse) / kmath::log(10.0);
}
} // namespace media_t

void test_media() {
    printf("-- Midia: H.264 Baseline/Main/High x ffmpeg, MP4, codificadores H.264/FLAC e fontes do Revela\n");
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
    {   // perfis Main e High, em ordem de exibicao (pts), bit a bit contra o ffmpeg
        static const char* HP[] = {"cabac_ip", "cabac_wp", "cabac_b", "cabac_b_temporal", "temporal_piramide", "main_cavlc_b", "high_completo",
                                   "high_cavlc", "high_cqm", "cqm_arquivo", "cabac_fatias", "qp_baixo_high", "gop_aberto"};
        bool hall = true;
        int hframes = 0, hgood = 0, nvec = 0;
        char hline[640] = "  Main/High identicos ao ffmpeg:";
        for (const char* nm : HP) {
            char p1[64] = "h264/", p2[64] = "h264/";
            kstd::strcat_safe(p1, nm, sizeof(p1)); kstd::strcat_safe(p1, ".mp4", sizeof(p1));
            kstd::strcat_safe(p2, nm, sizeof(p2)); kstd::strcat_safe(p2, ".yuv", sizeof(p2));
            kbuf f, ref;
            if (!host_read(p1, f) || !host_read(p2, ref)) { hall = false; continue; }
            int good = 0, n = 0, want = 0;
            const char* err = nullptr;
            media_t::decode_display_order(f, ref, good, n, want, err);
            if (n == 0 || good != n || n != want) { hall = false; printf("  [h264] %s: %d/%d quadros iguais (ref %d) %s\n", nm, good, n, want, err ? err : ""); }
            hframes += n; hgood += good; ++nvec;
            char t[48] = " ";
            kstd::strcat_safe(t, nm, sizeof(t)); kstd::strcat_safe(t, "=", sizeof(t)); kstd::cat_u64(t, static_cast<uint64_t>(good), sizeof(t));
            kstd::strcat_safe(hline, t, sizeof(hline));
            f.release(); ref.release();
        }
        printf("%s\n", hline);
        printf("  Main/High: %d de %d quadros identicos em %d fluxos\n", hgood, hframes, nvec);
        CHECK(nvec == 13 && hall,
              "h264: 13 fluxos Main/High (CABAC, quadros B espaciais/temporais/piramide, ponderada explicita e implicita, 8x8, matrizes JVT e de arquivo, fatias, QP 3, GOP aberto) iguais bit a bit ao ffmpeg");
    }
    {   // Annex B com quadros B: a saida vem em ordem de decodificacao; o POC (e o IDR) ordena a exibicao
        kbuf f, ref;
        int n = 0, good = 0;
        if (host_read("h264/cabac_b.264", f) && host_read("h264/cabac_b.yuv", ref)) {
            h264::Decoder* d = media_t::new_decoder();
            const size_t fs = 160 * 96 * 3 / 2;
            uint8_t* store = static_cast<uint8_t*>(kmalloc(fs * 64));
            int64_t key[64];
            int idr = 0;
            d->decode_annexb(reinterpret_cast<const uint8_t*>(f.data), f.size, [&](h264::Decoder& dd) {
                if (n >= 64 || dd.width() != 160 || dd.height() != 96) return;
                if (dd.idr()) ++idr;
                key[n] = (static_cast<int64_t>(idr) << 32) + dd.poc();
                media_t::copy_frame(dd, store + fs * static_cast<size_t>(n));
                ++n;
            });
            int ord[64];
            for (int i = 0; i < n; ++i) ord[i] = i;
            for (int i = 1; i < n; ++i) { int v = ord[i], j = i - 1; while (j >= 0 && key[ord[j]] > key[v]) { ord[j + 1] = ord[j]; --j; } ord[j + 1] = v; }
            for (int i = 0; i < n && static_cast<size_t>(i + 1) * fs <= ref.size; ++i) good += memcmp(store + fs * static_cast<size_t>(ord[i]), ref.data + fs * static_cast<size_t>(i), fs) == 0;
            kfree(store);
            media_t::free_decoder(d);
        }
        CHECK(n == 30 && good == 30, "h264: Annex B com quadros B (CABAC) decodifica os 30 quadros; ordenados pelo POC ficam iguais ao ffmpeg");
        f.release(); ref.release();
    }
    {   // o que nao e suportado e recusado com mensagem clara, sem travar
        struct R { const char* file; const char* msg; bool optional; };
        static const R RJ[] = {{"h264/recusa_entrelacado.mp4", "entrelacado", false}, {"h264/recusa_sem_perdas.mp4", "sem perdas", false},
                               {"h264/recusa_croma422.mp4", "4:2:0", false}, {"h264/recusa_10bits.mp4", "8 bits", true}};
        int refused = 0, need = 0;
        for (const R& r : RJ) {
            kbuf f;
            if (!host_read(r.file, f)) { if (!r.optional) ++need; continue; }
            ++need;
            mp4::Demuxer m;
            h264::Decoder* d = media_t::new_decoder();
            bool ok = false;
            if (m.open(reinterpret_cast<const uint8_t*>(f.data), f.size) && m.video() >= 0) {
                mp4::Track& t = m.tracks[m.video()];
                bool opened = d->set_avcc(t.cfg, t.cfg_len);
                uint32_t len;
                const uint8_t* s = m.sample(t, 0, len);
                bool decoded = opened && s && d->decode_sample(s, len);
                ok = !decoded && d->error && kstd::contains(d->error, r.msg);
                if (!ok) printf("  [h264] %s: %s\n", r.file, d->error ? d->error : "(aceito)");
            }
            refused += ok;
            media_t::free_decoder(d);
            m.release();
            f.release();
        }
        CHECK(need >= 3 && refused == need, "h264: entrelacado, sem perdas, 4:2:2 e 10 bits recusados com mensagem clara (sem travar)");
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
            bool key = false;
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
        // MP4 High com quadros B (piramide, 4 B seguidos): o quadro f da fonte e o f-esimo em
        // ordem de exibicao, adiante, de tras para frente e salteado, igual ao ffmpeg
        kbuf hf, href;
        bool bh = host_read("h264/high_completo.mp4", hf) && host_read("h264/high_completo.yuv", href);
        int dir = fs.mkdirs(OmniFS::ROOT, "/teste_midia");
        int nh = bh ? fs.create_bin(dir, "high_completo.mp4", false, hf.data, hf.size) : -1;
        media::Source hs;
        bool oh = nh >= 0 && hs.open(fs, nh, 1007) && hs.kind == media::Kind::MP4 && hs.w == 192 && hs.h == 112 && hs.frames == 36;
        int okf = 0, tried = 0;
        if (oh) {
            const size_t fs1 = 192 * 112 * 3 / 2;
            h264::Picture rp;
            uint32_t* want = static_cast<uint32_t*>(kmalloc(192 * 112 * 4));
            bool alloc_ok = rp.alloc(192, 112) && want;
            auto check = [&](int32_t f) {
                ++tried;
                img::Image q;
                if (!alloc_ok || static_cast<size_t>(f + 1) * fs1 > href.size || !hs.decode(f, q) || q.w != 192 || q.h != 112) { q.release(); return; }
                memcpy(rp.buf, href.data + fs1 * static_cast<size_t>(f), fs1);
                h264::yuv_to_rgb(rp, 0, 0, 192, 112, want);
                okf += memcmp(q.px, want, 192 * 112 * 4) == 0;
                q.release();
            };
            for (int32_t f = 0; f < 36; ++f) check(f);                       // adiante (exportacao)
            for (int32_t f = 35; f >= 30; --f) check(f);                     // de tras para frente
            static constexpr int32_t J[] = {17, 3, 29, 0, 22, 9, 34, 1};     // salteado (busca)
            for (int32_t f : J) check(f);
            rp.release();
            if (want) kfree(want);
        }
        printf("  fonte MP4 High com quadros B: %d de %d quadros iguais ao ffmpeg (adiante, de volta e salteado)\n", okf, tried);
        CHECK(oh && tried == 50 && okf == tried, "fontes: MP4 High com quadros B entrega cada quadro na ordem de exibicao, adiante, de volta e salteado, igual ao ffmpeg");
        hs.release();
        hf.release(); href.release();
    }
    // ---------------------------------------------------------------- 6) arquivos corrompidos (ASan/UBSan)
    {
        static const char* F[] = {"h264/basico.mp4", "h264/particoes.mp4", "h264/intra_restrito.mp4", "h264/com_mp3.mp4", "h264/refs_fatias.mp4",
                                  "h264/cabac_b.mp4", "h264/high_completo.mp4", "h264/main_cavlc_b.mp4", "h264/cabac_wp.mp4", "h264/cqm_arquivo.mp4"};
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
        CHECK(iters == 600, "h264/mp4: 600 arquivos (Baseline, Main e High: CAVLC, CABAC, quadros B, ponderada, matrizes) com bits trocados, bytes aleatorios e truncados sem travar (ASan/UBSan)");
    }
    (void)frames_total;
}

