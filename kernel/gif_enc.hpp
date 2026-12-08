#pragma once
// Codificador GIF89a animado nativo do GiraOS (sem bibliotecas externas).
//   * Quantizacao adaptativa por quadro (256 cores via corte mediano simplificado
//     em histograma RGB555, com dithering ordenado Bayer 4x4 para degradês limpos);
//   * Compressao LZW real de largura variavel (codigo minimo 8 bits, 9..12 bits,
//     Clear automatico ao encher 4096 entradas, sub-blocos de ate 255 bytes);
//   * Extensao NETSCAPE2.0 para repeticao continua (loops = 0) ou contagem finita;
//   * Extensao de Controle Grafico (0x21 0xF9) com atraso por quadro em centesimos.
//
// Usado pela conversao de video para GIF (Ajustes > Conta) e recorte de GIF
// animado de perfil (tela de bloqueio, menu Iniciar e Ajustes).
#include "heap.hpp"

namespace img {

class GifEncoder {
public:
    static constexpr int MAX_DIM = 1024;
    static constexpr int MAX_FRAMES = 120;

    // Inicia um novo GIF89a. loops = 0 significa repeticao infinita.
    bool begin(int32_t w, int32_t h, uint16_t loops = 0) {
        release();
        if (w <= 0 || h <= 0 || w > MAX_DIM || h > MAX_DIM) return false;
        w_ = w;
        h_ = h;
        frame_count_ = 0;
        // Cabecalho GIF89a + Logical Screen Descriptor (sem paleta global; cada quadro leva sua paleta local otima)
        uint8_t hdr[13] = {
            'G', 'I', 'F', '8', '9', 'a',
            static_cast<uint8_t>(w & 0xFF), static_cast<uint8_t>((w >> 8) & 0xFF),
            static_cast<uint8_t>(h & 0xFF), static_cast<uint8_t>((h >> 8) & 0xFF),
            0x70, // GCT=0, color resolution=7 (8 bits/canal), sort=0, size=0
            0,    // bg index
            0     // pixel aspect
        };
        if (!out_.append(hdr, sizeof(hdr))) return false;
        // Extensao NETSCAPE2.0 (repeticao)
        uint8_t netscape[19] = {
            0x21, 0xFF, 0x0B,
            'N', 'E', 'T', 'S', 'C', 'A', 'P', 'E', '2', '.', '0',
            0x03, 0x01,
            static_cast<uint8_t>(loops & 0xFF), static_cast<uint8_t>((loops >> 8) & 0xFF),
            0x00
        };
        if (!out_.append(netscape, sizeof(netscape))) { release(); return false; }
        active_ = true;
        return true;
    }

    // Adiciona um quadro 0xAARRGGBB (w_ x h_) com atraso em milissegundos (>= 20 ms).
    bool add_frame(const uint32_t* px, int32_t delay_ms) {
        if (!active_ || !px || frame_count_ >= MAX_FRAMES) return false;
        if (delay_ms < 20) delay_ms = 20;
        if (delay_ms > 60000) delay_ms = 60000;
        uint16_t cs = static_cast<uint16_t>((delay_ms + 5) / 10);
        if (cs < 2) cs = 2;

        uint8_t pal[256 * 3];
        build_palette(px, static_cast<size_t>(w_) * static_cast<size_t>(h_), pal);

        // Tabela de busca rapida RGB555 -> indice da paleta (32 KiB temporarios)
        uint8_t* lut = static_cast<uint8_t*>(kmalloc(32768));
        uint8_t* idx = static_cast<uint8_t*>(kmalloc(static_cast<size_t>(w_) * static_cast<size_t>(h_)));
        if (!lut || !idx) {
            if (lut) kfree(lut);
            if (idx) kfree(idx);
            return false;
        }
        memset(lut, 0xFF, 32768);

        // Mapeamento com dithering ordenado Bayer 4x4 (suave e sem propagacao de ruido)
        static constexpr int8_t BAYER[4][4] = {
            {-8,  0, -6,  2},
            { 4, -4,  6, -2},
            {-5,  3, -7,  1},
            { 7, -1,  5, -3}
        };
        for (int32_t y = 0; y < h_; ++y) {
            const int8_t* brow = BAYER[y & 3];
            for (int32_t x = 0; x < w_; ++x) {
                uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)];
                int d = brow[x & 3];
                int r = kstd::clamp_i32(static_cast<int>((p >> 16) & 255) + d, 0, 255);
                int g = kstd::clamp_i32(static_cast<int>((p >> 8) & 255) + d, 0, 255);
                int b = kstd::clamp_i32(static_cast<int>(p & 255) + d, 0, 255);
                uint32_t key = static_cast<uint32_t>(((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3));
                uint8_t best = lut[key];
                if (best == 0xFF) {
                    best = nearest_color(pal, r, g, b);
                    lut[key] = best;
                }
                idx[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)] = best;
            }
        }
        kfree(lut);

        // Salva o tamanho antes de gravar o quadro para rollback atomico em caso de falha/OOM.
        size_t mark = out_.size;
        auto rollback = [&]() -> bool {
            out_.size = mark;
            if (out_.data) out_.data[mark] = 0;
            kfree(idx);
            return false;
        };

        // Graphic Control Extension: disposal = 1 (keep), sem transparencia
        uint8_t gce[8] = {
            0x21, 0xF9, 0x04,
            0x04, // disposal = 1, user_input = 0, transparent = 0
            static_cast<uint8_t>(cs & 0xFF), static_cast<uint8_t>((cs >> 8) & 0xFF),
            0x00, 0x00
        };
        if (!out_.append(gce, sizeof(gce))) return rollback();

        // Image Descriptor com Local Color Table de 256 entradas (0x87)
        uint8_t desc[10] = {
            0x2C,
            0, 0, 0, 0,
            static_cast<uint8_t>(w_ & 0xFF), static_cast<uint8_t>((w_ >> 8) & 0xFF),
            static_cast<uint8_t>(h_ & 0xFF), static_cast<uint8_t>((h_ >> 8) & 0xFF),
            0x87 // LCT=1, interlaced=0, sort=0, size=7 (2^(7+1) = 256)
        };
        if (!out_.append(desc, sizeof(desc)) || !out_.append(pal, sizeof(pal))) return rollback();
        if (max_bytes_ && out_.size > max_bytes_) return rollback();

        bool ok = lzw_encode(idx, static_cast<size_t>(w_) * static_cast<size_t>(h_));
        if (!ok || (max_bytes_ && out_.size > max_bytes_)) return rollback();
        kfree(idx);
        ++frame_count_;
        return true;
    }

    // Limite opcional de tamanho maximo em bytes (0 = ilimitado). Util para orcamentos e testes de rollback.
    void set_max_bytes(size_t lim) { max_bytes_ = lim; }

    // Finaliza o GIF e transfere os bytes para `dst`.
    bool finish(kbuf& dst) {
        if (!active_ || frame_count_ <= 0) { release(); return false; }
        if (!out_.push(0x3B)) { release(); return false; } // GIF Trailer
        dst.release();
        dst = out_;
        out_ = kbuf{};
        active_ = false;
        return true;
    }

    void release() {
        out_.release();
        active_ = false;
        w_ = h_ = frame_count_ = 0;
    }

    int frame_count() const { return frame_count_; }

private:
    struct Box {
        uint8_t r0, r1, g0, g1, b0, b1;
        uint32_t count;
    };

    static uint8_t nearest_color(const uint8_t* pal, int r, int g, int b) {
        int best = 0;
        int best_d = 0x7FFFFFFF;
        for (int i = 0; i < 256; ++i) {
            int dr = r - static_cast<int>(pal[i * 3]);
            int dg = g - static_cast<int>(pal[i * 3 + 1]);
            int db = b - static_cast<int>(pal[i * 3 + 2]);
            // Peso perceptual aproximado (2R, 4G, 1B)
            int d = 2 * dr * dr + 4 * dg * dg + db * db;
            if (d < best_d) {
                best_d = d;
                best = i;
                if (d == 0) break;
            }
        }
        return static_cast<uint8_t>(best);
    }

    // Constroi paleta adaptativa de 256 cores via corte mediano em histograma RGB555.
    static void build_palette(const uint32_t* px, size_t n, uint8_t pal[256 * 3]) {
        uint32_t* hist = static_cast<uint32_t*>(kmalloc(32768 * sizeof(uint32_t)));
        if (!hist) {
            // Fallback deterministico: cubo 6x7x6 + 4 cinzas
            int idx = 0;
            for (int r = 0; r < 6; ++r)
                for (int g = 0; g < 7; ++g)
                    for (int b = 0; b < 6; ++b) {
                        pal[idx * 3] = static_cast<uint8_t>(r * 255 / 5);
                        pal[idx * 3 + 1] = static_cast<uint8_t>(g * 255 / 6);
                        pal[idx * 3 + 2] = static_cast<uint8_t>(b * 255 / 5);
                        ++idx;
                    }
            for (int i = 0; i < 4; ++i) {
                uint8_t v = static_cast<uint8_t>(i * 85);
                pal[(252 + i) * 3] = v; pal[(252 + i) * 3 + 1] = v; pal[(252 + i) * 3 + 2] = v;
            }
            return;
        }
        memset(hist, 0, 32768 * sizeof(uint32_t));
        size_t step = n > 65536 ? n / 65536 : 1;
        for (size_t i = 0; i < n; i += step) {
            uint32_t p = px[i];
            uint32_t k = (((p >> 19) & 31) << 10) | (((p >> 11) & 31) << 5) | ((p >> 3) & 31);
            ++hist[k];
        }

        Box boxes[256]{};
        int nb = 1;
        boxes[0] = {0, 31, 0, 31, 0, 31, 0};

        auto shrink = [&](Box& bx) {
            uint8_t r0 = 31, r1 = 0, g0 = 31, g1 = 0, b0 = 31, b1 = 0;
            uint32_t cnt = 0;
            for (uint32_t r = bx.r0; r <= bx.r1; ++r)
                for (uint32_t g = bx.g0; g <= bx.g1; ++g) {
                    uint32_t base = (r << 10) | (g << 5);
                    for (uint32_t b = bx.b0; b <= bx.b1; ++b) {
                        uint32_t c = hist[base | b];
                        if (!c) continue;
                        cnt += c;
                        if (r < r0) r0 = static_cast<uint8_t>(r);
                        if (r > r1) r1 = static_cast<uint8_t>(r);
                        if (g < g0) g0 = static_cast<uint8_t>(g);
                        if (g > g1) g1 = static_cast<uint8_t>(g);
                        if (b < b0) b0 = static_cast<uint8_t>(b);
                        if (b > b1) b1 = static_cast<uint8_t>(b);
                    }
                }
            bx.count = cnt;
            if (cnt) { bx.r0 = r0; bx.r1 = r1; bx.g0 = g0; bx.g1 = g1; bx.b0 = b0; bx.b1 = b1; }
        };

        shrink(boxes[0]);
        while (nb < 256) {
            int pick = -1;
            uint64_t best_score = 0;
            for (int i = 0; i < nb; ++i) {
                const Box& bx = boxes[i];
                int dr = bx.r1 - bx.r0, dg = bx.g1 - bx.g0, db = bx.b1 - bx.b0;
                int span = kstd::max_i32(dr, kstd::max_i32(dg, db));
                if (span <= 0 || bx.count < 2) continue;
                uint64_t sc = static_cast<uint64_t>(bx.count) * static_cast<uint64_t>(span);
                if (sc > best_score) { best_score = sc; pick = i; }
            }
            if (pick < 0) break;
            Box& bx = boxes[pick];
            int dr = (bx.r1 - bx.r0) * 2;
            int dg = (bx.g1 - bx.g0) * 3;
            int db = (bx.b1 - bx.b0);
            int axis = (dg >= dr && dg >= db) ? 1 : (dr >= db ? 0 : 2);
            uint32_t proj[32]{};
            for (uint32_t r = bx.r0; r <= bx.r1; ++r)
                for (uint32_t g = bx.g0; g <= bx.g1; ++g) {
                    uint32_t base = (r << 10) | (g << 5);
                    for (uint32_t b = bx.b0; b <= bx.b1; ++b) {
                        uint32_t c = hist[base | b];
                        if (!c) continue;
                        proj[axis == 0 ? r : (axis == 1 ? g : b)] += c;
                    }
                }
            uint8_t lo = axis == 0 ? bx.r0 : (axis == 1 ? bx.g0 : bx.b0);
            uint8_t hi = axis == 0 ? bx.r1 : (axis == 1 ? bx.g1 : bx.b1);
            uint32_t half = bx.count / 2, acc = 0;
            uint8_t split = lo;
            for (uint8_t k = lo; k < hi; ++k) {
                acc += proj[k];
                split = k;
                if (acc >= half) break;
            }
            Box b2 = bx;
            if (axis == 0) { bx.r1 = split; b2.r0 = static_cast<uint8_t>(split + 1); }
            else if (axis == 1) { bx.g1 = split; b2.g0 = static_cast<uint8_t>(split + 1); }
            else { bx.b1 = split; b2.b0 = static_cast<uint8_t>(split + 1); }
            shrink(bx);
            shrink(b2);
            if (b2.count) boxes[nb++] = b2;
            else break;
        }

        for (int i = 0; i < nb; ++i) {
            const Box& bx = boxes[i];
            uint64_t sr = 0, sg = 0, sb = 0, sc = 0;
            for (uint32_t r = bx.r0; r <= bx.r1; ++r)
                for (uint32_t g = bx.g0; g <= bx.g1; ++g) {
                    uint32_t base = (r << 10) | (g << 5);
                    for (uint32_t b = bx.b0; b <= bx.b1; ++b) {
                        uint32_t c = hist[base | b];
                        if (!c) continue;
                        sr += static_cast<uint64_t>(r * 255 / 31) * c;
                        sg += static_cast<uint64_t>(g * 255 / 31) * c;
                        sb += static_cast<uint64_t>(b * 255 / 31) * c;
                        sc += c;
                    }
                }
            if (!sc) sc = 1;
            pal[i * 3] = static_cast<uint8_t>(sr / sc);
            pal[i * 3 + 1] = static_cast<uint8_t>(sg / sc);
            pal[i * 3 + 2] = static_cast<uint8_t>(sb / sc);
        }
        for (int i = nb; i < 256; ++i) {
            pal[i * 3] = pal[i * 3 + 1] = pal[i * 3 + 2] = 0;
        }
        kfree(hist);
    }

    // LZW padrao GIF (codigo minimo = 8 bits, LSB-primeiro, tabela hash aberta de 8192 posicoes).
    bool lzw_encode(const uint8_t* idx, size_t n) {
        constexpr int MIN_CODE = 8;
        constexpr int CLEAR = 256;
        constexpr int EOI = 257;
        constexpr int HASH_SZ = 8192;

        if (!out_.push(static_cast<char>(MIN_CODE))) return false;

        uint32_t* hkey = static_cast<uint32_t*>(kmalloc(HASH_SZ * sizeof(uint32_t)));
        uint16_t* hval = static_cast<uint16_t*>(kmalloc(HASH_SZ * sizeof(uint16_t)));
        if (!hkey || !hval) {
            if (hkey) kfree(hkey);
            if (hval) kfree(hval);
            return false;
        }

        auto reset_table = [&]() { memset(hkey, 0xFF, HASH_SZ * sizeof(uint32_t)); };
        reset_table();

        uint8_t sub[255];
        int sub_n = 0;
        uint32_t bit_buf = 0;
        int bit_cnt = 0;
        bool ok = true;

        auto flush_sub = [&]() {
            if (!sub_n || !ok) return;
            if (!out_.push(static_cast<char>(sub_n)) || !out_.append(sub, static_cast<size_t>(sub_n))) ok = false;
            sub_n = 0;
        };
        auto put_code = [&](int code, int bits) {
            bit_buf |= static_cast<uint32_t>(code) << bit_cnt;
            bit_cnt += bits;
            while (bit_cnt >= 8) {
                sub[sub_n++] = static_cast<uint8_t>(bit_buf & 0xFF);
                bit_buf >>= 8;
                bit_cnt -= 8;
                if (sub_n == 255) flush_sub();
            }
        };

        int code_bits = MIN_CODE + 1;
        int next_code = EOI + 1;
        put_code(CLEAR, code_bits);

        if (n > 0) {
            int prefix = idx[0];
            for (size_t i = 1; i < n && ok; ++i) {
                uint8_t k = idx[i];
                uint32_t key = (static_cast<uint32_t>(prefix) << 8) | k;
                int slot = static_cast<int>(((key * 2654435761u) >> 19) & (HASH_SZ - 1));
                bool found = false;
                while (hkey[slot] != 0xFFFFFFFFu) {
                    if (hkey[slot] == key) { prefix = hval[slot]; found = true; break; }
                    slot = (slot + 1) & (HASH_SZ - 1);
                }
                if (found) continue;
                put_code(prefix, code_bits);
                if (next_code < 4096) {
                    hkey[slot] = key;
                    hval[slot] = static_cast<uint16_t>(next_code);
                    if (next_code == (1 << code_bits) && code_bits < 12) ++code_bits;
                    ++next_code;
                } else {
                    put_code(CLEAR, code_bits);
                    reset_table();
                    code_bits = MIN_CODE + 1;
                    next_code = EOI + 1;
                }
                prefix = k;
            }
            put_code(prefix, code_bits);
            if (next_code == (1 << code_bits) && code_bits < 12) ++code_bits;
        }
        put_code(EOI, code_bits);
        if (bit_cnt > 0) {
            sub[sub_n++] = static_cast<uint8_t>(bit_buf & 0xFF);
            bit_buf = 0; bit_cnt = 0;
        }
        flush_sub();
        if (ok && !out_.push(0x00)) ok = false; // terminador de sub-blocos

        kfree(hkey);
        kfree(hval);
        return ok;
    }

    kbuf    out_{};
    int32_t w_ = 0, h_ = 0;
    int     frame_count_ = 0;
    size_t  max_bytes_ = 0;
    bool    active_ = false;
};

} // namespace img

