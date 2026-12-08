#pragma once
#include "decoder.hpp"
#include "mp3_tables.hpp"

// GiraAudio — decodificador MP3 (MPEG-1 Layer III) escrito do zero:
// cabecalhos, side info, reservatorio de bits, fatores de escala (scfsi),
// Huffman (tabelas da norma), requantizacao, estereo M/S e intensidade,
// reordenacao de blocos curtos, reducao de alias, IMDCT 36/12 com janelas,
// inversao de frequencia e banco de sintese polifasico de 32 sub-bandas.
// Tambem le ID3v1/ID3v2 e o cabecalho Xing/LAME (duracao e gapless).
namespace audio {

inline int g_mp3_window_variant = 2; // D[512-i] = D[i] com sinal alternado a cada 64: validado (103 dB vs. ffmpeg)

class Mp3Decoder : public Decoder {
public:
    bool open(const uint8_t* d, size_t n) override {
        d_ = d; n_ = n;
        build_tables();  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-06: a guarda 'static bool tables' era
        // uma race (duas threads decodificando no primeiro uso escreviam as
        // tabelas ao mesmo tempo; confirmado por TSan). A guarda agora vive
        // dentro de build_tables(), com spinlock atomico.
        size_t p = 0;
        if (n >= 10 && !memcmp(d, "ID3", 3)) {
            uint32_t sz = (static_cast<uint32_t>(d[6] & 0x7F) << 21) | ((d[7] & 0x7F) << 14) | ((d[8] & 0x7F) << 7) | (d[9] & 0x7F);
            id3v2_parse(meta_, d, kstd::min_u64(n, 10 + sz), d[3]);
            p = 10 + sz + ((d[5] & 0x10) ? 10 : 0);
        }
        if (n >= 128 && !memcmp(d + n - 128, "TAG", 3)) {
            end_ = n - 128;
            if (!meta_.title[0]) copy_tag(meta_.title, sizeof(meta_.title), d + n - 125, 30);
            if (!meta_.artist[0]) copy_tag(meta_.artist, sizeof(meta_.artist), d + n - 95, 30);
            if (!meta_.album[0]) copy_tag(meta_.album, sizeof(meta_.album), d + n - 65, 30);
        } else end_ = n;
        Header h;
        while (p + 4 <= end_ && !(parse_header(d + p, h) && p + h.size <= end_)) ++p;
        if (p + 4 > end_) return fail("nenhum quadro MP3 valido");
        if (h.lsf) return fail("MPEG-2/2.5 LSF nao suportado (somente MPEG-1 Layer III)");
        rate_ = h.rate;
        src_ch_ = out_ch_ = h.channels;
        kbps_ = h.kbps;
        first_ = pos_ = p;
        // Cabecalho Xing/Info (VBR) e tag LAME (atraso/preenchimento para gapless).
        size_t side = h.channels == 1 ? 17 : 32;
        const uint8_t* x = d + p + 4 + side;
        if (p + 4 + side + 120 <= end_ && (!memcmp(x, "Xing", 4) || !memcmp(x, "Info", 4))) {
            uint32_t flags = be32(x + 4);
            size_t q = 8;
            uint32_t frames = 0;
            if (flags & 1) { frames = be32(x + q); q += 4; }
            if (flags & 2) q += 4;
            if (flags & 4) q += 100;
            if (flags & 8) q += 4;
            auto alnum = [](uint8_t c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
            // Tag LAME: o codificador pode se identificar como "LAME", "Lavc", "Lavf"...
            if (p + 4 + side + q + 24 <= end_ && alnum(x[q]) && alnum(x[q + 1]) && alnum(x[q + 2]) && alnum(x[q + 3])) {
                const uint8_t* l = x + q + 21;
                enc_delay_ = (static_cast<uint32_t>(l[0]) << 4) | (l[1] >> 4);
                enc_pad_ = (static_cast<uint32_t>(l[1] & 0x0F) << 8) | l[2];
            }
            if (frames) {
                uint64_t raw = static_cast<uint64_t>(frames) * 1152;
                uint64_t trim = enc_delay_ + 529 + (enc_pad_ > 529 ? enc_pad_ - 529 : 0);
                total_ = raw > trim ? raw - trim : raw;
                kbps_ = static_cast<uint32_t>(((end_ - p) * 8ULL * rate_) / (raw * 1000));
            }
            pos_ = first_ = p + h.size; // quadro Info nao contem audio
            has_xing_ = true;
        }
        if (!total_) {
            uint64_t frames = 0;
            for (size_t q = pos_; q + 4 <= end_;) {
                Header t;
                if (!parse_header(d + q, t)) { ++q; continue; }
                ++frames;
                q += t.size;
            }
            total_ = frames * 1152;
        }
        if (!pcm_[0].reserve(1152) || !pcm_[1].reserve(1152)) return fail("sem memoria");
        rewind();
        return true;
    }

    // ---------------------------------------------------------------- v1.9: streaming
    // Modo continuo (radio pela Internet): os bytes chegam aos poucos por stream_feed();
    // next_block() devolve false quando falta o resto de um quadro (sem pular o cabecalho),
    // e a sincronizacao inicial exige 3 cabecalhos consecutivos coerentes (taxa, canais e
    // versao iguais), o que torna um falso sincronismo em dados aleatorios improvavel:
    // P(falso) <= (2^-11 * 1/3 ...)^2 por posicao.
    static constexpr size_t STREAM_CAP = 128 * 1024;
    bool open_stream() {
        build_tables();  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-06: idem open() (havia DUAS guardas 'tables'
        // independentes para as mesmas tabelas globais).
        if (!sbuf_) sbuf_ = static_cast<uint8_t*>(kmalloc(STREAM_CAP));
        if (!sbuf_) return fail("sem memoria");
        stream_ = true; synced_ = false;
        d_ = sbuf_; n_ = end_ = pos_ = first_ = 0;
        rate_ = 0; src_ch_ = out_ch_ = 2; kbps_ = 0; total_ = 0;
        if (!pcm_[0].reserve(1152) || !pcm_[1].reserve(1152)) return fail("sem memoria");
        rewind();
        return true;
    }
    size_t stream_room() const { return stream_ ? STREAM_CAP - (end_ - pos_) : 0; }
    size_t stream_buffered() const { return stream_ ? end_ - pos_ : 0; }
    bool   stream_synced() const { return synced_; }
    uint64_t stream_dropped() const { return dropped_; }
    // Acrescenta bytes; devolve quantos couberam.
    size_t stream_feed(const uint8_t* p, size_t n) {
        if (!stream_ || !sbuf_) return 0;
        if (pos_) { memmove(sbuf_, sbuf_ + pos_, end_ - pos_); end_ -= pos_; pos_ = 0; }
        size_t take = kstd::min_u64(n, STREAM_CAP - end_);
        memcpy(sbuf_ + end_, p, take);
        end_ += take; n_ = end_;
        if (!synced_) try_sync();
        return take;
    }

    bool rewind() override {
        pos_ = first_;
        res_len_ = 0;
        memset(overlap_, 0, sizeof(overlap_));
        memset(v_, 0, sizeof(v_));
        v_off_[0] = v_off_[1] = 0;
        skip_ = has_xing_ ? enc_delay_ + 529 : 0;
        emitted_ = 0;
        reset_pending();
        return true;
    }
    void release() override { pcm_[0].release(); pcm_[1].release(); if (sbuf_) { kfree(sbuf_); sbuf_ = nullptr; } stream_ = false; Decoder::release(); }
    const char* codec_name() const override { return "MP3 (MPEG-1 Layer III)"; }
    uint32_t frames_ok() const { return frames_ok_; }

protected:
    bool next_block() override {
        Header h;
        if (stream_) {
            if (!synced_ && !try_sync()) return false;
            for (;;) {
                if (pos_ + 4 > end_) return false;                 // espera mais bytes
                if (parse_header(d_ + pos_, h) && !h.lsf && h.rate == rate_ && h.channels == src_ch_) {
                    if (pos_ + h.size > end_) return false;        // quadro incompleto: espera
                    break;
                }
                ++pos_; ++dropped_;                                // lixo/metadado: ressincroniza
            }
        }
        while (pos_ + 4 <= end_) {
            if (parse_header(d_ + pos_, h) && pos_ + h.size <= end_ && !h.lsf) break;
            ++pos_;
        }
        if (pos_ + 4 > end_) return false;
        const uint8_t* f = d_ + pos_;
        size_t hdr = 4 + (h.crc ? 2 : 0);
        size_t side_len = h.channels == 1 ? 17 : 32;
        if (hdr + side_len > h.size) { pos_ += 1; return true; }
        SideInfo si;
        read_side_info(f + hdr, h, si);
        // Anexa os dados principais ao reservatorio.
        size_t main_len = h.size - hdr - side_len;
        if (res_len_ + main_len > sizeof(res_)) {
            size_t drop = res_len_ + main_len - sizeof(res_);
            memmove(res_, res_ + drop, res_len_ - drop);
            res_len_ -= drop;
        }
        memcpy(res_ + res_len_, f + hdr + side_len, main_len);
        size_t prev_len = res_len_;
        res_len_ += main_len;
        pos_ += h.size;
        if (si.main_data_begin > prev_len) { pend_frames_ = 0; return true; } // reservatorio incompleto
        BitReader br;
        br.init(res_, res_len_, prev_len - si.main_data_begin);
        float* out[2] = {pcm_[0].data, pcm_[1].data};
        for (int gr = 0; gr < 2; ++gr) {
            for (uint32_t ch = 0; ch < h.channels; ++ch) {
                Granule& g = si.gr[gr][ch];
                size_t part2_start = br.pos;
                read_scalefactors(br, si, gr, ch);
                huffman(br, g, part2_start + g.part2_3_length, is_[ch]);
                br.pos = part2_start + g.part2_3_length;
                requantize(g, sf_[ch], is_[ch], xr_[ch]);
            }
            if (h.mode == 1) stereo(h, si.gr[gr]);
            for (uint32_t ch = 0; ch < h.channels; ++ch) {
                Granule& g = si.gr[gr][ch];
                if (g.block_type == 2) reorder(g, xr_[ch]);
                antialias(g, xr_[ch]);
                hybrid(g, xr_[ch], ch);
                synthesis(ch, out[ch] + gr * 576);
            }
        }
        ++frames_ok_;
        // Gapless: descarta o atraso do codificador e o preenchimento final.
        int start = 0, count = 1152;
        if (skip_ > 0) { start = static_cast<int>(kstd::min_u64(skip_, 1152)); skip_ -= static_cast<uint64_t>(start); count -= start; }
        if (total_ && emitted_ + static_cast<uint64_t>(count) > total_) count = static_cast<int>(total_ > emitted_ ? total_ - emitted_ : 0);
        emitted_ += static_cast<uint64_t>(count);
        float* chans[2] = {out[0] + start, out[1] + start};
        if (count <= 0) { pend_frames_ = 0; return true; }
        return push_planar_float(chans, count);
    }

private:
    struct Header { uint32_t rate, kbps, channels, size, mode, mode_ext; bool crc, lsf; };
    struct Granule {
        uint32_t part2_3_length, big_values, global_gain, scalefac_compress;
        uint32_t window_switching, block_type, mixed, table_select[3], subblock_gain[3];
        uint32_t region0_count, region1_count, preflag, scalefac_scale, count1table;
    };
    struct SideInfo { uint32_t main_data_begin; uint32_t scfsi[2][4]; Granule gr[2][2]; };
    struct Scalefac { uint8_t l[23]; uint8_t s[13][3]; };

    static uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

    static bool parse_header(const uint8_t* p, Header& h) {
        if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0) return false;
        uint32_t ver = (p[1] >> 3) & 3, layer = (p[1] >> 1) & 3;
        if (ver == 1 || layer != 1) return false;
        uint32_t br = p[2] >> 4, sr = (p[2] >> 2) & 3, pad = (p[2] >> 1) & 1;
        if (br == 0 || br == 15 || sr == 3) return false;
        static constexpr uint16_t BR1[15] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320};
        static constexpr uint16_t BR2[15] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
        static constexpr uint32_t SR[3] = {44100, 48000, 32000};
        h.lsf = ver != 3;
        h.rate = SR[sr] >> (ver == 3 ? 0 : (ver == 2 ? 1 : 2));
        h.kbps = h.lsf ? BR2[br] : BR1[br];
        h.mode = p[3] >> 6;
        h.mode_ext = (p[3] >> 4) & 3;
        h.channels = h.mode == 3 ? 1 : 2;
        h.crc = !(p[1] & 1);
        h.size = (h.lsf ? 72 : 144) * h.kbps * 1000 / h.rate + pad;
        return h.size >= 21;
    }

    void read_side_info(const uint8_t* p, const Header& h, SideInfo& si) {
        BitReader br;
        br.init(p, h.channels == 1 ? 17 : 32);
        si.main_data_begin = br.bits(9);
        br.bits(h.channels == 1 ? 5 : 3);
        for (uint32_t ch = 0; ch < h.channels; ++ch) for (int b = 0; b < 4; ++b) si.scfsi[ch][b] = br.bit();
        for (int gr = 0; gr < 2; ++gr) {
            for (uint32_t ch = 0; ch < h.channels; ++ch) {
                Granule& g = si.gr[gr][ch];
                memset(&g, 0, sizeof(g));
                g.part2_3_length = br.bits(12);
                g.big_values = kstd::min_i32(static_cast<int32_t>(br.bits(9)), 288);
                g.global_gain = br.bits(8);
                g.scalefac_compress = br.bits(4);
                g.window_switching = br.bit();
                if (g.window_switching) {
                    g.block_type = br.bits(2);
                    g.mixed = br.bit();
                    for (int i = 0; i < 2; ++i) g.table_select[i] = br.bits(5);
                    for (int i = 0; i < 3; ++i) g.subblock_gain[i] = br.bits(3);
                    g.region0_count = (g.block_type == 2 && !g.mixed) ? 8 : 7;
                    g.region1_count = 20 - g.region0_count;
                } else {
                    for (int i = 0; i < 3; ++i) g.table_select[i] = br.bits(5);
                    g.region0_count = br.bits(4);
                    g.region1_count = br.bits(3);
                }
                g.preflag = br.bit();
                g.scalefac_scale = br.bit();
                g.count1table = br.bit();
            }
        }
    }

    void read_scalefactors(BitReader& br, const SideInfo& si, int gr, uint32_t ch) {
        static constexpr uint8_t SLEN[16][2] = {{0,0},{0,1},{0,2},{0,3},{3,0},{1,1},{1,2},{1,3},{2,1},{2,2},{2,3},{3,1},{3,2},{3,3},{4,2},{4,3}};
        const Granule& g = si.gr[gr][ch];
        int s1 = SLEN[g.scalefac_compress][0], s2 = SLEN[g.scalefac_compress][1];
        Scalefac& sf = sf_[ch];
        if (g.window_switching && g.block_type == 2) {
            if (g.mixed) {
                for (int b = 0; b < 8; ++b) sf.l[b] = static_cast<uint8_t>(br.bits(s1));
                for (int b = 3; b < 12; ++b) for (int w = 0; w < 3; ++w) sf.s[b][w] = static_cast<uint8_t>(br.bits(b < 6 ? s1 : s2));
            } else {
                for (int b = 0; b < 12; ++b) for (int w = 0; w < 3; ++w) sf.s[b][w] = static_cast<uint8_t>(br.bits(b < 6 ? s1 : s2));
            }
            for (int w = 0; w < 3; ++w) sf.s[12][w] = 0;
        } else {
            static constexpr int BANDS[5] = {0, 6, 11, 16, 21};
            for (int b = 0; b < 4; ++b) {
                bool reuse = gr == 1 && si.scfsi[ch][b];
                for (int s = BANDS[b]; s < BANDS[b + 1]; ++s)
                    if (!reuse) sf.l[s] = static_cast<uint8_t>(br.bits(s < 11 ? s1 : s2));
            }
            sf.l[21] = sf.l[22] = 0;
        }
    }

    // Arvore binaria por tabela, construida a partir dos codigos da norma.
    struct Tree { int16_t node[1024][2]; uint16_t count; };
    static Tree* trees() { static Tree t[34]; return t; }

    // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-06: spinlock freestanding (mesmo idioma de __atomic_* ja
    // usado em kernel/kthread.hpp e kernel/parallel.hpp). As tabelas sao
    // constantes e a construcao e curta; quem chega depois espera a
    // construcao terminar em vez de construir junto. Nao chamar a partir
    // de interrupcao: o construtor roda em contexto de thread.
    static void tables_lock_acquire(uint32_t& lk) {
        while (__atomic_exchange_n(&lk, 1u, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&lk, __ATOMIC_RELAXED)) { }
        }
    }
    static void tables_lock_release(uint32_t& lk) { __atomic_store_n(&lk, 0u, __ATOMIC_RELEASE); }

    static void build_tables() {
        static uint32_t lk = 0;
        static bool ready = false;
        tables_lock_acquire(lk);
        if (ready) { tables_lock_release(lk); return; }
        build_tables_locked();
        ready = true;
        tables_lock_release(lk);
    }
    static void build_tables_locked() {
        Tree* t = trees();
        for (int i = 0; i < 34; ++i) {
            const mp3tab::Table& tab = mp3tab::TABLES[i];
            t[i].count = 1;
            t[i].node[0][0] = t[i].node[0][1] = 0;
            if (!tab.codes) continue;
            for (uint16_t k = 0; k < tab.count; ++k) {
                const mp3tab::Code& c = tab.codes[k];
                int n = 0;
                for (int b = c.len - 1; b >= 0; --b) {
                    int bit = (c.code >> b) & 1;
                    if (b == 0) { t[i].node[n][bit] = static_cast<int16_t>(-1 - c.val); break; }
                    if (t[i].node[n][bit] <= 0) {
                        int nn = t[i].count++;
                        t[i].node[nn][0] = t[i].node[nn][1] = 0;
                        t[i].node[n][bit] = static_cast<int16_t>(nn);
                    }
                    n = t[i].node[n][bit];
                }
            }
        }
        for (int i = 0; i < 8207; ++i) pow43()[i] = static_cast<float>(kmath::pow(i, 4.0 / 3.0));
        static constexpr double C[8] = {-0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037};
        for (int i = 0; i < 8; ++i) {
            double sq = kmath::sqrt(1 + C[i] * C[i]);
            cs()[i] = static_cast<float>(1 / sq);
            ca()[i] = static_cast<float>(C[i] / sq);
        }
        for (int i = 0; i < 36; ++i)
            for (int k = 0; k < 18; ++k) imdct_l()[i * 18 + k] = static_cast<float>(kmath::cos(kmath::PI / 72 * (2 * i + 1 + 18) * (2 * k + 1)));
        for (int i = 0; i < 12; ++i)
            for (int k = 0; k < 6; ++k) imdct_s()[i * 6 + k] = static_cast<float>(kmath::cos(kmath::PI / 24 * (2 * i + 1 + 6) * (2 * k + 1)));
        for (int bt = 0; bt < 4; ++bt)
            for (int i = 0; i < 36; ++i) {
                double w = 0;
                if (bt == 0) w = kmath::sin(kmath::PI / 36 * (i + 0.5));
                else if (bt == 1) w = i < 18 ? kmath::sin(kmath::PI / 36 * (i + 0.5)) : i < 24 ? 1 : i < 30 ? kmath::sin(kmath::PI / 12 * (i - 18 + 0.5)) : 0;
                else if (bt == 3) w = i < 6 ? 0 : i < 12 ? kmath::sin(kmath::PI / 12 * (i - 6 + 0.5)) : i < 18 ? 1 : kmath::sin(kmath::PI / 36 * (i + 0.5));
                else w = i < 12 ? kmath::sin(kmath::PI / 12 * (i + 0.5)) : 0;
                win()[bt * 36 + i] = static_cast<float>(w);
            }
        for (int i = 0; i < 64; ++i)
            for (int k = 0; k < 32; ++k) synth_n()[i * 32 + k] = static_cast<float>(kmath::cos((16 + i) * (2 * k + 1) * kmath::PI / 64));
        build_window();
    }

    // Janela de sintese D[0..511] da norma a partir de intwinbase[0..256].
    // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-06: build_window() tambem escrevia a tabela global dwin()
    // sem sincronizacao (rebuild_window_for_tests() a reconstroi quando a
    // variante muda). Protegida pelo proprio spinlock.
    static void build_window() {
        static uint32_t wlk = 0;
        tables_lock_acquire(wlk);
        build_window_locked();
        tables_lock_release(wlk);
    }
    static void build_window_locked() {
        for (int i = 0; i < 512; ++i) {
            int idx = i <= 256 ? i : 512 - i;
            double v = mp3tab::INTWINBASE[idx] / 65536.0;
            int variant = g_mp3_window_variant;
            if (i > 256 && (variant & 1)) v = -v;          // espelho antissimetrico
            if ((variant & 2) && ((i >> 6) & 1)) v = -v;   // alternancia por blocos de 64
            if (variant & 4) v = -v;                       // polaridade global
            dwin()[i] = static_cast<float>(v);
        }
    }

public:
    static void rebuild_window_for_tests() { build_tables(); build_window(); }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-06: 'static bool once' era outra race; as guardas agora sao internas.

private:
    static float* pow43() { static float t[8207]; return t; }
    static float* cs() { static float t[8]; return t; }
    static float* ca() { static float t[8]; return t; }
    static float* imdct_l() { static float t[36 * 18]; return t; }
    static float* imdct_s() { static float t[12 * 6]; return t; }
    static float* win() { static float t[4 * 36]; return t; }
    static float* synth_n() { static float t[64 * 32]; return t; }
    static float* dwin() { static float t[512]; return t; }

    int decode_pair(BitReader& br, int table) {
        const Tree& t = trees()[table];
        int n = 0;
        for (int guard = 0; guard < 32; ++guard) {
            int next = t.node[n][br.bit()];
            if (next < 0) return -1 - next;
            if (next == 0) return 0;
            n = next;
        }
        return 0;
    }

    const uint16_t* sfb_long() const {
        static constexpr uint16_t L[3][23] = {
            {0,4,8,12,16,20,24,30,36,44,52,62,74,90,110,134,162,196,238,288,342,418,576},
            {0,4,8,12,16,20,24,30,36,42,50,60,72,88,106,128,156,190,230,276,330,384,576},
            {0,4,8,12,16,20,24,30,36,44,54,66,82,102,126,156,194,240,296,364,448,550,576}};
        return L[rate_ == 44100 ? 0 : (rate_ == 48000 ? 1 : 2)];
    }
    const uint16_t* sfb_short() const {
        static constexpr uint16_t S[3][14] = {
            {0,4,8,12,16,22,30,40,52,66,84,106,136,192},
            {0,4,8,12,16,22,28,38,50,64,80,100,126,192},
            {0,4,8,12,16,22,30,42,58,78,104,138,180,192}};
        return S[rate_ == 44100 ? 0 : (rate_ == 48000 ? 1 : 2)];
    }

    void huffman(BitReader& br, const Granule& g, size_t end_bit, int32_t* is) {
        memset(is, 0, sizeof(int32_t) * 576);
        uint32_t r1, r2;
        if (g.window_switching && g.block_type == 2) { r1 = 36; r2 = 576; }
        else {
            r1 = sfb_long()[kstd::min_i32(static_cast<int32_t>(g.region0_count) + 1, 22)];
            r2 = sfb_long()[kstd::min_i32(static_cast<int32_t>(g.region0_count + g.region1_count) + 2, 22)];
        }
        uint32_t big = g.big_values * 2;
        uint32_t i = 0;
        for (; i < big && i < 576; i += 2) {
            int tbl = static_cast<int>(g.table_select[i < r1 ? 0 : (i < r2 ? 1 : 2)]);
            const mp3tab::Table& tab = mp3tab::TABLES[tbl];
            if (!tab.codes) { is[i] = is[i + 1] = 0; continue; }
            int v = decode_pair(br, tbl);
            int x = v >> 4, y = v & 15;
            if (tab.linbits && x == 15) x += static_cast<int>(br.bits(tab.linbits));
            if (x && br.bit()) x = -x;
            if (tab.linbits && y == 15) y += static_cast<int>(br.bits(tab.linbits));
            if (y && br.bit()) y = -y;
            is[i] = x;
            is[i + 1] = y;
        }
        int t = g.count1table ? 33 : 32;
        while (i + 4 <= 576 && br.pos < end_bit) {
            size_t before = br.pos;
            int v = decode_pair(br, t);
            int q[4] = {(v >> 3) & 1, (v >> 2) & 1, (v >> 1) & 1, v & 1};
            for (int k = 0; k < 4; ++k) if (q[k] && br.bit()) q[k] = -1;
            if (br.pos > end_bit) { br.pos = before; break; } // ultima quadra invalida
            for (int k = 0; k < 4; ++k) is[i + k] = q[k];
            i += 4;
        }
    }

    void requantize(const Granule& g, const Scalefac& sf, const int32_t* is, float* xr) {
        static constexpr uint8_t PRETAB[22] = {0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2,0};
        double sfmul = g.scalefac_scale ? 1.0 : 0.5;
        const uint16_t* L = sfb_long();
        const uint16_t* S = sfb_short();
        auto q = [&](int32_t v, double gain) {
            if (!v) return 0.0f;
            int32_t a = v < 0 ? -v : v;
            float m = a < 8207 ? pow43()[a] : static_cast<float>(kmath::pow(a, 4.0 / 3.0));
            float r = static_cast<float>(m * gain);
            return v < 0 ? -r : r;
        };
        double base = static_cast<double>(g.global_gain) - 210.0;
        if (g.window_switching && g.block_type == 2) {
            uint32_t start_sfb = 0, i = 0;
            if (g.mixed) {
                for (int b = 0; b < 8; ++b) {
                    double gain = kmath::pow(2.0, 0.25 * base - sfmul * (sf.l[b] + (g.preflag ? PRETAB[b] : 0)));
                    for (uint32_t k = L[b]; k < L[b + 1]; ++k) xr[k] = q(is[k], gain);
                }
                start_sfb = 3;
                i = 36;
            }
            for (uint32_t b = start_sfb; b < 13; ++b) {
                uint32_t width = S[b + 1] - S[b];
                for (int w = 0; w < 3; ++w) {
                    double gain = kmath::pow(2.0, 0.25 * (base - 8.0 * g.subblock_gain[w]) - sfmul * sf.s[b][w]);
                    for (uint32_t k = 0; k < width && i < 576; ++k, ++i) xr[i] = q(is[i], gain);
                }
            }
        } else {
            for (int b = 0; b < 22; ++b) {
                double gain = kmath::pow(2.0, 0.25 * base - sfmul * (sf.l[b] + (g.preflag ? PRETAB[b] : 0)));
                for (uint32_t k = L[b]; k < L[b + 1]; ++k) xr[k] = q(is[k], gain);
            }
        }
    }

    void stereo(const Header& h, Granule* g) {
        bool ms = h.mode_ext & 2, intensity = h.mode_ext & 1;
        float* l = xr_[0];
        float* r = xr_[1];
        int bound = 576;
        if (intensity) {
            // Limite do intensity: ultimo coeficiente nao nulo do canal direito.
            int last = 575;
            while (last >= 0 && is_[1][last] == 0) --last;
            const uint16_t* L = sfb_long();
            if (g[1].block_type != 2) {
                int sfb = 0;
                while (sfb < 21 && L[sfb + 1] <= last + 1) ++sfb;
                if (last < 0) sfb = 0;
                bound = L[sfb];
                for (int b = sfb; b < 21; ++b) {
                    int pos = sf_[1].l[b];
                    if (pos == 7) continue;
                    double t = kmath::sin(pos * kmath::PI / 12) / kmath::cos(pos * kmath::PI / 12);
                    float kl = static_cast<float>(t / (1 + t)), kr = static_cast<float>(1 / (1 + t));
                    for (int k = L[b]; k < L[b + 1]; ++k) { float v = l[k]; l[k] = v * kl; r[k] = v * kr; }
                }
            } else bound = last + 1; // simplificacao para blocos curtos: M/S abaixo do limite
        }
        if (ms) {
            constexpr float INV = 0.70710678118654752f;
            for (int i = 0; i < bound; ++i) { float m = l[i], s = r[i]; l[i] = (m + s) * INV; r[i] = (m - s) * INV; }
        }
    }

    void reorder(const Granule& g, float* xr) {
        const uint16_t* S = sfb_short();
        float tmp[576];
        uint32_t start_sfb = g.mixed ? 3 : 0;
        uint32_t i = g.mixed ? 36 : 0;
        for (uint32_t b = start_sfb; b < 13; ++b) {
            uint32_t width = S[b + 1] - S[b];
            uint32_t base = S[b] * 3;
            for (uint32_t w = 0; w < 3; ++w)
                for (uint32_t k = 0; k < width; ++k) tmp[base + k * 3 + w] = xr[i++];
        }
        uint32_t from = g.mixed ? 36 : 0;
        for (uint32_t k = from; k < 576; ++k) xr[k] = tmp[k];
    }

    void antialias(const Granule& g, float* xr) {
        if (g.window_switching && g.block_type == 2 && !g.mixed) return;
        int sblim = (g.window_switching && g.block_type == 2 && g.mixed) ? 2 : 32;
        for (int sb = 1; sb < sblim; ++sb)
            for (int i = 0; i < 8; ++i) {
                float a = xr[18 * sb - 1 - i], b = xr[18 * sb + i];
                xr[18 * sb - 1 - i] = a * cs()[i] - b * ca()[i];
                xr[18 * sb + i] = b * cs()[i] + a * ca()[i];
            }
    }

    void hybrid(const Granule& g, float* xr, uint32_t ch) {
        for (int sb = 0; sb < 32; ++sb) {
            float out[36];
            const float* in = xr + sb * 18;
            bool long_block = !(g.window_switching && g.block_type == 2) || (g.mixed && sb < 2);
            if (long_block) {
                int bt = (g.window_switching && g.mixed && sb < 2) ? 0 : static_cast<int>(g.block_type);
                const float* w = win() + bt * 36;
                for (int i = 0; i < 36; ++i) {
                    const float* c = imdct_l() + i * 18;
                    float s = 0;
                    for (int k = 0; k < 18; ++k) s += in[k] * c[k];
                    out[i] = s * w[i];
                }
            } else {
                for (int i = 0; i < 36; ++i) out[i] = 0;
                const float* w = win() + 2 * 36;
                for (int wnd = 0; wnd < 3; ++wnd)
                    for (int i = 0; i < 12; ++i) {
                        const float* c = imdct_s() + i * 6;
                        float s = 0;
                        for (int k = 0; k < 6; ++k) s += in[3 * k + wnd] * c[k];
                        out[6 + 6 * wnd + i] += s * w[i];
                    }
            }
            float* ov = overlap_[ch][sb];
            for (int i = 0; i < 18; ++i) {
                float v = out[i] + ov[i];
                ov[i] = out[i + 18];
                if ((sb & 1) && (i & 1)) v = -v; // inversao de frequencia
                sub_[ch][i][sb] = v;
            }
        }
    }

    void synthesis(uint32_t ch, float* pcm) {
        float* V = v_[ch];
        for (int t = 0; t < 18; ++t) {
            v_off_[ch] = (v_off_[ch] + 1024 - 64) & 1023;
            float* vv = V + v_off_[ch];
            const float* s = sub_[ch][t];
            for (int i = 0; i < 64; ++i) {
                const float* n = synth_n() + i * 32;
                float acc = 0;
                for (int k = 0; k < 32; ++k) acc += n[k] * s[k];
                V[(v_off_[ch] + i) & 1023] = acc;
            }
            (void)vv;
            for (int j = 0; j < 32; ++j) {
                float acc = 0;
                for (int i = 0; i < 8; ++i) {
                    acc += V[(v_off_[ch] + i * 128 + j) & 1023] * dwin()[i * 64 + j];
                    acc += V[(v_off_[ch] + i * 128 + 96 + j) & 1023] * dwin()[i * 64 + 32 + j];
                }
                pcm[t * 32 + j] = acc;
            }
        }
    }

    bool try_sync() {
        while (pos_ + 4 <= end_) {
            Header a, b, c;
            if (parse_header(d_ + pos_, a) && !a.lsf) {
                size_t p2 = pos_ + a.size;
                if (p2 + 4 > end_) return false;                   // precisa ver o proximo cabecalho
                if (parse_header(d_ + p2, b) && !b.lsf && b.rate == a.rate && b.channels == a.channels) {
                    size_t p3 = p2 + b.size;
                    if (p3 + 4 > end_) return false;
                    if (parse_header(d_ + p3, c) && !c.lsf && c.rate == a.rate && c.channels == a.channels) {
                        rate_ = a.rate; src_ch_ = out_ch_ = a.channels; kbps_ = a.kbps;
                        synced_ = true;
                        return true;
                    }
                }
            }
            ++pos_; ++dropped_;
        }
        return false;
    }

    uint8_t* sbuf_ = nullptr;
    bool stream_ = false, synced_ = false;
    uint64_t dropped_ = 0;
    const uint8_t* d_ = nullptr;
    size_t n_ = 0, end_ = 0, pos_ = 0, first_ = 0;
    uint8_t res_[4096]{};
    size_t res_len_ = 0;
    Scalefac sf_[2]{};
    int32_t is_[2][576]{};
    float xr_[2][576]{};
    float overlap_[2][32][18]{};
    float sub_[2][18][32]{};
    float v_[2][1024]{};
    uint32_t v_off_[2]{};
    kvec<float> pcm_[2]{};
    uint32_t enc_delay_ = 0, enc_pad_ = 0, frames_ok_ = 0;
    bool has_xing_ = false;
    uint64_t skip_ = 0, emitted_ = 0;
};
} // namespace audio

