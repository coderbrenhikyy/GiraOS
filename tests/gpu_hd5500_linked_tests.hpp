#pragma once
// GiraOS Elite v4.4 — testes do caminho LIGADO da Intel HD Graphics 5500.
//
// Frente GPU-HD5500 (2026-12-08). Ao contrario dos testes antigos do driver
// (v4_master/v4_extreme), que so exercitam a classe isolada, estes testes
// exercitam o CAMINHO DE PRODUCAO: PCI falso + BAR0 falso + MMIO falso +
// ::intel_gpu::bring_up_native_gpu() (o mesmo codigo que o HAL chama) ->
// singleton hd5500() -> compositor (present pelo driver + cursor HW) ->
// fallback GOP em cada falha. Nada aqui toca em hardware fisico, QEMU ou
// clang: tudo e host (ASan + UBSan + -Werror).
//
// Correcoes (2026-12-08): os fakes modelam os cenarios que os criticos
// exigiram — escrita parcial (PARTIAL_WRITES, F-01), leitura morta com
// escrita aplicada (DEAD_WRITES_APPLY, F-03), pipe sem clock (NO_CLOCK,
// F-02), stride do firmware (F-04), BAR0 medido (G-01), segunda GPU virtio
// (G-09) e contagem de escritas em CURCNTR (G-15). Cada achado tem um teste
// que falha sem a correcao (ver CORRECOES.md).
//
// O framebuffer e o MMIO falsos vivem em memoria BAIXA (< 4 GiB, via mmap com
// hint) porque DSPASURF/CURBASE sao registradores de 32 bits: em host, um
// malloc comum fica acima de 4 GiB e o bring-up recusaria (FB_PHYS_TOO_HIGH)
// por um motivo que nao existe em producao (la o heap e identidade fisica).
#include <sys/mman.h>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "../arch/gpu.hpp"
#include "../arch/intel_hd5500.hpp"
#include "../arch/intel_hd5500_boot.hpp"
#include "../arch/inspiron5558_backlight_hotkeys.hpp"
#include "../ui/compositor.hpp"

namespace gpu_hd5500_linked_t {

// ------------------------------------------------------------------ fakes
struct FakePci : pci::ConfigAccess {
    uint16_t vendor = 0x8086, device = 0x1616;
    uint64_t bar0 = 0xF0000000ULL;
    bool present = true;
    bool virtio_present = false; // G-09: segunda GPU (virtio-gpu) primaria
    uint64_t virtio_bar0 = 0xE0000000ULL;
    bool bar0_sizing = false;    // G-01: modelo de medicao de BAR (spec PCI)
    uint32_t read32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) override {
        if (!present) return 0xFFFFFFFFu;
        if (bus == 0 && dev == 3 && fn == 0 && virtio_present) {
            if (off == 0) return 0x1AF4u | (0x1050u << 16); // virtio-gpu
            if (off == 0x08) return 0x03000000u;
            if (off == 0x0C) return 0;
            if (off == 0x10) return static_cast<uint32_t>(virtio_bar0 & 0xFFFFFFFFULL);
            return 0;
        }
        if (bus != 0 || dev != 2 || fn != 0) return 0xFFFFFFFFu;
        if (off == 0) return static_cast<uint32_t>(vendor) | (static_cast<uint32_t>(device) << 16);
        if (off == 0x08) return 0x03000000u; // classe VGA
        if (off == 0x0C) return 0;           // header type 0, nao multifuncao
        if (off == 0x04) return 0;           // command
        if (off == 0x10) return bar0_sizing ? 0xFF000000u /* mascara de 16 MiB */ : static_cast<uint32_t>(bar0 & 0xFFFFFFFFULL);
        if (off == 0x14) return static_cast<uint32_t>(bar0 >> 32);
        return 0;
    }
    void write32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off, uint32_t v) override {
        if (bus != 0 || dev != 2 || fn != 0) return;
        if (off == 0x10) {
            if (v == 0xFFFFFFFFu) bar0_sizing = true;
            else { bar0_sizing = false; bar0 = v; } // restaura o BAR (mem_bar_size)
        }
    }
};

enum class MmioMode : uint8_t {
    NORMAL = 0,
    IGNORE_WRITES,     // escritas somem (readback diverge)
    DEAD,              // leitura 0xFFFFFFFF, escritas somem
    PARTIAL_WRITES,    // escritas aplicam, mas a leitura de DSPASURF diverge (F-01)
    DEAD_WRITES_APPLY, // leitura 0xFFFFFFFF, escritas APLICAM (F-03: o driver nao pode escrever sem ler)
    NO_CLOCK,          // contador de quadros parado (F-02: pipe sem clock)
};

struct FakeMmio {
    uint32_t regs[8192]{};
    MmioMode mode = MmioMode::NORMAL;
    bool ignore_port_writes = false;    // F-02: enable na porta ignorado
    bool coerce_dspacntr = false;       // F-02: HW coage os bits de formato de DSPACNTR
    bool ignore_curcntr_writes = false; // G-07: escrita em CURCNTR ignorada
    uint32_t curcntr_writes = 0;        // G-15: conta escritas em CURCNTR_A
    uint32_t frame = 0;                 // contador de quadros (REG_PIPEFRAME_A)
    bool dspasurf_written = false;      // F-01: o driver ja escreveu em DSPASURF
    static uint32_t rd(void* ctx, uint32_t r) {
        auto* f = static_cast<FakeMmio*>(ctx);
        if (r == ::intel_gpu::REG_PIPEFRAME_A) {
            if (f->mode == MmioMode::DEAD || f->mode == MmioMode::DEAD_WRITES_APPLY) return 0xFFFFFFFFu;
            if (f->mode == MmioMode::NO_CLOCK) return f->frame; // parado: pipe sem clock
            return f->frame++; // o pipe varre: cada leitura ve um quadro novo
        }
        if (f->mode == MmioMode::DEAD || f->mode == MmioMode::DEAD_WRITES_APPLY) return 0xFFFFFFFFu;
        // F-01: a divergencia de leitura so comeca DEPOIS de o driver
        // escrever em DSPASURF. Antes disso o save le o valor verdadeiro do
        // firmware (o plano estava funcionando); se o save lesse lixo, a
        // restauracao seria impossivel de testar — e o cenario real e "a
        // escrita do driver nao pega / a leitura diverge", nao "o firmware
        // programou lixo". Apos a restauracao a leitura continua divergindo
        // (o caminho de leitura esta quebrado), mas o ARRAY guarda o valor
        // do firmware — e o array que o teste confere.
        if (f->mode == MmioMode::PARTIAL_WRITES && r == ::intel_gpu::REG_DSPASURF && f->dspasurf_written) return 0xDEADBEEFu;
        if (f->coerce_dspacntr && r == ::intel_gpu::REG_DSPACNTR)
            return (f->regs[(r >> 2) & 8191u] & ~(0xFu << 26)) | (0x5u << 26);
        return f->regs[(r >> 2) & 8191u];
    }
    static void wr(void* ctx, uint32_t r, uint32_t v) {
        auto* f = static_cast<FakeMmio*>(ctx);
        if (f->mode == MmioMode::IGNORE_WRITES || f->mode == MmioMode::DEAD) return;
        if (f->ignore_port_writes && (r == ::intel_gpu::REG_PORT_EDP_A || r == ::intel_gpu::REG_PORT_HDMI_B)) return;
        if (f->ignore_curcntr_writes && r == ::intel_gpu::REG_CURCNTR_A) return;
        if (r == ::intel_gpu::REG_CURCNTR_A) ++f->curcntr_writes;
        if (r == ::intel_gpu::REG_DSPASURF) f->dspasurf_written = true;
        f->regs[(r >> 2) & 8191u] = v;
    }
    ::intel_gpu::MmioOps ops() { return ::intel_gpu::MmioOps{this, &rd, &wr}; }
    void set_pwm(bool enabled, uint16_t period, uint16_t duty) {
        regs[(inspiron_panel::REG_BLC_PWM_PCH_CTL1 >> 2) & 8191u] =
            enabled ? inspiron_panel::BLC_PWM_ENABLE_BIT : 0u;
        regs[(inspiron_panel::REG_BLC_PWM_PCH_CTL2 >> 2) & 8191u] =
            (static_cast<uint32_t>(period) << 16) | duty;
    }
    // Estado plausivel do firmware antes do modeset (F-01): pipe e plano
    // ligados, stride do GOP, superficie = fb, porta (ligada ou nao), cursor
    // desligado. Valores DISTINTOS dos que o driver programa — a restauracao
    // e observavel no array de registradores.
    void seed_firmware_state(uint32_t fb_phys, uint32_t stride, bool port_enabled) {
        regs[(::intel_gpu::REG_PIPEACONF >> 2) & 8191u] = 0x80000001u;
        regs[(::intel_gpu::REG_DSPACNTR >> 2) & 8191u] = 0x80000000u | (0x5u << 26);
        regs[(::intel_gpu::REG_DSPASTRIDE >> 2) & 8191u] = stride;
        regs[(::intel_gpu::REG_DSPASURF >> 2) & 8191u] = fb_phys;
        regs[(::intel_gpu::REG_PORT_EDP_A >> 2) & 8191u] = port_enabled ? 0x80000000u : 0u;
        regs[(::intel_gpu::REG_PORT_HDMI_B >> 2) & 8191u] = 0u;
        regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] = 0u;
        regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u] = 0u;
        regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] = 0u;
    }
    bool regs_match_firmware(uint32_t fb_phys, uint32_t stride, bool port_enabled) const {
        return regs[(::intel_gpu::REG_PIPEACONF >> 2) & 8191u] == 0x80000001u &&
               regs[(::intel_gpu::REG_DSPACNTR >> 2) & 8191u] == (0x80000000u | (0x5u << 26)) &&
               regs[(::intel_gpu::REG_DSPASTRIDE >> 2) & 8191u] == stride &&
               regs[(::intel_gpu::REG_DSPASURF >> 2) & 8191u] == fb_phys &&
               regs[(::intel_gpu::REG_PORT_EDP_A >> 2) & 8191u] == (port_enabled ? 0x80000000u : 0u) &&
               regs[(::intel_gpu::REG_PORT_HDMI_B >> 2) & 8191u] == 0u &&
               regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] == 0u;
    }
};

// Fabrica de MmioOps do teste: ignora o valor numerico do BAR0 (em host ele
// nao aponta para nada) e devolve os callbacks sobre o array falso. A
// assinatura nova recebe o tamanho medido do BAR0 (G-01).
inline ::intel_gpu::MmioOps test_mmio_factory(void* ctx, uint64_t, uint64_t) {
    auto* f = static_cast<FakeMmio*>(ctx);
    return f->ops();
}

// Fabrica que devolve MmioOps vazio (P2-3): o init do driver recusa e o
// bring-up tem que devolver INIT_FAILED com o driver desligado.
inline ::intel_gpu::MmioOps empty_mmio_factory(void*, uint64_t, uint64_t) {
    return ::intel_gpu::MmioOps{};
}

// Espera falsa: em host nao ha tempo real; o contador de quadros avanca por
// leitura, entao a espera e no-op e o teste nao dorme.
inline void test_wait_ms(uint32_t) {}

// Aloca `bytes` abaixo de 4 GiB (DSPASURF/CURBASE sao 32 bits). Devolve
// nullptr quando nao ha memoria baixa — o teste falha, sem presumir nada.
inline void* low_alloc(size_t bytes) {
    static uintptr_t hint = 0x10000000ULL;
    const size_t pages = (bytes + 4095u) & ~size_t{4095u};
    void* p = mmap(reinterpret_cast<void*>(hint), pages, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) return nullptr;
    if (reinterpret_cast<uintptr_t>(p) >= 0x100000000ULL) {
        munmap(p, pages);
        return nullptr;
    }
    hint = (reinterpret_cast<uintptr_t>(p) + pages + 0x1000000ULL) & ~uintptr_t{0xFFFFFULL};
    return p;
}

inline FramebufferInfo gop_fb_1366(uint32_t* fb_ptr, uint64_t size_bytes) {
    FramebufferInfo fb{};
    fb.base_addr = reinterpret_cast<uint64_t>(fb_ptr);
    fb.size_bytes = size_bytes;
    fb.width = 1366;
    fb.height = 768;
    fb.pixels_per_scanline = 1366;
    fb.pixel_order = PixelOrder::BGRX;
    return fb;
}

} // namespace gpu_hd5500_linked_t

void test_gpu_hd5500_linked() {
    using namespace gpu_hd5500_linked_t;
    printf("-- GPU HD 5500 ligada (bring-up HAL + compositor + cursor HW + fallback GOP)\n");
    gpu::set_intel_driver_ready(false);
    ::intel_gpu::hd5500().shutdown();

    // ---------------------------------------------------------- bring-up OK
    {
        auto* fb = static_cast<uint32_t*>(low_alloc(768u * 5504u));
        CHECK(fb != nullptr, "HD5500 ligado: framebuffer baixo (< 4 GiB) alocado para o teste");
        if (fb) {
            memset(fb, 0, 768u * 5504u);
            FakePci pci;
            FakeMmio mmio;
            mmio.set_pwm(true, 0x0400, 0x0200); // PWM do firmware: 50%
            // O bring-up de producao usa o singleton hd5500() — e ele que o
            // Shell (gpu_status) e o compositor leem. Nada de instancia local
            // aqui: o teste tem que provar o caminho real.
            ::intel_gpu::BroadwellGpu& gpu = ::intel_gpu::hd5500();
            // Painel: o singleton de producao, como o HAL faz — gpu_status le
            // inspiron_panel::panel(), nao uma instancia local. (Apos este
            // grupo o singleton guarda o MMIO falso; nada mais o toca aqui.)
            inspiron_panel::BroadwellBacklightAndThermal& panel = inspiron_panel::panel();
            FramebufferInfo gop = gop_fb_1366(fb, 768u * 5504u);
            // gpu::detect() primeiro (como o HAL faz) para gpu::info() existir.
            CHECK(gpu::detect(&pci, true), "HD5500 ligado: detect() acha a 8086:1616");
            auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
            CHECK(r.result == ::intel_gpu::NativeGpuResult::OK, "HD5500 ligado: bring-up OK");
            CHECK(gpu.ready() && gpu.mode_verified(), "HD5500 ligado: driver pronto e modo verificado por leitura");
            CHECK(gpu.mode().width == 1366 && gpu.mode().height == 768, "HD5500 ligado: modo nativo 1366x768");
            CHECK(gpu.mode().connector == ::intel_gpu::OutputConnector::EDP_INTERNAL, "HD5500 ligado: conector eDP");
            CHECK(gpu.mode().stride_bytes == 5504, "HD5500 ligado: stride 5504 (1366*4 alinhado a 64)");
            CHECK(r.native_fb.width == 1366 && r.native_fb.height == 768 &&
                      r.native_fb.pixels_per_scanline == 1376 && r.native_fb.pixel_order == PixelOrder::BGRX,
                  "HD5500 ligado: FramebufferInfo nativo (stride 1376 px, BGRX=XRGB8888)");
            CHECK(r.bar0 == 0xF0000000ULL, "HD5500 ligado: BAR0 lido do PCI (0xF0000000)");
            CHECK(r.bar0_size == 0x1000000ULL, "G-01: BAR0 medido pelo bring-up (16 MiB, mascara PCI 0xFF000000)");
            CHECK(r.clock_confirmed, "F-02: clock do pipe confirmado pelo contador de quadros (REG_PIPEFRAME_A avancou)");
            CHECK(!r.firmware_stride, "F-04: com GOP folgado, o stride alinhado (5504) e usado, nao o do firmware");
            CHECK(r.backlight_ready && panel.ready() && panel.brightness_pct() == 50,
                  "HD5500 ligado: backlight na mesma base MMIO, brilho 50% do firmware");
            CHECK(gpu::intel_2d_active() && gpu::has_accel() && gpu::accel_mode() == gpu::Accel::INTEL_2D,
                  "HD5500 ligado: gpu.hpp vira INTEL_2D com has_accel()==true (so 2D)");
            char rep[256] = "";
            gpu::format_gpu(rep, sizeof(rep));
            CHECK(kstd::contains(rep, "2D por driver Intel") && kstd::contains(rep, "sem 3D"),
                  "HD5500 ligado: format_gpu diz 2D por driver, sem 3D");
            char gs[512] = "";
            shell_v4::gpu_status(gs, sizeof(gs));
            CHECK(kstd::contains(gs, "1366x768@60Hz") && kstd::contains(gs, "eDP") &&
                      kstd::contains(gs, "cursor HW") && kstd::contains(gs, "brilho PWM: 50%"),
                  "HD5500 ligado: comando `gpu` mostra modo/conector/cursor/brilho reais");
            // O singleton de producao E o que o bring-up usou: mesmo objeto,
            // pronto e com modo verificado (nada de segunda inicializacao).
            CHECK(::intel_gpu::hd5500().ready() && ::intel_gpu::hd5500().mode_verified(),
                  "HD5500 ligado: singleton hd5500() e o usado no bring-up (pronto, modo verificado)");
            ::intel_gpu::hd5500().shutdown();
            gpu::set_intel_driver_ready(false);
            munmap(fb, (768u * 5504u + 4095u) & ~size_t{4095u});
        }
    }

    // ---------------------------------------------------------- fallback GOP
    {
        auto* fb = static_cast<uint32_t*>(low_alloc(768u * 5504u));
        CHECK(fb != nullptr, "HD5500 fallback: framebuffer baixo alocado");
        if (fb) {
            FramebufferInfo gop = gop_fb_1366(fb, 768u * 5504u);
            // GOP pequeno (64x48) para os cenarios de restauracao: o
            // framebuffer cabe no mmap baixo e o compositor prova a
            // continuidade de video apos a falha.
            auto* gop64_vram = static_cast<uint32_t*>(low_alloc(48u * 256u));
            CHECK(gop64_vram != nullptr, "HD5500 fallback: GOP 64x48 alocado");
            const uint32_t gop64_phys = gop64_vram ? static_cast<uint32_t>(reinterpret_cast<uint64_t>(gop64_vram)) : 0u;
            // Prova de continuidade de video (F-01): apos uma falha, o
            // compositor sobre o GOP ainda mostra um quadro integro — nunca
            // tela preta. O driver esta desligado aqui: e o caminho vram_copy.
            auto gop_present_ok = [&](uint32_t* vram, Color c) {
                void* ram = malloc(16 << 20);
                if (!ram) return false;
                MemoryManager mm;
                mm.init_raw(ram, 16u << 20, 16u << 20, 16u << 20);
                FramebufferInfo f{};
                f.base_addr = reinterpret_cast<uint64_t>(vram);
                f.size_bytes = 64u * 48u * 4u;
                f.width = 64; f.height = 48; f.pixels_per_scanline = 64;
                f.pixel_order = PixelOrder::BGRX;
                Compositor g;
                g.init(f, mm);
                g.fill_rect(0, 0, 64, 48, c);
                g.present();
                const uint32_t want = g.pack(c);
                bool ok = true;
                for (int i = 0; i < 64 * 48; ++i) if (vram[i] != want) { ok = false; break; }
                free(ram);
                return ok;
            };
            // (a) MMIO ignora escritas: readback diverge -> MODE_FAILED, GOP mantido.
            {
                FakePci pci;
                FakeMmio mmio;
                mmio.mode = MmioMode::IGNORE_WRITES;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::MODE_FAILED && !gpu.ready(),
                      "HD5500 fallback: MMIO que ignora escritas -> MODE_FAILED e driver desligado (GOP)");
            }
            // (b) MMIO morto (0xFFFFFFFF): idem.
            {
                FakePci pci;
                FakeMmio mmio;
                mmio.mode = MmioMode::DEAD;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::MODE_FAILED && !gpu.ready(),
                      "HD5500 fallback: MMIO 0xFFFFFFFF -> MODE_FAILED e driver desligado (GOP)");
            }
            // (c) Intel generica (0x1234): sem driver Broadwell, GOP mantido.
            {
                FakePci pci;
                pci.device = 0x1234;
                FakeMmio mmio;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::NOT_BROADWELL && !gpu.ready(),
                      "HD5500 fallback: Intel 0x1234 nao e Broadwell -> GOP, sem tentativa de modeset");
            }
            // (d) BAR0 zero: sem MMIO.
            {
                FakePci pci;
                pci.bar0 = 0;
                FakeMmio mmio;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::NO_BAR && !gpu.ready(),
                      "HD5500 fallback: BAR0 zero -> NO_BAR (GOP)");
            }
            // (e) Framebuffer GOP menor que o modo: nem 1366x768 cabe.
            {
                FakePci pci;
                FakeMmio mmio;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                FramebufferInfo small = gop;
                small.size_bytes = 640u * 480u * 4u;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, small, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::FB_TOO_SMALL && !gpu.ready(),
                      "HD5500 fallback: GOP menor que o modo -> FB_TOO_SMALL (R-3, GOP)");
            }
            // (f) Sem GOP linear e (g) GOP acima de 4 GiB.
            {
                FakePci pci;
                FakeMmio mmio;
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                FramebufferInfo none{};
                auto r1 = ::intel_gpu::bring_up_native_gpu(pci, none, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r1.result == ::intel_gpu::NativeGpuResult::NO_GOP_FB,
                      "HD5500 fallback: sem framebuffer GOP -> NO_GOP_FB");
                FramebufferInfo high = gop;
                high.base_addr = 0x100000000ULL;
                auto r2 = ::intel_gpu::bring_up_native_gpu(pci, high, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r2.result == ::intel_gpu::NativeGpuResult::FB_PHYS_TOO_HIGH,
                      "HD5500 fallback: GOP acima de 4 GiB -> FB_PHYS_TOO_HIGH (DSPASURF e 32 bits)");
            }
            // (h) PWM desligado: video nativo segue, so o brilho fica indisponivel.
            {
                FakePci pci;
                FakeMmio mmio;
                mmio.set_pwm(false, 0x0400, 0x0200);
                ::intel_gpu::BroadwellGpu gpu;
                inspiron_panel::BroadwellBacklightAndThermal panel;
                auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                CHECK(r.result == ::intel_gpu::NativeGpuResult::OK && !r.backlight_ready,
                      "HD5500 fallback: PWM desligado -> video nativo OK, brilho indisponivel (sem travar o boot)");
                gpu::set_intel_driver_ready(false);
                gpu.shutdown();
            }
            if (gop64_vram) {
                FramebufferInfo gop64{};
                gop64.base_addr = reinterpret_cast<uint64_t>(gop64_vram);
                gop64.size_bytes = 64u * 48u * 4u;
                gop64.width = 64; gop64.height = 48; gop64.pixels_per_scanline = 64;
                gop64.pixel_order = PixelOrder::BGRX;
                // (i) F-01: escrita parcial — DSPASURF le de volta outro valor.
                // O modeset tem que falhar, restaurar o estado do firmware e
                // o GOP tem que continuar mostrando video.
                {
                    FakePci pci;
                    FakeMmio mmio;
                    mmio.mode = MmioMode::PARTIAL_WRITES;
                    mmio.seed_firmware_state(gop64_phys, 256, true);
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::MODE_FAILED && !gpu.ready(),
                          "F-01: escrita parcial (DSPASURF diverge) -> MODE_FAILED, driver desligado");
                    CHECK(mmio.regs_match_firmware(gop64_phys, 256, true),
                          "F-01: estado do display restaurado (PIPEACONF/DSPACNTR/DSPASTRIDE/DSPASURF/porta/cursor = firmware)");
                    CHECK(gop_present_ok(gop64_vram, Palette::ACCENT_CYAN),
                          "F-01: quadro integro no GOP apos a falha (nunca tela preta)");
                }
                // (j) F-02: pipe sem clock — o contador de quadros nao anda.
                {
                    FakePci pci;
                    FakeMmio mmio;
                    mmio.mode = MmioMode::NO_CLOCK;
                    mmio.seed_firmware_state(gop64_phys, 256, true);
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::CLOCK_NOT_RUNNING && !gpu.ready(),
                          "F-02: pipe sem clock -> CLOCK_NOT_RUNNING (nunca 'OK' com tela preta)");
                    CHECK(mmio.regs_match_firmware(gop64_phys, 256, true),
                          "F-02: estado do display restaurado apos falha de clock");
                    CHECK(gop_present_ok(gop64_vram, Palette::ACCENT_RED),
                          "F-02: quadro integro no GOP apos falha de clock");
                }
                // (k) P2-3: INIT_FAILED — a fabrica de MMIO devolve ops vazio.
                // O driver tinha ligado antes (flag setada): tem que desligar.
                {
                    FakePci pci;
                    FakeMmio mmio;
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r1 = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r1.result == ::intel_gpu::NativeGpuResult::OK && gpu.ready() && gpu::intel_driver_ready(),
                          "P2-3: primeiro bring-up OK (flag ligada)");
                    auto r2 = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &empty_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r2.result == ::intel_gpu::NativeGpuResult::INIT_FAILED && !gpu.ready() && !gpu::intel_driver_ready(),
                          "P2-3: INIT_FAILED desliga o driver e limpa a flag (estado == relato)");
                    gpu::set_intel_driver_ready(false);
                }
                // (l) F-02: escrita de enable na porta ignorada — o verify
                // tem que ler a porta e reprovar (sem o check, passaria).
                {
                    FakePci pci;
                    FakeMmio mmio;
                    mmio.ignore_port_writes = true;
                    mmio.seed_firmware_state(gop64_phys, 256, false); // porta desligada no firmware
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::MODE_FAILED && !gpu.ready(),
                          "F-02: enable na porta ignorado -> MODE_FAILED (verify le a porta)");
                    CHECK(mmio.regs_match_firmware(gop64_phys, 256, false),
                          "F-02: estado restaurado apos enable de porta ignorado");
                    CHECK(gop_present_ok(gop64_vram, Palette::ACCENT_GREEN),
                          "F-02: quadro integro no GOP apos enable de porta ignorado");
                }
                // (m) F-02: hardware coage os bits de formato de DSPACNTR —
                // o verify tem que conferir o valor COMPLETO, nao so o enable.
                {
                    FakePci pci;
                    FakeMmio mmio;
                    mmio.coerce_dspacntr = true;
                    mmio.seed_firmware_state(gop64_phys, 256, true);
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::MODE_FAILED && !gpu.ready(),
                          "F-02: formato de DSPACNTR coagido -> MODE_FAILED (verify confere o valor completo)");
                    CHECK(mmio.regs_match_firmware(gop64_phys, 256, true),
                          "F-02: estado restaurado apos DSPACNTR coagido");
                }
                // (n) F-03: leitura morta COM escrita aplicada — o driver nao
                // pode fazer RMW sem checar a leitura (0xFFFFFFFF no PIPEACONF).
                {
                    FakeMmio mmio;
                    mmio.mode = MmioMode::DEAD_WRITES_APPLY;
                    mmio.seed_firmware_state(gop64_phys, 256, true);
                    ::intel_gpu::BroadwellGpu gpu;
                    CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), gop64_vram, gop64_phys, 64u * 48u * 4u),
                          "F-03: init ok com MMIO que le 0xFFFFFFFF (init nao le registrador)");
                    CHECK(!gpu.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
                          "F-03: set_mode recusado com leitura morta (sem RMW cego)");
                    CHECK(mmio.regs[(::intel_gpu::REG_PIPEACONF >> 2) & 8191u] == 0x80000001u &&
                              mmio.regs[(::intel_gpu::REG_PORT_EDP_A >> 2) & 8191u] == 0x80000000u,
                          "F-03: nenhum 0xFFFFFFFF escrito em PIPEACONF/porta (o save abortou antes de qualquer escrita)");
                    CHECK(!gpu.mode_verified(), "F-03: modo nao verificado apos recusa por leitura morta");
                }
                // (o) F-04: GOP 1366x768 apertado (4.196.352 B) — o stride do
                // firmware (5464) cabe, o alinhado (5504) nao.
                {
                    auto* fb4 = static_cast<uint32_t*>(low_alloc(768u * 5464u));
                    CHECK(fb4 != nullptr, "F-04: GOP 1366x768 apertado alocado (4.196.352 B)");
                    if (fb4) {
                        memset(fb4, 0, 768u * 5464u);
                        FakePci pci;
                        FakeMmio mmio;
                        mmio.set_pwm(true, 0x0400, 0x0200);
                        mmio.seed_firmware_state(static_cast<uint32_t>(reinterpret_cast<uint64_t>(fb4)), 5464, true);
                        ::intel_gpu::BroadwellGpu gpu;
                        inspiron_panel::BroadwellBacklightAndThermal panel;
                        FramebufferInfo gop4 = gop_fb_1366(fb4, 768u * 5464u);
                        auto r = ::intel_gpu::bring_up_native_gpu(pci, gop4, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                        CHECK(r.result == ::intel_gpu::NativeGpuResult::OK && r.firmware_stride && gpu.mode().stride_bytes == 5464,
                              "F-04: GOP apertado (4.196.352 B) ativa o modo nativo com o stride do firmware (5464)");
                        CHECK(r.native_fb.pixels_per_scanline == 1366,
                              "F-04: ppsl nativo = 1366 (o framebuffer nao e inflado)");
                        void* ram = malloc(64 << 20);
                        CHECK(ram != nullptr, "F-04: arena do compositor alocada");
                        if (ram) {
                            MemoryManager mm;
                            mm.init_raw(ram, 64u << 20, 64u << 20, 64u << 20);
                            Compositor g;
                            g.init(r.native_fb, mm);
                            CHECK(g.double_buffered(), "F-04: compositor com backbuffer no fb apertado");
                            CHECK(g.attach_gpu_driver(&gpu), "F-04: attach no fb apertado");
                            g.fill_rect(0, 0, 1366, 768, Palette::ACCENT_CYAN);
                            g.present();
                            CHECK(g.present_via_driver_rows() == 768,
                                  "F-04: present pelo driver no fb apertado (768 linhas)");
                            bool same = true;
                            for (size_t i = 0; i < 1366u * 768u; ++i)
                                if (fb4[i] != g.pixel(static_cast<int32_t>(i % 1366), static_cast<int32_t>(i / 1366))) { same = false; break; }
                            CHECK(same, "F-04: VRAM == backbuffer no stride 5464 (sem linha fora do lugar)");
                            free(ram);
                        }
                        gpu::set_intel_driver_ready(false);
                        gpu.shutdown();
                        munmap(fb4, (768u * 5464u + 4095u) & ~size_t{4095u});
                    }
                }
                // (p) F-04 negativo: GOP canonico apertado (4.194.304 B) — nem
                // o stride do firmware cabe. Bloqueador honesto, sem fingir.
                {
                    auto* fb4 = static_cast<uint32_t*>(low_alloc(768u * 5464u));
                    CHECK(fb4 != nullptr, "F-04 negativo: GOP alocado");
                    if (fb4) {
                        FakePci pci;
                        FakeMmio mmio;
                        mmio.seed_firmware_state(static_cast<uint32_t>(reinterpret_cast<uint64_t>(fb4)), 5464, true);
                        ::intel_gpu::BroadwellGpu gpu;
                        inspiron_panel::BroadwellBacklightAndThermal panel;
                        FramebufferInfo gop4 = gop_fb_1366(fb4, 4194304u); // 4.194.304 B
                        auto r = ::intel_gpu::bring_up_native_gpu(pci, gop4, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                        CHECK(r.result == ::intel_gpu::NativeGpuResult::FB_TOO_SMALL && !gpu.ready() && !gpu::intel_driver_ready(),
                              "F-04: GOP de 4.194.304 B recusa (nem o stride do firmware cabe) — bloqueador registrado, sem fingir a meta");
                        munmap(fb4, (768u * 5464u + 4095u) & ~size_t{4095u});
                    }
                }
                // (q) G-09: virtio-gpu primaria + Broadwell — o bring-up
                // recusa (a Broadwell nao e a primeira da enumeracao).
                {
                    FakePci pci;
                    pci.virtio_present = true;
                    FakeMmio mmio;
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    CHECK(gpu::detect(&pci, true) && gpu::info().kind == gpu::Kind::VIRTIO_GPU,
                          "G-09: com virtio-gpu, a primaria e a virtio (prioridade 0)");
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::NOT_BROADWELL && !gpu.ready() && !gpu::intel_2d_active(),
                          "G-09: Broadwell nao-primaria nao liga o driver (nunca diverge de accel_mode)");
                }
                // (r) G-12: 161E liga o video nativo, mas o backlight nao
                // esta pronto (o driver de brilho so cobre a 1616).
                {
                    FakePci pci;
                    pci.device = 0x161E;
                    FakeMmio mmio;
                    mmio.set_pwm(true, 0x0400, 0x0200);
                    ::intel_gpu::BroadwellGpu gpu;
                    inspiron_panel::BroadwellBacklightAndThermal panel;
                    auto r = ::intel_gpu::bring_up_native_gpu(pci, gop64, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
                    CHECK(r.result == ::intel_gpu::NativeGpuResult::OK && !r.backlight_ready,
                          "G-12: 161E liga o video nativo mas o backlight nao esta pronto (so a 1616)");
                    gpu::set_intel_driver_ready(false);
                    gpu.shutdown();
                }
                munmap(gop64_vram, (48u * 256u + 4095u) & ~size_t{4095u});
            }
            munmap(fb, (768u * 5504u + 4095u) & ~size_t{4095u});
        }
    }

    // ---------------------------------------------------------- driver: limites
    {
        static uint32_t fb[64 * 32]{};
        FakeMmio mmio;
        ::intel_gpu::BroadwellGpu gpu;
        CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), fb, 0xE0000000u, sizeof(fb)),
              "HD5500 limites: init com fb_bytes");
        CHECK(gpu.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL),
              "HD5500 limites: HDMI 64x32");
        CHECK(gpu.mode_verified(), "HD5500 limites: modo verificado (set_mode ok)");
        CHECK(!gpu.set_mode(1920, 1080, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
              "HD5500 limites: modo maior que o buffer -> recusado (R-3)");
        CHECK(!gpu.mode_verified(),
              "P2-2: modo recusado por R-3 zera mode_verified_ (nao fica 'verificado' de um modo antigo)");
        CHECK(gpu.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL),
              "HD5500 limites: re-modeset 64x32 depois da recusa (R-3 nao corrompe o modo)");
        CHECK(gpu.mode_verified(), "P2-2: re-modeset ok volta a verificar o modo");
        // blt_fill/blt_copy com overflow nao escrevem fora do buffer (o ASan
        // abortaria o teste se escrevessem — passar aqui E a prova).
        gpu.blt_fill(10, 5, 0xFFFFFFFFu, 0xFFFFFFFFu, 0x00ABCDEFu);
        gpu.blt_copy(10, 5, 20, 10, 0xFFFFFFFFu, 0xFFFFFFFFu);
        CHECK(fb[5 * 64 + 10] == 0x00ABCDEFu, "HD5500 limites: BLT com overflow 32-bit fica dentro do buffer");
        // blt_upload: RAM -> framebuffer, contado separado de blt_ops_.
        static uint32_t src[64 * 32]{};
        for (uint32_t i = 0; i < 64u * 32u; ++i) src[i] = 0x00123456u;
        const uint64_t blt_before = gpu.blt_ops();
        gpu.blt_upload(src, 64, 0, 0, 64, 32);
        CHECK(fb[100] == 0x00123456u && gpu.upload_ops() == 1u && gpu.blt_ops() == blt_before,
              "HD5500 limites: blt_upload copia RAM->fb e conta em upload_ops_, nao em blt_ops_");
        // G-02: stride de origem menor que a largura nao copia nada.
        fb[0] = 0xAAAAAAAAu;
        const uint64_t up_before = gpu.upload_ops();
        gpu.blt_upload(src, 32, 0, 0, 64, 32); // src_stride_px (32) < w (64)
        CHECK(fb[0] == 0xAAAAAAAAu && gpu.upload_ops() == up_before,
              "G-02: blt_upload com src_stride_px < w recusa (sem ler fora da origem)");
        gpu.blt_upload(src, 0, 0, 0, 64, 32);
        CHECK(fb[0] == 0xAAAAAAAAu && gpu.upload_ops() == up_before,
              "G-02: blt_upload com src_stride_px == 0 recusa");
        // upload do cursor: pixels vao para o buffer fisico e para o staging.
        static uint32_t cur[64 * 64]{};
        static uint32_t cur_phys[64 * 64]{};
        for (uint32_t i = 0; i < 64u * 64u; ++i) cur[i] = 0xFF102030u + i;
        CHECK(gpu.upload_hw_cursor(cur, cur_phys) && gpu.cursor_uploaded(),
              "HD5500 limites: upload_hw_cursor preenche o buffer do cursor");
        CHECK(cur_phys[4095] == 0xFF102030u + 4095u && gpu.cursor_pixels()[0] == 0xFF102030u,
              "HD5500 limites: pixels do cursor no buffer fisico e no staging");
        // G-03: clamp do cursor, incluindo INT32_MIN (sem UB — o UBSan
        // abortaria o teste se a negacao fosse indefinida). CURPOS_A usa
        // sinal-magnitude (bit 0x8000 = negativo, nao complemento de dois):
        // (32767,-32767) = 0xFFFF7FFF e (-32767,-32767) = 0xFFFFFFFF.
        gpu.move_hw_cursor(40000, -40000);
        CHECK(gpu.cursor().x == 32767 && gpu.cursor().y == -32767 &&
                  mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0xFFFF7FFFu,
              "G-03: move_hw_cursor clampa em +/-32767 (CURPOS_A=0xffff7fff, sinal-magnitude)");
        gpu.move_hw_cursor(INT32_MIN, INT32_MIN);
        CHECK(gpu.cursor().x == -32767 && gpu.cursor().y == -32767 &&
                  mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0xFFFFFFFFu,
              "G-03: INT32_MIN nao causa UB (sem abort do UBSan) e clampa em -32767 (CURPOS_A=0xffffffff legitimo, nao MMIO morto)");
        // G-11: troca de conector desliga a porta anterior. (O CURPOS_A
        // esta em 0xFFFFFFFF neste ponto — o set_mode ter que funcionar
        // prova que o save nao trata o CURPOS legitimo como MMIO morto.)
        CHECK(gpu.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL) && gpu.edp_active() && !gpu.hdmi_active(),
              "G-11: volta para eDP (save nao aborta com CURPOS_A=0xffffffff legitimo)");
        CHECK(gpu.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL) && gpu.hdmi_active() && !gpu.edp_active(),
              "G-11: troca eDP->HDMI");
        CHECK((mmio.regs[(::intel_gpu::REG_PORT_EDP_A >> 2) & 8191u] & 0x80000000u) == 0u &&
                  (mmio.regs[(::intel_gpu::REG_PORT_HDMI_B >> 2) & 8191u] & 0x80000000u) != 0u,
              "G-11: porta eDP desligada (bit 31 limpo) e HDMI ligada");
        // F-04: stride_override direto. O fb do grupo (64x32 = 8192 B) nao
        // cabe stride 512 (32*512 = 16384) — o R-3 recusaria com razao. Usa
        // um segundo driver com fb maior (64x64 = 16384 B, cabe exato).
        {
            static uint32_t fb_big[64 * 64]{};
            ::intel_gpu::BroadwellGpu gpu_big;
            CHECK(gpu_big.init(0x8086, 0x1616, mmio.ops(), fb_big, 0xE0001000u, sizeof(fb_big)),
                  "F-04: driver com fb maior para o stride_override");
            CHECK(gpu_big.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL, 512) &&
                      gpu_big.mode().stride_bytes == 512 &&
                      mmio.regs[(::intel_gpu::REG_DSPASTRIDE >> 2) & 8191u] == 512,
                  "F-04: stride_override 512 programado e lido de volta");
            CHECK(!gpu_big.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL, 4096),
                  "F-04: stride_override que nao cabe (R-3) recusado");
            CHECK(gpu_big.set_mode(64, 32, 60, ::intel_gpu::OutputConnector::HDMI_EXTERNAL),
                  "HD5500 limites: modo restaurado apos stride recusado");
        }
        // G-07: set_hw_cursor com readback — escrita ignorada nao deixa o
        // cursor "ativo" (antes, retornava true sem o hardware confirmar).
        mmio.ignore_curcntr_writes = true;
        CHECK(!gpu.set_hw_cursor(0xE0100000u, true),
              "G-07: set_hw_cursor com escrita ignorada retorna false (readback)");
        mmio.ignore_curcntr_writes = false;
        CHECK(gpu.set_hw_cursor(0xE0100000u, true),
              "G-07: set_hw_cursor ok com readback");
        // G-06: shutdown zera o estado; re-init e limpo.
        gpu.shutdown();
        CHECK(!gpu.ready() && !gpu.mode_verified() && gpu.fb_phys() == 0 && gpu.mode().width == 1366,
              "G-06: shutdown zera ready/mode_verified/fb e volta ao modo padrao");
        CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), fb, 0xE0000000u, sizeof(fb)) && gpu.ready() && !gpu.mode_verified(),
              "G-06: re-init limpo (sem modo verificado de sessao anterior)");
        gpu.shutdown();
        // G-14: init com fb_bytes == 0 recusado.
        CHECK(!gpu.init(0x8086, 0x1616, mmio.ops(), fb, 0xE0000000u, 0),
              "G-14: init com fb_bytes==0 recusado (nunca 'pronto' sem framebuffer)");
        CHECK(!gpu.ready(), "G-14: driver continua desligado apos init recusado");
    }

    // ---------------------------------------------------------- compositor ligado
    {
        auto* vram = static_cast<uint32_t*>(low_alloc(48u * 256u));
        CHECK(vram != nullptr, "HD5500 compositor: VRAM baixa alocada");
        if (vram) {
            memset(vram, 0, 48u * 256u);
            MemoryManager mm;
            void* ram = malloc(16 << 20);
            mm.init_raw(ram, 16 << 20, 16 << 20, 16 << 20);
            FramebufferInfo fb{};
            fb.base_addr = reinterpret_cast<uint64_t>(vram);
            fb.size_bytes = 48u * 256u;
            fb.width = 64; fb.height = 48; fb.pixels_per_scanline = 64;
            fb.pixel_order = PixelOrder::BGRX;
            FakeMmio mmio;
            ::intel_gpu::BroadwellGpu gpu;
            CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), vram,
                           static_cast<uint32_t>(reinterpret_cast<uint64_t>(vram)), fb.size_bytes),
                  "HD5500 compositor: driver init na VRAM do teste");
            CHECK(gpu.set_mode(64, 48, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL) && gpu.mode_verified(),
                  "HD5500 compositor: modeset 64x48 verificado");
            Compositor g;
            g.init(fb, mm);
            CHECK(g.attach_gpu_driver(&gpu), "HD5500 compositor: attach aceito (fb/modo/stride iguais)");
            g.fill_rect(0, 0, 64, 48, Palette::ACCENT_CYAN);
            g.present();
            bool same = true;
            for (int y = 0; y < 48 && same; ++y)
                for (int x = 0; x < 64; ++x)
                    if (vram[y * 64 + x] != g.pixel(x, y)) { same = false; break; }
            CHECK(same, "HD5500 compositor: present pelo driver deixa a VRAM igual ao backbuffer");
            CHECK(g.present_via_driver_rows() == 48 && gpu.upload_ops() == 48,
                  "HD5500 compositor: 48 linhas via blt_upload (CPU), 0 via vram_copy");
            // P2-5: FX e zoom usam o driver para o upload (o quadro
            // processado vai para post_ e o upload passa pelo present_raw).
            {
                const uint64_t up_fx0 = gpu.upload_ops();
                g.set_display_fx(0, dfx::Filter::GRAY);
                g.fill_rect(0, 0, 64, 48, Palette::ACCENT_CYAN);
                g.present();
                CHECK(gpu.upload_ops() > up_fx0 && g.present_via_driver_rows() > 0,
                      "P2-5: present com FX (tons de cinza) usa o driver para o upload");
                g.set_display_fx(0, dfx::Filter::NONE);
                const uint64_t up_z0 = gpu.upload_ops();
                g.set_zoom(512, 32, 24);
                g.fill_rect(0, 0, 64, 48, Palette::ACCENT_RED);
                g.present();
                CHECK(gpu.upload_ops() > up_z0 && g.present_via_driver_rows() > 0,
                      "P2-5: present com zoom 2x usa o driver para o upload");
                g.set_zoom(256, 0, 0);
            }
            // Sem attach, o mesmo quadro passa por vram_copy (upload_ops parado).
            Compositor g2;
            g2.init(fb, mm);
            const uint64_t up_before = gpu.upload_ops();
            g2.fill_rect(0, 0, 64, 48, Palette::ACCENT_RED);
            g2.present();
            CHECK(gpu.upload_ops() == up_before && g2.present_via_driver_rows() == 0,
                  "HD5500 compositor: sem attach, present usa vram_copy (driver nao chamado)");
            CHECK(vram[10 * 64 + 10] == g2.pixel(10, 10),
                  "HD5500 compositor: caminho GOP/SIMD continua correto sem o driver");
            // Attach recusado quando o modo diverge do framebuffer.
            Compositor g3;
            g3.init(fb, mm);
            ::intel_gpu::BroadwellGpu gpu_outro;
            CHECK(gpu_outro.init(0x8086, 0x1616, mmio.ops(), vram,
                                 static_cast<uint32_t>(reinterpret_cast<uint64_t>(vram)), fb.size_bytes) &&
                      gpu_outro.set_mode(32, 48, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
                  "HD5500 compositor: segundo driver com modo 32x48");
            CHECK(!g3.attach_gpu_driver(&gpu_outro),
                  "HD5500 compositor: attach recusado com modo divergente (sem corrupcao)");
            // Cursor por hardware: sai do backbuffer e vai para CURBASE/CURPOS.
            static uint32_t cur_buf[64 * 64]{};
            CHECK(g.enable_hw_cursor_with_buffer(cur_buf, 0xE0100000u),
                  "HD5500 cursor: enable com buffer fisico");
            CHECK(mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u] == 0xE0100000u,
                  "HD5500 cursor: CURBASE_A com o endereco do buffer");
            const uint32_t antes = g.pixel_raw(10, 10);
            g.draw_cursor(10, 10);
            CHECK(g.pixel_raw(10, 10) == antes,
                  "HD5500 cursor: draw_cursor HW NAO desenha no backbuffer");
            // P2-1: CURPOS_A com valor exato (hotspot ARROW = (2,2), escala 1).
            CHECK(mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0x00080008u,
                  "P2-1: CURPOS_A exato em (10,10): hotspot (2,2) -> (8,8) = 0x00080008");
            g.draw_cursor(20, 30);
            CHECK(mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0x001C0012u,
                  "P2-1: CURPOS_A exato em (20,30): (18,28) = 0x001c0012");
            g.draw_cursor(-5, 10);
            CHECK(mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0x00088007u,
                  "P2-1: CURPOS_A negativo em (-5,10): move(-7,8) = 0x00088007 (sinal-magnitude: -7=0x8007)");
            // G-05: tipo invalido cai para ARROW (sem estado invalido).
            g.set_cursor_kind(static_cast<CursorKind>(99));
            g.draw_cursor(10, 10);
            CHECK(mmio.regs[(::intel_gpu::REG_CURPOS_A >> 2) & 8191u] == 0x00080008u,
                  "G-05: set_cursor_kind(99) cai para ARROW (hotspot 2,2), sem estado invalido");
            g.set_cursor_kind(CursorKind::ARROW);
            // G-15: troca de tipo desliga o cursor ANTES de reenviar os
            // pixels (o cursor antigo nao fica visivel sobre o novo).
            {
                const uint32_t writes_before = mmio.curcntr_writes;
                g.set_cursor_kind(CursorKind::HAND);
                g.draw_cursor(10, 10);
                CHECK(mmio.curcntr_writes >= writes_before + 2u &&
                          (mmio.regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] & 0x10000000u) != 0u,
                      "G-15: troca de tipo desliga o cursor antes de reenviar (CURCNTR escrito >= 2x: disable + enable)");
                g.set_cursor_kind(CursorKind::ARROW);
                g.draw_cursor(10, 10);
            }
            // G-07: hide com escrita em CURCNTR ignorada nao marca como
            // escondido (o estado diz a verdade: o cursor continua la).
            mmio.ignore_curcntr_writes = true;
            g.hide_cursor();
            CHECK(g.hw_cursor_visible() &&
                      (mmio.regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] & 0x10000000u) != 0u,
                  "G-07: hide com escrita ignorada NAO marca como escondido (estado honesto)");
            mmio.ignore_curcntr_writes = false;
            g.hide_cursor();
            CHECK(!g.hw_cursor_visible() &&
                      mmio.regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] == 0u,
                  "HD5500 cursor: hide desliga CURCNTR (cursor some de verdade)");
            g.draw_cursor(5, 5);
            CHECK(g.hw_cursor_visible() &&
                      mmio.regs[(::intel_gpu::REG_CURCNTR_A >> 2) & 8191u] != 0u,
                  "HD5500 cursor: desenhar de novo reabilita o cursor HW");
            // Rotacao desliga o cursor HW (coordenadas fisicas x logicas) e
            // o present girado NAO usa o driver (escreve direto na VRAM).
            const uint32_t curbase_before = mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u];
            const uint64_t up_rot0 = gpu.upload_ops();
            CHECK(g.set_rotation(1) && !g.hw_cursor_active(),
                  "HD5500 cursor: girar a tela volta ao cursor de software");
            g.fill_rect(0, 0, 10, 10, Color{255, 0, 0, 255});
            g.present();
            CHECK(gpu.upload_ops() == up_rot0,
                  "P2-5: present girado NAO usa o driver (escreve direto na VRAM)");
            CHECK(g.set_rotation(0) && g.hw_cursor_active() &&
                      mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u] == curbase_before,
                  "G-04: volta a rotacao 0 reabilita o cursor HW com o MESMO buffer (sem realocar)");
            // G-08: desligar o driver depois do attach — o present volta
            // para vram_copy em vez de contar linhas sem escrever nada.
            const uint64_t up_ok = gpu.upload_ops();
            g.fill_rect(0, 0, 8, 8, Color{0, 255, 0, 255});
            g.present();
            CHECK(g.present_via_driver_rows() > 0 && gpu.upload_ops() > up_ok,
                  "G-08: antes do shutdown o present usa o driver");
            gpu.shutdown();
            const uint64_t up_down = gpu.upload_ops();
            g.fill_rect(0, 0, 8, 8, Color{0, 0, 255, 255});
            g.present();
            CHECK(g.present_via_driver_rows() == 0 && gpu.upload_ops() == up_down,
                  "G-08: com o driver desligado, present volta para vram_copy (0 linhas do driver)");
            CHECK(vram[2 * 64 + 2] == g.pixel(2, 2),
                  "G-08: VRAM == backbuffer mesmo com o driver desligado");
            free(ram);
            munmap(vram, (48u * 256u + 4095u) & ~size_t{4095u});
        }
    }

    // ------------------------------------------- compositor sem backbuffer: blt_fill
    {
        auto* vram = static_cast<uint32_t*>(low_alloc(48u * 256u));
        CHECK(vram != nullptr, "HD5500 direto-VRAM: VRAM baixa alocada");
        if (vram) {
            memset(vram, 0, 48u * 256u);
            MemoryManager mm;
            void* ram = malloc(4096); // arena minima: sem RAM para backbuffer
            mm.init_raw(ram, 4096, 4096, 4096);
            FramebufferInfo fb{};
            fb.base_addr = reinterpret_cast<uint64_t>(vram);
            fb.size_bytes = 48u * 256u;
            fb.width = 64; fb.height = 48; fb.pixels_per_scanline = 64;
            fb.pixel_order = PixelOrder::BGRX;
            FakeMmio mmio;
            ::intel_gpu::BroadwellGpu gpu;
            CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), vram,
                           static_cast<uint32_t>(reinterpret_cast<uint64_t>(vram)), fb.size_bytes) &&
                      gpu.set_mode(64, 48, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
                  "HD5500 direto-VRAM: driver pronto");
            Compositor g;
            g.init(fb, mm);
            CHECK(!g.double_buffered(), "HD5500 direto-VRAM: sem backbuffer (alvo e a VRAM)");
            CHECK(g.attach_gpu_driver(&gpu), "HD5500 direto-VRAM: attach aceito");
            const uint64_t blt_before = gpu.blt_ops();
            g.fill_rect(0, 0, 64, 48, Palette::ACCENT_GREEN);
            CHECK(gpu.blt_ops() == blt_before + 1 && vram[100] == g.pack(Palette::ACCENT_GREEN),
                  "HD5500 direto-VRAM: fill_rect opaco vai por blt_fill do driver (CPU)");
            free(ram);
            munmap(vram, (48u * 256u + 4095u) & ~size_t{4095u});
        }
    }

    // ---------------------------------------------------------- cursor: heap real (G-04/P2-4)
    {
        auto* vram = static_cast<uint32_t*>(low_alloc(48u * 256u));
        CHECK(vram != nullptr, "G-04 heap: VRAM baixa alocada");
        if (vram) {
            memset(vram, 0, 48u * 256u);
            FramebufferInfo fb{};
            fb.base_addr = reinterpret_cast<uint64_t>(vram);
            fb.size_bytes = 48u * 256u;
            fb.width = 64; fb.height = 48; fb.pixels_per_scanline = 64;
            fb.pixel_order = PixelOrder::BGRX;
            // Arena BAIXA (< 4 GiB): o heap do kernel e identidade fisica.
            void* arena = low_alloc(16u << 20);
            CHECK(arena != nullptr, "G-04 heap: arena baixa alocada");
            if (arena) {
                MemoryManager mm;
                mm.init_raw(arena, 16u << 20, 16u << 20, 16u << 20);
                FakeMmio mmio;
                ::intel_gpu::BroadwellGpu gpu;
                CHECK(gpu.init(0x8086, 0x1616, mmio.ops(), vram,
                               static_cast<uint32_t>(reinterpret_cast<uint64_t>(vram)), fb.size_bytes) &&
                          gpu.set_mode(64, 48, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
                      "G-04 heap: driver pronto");
                Compositor g;
                g.init(fb, mm);
                CHECK(g.attach_gpu_driver(&gpu), "G-04 heap: attach");
                const size_t used_before = mm.heap_used();
                CHECK(g.enable_hw_cursor(),
                      "G-04 heap: enable_hw_cursor() real aloca no heap e habilita");
                CHECK(g.hw_cursor_active(), "G-04 heap: cursor HW ativo apos enable real");
                const uint32_t curbase = mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u];
                CHECK(curbase != 0u && (curbase & 0xFFFu) == 0u,
                      "G-04 heap: CURBASE alinhado a 4 KiB");
                CHECK(curbase >= static_cast<uint32_t>(reinterpret_cast<uint64_t>(arena)) &&
                          curbase < static_cast<uint32_t>(reinterpret_cast<uint64_t>(arena) + (16u << 20)),
                      "G-04 heap: CURBASE dentro da arena do heap (< 4 GiB)");
                CHECK(mm.heap_used() >= used_before + 16384u && mm.heap_used() < used_before + 16384u + 4096u,
                      "G-04 heap: enable consumiu 16 KiB (+ alinhamento)");
                // Chamar de novo REUTILIZA o buffer (sem nova alocacao).
                const size_t used_after_first = mm.heap_used();
                CHECK(g.enable_hw_cursor() && mm.heap_used() == used_after_first &&
                          mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u] == curbase,
                      "G-04 heap: segundo enable reutiliza o buffer (sem vazar 16 KiB)");
                // Rotacao: disable mantem o buffer; voltar reabilita com o mesmo.
                CHECK(g.set_rotation(1) && !g.hw_cursor_active(),
                      "G-04 heap: rotacao desliga o cursor");
                CHECK(mm.heap_used() == used_after_first,
                      "G-04 heap: disable na rotacao NAO devolve o buffer ao heap (bump sem free) — nem vaza");
                CHECK(g.set_rotation(0) && g.hw_cursor_active() &&
                          mmio.regs[(::intel_gpu::REG_CURBASE_A >> 2) & 8191u] == curbase &&
                          mm.heap_used() == used_after_first,
                      "G-04 heap: volta da rotacao reabilita com o MESMO buffer, sem alocar");
                munmap(arena, (16u << 20));
            }
            // Arena ALTA (malloc > 4 GiB): a alocacao e devolvida, sem vazar.
            {
                void* ram = malloc(16 << 20);
                CHECK(ram != nullptr, "G-04 heap: arena alta alocada");
                if (ram) {
                    MemoryManager mm2;
                    mm2.init_raw(ram, 16u << 20, 16u << 20, 16u << 20);
                    FakeMmio mmio2;
                    ::intel_gpu::BroadwellGpu gpu2;
                    CHECK(gpu2.init(0x8086, 0x1616, mmio2.ops(), vram,
                                    static_cast<uint32_t>(reinterpret_cast<uint64_t>(vram)), fb.size_bytes) &&
                              gpu2.set_mode(64, 48, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL),
                          "G-04 heap: segundo driver pronto");
                    Compositor g2;
                    g2.init(fb, mm2);
                    CHECK(g2.attach_gpu_driver(&gpu2), "G-04 heap: attach do segundo compositor");
                    const size_t used_before = mm2.heap_used();
                    CHECK(!g2.enable_hw_cursor(),
                          "G-04 heap: enable com arena acima de 4 GiB recusa (CURBASE e 32 bits)");
                    CHECK(mm2.heap_used() == used_before,
                          "G-04 heap: a alocacao acima de 4 GiB foi DEVOLVIDA ao heap (sem vazar 16 KiB)");
                    CHECK(!g2.hw_cursor_active(),
                          "G-04 heap: cursor HW inativo apos recusa (software assume)");
                    free(ram);
                }
            }
            munmap(vram, (48u * 256u + 4095u) & ~size_t{4095u});
        }
    }

    // ---------------------------------------------------------- P1-3: sequencia do kernel_init
    {
        // O que hal::gpu_try_native faz (hal_x86.cpp): detect() -> bring_up
        // -> bi->fb = native_fb -> g_gfx.init(fb) -> attach ->
        // enable_hw_cursor -> present. O wrapper hal::gpu_try_native em si
        // nao compila em host (hal_x86.cpp e freestanding, fora do build
        // host) — ver P1-3 no CORRECOES.md. Aqui se prova a sequencia
        // completa com as mesmas funcoes que o wrapper chama.
        auto* fb = static_cast<uint32_t*>(low_alloc(768u * 5504u));
        CHECK(fb != nullptr, "P1-3 kernel: framebuffer baixo alocado");
        if (fb) {
            memset(fb, 0, 768u * 5504u);
            FakePci pci;
            FakeMmio mmio;
            mmio.set_pwm(true, 0x0400, 0x0200);
            ::intel_gpu::BroadwellGpu& gpu = ::intel_gpu::hd5500();
            inspiron_panel::BroadwellBacklightAndThermal& panel = inspiron_panel::panel();
            FramebufferInfo gop = gop_fb_1366(fb, 768u * 5504u);
            CHECK(gpu::detect(&pci, true), "P1-3 kernel: detect()");
            auto r = ::intel_gpu::bring_up_native_gpu(pci, gop, &mmio, &test_mmio_factory, gpu, panel, &test_wait_ms);
            CHECK(r.result == ::intel_gpu::NativeGpuResult::OK && r.clock_confirmed,
                  "P1-3 kernel: bring_up OK com clock confirmado");
            FramebufferInfo bi_fb = r.native_fb; // hal::gpu_try_native: bi->fb = native_fb
            void* ram = low_alloc(64u << 20);
            CHECK(ram != nullptr, "P1-3 kernel: arena do heap alocada");
            if (ram) {
                MemoryManager mm;
                mm.init_raw(ram, 64u << 20, 64u << 20, 64u << 20);
                Compositor g;
                g.init(bi_fb, mm);
                CHECK(g.double_buffered(), "P1-3 kernel: g_gfx.init(fb nativo) com backbuffer");
                CHECK(g.attach_gpu_driver(&gpu), "P1-3 kernel: attach");
                CHECK(g.enable_hw_cursor(), "P1-3 kernel: enable_hw_cursor() real (heap) apos o attach");
                CHECK(g.hw_cursor_active(), "P1-3 kernel: cursor HW ativo no boot");
                g.fill_rect(0, 0, 1366, 768, Palette::ACCENT_CYAN);
                g.present();
                CHECK(g.present_via_driver_rows() == 768 && gpu.upload_ops() == 768,
                      "P1-3 kernel: primeiro quadro do boot via driver (768 linhas)");
                // O framebuffer nativo tem stride 5504 B = 1376 px/linha
                // (nao 1366): a comparacao usa o stride real do modo.
                bool same = true;
                for (int y = 0; y < 768 && same; ++y)
                    for (int x = 0; x < 1366; ++x)
                        if (fb[static_cast<size_t>(y) * 1376 + x] != g.pixel(x, y)) { same = false; break; }
                CHECK(same, "P1-3 kernel: VRAM == backbuffer no primeiro quadro (o desktop aparece)");
                munmap(ram, (64u << 20));
                gpu::set_intel_driver_ready(false);
                gpu.shutdown();
            }
            munmap(fb, (768u * 5504u + 4095u) & ~size_t{4095u});
        }
    }

    // ---------------------------------------------------------- gpu.hpp: INTEL_2D
    {
        FakePci pci;
        gpu::set_intel_driver_ready(false);
        CHECK(gpu::detect(&pci, true) && gpu::info().kind == gpu::Kind::INTEL,
              "HD5500 gpu.hpp: 8086:1616 detectada como Intel");
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "HD5500 gpu.hpp: sem driver ligado, Intel 1616 fica em GOP_2D");
        gpu::set_intel_driver_ready(true);
        CHECK(gpu::has_accel() && gpu::accel_mode() == gpu::Accel::INTEL_2D,
              "HD5500 gpu.hpp: com driver ligado, 1616 vira INTEL_2D com has_accel()");
        gpu::GpuEntry list[gpu::MAX_GPUS]{};
        CHECK(gpu::enumerate(&pci, list, gpu::MAX_GPUS, false) == 1 && list[0].intel_2d &&
                  gpu::accel_for(list[0], true) == gpu::Accel::INTEL_2D,
              "HD5500 gpu.hpp: entrada enumerada carrega intel_2d com o driver ligado");
        char fam[64] = "";
        CHECK(gpu::family_name(0x8086, 0x1616, fam, sizeof(fam)) &&
                  kstd::contains(fam, "HD Graphics 5500"),
              "HD5500 gpu.hpp: familia 1616 = HD Graphics 5500");
        gpu::set_intel_driver_ready(false);
    }

    gpu::set_intel_driver_ready(false);
    ::intel_gpu::hd5500().shutdown();
    printf("  (HD5500 ligado: grupos concluidos — driver desligado de volta p/ nao poluir as outras suites)\n");
}
