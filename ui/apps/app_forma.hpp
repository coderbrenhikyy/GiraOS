#pragma once
// Forma 3D — modelagem e render 3D nativos do GiraOS (rasterizador proprio).
//
//  * Primitivas parametricas: cubo, esfera, cilindro, cone, toro, plano e
//    engrenagem; transformacoes (posicao, rotacao, escala), cor e rugosidade.
//  * Viewport em software: z-buffer, interpolacao com correcao de
//    perspectiva, recorte no plano proximo, iluminacao por pixel (luz
//    principal + preenchimento + ambiente hemisferico + especular + borda),
//    grade de chao anti-serrilhada calculada por pixel e contorno da selecao.
//  * Modos: Solido, Arame e Render (chao de estudio, sombras por shadow map
//    com PCF); "Renderizar" faz superamostragem 2x2 e grava BMP.
//  * Navegacao: arrastar = orbitar, botao direito = mover a vista, roda =
//    zoom; gizmo de eixos para mover; atalhos G/R/S, X/Y/Z, Del, Shift+D,
//    1/3/7 (vistas), 5 (ortografica), Home (enquadrar).
//  * Exporta a cena em Wavefront OBJ (/usuarios/admin/Modelos).
#include "../app_base.hpp"
#include "../../kernel/image.hpp"

namespace forma {

struct V3 { float x = 0, y = 0, z = 0; };
constexpr V3 v3(float x, float y, float z) { V3 r; r.x = x; r.y = y; r.z = z; return r; }
inline V3 operator+(V3 a, V3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline V3 operator-(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline V3 operator*(V3 a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
inline float len(V3 a) { return gfont::fsqrt(dot(a, a)); }
inline V3 norm(V3 a) { float l = len(a); return l > 1e-12f ? a * (1.0f / l) : v3(0, 1, 0); }
inline float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
inline float sind(float d) { float s, c; gfont::sincos_deg(d, s, c); return s; }
inline float cosd(float d) { float s, c; gfont::sincos_deg(d, s, c); return c; }

enum Prim : uint8_t { CUBE = 0, SPHERE, CYLINDER, CONE, TORUS, PLANE, GEAR, PRIM_COUNT };
inline const char* prim_name(int p) {
    static constexpr const char* N[PRIM_COUNT] = {"Cubo", "Esfera", "Cilindro", "Cone", "Toro", "Plano", "Engrenagem"};
    return N[(p >= 0 && p < PRIM_COUNT) ? p : 0];
}

// ------------------------------------------------------------------ malhas
struct Mesh { uint32_t v0, nv, i0, ni, e0, ne; bool two_sided; };

class MeshLib {
public:
    static constexpr uint32_t MAXV = 6000, MAXI = 24000, MAXE = 9000;
    V3 pos[MAXV]{}, nrm[MAXV]{};
    uint16_t idx[MAXI]{};    // relativo a v0 da malha
    uint16_t edge[MAXE]{};   // pares de vertices (arestas do arame, relativas a v0)
    Mesh mesh[PRIM_COUNT]{};
    bool built = false;

    void build() {
        if (built) return;
        built = true;
        nv_ = ni_ = ne_ = 0;
        begin(CUBE); cube(); end(CUBE, false);
        begin(SPHERE); sphere(32, 16); end(SPHERE, false);
        begin(CYLINDER); cylinder(32, false); end(CYLINDER, false);
        begin(CONE); cylinder(32, true); end(CONE, false);
        begin(TORUS); torus(40, 20, 0.72f, 0.28f); end(TORUS, false);
        begin(PLANE); plane(); end(PLANE, true);
        begin(GEAR); gear(18); end(GEAR, false);
    }

private:
    uint32_t nv_ = 0, ni_ = 0, ne_ = 0, cur_v0_ = 0;
    void begin(int p) { mesh[p].v0 = nv_; mesh[p].i0 = ni_; mesh[p].e0 = ne_; cur_v0_ = nv_; }
    void end(int p, bool two) { mesh[p].nv = nv_ - mesh[p].v0; mesh[p].ni = ni_ - mesh[p].i0; mesh[p].ne = ne_ - mesh[p].e0; mesh[p].two_sided = two; }
    uint32_t vert(V3 p, V3 n) { if (nv_ >= MAXV) return 0; pos[nv_] = p; nrm[nv_] = n; return nv_++ - cur_v0_; }
    void tri(uint32_t a, uint32_t b, uint32_t c) { if (ni_ + 3 > MAXI) return; idx[ni_++] = static_cast<uint16_t>(a); idx[ni_++] = static_cast<uint16_t>(b); idx[ni_++] = static_cast<uint16_t>(c); }
    void quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { tri(a, b, c); tri(a, c, d); }
    void ed(uint32_t a, uint32_t b) { if (ne_ + 2 > MAXE) return; edge[ne_++] = static_cast<uint16_t>(a); edge[ne_++] = static_cast<uint16_t>(b); }

    void cube() {
        static constexpr float F[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (auto& f : F) {
            V3 n = v3(f[0], f[1], f[2]);
            V3 u = kabs(n.y) > 0.5f ? v3(1, 0, 0) : v3(0, 1, 0);
            V3 w = cross(n, u);
            u = cross(w, n);
            uint32_t a = vert(n + u * -1 + w * -1, n), b = vert(n + u * 1 + w * -1, n), c = vert(n + u * 1 + w * 1, n), d = vert(n + u * -1 + w * 1, n);
            quad(a, b, c, d);
            ed(a, b); ed(b, c); ed(c, d); ed(d, a);
        }
    }
    void sphere(int seg, int rings) {
        uint32_t base = nv_ - cur_v0_;
        for (int r = 0; r <= rings; ++r) {
            float phi = 180.0f * r / rings;
            for (int s = 0; s <= seg; ++s) {
                float th = 360.0f * s / seg;
                V3 p = v3(sind(phi) * cosd(th), cosd(phi), sind(phi) * sind(th));
                vert(p, p);
            }
        }
        for (int r = 0; r < rings; ++r)
            for (int s = 0; s < seg; ++s) {
                uint32_t a = base + r * (seg + 1) + s, b = a + 1, c = a + seg + 2, d = a + seg + 1;
                quad(a, b, c, d);
                ed(a, b);
                ed(a, d);
            }
    }
    void cylinder(int seg, bool cone) {
        // lateral
        uint32_t base = nv_ - cur_v0_;
        float slope = cone ? 0.5f : 0.0f;   // normal do cone inclinada (raio 1, altura 2)
        for (int s = 0; s <= seg; ++s) {
            float th = 360.0f * s / seg;
            V3 n = norm(v3(cosd(th), slope, sind(th)));
            vert(v3(cosd(th), -1, sind(th)), n);
            vert(cone ? v3(0, 1, 0) : v3(cosd(th), 1, sind(th)), n);
        }
        for (int s = 0; s < seg; ++s) {
            uint32_t a = base + s * 2, b = a + 1, c = a + 3, d = a + 2;
            quad(a, b, c, d);
            ed(a, d);
            if (!cone) ed(b, c);
            if (s % 4 == 0) ed(a, b);
        }
        // tampas
        for (int cap = 0; cap < (cone ? 1 : 2); ++cap) {
            float y = cap == 0 ? -1.0f : 1.0f;
            V3 n = v3(0, y, 0);
            uint32_t c0 = vert(v3(0, y, 0), n);
            uint32_t r0 = nv_ - cur_v0_;
            for (int s = 0; s <= seg; ++s) { float th = 360.0f * s / seg; vert(v3(cosd(th), y, sind(th)), n); }
            for (int s = 0; s < seg; ++s) { if (cap == 0) tri(c0, r0 + s, r0 + s + 1); else tri(c0, r0 + s + 1, r0 + s); }
        }
    }
    void torus(int seg, int sides, float R, float r) {
        uint32_t base = nv_ - cur_v0_;
        for (int i = 0; i <= seg; ++i) {
            float u = 360.0f * i / seg;
            for (int j = 0; j <= sides; ++j) {
                float v = 360.0f * j / sides;
                V3 n = v3(cosd(v) * cosd(u), sind(v), cosd(v) * sind(u));
                V3 p = v3((R + r * cosd(v)) * cosd(u), r * sind(v), (R + r * cosd(v)) * sind(u));
                vert(p, n);
            }
        }
        for (int i = 0; i < seg; ++i)
            for (int j = 0; j < sides; ++j) {
                uint32_t a = base + i * (sides + 1) + j, b = a + 1, c = a + sides + 2, d = a + sides + 1;
                quad(a, b, c, d);
                ed(a, b); ed(a, d);
            }
    }
    void plane() {
        V3 n = v3(0, 1, 0);
        uint32_t a = vert(v3(-1, 0, -1), n), b = vert(v3(1, 0, -1), n), c = vert(v3(1, 0, 1), n), d = vert(v3(-1, 0, 1), n);
        quad(a, d, c, b);
        ed(a, b); ed(b, c); ed(c, d); ed(d, a);
    }
    void gear(int teeth) {
        // perfil: 4 pontos por dente (raiz, flanco, topo, flanco)
        constexpr int MAXP = 96;
        float px[MAXP], pz[MAXP];
        int np = 0;
        for (int t = 0; t < teeth && np + 4 <= MAXP; ++t) {
            float a0 = 360.0f * t / teeth, step = 360.0f / teeth;
            const float ang[4] = {a0, a0 + step * 0.20f, a0 + step * 0.45f, a0 + step * 0.65f};
            const float rad[4] = {0.80f, 1.0f, 1.0f, 0.80f};
            for (int k = 0; k < 4; ++k) { px[np] = rad[k] * cosd(ang[k]); pz[np] = rad[k] * sind(ang[k]); ++np; }
        }
        const float H = 0.22f, HOLE = 0.30f;
        for (int side = 0; side < 2; ++side) {     // faces de cima e de baixo (anel)
            float y = side ? H : -H;
            V3 n = v3(0, side ? 1.0f : -1.0f, 0);
            uint32_t o0 = nv_ - cur_v0_;
            for (int i = 0; i < np; ++i) vert(v3(px[i], y, pz[i]), n);
            uint32_t h0 = nv_ - cur_v0_;
            for (int i = 0; i < np; ++i) { float a = 360.0f * i / np; vert(v3(HOLE * cosd(a), y, HOLE * sind(a)), n); }
            for (int i = 0; i < np; ++i) {
                int j = (i + 1) % np;
                if (side) quad(o0 + i, h0 + i, h0 + j, o0 + j); else quad(o0 + i, o0 + j, h0 + j, h0 + i);
                ed(o0 + i, o0 + j);
                if (i % 2 == 0) ed(h0 + i, h0 + j); else ed(h0 + i, h0 + j);
            }
        }
        for (int i = 0; i < np; ++i) {             // parede externa (normais por face)
            int j = (i + 1) % np;
            V3 a = v3(px[i], -H, pz[i]), b = v3(px[j], -H, pz[j]);
            V3 n = norm(cross(v3(0, 1, 0), b - a));
            uint32_t q0 = vert(a, n), q1 = vert(b, n), q2 = vert(v3(px[j], H, pz[j]), n), q3 = vert(v3(px[i], H, pz[i]), n);
            quad(q0, q3, q2, q1);
            ed(q0, q3);
        }
        for (int i = 0; i < np; ++i) {             // furo central
            int j = (i + 1) % np;
            float ai = 360.0f * i / np, aj = 360.0f * j / np;
            V3 ni = v3(-cosd(ai), 0, -sind(ai)), nj = v3(-cosd(aj), 0, -sind(aj));
            uint32_t q0 = vert(v3(HOLE * cosd(ai), -H, HOLE * sind(ai)), ni), q1 = vert(v3(HOLE * cosd(aj), -H, HOLE * sind(aj)), nj);
            uint32_t q2 = vert(v3(HOLE * cosd(aj), H, HOLE * sind(aj)), nj), q3 = vert(v3(HOLE * cosd(ai), H, HOLE * sind(ai)), ni);
            quad(q0, q1, q2, q3);
        }
    }
    static float kabs(float v) { return v < 0 ? -v : v; }
};

inline MeshLib& meshes() { static constinit MeshLib m{}; m.build(); return m; }

enum Tex : uint8_t { TEX_SOLID = 0, TEX_CHECKER, TEX_WOOD, TEX_MARBLE, TEX_GRID, TEX_COUNT };
inline const char* tex_name(int t) {
    static constexpr const char* N[TEX_COUNT] = {"Liso", "Xadrez", "Madeira", "Mármore", "Grade"};
    return N[(t >= 0 && t < TEX_COUNT) ? t : 0];
}

enum Deform : uint8_t { DEF_NONE = 0, DEF_TWIST, DEF_WAVE, DEF_TAPER, DEF_COUNT };
inline const char* deform_name(int d) {
    static constexpr const char* N[DEF_COUNT] = {"Nenhum", "Torcer", "Onda", "Afunilar"};
    return N[(d >= 0 && d < DEF_COUNT) ? d : 0];
}

inline V3 deform_point(V3 p, uint8_t def) {
    switch (def) {
        case DEF_TWIST: {
            float a = p.y * 55.0f;
            float s = sind(a), c = cosd(a);
            return v3(p.x * c - p.z * s, p.y, p.x * s + p.z * c);
        }
        case DEF_WAVE: {
            float w = sind((p.x + p.z) * 140.0f) * 0.16f;
            return v3(p.x, p.y + w, p.z);
        }
        case DEF_TAPER: {
            float k = clampf(1.0f - (p.y + 1.0f) * 0.30f, 0.35f, 1.4f);
            return v3(p.x * k, p.y, p.z * k);
        }
        default: return p;
    }
}

inline V3 eval_texture(V3 base, V3 lp, uint8_t tex) {
    auto flr = [](float x) -> int32_t { int32_t i = static_cast<int32_t>(x); return x < static_cast<float>(i) ? i - 1 : i; };
    switch (tex) {
        case TEX_CHECKER: {
            int32_t c = (flr(lp.x * 2.5f) + flr(lp.y * 2.5f) + flr(lp.z * 2.5f)) & 1;
            return c ? base : base * 0.32f + v3(0.03f, 0.03f, 0.035f);
        }
        case TEX_WOOD: {
            float r = gfont::fsqrt(lp.x * lp.x + lp.z * lp.z) * 9.0f + sind(lp.y * 90.0f) * 0.6f;
            float ring = 0.5f + 0.5f * sind(r * 180.0f);
            V3 dark = base * 0.42f;
            return dark + (base - dark) * (0.35f + 0.65f * ring);
        }
        case TEX_MARBLE: {
            float v = 0.5f + 0.5f * sind((lp.x * 2.2f + lp.y * 1.6f + sind(lp.z * 160.0f) * 0.55f) * 180.0f);
            v = v * v;
            V3 vein = v3(0.08f, 0.09f, 0.11f);
            return vein + (base * 1.08f - vein) * (0.25f + 0.75f * v);
        }
        case TEX_GRID: {
            auto edge = [&](float u) {
                float f = u * 4.0f - static_cast<float>(flr(u * 4.0f));
                return f < 0.09f || f > 0.91f;
            };
            bool ln = edge(lp.x) || edge(lp.y) || edge(lp.z);
            return ln ? v3(0.88f, 0.90f, 0.95f) : base * 0.85f;
        }
        default: return base;
    }
}

struct Object {
    char    name[24];
    uint8_t prim;
    V3      pos, rot, scl;   // rotacao em graus (X, Y, Z)
    Color   color;
    uint8_t rough;           // 0..100
    uint8_t tex;             // forma::Tex
    uint8_t deform;          // forma::Deform
    bool    visible, smooth;
};

// Matriz 3x3 de rotacao (Rz * Ry * Rx) + escala, e translacao.
struct Xf {
    float m[9];
    V3 t;
    float inv_s[3];
    void build(const Object& o) {
        float cx = cosd(o.rot.x), sx = sind(o.rot.x), cy = cosd(o.rot.y), sy = sind(o.rot.y), cz = cosd(o.rot.z), sz = sind(o.rot.z);
        float r[9] = {cz * cy, cz * sy * sx - sz * cx, cz * sy * cx + sz * sx,
                      sz * cy, sz * sy * sx + cz * cx, sz * sy * cx - cz * sx,
                      -sy, cy * sx, cy * cx};
        for (int i = 0; i < 3; ++i) {
            m[i * 3 + 0] = r[i * 3 + 0] * o.scl.x;
            m[i * 3 + 1] = r[i * 3 + 1] * o.scl.y;
            m[i * 3 + 2] = r[i * 3 + 2] * o.scl.z;
        }
        for (int i = 0; i < 9; ++i) rot[i] = r[i];
        inv_s[0] = o.scl.x != 0 ? 1.0f / o.scl.x : 0; inv_s[1] = o.scl.y != 0 ? 1.0f / o.scl.y : 0; inv_s[2] = o.scl.z != 0 ? 1.0f / o.scl.z : 0;
        t = o.pos;
    }
    V3 point(V3 p) const { return v3(m[0] * p.x + m[1] * p.y + m[2] * p.z + t.x, m[3] * p.x + m[4] * p.y + m[5] * p.z + t.y, m[6] * p.x + m[7] * p.y + m[8] * p.z + t.z); }
    V3 normal(V3 n) const {  // inversa-transposta: R * S^-1
        V3 s = v3(n.x * inv_s[0], n.y * inv_s[1], n.z * inv_s[2]);
        return norm(v3(rot[0] * s.x + rot[1] * s.y + rot[2] * s.z, rot[3] * s.x + rot[4] * s.y + rot[5] * s.z, rot[6] * s.x + rot[7] * s.y + rot[8] * s.z));
    }
    float rot[9];
};

} // namespace forma

class FormaApp final : public App {
public:
    enum Shading : uint8_t { SOLID = 0, WIRE = 1, RENDER = 2 };
    enum Tool : uint8_t { T_MOVE = 0, T_ROTATE = 1, T_SCALE = 2 };

    void on_open() override { if (!count_) default_scene(); dirty_ = true; }
    bool wants_right() const override { return true; }

    // ---------------- acesso para testes / automacao ----------------
    int object_count() const { return count_; }
    uint8_t light_preset() const { return light_preset_; }
    int selected() const { return sel_; }
    void select(int i) { sel_ = (i >= 0 && i < count_) ? i : -1; dirty_ = true; redraw(); }
    void set_shading(Shading s) { shading_ = s; final_shown_ = false; dirty_ = true; redraw(); }
    Shading shading() const { return shading_; }
    void set_texture(uint8_t t) { if (sel_ >= 0 && t < forma::TEX_COUNT) { objs_[sel_].tex = t; dirty_ = true; final_shown_ = false; redraw(); } }
    void set_deform(uint8_t d) { if (sel_ >= 0 && d < forma::DEF_COUNT) { objs_[sel_].deform = d; dirty_ = true; final_shown_ = false; redraw(); } }
    void set_animate(bool on) { animate_ = on; last_anim_ms_ = ms_now(); final_shown_ = false; dirty_ = true; redraw(); }
    bool animating() const override { return animate_; }
    bool tick_anim(uint64_t now_ms) {
        if (!animate_) return false;
        if (last_anim_ms_ == 0) { last_anim_ms_ = now_ms; return false; }
        uint64_t dt = now_ms > last_anim_ms_ ? now_ms - last_anim_ms_ : 0;
        if (dt < 33) return false;
        if (dt > 250) dt = 250;
        last_anim_ms_ = now_ms;
        if (sel_ >= 0) {
            objs_[sel_].rot.y += static_cast<float>(dt) * 0.045f;
            if (objs_[sel_].rot.y >= 360.0f) objs_[sel_].rot.y -= 360.0f;
        } else {
            yaw_ += static_cast<float>(dt) * 0.030f;
            if (yaw_ >= 360.0f) yaw_ -= 360.0f;
        }
        final_shown_ = false;
        dirty_ = true;
        return true;
    }
    int add(int prim) {
        if (count_ >= MAXOBJ) return -1;
        forma::Object& o = objs_[count_];
        o = forma::Object{};
        o.prim = static_cast<uint8_t>(prim);
        kstd::strcpy_safe(o.name, forma::prim_name(prim), sizeof(o.name));
        int same = 0;
        for (int i = 0; i < count_; ++i) if (objs_[i].prim == prim) ++same;
        if (same) { kstd::strcat_safe(o.name, ".", sizeof(o.name)); kstd::cat_u64(o.name, static_cast<uint64_t>(same), sizeof(o.name)); }
        o.pos = target_;
        o.pos.y = prim == forma::PLANE ? 0.0f : 1.0f;
        o.rot = forma::v3(0, 0, 0);
        o.scl = forma::v3(1, 1, 1);
        if (prim == forma::PLANE) o.scl = forma::v3(3, 1, 3);
        o.color = SWATCH[(count_ + 1) % NSW];
        o.rough = 45;
        o.visible = true;
        o.smooth = prim == forma::SPHERE || prim == forma::TORUS || prim == forma::CYLINDER || prim == forma::CONE;
        sel_ = count_++;
        dirty_ = true;
        return sel_;
    }
    bool export_obj(char* path_out = nullptr, size_t n = 0);
    bool render_final();
    uint32_t last_render_ms() const { return render_ms_; }
    uint32_t triangles() const { return tris_; }

    // ---------------- entrada ----------------
    bool key(const InputEvent& ev) override;
    void click(int32_t ctrl, int32_t mx, int32_t my) override;
    void pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) override;
    void wheel(int32_t delta) override {
        if (!view_.contains(last_mx_, last_my_) && !view_.contains(view_.x + 1, view_.y + 1)) return;
        dist_ = forma::clampf(dist_ * (delta > 0 ? 0.88f : 1.0f / 0.88f), 1.5f, 80.0f);
        dirty_ = true;
    }
    void render(Ui& ui, Rect body, bool focused) override;

private:
    static constexpr int MAXOBJ = 48;
    static constexpr int NSW = 10;
    static constexpr Color SWATCH[NSW] = {
        {235, 235, 240, 255}, {255, 159, 10, 255}, {10, 132, 255, 255}, {48, 209, 88, 255}, {255, 55, 95, 255},
        {175, 82, 222, 255}, {255, 214, 10, 255}, {100, 210, 255, 255}, {140, 100, 70, 255}, {60, 60, 66, 255}};

    enum : int32_t {
        C_ADD = 1, C_SHADE = 20, C_RENDER = 30, C_EXPORT, C_FRAME, C_ORTHO, C_VFRONT, C_VRIGHT, C_VTOP, C_NAV, C_ANIM, C_WIRE_OV, C_LIGHT = 43, C_UNDO,
        C_TOOL = 40, C_SEL = 100, C_VIS = 200, C_FIELD = 300, C_UNI = 330, C_SW = 340, C_ROUGH = 360, C_SMOOTH, C_DUP, C_DEL,
        C_TEX = 370, C_DEF = 380
    };

    // ---------------- cena ----------------
    void push_undo() {
        if (undo_n_ < UNDO_MAX) {
            undo_[undo_n_].count = count_; undo_[undo_n_].sel = sel_;
            for (int i = 0; i < count_; ++i) undo_[undo_n_].objs[i] = objs_[i];
            ++undo_n_;
        } else {
            for (int i = 0; i + 1 < UNDO_MAX; ++i) undo_[i] = undo_[i + 1];
            undo_[UNDO_MAX - 1].count = count_; undo_[UNDO_MAX - 1].sel = sel_;
            for (int i = 0; i < count_; ++i) undo_[UNDO_MAX - 1].objs[i] = objs_[i];
        }
    }
    void undo() {
        if (undo_n_ <= 0) return;
        --undo_n_;
        count_ = undo_[undo_n_].count; sel_ = undo_[undo_n_].sel;
        for (int i = 0; i < count_; ++i) objs_[i] = undo_[undo_n_].objs[i];
        final_shown_ = false;
        dirty_ = true;
    }
    void default_scene() {
        count_ = 0;
        undo_n_ = 0;
        int a = add(forma::CUBE);
        objs_[a].pos = forma::v3(-2.2f, 1.0f, 0.0f); objs_[a].rot = forma::v3(0, 25, 0); objs_[a].color = SWATCH[1]; objs_[a].rough = 55;
        int b = add(forma::SPHERE);
        objs_[b].pos = forma::v3(0.4f, 1.0f, 0.6f); objs_[b].color = SWATCH[2]; objs_[b].rough = 15;
        int c = add(forma::TORUS);
        objs_[c].pos = forma::v3(2.7f, 0.6f, -0.4f); objs_[c].rot = forma::v3(65, 0, 20); objs_[c].scl = forma::v3(1.1f, 1.1f, 1.1f); objs_[c].color = SWATCH[4]; objs_[c].rough = 30;
        int d = add(forma::GEAR);
        objs_[d].pos = forma::v3(0.0f, 0.25f, -2.6f); objs_[d].scl = forma::v3(1.3f, 1.0f, 1.3f); objs_[d].color = SWATCH[6]; objs_[d].rough = 35;
        sel_ = b;
        undo_n_ = 0;
    }
    void delete_sel() {
        if (sel_ < 0) return;
        push_undo();
        for (int i = sel_; i + 1 < count_; ++i) objs_[i] = objs_[i + 1];
        --count_;
        sel_ = count_ ? kstd::min_i32(sel_, count_ - 1) : -1;
        dirty_ = true;
    }
    void duplicate_sel() {
        if (sel_ < 0 || count_ >= MAXOBJ) return;
        push_undo();
        objs_[count_] = objs_[sel_];
        objs_[count_].pos.x += 0.6f; objs_[count_].pos.z += 0.6f;
        kstd::strcat_safe(objs_[count_].name, "'", sizeof(objs_[count_].name));
        sel_ = count_++;
        dirty_ = true;
    }
    void frame_all() {
        if (!count_) { target_ = forma::v3(0, 0, 0); dist_ = 10; dirty_ = true; return; }
        forma::V3 mn = forma::v3(1e9f, 1e9f, 1e9f), mx = forma::v3(-1e9f, -1e9f, -1e9f);
        for (int i = 0; i < count_; ++i) {
            const forma::Object& o = objs_[i];
            float r = (o.scl.x > o.scl.y ? (o.scl.x > o.scl.z ? o.scl.x : o.scl.z) : (o.scl.y > o.scl.z ? o.scl.y : o.scl.z));
            mn = forma::v3(kmin(mn.x, o.pos.x - r), kmin(mn.y, o.pos.y - r), kmin(mn.z, o.pos.z - r));
            mx = forma::v3(kmax(mx.x, o.pos.x + r), kmax(mx.y, o.pos.y + r), kmax(mx.z, o.pos.z + r));
        }
        target_ = (mn + mx) * 0.5f;
        dist_ = forma::clampf(forma::len(mx - mn) * 1.25f, 3.0f, 60.0f);
        dirty_ = true;
    }
    static float kmin(float a, float b) { return a < b ? a : b; }
    static float kmax(float a, float b) { return a > b ? a : b; }
    static float kabs(float a) { return a < 0 ? -a : a; }
    static uint64_t ms_now() { uint64_t tps = hal::ticks_per_second(); return tps ? hal::read_ticks() / (tps / 1000 ? tps / 1000 : 1) : 0; }

    // ---------------- camera ----------------
    struct Cam { forma::V3 eye, r, u, f; float tx, ty; bool ortho; float half_h; int32_t w, h; };
    Cam camera(int32_t w, int32_t h) const {
        Cam c;
        float cp = forma::cosd(pitch_), sp = forma::sind(pitch_), cy = forma::cosd(yaw_), sy = forma::sind(yaw_);
        c.eye = target_ + forma::v3(cp * sy, sp, cp * cy) * dist_;
        c.f = forma::norm(target_ - c.eye);
        c.r = forma::norm(forma::cross(c.f, forma::v3(0, 1, 0)));
        c.u = forma::cross(c.r, c.f);
        c.w = w; c.h = h;
        float tan_half = 0.4663f;  // fov vertical de 50 graus
        c.ty = tan_half;
        c.tx = tan_half * static_cast<float>(w) / static_cast<float>(h > 0 ? h : 1);
        c.ortho = ortho_;
        c.half_h = dist_ * tan_half;
        return c;
    }
    // mundo -> (x, y de tela, z de vista). false se atras da camera.
    static bool project(const Cam& c, forma::V3 p, float& sx, float& sy, float& z) {
        forma::V3 d = p - c.eye;
        z = forma::dot(d, c.f);
        float x = forma::dot(d, c.r), y = forma::dot(d, c.u);
        float nx, ny;
        if (c.ortho) { nx = x / (c.half_h * c.tx / c.ty); ny = y / c.half_h; }
        else { if (z < 0.05f) return false; nx = x / (z * c.tx); ny = y / (z * c.ty); }
        sx = (nx * 0.5f + 0.5f) * c.w;
        sy = (0.5f - ny * 0.5f) * c.h;
        return true;
    }

    // ---------------- render ----------------
    bool ensure_buffers(int32_t w, int32_t h);
    void render_scene(uint32_t* color, float* depth, uint8_t* ids, int32_t w, int32_t h, Shading mode, bool final_q);
    void build_shadow_map();
    float shadow_at(forma::V3 p) const;
    void raster_object(const Cam& c, int oi, uint32_t* color, float* depth, uint8_t* ids, int32_t w, int32_t h, Shading mode);
    void draw_overlays(Ui& ui, const Cam& c);
    void draw_gizmo(Ui& ui, const Cam& c);
    void draw_axes_widget(Ui& ui, const Cam& c);
    int gizmo_hit(const Cam& c, int32_t mx, int32_t my) const;
    void render_panel(Ui& ui, Rect r);
    void render_header(Ui& ui, Rect r);
    void field_row(Ui& ui, Rect r, const char* label, const float* v, int field_base, const char* unit);

    // estado
    static constexpr int UNDO_MAX = 8;
    struct UndoSnap { forma::Object objs[MAXOBJ]; int count = 0, sel = -1; };
    UndoSnap undo_[UNDO_MAX]{};
    int undo_n_ = 0;
    forma::Object objs_[MAXOBJ]{};
    int count_ = 0, sel_ = -1;
    forma::V3 target_ = forma::v3(0, 0.6f, 0);
    float yaw_ = 38.0f, pitch_ = 24.0f, dist_ = 11.0f;
    bool ortho_ = false;
    Shading shading_ = SOLID;
    Tool tool_ = T_MOVE;
    bool wire_overlay_ = false;
    uint8_t light_preset_ = 0;       // 0 Estudio, 1 Quente, 2 Frio, 3 Dramatico
    int32_t ui_pct_ = 100;
    bool nav_pan_ = false;           // ferramenta de navegacao para toque/mouse de 1 botao
    bool dirty_ = true;
    // buffers da viewport
    uint32_t* col_ = nullptr;
    float* dep_ = nullptr;
    uint8_t* ids_ = nullptr;
    int32_t bw_ = 0, bh_ = 0;
    Rect view_{0, 0, 0, 0};
    // sombra
    static constexpr int32_t SM = 768;
    float* smap_ = nullptr;
    forma::V3 sm_r_, sm_u_, sm_f_, sm_c_;
    float sm_half_ = 10.0f;
    bool sm_valid_ = false;
    // interacao
    int32_t last_mx_ = 0, last_my_ = 0, down_mx_ = 0, down_my_ = 0;
    uint8_t drag_ = 0;               // 0 nada, 1 orbitar, 2 mover vista, 3 eixo do gizmo, 4 mover no plano da tela
    int drag_axis_ = -1;
    forma::V3 drag_start_pos_, drag_start_rot_, drag_start_scl_;
    bool final_shown_ = false;
    uint32_t render_ms_ = 0, tris_ = 0;
    // modal G/R/S pelo teclado
    uint8_t modal_ = 0;              // 0 nenhum, 'g', 'r', 's'
    int modal_axis_ = -1;
    forma::Object modal_backup_{};
    int32_t modal_mx0_ = 0, modal_my0_ = 0;
    char status_[96] = "";
    Rect rough_r_{0, 0, 0, 0};
    bool animate_ = false;
    uint64_t last_anim_ms_ = 0;
};

// ======================================================================= entrada
inline bool FormaApp::key(const InputEvent& ev) {
    if (ev.type != InputEvent::Type::KEY) return false;
    if (modal_) {
        if (ev.key == Key::ESC) { if (sel_ >= 0) objs_[sel_] = modal_backup_; modal_ = 0; dirty_ = true; return true; }
        if (ev.key == Key::ENTER) { modal_ = 0; dirty_ = true; return true; }
        if (ev.key == Key::CHAR) {
            uint32_t c = ev.cp | 0x20;
            if (c == 'x' || c == 'y' || c == 'z') { modal_axis_ = static_cast<int>(c - 'x'); if (sel_ >= 0) objs_[sel_] = modal_backup_; return true; }
        }
        return true;
    }
    if (ev.key == Key::DEL) { delete_sel(); return true; }
    if (ev.key == Key::HOME) { frame_all(); return true; }
    if (ev.key == Key::F12) { render_final(); return true; }
    if (ev.key == Key::LEFT) { yaw_ -= 15; dirty_ = true; return true; }
    if (ev.key == Key::RIGHT) { yaw_ += 15; dirty_ = true; return true; }
    if (ev.key == Key::UP) { pitch_ = forma::clampf(pitch_ + 10, -85, 85); dirty_ = true; return true; }
    if (ev.key == Key::DOWN) { pitch_ = forma::clampf(pitch_ - 10, -85, 85); dirty_ = true; return true; }
    if (ev.key != Key::CHAR) return false;
    uint32_t c = ev.cp;
    if ((ev.mods & Mod::CTRL) && (c | 0x20) == 'z') { undo(); return true; }
    if ((c == 'D' || c == 'd') && (ev.mods & Mod::SHIFT)) { duplicate_sel(); return true; }
    switch (c | 0x20) {
        case 'g': case 'r': case 's':
            if (sel_ < 0) return true;
            push_undo();
            modal_ = static_cast<uint8_t>(c | 0x20); modal_axis_ = -1; modal_backup_ = objs_[sel_];
            modal_mx0_ = last_mx_; modal_my0_ = last_my_;
            return true;
        case 'x': delete_sel(); return true;
        case 'z': shading_ = static_cast<Shading>((shading_ + 1) % 3); dirty_ = true; return true;
        case 'w': wire_overlay_ = !wire_overlay_; dirty_ = true; return true;
        case 'l': light_preset_ = static_cast<uint8_t>((light_preset_ + 1) % 4); final_shown_ = false; dirty_ = true; return true;
        case 'a': sel_ = sel_ >= 0 ? -1 : (count_ ? 0 : -1); dirty_ = true; return true;
        default: break;
    }
    if (c == '1') { yaw_ = 0; pitch_ = 0; dirty_ = true; return true; }
    if (c == '3') { yaw_ = 90; pitch_ = 0; dirty_ = true; return true; }
    if (c == '7') { yaw_ = 0; pitch_ = 89.5f; dirty_ = true; return true; }
    if (c == '5') { ortho_ = !ortho_; dirty_ = true; return true; }
    if (c == '.' && sel_ >= 0) { target_ = objs_[sel_].pos; dirty_ = true; return true; }
    return false;
}

inline void FormaApp::click(int32_t ctrl, int32_t mx, int32_t my) {
    (void)my;
    if (ctrl >= C_ADD && ctrl < C_ADD + static_cast<int32_t>(forma::PRIM_COUNT)) { push_undo(); add(ctrl - C_ADD); final_shown_ = false; return; }
    if (ctrl >= C_SHADE && ctrl < C_SHADE + 3) { shading_ = static_cast<Shading>(ctrl - C_SHADE); final_shown_ = false; dirty_ = true; return; }
    if (ctrl >= C_TOOL && ctrl < C_TOOL + 3) { tool_ = static_cast<Tool>(ctrl - C_TOOL); return; }
    switch (ctrl) {
        case C_RENDER: render_final(); return;
        case C_EXPORT: export_obj(); return;
        case C_FRAME: frame_all(); return;
        case C_ORTHO: ortho_ = !ortho_; dirty_ = true; return;
        case C_VFRONT: yaw_ = 0; pitch_ = 0; dirty_ = true; return;
        case C_VRIGHT: yaw_ = 90; pitch_ = 0; dirty_ = true; return;
        case C_VTOP: yaw_ = 0; pitch_ = 89.5f; dirty_ = true; return;
        case C_NAV: nav_pan_ = !nav_pan_; return;
        case C_ANIM: set_animate(!animate_); return;
        case C_WIRE_OV: wire_overlay_ = !wire_overlay_; dirty_ = true; return;
        case C_LIGHT: light_preset_ = static_cast<uint8_t>((light_preset_ + 1) % 4); final_shown_ = false; dirty_ = true; return;
        case C_UNDO: undo(); return;
        case C_SMOOTH: if (sel_ >= 0) { push_undo(); objs_[sel_].smooth = !objs_[sel_].smooth; dirty_ = true; } return;
        case C_DUP: duplicate_sel(); return;
        case C_DEL: delete_sel(); return;
        default: break;
    }
    if (ctrl >= C_SEL && ctrl < C_SEL + MAXOBJ) { select(ctrl - C_SEL); return; }
    if (ctrl >= C_VIS && ctrl < C_VIS + MAXOBJ) { int i = ctrl - C_VIS; if (i < count_) { push_undo(); objs_[i].visible = !objs_[i].visible; dirty_ = true; } return; }
    if (sel_ < 0) return;
    forma::Object& o = objs_[sel_];
    if (ctrl >= C_TEX && ctrl < C_TEX + static_cast<int32_t>(forma::TEX_COUNT)) { push_undo(); set_texture(static_cast<uint8_t>(ctrl - C_TEX)); return; }
    if (ctrl >= C_DEF && ctrl < C_DEF + static_cast<int32_t>(forma::DEF_COUNT)) { push_undo(); set_deform(static_cast<uint8_t>(ctrl - C_DEF)); return; }
    if (ctrl >= C_FIELD && ctrl < C_FIELD + 18) {
        push_undo();
        int f = (ctrl - C_FIELD) / 2, sign = ((ctrl - C_FIELD) % 2) ? 1 : -1;
        float* v = f < 3 ? &o.pos.x : (f < 6 ? &o.rot.x : &o.scl.x);
        int k = f % 3;
        float step = f < 3 ? 0.25f : (f < 6 ? 15.0f : 0.1f);
        v[k] += step * sign;
        if (f >= 6 && v[k] < 0.05f) v[k] = 0.05f;
        if (f >= 3 && f < 6) { while (v[k] >= 360) v[k] -= 360; while (v[k] <= -360) v[k] += 360; }
        dirty_ = true;
        return;
    }
    if (ctrl == C_UNI || ctrl == C_UNI + 1) {
        push_undo();
        float k = ctrl == C_UNI ? 1.0f / 1.1f : 1.1f;
        o.scl = o.scl * k;
        dirty_ = true;
        return;
    }
    if (ctrl >= C_SW && ctrl < C_SW + NSW) { push_undo(); o.color = SWATCH[ctrl - C_SW]; dirty_ = true; return; }
    if (ctrl == C_ROUGH && rough_r_.w > 0) { o.rough = static_cast<uint8_t>(kstd::clamp_i32((mx - rough_r_.x) * 100 / rough_r_.w, 0, 100)); dirty_ = true; return; }
}

inline void FormaApp::pointer(int32_t mx, int32_t my, uint8_t buttons, bool down, bool up) {
    int32_t dx = mx - last_mx_, dy = my - last_my_;
    last_mx_ = mx; last_my_ = my;
    if (modal_ && sel_ >= 0) {
        if (down) { modal_ = 0; dirty_ = true; return; }   // clique confirma
    }
    if (down) {
        if (!view_.contains(mx, my)) return;
        down_mx_ = mx; down_my_ = my;
        final_shown_ = false;
        Cam c = camera(bw_, bh_);
        if (buttons & 2) { drag_ = 2; return; }
        if (nav_pan_) { drag_ = 2; return; }
        int ax = sel_ >= 0 ? gizmo_hit(c, mx - view_.x, my - view_.y) : -1;
        if (ax >= 0) {
            push_undo();
            drag_ = 3; drag_axis_ = ax;
            drag_start_pos_ = objs_[sel_].pos;
            drag_start_rot_ = objs_[sel_].rot;
            drag_start_scl_ = objs_[sel_].scl;
            return;
        }
        int lx = mx - view_.x, ly = my - view_.y;
        int hit = (ids_ && lx >= 0 && ly >= 0 && lx < bw_ && ly < bh_) ? ids_[ly * bw_ + lx] : 0xFF;
        if (hit != 0xFF && hit < count_) {
            if (hit == sel_) {
                push_undo();
                drag_ = 4;
                drag_start_pos_ = objs_[sel_].pos;
                drag_start_rot_ = objs_[sel_].rot;
                drag_start_scl_ = objs_[sel_].scl;
            } else { sel_ = hit; drag_ = 1; }
            dirty_ = true;
        } else {
            drag_ = 1;
        }
        return;
    }
    if (up) {
        // clique simples no vazio (sem arrastar) desmarca
        if (drag_ == 1 && ((mx - down_mx_) * (mx - down_mx_) + (my - down_my_) * (my - down_my_)) < 9) {
            int lx = mx - view_.x, ly = my - view_.y;
            int hit = (ids_ && lx >= 0 && ly >= 0 && lx < bw_ && ly < bh_) ? ids_[ly * bw_ + lx] : 0xFF;
            if (hit == 0xFF) sel_ = -1;
        }
        drag_ = 0; drag_axis_ = -1; dirty_ = true;
        return;
    }
    if (modal_ && sel_ >= 0) {
        forma::Object& o = objs_[sel_];
        o = modal_backup_;
        float ddx = static_cast<float>(mx - modal_mx0_), ddy = static_cast<float>(my - modal_my0_);
        Cam c = camera(bw_, bh_);
        float k = dist_ / kmax(1.0f, static_cast<float>(bh_)) * 0.9f;
        if (modal_ == 'g') {
            forma::V3 mv = c.r * (ddx * k) + c.u * (-ddy * k);
            if (modal_axis_ == 0) mv = forma::v3(mv.x, 0, 0);
            if (modal_axis_ == 1) mv = forma::v3(0, -ddy * k, 0);
            if (modal_axis_ == 2) mv = forma::v3(0, 0, mv.z);
            o.pos = o.pos + mv;
        } else if (modal_ == 'r') {
            float a = ddx * 0.5f;
            if (modal_axis_ == 0) o.rot.x += a; else if (modal_axis_ == 2) o.rot.z += a; else o.rot.y += a;
        } else {
            float s = kmax(0.05f, 1.0f + ddx * 0.006f);
            if (modal_axis_ < 0) o.scl = o.scl * s;
            else (&o.scl.x)[modal_axis_] *= s;
        }
        dirty_ = true;
        return;
    }
    if (!drag_) return;
    Cam c = camera(bw_, bh_);
    if (drag_ == 1) {
        yaw_ += dx * 0.45f;
        pitch_ = forma::clampf(pitch_ + dy * 0.35f, -89.0f, 89.5f);
    } else if (drag_ == 2) {
        float k = dist_ / kmax(1.0f, static_cast<float>(bh_)) * 0.95f;
        target_ = target_ - c.r * (dx * k) + c.u * (dy * k);
    } else if ((drag_ == 3 || drag_ == 4) && sel_ >= 0) {
        float k = dist_ / kmax(1.0f, static_cast<float>(bh_)) * 0.95f;
        float tdx = static_cast<float>(mx - down_mx_), tdy = static_cast<float>(my - down_my_);
        if (drag_ == 4) {
            if (tool_ == T_MOVE) objs_[sel_].pos = drag_start_pos_ + c.r * (tdx * k) + c.u * (-tdy * k);
            else if (tool_ == T_ROTATE) { objs_[sel_].rot.y = drag_start_rot_.y + tdx * 0.6f; objs_[sel_].rot.x = drag_start_rot_.x + tdy * 0.6f; }
            else { float s = kmax(0.05f, 1.0f + (tdx - tdy) * 0.006f); objs_[sel_].scl = drag_start_scl_ * s; }
        } else if (tool_ == T_ROTATE) {
            objs_[sel_].rot = drag_start_rot_;
            (&objs_[sel_].rot.x)[drag_axis_] += tdx * 0.65f;
        } else if (tool_ == T_SCALE) {
            objs_[sel_].scl = drag_start_scl_;
            float s = kmax(0.05f, 1.0f + (tdx - tdy) * 0.008f);
            (&objs_[sel_].scl.x)[drag_axis_] = kmax(0.05f, (&drag_start_scl_.x)[drag_axis_] * s);
        } else {
            // projeta o arrasto na direcao do eixo na tela
            forma::V3 axis = forma::v3(drag_axis_ == 0 ? 1.0f : 0.0f, drag_axis_ == 1 ? 1.0f : 0.0f, drag_axis_ == 2 ? 1.0f : 0.0f);
            float x0, y0, z0, x1, y1, z1;
            if (project(c, drag_start_pos_, x0, y0, z0) && project(c, drag_start_pos_ + axis, x1, y1, z1)) {
                float ax = x1 - x0, ay = y1 - y0, l2 = ax * ax + ay * ay;
                if (l2 > 1e-3f) {
                    float t = (tdx * ax + tdy * ay) / l2;
                    objs_[sel_].pos = drag_start_pos_ + axis * t;
                }
            }
        }
    }
    dirty_ = true;
}

inline int FormaApp::gizmo_hit(const Cam& c, int32_t mx, int32_t my) const {
    if (sel_ < 0) return -1;
    float cx, cy, cz;
    if (!project(c, objs_[sel_].pos, cx, cy, cz)) return -1;
    if (tool_ == T_ROTATE) {
        float dist = gfont::fsqrt((mx - cx) * (mx - cx) + (my - cy) * (my - cy));
        int best = -1;
        float bd = 7.0f * static_cast<float>(ui_pct_) / 100.0f;
        for (int a = 0; a < 3; ++a) {
            float rad = static_cast<float>((46 + a * 10) * ui_pct_) / 100.0f;
            float d = kabs(dist - rad);
            if (d < bd) { bd = d; best = a; }
        }
        return best;
    }
    float L = dist_ * 0.16f;
    int best = -1;
    float bd = 9.0f * 9.0f;
    for (int a = 0; a < 3; ++a) {
        forma::V3 e = objs_[sel_].pos + forma::v3(a == 0 ? L : 0, a == 1 ? L : 0, a == 2 ? L : 0);
        float ex, ey, ez;
        if (!project(c, e, ex, ey, ez)) continue;
        float vx = ex - cx, vy = ey - cy, l2 = vx * vx + vy * vy;
        if (l2 < 1) continue;
        float t = forma::clampf(((mx - cx) * vx + (my - cy) * vy) / l2, 0.15f, 1.1f);
        float px = cx + vx * t - mx, py = cy + vy * t - my;
        float d = px * px + py * py;
        if (d < bd) { bd = d; best = a; }
    }
    return best;
}

// ======================================================================= render
inline bool FormaApp::ensure_buffers(int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) return false;
    if (w == bw_ && h == bh_ && col_) return true;
    if (col_) kfree(col_);
    if (dep_) kfree(dep_);
    if (ids_) kfree(ids_);
    size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    col_ = static_cast<uint32_t*>(kmalloc(n * 4));
    dep_ = static_cast<float*>(kmalloc(n * 4));
    ids_ = static_cast<uint8_t*>(kmalloc(n));
    if (!col_ || !dep_ || !ids_) {
        if (col_) kfree(col_);
        if (dep_) kfree(dep_);
        if (ids_) kfree(ids_);
        col_ = nullptr; dep_ = nullptr; ids_ = nullptr; bw_ = bh_ = 0;
        return false;
    }
    bw_ = w; bh_ = h;
    dirty_ = true;
    return true;
}

// Mapa de sombra ortografico na direcao da luz principal.
inline void FormaApp::build_shadow_map() {
    if (!smap_) smap_ = static_cast<float*>(kmalloc(static_cast<size_t>(SM) * SM * 4));
    sm_valid_ = false;
    if (!smap_) return;
    forma::V3 L = forma::norm(forma::v3(-0.45f, 0.85f, 0.35f));
    sm_f_ = L * -1.0f;
    sm_r_ = forma::norm(forma::cross(sm_f_, forma::v3(0, 1, 0.001f)));
    sm_u_ = forma::cross(sm_r_, sm_f_);
    // limites da cena
    forma::V3 mn = forma::v3(1e9f, 1e9f, 1e9f), mx = forma::v3(-1e9f, -1e9f, -1e9f);
    for (int i = 0; i < count_; ++i) {
        if (!objs_[i].visible) continue;
        const forma::Object& o = objs_[i];
        float r = kmax(o.scl.x, kmax(o.scl.y, o.scl.z)) * 1.75f;
        mn = forma::v3(kmin(mn.x, o.pos.x - r), kmin(mn.y, o.pos.y - r), kmin(mn.z, o.pos.z - r));
        mx = forma::v3(kmax(mx.x, o.pos.x + r), kmax(mx.y, o.pos.y + r), kmax(mx.z, o.pos.z + r));
    }
    if (mn.x > mx.x) return;
    sm_c_ = (mn + mx) * 0.5f;
    sm_half_ = forma::len(mx - mn) * 0.5f + 0.5f;
    for (int32_t i = 0; i < SM * SM; ++i) smap_[i] = 1e30f;
    forma::MeshLib& ml = forma::meshes();
    for (int oi = 0; oi < count_; ++oi) {
        const forma::Object& o = objs_[oi];
        if (!o.visible) continue;
        const forma::Mesh& m = ml.mesh[o.prim];
        forma::Xf xf;
        xf.build(o);
        for (uint32_t t = 0; t + 2 < m.ni; t += 3) {
            float px[3], py[3], pz[3];
            for (int k = 0; k < 3; ++k) {
                forma::V3 lp = forma::deform_point(ml.pos[m.v0 + ml.idx[m.i0 + t + k]], o.deform);
                forma::V3 w = xf.point(lp) - sm_c_;
                px[k] = (forma::dot(w, sm_r_) / sm_half_ * 0.5f + 0.5f) * SM;
                py[k] = (0.5f - forma::dot(w, sm_u_) / sm_half_ * 0.5f) * SM;
                pz[k] = forma::dot(w, sm_f_);
            }
            float area = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
            if (area == 0) continue;
            int32_t x0 = kstd::max_i32(0, static_cast<int32_t>(kmin(px[0], kmin(px[1], px[2]))));
            int32_t x1 = kstd::min_i32(SM - 1, static_cast<int32_t>(kmax(px[0], kmax(px[1], px[2]))) + 1);
            int32_t y0 = kstd::max_i32(0, static_cast<int32_t>(kmin(py[0], kmin(py[1], py[2]))));
            int32_t y1 = kstd::min_i32(SM - 1, static_cast<int32_t>(kmax(py[0], kmax(py[1], py[2]))) + 1);
            float ia = 1.0f / area;
            for (int32_t y = y0; y <= y1; ++y)
                for (int32_t x = x0; x <= x1; ++x) {
                    float fx = x + 0.5f, fy = y + 0.5f;
                    float w0 = ((px[1] - fx) * (py[2] - fy) - (px[2] - fx) * (py[1] - fy)) * ia;
                    float w1 = ((px[2] - fx) * (py[0] - fy) - (px[0] - fx) * (py[2] - fy)) * ia;
                    float w2 = 1.0f - w0 - w1;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    float z = w0 * pz[0] + w1 * pz[1] + w2 * pz[2];
                    float& d = smap_[y * SM + x];
                    if (z < d) d = z;
                }
        }
    }
    sm_valid_ = true;
}

inline float FormaApp::shadow_at(forma::V3 p) const {
    if (!sm_valid_) return 1.0f;
    forma::V3 w = p - sm_c_;
    float u = (forma::dot(w, sm_r_) / sm_half_ * 0.5f + 0.5f) * SM;
    float v = (0.5f - forma::dot(w, sm_u_) / sm_half_ * 0.5f) * SM;
    float z = forma::dot(w, sm_f_);
    float bias = sm_half_ * 0.004f;
    int32_t cx = static_cast<int32_t>(u), cy = static_cast<int32_t>(v);
    float lit = 0;
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx) {
            int32_t x = cx + dx, y = cy + dy;
            if (x < 0 || y < 0 || x >= SM || y >= SM) { lit += 1; continue; }
            lit += (z - bias <= smap_[y * SM + x]) ? 1.0f : 0.0f;
        }
    return lit / 9.0f;
}

namespace forma {
struct PV { V3 view; V3 world; V3 n; V3 local; };   // vertice para recorte/rasterizacao

// Sombreamento (cores em linear 0..1). Retorna cor 0xFFRRGGBB.
inline uint32_t shade(V3 n, V3 vdir, V3 base, float rough, float sh, bool render_mode, uint8_t light_preset = 0) {
    V3 L = norm(light_preset == 3 ? v3(-0.75f, 0.55f, 0.35f) : v3(-0.45f, 0.85f, 0.35f));
    V3 F = norm(v3(0.6f, 0.3f, -0.5f));
    float ndl = dot(n, L); if (ndl < 0) ndl = 0;
    float ndf = dot(n, F); if (ndf < 0) ndf = 0;
    float hemi = 0.5f + 0.5f * n.y;
    V3 amb = v3(0.16f + 0.10f * hemi, 0.17f + 0.11f * hemi, 0.19f + 0.14f * hemi);
    float kr = 1.00f, kg = 0.96f, kb = 0.90f, fill_k = 1.0f;
    if (light_preset == 1) { amb = v3(0.20f + 0.10f * hemi, 0.16f + 0.08f * hemi, 0.12f + 0.07f * hemi); kr = 1.15f; kg = 0.92f; kb = 0.72f; } // Quente
    else if (light_preset == 2) { amb = v3(0.13f + 0.08f * hemi, 0.17f + 0.11f * hemi, 0.24f + 0.16f * hemi); kr = 0.82f; kg = 0.96f; kb = 1.16f; } // Frio
    else if (light_preset == 3) { amb = v3(0.06f + 0.05f * hemi, 0.06f + 0.05f * hemi, 0.08f + 0.07f * hemi); kr = 1.25f; kg = 1.12f; kb = 0.98f; fill_k = 0.35f; } // Dramatico
    V3 h = norm(L + vdir);
    float ndh = dot(n, h); if (ndh < 0) ndh = 0;
    float shin = 6.0f + (1.0f - rough) * (1.0f - rough) * 140.0f;
    // pow(ndh, shin) por quadrados sucessivos
    float sp = ndh, e = 1.0f, acc = 1.0f;
    for (int i = 0; i < 8 && e < shin; ++i) { if (static_cast<int>(shin) & static_cast<int>(e)) acc *= sp; sp *= sp; e *= 2.0f; }
    float spec = acc * (1.0f - rough) * (render_mode ? 0.75f : 0.45f) * sh;
    float ndv = dot(n, vdir); if (ndv < 0) ndv = 0;
    float rim = (1.0f - ndv); rim = rim * rim * rim * (light_preset == 3 ? 0.42f : 0.22f);
    float key = ndl * (render_mode ? 1.05f : 0.95f) * sh;
    float r = base.x * (amb.x + key * kr + ndf * 0.22f * fill_k) + spec + rim * 0.8f;
    float g = base.y * (amb.y + key * kg + ndf * 0.24f * fill_k) + spec + rim * 0.85f;
    float b = base.z * (amb.z + key * kb + ndf * 0.30f * fill_k) + spec + rim;
    // mapeamento de tons suave + gama ~2
    auto tm = [](float c) { c = c / (1.0f + c * 0.35f) * 1.18f; c = clampf(c, 0, 1); return static_cast<uint32_t>(gfont::fsqrt(c) * 255.0f + 0.5f); };
    return 0xFF000000u | (tm(r) << 16) | (tm(g) << 8) | tm(b);
}
inline V3 to_linear(Color c) { float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f; return v3(r * r, g * g, b * b); }
} // namespace forma

inline void FormaApp::raster_object(const Cam& c, int oi, uint32_t* color, float* depth, uint8_t* ids, int32_t w, int32_t h, Shading mode) {
    using namespace forma;
    const Object& o = objs_[oi];
    MeshLib& ml = meshes();
    const Mesh& m = ml.mesh[o.prim];
    Xf xf;
    xf.build(o);
    V3 base = to_linear(o.color);
    float rough = o.rough / 100.0f;
    bool render_mode = mode == RENDER;
    float sx_scale = c.ortho ? 1.0f / (c.half_h * c.tx / c.ty) : 1.0f / c.tx;
    float sy_scale = c.ortho ? 1.0f / c.half_h : 1.0f / c.ty;
    const float NEAR = 0.05f;
    for (uint32_t t = 0; t + 2 < m.ni; t += 3) {
        PV in[3];
        for (int k = 0; k < 3; ++k) {
            uint32_t vi = m.v0 + ml.idx[m.i0 + t + k];
            V3 lp = deform_point(ml.pos[vi], o.deform);
            V3 wp = xf.point(lp);
            V3 d = wp - c.eye;
            in[k].view = v3(dot(d, c.r), dot(d, c.u), dot(d, c.f));
            in[k].world = wp;
            in[k].n = xf.normal(ml.nrm[vi]);
            in[k].local = ml.pos[vi];
        }
        // normal da face (para culling, deformacoes e sombreamento facetado)
        V3 fn = norm(cross(in[1].world - in[0].world, in[2].world - in[0].world));
        V3 to_cam = c.ortho ? c.f * -1.0f : (c.eye - in[0].world);
        bool back = dot(fn, to_cam) < 0;
        if (back && !m.two_sided) continue;
        if (!o.smooth || o.deform != DEF_NONE) for (auto& v : in) v.n = fn;
        if (back && m.two_sided) for (auto& v : in) v.n = v.n * -1.0f;
        // recorte no plano proximo (perspectiva)
        PV poly[4];
        int np = 0;
        if (c.ortho) { poly[0] = in[0]; poly[1] = in[1]; poly[2] = in[2]; np = 3; }
        else {
            for (int k = 0; k < 3; ++k) {
                const PV& a = in[k];
                const PV& b = in[(k + 1) % 3];
                bool ain = a.view.z >= NEAR, bin = b.view.z >= NEAR;
                if (ain) poly[np++] = a;
                if (ain != bin && np < 4) {
                    float s = (NEAR - a.view.z) / (b.view.z - a.view.z);
                    PV q;
                    q.view = a.view + (b.view - a.view) * s;
                    q.world = a.world + (b.world - a.world) * s;
                    q.n = a.n + (b.n - a.n) * s;
                    q.local = a.local + (b.local - a.local) * s;
                    poly[np++] = q;
                }
            }
            if (np < 3) continue;
        }
        ++tris_;
        // projeta
        float X[4], Y[4], IZ[4];
        for (int k = 0; k < np; ++k) {
            float z = poly[k].view.z;
            float nx = c.ortho ? poly[k].view.x * sx_scale : poly[k].view.x / z * sx_scale;
            float ny = c.ortho ? poly[k].view.y * sy_scale : poly[k].view.y / z * sy_scale;
            X[k] = (nx * 0.5f + 0.5f) * w;
            Y[k] = (0.5f - ny * 0.5f) * h;
            IZ[k] = c.ortho ? 1.0f : 1.0f / z;
        }
        for (int f = 1; f + 1 < np; ++f) {
            int ia = 0, ib = f, ic = f + 1;
            float area = (X[ib] - X[ia]) * (Y[ic] - Y[ia]) - (X[ic] - X[ia]) * (Y[ib] - Y[ia]);
            if (area == 0) continue;
            float inv_area = 1.0f / area;
            int32_t x0 = kstd::max_i32(0, static_cast<int32_t>(kmin(X[ia], kmin(X[ib], X[ic]))));
            int32_t x1 = kstd::min_i32(w - 1, static_cast<int32_t>(kmax(X[ia], kmax(X[ib], X[ic]))) + 1);
            int32_t y0 = kstd::max_i32(0, static_cast<int32_t>(kmin(Y[ia], kmin(Y[ib], Y[ic]))));
            int32_t y1 = kstd::min_i32(h - 1, static_cast<int32_t>(kmax(Y[ia], kmax(Y[ib], Y[ic]))) + 1);
            if (x0 > x1 || y0 > y1) continue;
            // atributos pre-divididos por z (correcao de perspectiva)
            V3 nA = poly[ia].n * IZ[ia], nB = poly[ib].n * IZ[ib], nC = poly[ic].n * IZ[ic];
            V3 wA = poly[ia].world * IZ[ia], wB = poly[ib].world * IZ[ib], wC = poly[ic].world * IZ[ic];
            V3 lA = poly[ia].local * IZ[ia], lB = poly[ib].local * IZ[ib], lC = poly[ic].local * IZ[ic];
            float zA = poly[ia].view.z, zB = poly[ib].view.z, zC = poly[ic].view.z;
            for (int32_t y = y0; y <= y1; ++y) {
                float fy = y + 0.5f;
                for (int32_t x = x0; x <= x1; ++x) {
                    float fx = x + 0.5f;
                    float wa = ((X[ib] - fx) * (Y[ic] - fy) - (X[ic] - fx) * (Y[ib] - fy)) * inv_area;
                    float wb = ((X[ic] - fx) * (Y[ia] - fy) - (X[ia] - fx) * (Y[ic] - fy)) * inv_area;
                    float wc = 1.0f - wa - wb;
                    if (wa < 0 || wb < 0 || wc < 0) continue;
                    float iz = wa * IZ[ia] + wb * IZ[ib] + wc * IZ[ic];
                    float dval = c.ortho ? 1.0f / (wa * zA + wb * zB + wc * zC) : iz;
                    size_t pi = static_cast<size_t>(y) * w + x;
                    if (dval <= depth[pi]) continue;
                    depth[pi] = dval;
                    ids[pi] = static_cast<uint8_t>(oi);
                    float rz = 1.0f / iz;
                    V3 n = norm((nA * wa + nB * wb + nC * wc) * rz);
                    V3 wp = (wA * wa + wB * wb + wC * wc) * rz;
                    V3 vdir = c.ortho ? c.f * -1.0f : norm(c.eye - wp);
                    V3 px_base = o.tex ? eval_texture(base, (lA * wa + lB * wb + lC * wc) * rz, o.tex) : base;
                    // deslocamento pela normal (normal offset) evita "acne" de sombra
                    float sh = render_mode ? (0.25f + 0.75f * shadow_at(wp + n * (sm_half_ * 0.012f))) : 1.0f;
                    color[pi] = shade(n, vdir, px_base, rough, sh, render_mode, light_preset_);
                }
            }
        }
    }
}

inline void FormaApp::render_scene(uint32_t* color, float* depth, uint8_t* ids, int32_t w, int32_t h, Shading mode, bool final_q) {
    (void)final_q;
    using namespace forma;
    Cam c = camera(w, h);
    tris_ = 0;
    bool render_mode = mode == RENDER;
    if (render_mode) build_shadow_map();
    // fundo + chao (grade nos modos de edicao, estudio no Render)
    float floor_y = 0.0f;
    if (render_mode) {
        floor_y = 1e9f;
        for (int i = 0; i < count_; ++i) if (objs_[i].visible) floor_y = kmin(floor_y, objs_[i].pos.y - objs_[i].scl.y * (objs_[i].prim == PLANE ? 0.0f : 1.0f));
        if (floor_y > 1e8f) floor_y = 0;
        if (floor_y > 0) floor_y = 0;
    }
    float sx_scale = c.ortho ? (c.half_h * c.tx / c.ty) : c.tx;
    float sy_scale = c.ortho ? c.half_h : c.ty;
    // linha anterior do ponto no chao (derivadas para a grade AA)
    static constinit float prev_x[4096], prev_z[4096];
    for (int32_t y = 0; y < h; ++y) {
        float ny = 0.5f - (y + 0.5f) / h;  // -0.5..0.5
        float ty = static_cast<float>(y) / (h > 1 ? h - 1 : 1);
        uint32_t top = render_mode ? 0xFF4A4D55u : 0xFF2E3036u, bot = render_mode ? 0xFF8E9199u : 0xFF1E1F23u;
        auto lerpc = [](uint32_t a, uint32_t b, float t) {
            uint32_t r = static_cast<uint32_t>(((a >> 16) & 255) + (static_cast<float>((b >> 16) & 255) - ((a >> 16) & 255)) * t);
            uint32_t g = static_cast<uint32_t>(((a >> 8) & 255) + (static_cast<float>((b >> 8) & 255) - ((a >> 8) & 255)) * t);
            uint32_t bb = static_cast<uint32_t>((a & 255) + (static_cast<float>(b & 255) - (a & 255)) * t);
            return 0xFF000000u | (r << 16) | (g << 8) | bb;
        };
        uint32_t bg = lerpc(top, bot, ty);
        float lastx = 0, lastz = 0;
        for (int32_t x = 0; x < w; ++x) {
            size_t pi = static_cast<size_t>(y) * w + x;
            depth[pi] = 0.0f;
            ids[pi] = 0xFF;
            uint32_t px = bg;
            float nx = (x + 0.5f) / w - 0.5f;
            V3 dir, org;
            if (c.ortho) { dir = c.f; org = c.eye + c.r * (nx * 2.0f * sx_scale) + c.u * (ny * 2.0f * sy_scale); }
            else { dir = norm(c.f + c.r * (nx * 2.0f * sx_scale) + c.u * (ny * 2.0f * sy_scale)); org = c.eye; }
            float px_fx = 0, px_fz = 0;
            bool hit = false;
            if (dir.y * (org.y - floor_y) < 0) {
                float t = (floor_y - org.y) / dir.y;
                V3 p = org + dir * t;
                hit = true;
                px_fx = p.x; px_fz = p.z;
                if (render_mode) {
                    // chao de estudio: luz principal + sombra, esvanecendo no fundo
                    float sh = shadow_at(p);
                    float dist = len(v3(p.x - target_.x, 0, p.z - target_.z));
                    float fade = clampf(1.0f - (dist - 6.0f) / 14.0f, 0.0f, 1.0f);
                    float lum = 0.60f + 0.32f * sh;
                    uint32_t fv = static_cast<uint32_t>(clampf(lum, 0, 1) * 214.0f);
                    uint32_t fl = 0xFF000000u | (fv << 16) | (fv << 8) | (fv + (fv < 250 ? 4 : 0));
                    px = lerpc(px, fl, fade);
                } else {
                    // grade: linhas a cada 1 m, maiores a cada 5 m, eixos X e Z coloridos
                    float fwx = x > 0 ? kabs(p.x - lastx) : 0.02f, fwz = x > 0 ? kabs(p.z - lastz) : 0.02f;
                    if (y > 0 && x < 4096) { fwx += kabs(p.x - prev_x[x]); fwz += kabs(p.z - prev_z[x]); }
                    float fw = kmax(fwx, fwz) + 1e-4f;
                    float fade = clampf(1.0f - t / (dist_ * 4.5f + 20.0f), 0.0f, 1.0f);
                    auto line_cov = [](float v, float step, float fwv) {
                        float m = v / step;
                        float f = m - static_cast<float>(static_cast<int32_t>(m >= 0 ? m + 0.5f : m - 0.5f));
                        float d = (f < 0 ? -f : f) * step / fwv;
                        return clampf(1.0f - d, 0.0f, 1.0f);
                    };
                    float minor = kmax(line_cov(p.x, 1.0f, fw), line_cov(p.z, 1.0f, fw)) * clampf(1.6f - fw * 6.0f, 0.0f, 1.0f);
                    float major = kmax(line_cov(p.x, 5.0f, fw), line_cov(p.z, 5.0f, fw));
                    float axx = line_cov(p.z, 1e6f, fw * 0.8f) * clampf(1.0f - kabs(p.z) / (fw * 1.5f), 0, 1);
                    float axz = line_cov(p.x, 1e6f, fw * 0.8f) * clampf(1.0f - kabs(p.x) / (fw * 1.5f), 0, 1);
                    auto blend = [](uint32_t a, uint32_t col, float k) {
                        uint32_t ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
                        uint32_t cr = (col >> 16) & 255, cg = (col >> 8) & 255, cb = col & 255;
                        uint32_t r = static_cast<uint32_t>(ar + (static_cast<float>(cr) - ar) * k);
                        uint32_t g = static_cast<uint32_t>(ag + (static_cast<float>(cg) - ag) * k);
                        uint32_t b = static_cast<uint32_t>(ab + (static_cast<float>(cb) - ab) * k);
                        return 0xFF000000u | (r << 16) | (g << 8) | b;
                    };
                    px = blend(px, 0xFF5A5D66u, minor * 0.55f * fade);
                    px = blend(px, 0xFF6E727Cu, major * 0.75f * fade);
                    px = blend(px, 0xFFE0505Au, axx * fade);
                    px = blend(px, 0xFF4A8CF0u, axz * fade);
                }
            }
            if (hit) { lastx = px_fx; lastz = px_fz; if (x < 4096) { prev_x[x] = px_fx; prev_z[x] = px_fz; } }
            color[pi] = px;
        }
    }
    if (mode == WIRE) return;
    for (int oi = 0; oi < count_; ++oi) if (objs_[oi].visible) raster_object(c, oi, color, depth, ids, w, h, mode);
}

inline bool FormaApp::render_final() {
    if (!col_ || bw_ <= 0) return false;
    uint64_t t0 = ms_now();
    int32_t W = bw_ * 2, H = bh_ * 2;
    size_t n = static_cast<size_t>(W) * H;
    auto* c2 = static_cast<uint32_t*>(kmalloc(n * 4));
    auto* d2 = static_cast<float*>(kmalloc(n * 4));
    auto* i2 = static_cast<uint8_t*>(kmalloc(n));
    if (!c2 || !d2 || !i2) { if (c2) kfree(c2); if (d2) kfree(d2); if (i2) kfree(i2); return false; }
    render_scene(c2, d2, i2, W, H, RENDER, true);
    // reducao 2x2 (superamostragem)
    for (int32_t y = 0; y < bh_; ++y)
        for (int32_t x = 0; x < bw_; ++x) {
            uint32_t a = c2[(y * 2) * W + x * 2], b = c2[(y * 2) * W + x * 2 + 1], c = c2[(y * 2 + 1) * W + x * 2], d = c2[(y * 2 + 1) * W + x * 2 + 1];
            uint32_t r = (((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255) + ((d >> 16) & 255) + 2) / 4;
            uint32_t g = (((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255) + ((d >> 8) & 255) + 2) / 4;
            uint32_t bb = ((a & 255) + (b & 255) + (c & 255) + (d & 255) + 2) / 4;
            col_[y * bw_ + x] = 0xFF000000u | (r << 16) | (g << 8) | bb;
            ids_[y * bw_ + x] = i2[(y * 2) * W + x * 2];
        }
    kfree(c2); kfree(d2); kfree(i2);
    render_ms_ = static_cast<uint32_t>(ms_now() - t0);
    final_shown_ = true;
    shading_ = RENDER;
    // grava o BMP
    bool ok = false;
    if (env_.fs) {
        OmniFS& fs = *env_.fs;
        int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Imagens");
        if (dir >= 0) {
            char name[48];
            for (uint32_t i = 1; i < 1000; ++i) {
                kstd::strcpy_safe(name, "render_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ".bmp", sizeof(name));
                if (fs.find_child(dir, name) < 0) break;
            }
            kbuf out;
            if (img::encode_bmp(col_, bw_, bh_, out)) ok = fs.create_bin(dir, name, false, out.data, out.size) >= 0;
            out.release();
        }
    }
    kstd::strcpy_safe(status_, ok ? "Render salvo em /usuarios/admin/Imagens" : "Render concluído", sizeof(status_));
    if (env_.desk) env_.desk->notify("Forma 3D", status_, ok ? Tone::OK : Tone::NORMAL);
    return true;
}

inline bool FormaApp::export_obj(char* path_out, size_t pn) {
    if (!env_.fs) return false;
    using namespace forma;
    kbuf out;
    out.append("# Forma 3D — GiraOS\n");
    MeshLib& ml = meshes();
    uint32_t vbase = 1;
    for (int oi = 0; oi < count_; ++oi) {
        const Object& o = objs_[oi];
        if (!o.visible) continue;
        const Mesh& m = ml.mesh[o.prim];
        Xf xf;
        xf.build(o);
        out.append("o "); out.append(o.name); out.append("\n");
        for (uint32_t v = 0; v < m.nv; ++v) {
            V3 p = xf.point(deform_point(ml.pos[m.v0 + v], o.deform));
            V3 n = xf.normal(ml.nrm[m.v0 + v]);
            auto f6 = [&out](float f) {
                if (f < 0) { out.push('-'); f = -f; }
                int64_t ip = static_cast<int64_t>(f);
                out.append_i64(ip);
                out.push('.');
                int64_t frac = static_cast<int64_t>((f - static_cast<float>(ip)) * 10000.0f + 0.5f);
                if (frac >= 10000) frac = 9999;
                char d[5] = {static_cast<char>('0' + frac / 1000), static_cast<char>('0' + frac / 100 % 10), static_cast<char>('0' + frac / 10 % 10), static_cast<char>('0' + frac % 10), 0};
                out.append(d);
            };
            out.append("v "); f6(p.x); out.push(' '); f6(p.y); out.push(' '); f6(p.z); out.push('\n');
            out.append("vn "); f6(n.x); out.push(' '); f6(n.y); out.push(' '); f6(n.z); out.push('\n');
        }
        for (uint32_t t = 0; t + 2 < m.ni; t += 3) {
            out.append("f");
            for (int k = 0; k < 3; ++k) {
                uint32_t id = vbase + ml.idx[m.i0 + t + k];
                out.push(' '); out.append_u64(id); out.append("//"); out.append_u64(id);
            }
            out.push('\n');
        }
        vbase += m.nv;
    }
    OmniFS& fs = *env_.fs;
    int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/Modelos");
    bool ok = false;
    char name[48] = "cena.obj";
    if (dir >= 0) {
        for (uint32_t i = 1; i < 1000; ++i) {
            kstd::strcpy_safe(name, "cena_", sizeof(name)); kstd::cat_u64(name, i, sizeof(name)); kstd::strcat_safe(name, ".obj", sizeof(name));
            if (fs.find_child(dir, name) < 0) break;
        }
        int fnode = fs.create_bin(dir, name, false, out.data, out.size);
        ok = fnode >= 0;
        if (ok) persist_to_boot_volume(fs, env_.info, fnode);
    }
    out.release();
    if (path_out && pn) { kstd::strcpy_safe(path_out, "/usuarios/admin/Modelos/", pn); kstd::strcat_safe(path_out, name, pn); }
    kstd::strcpy_safe(status_, ok ? "OBJ exportado para /usuarios/admin/Modelos" : "Falha ao exportar OBJ", sizeof(status_));
    if (env_.desk) env_.desk->notify("Forma 3D", status_, ok ? Tone::OK : Tone::ERR);
    return ok;
}

// ======================================================================= interface
inline void FormaApp::render(Ui& ui, Rect body, bool focused) {
    (void)focused;
    ui_pct_ = ui.pct;
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    if (!count_ && !dirty_) default_scene();
    if (animate_) { tick_anim(ms_now()); redraw(); }
    g.fill_rect(body, t.dark ? rgba(30, 31, 35) : rgba(236, 236, 240));
    int32_t hh = ui.px(46);
    Rect header = {body.x, body.y, body.w, hh};
    bool narrow = body.w < ui.px(900);
    int32_t pw = narrow ? 0 : kstd::clamp_i32(body.w / 4, ui.px(260), ui.px(310));
    int32_t tw = ui.px(48);
    Rect tools = {body.x, header.bottom(), tw, body.bottom() - header.bottom()};
    Rect panel = {body.right() - pw, header.bottom(), pw, body.bottom() - header.bottom()};
    view_ = {tools.right(), header.bottom(), body.w - tw - pw, body.bottom() - header.bottom()};
    render_header(ui, header);
    // barra de ferramentas vertical
    g.fill_rect(tools, t.dark ? rgba(38, 39, 44) : rgba(246, 246, 248));
    g.vline(tools.right() - 1, tools.y, tools.bottom(), t.divider);
    static constexpr uint16_t TI[3] = {gfont::ICON_FULLSCREEN, gfont::ICON_REFRESH, gfont::ICON_SNAP};
    for (int i = 0; i < 3; ++i) ui.icon_button({tools.x + ui.px(6), tools.y + ui.px(10) + i * ui.px(42), ui.px(36), ui.px(36)}, TI[i], Hit::APP, app_ctrl(WIN_FORMA, C_TOOL + i), tool_ == i);
    g.hline(tools.x + ui.px(10), tools.right() - ui.px(10), tools.y + ui.px(140), t.divider);
    ui.icon_button({tools.x + ui.px(6), tools.y + ui.px(150), ui.px(36), ui.px(36)}, gfont::ICON_SEARCH, Hit::APP, app_ctrl(WIN_FORMA, C_FRAME));
    ui.icon_button({tools.x + ui.px(6), tools.y + ui.px(192), ui.px(36), ui.px(36)}, gfont::ICON_DESKTOPS, Hit::APP, app_ctrl(WIN_FORMA, C_NAV), nav_pan_);
    ui.icon_button({tools.x + ui.px(6), tools.y + ui.px(234), ui.px(36), ui.px(36)}, gfont::ICON_PLAY, Hit::APP, app_ctrl(WIN_FORMA, C_ANIM), animate_);
    // viewport
    if (ensure_buffers(view_.w, view_.h)) {
        if (dirty_ && !final_shown_) {
            uint64_t t0 = ms_now();
            render_scene(col_, dep_, ids_, bw_, bh_, shading_, false);
            render_ms_ = static_cast<uint32_t>(ms_now() - t0);
            // contorno da selecao (a partir do buffer de ids)
            if (sel_ >= 0 && shading_ != WIRE) {
                Color ac = t.accent;
                uint32_t acc = 0xFF000000u | (static_cast<uint32_t>(ac.r) << 16) | (static_cast<uint32_t>(ac.g) << 8) | ac.b;
                for (int32_t y = 1; y < bh_ - 1; ++y)
                    for (int32_t x = 1; x < bw_ - 1; ++x) {
                        size_t i = static_cast<size_t>(y) * bw_ + x;
                        bool in = ids_[i] == sel_;
                        bool edge = false;
                        for (int k = 0; k < 4 && !edge; ++k) {
                            static constexpr int DX[4] = {1, -1, 0, 0}, DY[4] = {0, 0, 1, -1};
                            for (int s = 1; s <= 2 && !edge; ++s) {
                                size_t j = static_cast<size_t>(y + DY[k] * s < 0 ? 0 : (y + DY[k] * s >= bh_ ? bh_ - 1 : y + DY[k] * s)) * bw_ + (x + DX[k] * s < 0 ? 0 : (x + DX[k] * s >= bw_ ? bw_ - 1 : x + DX[k] * s));
                                if ((ids_[j] == sel_) != in) edge = true;
                            }
                        }
                        if (edge && in) col_[i] = acc;
                    }
            }
            dirty_ = false;
        }
        g.blit(view_.x, view_.y, col_, bw_, bh_, bw_);
        Cam c = camera(bw_, bh_);
        Rect saved = g.clip();
        g.set_clip(view_.intersect(saved));
        draw_overlays(ui, c);
        g.set_clip(saved);
    } else {
        g.text_center(view_, "Memória insuficiente para a viewport", t.text3, ui.font(Type::body));
    }
    if (pw) render_panel(ui, panel);
}

inline void FormaApp::render_header(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(40, 41, 46) : rgba(248, 248, 250));
    g.hline(r.x, r.right(), r.bottom() - 1, t.divider);
    int32_t x = r.x + ui.px(12);
    g.text(x, g.vcenter(r, ui.font(Type::body_bold)), "Adicionar", t.text2, ui.font(Type::body_bold));
    x += g.text_width("Adicionar", ui.font(Type::body_bold)) + ui.px(10);
    static constexpr uint16_t PI[forma::PRIM_COUNT] = {gfont::ICON_CUBE, gfont::ICON_SPHERE, gfont::ICON_DISK, gfont::ICON_ARROW_UP, gfont::ICON_RUN, gfont::ICON_LAYERS, gfont::ICON_SETTINGS};
    bool compact = r.w < ui.px(1150);
    for (int p = 0; p < forma::PRIM_COUNT; ++p) {
        const char* nm = forma::prim_name(p);
        int32_t w = compact ? ui.px(34) : g.text_width(nm, ui.font(Type::body_med)) + ui.px(40);
        Rect b = {x, r.y + ui.px(7), w, r.h - ui.px(14)};
        ui.button(b, compact ? "" : nm, Hit::APP, app_ctrl(WIN_FORMA, C_ADD + p), Ui::Btn::SUBTLE, PI[p]);
        x += w + ui.px(2);
    }
    // direita: modo de sombreamento + renderizar + exportar
    int32_t rx = r.right() - ui.px(10);
    Rect exp = {rx - ui.px(118), r.y + ui.px(8), ui.px(118), r.h - ui.px(16)};
    ui.button(exp, "Exportar OBJ", Hit::APP, app_ctrl(WIN_FORMA, C_EXPORT), Ui::Btn::SECONDARY, gfont::ICON_DOWNLOAD);
    rx = exp.x - ui.px(8);
    Rect ren = {rx - ui.px(122), r.y + ui.px(8), ui.px(122), r.h - ui.px(16)};
    ui.button(ren, "Renderizar", Hit::APP, app_ctrl(WIN_FORMA, C_RENDER), Ui::Btn::PRIMARY, gfont::ICON_IMAGE);
    rx = ren.x - ui.px(12);
    static constexpr const char* SH[3] = {"Sólido", "Arame", "Render"};
    int32_t sw = ui.px(74);
    Rect seg = {rx - sw * 3, r.y + ui.px(8), sw * 3, r.h - ui.px(16)};
    if (seg.x > x + ui.px(8)) {
        g.fill_round(seg, ui.px(7), t.dark ? rgba(255, 255, 255, 14) : rgba(0, 0, 0, 10));
        for (int i = 0; i < 3; ++i) {
            Rect c = {seg.x + i * sw + ui.px(2), seg.y + ui.px(2), sw - ui.px(4), seg.h - ui.px(4)};
            bool hv = ui.hot(c, Hit::APP, app_ctrl(WIN_FORMA, C_SHADE + i));
            if (shading_ == i) g.fill_round(c, ui.px(5), t.dark ? rgba(255, 255, 255, 36) : rgba(255, 255, 255));
            else if (hv) g.fill_round(c, ui.px(5), t.hover);
            g.text_center(c, SH[i], shading_ == i ? t.text : t.text2, ui.font(shading_ == i ? Type::body_bold : Type::body));
        }
    }
}

inline void FormaApp::draw_gizmo(Ui& ui, const Cam& c) {
    if (sel_ < 0) return;
    Compositor& g = *ui.g;
    float cx, cy, cz;
    if (!project(c, objs_[sel_].pos, cx, cy, cz)) return;
    cx += view_.x; cy += view_.y;
    float L = dist_ * 0.16f;
    static constexpr Color AX[3] = {{236, 72, 86, 255}, {120, 206, 80, 255}, {72, 140, 244, 255}};
    int hv = drag_ == 3 ? drag_axis_ : gizmo_hit(c, last_mx_ - view_.x, last_my_ - view_.y);
    for (int a = 0; a < 3; ++a) {
        forma::V3 e = objs_[sel_].pos + forma::v3(a == 0 ? L : 0, a == 1 ? L : 0, a == 2 ? L : 0);
        float ex, ey, ez;
        if (!project(c, e, ex, ey, ez)) continue;
        ex += view_.x; ey += view_.y;
        Color col = hv == a ? lighten(AX[a], 70) : AX[a];
        float wdt = static_cast<float>(ui.px(hv == a ? 3 : 2)) + 0.5f;
        if (tool_ == T_ROTATE) {
            g.stroke_circle(cx, cy, static_cast<float>(ui.px(46 + a * 10)), wdt, with_alpha(col, 200));
            continue;
        }
        g.line(cx, cy, ex, ey, wdt, col);
        float vx = ex - cx, vy = ey - cy, l = gfont::fsqrt(vx * vx + vy * vy);
        if (l < 1) continue;
        vx /= l; vy /= l;
        float s = static_cast<float>(ui.px(9));
        if (tool_ == T_SCALE) {
            g.fill_round({static_cast<int32_t>(ex - s * 0.6f), static_cast<int32_t>(ey - s * 0.6f), static_cast<int32_t>(s * 1.2f), static_cast<int32_t>(s * 1.2f)}, ui.px(2), col);
        } else {
            float pts[6] = {ex + vx * s, ey + vy * s, ex - vy * s * 0.55f, ey + vx * s * 0.55f, ex + vy * s * 0.55f, ey - vx * s * 0.55f};
            g.fill_poly(pts, 3, col);
        }
    }
    g.fill_circle(cx, cy, static_cast<float>(ui.px(4)), rgba(255, 255, 255));
}

inline void FormaApp::draw_axes_widget(Ui& ui, const Cam& c) {
    Compositor& g = *ui.g;
    float R = static_cast<float>(ui.px(34));
    float cx = view_.right() - R - ui.px(16), cy = view_.y + R + ui.px(16);
    g.fill_circle(cx, cy, R + ui.px(6), rgba(0, 0, 0, 70));
    static constexpr Color AX[3] = {{236, 72, 86, 255}, {120, 206, 80, 255}, {72, 140, 244, 255}};
    static constexpr const char* NM[3] = {"X", "Y", "Z"};
    // desenha do mais distante para o mais proximo
    int order[3] = {0, 1, 2};
    float depth[3];
    for (int a = 0; a < 3; ++a) { forma::V3 ax = forma::v3(a == 0, a == 1, a == 2); depth[a] = forma::dot(ax, c.f); }
    for (int i = 0; i < 3; ++i) for (int j = i + 1; j < 3; ++j) if (depth[order[j]] > depth[order[i]]) { int tmp = order[i]; order[i] = order[j]; order[j] = tmp; }
    for (int k = 0; k < 3; ++k) {
        int a = order[k];
        forma::V3 ax = forma::v3(a == 0, a == 1, a == 2);
        float x = cx + forma::dot(ax, c.r) * R, y = cy - forma::dot(ax, c.u) * R;
        g.line(cx, cy, x, y, 2.0f, AX[a]);
        g.fill_circle(x, y, static_cast<float>(ui.px(9)), AX[a]);
        g.text_center({static_cast<int32_t>(x) - ui.px(9), static_cast<int32_t>(y) - ui.px(9), ui.px(18), ui.px(18)}, NM[a], rgba(20, 20, 24), ui.font(Font{10, Weight::BOLD, false}));
    }
}

inline void FormaApp::draw_overlays(Ui& ui, const Cam& c) {
    Compositor& g = *ui.g;
    // arame (modo Arame ou Wireframe-on-Shaded)
    if (shading_ == WIRE || wire_overlay_) {
        forma::MeshLib& ml = forma::meshes();
        for (int oi = 0; oi < count_; ++oi) {
            const forma::Object& o = objs_[oi];
            if (!o.visible) continue;
            const forma::Mesh& m = ml.mesh[o.prim];
            forma::Xf xf;
            xf.build(o);
            Color col = shading_ == WIRE
                ? (oi == sel_ ? ui.t->accent : rgba(205, 208, 216, 170))
                : (oi == sel_ ? with_alpha(ui.t->accent, 140) : rgba(20, 22, 28, 95));
            for (uint32_t e = 0; e + 1 < m.ne; e += 2) {
                forma::V3 a = xf.point(forma::deform_point(ml.pos[m.v0 + ml.edge[m.e0 + e]], o.deform));
                forma::V3 b = xf.point(forma::deform_point(ml.pos[m.v0 + ml.edge[m.e0 + e + 1]], o.deform));
                float ax, ay, az, bx, by, bz;
                if (!project(c, a, ax, ay, az) || !project(c, b, bx, by, bz)) continue;
                g.line(view_.x + ax, view_.y + ay, view_.x + bx, view_.y + by, oi == sel_ ? 1.3f : 0.9f, col);
            }
        }
    }
    if (!final_shown_) draw_gizmo(ui, c);
    draw_axes_widget(ui, c);
    // textos e controles rapidos da cena (Luz / Malha / Desfazer)
    static constexpr const char* LP[4] = {"Estúdio", "Quente", "Frio", "Dramático"};
    Font cf = ui.font(Type::caption);
    char l1[128];
    kstd::strcpy_safe(l1, ortho_ ? "Ortográfica" : "Perspectiva", sizeof(l1));
    kstd::strcat_safe(l1, " · ", sizeof(l1));
    kstd::strcat_safe(l1, shading_ == SOLID ? "Sólido" : (shading_ == WIRE ? "Arame" : (final_shown_ ? "Render final (2×2 SSAA)" : "Render")), sizeof(l1));
    kstd::strcat_safe(l1, " · Luz ", sizeof(l1));
    kstd::strcat_safe(l1, LP[light_preset_ & 3], sizeof(l1));
    if (wire_overlay_) kstd::strcat_safe(l1, " · Malha", sizeof(l1));
    bool light_bg = shading_ == RENDER;
    Color ov = light_bg ? rgba(30, 32, 38, 220) : rgba(235, 235, 240, 220);
    g.text(view_.x + ui.px(14), view_.y + ui.px(12), l1, ov, ui.font(Type::body_med));
    if (sel_ >= 0) g.text(view_.x + ui.px(14), view_.y + ui.px(32), objs_[sel_].name, ui.t->accent_text, cf);
    // botoes flutuantes de malha, luz e desfazer
    int32_t qy = view_.y + ui.px(52), qx = view_.x + ui.px(14);
    ui.button({qx, qy, ui.px(74), ui.px(24)}, "Malha (W)", Hit::APP, app_ctrl(WIN_FORMA, C_WIRE_OV), wire_overlay_ ? Ui::Btn::PRIMARY : Ui::Btn::SUBTLE);
    qx += ui.px(78);
    ui.button({qx, qy, ui.px(84), ui.px(24)}, LP[light_preset_ & 3], Hit::APP, app_ctrl(WIN_FORMA, C_LIGHT), Ui::Btn::SUBTLE);
    qx += ui.px(88);
    if (undo_n_ > 0) ui.button({qx, qy, ui.px(74), ui.px(24)}, "Desfazer", Hit::APP, app_ctrl(WIN_FORMA, C_UNDO), Ui::Btn::SUBTLE);
    char st[160] = "";
    kstd::cat_u64(st, static_cast<uint64_t>(count_), sizeof(st)); kstd::strcat_safe(st, " objetos · ", sizeof(st));
    kstd::cat_u64(st, tris_, sizeof(st)); kstd::strcat_safe(st, " triângulos · ", sizeof(st));
    kstd::cat_u64(st, render_ms_, sizeof(st)); kstd::strcat_safe(st, " ms", sizeof(st));
    if (modal_) {
        kstd::strcat_safe(st, modal_ == 'g' ? "  ·  MOVER" : (modal_ == 'r' ? "  ·  GIRAR" : "  ·  ESCALAR"), sizeof(st));
        if (modal_axis_ >= 0) { kstd::strcat_safe(st, " em ", sizeof(st)); kstd::strcat_safe(st, modal_axis_ == 0 ? "X" : (modal_axis_ == 1 ? "Y" : "Z"), sizeof(st)); }
        kstd::strcat_safe(st, " (Enter confirma, Esc cancela)", sizeof(st));
    }
    g.text(view_.x + ui.px(14), view_.bottom() - ui.px(24), st, with_alpha(ov, 200), cf);
    const char* hint = nav_pan_ ? "Arrastar: mover a vista · Roda: zoom" : "Arrastar: orbitar · Botão direito: mover a vista · Roda: zoom · G/R/S · W/L";
    g.text_right(view_.right() - ui.px(14), view_.bottom() - ui.px(24), hint, with_alpha(ov, 150), cf);
}

inline void FormaApp::field_row(Ui& ui, Rect r, const char* label, const float* v, int field_base, const char* unit) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.text(r.x, r.y, label, t.text2, ui.font(Type::caption));
    int32_t cw = (r.w - ui.px(8)) / 3;
    static constexpr Color AX[3] = {{236, 72, 86, 255}, {120, 206, 80, 255}, {72, 140, 244, 255}};
    for (int k = 0; k < 3; ++k) {
        Rect c = {r.x + k * (cw + ui.px(4)), r.y + ui.px(16), cw, ui.px(28)};
        g.fill_round(c, ui.px(6), t.input);
        g.fill_round({c.x, c.y, ui.px(3), c.h}, ui.px(1), AX[k], corner::LEFT);
        Rect mi = {c.x + ui.px(2), c.y, ui.px(20), c.h}, pl = {c.right() - ui.px(22), c.y, ui.px(20), c.h};
        bool hm = ui.hot(mi, Hit::APP, app_ctrl(WIN_FORMA, C_FIELD + (field_base + k) * 2));
        bool hp = ui.hot(pl, Hit::APP, app_ctrl(WIN_FORMA, C_FIELD + (field_base + k) * 2 + 1));
        g.text_center(mi, "‹", hm ? t.text : t.text3, ui.font(Type::body_bold));
        g.text_center(pl, "›", hp ? t.text : t.text3, ui.font(Type::body_bold));
        char s[24] = "";
        float val = v[k];
        bool neg = val < 0;
        if (neg) val = -val;
        int32_t ip = static_cast<int32_t>(val), fp = static_cast<int32_t>((val - ip) * 100.0f + 0.5f);
        if (fp >= 100) { ++ip; fp -= 100; }
        if (neg && (ip || fp)) kstd::strcat_safe(s, "−", sizeof(s));
        kstd::cat_u64(s, static_cast<uint64_t>(ip), sizeof(s));
        if (unit[0] != '\xC2') { kstd::strcat_safe(s, ",", sizeof(s)); if (fp < 10) kstd::strcat_safe(s, "0", sizeof(s)); kstd::cat_u64(s, static_cast<uint64_t>(fp), sizeof(s)); }
        kstd::strcat_safe(s, unit, sizeof(s));
        Font nf = ui.font(Font{12, Weight::MEDIUM, false, gfont::Family::UI, true});
        g.text_center({mi.right(), c.y, pl.x - mi.right(), c.h}, s, t.text, nf);
    }
}

inline void FormaApp::render_panel(Ui& ui, Rect r) {
    Compositor& g = *ui.g;
    const Theme& t = *ui.t;
    g.fill_rect(r, t.dark ? rgba(36, 37, 42) : rgba(246, 246, 248));
    g.vline(r.x, r.y, r.bottom(), t.divider);
    int32_t x = r.x + ui.px(14), w = r.w - ui.px(28);
    int32_t y = r.y + ui.px(12);
    ui.section(x, y, "CENA");
    y += ui.px(20);
    int32_t rh = ui.px(30);
    int maxrows = kstd::max_i32(3, (r.h / 3) / rh);
    for (int i = 0; i < count_ && i < maxrows; ++i) {
        Rect row = {x - ui.px(4), y, w + ui.px(8), rh - ui.px(2)};
        bool hv = ui.hot(row, Hit::APP, app_ctrl(WIN_FORMA, C_SEL + i));
        ui.row_bg(row, i == sel_, hv);
        static constexpr uint16_t PI[forma::PRIM_COUNT] = {gfont::ICON_CUBE, gfont::ICON_SPHERE, gfont::ICON_DISK, gfont::ICON_ARROW_UP, gfont::ICON_RUN, gfont::ICON_LAYERS, gfont::ICON_SETTINGS};
        g.fill_circle(row.x + ui.px(14), row.y + row.h * 0.5f, static_cast<float>(ui.px(5)), objs_[i].color);
        g.icon(row.x + ui.px(26), row.y + (row.h - ui.px(15)) / 2, ui.px(15), PI[objs_[i].prim], t.text2);
        g.text(row.x + ui.px(48), g.vcenter(row, ui.font(Type::body)), objs_[i].name, objs_[i].visible ? t.text : t.text3, ui.font(i == sel_ ? Type::body_bold : Type::body), row.w - ui.px(84));
        Rect eye = {row.right() - ui.px(30), row.y + ui.px(2), ui.px(26), row.h - ui.px(4)};
        ui.icon_button(eye, objs_[i].visible ? gfont::ICON_SUN : gfont::ICON_MOON, Hit::APP, app_ctrl(WIN_FORMA, C_VIS + i));
        y += rh;
    }
    if (count_ > maxrows) { char more[32] = "+"; kstd::cat_u64(more, static_cast<uint64_t>(count_ - maxrows), sizeof(more)); kstd::strcat_safe(more, " objetos", sizeof(more)); g.text(x, y + ui.px(4), more, t.text3, ui.font(Type::caption)); y += ui.px(20); }
    y += ui.px(10);
    g.hline(x, x + w, y, t.divider);
    y += ui.px(12);
    if (sel_ < 0) {
        g.text(x, y, "Nenhum objeto selecionado", t.text3, ui.font(Type::body));
        g.text_wrapped({x, y + ui.px(24), w, ui.px(80)}, "Clique num objeto na viewport ou na lista. Use Adicionar para criar primitivas.", t.text3, ui.font(Type::caption));
        return;
    }
    forma::Object& o = objs_[sel_];
    ui.section(x, y, "OBJETO");
    y += ui.px(20);
    g.text(x, y, o.name, t.text, ui.font(Type::subtitle), w);
    y += ui.px(28);
    field_row(ui, {x, y, w, ui.px(46)}, "Posição (m)", &o.pos.x, 0, "");
    y += ui.px(52);
    field_row(ui, {x, y, w, ui.px(46)}, "Rotação", &o.rot.x, 3, "\xC2\xB0");
    y += ui.px(52);
    field_row(ui, {x, y, w, ui.px(46)}, "Escala", &o.scl.x, 6, "");
    y += ui.px(50);
    ui.button({x, y, (w - ui.px(6)) / 2, ui.px(26)}, "− Uniforme", Hit::APP, app_ctrl(WIN_FORMA, C_UNI), Ui::Btn::SECONDARY);
    ui.button({x + (w + ui.px(6)) / 2, y, (w - ui.px(6)) / 2, ui.px(26)}, "+ Uniforme", Hit::APP, app_ctrl(WIN_FORMA, C_UNI + 1), Ui::Btn::SECONDARY);
    y += ui.px(36);
    ui.section(x, y, "MATERIAL");
    y += ui.px(20);
    int32_t sz = kstd::min_i32(ui.px(22), (w - ui.px(9) * (NSW - 1)) / NSW);
    for (int i = 0; i < NSW; ++i) {
        Rect d = {x + i * (sz + ui.px(5)), y, sz, sz};
        bool hv = ui.hot(d.inset(-ui.px(2)), Hit::APP, app_ctrl(WIN_FORMA, C_SW + i));
        g.fill_circle(d.x + sz * 0.5f, d.y + sz * 0.5f, sz * 0.5f, SWATCH[i]);
        bool same = SWATCH[i].r == o.color.r && SWATCH[i].g == o.color.g && SWATCH[i].b == o.color.b;
        if (same || hv) g.stroke_circle(d.x + sz * 0.5f, d.y + sz * 0.5f, sz * 0.5f + ui.px(3), 1.6f, same ? t.accent : t.text2);
    }
    y += sz + ui.px(14);
    g.text(x, y, "Rugosidade", t.text2, ui.font(Type::caption));
    char rv[8] = ""; kstd::cat_u64(rv, o.rough, sizeof(rv)); kstd::strcat_safe(rv, "%", sizeof(rv));
    g.text_right(x + w, y, rv, t.text2, ui.font(Type::caption));
    y += ui.px(16);
    rough_r_ = {x, y, w, ui.px(22)};
    ui.slider(rough_r_, o.rough * 10, Hit::APP, app_ctrl(WIN_FORMA, C_ROUGH));
    y += ui.px(32);
    Rect sm = {x, y, w, ui.px(24)};
    g.text(sm.x, g.vcenter(sm, ui.font(Type::body)), "Sombreamento suave", t.text, ui.font(Type::body));
    ui.toggle({sm.right() - ui.px(44), sm.y, ui.px(44), sm.h}, o.smooth, Hit::APP, app_ctrl(WIN_FORMA, C_SMOOTH), "Sombreamento suave");
    y += ui.px(30);
    if (y + ui.px(42) < r.bottom()) {
        g.text(x, y, "Textura procedural", t.text2, ui.font(Type::caption));
        y += ui.px(16);
        int32_t tw = (w - ui.px(4) * (forma::TEX_COUNT - 1)) / forma::TEX_COUNT;
        for (int i = 0; i < forma::TEX_COUNT; ++i) {
            Rect p = {x + i * (tw + ui.px(4)), y, tw, ui.px(22)};
            bool hv = ui.hot(p, Hit::APP, app_ctrl(WIN_FORMA, C_TEX + i));
            g.fill_round(p, ui.px(5), o.tex == i ? t.accent : (hv ? t.hover : t.input));
            g.text_center(p, forma::tex_name(i), o.tex == i ? rgba(255, 255, 255) : t.text2, ui.font(Font{10, Weight::MEDIUM, false}));
        }
        y += ui.px(28);
    }
    if (y + ui.px(42) < r.bottom()) {
        g.text(x, y, "Escultura / Deformação", t.text2, ui.font(Type::caption));
        y += ui.px(16);
        int32_t dw = (w - ui.px(4) * (forma::DEF_COUNT - 1)) / forma::DEF_COUNT;
        for (int i = 0; i < forma::DEF_COUNT; ++i) {
            Rect p = {x + i * (dw + ui.px(4)), y, dw, ui.px(22)};
            bool hv = ui.hot(p, Hit::APP, app_ctrl(WIN_FORMA, C_DEF + i));
            g.fill_round(p, ui.px(5), o.deform == i ? t.accent : (hv ? t.hover : t.input));
            g.text_center(p, forma::deform_name(i), o.deform == i ? rgba(255, 255, 255) : t.text2, ui.font(Font{10, Weight::MEDIUM, false}));
        }
        y += ui.px(30);
    }
    if (y + ui.px(28) < r.bottom()) {
        ui.button({x, y, (w - ui.px(6)) / 2, ui.px(28)}, "Duplicar", Hit::APP, app_ctrl(WIN_FORMA, C_DUP), Ui::Btn::SECONDARY, gfont::ICON_COPY);
        ui.button({x + (w + ui.px(6)) / 2, y, (w - ui.px(6)) / 2, ui.px(28)}, "Excluir", Hit::APP, app_ctrl(WIN_FORMA, C_DEL), Ui::Btn::DANGER, gfont::ICON_TRASH);
    }
}

