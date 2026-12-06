#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — Drivers nativos de GPU: ESQUELETO DOCUMENTADO.
//
// Este arquivo NAO e um driver de GPU. Ele mapeia, por fornecedor, o que
// um driver nativo precisaria fazer, com os passos, os registradores de
// referencia e o motivo de cada passo estar bloqueado. A unica coisa que
// roda de verdade aqui e a deteccao (ler PCI IDs e BARs, que ja vem de
// gpu_enum.hpp) — todo o resto devolve "nao implementado" com o motivo.
//
// Por que esqueleto e nao driver: escrever um driver de GPU nativo
// (i915/amdgpu/nouveau) sem a placa real para testar e sem os manuais
// completos do modelo e prometer o que nao se pode validar. O Henrique
// pediu rigor e proibiu afirmar funcionamento sem teste real. O caminho
// testavel da v2.1 e o VirtIO-GPU (arch/virtio_gpu.hpp) + compositor
// afinado ao cache (ui/compositor_accel.hpp). Os drivers nativos ficam
// mapeados para o trabalho futuro, com os pontos de entrada prontos.
//
// Registradores citados abaixo sao offsets de REFERENCIA PUBLICA
// (Intel PRM vol. 2, envydis/nouveau, documentacao AMDGPU) e estao
// marcados como "a validar contra o manual do modelo" — nenhum deles e
// acessado por este codigo. Se um offset estiver errado para um modelo
// especifico, nada quebra: o esqueleto nao toca em MMIO.
//
// Freestanding: so "../include/types.hpp" e "gpu_enum.hpp".
#include "../include/types.hpp"
#include "gpu.hpp"

namespace native {

// Estado de um passo do esqueleto.
enum class StepState : uint8_t {
    READY = 0,    // pode rodar hoje (so deteccao: ler IDs/BARs)
    BLOCKED = 1,  // mapeado, mas bloqueado (ver `why`)
    FUTURE = 2    // fora do escopo da v2.1 (ex.: 3D, video decode)
};

struct Step {
    const char* name = "";
    StepState state = StepState::FUTURE;
    const char* why = ""; // motivo do bloqueio, quando houver
};

struct RegRef {
    const char* name = "";
    uint32_t offset = 0;   // offset no MMIO (BAR0, salvo indicacao contraria)
    const char* note = ""; // fonte / o que validar
};

// Driver nativo (esqueleto) para UMA GPU detectada.
struct NativeDriver {
    gpu::Kind kind = gpu::Kind::NONE;
    char vendor_name[16] = "";
    char family[64] = "";
    char driver_name[32] = ""; // ex.: "i915 (esqueleto)"
    // Sempre false nesta versao: nenhum driver nativo acelera nada.
    bool can_accelerate = false;
    Step steps[8]{};
    int step_count = 0;
    RegRef regs[8]{};
    int reg_count = 0;
    char status[96] = "sem driver 3D nativo nesta versao — 2D por GOP";
};

inline const char* step_state_name(StepState s) {
    switch (s) {
        case StepState::READY: return "pronto";
        case StepState::BLOCKED: return "bloqueado";
        default: return "futuro";
    }
}

// ------------------------------------------------------------------ Intel
// i915 (Gen9/Gen11/Gen12/Xe/Arc). Referencia: Intel PRM vol. 2 (display),
// vol. 4 (GTT). Offsets de partida — validar contra o PRM do modelo.
inline void fill_intel(NativeDriver& d) {
    kstd::strcpy_safe(d.vendor_name, "Intel", sizeof(d.vendor_name));
    kstd::strcpy_safe(d.driver_name, "i915 (esqueleto)", sizeof(d.driver_name));
    d.steps[0] = {"ler PCI IDs e BAR0 (MMIO)", StepState::READY, ""};
    d.steps[1] = {"mapear MMIO (BAR0) com paginacao de dispositivo", StepState::BLOCKED,
                  "precisa de mapeamento Device (nao-cacheavel) no paginador"};
    d.steps[2] = {"ler EDID via GMBUS / DDC", StepState::BLOCKED,
                  "precisa do barramento GMBUS e do driver I2C do modelo"};
    d.steps[3] = {"programar PIPEACONF + planos (DSPACNTR/DSPASURF)", StepState::BLOCKED,
                  "sequencia de modesetting por geracao; sem placa real nao se valida"};
    d.steps[4] = {"GTT: mapear VRAM e alocar buffers de scanout", StepState::BLOCKED,
                  "tabela GTT por geracao; erro aqui corrompe a tela ou trava o boot"};
    d.steps[5] = {"aceleracao 2D/3D (blitter, execbuf)", StepState::FUTURE,
                  "fora da v2.1: precisa de GEM + scheduler de GPU"};
    d.step_count = 6;
    d.regs[0] = {"PIPEACONF A", 0x70008, "Intel PRM vol. 2 — validar por geracao"};
    d.regs[1] = {"PIPEACONF B", 0x71008, "Intel PRM vol. 2 — validar por geracao"};
    d.regs[2] = {"PIPEACONF C", 0x72008, "Intel PRM vol. 2 — validar por geracao"};
    d.regs[3] = {"DSPACNTR (plano A)", 0x70180, "Intel PRM vol. 2"};
    d.regs[4] = {"DSPASTRIDE (plano A)", 0x70188, "Intel PRM vol. 2"};
    d.regs[5] = {"DSPASURF (plano A)", 0x7019C, "Intel PRM vol. 2"};
    d.regs[6] = {"VGA legado", 0x3C0, "portas 0x3C0-0x3DF (modo VGA, nao MMIO)"};
    d.reg_count = 7;
}

// ------------------------------------------------------------------ AMD
// amdgpu (Polaris/Vega/RDNA). Referencia: documentacao AMDGPU / DC.
// A particularidade da AMD e que o modesetting depende do ATOM BIOS da
// placa (tabelas de clocks, conectores e encoders) — sem ele nao ha como
// programar a saida com seguranca. Por isso o esqueleto para no passo 2.
inline void fill_amd(NativeDriver& d) {
    kstd::strcpy_safe(d.vendor_name, "AMD", sizeof(d.vendor_name));
    kstd::strcpy_safe(d.driver_name, "amdgpu (esqueleto)", sizeof(d.driver_name));
    d.steps[0] = {"ler PCI IDs e BARs (FB, doorbell, MMIO)", StepState::READY, ""};
    d.steps[1] = {"mapear MMIO (BAR5) com paginacao de dispositivo", StepState::BLOCKED,
                  "precisa de mapeamento Device (nao-cacheavel) no paginador"};
    d.steps[2] = {"ler e interpretar o ATOM BIOS (clocks, conectores)", StepState::BLOCKED,
                  "sem ATOM BIOS nao ha modesetting seguro; parser ATOM nao existe"};
    d.steps[3] = {"Display Core: programar CRTC/encoder/connector", StepState::BLOCKED,
                  "depende do passo 2 e da placa real para validar"};
    d.steps[4] = {"SMC: gerencia de energia e clocks", StepState::BLOCKED,
                  "firmware SMC por modelo; sem ele a placa fica em clock minimo"};
    d.steps[5] = {"aceleracao 3D (AMDGPU GEM/TTM)", StepState::FUTURE,
                  "fora da v2.1"};
    d.step_count = 6;
    d.regs[0] = {"MMIO (BAR5)", 0x00000000, "base do MMIO — offset relativo ao BAR5"};
    d.regs[1] = {"Doorbell (BAR2)", 0x00000000, "base do doorbell — offset relativo ao BAR2"};
    d.regs[2] = {"Framebuffer (BAR0)", 0x00000000, "janela do framebuffer — tamanho via BAR"};
    d.reg_count = 3;
}

// ------------------------------------------------------------------ NVIDIA
// nouveau (Pascal/Turing/Ampere/Ada). Referencia: envydis (documentacao
// reversa do nouveau). A NVIDIA nao publica manual completo; o driver
// depende de firmware assinado (falcon) para varias funcoes — sem ele,
// partes do hardware nao ligam. Por isso o esqueleto para no passo 2.
inline void fill_nvidia(NativeDriver& d) {
    kstd::strcpy_safe(d.vendor_name, "NVIDIA", sizeof(d.vendor_name));
    kstd::strcpy_safe(d.driver_name, "nouveau (esqueleto)", sizeof(d.driver_name));
    d.steps[0] = {"ler PCI IDs e BAR0 (MMIO)", StepState::READY, ""};
    d.steps[1] = {"mapear MMIO (BAR0) com paginacao de dispositivo", StepState::BLOCKED,
                  "precisa de mapeamento Device (nao-cacheavel) no paginador"};
    d.steps[2] = {"carregar firmware assinado (falcon) quando exigido", StepState::BLOCKED,
                  "firmware por modelo, assinado pela NVIDIA; sem ele varias funcoes nao ligam"};
    d.steps[3] = {"modesetting (disp, sor, dac)", StepState::BLOCKED,
                  "sequencia por geracao (envydis); sem placa real nao se valida"};
    d.steps[4] = {"PFIFO/PGRAPH: canais e motores 3D", StepState::FUTURE,
                  "fora da v2.1"};
    d.step_count = 5;
    d.regs[0] = {"PMC_ENABLE", 0x000200, "envydis — a validar por geracao"};
    d.regs[1] = {"PGRAPH", 0x400000, "envydis — base do motor grafico, a validar"};
    d.regs[2] = {"PFIFO_INTR_0", 0x000100, "envydis — interrupcoes da fila de comandos, a validar"};
    d.reg_count = 3;
}

// ------------------------------------------------------------------ probe
// Monta o esqueleto para a GPU `e`. Sempre devolve um NativeDriver
// preenchido (mesmo para Kind::NONE / GOP_FALLBACK, com driver vazio e
// status explicando que nao ha GPU PCI). can_accelerate() e sempre false
// nesta versao — e o ponto central da honestidade deste modulo.
inline NativeDriver probe(const gpu::GpuEntry& e) {
    NativeDriver d{};
    d.kind = e.kind;
    kstd::strcpy_safe(d.family, e.family, sizeof(d.family));
    switch (e.kind) {
        case gpu::Kind::INTEL: fill_intel(d); break;
        case gpu::Kind::AMD: fill_amd(d); break;
        case gpu::Kind::NVIDIA: fill_nvidia(d); break;
        case gpu::Kind::VIRTIO_GPU:
            kstd::strcpy_safe(d.vendor_name, "VirtIO", sizeof(d.vendor_name));
            kstd::strcpy_safe(d.driver_name, "virtio-gpu (2D)", sizeof(d.driver_name));
            kstd::strcpy_safe(d.status, "2D por virtio-gpu — ver arch/virtio_gpu.hpp", sizeof(d.status));
            d.steps[0] = {"comandos 2D (create/scanout/flush)", StepState::READY,
                          "implementado em arch/virtio_gpu.hpp"};
            d.step_count = 1;
            d.can_accelerate = true; // unico caso com aceleracao real nesta versao
            return d;
        case gpu::Kind::BOCHS_VGA: case gpu::Kind::VMWARE: case gpu::Kind::CIRRUS:
        case gpu::Kind::VIRTUALBOX: case gpu::Kind::OTHER_VGA:
            kstd::strcpy_safe(d.vendor_name, kind_name(e.kind), sizeof(d.vendor_name));
            kstd::strcpy_safe(d.driver_name, "GOP (2D por CPU)", sizeof(d.driver_name));
            kstd::strcpy_safe(d.status, "VGA de VM — 2D por GOP, sem driver nativo", sizeof(d.status));
            d.steps[0] = {"2D por GOP (framebuffer linear + SIMD)", StepState::READY, ""};
            d.step_count = 1;
            return d;
        default:
            kstd::strcpy_safe(d.driver_name, "nenhum", sizeof(d.driver_name));
            kstd::strcpy_safe(d.status, "sem GPU PCI — 2D por GOP quando houver framebuffer", sizeof(d.status));
            return d;
    }
    // Intel/AMD/NVIDIA: status padrao de esqueleto (sem aceleracao).
    kstd::strcpy_safe(d.status, "sem driver 3D nativo nesta versao — 2D por GOP", sizeof(d.status));
    d.can_accelerate = false;
    return d;
}

inline bool can_accelerate(const NativeDriver& d) { return d.can_accelerate; }

// Uma linha em pt-BR para `sys` / `drivers`.
// Ex.: "Driver GPU: i915 (esqueleto) — Intel HD Graphics 630 — sem driver
// 3D nativo nesta versao — 2D por GOP".
inline void format_native(const NativeDriver& d, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    kstd::strcpy_safe(out, "Driver GPU: ", cap);
    kstd::strcat_safe(out, d.driver_name, cap);
    if (d.family[0]) {
        kstd::strcat_safe(out, " — ", cap);
        kstd::strcat_safe(out, d.family, cap);
    }
    kstd::strcat_safe(out, " — ", cap);
    kstd::strcat_safe(out, d.status, cap);
}

} // namespace native
