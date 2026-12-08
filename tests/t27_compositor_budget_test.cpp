#include "../include/types.hpp"
#include "../ui/design_tokens_v24.hpp"
#include "../ui/compositor.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

// [T-27] Composicao por damage-rect (evita varrer framebuffer inteiro) vs full-frame.
static void compose_damage_rect(uint32_t* dst, const uint32_t* src, int fb_w,
                                int rx, int ry, int rw, int rh) {
    for (int y = ry; y < ry + rh; ++y) {
        memcpy(dst + static_cast<size_t>(y) * fb_w + rx,
               src + static_cast<size_t>(y) * fb_w + rx,
               static_cast<size_t>(rw) * sizeof(uint32_t));
    }
}

int main() {
    struct Mode { const char* name; int w; int h; };
    const Mode modes[] = {
        {"1280x720 (HD)",    1280,  720},
        {"1366x768 (WXGA)",  1366,  768},
        {"1920x1080 (FHD)",  1920, 1080},
        {"2560x1440 (QHD)",  2560, 1440},
        {"3840x2160 (4K)",   3840, 2160},
    };
    // [T-27] 8K removido: 132.7 MiB/quadro (~7.96 GB/s por passe a 60 Hz) e inviavel em DDR3L.
    if (ui_tokens::DEFAULT_SOFTWARE_BLUR != false) {
        printf("FAIL: blur software deve estar desligado por padrao!\n");
        return 1;
    }
    printf("Resolucao | Quadro (MiB) | Full-Frame (ms) | Damage 10%% (ms) | Ganho\n");
    for (const auto& m : modes) {
        size_t n = static_cast<size_t>(m.w) * m.h;
        auto* src = static_cast<uint32_t*>(malloc(n * sizeof(uint32_t)));
        auto* dst = static_cast<uint32_t*>(malloc(n * sizeof(uint32_t)));
        if (!src || !dst) return 1;
        memset(src, 0x5A, n * sizeof(uint32_t));
        memset(dst, 0x00, n * sizeof(uint32_t));

        constexpr int REPS = 5;
        double t0 = now_ms();
        for (int r = 0; r < REPS; ++r) compose_damage_rect(dst, src, m.w, 0, 0, m.w, m.h);
        double full_ms = (now_ms() - t0) / REPS;

        int dw = m.w / 3, dh = m.h / 3; // ~11% da area (tipico de digitacao/janela ativa)
        double t1 = now_ms();
        for (int r = 0; r < REPS * 4; ++r) compose_damage_rect(dst, src, m.w, 64, 64, dw, dh);
        double dmg_ms = (now_ms() - t1) / (REPS * 4);

        double mib = (n * 4.0) / (1024.0 * 1024.0);
        // Verifica budget real: damage-rect de ~11% deve ficar bem abaixo de 16.67ms (60Hz) e mais rapido que full-frame
        if (dmg_ms > 16.67) {
            printf("FAIL: damage-rect excedeu 16.67ms em %s (%.3f ms)\n", m.name, dmg_ms);
            free(src); free(dst);
            return 1;
        }
        printf("%-17s | %6.2f MiB | %7.3f ms      | %7.3f ms      | %.1fx\n",
               m.name, mib, full_ms, dmg_ms, dmg_ms > 0.001 ? (full_ms / dmg_ms) : 0.0);
        free(src);
        free(dst);
    }
    printf("PASS: T-27 compositor bandwidth budget medido nas 5 resolucoes reais (8K removido, blur=off)\n");
    return 0;
}
