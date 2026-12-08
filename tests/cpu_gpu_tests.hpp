#pragma once
// GiraOS Elite v2.1 — testes de CPU estendida (x86_64 Intel+AMD) e GPU.
//
// No estilo dos testes existentes (tests/kthread_tests.hpp, simd_tests.hpp):
// usa a macro CHECK e printf definidos pelo executor (host_sim.cpp ou o
// executor standalone tests/run_cpu_gpu_tests.cpp). Nao inventa valores
// fixos de CPU/GPU: a deteccao real e comparada com CPUID direto lido no
// proprio teste, e a matriz de geracoes e testada com entradas da tabela.
// A GPU real nao existe no hospedeiro (sem PCI bare-metal): esse caso e
// registrado como SKIP documentado e passa — nunca falha por ausencia de GPU.
// A deteccao de GPU e exercitada com um PCI falso (FakeAccess).
#include "../arch/cpu.hpp"
#include "../arch/gpu.hpp"

namespace cpu_gpu_t {

// PCI falso para os testes de GPU: ate 8 dispositivos programados.
struct FakeDev {
    uint8_t bus = 0, dev = 0, fn = 0;
    uint16_t vendor = 0xFFFF, device = 0;
    uint8_t cls = 0, subcls = 0, progif = 0;
};

struct FakeAccess : pci::ConfigAccess {
    FakeDev devs[8]{};
    int n = 0;
    void add(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t vendor, uint16_t device,
             uint8_t cls, uint8_t subcls = 0, uint8_t progif = 0) {
        if (n >= 8) return;
        devs[n++] = FakeDev{bus, dev, fn, vendor, device, cls, subcls, progif};
    }
    const FakeDev* find(uint8_t bus, uint8_t dev, uint8_t fn) const {
        for (int i = 0; i < n; ++i)
            if (devs[i].bus == bus && devs[i].dev == dev && devs[i].fn == fn) return &devs[i];
        return nullptr;
    }
    uint32_t read32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) override {
        const FakeDev* d = find(bus, dev, fn);
        if (!d) return 0xFFFFFFFF;
        if (off == 0) return static_cast<uint32_t>(d->vendor) | (static_cast<uint32_t>(d->device) << 16);
        if (off == 0x08)
            return (static_cast<uint32_t>(d->cls) << 24) | (static_cast<uint32_t>(d->subcls) << 16) |
                   (static_cast<uint32_t>(d->progif) << 8);
        if (off == 0x0C) return 0; // header type 0, nao multifuncao
        return 0;
    }
    void write32(uint8_t, uint8_t, uint8_t, uint16_t, uint32_t) override {}
};

inline pci::Device mkdev(uint16_t vendor, uint16_t device, uint8_t cls, uint8_t subcls = 0) {
    pci::Device d{};
    d.vendor = vendor; d.device = device; d.cls = cls; d.subcls = subcls;
    return d;
}

} // namespace cpu_gpu_t

void test_cpu_gpu() {
    using namespace cpu_gpu_t;
    printf("-- CPU estendida x86_64 (vendor/familia/brand/recursos) e GPU (PCI falso + SKIP no host)\n");

    // ---------------------------------------------------------- matriz de geracoes
    // Entradas da tabela (nao dependem do host); fora da tabela e "desconhecido".
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 15, 0), "Pentium 4 (NetBurst)"),
          "geracao: Intel familia 15 = Pentium 4 (NetBurst)");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x2A), "Sandy Bridge"),
          "geracao: Intel fam 6 modelo 0x2A = Sandy Bridge");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x3C), "Haswell"),
          "geracao: Intel fam 6 modelo 0x3C = Haswell");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x55), "Skylake"),
          "geracao: Intel fam 6 modelo 0x55 = Skylake");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x97), "Alder Lake"),
          "geracao: Intel fam 6 modelo 0x97 = Alder Lake");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xB7), "Alder Lake / Raptor Lake"),
          "geracao: Intel modelo 0xB7 e ambiguo (Alder Lake / Raptor Lake)");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0x8E), "Kaby Lake / Coffee Lake"),
          "geracao: Intel modelo 0x8E e ambiguo (Kaby Lake / Coffee Lake)");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xAA), "Meteor Lake"),
          "geracao: Intel fam 6 modelo 0xAA = Meteor Lake");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xC5), "Arrow Lake"),
          "geracao: Intel fam 6 modelo 0xC5 = Arrow Lake");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 15, 0), "Athlon 64 / Opteron (K8)"),
          "geracao: AMD familia 15 = Athlon 64 / Opteron (K8)");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 16, 0), "Phenom (K10)"),
          "geracao: AMD familia 16 = Phenom (K10)");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x02), "Bulldozer"),
          "geracao: AMD familia 21 modelo 0x02 = Bulldozer");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x12), "Piledriver"),
          "geracao: AMD familia 21 modelo 0x12 = Piledriver");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x30), "Steamroller"),
          "geracao: AMD familia 21 modelo 0x30 = Steamroller");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 21, 0x60), "Excavator"),
          "geracao: AMD familia 21 modelo 0x60 = Excavator");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 22, 0), "Jaguar / Puma"),
          "geracao: AMD familia 22 = Jaguar / Puma");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x01), "Zen"),
          "geracao: AMD familia 23 modelo 0x01 = Zen");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x18), "Zen+"),
          "geracao: AMD familia 23 modelo 0x18 = Zen+");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x31), "Zen 2"),
          "geracao: AMD familia 23 modelo 0x31 = Zen 2");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 23, 0x21), "Zen 3"),
          "geracao: AMD familia 23 modelo 0x21 = Zen 3");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x01), "Zen 3"),
          "geracao: AMD familia 25 modelo 0x01 = Zen 3");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x10), "Zen 4"),
          "geracao: AMD familia 25 modelo 0x10 = Zen 4");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x44), "Zen 3+"),
          "geracao: AMD familia 25 modelo 0x44 = Zen 3+");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 25, 0x61), "Zen 4"),
          "geracao: AMD familia 25 modelo 0x61 = Zen 4");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 26, 17), "Zen 5"),
          "geracao: AMD familia 26 modelo 17 = Zen 5");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 26, 0x30), "desconhecido"),
          "geracao: AMD familia 26 modelo 0x30 fora da tabela = desconhecido");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::INTEL, 6, 0xFF), "desconhecido"),
          "geracao: Intel modelo 0xFF fora da tabela = desconhecido");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::AMD, 99, 0), "desconhecido"),
          "geracao: AMD familia 99 fora da tabela = desconhecido");
    CHECK(kstd::streq(cpu::generation_name(cpu::Vendor::UNKNOWN, 6, 0x3C), "desconhecido"),
          "geracao: fabricante desconhecido = desconhecido");

#if defined(__x86_64__)
    // ---------------------------------------------------------- deteccao real no host
    cpu::detect(false); // hospedeiro: nunca tenta CR4/XSETBV (so ring 0)
    const cpu::Features& f = cpu::features();
    printf("  CPU do hospedeiro: %s | %s | %s\n", f.vendor_str, f.brand, f.summary);
    CHECK(f.vendor_str[0] != 0 && (f.vendor == cpu::Vendor::INTEL || f.vendor == cpu::Vendor::AMD ||
                                    f.vendor == cpu::Vendor::OTHER),
          "cpu: vendor string lida da folha 0 (GenuineIntel/AuthenticAMD/outro)");
    CHECK(f.stepping <= 15, "cpu: stepping em 0..15");
    CHECK(f.cache_line == 0 || (f.cache_line % 8 == 0 && f.cache_line <= 256),
          "cpu: linha de cache multipla de 8 e <= 256 bytes (0 = nao informada)");
    CHECK(kstd::strlen(f.brand) > 0, "cpu: brand string nao vazia (folhas 0x80000002-4)");
    CHECK(kstd::streq(cpu::generation_name(f), f.generation),
          "cpu: generation[] coerente com a matriz para familia/modelo detectados");
    CHECK(kstd::contains(f.summary, f.vendor_str) && kstd::contains(f.summary, f.generation),
          "cpu: resumo estendido inclui fabricante e geracao");
    CHECK(!f.avx512f, "cpu: AVX512F usavel sempre desativado (estado ZMM nao salvo pelo kernel)");
    if (f.avx2) CHECK(f.avx, "cpu: AVX2 implica AVX");
    if (f.sse42) CHECK(f.sse41, "cpu: SSE4.2 implica SSE4.1");

    // Invariantes contra CPUID direto (mesma maquina, lido aqui no teste).
    {
        uint32_t a, b, c, d;
        cpu::cpuid(1, 0, a, b, c, d);
        uint32_t bf = (a >> 8) & 0xF, bm = (a >> 4) & 0xF, ef = (a >> 20) & 0xFF, em = (a >> 16) & 0xF;
        uint32_t fam = bf == 0xF ? bf + ef : bf;
        // v2.1 (fusao M1): o modelo estendido vale quando a familia BASE e
        // 6 ou 0xF (manuais Intel/AMD) — nao a efetiva. Com a regra antiga
        // (efetiva), um Zen 3 (base 0xF, efetiva 25, modelo 0x21) era lido
        // como 0x01; neste hospedeiro (EPYC 9D25) o modelo correto e 17.
        uint32_t mod = (bf == 6 || bf == 0xF) ? ((em << 4) | bm) : bm;
        CHECK(f.family == fam && f.model == mod && f.stepping == (a & 0xF),
              "cpu: familia/modelo/stepping iguais ao CPUID direto (folha 1)");
        CHECK(f.sse2 == ((d & (1u << 26)) != 0) && f.sse3 == ((c & 1u) != 0) &&
              f.ssse3 == ((c & (1u << 9)) != 0) && f.sse41 == ((c & (1u << 19)) != 0) &&
              f.sse42 == ((c & (1u << 20)) != 0) && f.popcnt == ((c & (1u << 23)) != 0) &&
              f.aes == ((c & (1u << 25)) != 0) && f.pclmul == ((c & (1u << 1)) != 0) &&
              f.rdrand == ((c & (1u << 30)) != 0) && f.fma == ((c & (1u << 12)) != 0) &&
              f.movbe == ((c & (1u << 22)) != 0) && f.x2apic == ((c & (1u << 21)) != 0),
              "cpu: flags da folha 1 iguais ao CPUID direto");
        CHECK(f.apic == ((d & (1u << 9)) != 0) && f.mtrr == ((d & (1u << 12)) != 0) &&
              f.pat == ((d & (1u << 16)) != 0) && f.pse36 == ((d & (1u << 17)) != 0) &&
              f.htt == ((d & (1u << 28)) != 0),
              "cpu: APIC/MTRR/PAT/PSE36/HTT iguais ao CPUID direto");
        bool osxsave = (c & (1u << 27)) != 0;
        if (f.max_leaf >= 7) {
            cpu::cpuid(7, 0, a, b, c, d);
            CHECK(f.bmi1 == ((b & (1u << 3)) != 0) && f.bmi2 == ((b & (1u << 8)) != 0) &&
                  f.erms == ((b & (1u << 9)) != 0) && f.rdseed == ((b & (1u << 18)) != 0) &&
                  f.sha == ((b & (1u << 29)) != 0) && f.smep == ((b & (1u << 7)) != 0) &&
                  f.adx == ((b & (1u << 19)) != 0) && f.smap == ((b & (1u << 20)) != 0) &&
                  f.fsrm == ((d & (1u << 4)) != 0),
                  "cpu: flags da folha 7 iguais ao CPUID direto");
            CHECK(f.avx2 == (f.avx && ((b & (1u << 5)) != 0)),
                  "cpu: AVX2 = AVX ativo e bit da folha 7");
            if (osxsave) {
                uint32_t lo = 0, hi = 0;
                asm volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
                bool expect_hw = ((b & (1u << 16)) != 0) && ((lo & 0xE6u) == 0xE6u);
                CHECK(f.avx512f_hw == expect_hw,
                      "cpu: AVX512F-HW = bit da folha 7 e XCR0 com opmask/ZMM (bits 5,6,7)");
            }
        }
        if (f.max_ext_leaf >= 0x80000001) {
            cpu::cpuid(0x80000001, 0, a, b, c, d);
            CHECK(f.lzcnt == ((c & (1u << 5)) != 0) && f.sse4a == ((c & (1u << 6)) != 0) &&
                  f.prefetchw == ((c & (1u << 8)) != 0) && f.xop == ((c & (1u << 11)) != 0) &&
                  f.fma4 == ((c & (1u << 16)) != 0) && f.tbm == ((c & (1u << 21)) != 0) &&
                  f.topoext == ((c & (1u << 22)) != 0) && f.nx == ((d & (1u << 20)) != 0) &&
                  f.page1gb == ((d & (1u << 26)) != 0),
                  "cpu: flags da folha 0x80000001 iguais ao CPUID direto");
        }
        if (f.max_ext_leaf >= 0x80000007) {
            cpu::cpuid(0x80000007, 0, a, b, c, d);
            CHECK(f.tsc_invariant == ((d & (1u << 8)) != 0),
                  "cpu: TSC invariante igual ao CPUID direto (folha 0x80000007)");
        }
        if (f.max_leaf >= 0xD) {
            cpu::cpuid(0xD, 1, a, b, c, d);
            CHECK(f.xsaveopt == ((a & 1u) != 0), "cpu: XSAVEOPT igual ao CPUID direto (folha 0xD)");
        }
    }
#endif

    // ---------------------------------------------------------- GPU: classificacao direta
    CHECK(gpu::classify_device(mkdev(0x1AF4, 0x1050, 0x03)) == gpu::Kind::VIRTIO_GPU,
          "gpu: 1AF4:1050 = virtio-gpu");
    CHECK(gpu::classify_device(mkdev(0x1AF4, 0x1041, 0x03)) == gpu::Kind::VIRTIO_GPU,
          "gpu: 1AF4:1041 = virtio-gpu (transicional)");
    CHECK(gpu::classify_device(mkdev(0x8086, 0x1234, 0x03)) == gpu::Kind::INTEL,
          "gpu: 8086 classe 0x03 = Intel");
    CHECK(gpu::classify_device(mkdev(0x1002, 0x1234, 0x03)) == gpu::Kind::AMD,
          "gpu: 1002 classe 0x03 = AMD");
    CHECK(gpu::classify_device(mkdev(0x10DE, 0x1234, 0x03)) == gpu::Kind::NVIDIA,
          "gpu: 10DE classe 0x03 = NVIDIA");
    CHECK(gpu::classify_device(mkdev(0x1234, 0x1111, 0x03)) == gpu::Kind::BOCHS_VGA,
          "gpu: 1234:1111 = Bochs/QEMU VGA");
    CHECK(gpu::classify_device(mkdev(0x15AD, 0x0405, 0x03)) == gpu::Kind::VMWARE,
          "gpu: 15AD:0405 = VMware SVGA");
    CHECK(gpu::classify_device(mkdev(0x8086, 0x100E, 0x02)) == gpu::Kind::NONE,
          "gpu: Intel Ethernet (classe 0x02) nao e GPU");
    CHECK(gpu::classify_device(mkdev(0x9999, 0x0001, 0x03)) == gpu::Kind::OTHER_VGA,
          "gpu: VGA de fabricante desconhecido classificada como OTHER_VGA (GOP)");

    // ---------------------------------------------------------- GPU: prioridade no PCI falso
    {
        FakeAccess fa;
        fa.add(0, 3, 0, 0x8086, 0x1234, 0x03); // Intel VGA (bus menor)
        fa.add(0, 2, 0, 0x1AF4, 0x1050, 0x03); // virtio-gpu
        CHECK(gpu::detect(&fa, true), "gpu: PCI falso com GPUs retorna true");
        CHECK(gpu::info().kind == gpu::Kind::VIRTIO_GPU,
              "gpu: virtio-gpu vence Intel na prioridade");
        CHECK(gpu::has_accel() && gpu::accel_mode() == gpu::Accel::VIRTIO_2D,
              "gpu: virtio-gpu tem aceleracao 2D declarada");
        CHECK(gpu::info().vram_bytes == 0, "gpu: VRAM desconhecida (0), nunca inventada");
        char rep[256];
        gpu::format_gpu(rep, sizeof(rep));
        printf("  %s\n", rep);
        CHECK(kstd::contains(rep, "VirtIO GPU") && kstd::contains(rep, "1af4:1050") &&
              kstd::contains(rep, "virtio-gpu"),
              "gpu: relatorio pt-BR da virtio-gpu com IDs e modo de aceleracao");
    }
    {
        FakeAccess fa;
        fa.add(0, 2, 0, 0x8086, 0x1234, 0x03); // so Intel
        CHECK(gpu::detect(&fa, true), "gpu: PCI falso so com Intel retorna true");
        CHECK(gpu::info().kind == gpu::Kind::INTEL, "gpu: Intel detectada");
        CHECK(!gpu::has_accel(), "gpu: Intel sem driver 3D nativo => has_accel() == false");
        CHECK(gpu::accel_mode() == gpu::Accel::GOP_2D, "gpu: Intel com GOP => 2D por GOP");
        char rep[256];
        gpu::format_gpu(rep, sizeof(rep));
        CHECK(kstd::contains(rep, "sem driver 3D nativo"), "gpu: relatorio Intel declara falta de driver 3D");
        CHECK(gpu::detect(&fa, false), "gpu: segunda deteccao com o mesmo PCI");
        CHECK(gpu::accel_mode() == gpu::Accel::CPU_ONLY,
              "gpu: Intel sem GOP => somente CPU (buffer sombra)");
    }
    {
        // [GPU-HD5500] Broadwell 8086:1616: sem driver ligado continua GOP_2D;
        // com o driver ligado (flag do boot) vira INTEL_2D com has_accel().
        FakeAccess fa;
        fa.add(0, 2, 0, 0x8086, 0x1616, 0x03); // HD Graphics 5500 do 5558
        gpu::set_intel_driver_ready(false);
        CHECK(gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::INTEL,
              "gpu: HD 5500 (8086:1616) detectada como Intel");
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "gpu: HD 5500 sem driver ligado => GOP_2D (has_accel false)");
        gpu::set_intel_driver_ready(true);
        CHECK(gpu::has_accel() && gpu::accel_mode() == gpu::Accel::INTEL_2D,
              "gpu: HD 5500 com driver ligado => INTEL_2D (has_accel true, so 2D)");
        char rep[256];
        gpu::format_gpu(rep, sizeof(rep));
        CHECK(kstd::contains(rep, "2D por driver Intel") && kstd::contains(rep, "sem 3D"),
              "gpu: relatorio HD 5500 ligada diz 2D por driver, sem 3D");
        gpu::set_intel_driver_ready(false);
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "gpu: HD 5500 com driver desligado volta a GOP_2D");
    }
    {
        FakeAccess fa;
        fa.add(0, 2, 0, 0x10DE, 0x1234, 0x03); // so NVIDIA
        CHECK(gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::NVIDIA,
              "gpu: NVIDIA detectada");
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "gpu: NVIDIA sem driver 3D nativo => GOP 2D");
    }
    {
        FakeAccess fa;
        fa.add(0, 2, 0, 0x1002, 0x1234, 0x03); // so AMD
        CHECK(gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::AMD,
              "gpu: AMD detectada");
        CHECK(!gpu::has_accel(), "gpu: AMD sem driver 3D nativo => has_accel() == false");
    }
    {
        FakeAccess fa;
        fa.add(0, 2, 0, 0x1234, 0x1111, 0x03); // Bochs
        fa.add(0, 3, 0, 0x15AD, 0x0405, 0x03); // VMware
        CHECK(gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::BOCHS_VGA,
              "gpu: Bochs vence VMware na prioridade");
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "gpu: Bochs => 2D por GOP");
    }
    {
        FakeAccess fa;
        fa.add(0, 2, 0, 0x15AD, 0x0405, 0x03); // so VMware
        CHECK(gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::VMWARE,
              "gpu: VMware SVGA detectada");
    }
    {
        FakeAccess fa; // PCI vazio
        CHECK(!gpu::detect(&fa, true) && gpu::info().kind == gpu::Kind::GOP_FALLBACK,
              "gpu: PCI vazio com GOP => GOP_FALLBACK");
        CHECK(!gpu::has_accel() && gpu::accel_mode() == gpu::Accel::GOP_2D,
              "gpu: GOP_FALLBACK => 2D por GOP");
        CHECK(!gpu::detect(&fa, false) && gpu::info().kind == gpu::Kind::NONE,
              "gpu: PCI vazio sem GOP => NONE");
        CHECK(gpu::accel_mode() == gpu::Accel::NONE, "gpu: NONE => aceleracao nenhuma");
        char rep[256];
        gpu::format_gpu(rep, sizeof(rep));
        CHECK(kstd::contains(rep, "nenhuma"), "gpu: relatorio NONE em pt-BR");
    }

    // ---------------------------------------------------------- host sem PCI bare-metal: SKIP
    // O simulador hospedeiro nao tem acesso ao PCI fisico; a ausencia de GPU
    // aqui nao e falha — e o caso documentado. A deteccao real de GPU so e
    // validada em bare metal / QEMU (ver INTEGRACAO.md).
    {
        CHECK(!gpu::detect(nullptr, false) && gpu::info().kind == gpu::Kind::NONE,
              "gpu: sem acesso PCI no hospedeiro => NONE (SKIP documentado, nao falha)");
        printf("  [SKIP] deteccao de GPU em hardware real: hospedeiro sem PCI bare-metal; "
               "validar em QEMU/bare metal (ver INTEGRACAO.md)\n");
    }
}
