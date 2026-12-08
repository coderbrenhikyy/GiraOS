#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// GiraOS Elite v2.1 — GPU: deteccao automatica por PCI e modo de aceleracao.
//
// Novo modulo (nao existia na v1.13). Detecta a GPU pelo barramento PCI e
// decide honestamente como o compositor deve renderizar:
//
//   * virtio-gpu (1AF4:1041 e 1AF4:1050): unico caso com aceleracao 2D
//     declarada aqui (comandos 2D virtio-gpu). has_accel() == true.
//   * Intel (8086), AMD (1002) e NVIDIA (10DE), classe VGA 0x03: GPU
//     dedicada detectada, MAS SEM driver 3D nativo nesta versao.
//     has_accel() == false e o compositor cai para 2D por GOP (framebuffer
//     linear + SIMD na CPU). Nao se afirma aceleracao que nao existe.
//     EXCECAO (frente GPU-HD5500): Broadwell 8086:1616/161E/1612/1626 COM o
//     driver nativo ligado pelo boot (modeset verificado) vira INTEL_2D e
//     has_accel() == true — so para 2D (modeset + cursor HW; blit por CPU
//     no framebuffer nativo; sem 3D, sem motor BLT).
//   * Bochs/QEMU VGA (1234:1111) e VMware SVGA (15AD:0405): VGA de maquina
//     virtual, tambem sem driver nativo — 2D por GOP.
//   * Sem GPU PCI e com framebuffer GOP: GOP_FALLBACK (2D por GOP).
//   * Sem GPU PCI e sem GOP: NONE (sem saida de video conhecida).
//
// VRAM: vram_bytes e 0 (desconhecida) em todos os casos por enquanto — nunca
// se inventa um tamanho. Medir BARs PCI e trabalho futuro, a declarar aqui
// quando existir.
//
// Ordem de prioridade na escolha (primeira GPU encontrada vence):
//   virtio-gpu > Intel/AMD/NVIDIA dedicada > Bochs > VMware > GOP.
//
// HOOKS PARA O COMPOSITOR (onde plugar):
//   1. No boot, depois de cpu::detect() e de obter o BootInfo:
//        gpu::detect(pci::system_access(bi), bi.fb.base_addr != 0);
//   2. Na inicializacao do compositor, consultar gpu::accel_mode():
//        VIRTIO_2D -> usar comandos 2D virtio-gpu (driver a implementar;
//                     ate la, o compositor pode usar GOP_2D como fallback
//                     e registrar que a aceleracao nao esta ligada);
//        GOP_2D    -> blit no framebuffer linear com SIMD na CPU
//                     (ui/pixel_ops.hpp, caminho ja existente na v1.13);
//        CPU_ONLY  -> renderizar num buffer sombra em RAM; nao ha
//                     framebuffer GOP para apresentar;
//        NONE      -> sem video (modo texto/serial ou headless).
//   3. O comando `sys` / `drivers` mostra gpu::format_gpu().
// Nenhum hardware fisico foi testado: a deteccao foi validada no simulador
// hospedeiro (PCI falso) e em QEMU, quando disponivel. Ver INTEGRACAO.md.
//
// Freestanding: so "../include/types.hpp", "pci.hpp" (copia fiel da v1.13)
// e helpers kstd. Sem headers da std. A varredura PCI e propria deste
// arquivo (nao depende de arch/pci_access.hpp, que puxa ACPI/BootInfo).
#include "../include/types.hpp"
#include "pci.hpp"

namespace gpu {

enum class Kind : uint8_t {
    NONE = 0,       // nenhuma GPU PCI encontrada (e sem GOP, se for o caso)
    VIRTIO_GPU,     // virtio-gpu (1AF4:1041 / 1050) — 2D acelerado
    INTEL,          // Intel VGA (8086, classe 0x03) — sem driver 3D nativo
    AMD,            // AMD VGA (1002, classe 0x03) — sem driver 3D nativo
    NVIDIA,         // NVIDIA VGA (10DE, classe 0x03) — sem driver 3D nativo
    BOCHS_VGA,      // Bochs/QEMU VGA (1234:1111) — 2D por GOP
    VMWARE,         // VMware SVGA (15AD:0405) — 2D por GOP
    CIRRUS,         // Cirrus Logic VGA (1013:00B8) — 2D por GOP
    VIRTUALBOX,     // VirtualBox VGA (80EE:BEEF) — 2D por GOP
    OTHER_VGA,      // classe 0x03 de outro fornecedor — 2D por GOP (nunca
                    // devolvido por classify_device; ver DECISOES.md)
    GOP_FALLBACK    // sem GPU PCI, mas com framebuffer GOP (UEFI)
};

// Modo de renderizacao que o compositor deve usar.
enum class Accel : uint8_t {
    NONE = 0,   // sem video conhecido
    CPU_ONLY,   // GPU detectada, mas sem framebuffer GOP: so buffer sombra em RAM
    VIRTIO_2D,  // comandos 2D virtio-gpu
    GOP_2D,     // framebuffer linear GOP + SIMD na CPU
    // Frente GPU-HD5500: HD 5500 com driver nativo ligado (modeset + cursor por
    // hardware; blit por CPU no framebuffer nativo — NAO e o motor BLT da GPU,
    // e NAO ha 3D). So existe quando o boot ligou o BroadwellGpu com sucesso.
    INTEL_2D
};

struct GpuInfo {
    Kind kind = Kind::NONE;
    uint16_t vendor = 0;
    uint16_t device = 0;
    uint8_t bus = 0, dev = 0, fn = 0;
    uint64_t vram_bytes = 0; // 0 = desconhecida — nunca inventar um valor
    bool gop_fb = false;     // ha framebuffer GOP (bi.fb.base_addr != 0)?
    bool accelerated = false; // true so para virtio-gpu (ver cabecalho)
    char name[64] = "nenhuma GPU detectada";
};

inline GpuInfo& info() {
    static constinit GpuInfo g{};
    return g;
}

inline const char* kind_name(Kind k) {
    switch (k) {
        case Kind::VIRTIO_GPU: return "VirtIO GPU";
        case Kind::INTEL: return "Intel";
        case Kind::AMD: return "AMD";
        case Kind::NVIDIA: return "NVIDIA";
        case Kind::BOCHS_VGA: return "Bochs/QEMU VGA";
        case Kind::VMWARE: return "VMware SVGA";
        case Kind::CIRRUS: return "Cirrus VGA";
        case Kind::VIRTUALBOX: return "VirtualBox VGA";
        case Kind::OTHER_VGA: return "VGA generica";
        case Kind::GOP_FALLBACK: return "GOP (fallback)";
        default: return "nenhuma";
    }
}

inline const char* accel_name(Accel a) {
    switch (a) {
        case Accel::VIRTIO_2D: return "2D via virtio-gpu";
        case Accel::GOP_2D: return "2D via GOP (CPU/SIMD)";
        case Accel::CPU_ONLY: return "somente CPU (sem framebuffer)";
        case Accel::INTEL_2D: return "2D via driver Intel (modeset + cursor HW; blit por CPU no framebuffer nativo)";
        default: return "nenhuma";
    }
}

// Dispositivos Broadwell com driver nativo (arch/intel_hd5500.hpp). So estes
// podem virar INTEL_2D — um Intel generico (ex.: 0x1234) continua em GOP_2D.
inline bool is_broadwell_gpu(uint16_t vendor, uint16_t device) {
    if (vendor != 0x8086) return false;
    return device == 0x1616 || device == 0x161E || device == 0x1612 || device == 0x1626;
}

// Flag de que o boot ligou o BroadwellGpu com sucesso (modeset verificado).
// Quem a liga e intel_gpu::bring_up_native_gpu(); quem a limpa e o fallback
// GOP. Separada de GpuInfo porque o driver e ligado DEPOIS de detect().
inline bool& intel_driver_ready_flag() {
    static bool g = false;
    return g;
}
inline void set_intel_driver_ready(bool on) { intel_driver_ready_flag() = on; }
inline bool intel_driver_ready() { return intel_driver_ready_flag(); }

// True quando a GPU detectada e uma Broadwell com o driver ligado.
// Invariante multi-GPU (G-09): o bring-up so liga o driver quando a Broadwell
// e a GPU PRIMARIA (primeira entrada da enumeracao por prioridade). Com
// virtio-gpu + Broadwell, a primaria e a virtio, o bring-up recusa e esta
// funcao continua false — "driver ligado" nunca diverge de accel_mode().
// Sem essa regra, o bring-up ligaria o driver e accel_mode() continuaria
// dizendo VIRTIO_2D (o 5558 nao tem virtio-gpu; a regra e para maquinas com
// duas GPUs).
inline bool intel_2d_active() {
    const GpuInfo& g = info();
    return g.kind == Kind::INTEL && is_broadwell_gpu(g.vendor, g.device) && intel_driver_ready();
}

// Prioridade: menor numero vence (ver cabecalho).
inline int priority(Kind k) {
    switch (k) {
        case Kind::VIRTIO_GPU: return 0;
        case Kind::INTEL: case Kind::AMD: case Kind::NVIDIA: return 1;
        case Kind::BOCHS_VGA: return 2;
        case Kind::VMWARE: return 3;
        case Kind::CIRRUS: case Kind::VIRTUALBOX: return 4;
        case Kind::OTHER_VGA: return 5;
        case Kind::GOP_FALLBACK: return 6;
        default: return 7;
    }
}

// Classifica UM dispositivo PCI. Devolve Kind::NONE quando nao e uma GPU
// reconhecida (a decisao de cair para GOP_FALLBACK e de detect()).
inline Kind classify_device(const pci::Device& d) {
    // VirtIO-GPU so com classe display 0x03: 1AF4:1041 e o ID transicional
    // da virtio-net e nao pode ser confundido com GPU (correcao do modulo
    // gpu; a suite src-v2.1 so exercita 1041/1050 com cls 0x03).
    if (d.cls == 0x03 && d.vendor == 0x1AF4 && (d.device == 0x1050 || d.device == 0x1041)) return Kind::VIRTIO_GPU;
    if (d.vendor == 0x1234 && d.device == 0x1111) return Kind::BOCHS_VGA;
    if (d.vendor == 0x15AD && d.device == 0x0405) return Kind::VMWARE;
    if (d.vendor == 0x1013 && d.device == 0x00B8) return Kind::CIRRUS;
    if (d.vendor == 0x80EE && d.device == 0xBEEF) return Kind::VIRTUALBOX;
    if (d.cls == 0x03) {
        if (d.vendor == 0x8086) return Kind::INTEL;
        if (d.vendor == 0x1002) return Kind::AMD;
        if (d.vendor == 0x10DE) return Kind::NVIDIA;
        return Kind::OTHER_VGA;
    }
    return Kind::NONE;
}

inline void fmt_hex4(uint16_t v, char* out, size_t cap) {
    static constexpr char H[] = "0123456789abcdef";
    char s[5] = {H[(v >> 12) & 15], H[(v >> 8) & 15], H[(v >> 4) & 15], H[v & 15], 0};
    kstd::strcat_safe(out, s, cap);
}

// Preenche o nome a partir do tipo e dos IDs PCI ("VirtIO GPU (1af4:1050)").
inline void fill_name(GpuInfo& g) {
    kstd::strcpy_safe(g.name, kind_name(g.kind), sizeof(g.name));
    if (g.kind == Kind::VIRTIO_GPU || g.kind == Kind::INTEL || g.kind == Kind::AMD ||
        g.kind == Kind::NVIDIA || g.kind == Kind::BOCHS_VGA || g.kind == Kind::VMWARE || g.kind == Kind::OTHER_VGA) {
        kstd::strcat_safe(g.name, " (", sizeof(g.name));
        fmt_hex4(g.vendor, g.name, sizeof(g.name));
        kstd::strcat_safe(g.name, ":", sizeof(g.name));
        fmt_hex4(g.device, g.name, sizeof(g.name));
        kstd::strcat_safe(g.name, ")", sizeof(g.name));
    }
}

// Modo de aceleracao a partir do estado detectado. Regra honesta:
// virtio-gpu -> VIRTIO_2D; Broadwell com driver ligado -> INTEL_2D (2D por
// driver, sem 3D); qualquer outra GPU sem driver nativo e sem GOP -> CPU_ONLY;
// com GOP -> GOP_2D; nada detectado -> NONE.
inline Accel accel_mode() {
    const GpuInfo& g = info();
    if (intel_2d_active()) return Accel::INTEL_2D;
    switch (g.kind) {
        case Kind::VIRTIO_GPU: return Accel::VIRTIO_2D;
        case Kind::NONE: return Accel::NONE;
        case Kind::GOP_FALLBACK: return Accel::GOP_2D;
        default: return g.gop_fb ? Accel::GOP_2D : Accel::CPU_ONLY;
    }
}

// True para virtio-gpu e para Broadwell com o driver nativo ligado (2D).
// Intel/AMD/NVIDIA sem driver ligado devolvem false — o compositor usa GOP.
inline bool has_accel() { return info().accelerated || intel_2d_active(); }

// Varre o PCI (ate max_bus barramentos) e preenche info() com a PRIMEIRA
// GPU por prioridade. access == nullptr (hospedeiro sem PCI bare-metal)
// significa "sem PCI": cai para GOP_FALLBACK se has_gop_fb, senao NONE.
// Devolve true quando alguma GPU PCI foi encontrada.
inline bool detect(pci::ConfigAccess* access, bool has_gop_fb, int max_bus = 16) {
    GpuInfo& g = info();
    g = GpuInfo{};
    g.gop_fb = has_gop_fb;
    Kind best = Kind::NONE;
    pci::Device best_dev{};
    if (access) {
        for (int bus = 0; bus < max_bus; ++bus)
            for (int dev = 0; dev < 32; ++dev)
                for (int fn = 0; fn < 8; ++fn) {
                    auto b = static_cast<uint8_t>(bus), dv = static_cast<uint8_t>(dev), f = static_cast<uint8_t>(fn);
                    uint32_t id = access->read32(b, dv, f, 0);
                    if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                    pci::Device d{};
                    d.bus = b; d.dev = dv; d.fn = f;
                    d.vendor = static_cast<uint16_t>(id);
                    d.device = static_cast<uint16_t>(id >> 16);
                    uint32_t c = access->read32(b, dv, f, 0x08);
                    d.cls = static_cast<uint8_t>(c >> 24);
                    d.subcls = static_cast<uint8_t>(c >> 16);
                    d.progif = static_cast<uint8_t>(c >> 8);
                    Kind k = classify_device(d);
                    if (k != Kind::NONE && (best == Kind::NONE || priority(k) < priority(best))) {
                        best = k;
                        best_dev = d;
                    }
                    if (fn == 0 && !((access->read32(b, dv, 0, 0x0C) >> 16) & 0x80)) break; // nao multifuncao
                }
    }
    if (best != Kind::NONE) {
        g.kind = best;
        g.vendor = best_dev.vendor;
        g.device = best_dev.device;
        g.bus = best_dev.bus; g.dev = best_dev.dev; g.fn = best_dev.fn;
        g.vram_bytes = 0; // desconhecida — nunca inventar (ver cabecalho)
        g.accelerated = (best == Kind::VIRTIO_GPU);
        fill_name(g);
        return true;
    }
    if (has_gop_fb) {
        g.kind = Kind::GOP_FALLBACK;
        g.accelerated = false;
        kstd::strcpy_safe(g.name, "GOP (framebuffer UEFI, sem GPU PCI)", sizeof(g.name));
    } else {
        g.kind = Kind::NONE;
        kstd::strcpy_safe(g.name, "nenhuma GPU detectada", sizeof(g.name));
    }
    return false;
}

// Relatorio em pt-BR para `sys` / `drivers` (uma linha, sem '\n' no fim).
// Ex.: "GPU: VirtIO GPU (1af4:1050) em 00:02.0 — aceleracao: 2D via virtio-gpu; VRAM: desconhecida".
inline void format_gpu(char* out, size_t cap) {
    const GpuInfo& g = info();
    out[0] = 0;
    kstd::strcpy_safe(out, "GPU: ", cap);
    kstd::strcat_safe(out, g.name, cap);
    if (g.kind != Kind::NONE && g.kind != Kind::GOP_FALLBACK) {
        kstd::strcat_safe(out, " em ", cap);
        char tmp[8] = "";
        kstd::u64_to_hex(g.bus, tmp, 2);
        kstd::strcat_safe(out, tmp + 2, cap); // tira o "0x"
        kstd::strcat_safe(out, ":", cap);
        kstd::u64_to_hex(g.dev, tmp, 2);
        kstd::strcat_safe(out, tmp + 2, cap);
        kstd::strcat_safe(out, ".", cap);
        kstd::u64_to_hex(g.fn, tmp, 1);
        kstd::strcat_safe(out, tmp + 2, cap);
    }
    kstd::strcat_safe(out, " — aceleracao: ", cap);
    kstd::strcat_safe(out, accel_name(accel_mode()), cap);
    kstd::strcat_safe(out, "; VRAM: ", cap);
    if (g.vram_bytes) {
        kstd::cat_u64(out, g.vram_bytes / (1024 * 1024), cap);
        kstd::strcat_safe(out, " MiB", cap);
    } else {
        kstd::strcat_safe(out, "desconhecida", cap);
    }
    if (g.kind == Kind::INTEL || g.kind == Kind::AMD || g.kind == Kind::NVIDIA)
        kstd::strcat_safe(out, intel_2d_active()
            ? " (2D por driver Intel: modeset + cursor HW; blit por CPU no framebuffer nativo; sem 3D)"
            : " (sem driver 3D nativo nesta versao — 2D por GOP)", cap);
    if (g.kind == Kind::NONE)
        kstd::strcat_safe(out, " (sem GPU PCI e sem framebuffer GOP)", cap);
}


// ---- Enumeracao de todas as GPUs (modulo gpu, fundido) --------
// ------------------------------------------------------------------ familias
// Tabela de referencia (IDs publicos de dispositivos). E so uma tabela de
// nomes: um ID fora dela nao vira "desconhecido" por erro, e sim por
// honestidade — o dispositivo continua detectado e usavel por GOP.
// Fontes: IDs PCI publicos dos fabricantes (pci-ids). A tabela cobre as
// familias mais comuns em maquinas de teste; ampliar a tabela nao muda
// nenhum comportamento, so o nome exibido.
inline bool family_name(uint16_t vendor, uint16_t device, char* out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = 0;
    struct Fam { uint16_t vendor, device; const char* name; };
    static constexpr Fam TABLE[] = {
        // Intel (8086) — Broadwell GT2 com driver nativo (frente GPU-HD5500)
        {0x8086, 0x1616, "HD Graphics 5500 (Broadwell GT2, driver nativo)"},
        {0x8086, 0x161E, "HD Graphics 5300 (Broadwell GT2, driver nativo)"},
        {0x8086, 0x1612, "HD Graphics 5600 (Broadwell GT2, driver nativo)"},
        {0x8086, 0x1626, "HD Graphics 6000 (Broadwell GT2, driver nativo)"},
        // Intel (8086) — Gen9 / Gen11 / Gen12 / Xe / Arc
        {0x8086, 0x1912, "HD Graphics 530 (Skylake, Gen9)"},
        {0x8086, 0x5912, "HD Graphics 630 (Kaby Lake, Gen9.5)"},
        {0x8086, 0x3E92, "UHD Graphics 630 (Coffee Lake, Gen9.5)"},
        {0x8086, 0x9BC5, "UHD Graphics 630 (Comet Lake, Gen9.5)"},
        {0x8086, 0x8A52, "Iris Plus (Ice Lake, Gen11)"},
        {0x8086, 0x9A49, "Iris Xe (Tiger Lake, Gen12)"},
        {0x8086, 0x46A6, "UHD Graphics 770 (Alder Lake, Gen12)"},
        {0x8086, 0x56A0, "Arc A770 (Alchemist, Xe-HPG)"},
        {0x8086, 0x56A1, "Arc A750 (Alchemist, Xe-HPG)"},
        // AMD (1002) — Polaris / Vega / RDNA
        {0x1002, 0x67DF, "Radeon RX 480/580 (Polaris 10)"},
        {0x1002, 0x67FF, "Radeon RX 550/560 (Polaris 11)"},
        {0x1002, 0x15DD, "Radeon Vega 8 (Raven Ridge APU)"},
        {0x1002, 0x1636, "Radeon Vega (Renoir APU)"},
        {0x1002, 0x731F, "Radeon RX 5700 (Navi 10, RDNA)"},
        {0x1002, 0x73BF, "Radeon RX 6800 (Navi 21, RDNA2)"},
        {0x1002, 0x744C, "Radeon RX 7900 XTX (Navi 31, RDNA3)"},
        // NVIDIA (10DE) — Pascal / Turing / Ampere
        {0x10DE, 0x1B80, "GeForce GTX 1080 (Pascal)"},
        {0x10DE, 0x1C82, "GeForce GTX 1050 Ti (Pascal)"},
        {0x10DE, 0x1E04, "GeForce RTX 2080 (Turing)"},
        {0x10DE, 0x2184, "GeForce GTX 1660 (Turing)"},
        {0x10DE, 0x2204, "GeForce RTX 3090 (Ampere)"},
        {0x10DE, 0x2484, "GeForce RTX 3070 (Ampere)"},
        {0x10DE, 0x2684, "GeForce RTX 4090 (Ada Lovelace)"},
    };
    for (size_t i = 0; i < sizeof(TABLE) / sizeof(TABLE[0]); ++i) {
        if (TABLE[i].vendor == vendor && TABLE[i].device == device) {
            kstd::strcpy_safe(out, TABLE[i].name, cap);
            return true;
        }
    }
    return false; // nao mapeado: o chamador escreve "familia nao mapeada"
}

// ------------------------------------------------------------------ entradas
struct GpuEntry {
    Kind kind = Kind::NONE;
    uint16_t vendor = 0, device = 0;
    uint8_t bus = 0, dev = 0, fn = 0;
    uint8_t cls = 0, subcls = 0, progif = 0;
    uint64_t bar[6] = {};
    bool bar_io[6] = {};
    uint64_t bar_size[6] = {};   // tamanho MEDIDO da janela de cada BAR (0 = nao medido / I/O)
    uint64_t largest_mem_bar = 0; // maior BAR de memoria medido (janela, NAO e VRAM)
    uint64_t vram_bytes = 0;     // 0 = desconhecida — nunca inventar
    bool accelerated = false;    // true so para virtio-gpu
    bool intel_2d = false;       // true para Broadwell com driver nativo ligado
    char name[64] = "nenhuma GPU detectada";
    char family[64] = "";
};

// Escreve digitos hexadecimais minusculos (ex.: "1af4", "02"), sem "0x".
// (kstd::u64_to_hex usa maiusculas; o relatorio segue o padrao do
// hw_detect.hpp, que usa minusculas.)
inline void append_hex(char* out, size_t cap, uint16_t v, int digits) {
    static constexpr char H[] = "0123456789abcdef";
    char s[5] = "";
    for (int i = digits - 1; i >= 0; --i) {
        s[i] = H[v & 15];
        v >>= 4;
    }
    s[digits] = 0;
    kstd::strcat_safe(out, s, cap);
}
inline void append_hex4(char* out, size_t cap, uint16_t v) { append_hex(out, cap, v, 4); }

inline void fill_entry_name(GpuEntry& e) {
    kstd::strcpy_safe(e.name, kind_name(e.kind), sizeof(e.name));
    if (e.kind != Kind::NONE && e.kind != Kind::GOP_FALLBACK) {
        kstd::strcat_safe(e.name, " (", sizeof(e.name));
        append_hex4(e.name, sizeof(e.name), e.vendor);
        kstd::strcat_safe(e.name, ":", sizeof(e.name));
        append_hex4(e.name, sizeof(e.name), e.device);
        kstd::strcat_safe(e.name, ")", sizeof(e.name));
    }
    if (!family_name(e.vendor, e.device, e.family, sizeof(e.family)))
        kstd::strcpy_safe(e.family, "familia nao mapeada", sizeof(e.family));
}

// Modo de aceleracao a partir de UMA entrada. Regra honesta:
// virtio-gpu -> VIRTIO_2D; Broadwell com driver ligado -> INTEL_2D;
// qualquer outra GPU sem driver nativo e sem GOP -> CPU_ONLY; com GOP -> GOP_2D; nada -> NONE.
inline Accel accel_for(const GpuEntry& e, bool has_gop_fb) {
    if (e.intel_2d) return Accel::INTEL_2D;
    switch (e.kind) {
        case Kind::VIRTIO_GPU: return Accel::VIRTIO_2D;
        case Kind::NONE: return Accel::NONE;
        case Kind::GOP_FALLBACK: return Accel::GOP_2D;
        default: return has_gop_fb ? Accel::GOP_2D : Accel::CPU_ONLY;
    }
}

inline bool has_accel(const GpuEntry& e) { return e.accelerated || e.intel_2d; }

// ------------------------------------------------------------------ enumeracao
constexpr int MAX_GPUS = 8;

// Varre o PCI e preenche `out` com TODAS as GPUs reconhecidas, ordenadas
// por prioridade (a primeira e a primaria). Devolve a contagem (0 quando
// nao ha GPU PCI). `access == nullptr` (hospedeiro sem PCI bare-metal)
// significa "sem PCI": contagem 0 — o chamador decide o fallback GOP.
// `measure_bars == true` mede o tamanho de cada BAR de memoria (ver o
// aviso de seguranca no cabecalho: so durante a enumeracao do boot).
// A varredura respeita o bit multifuncao do header type (0x0C): funcao 0
// sem o bit encerra o dispositivo; com o bit, varre fn 1..7.
inline int enumerate(pci::ConfigAccess* access, GpuEntry* out, int cap,
                     bool measure_bars, int max_bus = 16) {
    if (!out || cap <= 0) return 0;
    int n = 0;
    if (access) {
        for (int bus = 0; bus < max_bus && n < cap; ++bus) {
            for (int dev = 0; dev < 32 && n < cap; ++dev) {
                for (int fn = 0; fn < 8; ++fn) {
                    const auto b = static_cast<uint8_t>(bus), dv = static_cast<uint8_t>(dev),
                               f = static_cast<uint8_t>(fn);
                    uint32_t id = access->read32(b, dv, f, 0);
                    if ((id & 0xFFFF) == 0xFFFF) { if (fn == 0) break; continue; }
                    pci::Device d{};
                    d.bus = b; d.dev = dv; d.fn = f;
                    d.vendor = static_cast<uint16_t>(id);
                    d.device = static_cast<uint16_t>(id >> 16);
                    uint32_t c = access->read32(b, dv, f, 0x08);
                    d.cls = static_cast<uint8_t>(c >> 24);
                    d.subcls = static_cast<uint8_t>(c >> 16);
                    d.progif = static_cast<uint8_t>(c >> 8);
                    Kind k = classify_device(d);
                    if (k != Kind::NONE && n < cap) {
                        GpuEntry& e = out[n];
                        e = GpuEntry{};
                        e.kind = k;
                        e.vendor = d.vendor; e.device = d.device;
                        e.bus = b; e.dev = dv; e.fn = f;
                        e.cls = d.cls; e.subcls = d.subcls; e.progif = d.progif;
                        pci::decode_bars(*access, d);
                        for (int i = 0; i < 6; ++i) {
                            e.bar[i] = d.bar[i];
                            e.bar_io[i] = d.bar_io[i];
                            if (measure_bars && !d.bar_io[i] && d.bar[i]) {
                                e.bar_size[i] = pci::mem_bar_size(*access, d, i);
                                if (e.bar_size[i] > e.largest_mem_bar)
                                    e.largest_mem_bar = e.bar_size[i];
                            }
                        }
                        e.vram_bytes = 0; // desconhecida — nunca inventar
                        e.accelerated = (k == Kind::VIRTIO_GPU);
                        e.intel_2d = (k == Kind::INTEL && is_broadwell_gpu(d.vendor, d.device) && intel_driver_ready());
                        fill_entry_name(e);
                        ++n;
                    }
                    if (fn == 0 && !((access->read32(b, dv, 0, 0x0C) >> 16) & 0x80)) break;
                }
            }
        }
    }
    // Ordenacao por prioridade, estavel (insercao: no maximo 8 entradas).
    for (int i = 1; i < n; ++i) {
        GpuEntry tmp = out[i];
        int j = i - 1;
        while (j >= 0 && priority(out[j].kind) > priority(tmp.kind)) {
            out[j + 1] = out[j];
            --j;
        }
        out[j + 1] = tmp;
    }
    return n;
}

// Primeira entrada por prioridade, ou nullptr quando a lista esta vazia.
inline const GpuEntry* primary(const GpuEntry* list, int count) {
    if (!list || count <= 0) return nullptr;
    return &list[0];
}

// ------------------------------------------------------------------ relatorio
// Uma linha por entrada, em pt-BR, para `sys` / `drivers`.
// Ex.: "GPU 00:02.0: VirtIO GPU (1af4:1050) — VirtIO GPU — aceleracao:
// 2D via virtio-gpu; maior BAR: 256 MiB (janela, nao e VRAM); VRAM:
// desconhecida".
inline void format_entry(const GpuEntry& e, bool has_gop_fb, char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    kstd::strcpy_safe(out, "GPU ", cap);
    append_hex(out, cap, e.bus, 2);
    kstd::strcat_safe(out, ":", cap);
    append_hex(out, cap, e.dev, 2);
    kstd::strcat_safe(out, ".", cap);
    append_hex(out, cap, e.fn, 1);
    kstd::strcat_safe(out, ": ", cap);
    kstd::strcat_safe(out, e.name, cap);
    kstd::strcat_safe(out, " — ", cap);
    kstd::strcat_safe(out, e.family, cap);
    kstd::strcat_safe(out, " — aceleracao: ", cap);
    kstd::strcat_safe(out, accel_name(accel_for(e, has_gop_fb)), cap);
    if (e.largest_mem_bar) {
        kstd::strcat_safe(out, "; maior BAR: ", cap);
        kstd::cat_u64(out, e.largest_mem_bar / (1024 * 1024), cap);
        kstd::strcat_safe(out, " MiB (janela, nao e VRAM)", cap);
    }
    kstd::strcat_safe(out, "; VRAM: desconhecida", cap);
    if (e.intel_2d)
        kstd::strcat_safe(out, " (2D por driver Intel: modeset + cursor HW; blit por CPU; sem 3D)", cap);
    else if (e.kind == Kind::INTEL || e.kind == Kind::AMD || e.kind == Kind::NVIDIA)
        kstd::strcat_safe(out, " (sem driver 3D nativo nesta versao — 2D por GOP)", cap);
}

// Todas as entradas, uma por linha; quando nao ha GPU PCI, uma linha de
// fallback GOP ou de ausencia. `has_gop_fb` = bi.fb.base_addr != 0.
inline void format_list(const GpuEntry* list, int count, bool has_gop_fb,
                        char* out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = 0;
    if (count <= 0 || !list) {
        if (has_gop_fb) {
            kstd::strcpy_safe(out, "GPU: GOP (framebuffer UEFI, sem GPU PCI) — aceleracao: 2D via GOP (CPU/SIMD); VRAM: desconhecida\n", cap);
        } else {
            kstd::strcpy_safe(out, "GPU: nenhuma GPU detectada (sem GPU PCI e sem framebuffer GOP)\n", cap);
        }
        return;
    }
    for (int i = 0; i < count; ++i) {
        char line[256] = "";
        format_entry(list[i], has_gop_fb, line, sizeof(line));
        kstd::strcat_safe(out, line, cap);
        kstd::strcat_safe(out, "\n", cap);
    }
}

} // namespace gpu
