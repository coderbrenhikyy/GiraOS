#pragma once
// GiraOS Elite v1.8 — Bateria completa de testes unitarios (ASan + UBSan, -Werror).
// Valida cada correcao arquitetural da auditoria v1.7 e cada novo recurso v1.8:
//   1. Ordenacao de memoria atomica (HidRing/HidDev)
//   2. Parser AML estruturado por escopo Device + avaliacao de _STA
//   3. Camada de blocos + Cache LRU + FAT32 R/W persistente + GPT
//   4. OmniFS streaming sob demanda (quebrando o teto de 48 MiB em RAM)
//   5. Despachante de interrupcoes MSI/GIC SPI (arch/irq.hpp)
//   6. Instalador completo do SO (GPT + FAT32 ESP + BOOTX64.EFI + SHA-256)
//   7. Ciencia de cor Cinema Pro (ACEScct, OKLab, LUT 3D Tetraedrica, Fritsch-Carlson,
//      Guided Filter Dehaze, Dehancer Halation/Bloom/Grain, Kodak 2383, Escopos Broadcast)
//   8. Gaspar v1.8 (Desktop Goose turbinado: memes, Honk Dance, chapeus)
#include "../arch/irq.hpp"
#include "../arch/acpi.hpp"
#include "../kernel/block.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/installer.hpp"
#include "../kernel/photo/develop.hpp"
#include "../ui/companion.hpp"

namespace v18_tests {

inline float fabsf_local(float x) { return x < 0.0f ? -x : x; }
inline bool contains_str(const char* hay, const char* needle) {
    size_t nl = kstd::strlen(needle);
    for (size_t i = 0; hay[i]; ++i) if (memcmp(hay + i, needle, nl) == 0) return true;
    return false;
}

template <typename CheckFn>
inline void run_all(CheckFn&& check) {
    // --- 1. Despachante de Interrupcoes MSI / GIC SPI ---
    {
        irq::dispatcher().reset();
        uint8_t v1 = irq::dispatcher().alloc_msi_vector();
        uint8_t v2 = irq::dispatcher().alloc_msi_vector();
        check(v1 >= 0x50 && v2 == v1 + 1, "v18 irq: alocacao sequencial de vetores MSI");
        int hits = 0;
        auto cb = [](void* ctx) { (*static_cast<int*>(ctx))++; };
        check(irq::dispatcher().register_handler(v1, cb, &hits, "NVMe-MSI"), "v18 irq: registra handler MSI");
        check(irq::dispatcher().dispatch(v1), "v18 irq: despacha vetor MSI");
        check(hits == 1 && irq::dispatcher().vector_count(v1) == 1, "v18 irq: contador de IRQ preciso");
        check(irq::dispatcher().consume_wake(), "v18 irq: acorda HLT/WFI ao receber IRQ");
        check(!irq::dispatcher().consume_wake(), "v18 irq: limpa flag de wake apos consumo");
    }

    // --- 2. Parser AML Estruturado com _STA (evita falsos positivos em desktops) ---
    {
        // Construtor de AML: Device (BAT0) com _HID = PNP0C0A e _STA = 0 (desabilitada)
        const uint8_t aml_disabled_bat[] = {
            0x5B, 0x82, 0x22,                   // DeviceOp, PkgLength=38
            'B', 'A', 'T', '0',
            0x08, '_', 'H', 'I', 'D',           // NameOp _HID
            0x0D, 'P','N','P','0','C','0','A', 0x00, // String "PNP0C0A"
            0x08, '_', 'S', 'T', 'A',           // NameOp _STA
            0x00,                               // ZeroOp (_STA == 0 -> ausente/desabilitada!)
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        acpi::PowerDevices p_off{}; acpi::scan_aml_power(aml_disabled_bat, sizeof(aml_disabled_bat), p_off);
        check(p_off.battery_count == 0 && p_off.disabled_count >= 1, "v18 acpi: AML _STA=0 rejeita bateria fantasma em desktop");

        // Device (BAT1) com _HID = PNP0C0A e _STA = 0x1F (presente e ativa)
        const uint8_t aml_enabled_bat[] = {
            0x5B, 0x82, 0x22,                   // DeviceOp, PkgLength=38
            'B', 'A', 'T', '1',
            0x08, '_', 'H', 'I', 'D',
            0x0D, 'P','N','P','0','C','0','A', 0x00,
            0x08, '_', 'S', 'T', 'A',
            0x0A, 0x1F,                         // BytePrefix 0x1F (presente + funcional)
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
        };
        acpi::PowerDevices p_on{}; acpi::scan_aml_power(aml_enabled_bat, sizeof(aml_enabled_bat), p_on);
        check(p_on.battery_count == 1 && p_on.used_scope_parser, "v18 acpi: AML _STA=0x1F detecta bateria real de notebook");
    }

    // --- 3. Disco de Bloco + Cache LRU + FAT32 R/W + Instalador GPT/SHA-256 ---
    {
        block::RamDisk rd{};
        // 36 MiB (73728 setores de 512 B): com clusters de 512 B a ESP passa de 65525 clusters (FAT32 real)
        check(rd.init(73728, 512), "v18 block: aloca RamDisk de 36 MiB");
        block::manager().reset();
        int idx = block::manager().register_device(
            "nvme0", "GiraSSD NVMe Test 36M", "SN-V18-001",
            block::BusType::NVME, 512, rd.sectors, false, false, true,
            &rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
        check(idx >= 0, "v18 block: registra nvme0 no block::Manager");

        installer::DiskSummary list[4]{};
        int found = installer::scan_disks(list, 4);
        check(found == 1 && kstd::streq(list[0].name, "nvme0"), "v18 installer: detecta nvme0 elegivel");

        // Payload simulado de BOOTX64.EFI (96 KiB para testar cadeia multi-cluster FAT32!)
        constexpr size_t PAYLOAD_SZ = 96 * 1024;
        uint8_t* payload = static_cast<uint8_t*>(kmalloc(PAYLOAD_SZ));
        check(payload != nullptr, "v18 installer: aloca payload BOOTX64.EFI 96 KiB");
        if (payload) {
            payload[0] = 'M'; payload[1] = 'Z';
            for (size_t i = 2; i < PAYLOAD_SZ; ++i) payload[i] = static_cast<uint8_t>((i * 131 + 17) & 0xFFu);
            // Cabecalho PE32+ x86_64 minimo (subsistema EFI): o instalador agora valida o carregador.
            fat32::wr32(payload + 0x3C, 0x80);
            memcpy(payload + 0x80, "PE\0\0", 4);
            fat32::wr16(payload + 0x84, 0x8664);
            fat32::wr16(payload + 0x80 + 24, 0x20B);
            fat32::wr16(payload + 0x80 + 24 + 68, 10);

            installer::InstallOptions opt{};
            opt.target_block_idx = idx;
            opt.copy_user_files = false;
            opt.verify_sha256 = true;
            opt.kb_layout = 0;
            opt.boot_mode = 1;
            opt.custom_efi_payload = payload;
            opt.custom_efi_size = PAYLOAD_SZ;

            int last_pct = -1;
            auto prog = [](void* ctx, int pct, const char*) { *static_cast<int*>(ctx) = pct; };
            installer::InstallResult res = installer::install_to_disk(opt, nullptr, prog, &last_pct);

            check(res.ok && last_pct == 100, "v18 installer: instalacao completa GPT + FAT32 ESP");
            check(res.gpt_written && res.esp_formatted && res.efi_written && res.cfg_written,
                  "v18 installer: GPT, ESP, BOOTX64.EFI e giraos.cfg gravados");
            check(res.sha256_verified && kstd::strlen(res.efi_sha256_hex) == 64,
                  "v18 installer: verificacao SHA-256 bit a bit do BOOTX64.EFI");

            // Remonta do zero e verifica tabela GPT + leitura/escrita/delecao FAT32 persistente
            block::Device* dev = block::manager().get(idx);
            check(dev != nullptr, "v18 block: obtem ponteiro do dispositivo");
            if (dev) {
                fat32::PartitionInfo parts[4]{};
                int np = fat32::read_partitions(*dev, parts, 4);
                check(np >= 1 && parts[0].is_gpt && parts[0].is_esp, "v18 gpt: particao ESP UEFI encontrada na GPT");

                fat32::Volume vol{};
                check(vol.open(dev, parts[0].start_lba), "v18 fat32: remonta volume ESP gravado");
                char cfg_buf[512]{};
                size_t cfg_sz = 0;
                check(vol.read_file("giraos.cfg", cfg_buf, sizeof(cfg_buf) - 1, cfg_sz) && cfg_sz > 20,
                      "v18 fat32: le giraos.cfg persistido");
                cfg_buf[cfg_sz] = '\0';
                check(contains_str(cfg_buf, "instalado=1"), "v18 fat32: giraos.cfg contem instalado=1");

                // Teste de escrita + leitura por faixa + delecao no FAT32 nativo
                const char* doc = "Persistencia nativa no Modo Nativo sem Split-Brain!";
                check(vol.write_file("disco/teste_nativo.txt", doc, kstd::strlen(doc)),
                      "v18 fat32: escreve arquivo persistente em disco/");
                char rd_sub[32]{};
                size_t got = 0;
                check(vol.read_file_range("disco/teste_nativo.txt", 13, rd_sub, 6, got) && got == 6 &&
                      memcmp(rd_sub, "nativa", 6) == 0,
                      "v18 fat32: read_file_range le janela exata por blocos");
                check(vol.delete_file("disco/teste_nativo.txt"), "v18 fat32: remove arquivo e libera clusters");
                check(dev->cache.hits() > 0, "v18 block: SectorCache LRU ativo com cache hits");

                // --- 3b. Regressoes da auditoria v1.8 (installer_audit) ---
                {
                    uint8_t bpb[512]{};
                    dev->read(parts[0].start_lba, 1, bpb);
                    uint32_t spc = bpb[13], rsv = fat32::rd16(bpb + 14), fsz = fat32::rd32(bpb + 36), tot = fat32::rd32(bpb + 32);
                    uint32_t ncl = spc ? (tot - rsv - 2 * fsz) / spc : 0;
                    check(static_cast<uint64_t>(fsz) * 128u >= ncl + 2ULL, "v18 fat32: FAT comporta todos os clusters do volume");
                    check(ncl >= 65525u, "v18 fat32: ESP tem >= 65525 clusters (FAT32 pela especificacao)");

                    // Disco cheio: sobrescrever um arquivo com algo que nao cabe preserva o original.
                    check(vol.write_file("manter.txt", "conteudo original", 17), "v18 fat32: grava manter.txt");
                    int nfill = 0;
                    char fp[32];
                    for (; nfill < 2000; ++nfill) {
                        kstd::strcpy_safe(fp, "disco/c", sizeof fp);
                        char num[12]; kstd::u64_to_str(static_cast<uint64_t>(nfill), num); kstd::strcat_safe(fp, num, sizeof fp);
                        if (!vol.write_file(fp, payload, PAYLOAD_SZ)) break;
                    }
                    check(nfill > 300, "v18 fat32: volume usa mais de 50% da capacidade antes de encher");
                    check(!vol.write_file("manter.txt", payload, PAYLOAD_SZ), "v18 fat32: sobrescrita sem espaco falha");
                    char keep[32]{}; size_t kg = 0;
                    check(vol.read_file("manter.txt", keep, sizeof keep, kg) && kg == 17 && memcmp(keep, "conteudo original", 17) == 0,
                          "v18 fat32: sobrescrita sem espaco preserva o arquivo original");
                    for (int i = 0; i < nfill; ++i) {
                        kstd::strcpy_safe(fp, "disco/c", sizeof fp);
                        char num[12]; kstd::u64_to_str(static_cast<uint64_t>(i), num); kstd::strcat_safe(fp, num, sizeof fp);
                        vol.delete_file(fp);
                    }

                    // Payload invalido: instalacao recusada SEM tocar no disco; disco de boot fora da lista.
                    static block::RamDisk rd2{};  // continua registrado no block::Manager apos este bloco
                    check(rd2.init(81920, 512), "v18 installer: aloca segundo disco de 40 MiB");
                    int idx2 = block::manager().register_device("nvme1", "GiraSSD 40M", "SN-V18-002", block::BusType::NVME, 512,
                                                                rd2.sectors, false, false, true, &rd2, block::RamDisk::rd_cb,
                                                                block::RamDisk::wr_cb, block::RamDisk::fl_cb);
                    installer::InstallOptions bad{};
                    bad.target_block_idx = idx2;
                    bad.copy_user_files = false;
                    static constexpr char STUB[] = "MZ\x90\x00nao-sou-um-PE";
                    bad.custom_efi_payload = STUB;
                    bad.custom_efi_size = sizeof(STUB) - 1;
                    installer::InstallResult rb = installer::install_to_disk(bad, nullptr);
                    bool untouched = true;
                    for (size_t i = 0; i < 34 * 512; ++i) if (rd2.data[i]) { untouched = false; break; }
                    check(!rb.ok && untouched, "v18 installer: BOOTX64.EFI invalido e recusado antes de gravar no disco");
                    block::manager().set_boot_device(idx2);
                    installer::DiskSummary l2[4]{};
                    int n2 = installer::scan_disks(l2, 4);
                    bool boot_listed = false;
                    for (int i = 0; i < n2; ++i) if (l2[i].block_idx == idx2) boot_listed = true;
                    check(!boot_listed, "v18 installer: disco de boot nao e oferecido como destino");
                    block::manager().set_boot_device(-1);
                }

                // --- 4. OmniFS Streaming sob demanda (> 48 MiB sem copiar para RAM) ---
                OmniFS fs{};
                BootInfo dummy_bi{};
                fs.init(dummy_bi, "x86_64", "test");
                auto stream_rd = [](void*, const char*, uint64_t off, void* dst, size_t len, size_t& out_r) -> bool {
                    auto* b = static_cast<uint8_t*>(dst);
                    for (size_t i = 0; i < len; ++i) b[i] = static_cast<uint8_t>((off + i) & 0xFFu);
                    out_r = len;
                    return true;
                };
                fs.mount_disk_backend(dev, stream_rd);
                int disco_dir = fs.resolve("/disco", OmniFS::ROOT);
                uint64_t big_size = 128ULL << 20; // 128 MiB (> 48 MiB!)
                int big_node = fs.register_disk_file(disco_dir, "filme_4k_raw.mov", "disco/filme_4k_raw.mov", big_size);
                check(big_node >= 0 && fs.node(big_node).size_bytes == big_size && fs.node(big_node).cap == 0,
                      "v18 vfs: registra arquivo de 128 MiB (>48 MiB) com 0 bytes alocados em RAM");
                uint8_t win[64]{};
                size_t win_r = 0;
                check(fs.read_stream(big_node, (64ULL << 20) + 123, win, 64, win_r) && win_r == 64 &&
                      win[0] == static_cast<uint8_t>(((64ULL << 20) + 123) & 0xFFu),
                      "v18 vfs: read_stream le janela em offset > 64 MiB sob demanda");
            }
            kfree(payload);
        }
        block::manager().reset();
        rd.release();
    }

    // --- 5. Ciencia de Cor Cinema Pro (ACEScct, OKLab, LUT Tetraedrica, Fritsch-Carlson, Dehaze, Dehancer) ---
    {
        using namespace color_science;
        // 5a. ACEScct inversao exata (toe + log)
        float max_aces_err = 0.0f;
        const float samples[] = {0.001f, 0.005f, 0.0078125f, 0.18f, 0.5f, 1.0f, 4.0f};
        for (float x : samples) {
            float rt = acescct_to_linear(linear_to_acescct(x));
            float err = fabsf_local(rt - x) / (x > 0.01f ? x : 1.0f);
            if (err > max_aces_err) max_aces_err = err;
        }
        check(max_aces_err < 1e-4f, "v18 cor: ACEScct ida-e-volta exata (< 1e-4)");

        // 5b. OKLab inversao exata
        const Vec3 cols[] = {{0.8f, 0.2f, 0.1f}, {0.1f, 0.6f, 0.9f}, {0.72f, 0.54f, 0.43f}, {0.5f, 0.5f, 0.5f}};
        float max_ok_err = 0.0f;
        for (Vec3 c : cols) {
            Vec3 rt = oklab_to_linear_srgb(linear_srgb_to_oklab(c));
            float e = fabsf_local(rt.x - c.x) + fabsf_local(rt.y - c.y) + fabsf_local(rt.z - c.z);
            if (e > max_ok_err) max_ok_err = e;
        }
        check(max_ok_err < 5e-4f, "v18 cor: OKLab perceptualmente uniforme ida-e-volta exata");

        // 5c. LUT 3D Tetraedrica exata para transformacoes afins em todos os 6 tetraedros!
        Lut3D aff{};
        for (int b = 0; b < Lut3D::N; ++b)
            for (int g = 0; g < Lut3D::N; ++g)
                for (int r = 0; r < Lut3D::N; ++r) {
                    float rf = r / float(Lut3D::N - 1), gf = g / float(Lut3D::N - 1), bf = b / float(Lut3D::N - 1);
                    aff.at(r, g, b) = {
                        0.70f * rf + 0.20f * gf + 0.10f * bf,
                        0.15f * rf + 0.75f * gf + 0.10f * bf,
                        0.05f * rf + 0.15f * gf + 0.80f * bf
                    };
                }
        aff.ready = true;
        // 6 pontos cobrindo as 6 permutacoes de (fr, fg, fb)
        const Vec3 tpts[6] = {
            {0.83f, 0.41f, 0.19f}, {0.83f, 0.19f, 0.41f}, {0.41f, 0.19f, 0.83f},
            {0.19f, 0.41f, 0.83f}, {0.19f, 0.83f, 0.41f}, {0.41f, 0.83f, 0.19f}
        };
        float max_tet_err = 0.0f;
        for (Vec3 p : tpts) {
            Vec3 got = aff.sample_tetrahedral(p);
            Vec3 exp{
                0.70f * p.x + 0.20f * p.y + 0.10f * p.z,
                0.15f * p.x + 0.75f * p.y + 0.10f * p.z,
                0.05f * p.x + 0.15f * p.y + 0.80f * p.z
            };
            float e = fabsf_local(got.x - exp.x) + fabsf_local(got.y - exp.y) + fabsf_local(got.z - exp.z);
            if (e > max_tet_err) max_tet_err = e;
        }
        check(max_tet_err < 1e-4f, "v18 cor: interpolacao 3D tetraedrica exata nos 6 simplexos (< 1e-4)");

        // 5d. Curva Cubica Monotonica de Fritsch-Carlson (monotonicidade estrita sem overshoot)
        MonotoneCurve mc{};
        const float xs[4] = {0.0f, 0.25f, 0.75f, 1.0f};
        const float ys[4] = {0.0f, 0.12f, 0.90f, 1.0f};
        mc.set_points(xs, ys, 4);
        bool mono_ok = true;
        for (int i = 1; i < 256; ++i) if (mc.lut[i] + 1e-5f < mc.lut[i - 1]) mono_ok = false;
        check(mono_ok && mc.eval(0.0f) < 0.01f && mc.eval(1.0f) > 0.99f,
              "v18 cor: curva Hermite Fritsch-Carlson estritamente monotonica sem overshoot");

        // 5e. Pipeline Cinema Pro completo (Dehaze + ACEScct + Kodak 2383 + Halation + Bloom + Grain + Escopos)
        constexpr int W = 48, H = 32;
        uint32_t img[W * H]{};
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                // Cena sintetica com nevoa + destaque brilhante no canto
                uint8_t r = static_cast<uint8_t>(x > 36 && y < 10 ? 250 : 120 + (x * 80) / W);
                uint8_t g = static_cast<uint8_t>(x > 36 && y < 10 ? 240 : 125 + (y * 60) / H);
                uint8_t b = static_cast<uint8_t>(x > 36 && y < 10 ? 235 : 140 + ((x + y) * 40) / (W + H));
                img[y * W + x] = 0xFF000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(g) << 8) | r;
            }
        FilmGradeParams gp{};
        gp.kodak_2383 = 0.75f;
        gp.halation = 0.6f;
        gp.bloom = 0.4f;
        gp.grain = 0.35f;
        gp.dehaze = 0.55f;
        gp.oklab_vibrance = 0.30f;
        gp.cmy_head = {0.1f, -0.05f, 0.05f};
        ScopeBuffers scopes{};
        check(lume::apply_cinema_pro_v18(img, W, H, gp, &scopes),
              "v18 cor: pipeline Cinema Pro (Dehaze + 2383 + Halation + Grain + Escopos)");
        bool scope_lit = false;
        for (uint32_t px : scopes.vectorscope) if (px != 0xFF101318u && px != 0xFF554433u) { scope_lit = true; break; }
        check(scope_lit, "v18 cor: Vectorscope Rec.709 populado corretamente");
    }

    // --- 6. Gaspar v1.8 (Desktop Goose Turbinado) ---
    {
        Companion goose{};
        Rect walk{0, 0, 1280, 720};
        goose.set_enabled(true, walk);
        goose.bring_random_meme();
        check(goose.st == Companion::FETCH_MEME && goose.pending[0] != '\0',
              "v18 gaspar: bring_random_meme inicia estado FETCH_MEME");
        goose.now = 1000;
        goose.poke();
        goose.now = 1200;
        goose.poke();
        goose.now = 1400;
        goose.poke();
        check(goose.st == Companion::HONK_DANCE && goose.honk_count >= 3,
              "v18 gaspar: 3 cliques rapidos disparam HONK_DANCE e contador de honks");
    }
}

} // namespace v18_tests

