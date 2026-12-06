#pragma once
// Retoque de foto: remocao de manchas (inpainting), clone e olhos vermelhos.
//
// Algoritmos REAIS, classicos e documentados — sem rede neural:
//   * inpainting por difusao: preenchimento em ordem de distancia (marcha
//     rapida simplificada, a la Telea 2004) seguido de relaxacao de Laplace
//     (o pixel desconhecido vira a media dos vizinhos, com a borda conhecida
//     fixa). Bom para poeira, riscos finos e manchas pequenas. NAO sintetiza
//     textura: numa area grande vira um borrao suave, e isso e o esperado.
//     Para textura (grama, tecido, pele com poros) o correto seria
//     inpainting por exemplar (PatchMatch) — pendente, listado no
//     INTEGRACAO.md.
//   * clone: copia um disco de origem para o destino com borda suavizada
//     (feather por smoothstep); o classico carimbo do Photoshop.
//   * olhos vermelhos: deteccao por cor (vermelho muito acima de verde/azul)
//     com agrupamento por inundacao e correcao local por dessaturacao do
//     canal vermelho. Nao ha deteccao de rosto: o automatico procura
//     aglomerados com tamanho plausivel de pupila; o manual recebe a regiao.
#include "../../include/types.hpp"
#include "../kmath.hpp"
#include "../image.hpp"

namespace heal {

inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }
inline int32_t clamp_i(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---------------------------------------------------------------- inpainting
// mask: 1 byte por pixel (mesmo tamanho da imagem); 1 = desconhecido
// (a mancha a remover), 0 = conhecido. A imagem e alterada in-place apenas
// dentro da mascara. Retorna false se as dimensoes nao baterem ou se nao
// houver nenhum pixel conhecido (nada para difundir a partir de).
// Passos:
//   1. distancia de cada pixel desconhecido ate o conhecido mais proximo,
//      por BFS em 4 vizinhos (marcha rapida simplificada: a frente avanca
//      uma camada por vez, como no metodo de Telea);
//   2. preenchimento na ordem crescente de distancia: cada pixel vira a
//      media dos vizinhos ja conhecidos/preenchidos (o valor difundido vem
//      sempre da borda para dentro, sem "vazar" para alem da mancha);
//   3. relaxacao de Laplace: 8 passadas de Jacobi restritas a regiao,
//      com os pixels conhecidos fixos (condicao de Dirichlet), o que
//      suaviza o gradiente e tira o aspecto de "casca de cebola".
inline bool inpaint(img::Image& im, const uint8_t* mask, int32_t passes = 8) {
    if (!im.px || !mask || im.w <= 0 || im.h <= 0) return false;
    int32_t w = im.w, h = im.h;
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    size_t unknown = 0, known = 0;
    for (size_t i = 0; i < n; ++i) (mask[i] ? unknown : known)++;
    if (!unknown || !known) return false;
    if (passes < 0) passes = 0;
    if (passes > 64) passes = 64;

    float* buf = static_cast<float*>(kmalloc(sizeof(float) * 3 * n));
    int32_t* dist = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * n));
    int32_t* queue = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * n));
    if (!buf || !dist || !queue) { if (buf) kfree(buf); if (dist) kfree(dist); if (queue) kfree(queue); return false; }
    for (size_t i = 0; i < n; ++i) {
        uint32_t px = im.px[i];
        buf[i * 3] = static_cast<float>((px >> 16) & 255);
        buf[i * 3 + 1] = static_cast<float>((px >> 8) & 255);
        buf[i * 3 + 2] = static_cast<float>(px & 255);
        dist[i] = mask[i] ? -1 : 0;
    }
    // BFS: distancia em camadas a partir de todo pixel conhecido.
    size_t qh = 0, qt = 0;
    for (size_t i = 0; i < n; ++i) if (dist[i] == 0) queue[qt++] = static_cast<int32_t>(i);
    int32_t maxd = 0;
    while (qh < qt) {
        int32_t cur = queue[qh++];
        int32_t cx = cur % w, cy = cur / w;
        static const int8_t DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
        for (int k = 0; k < 4; ++k) {
            int32_t nx = cx + DX[k], ny = cy + DY[k];
            if (nx < 0 || nx >= w || ny < 0 || ny >= h) continue;
            size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
            if (dist[ni] < 0) {
                dist[ni] = dist[static_cast<size_t>(cur)] + 1;
                if (dist[ni] > maxd) maxd = dist[ni];
                queue[qt++] = static_cast<int32_t>(ni);
            }
        }
    }
    // Preenchimento por camada de distancia crescente.
    for (int32_t d = 1; d <= maxd; ++d) {
        for (size_t qi = 0; qi < qt; ++qi) {
            size_t i = static_cast<size_t>(queue[qi]);
            if (dist[i] != d) continue;
            int32_t cx = static_cast<int32_t>(i) % w, cy = static_cast<int32_t>(i) / w;
            float acc[3] = {0, 0, 0};
            int cnt = 0;
            static const int8_t DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                int32_t nx = cx + DX[k], ny = cy + DY[k];
                if (nx < 0 || nx >= w || ny < 0 || ny >= h) continue;
                size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                if (dist[ni] >= 0 && dist[ni] < d) { for (int c = 0; c < 3; ++c) acc[c] += buf[ni * 3 + c]; ++cnt; }
            }
            if (cnt) { float inv = 1.0f / static_cast<float>(cnt); for (int c = 0; c < 3; ++c) buf[i * 3 + c] = acc[c] * inv; }
        }
    }
    // Relaxacao de Laplace (Jacobi) so dentro da mascara.
    float* tmp = static_cast<float*>(kmalloc(sizeof(float) * 3 * n));
    if (tmp) {
        for (int32_t pass = 0; pass < passes; ++pass) {
            for (size_t i = 0; i < 3 * n; ++i) tmp[i] = buf[i];
            for (int32_t y = 0; y < h; ++y) {
                for (int32_t x = 0; x < w; ++x) {
                    size_t i = static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x);
                    if (!mask[i]) continue;
                    float acc[3] = {0, 0, 0};
                    int cnt = 0;
                    static const int8_t DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
                    for (int k = 0; k < 4; ++k) {
                        int32_t nx = x + DX[k], ny = y + DY[k];
                        if (nx < 0 || nx >= w || ny < 0 || ny >= h) continue;
                        size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(w) + static_cast<size_t>(nx);
                        for (int c = 0; c < 3; ++c) acc[c] += tmp[ni * 3 + c];
                        ++cnt;
                    }
                    if (cnt) { float inv = 1.0f / static_cast<float>(cnt); for (int c = 0; c < 3; ++c) buf[i * 3 + c] = acc[c] * inv; }
                }
            }
        }
        kfree(tmp);
    }
    for (size_t i = 0; i < n; ++i) {
        if (!mask[i]) continue;
        uint32_t r = static_cast<uint32_t>(clampf(buf[i * 3], 0, 255) + 0.5f);
        uint32_t g = static_cast<uint32_t>(clampf(buf[i * 3 + 1], 0, 255) + 0.5f);
        uint32_t b = static_cast<uint32_t>(clampf(buf[i * 3 + 2], 0, 255) + 0.5f);
        im.px[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    kfree(buf); kfree(dist); kfree(queue);
    return true;
}

// --------------------------------------------------------------------- clone
// Carimbo: copia o disco de raio `radius` centrado em (sx, sy) para o disco
// centrado em (cx, cy). feather 0..100 suaviza a borda do disco (smoothstep
// nos ultimos feather% do raio). Pixels de origem fora da imagem sao presos
// a borda (clamp); o destino fora da imagem e ignorado.
inline void clone_stamp(img::Image& im, int32_t cx, int32_t cy, int32_t sx, int32_t sy, int32_t radius, float feather = 50) {
    if (!im.px || radius <= 0) return;
    feather = clampf(feather, 0, 100) / 100.0f;
    float inner = static_cast<float>(radius) * (1.0f - feather);
    if (inner < 0) inner = 0;
    for (int32_t dy = -radius; dy <= radius; ++dy) {
        for (int32_t dx = -radius; dx <= radius; ++dx) {
            float d = static_cast<float>(kmath::sqrt(static_cast<double>(dx * dx + dy * dy)));
            if (d > static_cast<float>(radius)) continue;
            int32_t tx = cx + dx, ty = cy + dy;
            if (tx < 0 || tx >= im.w || ty < 0 || ty >= im.h) continue;
            float a = d <= inner ? 1.0f : 1.0f - (d - inner) / (static_cast<float>(radius) - inner + 1e-6f);
            a = a * a * (3 - 2 * a);   // smoothstep
            int32_t ox = clamp_i(sx + dx, 0, im.w - 1), oy = clamp_i(sy + dy, 0, im.h - 1);
            uint32_t src = im.px[static_cast<size_t>(oy) * static_cast<size_t>(im.w) + static_cast<size_t>(ox)];
            uint32_t dst = im.px[static_cast<size_t>(ty) * static_cast<size_t>(im.w) + static_cast<size_t>(tx)];
            uint32_t out = 0xFF000000u;
            for (int c = 0; c < 3; ++c) {
                int s = static_cast<int>((src >> (16 - 8 * c)) & 255), t = static_cast<int>((dst >> (16 - 8 * c)) & 255);
                int v = static_cast<int>(t + a * static_cast<float>(s - t) + 0.5f);
                out |= static_cast<uint32_t>(clamp_i(v, 0, 255)) << (16 - 8 * c);
            }
            im.px[static_cast<size_t>(ty) * static_cast<size_t>(im.w) + static_cast<size_t>(tx)] = out;
        }
    }
}

// ---------------------------------------------------------------- olhos vermelhos
// 0 = nao e olho vermelho; 1 = vermelho puro de flash. Um pixel de olho
// vermelho tem R alto e R bem acima de G e B ao mesmo tempo.
inline float red_eye_score(uint8_t r, uint8_t g, uint8_t b) {
    int mx = g > b ? g : b;
    if (r < 90 || r - mx < 40) return 0;
    float s = static_cast<float>(r - mx - 40) / 80.0f;
    return clampf(s, 0, 1);
}

// Corrige os olhos vermelhos dentro da elipse (x, y, w, h) em coordenadas de
// pixel. Para cada pixel com escore > 0.25: o vermelho vira a media de verde
// e azul (a pupila volta a ser cinza escura) e o brilho cai um pouco, na
// proporcao do escore — o resto da elipse nao e tocado. Retorna quantos
// pixels foram corrigidos.
inline int fix_red_eye(img::Image& im, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!im.px || w <= 0 || h <= 0) return 0;
    float rx = static_cast<float>(w) * 0.5f, ry = static_cast<float>(h) * 0.5f;
    float ccx = static_cast<float>(x) + rx, ccy = static_cast<float>(y) + ry;
    int fixed = 0;
    for (int32_t yy = y; yy < y + h; ++yy) {
        if (yy < 0 || yy >= im.h) continue;
        for (int32_t xx = x; xx < x + w; ++xx) {
            if (xx < 0 || xx >= im.w) continue;
            float dx = (static_cast<float>(xx) + 0.5f - ccx) / rx, dy = (static_cast<float>(yy) + 0.5f - ccy) / ry;
            if (dx * dx + dy * dy > 1.0f) continue;
            size_t i = static_cast<size_t>(yy) * static_cast<size_t>(im.w) + static_cast<size_t>(xx);
            uint32_t px = im.px[i];
            uint8_t r = static_cast<uint8_t>((px >> 16) & 255), g = static_cast<uint8_t>((px >> 8) & 255), b = static_cast<uint8_t>(px & 255);
            float s = red_eye_score(r, g, b);
            if (s <= 0.25f) continue;
            float gray = (static_cast<float>(g) + static_cast<float>(b)) * 0.5f;
            float dark = 1.0f - 0.15f * s;   // o flash estoura a pupila: escurece um pouco
            uint32_t nr = static_cast<uint32_t>(clampf(lerpf(static_cast<float>(r), gray, s) * dark, 0, 255) + 0.5f);
            uint32_t ng = static_cast<uint32_t>(clampf(static_cast<float>(g) * dark, 0, 255) + 0.5f);
            uint32_t nb = static_cast<uint32_t>(clampf(static_cast<float>(b) * dark, 0, 255) + 0.5f);
            im.px[i] = 0xFF000000u | (nr << 16) | (ng << 8) | nb;
            ++fixed;
        }
    }
    return fixed;
}

// Automatico: varre a imagem, agrupa pixels com escore > 0.5 por inundacao
// (4 vizinhos) e corrige cada grupo com 3..400 pixels e caixa delimitadora
// de ate 48x48 (tamanho plausivel de pupila com flash). Retorna o numero de
// regioes corrigidas. Sem deteccao de rosto: um objeto vermelho pequeno e
// saturado (ex.: luz traseira, brinquedo) pode ser corrigido por engano —
// por isso o app oferece tambem a correcao manual por elipse.
inline int fix_red_eye_auto(img::Image& im) {
    if (!im.px || im.w <= 0 || im.h <= 0) return 0;
    size_t n = static_cast<size_t>(im.w) * static_cast<size_t>(im.h);
    uint8_t* seen = static_cast<uint8_t*>(kmalloc(n));
    int32_t* stack = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * n));
    if (!seen || !stack) { if (seen) kfree(seen); if (stack) kfree(stack); return 0; }
    for (size_t i = 0; i < n; ++i) seen[i] = 0;
    int fixed_regions = 0;
    for (int32_t y = 0; y < im.h; ++y) {
        for (int32_t x = 0; x < im.w; ++x) {
            size_t i = static_cast<size_t>(y) * static_cast<size_t>(im.w) + static_cast<size_t>(x);
            if (seen[i]) continue;
            uint32_t px = im.px[i];
            if (red_eye_score(static_cast<uint8_t>((px >> 16) & 255), static_cast<uint8_t>((px >> 8) & 255), static_cast<uint8_t>(px & 255)) <= 0.5f) { seen[i] = 1; continue; }
            // Inundacao do grupo.
            size_t sp = 0;
            stack[sp++] = static_cast<int32_t>(i);
            seen[i] = 1;
            int32_t x0 = x, x1 = x, y0 = y, y1 = y;
            size_t count = 0;
            while (sp) {
                int32_t cur = stack[--sp];
                ++count;
                int32_t cx = cur % im.w, cy = cur / im.w;
                if (cx < x0) x0 = cx;
                if (cx > x1) x1 = cx;
                if (cy < y0) y0 = cy;
                if (cy > y1) y1 = cy;
                static const int8_t DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
                for (int k = 0; k < 4; ++k) {
                    int32_t nx = cx + DX[k], ny = cy + DY[k];
                    if (nx < 0 || nx >= im.w || ny < 0 || ny >= im.h) continue;
                    size_t ni = static_cast<size_t>(ny) * static_cast<size_t>(im.w) + static_cast<size_t>(nx);
                    if (seen[ni]) continue;
                    seen[ni] = 1;
                    uint32_t q = im.px[ni];
                    if (red_eye_score(static_cast<uint8_t>((q >> 16) & 255), static_cast<uint8_t>((q >> 8) & 255), static_cast<uint8_t>(q & 255)) > 0.5f)
                        stack[sp++] = static_cast<int32_t>(ni);
                }
            }
            if (count >= 3 && count <= 400 && (x1 - x0 + 1) <= 48 && (y1 - y0 + 1) <= 48) {
                if (fix_red_eye(im, x0, y0, x1 - x0 + 1, y1 - y0 + 1) > 0) ++fixed_regions;
            }
        }
    }
    kfree(seen); kfree(stack);
    return fixed_regions;
}

} // namespace heal
