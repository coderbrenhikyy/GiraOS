// GiraOS Elite 1.0 — folha de amostras do compositor (fonte, icones, materiais).
//   gfx_sheet <saida.ppm> <largura> <altura> <papel> <escuro:0|1>
#include "../ui/compositor.hpp"

extern "C" {
void* malloc(size_t);
int   printf(const char*, ...);
int   open(const char*, int, ...);
long  write(int, const void*, size_t);
int   close(int);
}

static void save_ppm(const char* path, const uint32_t* px, uint32_t w, uint32_t h) {
    int fd = open(path, 0101 | 01000, 0644);
    if (fd < 0) return;
    char hdr[64] = "P6\n";
    kstd::cat_u64(hdr, w, sizeof(hdr)); kstd::strcat_safe(hdr, " ", sizeof(hdr));
    kstd::cat_u64(hdr, h, sizeof(hdr)); kstd::strcat_safe(hdr, "\n255\n", sizeof(hdr));
    write(fd, hdr, kstd::strlen(hdr));
    auto* row = static_cast<uint8_t*>(malloc(w * 3));
    for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) { uint32_t p = px[y * w + x]; row[x * 3] = (p >> 16) & 255; row[x * 3 + 1] = (p >> 8) & 255; row[x * 3 + 2] = p & 255; }
        write(fd, row, w * 3);
    }
    close(fd);
}

int main(int argc, char** argv) {
    if (argc < 6) { printf("uso: gfx_sheet out.ppm w h papel escuro\n"); return 2; }
    int64_t v;
    kstd::parse_i64(argv[2], v); uint32_t W = static_cast<uint32_t>(v);
    kstd::parse_i64(argv[3], v); uint32_t H = static_cast<uint32_t>(v);
    kstd::parse_i64(argv[4], v); uint8_t wp = static_cast<uint8_t>(v);
    kstd::parse_i64(argv[5], v); bool dark = v != 0;
    size_t ram = 512ULL << 20;
    void* mem = malloc(ram);
    MemoryManager mm;
    mm.init_raw(mem, ram, ram, ram);
    auto* vram = static_cast<uint32_t*>(malloc(W * H * 4));
    FramebufferInfo fb{reinterpret_cast<uint64_t>(vram), W * H * 4ULL, W, H, W, PixelOrder::BGRX};
    static Compositor g;
    g.init(fb, mm);
    Theme t = make_theme(dark, 0);
    g.build_wallpaper(wp, t.accent, dark);
    g.blit_wallpaper();

    // Painel Mica com tipografia
    Rect p1 = {40, 40, 820, 640};
    g.shadow(p1, 12, 28, 110, 8);
    g.mica(p1, 12, t.titlebar_tint);
    g.fill_round({p1.x, p1.y + 44, p1.w, p1.h - 44}, 12, t.window, corner::BOTTOM);
    g.stroke_round(p1, 12, t.border);
    // semaforo
    Color tl[3] = {rgba(255, 95, 87), rgba(254, 188, 46), rgba(40, 200, 64)};
    for (int i = 0; i < 3; ++i) g.fill_circle(p1.x + 22 + i * 20, p1.y + 22, 6, tl[i]);
    g.text_center({p1.x, p1.y, p1.w, 44}, "GiraOS Elite 1.0 — Tipografia", t.text, Type::body_bold);
    int32_t y = p1.y + 60, x = p1.x + 24;
    g.text(x, y, "Título grande GiraSans", t.text, Type::title_lg); y += 44;
    g.text(x, y, "Subtítulo semibold — Área de Trabalho", t.text, Type::title); y += 34;
    g.text(x, y, "Ação, coração, informação: ÁÉÍÓÚ ÂÊÔ ÃÕ Ç àèìòù äëïöü ñ", t.text, Type::subtitle); y += 28;
    g.text(x, y, "O rápido cão marrom salta sobre a raposa preguiçosa 0123456789", t.text, Type::body); y += 22;
    g.text(x, y, "The quick brown fox jumps over the lazy dog. (A-Z) [a-z] {x}", t.text2, Type::body); y += 22;
    g.text(x, y, "Medium: Configurações do sistema · Arquivos · Terminal", t.text, Type::body_med); y += 22;
    g.text(x, y, "Legenda pequena 11px — 30/11/2026 18:42 · 64% · 1,5 GB", t.text3, Type::caption); y += 22;
    g.text(x, y, "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ ©®™ °±×÷ €£ «» ¡¿ … — • ✓ ✗ ← ↑ → ↓", t.text, Type::body); y += 26;
    Font m{14, Weight::REGULAR, true};
    g.text(x, y, "int main() { return 0; } // mono: il1I|0O jrft {}[]()", t.text, m); y += 22;
    g.text(x, y, "for (size_t i = 0; i < n; ++i) printf(\"%d\\n\", v[i]);", rgba(130, 200, 255), m); y += 22;
    Font big{96, Weight::LIGHT, false};
    g.text(x, y, "18:42", t.text, big); y += 110;
    Font b2{24, Weight::BOLD, false};
    g.text(x, y, "Negrito 24 — Gira", t.text, b2);
    Font s9{9, Weight::REGULAR, false};
    g.text(x + 360, y + 8, "minúsculo 9px legível?", t.text2, s9);

    // Acrylic: menu iniciar de amostra
    Rect p2 = {900, 60, 420, 300};
    g.fill_circle(1000, 140, 70, rgba(255, 80, 80));
    g.fill_circle(1200, 260, 90, rgba(60, 200, 120));
    g.shadow(p2, 14, 30, 120, 10);
    g.acrylic(p2, 14, t.menu_tint);
    g.stroke_round(p2, 14, t.border_strong);
    g.text(p2.x + 20, p2.y + 16, "Acrylic (desfoque real)", t.text, Type::subtitle);
    // icones
    int32_t ix = p2.x + 20, iy = p2.y + 56;
    for (uint16_t i = 0; i < gfont::ICON_COUNT; ++i) {
        g.icon(ix, iy, 22, i, t.text);
        ix += 34;
        if (ix > p2.right() - 40) { ix = p2.x + 20; iy += 34; }
    }

    // Icones de app (squircles com degradê)
    struct App { uint16_t icon; Color a, b; };
    App apps[] = {{gfont::ICON_FOLDER, rgba(90, 170, 255), rgba(20, 100, 230)}, {gfont::ICON_TERMINAL, rgba(70, 70, 80), rgba(20, 20, 26)},
                  {gfont::ICON_CODE, rgba(80, 220, 160), rgba(10, 140, 120)}, {gfont::ICON_MUSIC, rgba(255, 110, 150), rgba(230, 40, 90)},
                  {gfont::ICON_SETTINGS, rgba(170, 170, 180), rgba(100, 100, 112)}, {gfont::ICON_CALCULATOR, rgba(255, 180, 60), rgba(240, 120, 20)},
                  {gfont::ICON_GLOBE, rgba(100, 200, 255), rgba(40, 110, 240)}, {gfont::ICON_PALETTE, rgba(200, 120, 255), rgba(130, 60, 230)}};
    int32_t ax = 900, ay = 400;
    for (const App& a : apps) {
        Rect r = {ax, ay, 64, 64};
        g.shadow(r, 15, 10, 80, 3);
        g.fill_round_vgradient(r, 15, a.a, a.b);
        g.stroke_round(r, 15, rgba(255, 255, 255, 40));
        g.icon_center(r, 36, a.icon, rgba(255, 255, 255), Weight::SEMIBOLD);
        ax += 80;
        if (ax > 1240) { ax = 900; ay += 80; }
    }
    // Logo
    Color lc[4] = {t.accent, rgba(175, 82, 222), rgba(255, 55, 135), rgba(50, 200, 210)};
    for (int k = 0; k < 4; ++k) g.icon(1240, 560, 80, static_cast<uint16_t>(gfont::ICON_LOGO_B0 + k), lc[k]);
    // controles
    Rect btn = {900, 580, 140, 32};
    g.fill_round(btn, 8, t.accent);
    g.text_center(btn, "Botão primário", t.on_accent, Type::body_med);
    Rect btn2 = {1050, 580, 140, 32};
    g.fill_round(btn2, 8, t.card);
    g.stroke_round(btn2, 8, t.border);
    g.text_center(btn2, "Secundário", t.text, Type::body);
    g.arc(960, 660, 22, 5, 0, 250, t.accent);
    g.line(1000, 690, 1200, 640, 2.5f, t.green);
    g.draw_cursor(1100, 650);
    save_ppm(argv[1], g.backbuffer(), W, H);
    printf("glifos em cache: %u, arena %zu KiB\n", gfont::engine().cached(), gfont::engine().arena_used() >> 10);
    return 0;
}
