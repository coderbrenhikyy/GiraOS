#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Compositor afinado ao cache (2D por CPU/SIMD).
//
// [v2.2-DRIVERS 2026-12-06] `present_dirty_tiles()` sem teto de 4096
// ladrilhos (4K/8K no caminho rapido); deduplicacao de ladrilhos por
// intersecao com retangulos sujos anteriores, sem bitmap. O resto do
// arquivo e a v2.1 intacta.
//
// Substitui a apresentacao linha a linha de `Compositor::present()` (v1.3)
// por uma apresentacao POR LADRILHOS (tiles) dimensionados pela cache L1d
// detectada, com prefetch do proximo ladrilho e copia so do que mudou.
// A saida e BIT A BIT IDENTICA a do present() da v1.3: os testes comparam
// contra uma referencia escalar linha a linha e exigem igualdade total.
//
// Por que ladrilhos: o present() da v1.3 varre a linha inteira (ate 3840
// px = 15 KiB por linha) e compara backbuffer com shadow em faixas
// longas; com telas grandes a linha nao cabe na L1d e cada passada
// rebusca os mesmos dados. Um ladrilho de 64x32 px (8 KiB) cabe com folga
// na L1d (32 KiB tipico) junto com o shadow do mesmo ladrilho, e o
// prefetch traz o proximo ladrilho enquanto o atual e copiado. O tamanho
// do ladrilho vem de CacheParams — que o integrador preenche a partir de
// cache::topology() (modulo impl-cache) — e nunca de um valor chutado:
// sem topologia detectada usa-se o padrao conservador (L1d 32 KiB,
// linha 64 B), o mesmo que o kernel ja usa como fallback.
//
// Semantica (identica a v1.3, so muda a ordem e o tamanho das copias):
//   * src = backbuffer (0xFFRRGGBB), dst = VRAM linear, shadow = o que
//     foi apresentado da ultima vez. Sem shadow (nullptr) copia tudo.
//   * Para cada ladrilho: compara src com shadow; se igual, pula o
//     ladrilho inteiro (sem tocar na VRAM); se diferente, copia so os
//     intervalos alterados de cada linha do ladrilho (first/last diff) e
//     atualiza o shadow nesses intervalos.
//   * swap_rb: framebuffer RGBX (troca R e B durante a copia), como em
//     pix::vram_copy. Sem swap, copia direta.
//   * Rotacao: NAO tratada aqui. O present() com rotacao (present_rotated)
//     continua existindo; present_tiles() e para o caminho sem rotacao
//     (rot_ == 0), que e o caso comum. Chamar com rotacao ativa e erro do
//     chamador — o integrador deve despachar antes (ver INTEGRACAO.md).
//   * Escritas na VRAM: somente acessos de 32/64 bits naturalmente
//     alinhados, por ponteiros volatile (como pix::vram_copy). Um acesso
//     vetorial desalinhado gera Alignment Fault em memoria Device no ARM.
//     Por isso NAO ha store AVX/SSE direto na VRAM aqui: o SIMD fica nas
//     comparacoes e misturas em RAM (pix::), e a copia para a VRAM usa
//     64 bits. O ganho vem do ladrilho + prefetch + pulo de ladrilhos
//     iguais, nao de vetorizar a escrita na VRAM.
//
// Freestanding: so "../include/types.hpp". Sem headers da std.
#include "../include/types.hpp"

namespace accel {

struct CacheParams {
    uint32_t l1d_bytes = 32 * 1024; // padrao conservador quando nao detectado
    uint32_t l2_bytes = 0;          // 0 = desconhecido (nao usado aqui)
    uint32_t l3_bytes = 0;          // 0 = desconhecido (nao usado aqui)
    uint32_t line_bytes = 64;       // padrao conservador quando nao detectado
};

struct Tile {
    uint32_t w = 64; // pixels por linha do ladrilho
    uint32_t h = 32; // linhas do ladrilho
};

// Dimensiona o ladrilho a partir da L1d detectada. Regra: o ladrilho
// (src + shadow, 2 fluxos de 4 B/px) deve caber em metade da L1d, para
// sobrar espaco para a linha do dst e o codigo; o numero de pixels e
// limitado a [1024, 16384] e a largura e multipla da linha de cache.
// Ex.: L1d 32 KiB -> 64x32 px (8 KiB); L1d 48 KiB -> 64x48 px (12 KiB);
// L1d 256 KiB (fallback improvavel) -> 128x128 px (64 KiB). A largura e
// 64 px (128 px quando a area passa de 8 KiB) e a altura e area/largura,
// limitada a [16, 128] e arredondada para multiplo de 8.
// Funcao pura: testavel no host sem CPUID.
inline Tile tile_for_cache(const CacheParams& p) {
    uint32_t l1d = p.l1d_bytes ? p.l1d_bytes : 32 * 1024;
    uint32_t line = p.line_bytes ? p.line_bytes : 64;
    if (line < 32 || line > 128) line = 64;
    uint32_t px_per_line = line / 4; // pixels por linha de cache
    uint32_t area = l1d / 16;        // px: 2 fluxos * 4 B/px, metade da L1d
    if (area < 1024) area = 1024;
    if (area > 16384) area = 16384;
    uint32_t w = 64;
    if (w < px_per_line) w = px_per_line;
    if (area >= 8192 && w < 128) w = 128; // area grande: ladrilho mais largo
    uint32_t h = area / w;
    if (h < 16) h = 16;
    if (h > 128) h = 128;
    // Arredonda a altura para multiplo de 8 (linhas de 8 em 8).
    h = (h / 8) * 8;
    if (h < 8) h = 8;
    return Tile{w, h};
}

// Distancia de prefetch em linhas de cache: 256 B a frente, em passos da
// linha DETECTADA (p.line_bytes): 4 linhas com linha de 64 B, 8 com 32 B,
// 2 com 128 B. Antes retornava 4 fixo e ignorava o parametro; a distancia
// em bytes continua 256 B — so o numero de linhas muda com a linha real.
// Heuristica documentada, nao medida por modelo: o suficiente para cobrir
// a latencia da RAM sem poluir a L1d.
inline uint32_t prefetch_lines(const CacheParams& p) {
    uint32_t line = p.line_bytes;
    if (line < 32 || line > 128) line = 64;
    return 256 / line;
}

inline void prefetch(const void* ptr) {
#if defined(__x86_64__) || defined(__aarch64__) || defined(__arm__) || defined(__riscv)
    if (ptr) __builtin_prefetch(ptr, 0, 3);
#else
    (void)ptr;
#endif
}

struct Rect {
    int32_t x = 0, y = 0, w = 0, h = 0;
    bool empty() const { return w <= 0 || h <= 0; }
    Rect intersect(const Rect& o) const {
        int32_t x0 = x > o.x ? x : o.x, y0 = y > o.y ? y : o.y;
        int32_t x1 = (x + w) < (o.x + o.w) ? (x + w) : (o.x + o.w);
        int32_t y1 = (y + h) < (o.y + o.h) ? (y + h) : (o.y + o.h);
        if (x1 <= x0 || y1 <= y0) return Rect{};
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }
    // Une dois retangulos (caixa envolvente). Usado na coalescencia.
    Rect unite(const Rect& o) const {
        if (empty()) return o;
        if (o.empty()) return *this;
        int32_t x0 = x < o.x ? x : o.x, y0 = y < o.y ? y : o.y;
        int32_t x1 = (x + w) > (o.x + o.w) ? (x + w) : (o.x + o.w);
        int32_t y1 = (y + h) > (o.y + o.h) ? (y + h) : (o.y + o.h);
        return Rect{x0, y0, x1 - x0, y1 - y0};
    }
    bool overlaps_or_adjacent(const Rect& o) const {
        return x <= o.x + o.w && o.x <= x + w && y <= o.y + o.h && o.y <= y + h;
    }
};

// ------------------------------------------------------------------ lista suja
// Lista de retangulos sujos com coalescencia: retangulos que se tocam ou
// se sobrepoem viram um so (evita reenviar a mesma area duas vezes ao
// virtio-gpu). Maximo 32 — acima disso o chamador deve apresentar o
// quadro inteiro (present_full). Uso: o compositor marca as areas
// desenhadas desde o ultimo present() e entrega a lista a present_rects()
// (virtio-gpu) ou a present_tiles() (GOP).
struct DirtyList {
    static constexpr int MAX = 32;
    Rect rects[MAX]{};
    int count = 0;

    void clear() { count = 0; }
    // Adiciona um retangulo ja cortado para a tela. Retangulos vazios sao
    // ignorados. Quando a lista esta cheia, funde tudo no retangulo
    // envolvente (nunca perde area suja, so perde precisao).
    void add(const Rect& r, int32_t screen_w, int32_t screen_h) {
        Rect c = r.intersect(Rect{0, 0, screen_w, screen_h});
        if (c.empty()) return;
        for (int i = 0; i < count; ++i) {
            if (rects[i].overlaps_or_adjacent(c)) {
                rects[i] = rects[i].unite(c);
                // Uma fusao pode ter criado nova adjacencia: repete.
                for (int j = 0; j < count; ++j) {
                    if (j != i && rects[i].overlaps_or_adjacent(rects[j])) {
                        rects[i] = rects[i].unite(rects[j]);
                        rects[j] = rects[--count];
                        --j;
                    }
                }
                return;
            }
        }
        if (count < MAX) {
            rects[count++] = c;
        } else {
            // Lista cheia: funde tudo no envolvente (conservador, correto).
            Rect all = rects[0];
            for (int i = 1; i < count; ++i) all = all.unite(rects[i]);
            all = all.unite(c);
            rects[0] = all;
            count = 1;
        }
    }
    // Area total coberta (soma, sem descontar sobreposicao — e um teto).
    int64_t covered_area() const {
        int64_t a = 0;
        for (int i = 0; i < count; ++i) a += static_cast<int64_t>(rects[i].w) * rects[i].h;
        return a;
    }
};

// ------------------------------------------------------------------ estatisticas
struct PresentStats {
    uint32_t tiles_total = 0;    // ladrilhos varridos
    uint32_t tiles_skipped = 0;  // ladrilhos iguais ao shadow (sem copia)
    uint32_t tiles_copied = 0;   // ladrilhos com ao menos um pixel alterado
    uint32_t rows_copied = 0;    // linhas com ao menos um pixel alterado
    uint64_t pixels_copied = 0;  // pixels efetivamente escritos na VRAM
    uint64_t pixels_total = 0;   // pixels da area apresentada
};

// ------------------------------------------------------------------ copia
inline uint32_t swap_rb(uint32_t p) {
    return (p & 0xFF00FF00u) | ((p >> 16) & 0xFFu) | ((p & 0xFFu) << 16);
}

// Copia `n` pixels src -> dst (volatile, 32/64 bits alinhados) com troca
// R/B opcional. Semelhante a pix::vram_copy, mas sem depender de pixel_ops.
inline void copy_row(volatile uint32_t* dst, const uint32_t* src, size_t n, bool swap) {
    if (n == 0) return;
    uintptr_t addr = reinterpret_cast<uintptr_t>(dst);
    if (addr & 7) {
        uint32_t v = *src++;
        *dst = swap ? swap_rb(v) : v;
        ++dst;
        --n;
        addr += 4;
    }
    auto* d64 = reinterpret_cast<volatile uint64_t*>(addr);
    if (!swap) {
        while (n >= 2) {
            *d64++ = static_cast<uint64_t>(src[0]) | (static_cast<uint64_t>(src[1]) << 32);
            src += 2;
            n -= 2;
        }
        if (n) *reinterpret_cast<volatile uint32_t*>(d64) = *src;
    } else {
        while (n >= 2) {
            uint32_t lo = swap_rb(src[0]), hi = swap_rb(src[1]);
            *d64++ = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
            src += 2;
            n -= 2;
        }
        if (n) *reinterpret_cast<volatile uint32_t*>(d64) = swap_rb(*src);
    }
}

// Primeiro indice em que a != b (ou n). Versao escalar de referencia —
// usada aqui para nao depender de pixel_ops; o caminho rapido (AVX2/SSE2)
// ja existe em pix::first_diff e pode substituir esta funcao na arvore
// integrada sem mudar a semantica (mesmo resultado, mesma ordem).
inline size_t first_diff(const uint32_t* a, const uint32_t* b, size_t n) {
    size_t i = 0;
    // Compara de 2 em 2 (64 bits) quando possivel; o resto, pixel a pixel.
    while (i + 2 <= n) {
        uint64_t x = static_cast<uint64_t>(a[i]) | (static_cast<uint64_t>(a[i + 1]) << 32);
        uint64_t y = static_cast<uint64_t>(b[i]) | (static_cast<uint64_t>(b[i + 1]) << 32);
        if (x != y) break;
        i += 2;
    }
    while (i < n && a[i] == b[i]) ++i;
    return i;
}

inline size_t last_diff(const uint32_t* a, const uint32_t* b, size_t first, size_t n) {
    size_t last = n;
    while (last > first && a[last - 1] == b[last - 1]) --last;
    return last;
}

// ------------------------------------------------------------------ present
// Apresenta SOMENTE os ladrilhos que tocam a DirtyList (caminho rapido).
// E aqui que o ladrilho ganha: em vez de varrer o quadro inteiro
// comparando src com shadow (o que present_tiles() faz, com custo
// parecido ao da referencia linear — medido no host, ver TESTES.md), o
// compositor marca as areas desenhadas desde o ultimo present() e so
// visita os ladrilhos sujos. Um retangulo 200x100 sujo toca no maximo
// 4x4 = 16 ladrilhos de 64x32, em vez dos 1020 do quadro 1920x1080.
// Ladrilhos tocados por mais de um retangulo sao visitados uma so vez
// (deduplicacao por intersecao com os retangulos anteriores — sem
// bitmap, sem teto de ladrilhos).
// Dentro de cada ladrilho a semantica e a mesma de present_tiles()
// (compara com o shadow, copia so o intervalo alterado, atualiza o
// shadow). `stats` pode ser nullptr. Lista vazia nao e erro: devolve
// true sem copiar nada. Devolve false so com ponteiros invalidos.
// [v2.2-DRIVERS] O teto de 4096 ladrilhos da v2.1 foi REMOVIDO: um
// quadro 4K tem 60x68 = 4.080 ladrilhos de 64x32 e um 8K tem
// 120x135 = 16.200 — a funcao recusava os dois (`return false`).
// (Correcao 2026-12-06: o comentario anterior dizia 60x135 = 8.100
// para 4K, conta errada — 2160/32 = 67,5 -> 68 linhas de ladrilhos.)
// A deduplicacao por bitmap de 4096 bits foi trocada pela checagem
// de intersecao com os retangulos sujos anteriores (no maximo 32,
// ja coalescidos pela DirtyList): um ladrilho so e visitado uma vez,
// em qualquer resolucao, sem alocacao e sem teto.
inline bool present_dirty_tiles(uint32_t* dst, uint32_t* shadow, const uint32_t* src,
                                int32_t width, int32_t height, int32_t pitch,
                                const CacheParams& params, bool swap_rb_flag,
                                const DirtyList& dirty, PresentStats* stats) {
    if (!dst || !src || width <= 0 || height <= 0 || pitch < width) return false;
    if (dirty.count <= 0) return true; // nada sujo: nada a copiar
    Tile tile = tile_for_cache(params);
    const int32_t tw = static_cast<int32_t>(tile.w), th = static_cast<int32_t>(tile.h);
    const int32_t tiles_x = (width + tw - 1) / tw;
    const int32_t tiles_y = (height + th - 1) / th;
    // [v2.2-DRIVERS] Sem teto de ladrilhos e sem bitmap de visitados:
    // 4K (4.080 ladrilhos) e 8K (16.200) passam aqui. A deduplicacao
    // usa a DirtyList: um ladrilho ja visitado e aquele que toca um
    // retangulo sujo ANTERIOR a `r` (os retangulos sao coalescidos e
    // nao se sobrepoem, mas dois retangulos disjuntos podem dividir
    // um ladrilho — e esse caso que a checagem abaixo cobre).
    PresentStats st{};
    st.pixels_total = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    for (int r = 0; r < dirty.count; ++r) {
        const Rect& dr = dirty.rects[r];
        int32_t tx0 = dr.x / tw, ty0 = dr.y / th;
        int32_t tx1 = (dr.x + dr.w - 1) / tw, ty1 = (dr.y + dr.h - 1) / th;
        if (tx0 < 0) tx0 = 0;
        if (ty0 < 0) ty0 = 0;
        if (tx1 >= tiles_x) tx1 = tiles_x - 1;
        if (ty1 >= tiles_y) ty1 = tiles_y - 1;
        for (int32_t ty = ty0; ty <= ty1; ++ty) {
            for (int32_t tx = tx0; tx <= tx1; ++tx) {
                int32_t x0 = tx * tw, y0 = ty * th;
                int32_t cols = width - x0 < tw ? width - x0 : tw;
                int32_t rows = height - y0 < th ? height - y0 : th;
                Rect tile_rect{x0, y0, cols, rows};
                bool seen = false;
                for (int j = 0; j < r; ++j) {
                    if (!tile_rect.intersect(dirty.rects[j]).empty()) { seen = true; break; }
                }
                if (seen) continue;
                ++st.tiles_total;
                bool dirty_tile = false;
                if (!shadow) {
                    dirty_tile = true;
                } else {
                    for (int32_t y = 0; y < rows && !dirty_tile; ++y) {
                        const uint32_t* s = src + static_cast<size_t>(y0 + y) * width + x0;
                        const uint32_t* sh = shadow + static_cast<size_t>(y0 + y) * width + x0;
                        if (first_diff(s, sh, static_cast<size_t>(cols)) < static_cast<size_t>(cols))
                            dirty_tile = true;
                    }
                }
                if (!dirty_tile) { ++st.tiles_skipped; continue; }
                ++st.tiles_copied;
                for (int32_t y = 0; y < rows; ++y) {
                    const uint32_t* s = src + static_cast<size_t>(y0 + y) * width + x0;
                    uint32_t* d = dst + static_cast<size_t>(y0 + y) * pitch + x0;
                    size_t first = 0, last = static_cast<size_t>(cols);
                    if (shadow) {
                        const uint32_t* sh = shadow + static_cast<size_t>(y0 + y) * width + x0;
                        first = first_diff(s, sh, static_cast<size_t>(cols));
                        if (first >= static_cast<size_t>(cols)) continue;
                        last = last_diff(s, sh, first, static_cast<size_t>(cols));
                    }
                    copy_row(d + first, s + first, last - first, swap_rb_flag);
                    if (shadow) {
                        uint32_t* sh = shadow + static_cast<size_t>(y0 + y) * width + x0;
                        memcpy(sh + first, s + first, (last - first) * 4);
                    }
                    ++st.rows_copied;
                    st.pixels_copied += last - first;
                }
            }
        }
    }
    if (stats) *stats = st;
    return true;
}

// Apresenta o quadro inteiro por ladrilhos. `dst` e a VRAM linear
// (stride = `pitch` px), `src` e o backbuffer (stride = width) e `shadow`
// e o quadro apresentado anteriormente (stride = width) ou nullptr (copia
// tudo, como na primeira apresentacao da v1.3). `stats` pode ser nullptr.
// Sem rotacao: o chamador despacha present_rotated() quando rot_ != 0.
// Devolve false so quando os ponteiros sao invalidos ou a area e vazia.
// NOTA DE DESEMPENHO (medido no host, ver TESTES.md): varrer o quadro
// inteiro por ladrilhos custa o mesmo — ou um pouco mais — que a
// referencia linear, porque a comparacao e limitada pela banda de memoria
// e o acesso linear favorece o prefetcher do hardware. O ganho do
// ladrilho esta em present_dirty_tiles(): so visitar os ladrilhos sujos.
// Use present_tiles() como fallback quando nao houver DirtyList.
inline bool present_tiles(uint32_t* dst, uint32_t* shadow, const uint32_t* src,
                          int32_t width, int32_t height, int32_t pitch,
                          const CacheParams& params, bool swap_rb_flag,
                          PresentStats* stats) {
    if (!dst || !src || width <= 0 || height <= 0 || pitch < width) return false;
    Tile tile = tile_for_cache(params);
    PresentStats st{};
    st.pixels_total = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    const int32_t tw = static_cast<int32_t>(tile.w), th = static_cast<int32_t>(tile.h);
    for (int32_t ty = 0; ty < height; ty += th) {
        int32_t rows = height - ty < th ? height - ty : th;
        // Prefetch do proximo ladrilho (src + shadow) enquanto o atual e copiado.
        if (ty + th < height) {
            const uint32_t* next_src = src + static_cast<size_t>(ty + th) * width;
            prefetch(next_src);
            if (shadow) prefetch(shadow + static_cast<size_t>(ty + th) * width);
        }
        for (int32_t tx = 0; tx < width; tx += tw) {
            int32_t cols = width - tx < tw ? width - tx : tw;
            ++st.tiles_total;
            bool dirty = false;
            if (!shadow) {
                dirty = true;
            } else {
                // O ladrilho esta sujo se alguma linha tiver diferenca.
                for (int32_t y = 0; y < rows && !dirty; ++y) {
                    const uint32_t* s = src + static_cast<size_t>(ty + y) * width + tx;
                    const uint32_t* sh = shadow + static_cast<size_t>(ty + y) * width + tx;
                    if (first_diff(s, sh, static_cast<size_t>(cols)) < static_cast<size_t>(cols))
                        dirty = true;
                }
            }
            if (!dirty) { ++st.tiles_skipped; continue; }
            ++st.tiles_copied;
            for (int32_t y = 0; y < rows; ++y) {
                const uint32_t* s = src + static_cast<size_t>(ty + y) * width + tx;
                uint32_t* d = dst + static_cast<size_t>(ty + y) * pitch + tx;
                size_t first = 0, last = static_cast<size_t>(cols);
                if (shadow) {
                    const uint32_t* sh = shadow + static_cast<size_t>(ty + y) * width + tx;
                    first = first_diff(s, sh, static_cast<size_t>(cols));
                    if (first >= static_cast<size_t>(cols)) continue;
                    last = last_diff(s, sh, first, static_cast<size_t>(cols));
                }
                copy_row(d + first, s + first, last - first, swap_rb_flag);
                if (shadow) {
                    uint32_t* sh = shadow + static_cast<size_t>(ty + y) * width + tx;
                    memcpy(sh + first, s + first, (last - first) * 4);
                }
                ++st.rows_copied;
                st.pixels_copied += last - first;
            }
        }
    }
    if (stats) *stats = st;
    return true;
}

// Referencia escalar linha a linha (a mesma semantica do present() v1.3).
// Usada nos testes para provar que present_tiles() e bit a bit identica.
inline bool present_reference(uint32_t* dst, uint32_t* shadow, const uint32_t* src,
                              int32_t width, int32_t height, int32_t pitch,
                              bool swap_rb_flag, PresentStats* stats) {
    if (!dst || !src || width <= 0 || height <= 0 || pitch < width) return false;
    PresentStats st{};
    st.pixels_total = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
    for (int32_t y = 0; y < height; ++y) {
        const uint32_t* s = src + static_cast<size_t>(y) * width;
        uint32_t* d = dst + static_cast<size_t>(y) * pitch;
        if (!shadow) {
            copy_row(d, s, static_cast<size_t>(width), swap_rb_flag);
            ++st.rows_copied;
            st.pixels_copied += static_cast<uint64_t>(width);
            continue;
        }
        uint32_t* sh = shadow + static_cast<size_t>(y) * width;
        size_t first = first_diff(s, sh, static_cast<size_t>(width));
        if (first >= static_cast<size_t>(width)) continue;
        size_t last = last_diff(s, sh, first, static_cast<size_t>(width));
        copy_row(d + first, s + first, last - first, swap_rb_flag);
        memcpy(sh + first, s + first, (last - first) * 4);
        ++st.rows_copied;
        st.pixels_copied += last - first;
    }
    if (stats) *stats = st;
    return true;
}

// Formata o Tune + estatisticas para `sys` / bench (uma linha por campo).
inline void format_tune(const CacheParams& p, const PresentStats* st, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    Tile t = tile_for_cache(p);
    kstd::strcpy_safe(out, "Compositor: ladrilho ", cap);
    kstd::cat_u64(out, t.w, cap);
    kstd::strcat_safe(out, "x", cap);
    kstd::cat_u64(out, t.h, cap);
    kstd::strcat_safe(out, " px (L1d ", cap);
    kstd::cat_u64(out, p.l1d_bytes / 1024, cap);
    kstd::strcat_safe(out, " KiB, linha ", cap);
    kstd::cat_u64(out, p.line_bytes, cap);
    kstd::strcat_safe(out, " B)", cap);
    if (st) {
        kstd::strcat_safe(out, " — ladrilhos: ", cap);
        kstd::cat_u64(out, st->tiles_total, cap);
        kstd::strcat_safe(out, " varridos, ", cap);
        kstd::cat_u64(out, st->tiles_skipped, cap);
        kstd::strcat_safe(out, " pulados, ", cap);
        kstd::cat_u64(out, st->pixels_copied, cap);
        kstd::strcat_safe(out, " px copiados de ", cap);
        kstd::cat_u64(out, st->pixels_total, cap);
    }
}

} // namespace accel
