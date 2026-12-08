#pragma once
// [INTEGRACAO-M1 2026-12-06] Arquivo fundido/entregue em work/integrate-m1/ (ver DECISOES.md). Base: src-v2.1/ + modulo correspondente em work/modules/. Nao editar a origem aqui.
// Testes do modulo GPU (GiraOS Elite v2.1) — hospedeiro, estilo host_sim.
//   g++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined
//       tests/run_gpu_tests.cpp -o /tmp/gpu_tests && /tmp/gpu_tests
// O executor (run_gpu_tests.cpp) define CHECK/printf antes de incluir
// este arquivo. Nada aqui toca em hardware real: o PCI e falso
// (FakeAccess) e o virtio-gpu e falso (FakeTransport).
#include "../arch/gpu.hpp"
#include "../arch/virtio_gpu.hpp"
#include "../arch/native_skel.hpp"
#include "../ui/compositor_accel.hpp"

namespace {

// ------------------------------------------------------------------ PCI falso
struct FakeDev {
    uint8_t bus = 0, dev = 0, fn = 0;
    uint16_t vendor = 0, device = 0;
    uint8_t cls = 0, subcls = 0, progif = 0;
    uint8_t header_type = 0; // 0x00 ou 0x80 (multifuncao)
    uint32_t bar_lo[6] = {};
    uint32_t bar_hi[6] = {};
    uint32_t bar_mask_lo[6] = {};
    uint32_t bar_mask_hi[6] = {};
    bool bar_is64[6] = {};
    uint16_t cmd = 0;
};

struct FakeAccess : pci::ConfigAccess {
    static constexpr int MAX = 16;
    FakeDev devs[MAX]{};
    int count = 0;
    // Valores correntes dos BARs (mudam durante a medicao de tamanho).
    uint32_t cur_lo[MAX][6]{};
    uint32_t cur_hi[MAX][6]{};

    void add(const FakeDev& d) {
        if (count >= MAX) return;
        devs[count] = d;
        for (int i = 0; i < 6; ++i) {
            cur_lo[count][i] = d.bar_lo[i];
            cur_hi[count][i] = d.bar_hi[i];
        }
        ++count;
    }
    const FakeDev* find(uint8_t b, uint8_t dv, uint8_t f, int* idx) const {
        for (int i = 0; i < count; ++i)
            if (devs[i].bus == b && devs[i].dev == dv && devs[i].fn == f) {
                if (idx) *idx = i;
                return &devs[i];
            }
        return nullptr;
    }
    uint32_t read32(uint8_t b, uint8_t dv, uint8_t f, uint16_t off) override {
        int idx = -1;
        const FakeDev* d = find(b, dv, f, &idx);
        if (!d) return 0xFFFFFFFF;
        if (off == 0) return static_cast<uint32_t>(d->vendor) | (static_cast<uint32_t>(d->device) << 16);
        if (off == 0x04) return d->cmd;
        if (off == 0x08)
            return (static_cast<uint32_t>(d->progif) << 8) |
                   (static_cast<uint32_t>(d->subcls) << 16) |
                   (static_cast<uint32_t>(d->cls) << 24);
        if (off == 0x0C) return static_cast<uint32_t>(d->header_type) << 16;
        if (off >= 0x10 && off < 0x28) {
            int i = (off - 0x10) / 4;
            if ((off & 3) != 0 || i < 0 || i > 5) return 0;
            // Dword alto de um BAR de 64 bits: o indice i-1 e 64 bits.
            if (i > 0 && d->bar_is64[i - 1]) return cur_hi[idx][i - 1];
            return cur_lo[idx][i];
        }
        return 0;
    }
    void write32(uint8_t b, uint8_t dv, uint8_t f, uint16_t off, uint32_t v) override {
        int idx = -1;
        FakeDev* d = const_cast<FakeDev*>(find(b, dv, f, &idx));
        if (!d) return;
        if (off == 0x04) { d->cmd = static_cast<uint16_t>(v); return; }
        if (off >= 0x10 && off < 0x28) {
            int i = (off - 0x10) / 4;
            if ((off & 3) != 0 || i < 0 || i > 5) return;
            if (i > 0 && d->bar_is64[i - 1]) {
                cur_hi[idx][i - 1] = (v == 0xFFFFFFFFu) ? d->bar_mask_hi[i - 1] : v;
                return;
            }
            cur_lo[idx][i] = (v == 0xFFFFFFFFu) ? d->bar_mask_lo[i] : v;
        }
    }
};

inline FakeDev mkdev(uint8_t bus, uint8_t dev, uint16_t vendor, uint16_t device, uint8_t cls) {
    FakeDev d{};
    d.bus = bus; d.dev = dev; d.fn = 0;
    d.vendor = vendor; d.device = device;
    d.cls = cls; d.subcls = 0; d.progif = 0;
    return d;
}

// ------------------------------------------------------------------ virtio falso
struct FakeTransport : virtio_gpu::Transport {
    uint32_t last_type = 0;
    uint64_t last_fence = 0;
    uint32_t last_len = 0;
    uint32_t calls = 0;
    uint32_t last_create_format = 0, last_create_w = 0, last_create_h = 0;
    uint32_t last_attach_entries = 0;
    uint64_t last_attach_addr0 = 0;
    uint32_t last_scanout_id = 0;
    virtio_gpu::Rect last_rect{};
    uint32_t force_resp_type = 0; // 0 = normal; senao, devolve este tipo
    bool no_response = false;
    uint64_t fences[64]{};
    int fence_count = 0;

    bool submit(const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) override {
        ++calls;
        last_len = cmd_len;
        const auto* hdr = reinterpret_cast<const virtio_gpu::CtrlHdr*>(cmd);
        last_type = hdr->type;
        last_fence = hdr->fence_id;
        if (fence_count < 64) fences[fence_count++] = hdr->fence_id;
        if (no_response) return false;
        if (last_type == virtio_gpu::CMD_RESOURCE_CREATE_2D && cmd_len >= 40) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(
                reinterpret_cast<const uint8_t*>(cmd) + 24);
            last_create_format = w[1];
            last_create_w = w[2];
            last_create_h = w[3];
        }
        if (last_type == virtio_gpu::CMD_RESOURCE_ATTACH_BACKING && cmd_len >= 32) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(
                reinterpret_cast<const uint8_t*>(cmd) + 24);
            last_attach_entries = w[1];
            const uint64_t* a = reinterpret_cast<const uint64_t*>(
                reinterpret_cast<const uint8_t*>(cmd) + 32);
            last_attach_addr0 = a[0];
        }
        if (last_type == virtio_gpu::CMD_SET_SCANOUT && cmd_len >= 48) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(
                reinterpret_cast<const uint8_t*>(cmd) + 24);
            last_rect = virtio_gpu::Rect{w[0], w[1], w[2], w[3]};
            last_scanout_id = w[4];
        }
        if (last_type == virtio_gpu::CMD_TRANSFER_TO_HOST_2D && cmd_len >= 56) {
            const uint32_t* w = reinterpret_cast<const uint32_t*>(
                reinterpret_cast<const uint8_t*>(cmd) + 24);
            last_rect = virtio_gpu::Rect{w[0], w[1], w[2], w[3]};
        }
        if (force_resp_type) {
            auto* h = reinterpret_cast<virtio_gpu::CtrlHdr*>(resp);
            h->type = force_resp_type;
            return true;
        }
        if (last_type == virtio_gpu::CMD_GET_DISPLAY_INFO) {
            auto* r = reinterpret_cast<virtio_gpu::RespDisplayInfo*>(resp);
            *r = virtio_gpu::RespDisplayInfo{};
            r->hdr.type = virtio_gpu::RESP_OK_DISPLAY_INFO;
            r->modes[0].enabled = 1;
            r->modes[0].rect = virtio_gpu::Rect{0, 0, 1024, 768};
            (void)resp_len;
            return true;
        }
        auto* h = reinterpret_cast<virtio_gpu::CtrlHdr*>(resp);
        h->type = virtio_gpu::RESP_OK_NODATA;
        return true;
    }
};

// ------------------------------------------------------------------ utilitarios
inline uint32_t lcg(uint32_t& s) {
    s = s * 1664525u + 1013904223u;
    return s >> 8;
}

} // namespace

inline void test_gpu() {
    // ---------------------------------------------------------- enumeracao
    {
        FakeAccess fa;
        FakeDev v = mkdev(0, 2, 0x1AF4, 0x1050, 0x03);
        v.bar_lo[0] = 0xF0000000; v.bar_mask_lo[0] = 0xF0000000; // janela 256 MiB
        fa.add(v);
        FakeDev intel = mkdev(0, 3, 0x8086, 0x9A49, 0x03);
        intel.bar_lo[0] = 0xE0000000; intel.bar_mask_lo[0] = 0xFF000000; // 16 MiB
        intel.bar_lo[2] = 0xE0000004; intel.bar_is64[2] = true;          // BAR2 de 64 bits, base 0xE0000000
        intel.bar_hi[2] = 0; intel.bar_mask_lo[2] = 0xFFF00000; intel.bar_mask_hi[2] = 0xFFFFFFFF; // 1 MiB
        fa.add(intel);
        FakeDev nv = mkdev(1, 0, 0x10DE, 0x2484, 0x03);
        fa.add(nv);
        FakeDev bochs = mkdev(0, 1, 0x1234, 0x1111, 0x03);
        fa.add(bochs);
        gpu::GpuEntry list[gpu::MAX_GPUS]{};
        int n = gpu::enumerate(&fa, list, gpu::MAX_GPUS, true, 2);
        CHECK(n == 4, "enumeracao encontra 4 GPUs");
        CHECK(list[0].kind == gpu::Kind::VIRTIO_GPU, "virtio-gpu e a primaria");
        CHECK(list[1].kind == gpu::Kind::INTEL, "Intel em segundo (prioridade 1, ordem estavel)");
        CHECK(list[2].kind == gpu::Kind::NVIDIA, "NVIDIA em terceiro");
        CHECK(list[3].kind == gpu::Kind::BOCHS_VGA, "Bochs por ultimo");
        CHECK(list[0].largest_mem_bar == 256u * 1024 * 1024, "BAR da virtio-gpu medido: 256 MiB");
        CHECK(list[1].largest_mem_bar == 16u * 1024 * 1024, "maior BAR da Intel: 16 MiB (BAR0, nao o de 1 MiB)");
        CHECK(list[1].bar_size[2] == 1024u * 1024, "BAR2 de 64 bits da Intel medido: 1 MiB");
        CHECK(list[0].vram_bytes == 0, "VRAM continua desconhecida (0), mesmo com BAR medido");
        CHECK(gpu::primary(list, n) == &list[0], "primary() devolve a virtio-gpu");
        char fam[64] = "";
        CHECK(gpu::family_name(0x8086, 0x9A49, fam, sizeof(fam)) &&
                  kstd::streq(fam, "Iris Xe (Tiger Lake, Gen12)"),
              "familia Intel 9A49 = Iris Xe Gen12");
        CHECK(gpu::family_name(0x8086, 0x1616, fam, sizeof(fam)) &&
                  kstd::contains(fam, "HD Graphics 5500"),
              "familia Intel 1616 = HD Graphics 5500 (Broadwell, driver nativo)");
        CHECK(gpu::family_name(0x10DE, 0x2484, fam, sizeof(fam)) &&
                  kstd::streq(fam, "GeForce RTX 3070 (Ampere)"),
              "familia NVIDIA 2484 = RTX 3070");
        CHECK(!gpu::family_name(0x8086, 0xFFFF, fam, sizeof(fam)),
              "ID fora da tabela nao e mapeado");
        CHECK(kstd::streq(list[2].family, "GeForce RTX 3070 (Ampere)"),
              "entrada NVIDIA carrega a familia");
        char line[256] = "";
        gpu::format_entry(list[0], true, line, sizeof(line));
        CHECK(kstd::contains(line, "1af4:1050"), "relatorio traz o ID PCI");
        CHECK(kstd::contains(line, "nao e VRAM"), "relatorio diz que BAR nao e VRAM");
        CHECK(kstd::contains(line, "VRAM: desconhecida"), "relatorio diz VRAM desconhecida");
        // Sem medir BARs: tamanhos ficam 0.
        gpu::GpuEntry list2[gpu::MAX_GPUS]{};
        int n2 = gpu::enumerate(&fa, list2, gpu::MAX_GPUS, false, 2);
        CHECK(n2 == 4 && list2[0].largest_mem_bar == 0, "sem measure_bars, BARs nao sao medidos");
    }
    // ---------------------------------------------------------- classificacao
    {
        pci::Device d{};
        d.cls = 0x03;
        d.vendor = 0x1AF4; d.device = 0x1041;
        CHECK(gpu::classify_device(d) == gpu::Kind::VIRTIO_GPU,
              "virtio-gpu transicional 1041 com classe 0x03");
        d.cls = 0x02; // mesma ID, classe de rede: nao e GPU
        CHECK(gpu::classify_device(d) == gpu::Kind::NONE,
              "1AF4:1041 com classe de rede nao e classificado como GPU");
        d.cls = 0x03; d.vendor = 0x1013; d.device = 0x00B8;
        CHECK(gpu::classify_device(d) == gpu::Kind::CIRRUS, "Cirrus VGA");
        d.vendor = 0x80EE; d.device = 0xBEEF;
        CHECK(gpu::classify_device(d) == gpu::Kind::VIRTUALBOX, "VirtualBox VGA");
        d.vendor = 0x5333; d.device = 0x8A01; // S3 Trio, fora da tabela
        // [FUSAO-M1] A v2.1 integrada classifica VGA desconhecida como NONE
        // (tests/cpu_gpu_tests.hpp); OTHER_VGA existe como Kind, mas
        // classify_device() nunca o devolve. Ver DECISOES.md.
        CHECK(gpu::classify_device(d) == gpu::Kind::OTHER_VGA, "VGA de outro fornecedor (sem entrada) = OTHER_VGA");
        d.vendor = 0x10DE; d.device = 0x2484; d.subcls = 0x02; // 3D controller
        CHECK(gpu::classify_device(d) == gpu::Kind::NVIDIA,
              "controlador 3D (subclasse 0x02) tambem e NVIDIA");
        d.cls = 0x01; // armazenamento: nao e GPU
        CHECK(gpu::classify_device(d) == gpu::Kind::NONE, "classe 0x01 nao e GPU");
    }
    // ---------------------------------------------------------- sem GPU
    {
        FakeAccess fa;
        gpu::GpuEntry list[gpu::MAX_GPUS]{};
        CHECK(gpu::enumerate(&fa, list, gpu::MAX_GPUS, true, 2) == 0,
              "sem dispositivos, enumeracao devolve 0");
        CHECK(gpu::enumerate(nullptr, list, gpu::MAX_GPUS, true, 2) == 0,
              "sem acesso PCI, enumeracao devolve 0");
        CHECK(gpu::primary(list, 0) == nullptr, "primary() vazio e nullptr");
        char out[512] = "";
        gpu::format_list(nullptr, 0, true, out, sizeof(out));
        CHECK(kstd::contains(out, "GOP"), "sem GPU e com GOP: fallback GOP");
        gpu::format_list(nullptr, 0, false, out, sizeof(out));
        CHECK(kstd::contains(out, "nenhuma GPU detectada"),
              "sem GPU e sem GOP: ausencia declarada");
    }
    // ---------------------------------------------------------- virtio-gpu
    {
        FakeTransport ft;
        virtio_gpu::VirtioGpu g;
        CHECK(!g.ready(), "virtio-gpu comeca nao pronto");
        CHECK(g.init(&ft), "GET_DISPLAY_INFO ok");
        CHECK(g.ready() && g.scanout_count() == 1, "um scanout detectado");
        CHECK(g.width() == 1024 && g.height() == 768, "scanout 1024x768");
        CHECK(ft.last_type == virtio_gpu::CMD_GET_DISPLAY_INFO, "primeiro comando e GET_DISPLAY_INFO");
        CHECK(g.create_2d(1, 1024, 768), "RESOURCE_CREATE_2D ok");
        CHECK(ft.last_type == virtio_gpu::CMD_RESOURCE_CREATE_2D, "comando create 2D");
        CHECK(ft.last_create_format == virtio_gpu::FORMAT_B8G8R8A8_UNORM,
              "formato padrao e B8G8R8A8 (backbuffer 0xFFRRGGBB)");
        CHECK(ft.last_create_w == 1024 && ft.last_create_h == 768, "create 2D com 1024x768");
        CHECK(g.resource_id() == 1, "resource_id guardado");
        const uint64_t pages[2] = {0x100000, 0x101000};
        CHECK(g.attach_backing(1, pages, 2), "RESOURCE_ATTACH_BACKING ok");
        CHECK(ft.last_attach_entries == 2 && ft.last_attach_addr0 == 0x100000,
              "attach backing com 2 paginas, primeira 0x100000");
        CHECK(g.set_scanout(0, 1, virtio_gpu::Rect{0, 0, 1024, 768}), "SET_SCANOUT ok");
        CHECK(ft.last_scanout_id == 0, "scanout 0");
        uint32_t before = ft.calls;
        CHECK(g.transfer_and_flush(1, virtio_gpu::Rect{10, 20, 100, 50}), "transfer+flush de retangulo");
        CHECK(ft.calls == before + 2, "transfer+flush sao 2 comandos");
        CHECK(ft.last_type == virtio_gpu::CMD_RESOURCE_FLUSH, "ultimo comando e FLUSH");
        CHECK(ft.last_rect.x == 10 && ft.last_rect.y == 20 && ft.last_rect.width == 100 &&
                  ft.last_rect.height == 50,
              "flush leva o mesmo retangulo do transfer");
        // Retangulo vazio e fora da tela nao geram comandos.
        before = ft.calls;
        CHECK(g.transfer_and_flush(1, virtio_gpu::Rect{0, 0, 0, 50}), "retangulo vazio nao e erro");
        CHECK(g.transfer_and_flush(1, virtio_gpu::Rect{2000, 2000, 10, 10}), "retangulo fora da tela nao e erro");
        CHECK(ft.calls == before, "retangulos invalidos nao geram comandos");
        // present_rects com 2 retangulos = 4 comandos; present_full = 2.
        const virtio_gpu::Rect rects[2] = {{0, 0, 64, 64}, {100, 100, 32, 32}};
        before = ft.calls;
        CHECK(g.present_rects(1, rects, 2), "present_rects ok");
        CHECK(ft.calls == before + 4, "present_rects: 2 retangulos = 4 comandos");
        before = ft.calls;
        CHECK(g.present_full(1), "present_full ok");
        CHECK(ft.calls == before + 2, "present_full: 2 comandos (transfer+flush)");
        // Fences estritamente crescentes em todos os comandos.
        bool mono = true;
        for (int i = 1; i < ft.fence_count; ++i)
            if (ft.fences[i] <= ft.fences[i - 1]) mono = false;
        CHECK(mono && ft.fence_count > 0, "fences estritamente crescentes");
        CHECK(g.last_fence() == ft.fences[ft.fence_count - 1], "last_fence acompanha o ultimo comando");
        CHECK(g.destroy(1), "destroy (detach+unref) ok");
        CHECK(g.resource_id() == 0, "resource_id limpo apos destroy");
        // Caminho de erro: dispositivo recusa com 0x1203.
        FakeTransport ferr;
        virtio_gpu::VirtioGpu ge;
        CHECK(ge.init(&ferr), "init ok antes do erro forcado");
        ferr.force_resp_type = virtio_gpu::RESP_ERR_INVALID_RESOURCE_ID;
        CHECK(!ge.create_2d(2, 64, 64), "resposta de erro nao e tratada como sucesso");
        CHECK(ge.last_error()[0] != 0, "last_error preenchido na recusa");
        // Sem resposta: tambem falha.
        FakeTransport fnr;
        virtio_gpu::VirtioGpu gn;
        CHECK(gn.init(&fnr), "init ok antes da falta de resposta");
        fnr.no_response = true;
        CHECK(!gn.create_2d(2, 64, 64), "sem resposta nao e tratado como sucesso");
        // Sem transporte: init falha.
        virtio_gpu::VirtioGpu gt;
        CHECK(!gt.init(nullptr), "init sem transporte falha");
        // QueueTransport: liga QueueOps ao Transport.
        bool q_called = false;
        auto qsubmit = [](void* ctx, const void*, uint32_t, void* resp, uint32_t) -> bool {
            *reinterpret_cast<bool*>(ctx) = true;
            auto* h = reinterpret_cast<virtio_gpu::CtrlHdr*>(resp);
            h->type = virtio_gpu::RESP_OK_NODATA;
            return true;
        };
        virtio_gpu::QueueOps ops{qsubmit, &q_called};
        virtio_gpu::QueueTransport qt(ops);
        virtio_gpu::CtrlHdr cmd{}, resp{};
        cmd.type = virtio_gpu::CMD_RESOURCE_UNREF;
        CHECK(qt.submit(&cmd, sizeof(cmd), &resp, sizeof(resp)) && q_called,
              "QueueTransport repassa para QueueOps");
        CHECK(resp.type == virtio_gpu::RESP_OK_NODATA, "resposta passa pelo QueueTransport");
    }
    // ---------------------------------------------------------- compositor
    {
        accel::CacheParams p32{}; // padrao: L1d 32 KiB, linha 64 B
        accel::Tile t = accel::tile_for_cache(p32);
        CHECK(t.w == 64 && t.h == 32, "L1d 32 KiB -> ladrilho 64x32");
        accel::CacheParams p48{48 * 1024, 0, 0, 64};
        t = accel::tile_for_cache(p48);
        CHECK(t.w == 64 && t.h == 48, "L1d 48 KiB -> ladrilho 64x48");
        accel::CacheParams p0{0, 0, 0, 0};
        t = accel::tile_for_cache(p0);
        CHECK(t.w == 64 && t.h == 32, "sem topologia, usa o padrao 64x32");
        accel::CacheParams p16{16 * 1024, 0, 0, 64};
        t = accel::tile_for_cache(p16);
        CHECK(t.h == 16, "L1d 16 KiB -> ladrilho menor (64x16)");
        CHECK(accel::prefetch_lines(p32) == 4, "prefetch: 4 linhas a frente");

        // present_tiles bit a bit identico a present_reference.
        const int32_t W = 320, H = 200;
        const int32_t PITCH = 336; // stride maior que a largura
        static uint32_t src[320 * 200], dst_a[336 * 200], dst_b[336 * 200];
        static uint32_t shd_a[320 * 200], shd_b[320 * 200];
        uint32_t seed = 0x12345678;
        for (int i = 0; i < W * H; ++i) src[i] = 0xFF000000u | lcg(seed);
        for (int i = 0; i < PITCH * H; ++i) { dst_a[i] = 0xDEADBEEFu; dst_b[i] = 0xDEADBEEFu; }
        for (int i = 0; i < W * H; ++i) { shd_a[i] = 0xFEFEFEFEu; shd_b[i] = 0xFEFEFEFEu; }
        accel::PresentStats sa{}, sb{};
        CHECK(accel::present_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, &sa),
              "present_tiles ok");
        CHECK(accel::present_reference(dst_b, shd_b, src, W, H, PITCH, false, &sb),
              "present_reference ok");
        bool same_dst = true, same_shd = true;
        for (int i = 0; i < PITCH * H; ++i) if (dst_a[i] != dst_b[i]) same_dst = false;
        for (int i = 0; i < W * H; ++i) if (shd_a[i] != shd_b[i]) same_shd = false;
        CHECK(same_dst, "present_tiles: VRAM identica a referencia");
        CHECK(same_shd, "present_tiles: shadow identico a referencia");
        CHECK(sa.pixels_copied == sb.pixels_copied, "mesma contagem de pixels copiados");
        // Com swap R/B tambem tem de ser identico.
        for (int i = 0; i < PITCH * H; ++i) { dst_a[i] = 0xDEADBEEFu; dst_b[i] = 0xDEADBEEFu; }
        for (int i = 0; i < W * H; ++i) { shd_a[i] = 0xFEFEFEFEu; shd_b[i] = 0xFEFEFEFEu; }
        accel::present_tiles(dst_a, shd_a, src, W, H, PITCH, p32, true, nullptr);
        accel::present_reference(dst_b, shd_b, src, W, H, PITCH, true, nullptr);
        same_dst = true;
        for (int i = 0; i < PITCH * H; ++i) if (dst_a[i] != dst_b[i]) same_dst = false;
        CHECK(same_dst, "present_tiles com swap R/B identico a referencia");
        // Quadro identico ao shadow: nada copiado.
        accel::PresentStats st{};
        CHECK(accel::present_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, &st),
              "segundo present ok");
        CHECK(st.tiles_skipped == st.tiles_total && st.pixels_copied == 0,
              "quadro identico: todos os ladrilhos pulados, 0 px copiados");
        // Muda poucos pixels num so ladrilho: so ele e copiado.
        src[10 * W + 10] ^= 0x00FFFFFFu;
        src[150 * W + 300] ^= 0x00FFFFFFu;
        accel::PresentStats st2{};
        accel::present_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, &st2);
        CHECK(st2.tiles_copied == 2, "2 pixels em 2 ladrilhos: 2 ladrilhos copiados");
        CHECK(st2.pixels_copied == 2, "2 pixels alterados: 2 px copiados");
        // Sem shadow: copia tudo.
        accel::PresentStats st3{};
        CHECK(accel::present_tiles(dst_a, nullptr, src, W, H, PITCH, p32, false, &st3),
              "present sem shadow ok");
        CHECK(st3.pixels_copied == static_cast<uint64_t>(W) * H, "sem shadow, copia o quadro inteiro");
        // present_dirty_tiles: so os ladrilhos sujos sao visitados.
        {
            // Reseta o quadro: shadow igual ao src, exceto um retangulo.
            for (int i = 0; i < W * H; ++i) { shd_a[i] = src[i]; shd_b[i] = src[i]; }
            for (int i = 0; i < PITCH * H; ++i) { dst_a[i] = 0xDEADBEEFu; dst_b[i] = 0xDEADBEEFu; }
            for (int y = 50; y < 70; ++y)
                for (int x = 100; x < 140; ++x) src[(size_t)y * W + x] ^= 0x00FFFFFFu;
            accel::DirtyList dl;
            dl.add(accel::Rect{100, 50, 40, 20}, W, H);
            accel::PresentStats sd{};
            CHECK(accel::present_dirty_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, dl, &sd),
                  "present_dirty_tiles ok");
            CHECK(sd.tiles_total == 4, "retangulo 40x20 toca 4 ladrilhos (2x2)");
            CHECK(sd.pixels_copied == 40u * 20u, "so os pixels do retangulo sao copiados");
            accel::PresentStats sr{};
            accel::present_reference(dst_b, shd_b, src, W, H, PITCH, false, &sr);
            bool same2 = true;
            for (int i = 0; i < PITCH * H; ++i) if (dst_a[i] != dst_b[i]) same2 = false;
            for (int i = 0; i < W * H; ++i) if (shd_a[i] != shd_b[i]) same2 = false;
            CHECK(same2, "present_dirty_tiles: VRAM e shadow identicos a referencia");
            // Dois retangulos no mesmo ladrilho: visitado uma so vez.
            for (int i = 0; i < W * H; ++i) { shd_a[i] = src[i]; }
            src[10 * W + 10] ^= 0x00FFFFFFu;
            src[12 * W + 12] ^= 0x00FFFFFFu;
            accel::DirtyList dl2b;
            dl2b.add(accel::Rect{10, 10, 2, 2}, W, H);
            dl2b.add(accel::Rect{12, 12, 2, 2}, W, H);
            accel::PresentStats sd2{};
            CHECK(accel::present_dirty_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, dl2b, &sd2),
                  "present_dirty_tiles com 2 retangulos ok");
            CHECK(sd2.tiles_total == 1, "2 retangulos no mesmo ladrilho: 1 visita");
            // Lista vazia: true, nada copiado.
            accel::DirtyList dl0;
            accel::PresentStats sd0{};
            CHECK(accel::present_dirty_tiles(dst_a, shd_a, src, W, H, PITCH, p32, false, dl0, &sd0),
                  "lista vazia nao e erro");
            CHECK(sd0.pixels_copied == 0 && sd0.tiles_total == 0,
                  "lista vazia: 0 ladrilhos, 0 px");
        }
        // Argumentos invalidos.
        CHECK(!accel::present_tiles(nullptr, shd_a, src, W, H, PITCH, p32, false, nullptr),
              "dst nulo falha");
        CHECK(!accel::present_tiles(dst_a, shd_a, src, 0, H, PITCH, p32, false, nullptr),
              "largura zero falha");
        CHECK(!accel::present_tiles(dst_a, shd_a, src, W, H, W - 1, p32, false, nullptr),
              "pitch menor que a largura falha");
        char tune[256] = "";
        accel::format_tune(p32, &st, tune, sizeof(tune));
        CHECK(kstd::contains(tune, "ladrilho 64x32"), "format_tune traz o ladrilho");

        // DirtyList: coalescencia.
        accel::DirtyList dl;
        dl.add(accel::Rect{10, 10, 20, 20}, W, H);
        dl.add(accel::Rect{25, 10, 20, 20}, W, H); // toca o anterior
        CHECK(dl.count == 1, "retangulos adjacentes viram um so");
        dl.add(accel::Rect{200, 150, 10, 10}, W, H);
        CHECK(dl.count == 2, "retangulo distante nao funde");
        dl.add(accel::Rect{-50, -50, 10, 10}, W, H); // fora da tela
        CHECK(dl.count == 2, "retangulo fora da tela e ignorado");
        dl.add(accel::Rect{0, 0, 0, 10}, W, H); // vazio
        CHECK(dl.count == 2, "retangulo vazio e ignorado");
        CHECK(dl.covered_area() == 35 * 20 + 10 * 10, "area coberta soma os retangulos (fundido: 35x20)");
        accel::DirtyList dl2;
        for (int i = 0; i < 40; ++i) dl2.add(accel::Rect{i * 4, 0, 4, 4}, W, H);
        CHECK(dl2.count == 1, "retangulos que se tocam fundem num so");
        CHECK(dl2.rects[0].w == 39 * 4 + 4, "fundido cobre do primeiro ao ultimo (160 px)");
        accel::DirtyList dl3;
        for (int i = 0; i < 32; ++i)
            dl3.add(accel::Rect{i * 8, (i % 10) * 20, 4, 4}, W, H);
        CHECK(dl3.count == 32, "32 retangulos disjuntos cabem na lista");
        // O 33o nao funde com nenhum: a lista estoura e vira o envolvente.
        dl3.add(accel::Rect{200, 184, 4, 4}, W, H);
        CHECK(dl3.count == 1, "lista cheia (32) funde tudo no envolvente");
        CHECK(dl3.rects[0].w == 31 * 8 + 4 && dl3.rects[0].h == 9 * 20 + 8,
              "envolvente cobre todos os 32 + o novo (252x188)");
        // Os seguintes estao dentro da area do envolvente: fundem nele.
        for (int i = 0; i < 7; ++i)
            dl3.add(accel::Rect{200 + i * 8, 184, 4, 4}, W, H);
        CHECK(dl3.count == 1, "retangulos dentro do envolvente nao criam entradas");
    }
    // ---------------------------------------------------------- esqueletos nativos
    {
        gpu::GpuEntry intel{};
        intel.kind = gpu::Kind::INTEL;
        intel.vendor = 0x8086; intel.device = 0x9A49;
        kstd::strcpy_safe(intel.family, "Iris Xe (Tiger Lake, Gen12)", sizeof(intel.family));
        native::NativeDriver di = native::probe(intel);
        CHECK(kstd::streq(di.driver_name, "i915 (esqueleto)"), "Intel: driver i915 (esqueleto)");
        CHECK(!native::can_accelerate(di), "Intel: sem aceleracao nesta versao");
        CHECK(di.step_count == 6, "Intel: 6 passos mapeados");
        CHECK(di.steps[0].state == native::StepState::READY, "Intel passo 1 (ler IDs) pronto");
        CHECK(di.steps[3].state == native::StepState::BLOCKED, "Intel modesetting bloqueado");
        CHECK(di.reg_count > 0 && di.regs[0].offset == 0x70008,
              "Intel: PIPEACONF A em 0x70008");
        char line[256] = "";
        native::format_native(di, line, sizeof(line));
        CHECK(kstd::contains(line, "sem driver 3D nativo"),
              "relatorio Intel diz que nao ha driver 3D nativo");

        gpu::GpuEntry amd{};
        amd.kind = gpu::Kind::AMD;
        amd.vendor = 0x1002; amd.device = 0x731F;
        native::NativeDriver da = native::probe(amd);
        CHECK(kstd::streq(da.driver_name, "amdgpu (esqueleto)"), "AMD: driver amdgpu (esqueleto)");
        CHECK(!native::can_accelerate(da), "AMD: sem aceleracao nesta versao");
        bool atom = false;
        for (int i = 0; i < da.step_count; ++i)
            if (kstd::contains(da.steps[i].why, "ATOM BIOS")) atom = true;
        CHECK(atom, "AMD: passo bloqueado pelo ATOM BIOS");

        gpu::GpuEntry nv{};
        nv.kind = gpu::Kind::NVIDIA;
        nv.vendor = 0x10DE; nv.device = 0x2484;
        native::NativeDriver dn = native::probe(nv);
        CHECK(kstd::streq(dn.driver_name, "nouveau (esqueleto)"), "NVIDIA: driver nouveau (esqueleto)");
        CHECK(!native::can_accelerate(dn), "NVIDIA: sem aceleracao nesta versao");

        gpu::GpuEntry vg{};
        vg.kind = gpu::Kind::VIRTIO_GPU;
        native::NativeDriver dv = native::probe(vg);
        CHECK(native::can_accelerate(dv), "virtio-gpu: unico com aceleracao real");
        CHECK(kstd::streq(dv.driver_name, "virtio-gpu (2D)"), "virtio-gpu: driver 2D");

        gpu::GpuEntry none{};
        native::NativeDriver d0 = native::probe(none);
        CHECK(kstd::streq(d0.driver_name, "nenhum"), "sem GPU: driver nenhum");
        CHECK(!native::can_accelerate(d0), "sem GPU: sem aceleracao");
    }
}
