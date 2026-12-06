#pragma once
#include "decoder.hpp"

// GiraAudio — Ogg (RFC 3533) + Vorbis I escrito do zero: paginas com CRC,
// montagem de pacotes, cabecalhos (identificacao, comentarios, setup),
// codebooks Huffman/VQ, floor1, residuos 0/1/2, acoplamento, IMDCT rapida
// (DCT-IV via FFT), janelas Vorbis e sobreposicao entre blocos.
// Limitacao documentada: floor0 (obsoleto, nao emitido pelo libvorbis) nao suportado.
namespace audio {

struct BitReaderLsb {
    const uint8_t* d = nullptr;
    size_t len = 0, pos = 0;
    bool over = false;
    void init(const uint8_t* p, size_t n) { d = p; len = n; pos = 0; over = false; }
    uint32_t bits(int n) {
        uint32_t v = 0;
        for (int i = 0; i < n; ++i) {
            if (pos >= len * 8) { over = true; return v; }
            v |= static_cast<uint32_t>((d[pos >> 3] >> (pos & 7)) & 1) << i;
            ++pos;
        }
        return v;
    }
    uint32_t bit() { return bits(1); }
};

inline int vorbis_ilog(uint32_t v) { int r = 0; while (v) { ++r; v >>= 1; } return r; }

// DCT-IV de tamanho M (potencia de 2) via FFT complexa de M/2 pontos.
inline void dct4(const float* x, float* out, int M, float* re, float* im) {
    int h = M / 2;
    for (int n = 0; n < h; ++n) {
        double a = -kmath::PI * (n + 0.25) / M;
        float c = static_cast<float>(kmath::cos(a)), s = static_cast<float>(kmath::sin(a));
        float xr = x[2 * n], xi = x[M - 1 - 2 * n];
        re[n] = xr * c - xi * s;
        im[n] = xr * s + xi * c;
    }
    kmath::fft(re, im, h);
    for (int k = 0; k < h; ++k) {
        double a = -kmath::PI * k / M;
        float c = static_cast<float>(kmath::cos(a)), s = static_cast<float>(kmath::sin(a));
        float yr = re[k] * c - im[k] * s, yi = re[k] * s + im[k] * c;
        out[2 * k] = yr;
        out[M - 1 - 2 * k] = -yi;
    }
}

// IMDCT de N amostras a partir de N/2 coeficientes (formula da especificacao Vorbis).
inline void imdct(const float* X, float* y, int N, float* scratch) {
    int M = N / 2;
    float* c = scratch;
    float* re = scratch + M;
    float* im = re + M / 2;
    dct4(X, c, M, re, im);
    for (int i = 0; i < N; ++i) {
        int m = i + M / 2;
        y[i] = m < M ? c[m] : (m < 2 * M ? -c[2 * M - 1 - m] : -c[m - 2 * M]);
    }
}

// Referencia O(N^2) — usada apenas nos testes para validar a IMDCT rapida.
inline void imdct_slow(const float* X, float* y, int N) {
    for (int i = 0; i < N; ++i) {
        double s = 0;
        for (int k = 0; k < N / 2; ++k) s += X[k] * kmath::cos(2 * kmath::PI / N * (i + 0.5 + N / 4.0) * (k + 0.5));
        y[i] = static_cast<float>(s);
    }
}

class VorbisDecoder : public Decoder {
public:
    bool open(const uint8_t* d, size_t n) override {
        d_ = d; n_ = n;
        if (n < 58 || memcmp(d, "OggS", 4)) return fail("nao e Ogg");
        // ultimo granulepos = total de amostras (corte final, como no libvorbis)
        for (size_t p = n > 65536 ? n - 65536 : 0, q = n - 27 + 1; q-- > p;) {
            if (!memcmp(d + q, "OggS", 4) && q + 14 <= n) { total_ = rd64(d + q + 6); break; }
        }
        page_pos_ = 0;
        kbuf pkt;
        for (int h = 0; h < 3; ++h) {
            if (!next_packet(pkt)) { pkt.release(); return fail("cabecalhos Vorbis incompletos"); }
            const uint8_t* p = reinterpret_cast<const uint8_t*>(pkt.data);
            if (pkt.size < 7 || p[0] != 2 * h + 1 || memcmp(p + 1, "vorbis", 6)) { pkt.release(); return fail("cabecalho Vorbis invalido"); }
            bool ok = h == 0 ? ident(p, pkt.size) : (h == 1 ? comment(p, pkt.size) : setup(p, pkt.size));
            if (!ok) { pkt.release(); return false; }
        }
        pkt.release();
        audio_start_page_ = page_pos_;
        audio_start_seg_ = seg_index_;
        out_ch_ = src_ch_ > 2 ? 2 : src_ch_;
        size_t bmax = blocksize_[1];
        for (uint32_t c = 0; c < src_ch_; ++c) {
            if (!(acc_[c] = static_cast<float*>(kmalloc(sizeof(float) * bmax * 3))) ||
                !(work_[c] = static_cast<float*>(kmalloc(sizeof(float) * bmax))) ||
                !(floor_[c] = static_cast<float*>(kmalloc(sizeof(float) * bmax)))) return fail("sem memoria");
        }
        if (!(scratch_ = static_cast<float*>(kmalloc(sizeof(float) * bmax * 4))) || !(outbuf_[0] = static_cast<float*>(kmalloc(sizeof(float) * bmax * 2))) ||
            !(outbuf_[1] = static_cast<float*>(kmalloc(sizeof(float) * bmax * 2)))) return fail("sem memoria");
        if (total_ && rate_) kbps_ = static_cast<uint32_t>(n * 8ULL * rate_ / (total_ * 1000));
        rewind();
        return true;
    }

    bool rewind() override {
        page_pos_ = audio_start_page_;
        seg_index_ = audio_start_seg_;
        load_page_header();
        seg_index_ = audio_start_seg_;
        have_prev_ = false;
        acc_len_ = 0;
        emitted_ = 0;
        reset_pending();
        return true;
    }

    void release() override {
        for (uint32_t c = 0; c < 8; ++c) { kfree(acc_[c]); kfree(work_[c]); kfree(floor_[c]); acc_[c] = work_[c] = floor_[c] = nullptr; }
        kfree(scratch_); kfree(outbuf_[0]); kfree(outbuf_[1]);
        for (int i = 0; i < codebook_count_; ++i) { kfree(books_[i].lengths); kfree(books_[i].tree); kfree(books_[i].vectors); }
        pkt_.release();
        Decoder::release();
    }
    const char* codec_name() const override { return "Ogg Vorbis"; }
    uint32_t packets_ok() const { return packets_ok_; }

protected:
    bool next_block() override {
        for (;;) {
            if (!next_packet(pkt_)) return false;
            if (pkt_.size == 0 || (pkt_.data[0] & 1)) continue; // ignora pacotes de cabecalho
            int produced = decode_packet(reinterpret_cast<const uint8_t*>(pkt_.data), pkt_.size);
            if (produced < 0) continue;
            ++packets_ok_;
            if (produced == 0) continue;
            int count = produced;
            if (total_ && emitted_ + static_cast<uint64_t>(count) > total_) count = static_cast<int>(total_ > emitted_ ? total_ - emitted_ : 0);
            emitted_ += static_cast<uint64_t>(count);
            if (count <= 0) return false;
            float* ch[2] = {outbuf_[0], outbuf_[out_ch_ > 1 ? 1 : 0]};
            return push_planar_float(ch, count);
        }
    }

private:
    static uint64_t rd64(const uint8_t* p) { uint64_t v = 0; for (int i = 7; i >= 0; --i) v = (v << 8) | p[i]; return v; }
    static uint32_t rd32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }

    // [SEGURANCA-v2.2 2026-12-06] P-02: spinlock atomico (__atomic_*), mesmo
    // idioma de A-06 (kernel/audio/mp3.hpp): as tabelas 'static' abaixo eram
    // guardadas por 'static bool ready' sem sincronizacao. O lock e adquirido
    // antes de testar 'ready' e liberado depois de construir; quem chega
    // depois espera a construcao terminar em vez de construir junto.
    static void tables_lock_acquire(uint32_t& lk) {
        while (__atomic_exchange_n(&lk, 1u, __ATOMIC_ACQUIRE)) {
            while (__atomic_load_n(&lk, __ATOMIC_RELAXED)) { }
        }
    }
    static void tables_lock_release(uint32_t& lk) { __atomic_store_n(&lk, 0u, __ATOMIC_RELEASE); }

    static uint32_t ogg_crc(const uint8_t* p, size_t n) {
        static uint32_t t[256];
        static uint32_t lk = 0;
        static bool ready = false;
        tables_lock_acquire(lk);
        if (!ready) {
            for (uint32_t i = 0; i < 256; ++i) {
                uint32_t r = i << 24;
                for (int k = 0; k < 8; ++k) r = (r & 0x80000000u) ? (r << 1) ^ 0x04C11DB7u : r << 1;
                t[i] = r;
            }
            ready = true;
        }
        tables_lock_release(lk);
        uint32_t c = 0;
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = (i >= 22 && i < 26) ? 0 : p[i];
            c = (c << 8) ^ t[((c >> 24) ^ b) & 0xFF];
        }
        return c;
    }

    // ---------------- camada Ogg ----------------
    bool load_page_header() {
        while (page_pos_ + 27 <= n_) {
            const uint8_t* p = d_ + page_pos_;
            if (memcmp(p, "OggS", 4)) { ++page_pos_; continue; }
            uint32_t nseg = p[26];
            if (page_pos_ + 27 + nseg > n_) return false;
            size_t body = 0;
            for (uint32_t i = 0; i < nseg; ++i) body += p[27 + i];
            if (page_pos_ + 27 + nseg + body > n_) return false;
            if (ogg_crc(p, 27 + nseg + body) != rd32(p + 22)) { ++page_pos_; ++crc_errors_; continue; }
            nseg_ = nseg;
            seg_table_ = p + 27;
            seg_data_ = p + 27 + nseg;
            seg_off_ = 0;
            page_len_ = 27 + nseg + body;
            return true;
        }
        return false;
    }

    bool next_packet(kbuf& pkt) {
        pkt.clear();
        if (!seg_table_ && !load_page_header()) return false;
        for (;;) {
            if (seg_index_ >= nseg_) {
                page_pos_ += page_len_;
                seg_index_ = 0;
                seg_table_ = nullptr;
                if (!load_page_header()) return false;
                if (pkt.size == 0 && (d_[page_pos_ + 5] & 1)) {
                    // pagina de continuacao sem inicio: descarta o fragmento
                    while (seg_index_ < nseg_ && seg_table_[seg_index_] == 255) seg_off_ += seg_table_[seg_index_++];
                    if (seg_index_ < nseg_) seg_off_ += seg_table_[seg_index_++];
                    continue;
                }
            }
            uint32_t len = seg_table_[seg_index_];
            // recalcula o deslocamento do segmento (permite retomar apos rewind)
            size_t off = 0;
            for (uint32_t i = 0; i < seg_index_; ++i) off += seg_table_[i];
            pkt.append(seg_data_ + off, len);
            ++seg_index_;
            if (len < 255) return true;
        }
    }

    // ---------------- cabecalhos ----------------
    bool ident(const uint8_t* p, size_t n) {
        if (n < 30 || rd32(p + 7) != 0) return fail("versao Vorbis invalida");
        src_ch_ = p[11];
        rate_ = rd32(p + 12);
        blocksize_[0] = 1u << (p[28] & 0x0F);
        blocksize_[1] = 1u << (p[28] >> 4);
        if (src_ch_ == 0 || src_ch_ > 8 || rate_ == 0 || blocksize_[0] < 64 || blocksize_[1] > 8192 || blocksize_[0] > blocksize_[1]) return fail("identificacao Vorbis invalida");
        return true;
    }

    bool comment(const uint8_t* p, size_t n) {
        size_t q = 7;
        if (q + 4 > n) return true;
        q += 4 + static_cast<size_t>(rd32(p + q));
        if (q + 4 > n) return true;
        uint32_t count = rd32(p + q);
        q += 4;
        for (uint32_t i = 0; i < count && q + 4 <= n; ++i) {
            uint32_t l = rd32(p + q);
            q += 4;
            if (q + l > n) break;
            vorbis_comment(meta_, p + q, l);
            q += l;
        }
        return true;
    }

    struct Codebook {
        uint32_t dims = 0, entries = 0, used = 0;
        uint8_t* lengths = nullptr;
        int32_t* tree = nullptr;   // pares (esq, dir); folha = -1 - entrada
        uint32_t nodes = 0;
        float* vectors = nullptr;  // entries x dims (se lookup)
        int32_t single = -1;       // codebook de entrada unica
    };
    struct Floor1 {
        int partitions = 0;
        uint8_t part_class[32];
        uint8_t class_dim[16], class_sub[16];
        int16_t class_master[16];
        int16_t sub_books[16][8];
        int multiplier = 1, values = 0;
        uint16_t X[66];
        uint8_t sorted[66];
        uint8_t low[66], high[66];
    };
    struct Residue {
        int type = 0;
        uint32_t begin = 0, end = 0, psize = 0, classifications = 0, classbook = 0;
        int16_t books[64][8];
    };
    struct Mapping {
        int submaps = 1, coupling_steps = 0;
        uint8_t magnitude[256], angle[256];
        uint8_t mux[8];
        uint8_t floor[16], residue[16];
    };
    struct Mode { int blockflag = 0, mapping = 0; };

    static float float32_unpack(uint32_t x) {
        uint32_t mant = x & 0x1FFFFF;
        int exp = static_cast<int>((x & 0x7FE00000u) >> 21);
        double v = mant * kmath::pow(2.0, exp - 788);
        return static_cast<float>((x & 0x80000000u) ? -v : v);
    }

    static uint32_t lookup1_values(uint32_t entries, uint32_t dims) {
        uint32_t r = 0;
        for (;;) {
            uint64_t p = 1;
            for (uint32_t i = 0; i < dims; ++i) { p *= (r + 1); if (p > entries) break; }
            if (p > entries) return r;
            ++r;
        }
    }

    bool build_tree(Codebook& cb) {
        uint32_t available[33] = {0};
        cb.tree = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * 2 * (cb.used * 2 + 2)));
        if (!cb.tree) return false;
        cb.nodes = 1;
        cb.tree[0] = cb.tree[1] = 0;
        uint32_t first = 0;
        while (first < cb.entries && cb.lengths[first] == 0) ++first;
        if (first == cb.entries) return true;
        if (cb.used == 1) { cb.single = static_cast<int32_t>(first); return true; }
        auto insert = [&](uint32_t code, int len, uint32_t entry) {
            uint32_t n = 0;
            for (int b = 0; b < len; ++b) {
                int bit = (code >> (31 - b)) & 1;
                if (b == len - 1) { cb.tree[n * 2 + bit] = -1 - static_cast<int32_t>(entry); return true; }
                int32_t nx = cb.tree[n * 2 + bit];
                if (nx < 0) return false;
                if (nx == 0) {
                    nx = static_cast<int32_t>(cb.nodes++);
                    cb.tree[nx * 2] = cb.tree[nx * 2 + 1] = 0;
                    cb.tree[n * 2 + bit] = nx;
                }
                n = static_cast<uint32_t>(nx);
            }
            return true;
        };
        insert(0, cb.lengths[first], first);
        for (int i = 1; i <= cb.lengths[first]; ++i) available[i] = 1u << (32 - i);
        for (uint32_t i = first + 1; i < cb.entries; ++i) {
            int z = cb.lengths[i];
            if (!z) continue;
            while (z > 0 && !available[z]) --z;
            if (z == 0) return fail("codebook superpopulado");
            uint32_t res = available[z];
            available[z] = 0;
            if (!insert(res, cb.lengths[i], i)) return fail("codebook invalido");
            for (int y = cb.lengths[i]; y > z; --y) available[y] = res + (1u << (32 - y));
        }
        return true;
    }

    bool setup(const uint8_t* p, size_t n) {
        BitReaderLsb br;
        br.init(p + 7, n - 7);
        codebook_count_ = static_cast<int>(br.bits(8)) + 1;
        for (int i = 0; i < codebook_count_; ++i) {
            Codebook& cb = books_[i];
            if (br.bits(24) != 0x564342) return fail("sincronismo de codebook invalido");
            cb.dims = br.bits(16);
            cb.entries = br.bits(24);
            if (cb.dims == 0 || cb.entries == 0 || cb.entries > 1000000) return fail("codebook invalido");
            cb.lengths = static_cast<uint8_t*>(kmalloc(cb.entries));
            if (!cb.lengths) return fail("sem memoria");
            if (br.bit()) { // ordenado
                uint32_t cur = 0;
                int len = static_cast<int>(br.bits(5)) + 1;
                while (cur < cb.entries) {
                    uint32_t num = br.bits(vorbis_ilog(cb.entries - cur));
                    if (cur + num > cb.entries) return fail("codebook ordenado invalido");
                    for (uint32_t k = 0; k < num; ++k) cb.lengths[cur++] = static_cast<uint8_t>(len);
                    ++len;
                }
                cb.used = cb.entries;
            } else {
                bool sparse = br.bit();
                for (uint32_t k = 0; k < cb.entries; ++k) {
                    if (!sparse || br.bit()) { cb.lengths[k] = static_cast<uint8_t>(br.bits(5) + 1); ++cb.used; }
                    else cb.lengths[k] = 0;
                }
            }
            uint32_t ltype = br.bits(4);
            if (ltype == 1 || ltype == 2) {
                float minv = float32_unpack(br.bits(32)), delta = float32_unpack(br.bits(32));
                int vbits = static_cast<int>(br.bits(4)) + 1;
                bool seq = br.bit();
                uint32_t lv = ltype == 1 ? lookup1_values(cb.entries, cb.dims) : cb.entries * cb.dims;
                uint32_t* mult = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * (lv + 1)));
                cb.vectors = static_cast<float*>(kmalloc(sizeof(float) * cb.entries * cb.dims));
                if (!mult || !cb.vectors) { kfree(mult); return fail("sem memoria"); }
                for (uint32_t k = 0; k < lv; ++k) mult[k] = br.bits(vbits);
                for (uint32_t e = 0; e < cb.entries; ++e) {
                    float last = 0;
                    uint32_t div = 1;
                    for (uint32_t k = 0; k < cb.dims; ++k) {
                        uint32_t off = ltype == 1 ? (e / div) % lv : e * cb.dims + k;
                        float v = mult[off] * delta + minv + last;
                        if (seq) last = v;
                        cb.vectors[e * cb.dims + k] = v;
                        if (ltype == 1) div *= lv;
                    }
                }
                kfree(mult);
            } else if (ltype != 0) return fail("tipo de lookup invalido");
            if (br.over) return fail("setup truncado");
            if (!build_tree(cb)) return false;
        }
        uint32_t tcount = br.bits(6) + 1;
        for (uint32_t i = 0; i < tcount; ++i) if (br.bits(16) != 0) return fail("transformada de tempo invalida");
        floor_count_ = static_cast<int>(br.bits(6)) + 1;
        for (int i = 0; i < floor_count_; ++i) {
            if (br.bits(16) != 1) return fail("floor0 nao suportado (somente floor1)");
            Floor1& f = floors_[i];
            f.partitions = static_cast<int>(br.bits(5));
            int max_class = -1;
            for (int k = 0; k < f.partitions; ++k) { f.part_class[k] = static_cast<uint8_t>(br.bits(4)); if (f.part_class[k] > max_class) max_class = f.part_class[k]; }
            for (int c = 0; c <= max_class; ++c) {
                f.class_dim[c] = static_cast<uint8_t>(br.bits(3) + 1);
                f.class_sub[c] = static_cast<uint8_t>(br.bits(2));
                f.class_master[c] = f.class_sub[c] ? static_cast<int16_t>(br.bits(8)) : -1;
                for (int j = 0; j < (1 << f.class_sub[c]); ++j) f.sub_books[c][j] = static_cast<int16_t>(static_cast<int>(br.bits(8)) - 1);
            }
            f.multiplier = static_cast<int>(br.bits(2)) + 1;
            int rb = static_cast<int>(br.bits(4));
            f.X[0] = 0;
            f.X[1] = static_cast<uint16_t>(1 << rb);
            f.values = 2;
            for (int k = 0; k < f.partitions; ++k)
                for (int j = 0; j < f.class_dim[f.part_class[k]]; ++j) {
                    if (f.values >= 65) return fail("floor1 com pontos demais");
                    f.X[f.values++] = static_cast<uint16_t>(br.bits(rb));
                }
            for (int k = 0; k < f.values; ++k) f.sorted[k] = static_cast<uint8_t>(k);
            for (int a = 1; a < f.values; ++a) {
                uint8_t v = f.sorted[a];
                int b = a;
                while (b > 0 && f.X[f.sorted[b - 1]] > f.X[v]) { f.sorted[b] = f.sorted[b - 1]; --b; }
                f.sorted[b] = v;
            }
            for (int k = 2; k < f.values; ++k) {
                int lo = 0, hi = 1;
                for (int j = 0; j < k; ++j) {
                    if (f.X[j] < f.X[k] && f.X[j] > f.X[lo]) lo = j;
                    if (f.X[j] > f.X[k] && f.X[j] < f.X[hi]) hi = j;
                }
                f.low[k] = static_cast<uint8_t>(lo);
                f.high[k] = static_cast<uint8_t>(hi);
            }
        }
        residue_count_ = static_cast<int>(br.bits(6)) + 1;
        for (int i = 0; i < residue_count_; ++i) {
            Residue& r = residues_[i];
            r.type = static_cast<int>(br.bits(16));
            if (r.type > 2) return fail("tipo de residuo invalido");
            r.begin = br.bits(24);
            r.end = br.bits(24);
            r.psize = br.bits(24) + 1;
            r.classifications = br.bits(6) + 1;
            r.classbook = br.bits(8);
            uint8_t cascade[64];
            for (uint32_t c = 0; c < r.classifications; ++c) {
                uint32_t low = br.bits(3), high = br.bit() ? br.bits(5) : 0;
                cascade[c] = static_cast<uint8_t>(high * 8 + low);
            }
            for (uint32_t c = 0; c < r.classifications; ++c)
                for (int j = 0; j < 8; ++j) r.books[c][j] = (cascade[c] & (1 << j)) ? static_cast<int16_t>(br.bits(8)) : -1;
        }
        mapping_count_ = static_cast<int>(br.bits(6)) + 1;
        for (int i = 0; i < mapping_count_; ++i) {
            Mapping& m = mappings_[i];
            if (br.bits(16) != 0) return fail("mapeamento invalido");
            m.submaps = br.bit() ? static_cast<int>(br.bits(4)) + 1 : 1;
            m.coupling_steps = br.bit() ? static_cast<int>(br.bits(8)) + 1 : 0;
            int cb = vorbis_ilog(src_ch_ - 1);
            for (int s = 0; s < m.coupling_steps; ++s) {
                m.magnitude[s] = static_cast<uint8_t>(br.bits(cb));
                m.angle[s] = static_cast<uint8_t>(br.bits(cb));
            }
            if (br.bits(2) != 0) return fail("bits reservados no mapeamento");
            for (uint32_t c = 0; c < src_ch_; ++c) m.mux[c] = m.submaps > 1 ? static_cast<uint8_t>(br.bits(4)) : 0;
            for (int s = 0; s < m.submaps; ++s) { br.bits(8); m.floor[s] = static_cast<uint8_t>(br.bits(8)); m.residue[s] = static_cast<uint8_t>(br.bits(8)); }
        }
        mode_count_ = static_cast<int>(br.bits(6)) + 1;
        for (int i = 0; i < mode_count_; ++i) {
            modes_[i].blockflag = static_cast<int>(br.bit());
            br.bits(16); br.bits(16);
            modes_[i].mapping = static_cast<int>(br.bits(8));
        }
        if (!br.bit() || br.over) return fail("bit de enquadramento do setup ausente");
        return true;
    }

    // ---------------- decodificacao de audio ----------------
    int32_t decode_entry(BitReaderLsb& br, const Codebook& cb) {
        if (cb.single >= 0) { br.bit(); return cb.single; }
        uint32_t n = 0;
        for (int guard = 0; guard < 33; ++guard) {
            int32_t nx = cb.tree[n * 2 + br.bit()];
            if (br.over) return -1;
            if (nx < 0) return -1 - nx;
            if (nx == 0) return -1;
            n = static_cast<uint32_t>(nx);
        }
        return -1;
    }

    static int render_point(int x0, int y0, int x1, int y1, int x) {
        int dy = y1 - y0, adx = x1 - x0, ady = dy < 0 ? -dy : dy;
        int off = (ady * (x - x0)) / adx;
        return dy < 0 ? y0 - off : y0 + off;
    }

    static void render_line(int x0, int y0, int x1, int y1, int* v, int n) {
        int dy = y1 - y0, adx = x1 - x0, ady = dy < 0 ? -dy : dy;
        int base = dy / adx;
        int sy = dy < 0 ? base - 1 : base + 1;
        int abase = base < 0 ? -base : base;
        ady -= abase * adx;
        int y = y0, err = 0;
        if (x0 < n) v[x0] = y;
        for (int x = x0 + 1; x < x1 && x < n; ++x) {
            err += ady;
            if (err >= adx) { err -= adx; y += sy; } else y += base;
            v[x] = y;
        }
    }

    static const float* inverse_db() {
        static float t[256];
        static uint32_t lk = 0;
        static bool ready = false;
        tables_lock_acquire(lk);
        if (!ready) {
            double lmin = kmath::log(1.0649863e-07);
            for (int i = 0; i < 256; ++i) t[i] = static_cast<float>(kmath::exp(lmin * (255 - i) / 255.0));
            ready = true;
        }
        tables_lock_release(lk);
        return t;
    }

    // Retorna false se o floor do canal e "nao usado" (canal mudo neste bloco).
    bool decode_floor(BitReaderLsb& br, const Floor1& f, float* out, int half) {
        if (!br.bit()) return false;
        static constexpr int RANGES[4] = {256, 128, 86, 64};
        int range = RANGES[f.multiplier - 1];
        int Y[66];
        int rb = vorbis_ilog(static_cast<uint32_t>(range - 1));
        Y[0] = static_cast<int>(br.bits(rb));
        Y[1] = static_cast<int>(br.bits(rb));
        int off = 2;
        for (int k = 0; k < f.partitions; ++k) {
            int cls = f.part_class[k], cdim = f.class_dim[cls], cbits = f.class_sub[cls];
            int csub = (1 << cbits) - 1, cval = 0;
            if (cbits) { cval = decode_entry(br, books_[f.class_master[cls]]); if (cval < 0) cval = 0; }
            for (int j = 0; j < cdim; ++j) {
                int book = f.sub_books[cls][cval & csub];
                cval >>= cbits;
                if (book >= 0) { int e = decode_entry(br, books_[book]); Y[off++] = e < 0 ? 0 : e; }
                else Y[off++] = 0;
            }
        }
        if (br.over) return false;
        bool step2[66];
        int fy[66];
        step2[0] = step2[1] = true;
        fy[0] = Y[0]; fy[1] = Y[1];
        for (int i = 2; i < f.values; ++i) {
            int lo = f.low[i], hi = f.high[i];
            int pred = render_point(f.X[lo], fy[lo], f.X[hi], fy[hi], f.X[i]);
            int val = Y[i], highroom = range - pred, lowroom = pred;
            int room = (highroom < lowroom ? highroom : lowroom) * 2;
            if (val) {
                step2[lo] = step2[hi] = true;
                step2[i] = true;
                if (val >= room) fy[i] = highroom > lowroom ? val - lowroom + pred : pred - val + highroom - 1;
                else fy[i] = (val & 1) ? pred - (val + 1) / 2 : pred + val / 2;
            } else {
                step2[i] = false;
                fy[i] = pred;
            }
        }
        int* iv = reinterpret_cast<int*>(scratch_);
        int lx = 0, ly = fy[f.sorted[0]] * f.multiplier, hx = 0, hy = 0;
        for (int k = 1; k < f.values; ++k) {
            int i = f.sorted[k];
            if (!step2[i]) continue;
            hy = fy[i] * f.multiplier;
            hx = f.X[i];
            render_line(lx, ly, hx, hy, iv, half);
            lx = hx; ly = hy;
        }
        if (hx < half) render_line(hx, hy, half, hy, iv, half);
        const float* db = inverse_db();
        for (int i = 0; i < half; ++i) { int v = iv[i]; out[i] = db[v < 0 ? 0 : (v > 255 ? 255 : v)]; }
        return true;
    }

    void decode_residue(BitReaderLsb& br, const Residue& r, float** vecs, int nch, const bool* skip, int half) {
        int actual = r.type == 2 ? half * nch : half;
        uint32_t begin = kstd::min_u64(r.begin, static_cast<uint64_t>(actual)), end = kstd::min_u64(r.end, static_cast<uint64_t>(actual));
        if (end <= begin) return;
        const Codebook& cbk = books_[r.classbook];
        uint32_t cpc = cbk.dims;
        uint32_t parts = (end - begin) / r.psize;
        int dch = r.type == 2 ? 1 : nch;
        float* v2 = nullptr;
        if (r.type == 2) {
            bool all_skip = true;
            for (int c = 0; c < nch; ++c) if (!skip[c]) all_skip = false;
            if (all_skip) return;
            v2 = scratch_;
            memset(v2, 0, sizeof(float) * static_cast<size_t>(actual));
        }
        uint8_t* cls = reinterpret_cast<uint8_t*>(scratch_ + (r.type == 2 ? actual : 0));
        for (int pass = 0; pass < 8; ++pass) {
            uint32_t pc = 0;
            while (pc < parts) {
                if (pass == 0) {
                    for (int c = 0; c < dch; ++c) {
                        if (r.type != 2 && skip[c]) continue;
                        int32_t temp = decode_entry(br, cbk);
                        if (temp < 0) return;
                        for (int i = static_cast<int>(cpc) - 1; i >= 0; --i) {
                            if (pc + static_cast<uint32_t>(i) < parts) cls[static_cast<size_t>(c) * parts + pc + static_cast<uint32_t>(i)] = static_cast<uint8_t>(temp % static_cast<int32_t>(r.classifications));
                            temp /= static_cast<int32_t>(r.classifications);
                        }
                    }
                }
                for (uint32_t i = 0; i < cpc && pc < parts; ++i, ++pc) {
                    for (int c = 0; c < dch; ++c) {
                        if (r.type != 2 && skip[c]) continue;
                        int book = r.books[cls[static_cast<size_t>(c) * parts + pc]][pass];
                        if (book < 0) continue;
                        const Codebook& vb = books_[book];
                        if (!vb.vectors) continue;
                        float* v = r.type == 2 ? v2 : vecs[c];
                        uint32_t off = begin + pc * r.psize;
                        if (r.type == 0) {
                            uint32_t step = r.psize / vb.dims;
                            for (uint32_t j = 0; j < step; ++j) {
                                int32_t e = decode_entry(br, vb);
                                if (e < 0) return;
                                for (uint32_t k = 0; k < vb.dims; ++k) v[off + j + k * step] += vb.vectors[e * vb.dims + k];
                            }
                        } else {
                            uint32_t j = 0;
                            while (j < r.psize) {
                                int32_t e = decode_entry(br, vb);
                                if (e < 0) return;
                                for (uint32_t k = 0; k < vb.dims && j < r.psize; ++k, ++j) v[off + j] += vb.vectors[e * vb.dims + k];
                            }
                        }
                    }
                }
            }
        }
        if (r.type == 2) for (int i = 0; i < actual; ++i) vecs[i % nch][i / nch] += v2[i];
    }

    float window_value(int i, int n, int ls, int le, int ln, int rs, int re, int rn) const {
        (void)n;
        if (i < ls || i >= re) return 0;
        if (i < le) { double s = kmath::sin((i - ls + 0.5) / ln * kmath::PI / 2); return static_cast<float>(kmath::sin(kmath::PI / 2 * s * s)); }
        if (i < rs) return 1;
        double s = kmath::sin((i - rs + 0.5) / rn * kmath::PI / 2 + kmath::PI / 2);
        return static_cast<float>(kmath::sin(kmath::PI / 2 * s * s));
    }

    int decode_packet(const uint8_t* p, size_t len) {
        BitReaderLsb br;
        br.init(p, len);
        if (br.bit()) return -1;
        int mode_no = static_cast<int>(br.bits(vorbis_ilog(static_cast<uint32_t>(mode_count_ - 1))));
        if (mode_no >= mode_count_) return -1;
        const Mode& mode = modes_[mode_no];
        const Mapping& map = mappings_[mode.mapping];
        int n = static_cast<int>(blocksize_[mode.blockflag]);
        int half = n / 2;
        int prev_flag = 0, next_flag = 0;
        if (mode.blockflag) { prev_flag = static_cast<int>(br.bit()); next_flag = static_cast<int>(br.bit()); }
        int nch = static_cast<int>(src_ch_);
        bool has_floor[8], skip[8];
        for (int c = 0; c < nch; ++c) {
            int sub = map.mux[c];
            has_floor[c] = decode_floor(br, floors_[map.floor[sub]], floor_[c], half);
            if (br.over) return -1;
        }
        for (int c = 0; c < nch; ++c) skip[c] = !has_floor[c];
        for (int s = 0; s < map.coupling_steps; ++s) {
            int m = map.magnitude[s], a = map.angle[s];
            if (has_floor[m] || has_floor[a]) skip[m] = skip[a] = false;
        }
        for (int c = 0; c < nch; ++c) memset(work_[c], 0, sizeof(float) * static_cast<size_t>(half));
        for (int s = 0; s < map.submaps; ++s) {
            float* vecs[8];
            bool sk[8];
            int k = 0;
            int chmap[8];
            for (int c = 0; c < nch; ++c) if (map.mux[c] == s) { vecs[k] = work_[c]; sk[k] = skip[c]; chmap[k] = c; ++k; }
            (void)chmap;
            decode_residue(br, residues_[map.residue[s]], vecs, k, sk, half);
        }
        for (int s = map.coupling_steps - 1; s >= 0; --s) {
            float* mv = work_[map.magnitude[s]];
            float* av = work_[map.angle[s]];
            for (int i = 0; i < half; ++i) {
                float M = mv[i], A = av[i], nm, na;
                if (M > 0) { if (A > 0) { nm = M; na = M - A; } else { na = M; nm = M + A; } }
                else { if (A > 0) { nm = M; na = M + A; } else { na = M; nm = M - A; } }
                mv[i] = nm; av[i] = na;
            }
        }
        for (int c = 0; c < nch; ++c) {
            if (has_floor[c]) for (int i = 0; i < half; ++i) work_[c][i] *= floor_[c][i];
            else memset(work_[c], 0, sizeof(float) * static_cast<size_t>(half));
        }
        // janela
        int bs0 = static_cast<int>(blocksize_[0]);
        int ls, le, ln, rs, re, rn;
        if (mode.blockflag && !prev_flag) { ls = n / 4 - bs0 / 4; le = n / 4 + bs0 / 4; ln = bs0 / 2; } else { ls = 0; le = half; ln = half; }
        if (mode.blockflag && !next_flag) { rs = 3 * n / 4 - bs0 / 4; re = 3 * n / 4 + bs0 / 4; rn = bs0 / 2; } else { rs = half; re = n; rn = half; }
        // IMDCT + janela + sobreposicao em posicoes absolutas
        float* tmp = scratch_ + n;
        int produced = 0;
        int64_t cur_start = have_prev_ ? prev_center_ + prev_n_ / 4 - n / 4 : 0;
        // acc_ guarda amostras a partir de emit_pos_
        if (!have_prev_) { emit_pos_ = n / 2; acc_len_ = 0; }
        int64_t need = cur_start + n - emit_pos_;
        for (int c = 0; c < nch; ++c) {
            imdct(work_[c], tmp, n, scratch_ + 2 * n);
            for (int64_t i = acc_len_; i < need; ++i) acc_[c][i] = 0;
            for (int i = 0; i < n; ++i) {
                int64_t at = cur_start + i - emit_pos_;
                if (at < 0) continue;
                acc_[c][at] += tmp[i] * window_value(i, n, ls, le, ln, rs, re, rn);
            }
        }
        if (need > acc_len_) acc_len_ = need;
        int64_t center = cur_start + n / 2;
        if (have_prev_) {
            produced = static_cast<int>(center - emit_pos_);
            if (produced < 0) produced = 0;
            for (int o = 0; o < static_cast<int>(out_ch_); ++o) {
                for (int i = 0; i < produced; ++i) {
                    float v;
                    if (nch > 2) { v = 0; int cnt = 0; for (int c = o; c < nch; c += 2) { v += acc_[c][i]; ++cnt; } v /= static_cast<float>(cnt); }
                    else v = acc_[o][i];
                    outbuf_[o][i] = v;
                }
            }
            for (int c = 0; c < nch; ++c) memmove(acc_[c], acc_[c] + produced, sizeof(float) * static_cast<size_t>(acc_len_ - produced));
            acc_len_ -= produced;
            emit_pos_ = center;
        } else {
            // primeiro bloco: so prepara a sobreposicao, nao gera audio
            int64_t drop = center - emit_pos_;
            if (drop > 0) {
                for (int c = 0; c < nch; ++c) memmove(acc_[c], acc_[c] + drop, sizeof(float) * static_cast<size_t>(acc_len_ - drop));
                acc_len_ -= drop;
            }
            emit_pos_ = center;
        }
        have_prev_ = true;
        prev_center_ = center;
        prev_n_ = n;
        return produced;
    }

    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    size_t page_pos_ = 0, page_len_ = 0, audio_start_page_ = 0;
    uint32_t nseg_ = 0, seg_index_ = 0, audio_start_seg_ = 0;
    const uint8_t* seg_table_ = nullptr;
    const uint8_t* seg_data_ = nullptr;
    size_t seg_off_ = 0;
    uint32_t crc_errors_ = 0, packets_ok_ = 0;
    uint32_t blocksize_[2] = {0, 0};
    Codebook books_[256];
    Floor1 floors_[16];
    Residue residues_[16];
    Mapping mappings_[16];
    Mode modes_[64];
    int codebook_count_ = 0, floor_count_ = 0, residue_count_ = 0, mapping_count_ = 0, mode_count_ = 0;
    float* acc_[8] = {};
    float* work_[8] = {};
    float* floor_[8] = {};
    float* scratch_ = nullptr;
    float* outbuf_[2] = {};
    kbuf pkt_{};
    bool have_prev_ = false;
    int64_t prev_center_ = 0, emit_pos_ = 0, acc_len_ = 0;
    int prev_n_ = 0;
    uint64_t emitted_ = 0;
};
} // namespace audio

