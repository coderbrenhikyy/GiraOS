#pragma once
// GIF 87a/89a do GiraOS (sem bibliotecas): LZW de 2 a 12 bits, paletas global e local,
// entrelacamento (4 passadas), transparencia, e animacao com composicao igual aos
// navegadores — descarte 0/1 (mantem), 2 (limpa o retangulo para transparente) e
// 3 (volta ao quadro anterior), atrasos por quadro e contagem de repeticao NETSCAPE2.0.
// O tocador decodifica um quadro por vez sobre uma tela RGBA: memoria proporcional ao
// tamanho da imagem, nao ao numero de quadros. Incluido por image.hpp (use image.hpp).
// v4.5 L1: inclui <new> — usa placement new e dependia de include transitivo.
// Placement new: a arvore nao usa <new> (freestanding) e define o
// operador uma unica vez em kernel/audio/decoder.hpp. gif.hpp tambem
// precisa dele (decode_gif, linha ~312), mas nem toda TU inclui o
// decoder — sem isto, `new (mem) GifPlayer()` nao compila. A guarda
// GIRA_PLACEMENT_NEW evita a redefinicao quando os dois headers estao
// na mesma TU (foi o que quebrou o giraos_sim: <new> + decoder.hpp
// definiam o mesmo operador; <new> nao pode ser usado aqui).
#ifndef GIRA_PLACEMENT_NEW_DEFINED
#define GIRA_PLACEMENT_NEW_DEFINED
inline void* operator new(size_t, void* p) noexcept { return p; }
#endif

namespace img {

class GifPlayer {
public:
    // Abre, valida a estrutura inteira (conta quadros) e decodifica o primeiro quadro.
    // copy=true guarda uma copia dos bytes (o arquivo pode sumir enquanto a animacao roda).
    bool open(const uint8_t* d, size_t n, const char** err, bool copy = false) {
        release();
        if (copy && n) {
            own_ = static_cast<uint8_t*>(kmalloc(n));
            if (!own_) return fail(err, "memoria insuficiente");
            memcpy(own_, d, n);
            d = own_;
        }
        d_ = d; n_ = n;
        any_transparent_ = false;
        if (n < 13 || (memcmp(d, "GIF87a", 6) != 0 && memcmp(d, "GIF89a", 6) != 0)) return fail(err, "GIF invalido");
        w_ = le16(d + 6); h_ = le16(d + 8);
        uint8_t pk = d[10];
        size_t p = 13;
        gct_n_ = 0;
        if (pk & 0x80) {
            gct_n_ = 2 << (pk & 7);
            if (p + static_cast<size_t>(gct_n_) * 3 > n) return fail(err, "GIF truncado (paleta)");
            load_pal(gct_, d + p, gct_n_);
            p += static_cast<size_t>(gct_n_) * 3;
        }
        first_ = p;
        if (!scan(err)) return false;
        Image tmp;
        if (!alloc(tmp, w_, h_, err)) return false;
        canvas_ = tmp.px;
        tmp.px = nullptr;
        if (!rewind(err)) return false;
        return true;
    }
    // Avanca um quadro (no fim, recomeca do primeiro). Retorna falso em erro.
    bool next(const char** err) {
        if (!canvas_) return fail(err, "GIF fechado");
        if (index_ + 1 >= count_) return rewind(err);
        return step(err);
    }
    // Vai direto ao quadro i (volta ao inicio se ele ja passou). Falso se nao existir.
    bool seek(int i, const char** err) {
        if (!canvas_) return fail(err, "GIF fechado");
        if (i < 0 || i >= count_) return fail(err, "quadro fora do GIF");
        if (i < index_ && !rewind(err)) return false;
        while (index_ < i) {
            if (!step(err)) return false;
            if (i >= count_) return fail(err, "GIF truncado");      // o arquivo acabou antes
        }
        return true;
    }
    // atraso do quadro i como os navegadores (0 ou 1 centesimo viram 100 ms)
    int frame_delay_ms(int i) const {
        int d = i >= 0 && static_cast<size_t>(i) < delays_.size ? delays_[static_cast<size_t>(i)] : 0;
        return (d <= 1 ? 10 : d) * 10;
    }
    void release() {
        delays_.release();
        if (canvas_) kfree(canvas_);
        if (saved_) kfree(saved_);
        if (own_) kfree(own_);
        canvas_ = saved_ = nullptr;
        own_ = nullptr;
        d_ = nullptr;
        n_ = 0;
        count_ = index_ = 0;
    }
    const uint32_t* pixels() const { return canvas_; }
    int32_t width() const { return w_; }
    int32_t height() const { return h_; }
    int frame_count() const { return count_; }
    int frame_index() const { return index_; }
    int delay_ms() const { return delay_ms_; }
    int loops() const { return loops_; }           // NETSCAPE2.0: -1 = sem a extensao (toca uma vez), 0 = para sempre, N = repete N vezes
    bool transparent() const { return any_transparent_; }   // algum quadro usa transparencia (ou nao cobre a tela)

private:
    static bool fail(const char** err, const char* e) { if (err) *err = e; return false; }
    static void load_pal(uint32_t* pal, const uint8_t* s, int n) {
        for (int i = 0; i < n; ++i) pal[i] = 0xFF000000u | (static_cast<uint32_t>(s[i * 3]) << 16) | (static_cast<uint32_t>(s[i * 3 + 1]) << 8) | s[i * 3 + 2];
    }
    // pula sub-blocos (tamanho + dados ... 0); falso se o arquivo acabar antes
    bool skip_sub(size_t& p) const {
        while (p < n_) {
            uint8_t len = d_[p++];
            if (!len) return true;
            if (len > n_ - p) return false;
            p += len;
        }
        return false;
    }
    // Primeira passada: estrutura valida e numero de quadros, sem LZW.
    bool scan(const char** err) {
        size_t p = first_;
        count_ = 0;
        loops_ = -1;
        delays_.clear();
        int pend_delay = 0;
        while (p < n_) {
            uint8_t b = d_[p++];
            if (b == 0x3B) break;
            if (b == 0x21) {
                if (p >= n_) break;
                uint8_t label = d_[p++];
                if (label == 0xF9 && p + 5 <= n_ && d_[p] >= 4) {
                    if (d_[p + 1] & 1) any_transparent_ = true;
                    pend_delay = le16(d_ + p + 2);
                }
                if (label == 0xFF && p + 12 <= n_ && d_[p] == 11 && memcmp(d_ + p + 1, "NETSCAPE2.0", 11) == 0 && p + 16 < n_ && d_[p + 12] == 3 && d_[p + 13] == 1)
                    loops_ = le16(d_ + p + 14);
                if (!skip_sub(p)) break;
            } else if (b == 0x2C) {
                if (p + 9 > n_) break;
                uint8_t pk = d_[p + 8];
                // a tela comeca transparente: quadro que nao cobre tudo deixa areas vazadas
                if (!count_ && (le16(d_ + p) || le16(d_ + p + 2) || le16(d_ + p + 4) < w_ || le16(d_ + p + 6) < h_)) any_transparent_ = true;
                p += 9;
                if (pk & 0x80) { size_t lct = static_cast<size_t>(2 << (pk & 7)) * 3; if (lct > n_ - p) break; p += lct; }
                if (p >= n_) break;
                ++p;                                   // tamanho minimo do codigo LZW
                bool ok = skip_sub(p);
                if (count_ >= 4096) break;             // limite rigido contra GIF hostil com milhares de quadros
                ++count_;                              // quadro truncado ainda conta (decodifica o que houver)
                delays_.push(static_cast<uint16_t>(pend_delay));
                pend_delay = 0;
                if (!ok) break;
            } else break;                              // lixo depois dos quadros: para aqui
        }
        if (!count_) return fail(err, "GIF sem quadros");
        return true;
    }
    bool rewind(const char** err) {
        pos_ = first_;
        index_ = -1;
        prev_disposal_ = 0;
        memset(canvas_, 0, static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4);
        return step(err);
    }
    // Decodifica o proximo bloco de imagem sobre a tela.
    bool step(const char** err) {
        int disposal = 0, trans = -1, delay = 0;
        size_t p = pos_;
        while (p < n_) {
            uint8_t b = d_[p++];
            if (b == 0x21) {
                if (p >= n_) break;
                uint8_t label = d_[p++];
                if (label == 0xF9 && p + 5 <= n_ && d_[p] >= 4) {
                    uint8_t pk = d_[p + 1];
                    disposal = (pk >> 2) & 7;
                    delay = le16(d_ + p + 2);
                    if (pk & 1) trans = d_[p + 4];
                }
                if (!skip_sub(p)) break;
                continue;
            }
            if (b != 0x2C) break;
            if (p + 9 > n_) break;
            int fx = le16(d_ + p), fy = le16(d_ + p + 2), fw = le16(d_ + p + 4), fh = le16(d_ + p + 6);
            uint8_t pk = d_[p + 8];
            p += 9;
            uint32_t lct[256];
            const uint32_t* pal = gct_;
            int pal_n = gct_n_;
            if (pk & 0x80) {
                int ln = 2 << (pk & 7);
                if (static_cast<size_t>(ln) * 3 > n_ - p) break;
                load_pal(lct, d_ + p, ln);
                p += static_cast<size_t>(ln) * 3;
                pal = lct;
                pal_n = ln;
            }
            if (p >= n_) break;
            int min_code = d_[p++];
            // descarte do quadro anterior antes de desenhar este
            if (prev_disposal_ == 2) clear_rect(prev_x_, prev_y_, prev_w_, prev_h_);
            else if (prev_disposal_ == 3 && saved_) memcpy(canvas_, saved_, static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4);
            if (disposal == 3) {
                if (!saved_) saved_ = static_cast<uint32_t*>(kmalloc(static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4));
                if (saved_) memcpy(saved_, canvas_, static_cast<size_t>(w_) * static_cast<size_t>(h_) * 4);
            }
            lzw(p, min_code, fx, fy, fw, fh, (pk & 0x40) != 0, pal, pal_n, trans);
            pos_ = p;
            ++index_;
            prev_disposal_ = disposal;
            prev_x_ = fx; prev_y_ = fy; prev_w_ = fw; prev_h_ = fh;
            delay_ms_ = (delay <= 1 ? 10 : delay) * 10;        // como os navegadores: 0/1 cs viram 100 ms
            return true;
        }
        if (index_ < 0) return fail(err, "GIF sem quadros legiveis");
        pos_ = p;
        count_ = index_ + 1;                                   // o arquivo acabou antes do esperado
        return rewind(err);
    }
    void clear_rect(int x, int y, int w, int h) {
        for (int yy = y; yy < y + h && yy < h_; ++yy)
            for (int xx = x; xx < x + w && xx < w_; ++xx) canvas_[static_cast<size_t>(yy) * static_cast<size_t>(w_) + static_cast<size_t>(xx)] = 0;
    }

    // LZW com codigos LSB-primeiro espalhados em sub-blocos; escreve direto na tela.
    void lzw(size_t& p, int min_code, int fx, int fy, int fw, int fh, bool interlaced, const uint32_t* pal, int pal_n, int trans) {
        size_t blk = 0;
        bool end = false;
        auto byte = [&]() -> int {
            if (end) return -1;
            while (!blk) {
                if (p >= n_) { end = true; return -1; }
                blk = d_[p++];
                if (!blk) { end = true; return -1; }
            }
            if (p >= n_) { end = true; return -1; }
            --blk;
            return d_[p++];
        };
        uint32_t acc = 0;
        int nb = 0;
        if (min_code < 2) min_code = 2;
        if (min_code > 11) min_code = 11;
        const int clear = 1 << min_code, eoi = clear + 1;
        int size = min_code + 1, next = clear + 2, prev = -1;
        for (int i = 0; i < clear; ++i) { suffix_[i] = static_cast<uint8_t>(i); first_ch_[i] = static_cast<uint8_t>(i); }
        int x = 0, y = 0, pass = 0;
        const int64_t total = static_cast<int64_t>(fw) * fh;
        // quadro todo fora da tela ou maior que o limite de pixels (arquivo hostil): so pula os
        // dados; linhas que ja passaram do fim da tela encerram o quadro (o resto nao aparece)
        int64_t written = fx >= w_ || fy >= h_ || total > MAX_PIXELS ? total : 0;
        static constexpr int START[4] = {0, 4, 2, 1}, STEP[4] = {8, 8, 4, 2};
        auto put = [&](uint8_t idx) {
            if (written >= total) return;
            ++written;
            int px = fx + x, py = fy + y;
            if (idx != trans && px < w_ && py < h_) canvas_[static_cast<size_t>(py) * static_cast<size_t>(w_) + static_cast<size_t>(px)] = idx < pal_n ? pal[idx] : 0xFF000000u;
            if (++x >= fw) {
                x = 0;
                if (!interlaced) ++y;
                else {
                    y += STEP[pass];
                    while (y >= fh && pass < 3) { ++pass; y = START[pass]; }
                }
                if ((!interlaced || pass == 3) && fy + y >= h_) written = total;
            }
        };
        while (written < total) {
            while (nb < size) { int b = byte(); if (b < 0) break; acc |= static_cast<uint32_t>(b) << nb; nb += 8; }
            if (nb < size) break;
            int code = static_cast<int>(acc & ((1u << size) - 1));
            acc >>= size;
            nb -= size;
            if (code == clear) { size = min_code + 1; next = clear + 2; prev = -1; continue; }
            if (code == eoi) break;
            if (prev < 0) {
                if (code >= clear) break;                      // fluxo corrompido
                put(static_cast<uint8_t>(code));
                prev = code;
                continue;
            }
            if (code > next || (code == next && next >= 4096)) break;
            int sp = 0, cur = code;
            uint8_t k;
            if (code == next) { k = first_ch_[prev]; stack_[sp++] = k; cur = prev; }
            while (cur >= clear && sp < 4096) { stack_[sp++] = suffix_[cur]; cur = prefix_[cur]; }
            stack_[sp++] = static_cast<uint8_t>(cur);
            k = static_cast<uint8_t>(cur);                     // primeiro caractere da cadeia emitida
            while (sp) put(stack_[--sp]);
            if (next < 4096) {
                prefix_[next] = static_cast<uint16_t>(prev);
                suffix_[next] = k;
                first_ch_[next] = first_ch_[prev];
                ++next;
                if (next == (1 << size) && size < 12) ++size;
            }
            prev = code;
        }
        // consome o resto dos sub-blocos deste quadro
        if (!end) {
            p += blk;
            if (p > n_) p = n_;
            skip_sub(p);
        }
    }

    const uint8_t* d_ = nullptr;
    uint8_t* own_ = nullptr;
    size_t n_ = 0, first_ = 0, pos_ = 0;
    int32_t w_ = 0, h_ = 0;
    uint32_t gct_[256];
    int gct_n_ = 0;
    uint32_t* canvas_ = nullptr;
    uint32_t* saved_ = nullptr;
    int count_ = 0, index_ = 0, loops_ = -1, delay_ms_ = 100;
    int prev_disposal_ = 0, prev_x_ = 0, prev_y_ = 0, prev_w_ = 0, prev_h_ = 0;
    bool any_transparent_ = false;
    kvec<uint16_t> delays_{};                                    // centesimos, como no arquivo
    uint16_t prefix_[4096];
    uint8_t suffix_[4096], first_ch_[4096], stack_[4097];
};

// Primeiro quadro como imagem comum (miniaturas, Revela, comparacoes).
inline bool decode_gif(const uint8_t* d, size_t n, Image& im, const char** err) {
    void* mem = kmalloc(sizeof(GifPlayer));
    if (!mem) { if (err) *err = "memoria insuficiente"; return false; }
    GifPlayer* g = new (mem) GifPlayer();
    bool ok = g->open(d, n, err);
    if (ok) {
        ok = alloc(im, g->width(), g->height(), err);
        if (ok) {
            memcpy(im.px, g->pixels(), static_cast<size_t>(im.w) * static_cast<size_t>(im.h) * 4);
            im.format = g->frame_count() > 1 ? "GIF animado" : "GIF";
            im.has_alpha = g->transparent();
        }
    }
    g->release();
    kfree(mem);
    return ok;
}

} // namespace img

