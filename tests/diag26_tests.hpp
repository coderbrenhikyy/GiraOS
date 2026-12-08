#pragma once
// v2.6 — registro de diagnostico (kernel/diaglog.hpp) e relatorio Markdown (ui/diag_report.hpp).
// Requer installer26_tests.hpp (disco "Windows" simulado + instalacao dual boot real).
namespace diag26test {

static uint64_t g_fake_ms = 0;
inline uint64_t fake_clock() { return g_fake_ms; }

inline void test_diaglog() {
    diaglog::reset_for_tests();
    diaglog::set_clock(fake_clock);
    g_fake_ms = 1234;
    // linha que chega em 3 pedacos (padrao do kernel: prefixo, mensagem, \n)
    diaglog::capture("[GiraOS] "); diaglog::capture("montagem FALHOU no nvme0"); diaglog::capture("\n");
    g_fake_ms = 65007;
    diaglog::capture("\x1b[1;32mAVISO\x1b[0m: bateria sem leitura do _BST\r\n");
    diaglog::capture("Teste: 312 OK, 0 erros, 0 falhas\n");
    diaglog::capture("Concluido sem erros\n");
    diaglog::capture("tudo certo\n");
    diaglog::capture("porta 0 SEM DRIVER; 10 erros de CRC\n");
    kbuf d; diaglog::dump([&](const char* s, size_t n) { d.append(s, n); });
    CHECK(kstd::starts_with(d.c_str(), "[0001.234] [GiraOS] montagem FALHOU no nvme0\n"), "diag: carimbo [s.ms] e linha em pedacos montada inteira");
    CHECK(kstd::contains(d.c_str(), "[0065.007] AVISO: bateria") && !kstd::contains(d.c_str(), "\x1b") && !kstd::contains(d.c_str(), "\r"), "diag: ANSI e CR removidos");
    CHECK(diaglog::st().err == 2 && diaglog::st().warn == 1 && diaglog::st().lines == 6, "diag: \"0 erros\"/\"sem erros\" nao contam; \"10 erros\" e \"porta 0 SEM DRIVER\" contam");
    d.release();

    // anel: preserva o inicio do boot e as linhas mais recentes, sem estourar
    diaglog::reset_for_tests();
    g_fake_ms = 0;
    diaglog::capture("PRIMEIRA-LINHA-DO-BOOT\n");
    char ln[64];
    for (int i = 0; i < 9000; ++i) { kstd::strcpy_safe(ln, "linha de enchimento numero ", sizeof(ln)); kstd::cat_u64(ln, static_cast<uint64_t>(i), sizeof(ln)); kstd::strcat_safe(ln, "\n", sizeof(ln)); diaglog::capture(ln); }
    diaglog::capture("ULTIMA-LINHA\n");
    kbuf r; diaglog::dump([&](const char* s, size_t n) { r.append(s, n); });
    CHECK(diaglog::st().wrapped && diaglog::st().dropped > 0, "diag: registro maior que 192 KiB entra no modo anel");
    CHECK(kstd::starts_with(r.c_str(), "[0000.000] PRIMEIRA-LINHA-DO-BOOT") && kstd::contains(r.c_str(), "trecho intermediario descartado"), "diag: inicio do boot preservado e lacuna sinalizada");
    CHECK(r.size >= 4 && kstd::streq(r.c_str() + r.size - 13, "ULTIMA-LINHA\n") && r.size <= diaglog::CAP + 128, "diag: linha mais recente no fim, tamanho limitado");
    r.release();
    diaglog::reset_for_tests();
}

inline void test_report_files() {
    using namespace inst26test;
    block::RamDisk rd{};
    int idx = -1;
    bool ok = make_windows_disk(rd, idx);
    CHECK(ok, "diag: disco Windows simulado");
    if (!ok) return;
    block::Device* d = block::manager().get(idx);
    constexpr size_t PSZ = 16 * 1024;
    uint8_t* payload = make_payload(PSZ);
    installer::InstallOptions opt{};
    opt.target_block_idx = idx; opt.custom_efi_payload = payload; opt.custom_efi_size = PSZ;
    kstd::strcpy_safe(opt.username, "ana", sizeof(opt.username));
    dualboot::Result res = dualboot::install_alongside(opt, nullptr, nullptr, nullptr, nullptr, 65536);
    CHECK(res.ok && res.bytes_written > PSZ && res.bytes_written < PSZ + 4096, "diag: resumo do dual boot conta bytes gravados (carregador + cfg)");
    const uint32_t win_crc = region_crc(*d, WIN_START, 64);
    fat32::PartitionInfo pp[8]{};
    int np = fat32::read_partitions(*d, pp, 8);
    fat32::Volume& dv = fat32::native_data_volume();
    fat32::Volume& bv = fat32::native_boot_volume();
    bool md_ok = np >= 3 && dv.open(d, pp[np - 1].start_lba) && bv.open(d, ESP_START);
    CHECK(md_ok, "diag: particao GiraOS Data e ESP montadas");

    static BootInfo bi{};
    memset(&bi, 0, sizeof(bi));
    kstd::strcpy_safe(bi.smbios_maker, "Dell Inc.", sizeof(bi.smbios_maker));
    kstd::strcpy_safe(bi.smbios_product, "Inspiron 5558", sizeof(bi.smbios_product));
    kstd::strcpy_safe(bi.smbios_bios_version, "A13", sizeof(bi.smbios_bios_version));
    bi.secure_boot = 1; bi.cfg_dualboot = 1; bi.data_part_valid = 1;
    bi.fb.width = 1366; bi.fb.height = 768; bi.fb.base_addr = 0xE0000000; bi.total_ram_bytes = 8ull << 30;
    static const char LL[] = "[carregador] Secure Boot: LIGADO\n[carregador] menu dual boot: GiraOS\n";
    memcpy(bi.loader_log, LL, sizeof(LL) - 1); bi.loader_log_len = sizeof(LL) - 1;

    static OmniFS fs; fs.init(bi, "x", "y");
    diaglog::reset_for_tests();
    diaglog::capture("[ahci] porta 0 SEM DRIVER para o controlador\n");
    diaglog::capture("[GiraOS] desktop pronto\n");

    diag::Ctx c;
    c.info = &bi; c.fs = &fs; c.reason = "teste"; c.epoch_local = 1796600000;   // 2026-12-07
    c.uptime_ms = 61000;
    diag::WriteResult w = diag::generate_and_write(c);
    CHECK(w.data && kstd::starts_with(w.data_path, "GiraOS-Logs/diagnostico-2026-12-") && kstd::contains(w.data_path, ".md"), "diag: relatorio na particao de dados (visivel no Windows)");
    CHECK(w.boot && kstd::streq(w.boot_path, "EFI/GiraOS/logs/ultimo-completo.md"), "diag: copia na ESP do Windows em \\EFI\\GiraOS\\logs");
    CHECK(w.vfs && fs.resolve("/sistema/logs/ultimo.md", OmniFS::ROOT) >= 0, "diag: copia em /sistema/logs/ultimo.md");

    static char buf[256 * 1024]; size_t got = 0;
    bool rd_ok = dv.read_file("GiraOS-Logs/ultimo.md", buf, sizeof(buf) - 1, got);
    buf[rd_ok ? got : 0] = 0;
    CHECK(rd_ok && got == w.bytes, "diag: ultimo.md tem o relatorio inteiro");
    CHECK(kstd::contains(buf, "| Secure Boot | FALHA |") && kstd::contains(buf, "Dell Inc. Inspiron 5558") && kstd::contains(buf, "BIOS: ? A13"),
          "diag: resumo com Secure Boot, maquina e BIOS");
    CHECK(kstd::contains(buf, "## Carregador UEFI") && kstd::contains(buf, "menu dual boot: GiraOS"), "diag: registro do carregador incluido");
    CHECK(kstd::contains(buf, "## Linhas com erro ou aviso") && kstd::contains(buf, "SEM DRIVER para o controlador") && kstd::contains(buf, "| Registro do kernel | ATENCAO |"),
          "diag: aviso destacado e contabilizado");
    CHECK(kstd::contains(buf, "desktop pronto") && kstd::contains(buf, "| 1366x768"), "diag: registro do kernel e video no relatorio");
    // sobrescrever ultimo.md (segunda geracao) nao deixa lixo e mantem o mesmo tamanho logico
    diag::WriteResult w2 = diag::generate_and_write(c);
    got = 0; rd_ok = dv.read_file("GiraOS-Logs/ultimo.md", buf, sizeof(buf) - 1, got);
    CHECK(w2.data && rd_ok && got == w2.bytes, "diag: ultimo.md sobrescrito com o relatorio novo");
    // NTFS do Windows intocado pelos relatorios
    CHECK(region_crc(*d, WIN_START, 64) == win_crc, "diag: gravar relatorios nao toca nos setores do Windows");

    dv = fat32::Volume{};
    bv = fat32::Volume{};
    diaglog::reset_for_tests();
    if (payload) kfree(payload);
    block::manager().reset();
    rd.release();
}

inline void test_diag26() {
    test_diaglog();
    test_report_files();
}

} // namespace diag26test
