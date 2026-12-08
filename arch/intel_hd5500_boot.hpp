#pragma once
// GiraOS Elite v4.4 — Bring-up nativo da Intel HD Graphics 5500 no boot.
//
// Liga o BroadwellGpu ao sistema (frente GPU-HD5500, 2026-12-08). Separado do
// HAL para ser testavel em host com PCI/BAR/MMIO falsos: o HAL real so injeta
// o acesso PCI e a fabrica de MmioOps sobre o BAR0.
//
// DECISOES DO PASSO 0 (ANALISE.md §0/§2/§3 — verificadas no codigo, nao presumidas):
//   - Framebuffer nativo = o framebuffer GOP do firmware (bi.fb). NAO existe codigo
//     que descubra o endereco da stolen memory / aperture da GPU, e inventar um
//     endereco seria escrever o DSPASURF num lugar que o display engine pode nao
//     escanear. Reutilizar o GOP e seguro porque o pipe do firmware JA escaneia
//     esse endereco; o modeset so reprograma stride/formato/superficie sobre ele.
//     Descobrir a stolen memory (GTTMMADR 0x10 / GSM) e pendencia P-STOLEN.
//   - Paginamento (R-4, verificado em arch/x86_64/kernel_x86.cpp: build_page_tables
//     + collect_high_bars): o kernel mapeia por identidade todo o espaco fisico ate
//     g_map_top (>= 4 GiB) e os BARs altos com PCD; o BAR0 da GPU (< 4 GiB no 5558)
//     e alcancavel por ponteiro volatil de identidade, no padrao da casa (nvme/e1000).
//     RESSALVA HONESTA (G-10, P-UC): as entradas do mapa principal NAO tem PCD — o
//     MMIO baixo e mapeado como cacheavel (WB), nao UC. O acesso MMIO so e UC se
//     os MTRRs do firmware marcarem o buraco de MMIO como UC (depende do firmware,
//     nao verificado aqui). Leituras volateis + readback mitigam, e a prova de clock
//     (contador de quadros) falha para o GOP se as leituras vierem do cache — ou
//     seja, um MTRR errado degrada para GOP, nunca para tela preta. O mapeamento
//     UC explicito do BAR0 continua pendencia P-UC.
//   - O modeset aqui e so o que o driver faz: RMW de pipe/plano/porta. NAO ha
//     PLL/link training/vblank (ver intel_hd5500.hpp). A verificacao pos-escrita
//     detecta MMIO morto ou escrita ignorada; a prova de clock e o contador de
//     quadros (REG_PIPEFRAME_A 0x70040, tecnica do i915): se ele nao avancar apos
//     o modeset, o bring-up falha para o GOP (CLOCK_NOT_RUNNING). R-5 mitigado,
//     NAO fechado — so a validacao no 5558 real via GiraLink o fecha.
//   - Formato DSPACNTR 0x6<<26 CONFIRMADO contra o driver i915 de referencia
//     (DISPPLANE_BGRX888; DDI_BUF_CTL_A/B 0x64000/0x64100, ENABLE bit 31).
//     P-PRM (formato) RESOLVIDA. Segue aberta P-PRM-STRIDE (alinhamento de
//     stride em 64 bytes nao confirmado) e P-PRM-FRAME (endereco 0x70040 do
//     contador de quadros vem do i915, nao do PRM Broadwell Vol. 2c — a
//     confirmacao ao vivo no 5558 e a leitura do contador via GiraLink).
//
// SEGURANCA DE BOOT (Passo 1): esta funcao NUNCA desliga o GOP antes de ter um
// modo nativo verificado. Qualquer falha RESTAURA OS REGISTRADORES do display
// para o estado do firmware (salvos antes do modeset) e devolve o motivo; o
// chamador mantem o FramebufferInfo GOP original — nunca tela preta por decisao
// de software. O backlight usa a MESMA base MMIO (R-7) e falha sozinho sem travar
// o video (G-12: o backlight so aceita 8086:1616; para 161E/1612/1626 o video
// nativo liga e o brilho fica indisponivel — comportamento documentado).
//   - Multi-GPU (G-09): o bring-up so roda quando a Broadwell e a GPU PRIMARIA
//     (primeira entrada da enumeracao por prioridade). Com virtio-gpu + Broadwell,
//     a primaria e a virtio e o bring-up recusa (NOT_BROADWELL) — o estado
//     "driver ligado" nunca diverge de gpu::accel_mode().

#include "../include/boot_info.hpp"
#include "gpu.hpp"
#include "intel_hd5500.hpp"
#include "inspiron5558_backlight_hotkeys.hpp"
#include "pci.hpp"

namespace intel_gpu {

// Contexto MMIO sobre o BAR0 por ponteiro volatil (identidade fisica).
// O chamador mantem este objeto vivo enquanto o driver existir (no HAL, estatico).
// bar_size e o tamanho MEDIDO da janela do BAR0 (pci::mem_bar_size, feito pelo
// bring-up so para o alvo); 0 = nao medido (sem checagem de alcance — so usado
// por chamadores que nao mediram; o bring-up sempre mede).
struct Bar0MmioCtx {
    volatile uint32_t* base = nullptr; // BAR0 mapeado por identidade
    uint64_t bar_size = 0;             // bytes da janela do BAR0 (0 = nao medido)
};

// G-01: nenhum acesso passa da janela do BAR0. Leitura fora da janela devolve
// 0xFFFFFFFF (como MMIO morto) e escrita fora e no-op — um registrador com typo
// ou um BAR0 menor que o esperado nao vira #PF nem escrita em outro dispositivo.
inline uint32_t bar0_rd32(void* ctx, uint32_t reg) {
    const auto* c = static_cast<const Bar0MmioCtx*>(ctx);
    if (!c || !c->base) return 0xFFFFFFFFu;
    if (c->bar_size != 0u && static_cast<uint64_t>(reg) + 4u > c->bar_size) return 0xFFFFFFFFu;
    return c->base[reg >> 2];
}
inline void bar0_wr32(void* ctx, uint32_t reg, uint32_t val) {
    auto* c = static_cast<Bar0MmioCtx*>(ctx);
    if (!c || !c->base) return;
    if (c->bar_size != 0u && static_cast<uint64_t>(reg) + 4u > c->bar_size) return;
    c->base[reg >> 2] = val;
}

// Fabrica de MmioOps sobre o BAR0. Em producao, `ctx` e um Bar0MmioCtx estatico
// do HAL; em host, um contexto sobre um array falso. A fabrica so constroi os
// callbacks — nunca toca no hardware.
// (Qualificacao ::intel_gpu:: abaixo: este header pode ser incluido dentro
// de um namespace anonimo — como todos os *_tests.hpp em host_sim.cpp — e o
// #pragma once de intel_hd5500.hpp ja foi consumido no nivel superior; sem o
// ::, `intel_gpu` aqui viraria um namespace novo e vazio.)
using MmioFactory = ::intel_gpu::MmioOps (*)(void* ctx, uint64_t bar0, uint64_t bar_size);

inline ::intel_gpu::MmioOps make_bar0_mmio(void* ctx, uint64_t bar0, uint64_t bar_size) {
    auto* c = static_cast<Bar0MmioCtx*>(ctx);
    if (c) {
        c->base = reinterpret_cast<volatile uint32_t*>(static_cast<uintptr_t>(bar0));
        c->bar_size = bar_size;
    }
    ::intel_gpu::MmioOps ops{};
    ops.ctx = ctx;
    ops.rd32 = &bar0_rd32;
    ops.wr32 = &bar0_wr32;
    return ops;
}

enum class NativeGpuResult : uint8_t {
    OK = 0,
    NOT_BROADWELL,     // sem GPU Intel Broadwell suportada no PCI — GOP continua (nao e erro)
    NO_GOP_FB,         // sem framebuffer GOP linear para reutilizar — GOP.Blt continua
    NO_BAR,            // BAR0 ausente, de I/O ou zero
    FB_PHYS_TOO_HIGH,  // base GOP acima de 4 GiB: DSPASURF (32 bits) nao a alcanca
    FB_TOO_SMALL,      // nem o modo GOP nem 1366x768 cabem no framebuffer GOP
    INIT_FAILED,       // BroadwellGpu::init recusou (PCI/callbacks/fb invalidos)
    MODE_FAILED,       // set_mode recusou ou a leitura de verificacao divergiu
    CLOCK_NOT_RUNNING  // o contador de quadros nao avancou apos o modeset: pipe sem
                       // clock (ou endereco do contador errado) — GOP mantido (F-02)
};

struct NativeGpuBringup {
    NativeGpuResult result = NativeGpuResult::NOT_BROADWELL;
    FramebufferInfo native_fb{}; // valido so quando result == OK
    uint64_t bar0 = 0;
    uint64_t bar0_size = 0;      // tamanho MEDIDO da janela do BAR0 (G-01)
    bool backlight_ready = false;
    bool firmware_stride = false; // modo ativo com o stride do firmware (F-04)
    bool clock_confirmed = false; // contador de quadros avancou apos o modeset (F-02)
    const char* reason = "sem GPU Broadwell";
};

inline const char* native_gpu_result_str(NativeGpuResult r) {
    switch (r) {
        case NativeGpuResult::OK: return "modo nativo HD 5500 ativo";
        case NativeGpuResult::NOT_BROADWELL: return "sem GPU Intel Broadwell suportada (GOP mantido)";
        case NativeGpuResult::NO_GOP_FB: return "sem framebuffer GOP linear (GOP.Blt mantido)";
        case NativeGpuResult::NO_BAR: return "BAR0 da GPU ausente ou invalido (GOP mantido)";
        case NativeGpuResult::FB_PHYS_TOO_HIGH: return "framebuffer GOP acima de 4 GiB (GOP mantido)";
        case NativeGpuResult::FB_TOO_SMALL: return "framebuffer GOP menor que o modo nativo (GOP mantido)";
        case NativeGpuResult::INIT_FAILED: return "init do driver recusado (GOP mantido)";
        case NativeGpuResult::MODE_FAILED: return "modeset recusado ou sem verificacao (GOP mantido)";
        case NativeGpuResult::CLOCK_NOT_RUNNING: return "pipe sem clock (contador de quadros parado) (GOP mantido)";
        default: return "motivo desconhecido";
    }
}

// Desfaz um bring-up (fallback GOP): RESTAURA OS REGISTRADORES do display para
// o estado salvo antes do modeset (F-01/P0-1), desliga o driver e limpa o flag
// de 2D. Sem estado salvo valido, a restauracao e no-op (nunca escreve valores
// lidos de um MMIO morto) e o resto continua valendo. Idempotente.
inline void restore_gop_fallback(::intel_gpu::BroadwellGpu& gpu) {
    gpu.restore_display_state();
    gpu.shutdown();
    gpu::set_intel_driver_ready(false);
}

// Prova que o pipe esta varrendo: o contador de quadros (REG_PIPEFRAME_A)
// so avanca quando o pipe tem clock e esta ativo. Le o contador, espera
// `wait_ms` em passos de 5 ms (ate 200 ms = 12 quadros a 60 Hz) e aceita na
// primeira mudanca. Sem `wait_ms` nao ha como provar o clock: falha
// (CLOCK_NOT_RUNNING) em vez de afirmar OK com tela preta (F-02). A leitura
// do contador voltar morta (0xFFFFFFFF) tambem e falha.
inline bool confirm_pipe_clock(::intel_gpu::BroadwellGpu& gpu, void (*wait_ms)(uint32_t)) {
    if (!wait_ms) return false;
    uint32_t first = 0;
    if (!gpu.pipe_frame(first)) return false;
    for (int i = 0; i < 40; ++i) {
        wait_ms(5);
        uint32_t now = 0;
        if (!gpu.pipe_frame(now)) return false;
        if (now != first) return true;
    }
    return false;
}

// Tenta o modo nativo. Em qualquer falha, os registradores do display sao
// RESTAURADOS para o estado do firmware, `gpu` fica desligado e o chamador
// deve manter o FramebufferInfo GOP original. `gop_fb` e o framebuffer do
// firmware (nunca modificado aqui). `gpu` e `panel` sao os singletons de
// producao (ou instancias locais nos testes de host). `wait_ms` e a espera
// usada pela prova de clock (F-02); sem ela, o clock nao pode ser confirmado
// e o bring-up falha (CLOCK_NOT_RUNNING) em vez de afirmar OK.
inline NativeGpuBringup bring_up_native_gpu(pci::ConfigAccess& access, const FramebufferInfo& gop_fb,
                                            void* mmio_ctx, MmioFactory make_mmio,
                                            ::intel_gpu::BroadwellGpu& gpu, inspiron_panel::BroadwellBacklightAndThermal& panel,
                                            void (*wait_ms)(uint32_t) = nullptr) {
    NativeGpuBringup out{};
    if (gop_fb.base_addr == 0u || gop_fb.size_bytes == 0u) {
        out.result = NativeGpuResult::NO_GOP_FB;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    // Enumera as GPUs (sem medir BARs: medir escreve 0xFFFFFFFF em TODOS os
    // BARs; aqui so o BAR0 do alvo interessa, e ele e medido abaixo).
    gpu::GpuEntry entries[gpu::MAX_GPUS]{};
    const int n = gpu::enumerate(&access, entries, gpu::MAX_GPUS, false);
    const gpu::GpuEntry* target = nullptr;
    for (int i = 0; i < n; ++i) {
        if (entries[i].kind == gpu::Kind::INTEL &&
            ::intel_gpu::BroadwellGpu::is_supported_pci(entries[i].vendor, entries[i].device)) {
            target = &entries[i];
            break;
        }
    }
    if (!target) {
        out.result = NativeGpuResult::NOT_BROADWELL;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    // G-09: a Broadwell tem que ser a GPU PRIMARIA (primeira entrada por
    // prioridade). Com virtio-gpu + Broadwell, a primaria e a virtio: o
    // bring-up recusa em vez de ligar um driver que gpu::accel_mode()
    // continuaria reportando como VIRTIO_2D.
    if (target != &entries[0]) {
        out.result = NativeGpuResult::NOT_BROADWELL;
        out.reason = "GPU primaria nao e Broadwell (outra GPU primaria; GOP mantido)";
        return out;
    }
    const uint64_t bar0 = target->bar[0];
    if (target->bar_io[0] || bar0 == 0u) {
        out.result = NativeGpuResult::NO_BAR;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    out.bar0 = bar0;
    // G-01: mede a janela do BAR0 SO do alvo (pci::mem_bar_size desliga o
    // decode de memoria, escreve 0xFFFFFFFF no BAR e RESTAURA BAR e comando).
    // Tamanho 0 = janela nao mensuravel: sem BAR confiavel, sem modeset.
    pci::Device target_dev{};
    target_dev.bus = target->bus;
    target_dev.dev = target->dev;
    target_dev.fn = target->fn;
    target_dev.vendor = target->vendor;
    target_dev.device = target->device;
    out.bar0_size = pci::mem_bar_size(access, target_dev, 0);
    if (out.bar0_size == 0u) {
        out.result = NativeGpuResult::NO_BAR;
        out.reason = "BAR0 da GPU sem tamanho mensuravel (GOP mantido)";
        return out;
    }
    // DSPASURF e um registrador de 32 bits: o framebuffer GOP tem que estar
    // abaixo de 4 GiB para o display engine o alcancar.
    if (gop_fb.base_addr > 0xFFFFFFFFULL) {
        out.result = NativeGpuResult::FB_PHYS_TOO_HIGH;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    // Modo: o do GOP quando valido, senao o nativo do painel do 5558.
    uint32_t w = gop_fb.width, h = gop_fb.height;
    if (w == 0u || h == 0u || w > 3840u || h > 2160u) { w = 1366u; h = 768u; }
    ::intel_gpu::MmioOps mmio = make_mmio ? make_mmio(mmio_ctx, bar0, out.bar0_size) : ::intel_gpu::MmioOps{};
    auto* fb_ptr = reinterpret_cast<uint32_t*>(static_cast<uintptr_t>(gop_fb.base_addr));
    if (!gpu.init(target->vendor, target->device, mmio, fb_ptr,
                  static_cast<uint32_t>(gop_fb.base_addr), gop_fb.size_bytes)) {
        // P2-3: INIT_FAILED tambem restaura (idempotente: shutdown + limpar flag).
        restore_gop_fallback(gpu);
        out.result = NativeGpuResult::INIT_FAILED;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    // F-01: salva o estado do display ANTES do modeset. Sem estado valido
    // (MMIO morto), aborta sem escrever nada.
    if (!gpu.save_display_state()) {
        restore_gop_fallback(gpu);
        out.result = NativeGpuResult::MODE_FAILED;
        out.reason = "MMIO da GPU sem resposta antes do modeset (GOP mantido)";
        return out;
    }
    // F-04: escolha do stride. Primeiro o alinhado a 64 bytes; se ele nao
    // couber no GOP, usa o stride que o firmware JA usa neste boot — lido de
    // DSPASTRIDE antes do modeset (o pipe do firmware varre com ele agora),
    // ou, em ultimo caso, o stride do proprio GOP (pixels_per_scanline * 4).
    // Qualquer candidato tem que ser multiplo de 4, >= largura*4 e caber no
    // buffer; senao, FB_TOO_SMALL. Numeros do caso canonico 1366x768: stride
    // alinhado 5504 precisa de 768*5504 = 4.227.072 B; o GOP 1366x768x4 tem
    // 4.196.352 B (e NAO 4.194.304 — a conta da critica estava errada: o
    // produto correto e 1.049.088 px * 4 = 4.196.352); o stride do firmware
    // 5464 precisa de exatamente 768*5464 = 4.196.352 B e cabe.
    auto stride_fits = [&](uint32_t mw, uint32_t mh, uint32_t st) {
        return st != 0u && (st % 4u) == 0u && st >= mw * 4u &&
               static_cast<uint64_t>(mh) * st <= gop_fb.size_bytes;
    };
    auto pick_stride = [&](uint32_t mw, uint32_t mh) -> uint32_t {
        const uint32_t aligned = ((mw * 4u) + 63u) & ~63u;
        if (stride_fits(mw, mh, aligned)) return aligned;
        const uint32_t fw = gpu.saved_state().dspastride;
        if (stride_fits(mw, mh, fw)) return fw;
        const uint32_t gop_stride = gop_fb.pixels_per_scanline * 4u;
        if (stride_fits(mw, mh, gop_stride)) return gop_stride;
        return 0u;
    };
    uint32_t stride = pick_stride(w, h);
    if (stride == 0u) { w = 1366u; h = 768u; stride = pick_stride(w, h); }
    if (stride == 0u) {
        restore_gop_fallback(gpu);
        out.result = NativeGpuResult::FB_TOO_SMALL;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    out.firmware_stride = (stride != (((w * 4u) + 63u) & ~63u));
    if (!gpu.set_mode(w, h, 60, ::intel_gpu::OutputConnector::EDP_INTERNAL, stride)) {
        restore_gop_fallback(gpu);
        out.result = NativeGpuResult::MODE_FAILED;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    // F-02: prova de clock. O readback acima prova que os registradores
    // aceitaram os valores, NAO que o pipe varre. Se o contador de quadros
    // nao avancar, o pipe esta sem clock: restaura tudo e falha para o GOP
    // — nunca "OK" com tela preta.
    if (!confirm_pipe_clock(gpu, wait_ms)) {
        restore_gop_fallback(gpu);
        out.result = NativeGpuResult::CLOCK_NOT_RUNNING;
        out.reason = native_gpu_result_str(out.result);
        return out;
    }
    out.clock_confirmed = true;
    // Backlight na MESMA base MMIO, logo apos o modeset. Falha aqui nao trava o
    // video: o brilho fica indisponivel e o PWM do firmware continua como esta.
    // (G-12: panel.init() so aceita 8086:1616; para 161E/1612/1626 o video segue
    // sem controle de brilho.)
    inspiron_panel::PwmOps pwm{};
    pwm.ctx = mmio.ctx;
    pwm.rd32 = mmio.rd32;
    pwm.wr32 = mmio.wr32;
    out.backlight_ready = panel.init(target->vendor, target->device, pwm);
    gpu::set_intel_driver_ready(true);
    out.native_fb.base_addr = gop_fb.base_addr;
    out.native_fb.size_bytes = gop_fb.size_bytes;
    out.native_fb.width = w;
    out.native_fb.height = h;
    out.native_fb.pixels_per_scanline = gpu.mode().stride_bytes / 4u;
    // XRGB8888 em memoria little-endian e B,G,R,X — o mesmo layout que o
    // compositor ja produz em pack(), entao sem troca R/B no present.
    out.native_fb.pixel_order = PixelOrder::BGRX;
    out.native_fb.blt_gop = 0;
    out.result = NativeGpuResult::OK;
    out.reason = native_gpu_result_str(out.result);
    return out;
}

} // namespace intel_gpu
