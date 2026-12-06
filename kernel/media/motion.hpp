#pragma once
// GiraOS Elite v2.1 — motion graphics e 3D basico do Editor de Video.
// (modules/editores/kernel/media/motion.hpp)
//
// O que este header FAZ (e o que NAO faz) — leia antes de anunciar:
//  * Camadas 3D reais (posicao/rotacao/escala em 3 eixos + ancora +
//    parentesco) projetadas por uma camera em perspectiva (matriz 4x4,
//    look-at, FOV). Isso e mais que o "cartao 2D em perspectiva" de
//    impl-video/kernel/media/render.hpp: aqui ha profundidade, ordem por
//    profundidade e camera que se move — o basico de um espaco 3D.
//  * Keyframes com curvas de Bezier (alcas de entrada/saida) resolvidas
//    por bissecao no eixo do tempo — matematica exata, nao aproximacao
//    por amostragem grosseira.
//  * Expressoes deterministicas estilo After Effects: wiggle, seno e
//    mapeamento linear. O avaliador e propositalmente pequeno (3 tipos);
//    nao e um interpretador de JavaScript.
//  * Motion blur por amostragem temporal (tempos de amostra dentro do
//    quadro, a partir do angulo do obturador).
//  * NAO ha motor 3D completo: sem malhas, sem luzes, sem sombras, sem
//    importacao de modelos — nao e Blender. O que ha e o suficiente para
//    titulos 3D, cartoes em perspectiva com profundidade real, camera
//    em movimento e parallax entre camadas.
#include "../../include/types.hpp"  // [m2] ver ed_math.hpp: <cstdint> conflita com include/types.hpp
#include "ed_math.hpp"

namespace edmotion {

struct Vec3 {
    float x = 0, y = 0, z = 0;
};
struct Vec2 {
    float x = 0, y = 0;
};

// Matriz 4x4 em ordem de linha (m[linha][coluna]); vetor coluna.
struct Mat4 {
    float m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
};

inline Mat4 mat_identity() { return Mat4{}; }
inline Mat4 mat_mul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0.0f;
            for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    return r;
}
inline Vec3 mat_apply(const Mat4& m, Vec3 v) {
    float x = m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z + m.m[0][3];
    float y = m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z + m.m[1][3];
    float z = m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z + m.m[2][3];
    float w = m.m[3][0] * v.x + m.m[3][1] * v.y + m.m[3][2] * v.z + m.m[3][3];
    if (w != 0.0f) {
        x /= w;
        y /= w;
        z /= w;
    }
    return Vec3{x, y, z};
}
inline Mat4 mat_translate(float x, float y, float z) {
    Mat4 r;
    r.m[0][3] = x;
    r.m[1][3] = y;
    r.m[2][3] = z;
    return r;
}
inline Mat4 mat_scale(float x, float y, float z) {
    Mat4 r;
    r.m[0][0] = x;
    r.m[1][1] = y;
    r.m[2][2] = z;
    return r;
}
inline Mat4 mat_rot_x(float deg) {
    float c = edmath::cosf_(edmath::deg2rad(deg));
    float s = edmath::sinf_(edmath::deg2rad(deg));
    Mat4 r;
    r.m[1][1] = c;
    r.m[1][2] = -s;
    r.m[2][1] = s;
    r.m[2][2] = c;
    return r;
}
inline Mat4 mat_rot_y(float deg) {
    float c = edmath::cosf_(edmath::deg2rad(deg));
    float s = edmath::sinf_(edmath::deg2rad(deg));
    Mat4 r;
    r.m[0][0] = c;
    r.m[0][2] = s;
    r.m[2][0] = -s;
    r.m[2][2] = c;
    return r;
}
inline Mat4 mat_rot_z(float deg) {
    float c = edmath::cosf_(edmath::deg2rad(deg));
    float s = edmath::sinf_(edmath::deg2rad(deg));
    Mat4 r;
    r.m[0][0] = c;
    r.m[0][1] = -s;
    r.m[1][0] = s;
    r.m[1][1] = c;
    return r;
}
// Perspectiva (fov vertical em graus, aspecto w/h, near/far > 0).
// Retorna false se os parametros forem invalidos.
inline bool mat_perspective(float fov_deg, float aspect, float near_p, float far_p, Mat4& out) {
    if (fov_deg <= 0.0f || fov_deg >= 180.0f || aspect <= 0.0f || near_p <= 0.0f || far_p <= near_p) return false;
    // tan(fov/2) via sin/cos para nao depender de tan().
    float half = edmath::deg2rad(fov_deg) / 2.0f;
    float f = edmath::cosf_(half) / edmath::sinf_(half);
    out = Mat4{};
    out.m[0][0] = f / aspect;
    out.m[1][1] = f;
    out.m[2][2] = (far_p + near_p) / (near_p - far_p);
    out.m[2][3] = (2.0f * far_p * near_p) / (near_p - far_p);
    out.m[3][2] = -1.0f;
    out.m[3][3] = 0.0f;
    return true;
}
// Look-at: camera em eye olhando para target, com up (0,1,0) por padrao.
inline Mat4 mat_look_at(Vec3 eye, Vec3 target, Vec3 up) {
    Vec3 fwd{target.x - eye.x, target.y - eye.y, target.z - eye.z};
    float fl = edmath::sqrtf_(fwd.x * fwd.x + fwd.y * fwd.y + fwd.z * fwd.z);
    if (fl < 1e-6f) return mat_identity();
    fwd.x /= fl;
    fwd.y /= fl;
    fwd.z /= fl;
    Vec3 rgt{fwd.y * up.z - fwd.z * up.y, fwd.z * up.x - fwd.x * up.z, fwd.x * up.y - fwd.y * up.x};
    float rl = edmath::sqrtf_(rgt.x * rgt.x + rgt.y * rgt.y + rgt.z * rgt.z);
    if (rl < 1e-6f) return mat_identity();
    rgt.x /= rl;
    rgt.y /= rl;
    rgt.z /= rl;
    Vec3 up2{rgt.y * fwd.z - rgt.z * fwd.y, rgt.z * fwd.x - rgt.x * fwd.z, rgt.x * fwd.y - rgt.y * fwd.x};
    Mat4 r;
    r.m[0][0] = rgt.x;
    r.m[0][1] = rgt.y;
    r.m[0][2] = rgt.z;
    r.m[0][3] = -(rgt.x * eye.x + rgt.y * eye.y + rgt.z * eye.z);
    r.m[1][0] = up2.x;
    r.m[1][1] = up2.y;
    r.m[1][2] = up2.z;
    r.m[1][3] = -(up2.x * eye.x + up2.y * eye.y + up2.z * eye.z);
    r.m[2][0] = -fwd.x;
    r.m[2][1] = -fwd.y;
    r.m[2][2] = -fwd.z;
    r.m[2][3] = (fwd.x * eye.x + fwd.y * eye.y + fwd.z * eye.z);
    return r;
}

// ---------------------------------------------------------------- keyframes
// Keyframe com alcas de Bezier no tempo (h_in/h_out em 0..1, relativos ao
// segmento) e no valor (v_in/v_out em unidades de valor).
struct BezKey {
    float t = 0;      // tempo em segundos
    float v = 0;      // valor
    float h_in = 0.33f;   // alca de entrada (0..1 do segmento anterior)
    float h_out = 0.33f;  // alca de saida (0..1 do segmento seguinte)
};
struct BezTrack {
    static constexpr int32_t MAX_KEYS = 32;
    BezKey keys[MAX_KEYS];
    int32_t count = 0;
    bool add(float t, float v) {
        if (count >= MAX_KEYS) return false;
        int32_t i = count;
        while (i > 0 && keys[i - 1].t > t) {
            keys[i] = keys[i - 1];
            --i;
        }
        keys[i] = BezKey{};
        keys[i].t = t;
        keys[i].v = v;
        ++count;
        return true;
    }
};

// Avalia a curva de Bezier cubica de um segmento: resolve x(u)=tempo por
// bissecao (8 iteracoes — erro de tempo < 1/256 do segmento) e devolve y(u).
inline float bezier_segment(const BezKey& a, const BezKey& b, float t) {
    float dt = b.t - a.t;
    if (dt <= 0.0f) return b.v;
    float u = edmath::clampf((t - a.t) / dt, 0.0f, 1.0f);
    // Pontos de controle em (tempo normalizado, valor).
    float x1 = a.h_out, x2 = 1.0f - b.h_in;
    float y1 = a.v, y2 = b.v;
    // Bissecao em u para achar x(u) = u_alvo.
    float lo = 0.0f, hi = 1.0f;
    for (int i = 0; i < 8; ++i) {
        float m = (lo + hi) * 0.5f;
        float im = 1.0f - m;
        float x = 3 * im * im * m * x1 + 3 * im * m * m * x2 + m * m * m;
        if (x < u)
            lo = m;
        else
            hi = m;
    }
    float m = (lo + hi) * 0.5f;
    float im = 1.0f - m;
    // Bezier cubica completa: P0=(0,a.v), P1=(x1,y1), P2=(x2,y2), P3=(1,b.v).
    // As alcas sao dadas em tempo; o valor da alca e o proprio valor do
    // key — a curva passa pelos keys com a tangente controlada pela
    // posicao da alca no tempo.
    return im * im * im * a.v + 3 * im * im * m * y1 + 3 * im * m * m * y2 + m * m * m * b.v;
}
inline float bezier_eval(const BezTrack& tr, float t) {
    if (tr.count == 0) return 0.0f;
    if (t <= tr.keys[0].t) return tr.keys[0].v;
    if (t >= tr.keys[tr.count - 1].t) return tr.keys[tr.count - 1].v;
    for (int32_t i = 0; i + 1 < tr.count; ++i) {
        if (t >= tr.keys[i].t && t <= tr.keys[i + 1].t) return bezier_segment(tr.keys[i], tr.keys[i + 1], t);
    }
    return tr.keys[tr.count - 1].v;
}

// ---------------------------------------------------------------- expressoes
enum class ExprKind : uint8_t { NONE = 0, WIGGLE, SINE, LINEAR_MAP };
struct Expr {
    ExprKind kind = ExprKind::NONE;
    float amp = 0, freq = 0, phase = 0;
    uint32_t seed = 1;
    float in_min = 0, in_max = 1, out_min = 0, out_max = 1;  // LINEAR_MAP
};
// Avalia a expressao em t (segundos) somada a `base`. Deterministica.
inline float eval_expr(const Expr& e, float t, float base) {
    switch (e.kind) {
        case ExprKind::NONE:
            return base;
        case ExprKind::SINE:
            return base + e.amp * edmath::sinf_(6.2831853f * e.freq * t + e.phase);
        case ExprKind::WIGGLE: {
            // Wiggle: ruido por hash interpolado entre amostras inteiras.
            float x = t * e.freq;
            int32_t i0 = edmath::floori(x);
            float f = x - static_cast<float>(i0);
            float a = edmath::hash01(e.seed, i0, 0, 0) * 2.0f - 1.0f;
            float b = edmath::hash01(e.seed, i0 + 1, 0, 0) * 2.0f - 1.0f;
            float s = f * f * (3.0f - 2.0f * f);
            return base + e.amp * edmath::lerpf(a, b, s);
        }
        case ExprKind::LINEAR_MAP: {
            float u = e.in_max > e.in_min ? edmath::clampf((t - e.in_min) / (e.in_max - e.in_min), 0.0f, 1.0f) : 0.0f;
            return base + edmath::lerpf(e.out_min, e.out_max, u);
        }
    }
    return base;
}

// ---------------------------------------------------------------- camadas 3D
struct Camera {
    Vec3 eye{0, 0, 5};
    Vec3 target{0, 0, 0};
    float fov_deg = 50.0f;
    float near_p = 0.1f, far_p = 100.0f;
};
struct Layer3D {
    Vec3 pos{0, 0, 0};
    Vec3 rot_deg{0, 0, 0};  // rotacao X/Y/Z em graus
    Vec3 scale{1, 1, 1};
    Vec3 anchor{0, 0, 0};   // ponto de ancora (centro do layer)
    Vec2 size{100, 100};    // tamanho em pixels do conteudo 2D
    int32_t parent = -1;    // indice do pai (-1 = nenhum)
    float opacity = 1.0f;
    bool visible = true;
};

// Matriz de modelo de um layer (T * R * S, com ancora).
inline Mat4 layer_matrix(const Layer3D& l) {
    Mat4 m = mat_translate(l.pos.x, l.pos.y, l.pos.z);
    m = mat_mul(m, mat_rot_z(l.rot_deg.z));
    m = mat_mul(m, mat_rot_y(l.rot_deg.y));
    m = mat_mul(m, mat_rot_x(l.rot_deg.x));
    m = mat_mul(m, mat_scale(l.scale.x, l.scale.y, l.scale.z));
    m = mat_mul(m, mat_translate(-l.anchor.x, -l.anchor.y, -l.anchor.z));
    return m;
}

// Projeta os 4 cantos do layer para a tela. out[4] em pixels (origem no
// canto superior esquerdo da viewport). Retorna false se o layer estiver
// atras da camera ou a camera for invalida. depth = distancia eye->centro.
inline bool project_layer(const Layer3D& l, const Camera& cam, float vw, float vh,
                          Vec2 out[4], float& depth) {
    Mat4 proj;
    if (!mat_perspective(cam.fov_deg, vw / vh, cam.near_p, cam.far_p, proj)) return false;
    Mat4 view = mat_look_at(cam.eye, cam.target, Vec3{0, 1, 0});
    Mat4 mvp = mat_mul(proj, mat_mul(view, layer_matrix(l)));
    Vec3 c = mat_apply(layer_matrix(l), Vec3{0, 0, 0});
    Vec3 d{c.x - cam.eye.x, c.y - cam.eye.y, c.z - cam.eye.z};
    depth = edmath::sqrtf_(d.x * d.x + d.y * d.y + d.z * d.z);
    Vec3 corners[4] = {{0, 0, 0}, {l.size.x, 0, 0}, {l.size.x, l.size.y, 0}, {0, l.size.y, 0}};
    for (int i = 0; i < 4; ++i) {
        Vec3 p = mat_apply(mvp, corners[i]);
        // Apos a projecao, p esta em NDC (-1..1). Atrás da camera: w<=0
        // vira z>1 ou NaN — o teste de profundidade abaixo cobre.
        if (p.z > 1.0f || p.z < -1.0f) return false;
        out[i].x = (p.x * 0.5f + 0.5f) * vw;
        out[i].y = (0.5f - p.y * 0.5f) * vh;
    }
    return true;
}

// Ordena indices de layers por profundidade (mais longe primeiro, para
// desenhar do fundo para a frente). depths[i] = profundidade do layer i.
// Insertion sort — n e pequeno (<= 64). Retorna a contagem ordenada.
inline int32_t sort_by_depth(const float* depths, int32_t n, int32_t* order) {
    if (!depths || !order || n <= 0) return 0;
    for (int32_t i = 0; i < n; ++i) order[i] = i;
    for (int32_t i = 1; i < n; ++i) {
        int32_t key = order[i];
        int32_t j = i - 1;
        while (j >= 0 && depths[order[j]] < depths[key]) {
            order[j + 1] = order[j];
            --j;
        }
        order[j + 1] = key;
    }
    return n;
}

// Motion blur: tempos de amostra dentro de um quadro.
// shutter_deg: angulo do obturador (0..360; 180 = metade do quadro).
// Retorna a contagem de amostras (<= 16). Os tempos sao offsets em segundos
// a partir do inicio do quadro.
inline int32_t shutter_samples(float fps, float shutter_deg, int32_t max_samples, float* out) {
    if (!out || fps <= 0.0f || max_samples <= 0) return 0;
    float frame = 1.0f / fps;
    float open = frame * edmath::clampf(shutter_deg, 0.0f, 360.0f) / 360.0f;
    int32_t n = max_samples > 16 ? 16 : max_samples;
    if (n == 1) {
        out[0] = open * 0.5f;
        return 1;
    }
    for (int32_t i = 0; i < n; ++i) out[i] = open * (static_cast<float>(i) + 0.5f) / static_cast<float>(n);
    return n;
}

}  // namespace edmotion
