#pragma once
// v2.6 — Instalador: PBKDF2 (vetores RFC 7914 §11), forca de senha, validacao de conta,
// dual boot real num RamDisk com GPT "estilo Windows" (ESP + NTFS simulado + espaco livre),
// EFI_LOAD_OPTION byte a byte, e o fluxo da GUI (etapas, travas, ganso dormindo na gravacao).
#include "../kernel/crypto/pbkdf2.hpp"
#include "../ui/installer_account.hpp"
#include "../kernel/installer_dual.hpp"
#include "../ui/apps/app_installer.hpp"

namespace inst26test {

inline bool hex_eq(const uint8_t* d, const char* hex) {
    char h[129]; pbkdf2::hex(d, kstd::strlen(hex) / 2, h);
    return kstd::streq(h, hex);
}

inline void test_pbkdf2() {
    uint8_t dk[32];
    pbkdf2::sha256("passwd", 6, "salt", 4, 1, dk, 32);
    CHECK(hex_eq(dk, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"), "pbkdf2: RFC 7914 vetor 1 (passwd/salt, c=1)");
    pbkdf2::sha256("Password", 8, "NaCl", 4, 80000, dk, 32);
    CHECK(hex_eq(dk, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"), "pbkdf2: RFC 7914 vetor 2 (Password/NaCl, c=80000)");
    uint8_t dk64[64];
    pbkdf2::sha256("passwd", 6, "salt", 4, 1, dk64, 64);
    CHECK(hex_eq(dk64 + 32, "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783"), "pbkdf2: 2o bloco (dkLen=64) confere com a RFC");
    uint8_t salt[16]; for (int i = 0; i < 16; ++i) salt[i] = static_cast<uint8_t>(i * 17 + 3);
    char rec[128];
    pbkdf2::make_record("Céu-Azul#2026", salt, 10000, rec, sizeof(rec));
    CHECK(kstd::starts_with(rec, "pbkdf2-sha256$10000$") && kstd::strlen(rec) == 20 + 32 + 1 + 64, "pbkdf2: registro tem formato e tamanho exatos");
    CHECK(pbkdf2::verify("Céu-Azul#2026", rec), "pbkdf2: senha certa (UTF-8) confere");
    CHECK(!pbkdf2::verify("céu-Azul#2026", rec) && !pbkdf2::verify("", rec), "pbkdf2: senha errada ou vazia e recusada");
    char bad[128]; kstd::strcpy_safe(bad, rec, sizeof(bad));
    bad[kstd::strlen(bad) - 1] = bad[kstd::strlen(bad) - 1] == '0' ? '1' : '0';
    CHECK(!pbkdf2::verify("Céu-Azul#2026", bad), "pbkdf2: registro adulterado (1 nibble) e recusado");
    CHECK(!pbkdf2::verify("x", "pbkdf2-sha256$0$00$00") && !pbkdf2::verify("x", "md5$abc") && !pbkdf2::verify("x", "pbkdf2-sha256$99999999$"), "pbkdf2: registros malformados sao recusados");
    char low[128];
    pbkdf2::make_record("Céu-Azul#2026", salt, 5000, low, sizeof(low));
    CHECK(!pbkdf2::verify("Céu-Azul#2026", low), "pbkdf2: registro bem-formado com 5000 iteracoes (< piso 10000) e recusado");
}

inline void test_strength() {
    using instacc::Level;
    auto e = [](const char* p, const char* n = "", const char* u = "") { return instacc::estimate(p, n, u); };
    CHECK(e("").level == Level::VAZIA, "senha: vazia = VAZIA");
    CHECK(e("123456").level == Level::MUITO_FRACA && e("123456").dictionary, "senha: 123456 = muito fraca (lista)");
    CHECK(e("flamengo2024").level <= Level::FRACA && e("flamengo2024").dictionary, "senha: time + ano = fraca");
    CHECK(e("Fl4m3ng0").dictionary, "senha: troca leet (4->a, 3->e, 0->o) ainda casa com a lista");
    CHECK(e("abcdefghij").sequence && e("abcdefghij").bits < 28, "senha: sequencia abc... vale pouco");
    CHECK(e("aaaaaaaaaaaa").repeated && e("aaaaaaaaaaaa").bits < 20, "senha: repeticao vale ~1 bit/caractere");
    CHECK(e("AnaSouza1", "Ana Souza", "ana").has_personal && e("AnaSouza1", "Ana Souza", "ana").level <= Level::FRACA, "senha: nome da pessoa conta como dicionario");
    instacc::Strength s1 = e("q7#Vm2"), s2 = e("q7#Vm2pL9!xR");
    CHECK(s2.bits > s1.bits * 1.8, "senha: entropia cresce com o comprimento");
    CHECK(e("correct horse battery staple").level == Level::MUITO_FORTE, "senha: frase longa = muito forte");
    CHECK(e("Tr0ub4dor&3").level >= Level::RAZOAVEL && e("Tr0ub4dor&3").level <= Level::FORTE, "senha: Tr0ub4dor&3 = razoavel/forte");
    // tempo de quebra: 2^(H-1)/2,5e5 s
    instacc::Strength s3 = e("q7#Vm2pL9!xR");
    double expect = kmath::exp((s3.bits - 1) * 0.6931471805599453) / 2.5e5;
    CHECK(s3.crack_s > expect * 0.999 && s3.crack_s < expect * 1.001, "senha: tempo de quebra = 2^(H-1)/2,5e5");
    char t[48];
    instacc::human_time(0.2, t, sizeof(t)); CHECK(kstd::streq(t, "instantaneo"), "senha: <1 s = instantaneo");
    instacc::human_time(7200, t, sizeof(t)); CHECK(kstd::streq(t, "2 horas"), "senha: 7200 s = 2 horas");
    instacc::human_time(3.1536e7 * 3, t, sizeof(t)); CHECK(kstd::streq(t, "3 anos"), "senha: 3 anos");
}

inline void test_account() {
    CHECK(instacc::valid_username("ana") && instacc::valid_username("dev_01") && !instacc::valid_username("Ana") &&
          !instacc::valid_username("1ana") && !instacc::valid_username("a") && !instacc::valid_username("root") && !instacc::valid_username("ana souza"),
          "conta: regras de usuario (minusculas, comeca com letra, reservados)");
    CHECK(instacc::valid_hostname("ana-pc") && instacc::valid_hostname("GIRA01") && !instacc::valid_hostname("-pc") &&
          !instacc::valid_hostname("pc-") && !instacc::valid_hostname("meu pc") && !instacc::valid_hostname(""), "conta: nome do computador RFC 1123");
    char u[32], h[32];
    instacc::suggest("Ana Lúcia Souza", u, sizeof(u), h, sizeof(h));
    CHECK(kstd::streq(u, "ana") && kstd::streq(h, "ana-pc"), "conta: sugestao a partir do 1o nome");
    instacc::suggest("Érica", u, sizeof(u), h, sizeof(h));
    CHECK(kstd::streq(u, "erica") && kstd::streq(h, "erica-pc"), "conta: acento e maiuscula viram letra base (É -> e)");
    instacc::suggest("João", u, sizeof(u), h, sizeof(h));
    CHECK(kstd::streq(u, "joao"), "conta: ã -> a");
    int nz = 0; const instacc::Zone* z = instacc::zones(nz);
    CHECK(nz >= 5 && z[0].off_min == -180 && z[1].off_min == -120 && z[2].off_min == -240 && z[4].off_min == -300, "regiao: fusos brasileiros (Brasilia, Noronha, Manaus, Rio Branco)");
    installer::InstallOptions o{};
    kstd::strcpy_safe(o.fullname, "Ana\nsenha=x", sizeof(o.fullname));
    kstd::strcpy_safe(o.pw_record, "pbkdf2-sha256$1$aa$bb", sizeof(o.pw_record));
    o.tz_min = -240; o.tz_valid = true;
    kbuf b; installer::append_account_cfg(b, o);
    CHECK(!kstd::contains(b.c_str(), "nome=") && kstd::contains(b.c_str(), "senha=pbkdf2-sha256$1$aa$bb\n") && kstd::contains(b.c_str(), "fuso=-240\n"),
          "conta: nome com quebra de linha e recusado (sem injecao de chave no giraos.cfg)");
    b.release();
}

// ---- disco "estilo Windows" -------------------------------------------------
constexpr uint64_t DISK_SECTORS = 524288;           // 256 MiB
constexpr uint64_t ESP_START = 2048, ESP_SECTORS = 81920;     // 40 MiB (FAT32 de verdade)
constexpr uint64_t WIN_START = 83968, WIN_SECTORS = 204800;   // 100 MiB "NTFS"

inline uint8_t* make_payload(size_t n) {
    uint8_t* p = static_cast<uint8_t*>(kmalloc(n));
    if (!p) return nullptr;
    p[0] = 'M'; p[1] = 'Z';
    for (size_t i = 2; i < n; ++i) p[i] = static_cast<uint8_t>((i * 131 + 17) & 0xFFu);
    fat32::wr32(p + 0x3C, 0x80);
    memcpy(p + 0x80, "PE\0\0", 4);
    fat32::wr16(p + 0x84, installer::native_pe_machine());
    fat32::wr16(p + 0x80 + 24, 0x20B);
    fat32::wr16(p + 0x80 + 24 + 68, 10);
    return p;
}

inline bool make_windows_disk(block::RamDisk& rd, int& idx) {
    if (!rd.init(DISK_SECTORS, 512)) return false;
    block::manager().reset();
    idx = block::manager().register_device("nvme0", "Inspiron SSD 240G (sim)", "SN-W", block::BusType::NVME, 512, rd.sectors, false, false, true,
                                           &rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    block::Device* d = block::manager().get(idx);
    if (!d) return false;
    if (!fat32::write_gpt_layout(*d, ESP_START, ESP_SECTORS, WIN_START, WIN_SECTORS)) return false;
    if (!fat32::format_fat32(*d, ESP_START, ESP_SECTORS, "SYSTEM")) return false;
    fat32::Volume v{};
    if (!v.open(d, ESP_START)) return false;
    static const char WIN[] = "MZ-Windows-Boot-Manager-simulado";
    if (!v.mkdir("EFI") || !v.mkdir("EFI/Microsoft") || !v.mkdir("EFI/Microsoft/Boot") || !v.write_file("EFI/Microsoft/Boot/bootmgfw.efi", WIN, sizeof(WIN))) return false;
    // "NTFS": assinatura e padrao nos primeiros setores da particao do Windows
    uint8_t sec[512];
    for (int s = 0; s < 64; ++s) {
        for (int i = 0; i < 512; ++i) sec[i] = static_cast<uint8_t>((s * 7 + i) ^ 0x5A);
        if (s == 0) memcpy(sec + 3, "NTFS    ", 8);
        if (!d->write(WIN_START + static_cast<uint64_t>(s), 1, sec)) return false;
    }
    return d->flush();
}

inline uint32_t region_crc(block::Device& d, uint64_t lba, uint32_t n) {
    uint32_t c = 0xFFFFFFFFu; uint8_t sec[512];
    for (uint32_t i = 0; i < n; ++i) { if (!d.read(lba + i, 1, sec)) return 0; c = fat32::crc32_update(c, sec, 512); }
    return ~c;
}

struct NvCapture { uint8_t opt[512]; size_t len = 0; int calls = 0; bool first = false; };
inline int nv_capture(void* ctx, const uint8_t* o, size_t n, bool first) {
    auto* c = static_cast<NvCapture*>(ctx);
    if (n > sizeof(c->opt)) return -1;
    memcpy(c->opt, o, n); c->len = n; ++c->calls; c->first = first;
    return 0x0003;
}

inline void test_gap_and_option() {
    dualboot::Gpt g{};
    g.ok = true; g.num = 4; g.first_usable = 34; g.last_usable = 1000000;
    uint8_t ents[4 * 128]{};
    g.ent = ents;
    auto put = [&](int i, uint64_t a, uint64_t b) { ents[i * 128] = 1; fat32::wr64(ents + i * 128 + 32, a); fat32::wr64(ents + i * 128 + 40, b); };
    put(0, 2048, 206847); put(1, 600000, 700000); put(2, 206848, 240000);
    dualboot::Gap gp = dualboot::largest_gap(g);
    CHECK(gp.start == 241664 && gp.start % 2048 == 0 && gp.sectors == 356352 && gp.start + gp.sectors <= 600000, "dual: maior lacuna alinhada a 1 MiB entre particoes (fora de ordem)");
    g.ent = nullptr;
    uint8_t lo[256]; uint8_t guid[16]; for (int i = 0; i < 16; ++i) guid[i] = static_cast<uint8_t>(0xA0 + i);
    size_t n = dualboot::build_load_option(lo, sizeof(lo), "GiraOS", 1, 2048, 81920, guid, "\\EFI\\GiraOS\\BOOTX64.EFI");
    const size_t path_chars = 23 + 1;
    CHECK(n == 6 + 7 * 2 + 42 + 4 + path_chars * 2 + 4, "dual: EFI_LOAD_OPTION tem o tamanho exato");
    CHECK(fat32::rd32(lo) == 1 && fat32::rd16(lo + 4) == 42 + 4 + path_chars * 2 + 4 && lo[6] == 'G' && lo[7] == 0 && fat32::rd16(lo + 18) == 0,
          "dual: atributo ACTIVE, FilePathListLength e descricao UTF-16 \"GiraOS\"");
    const uint8_t* hd = lo + 20;
    CHECK(hd[0] == 4 && hd[1] == 1 && fat32::rd16(hd + 2) == 42 && fat32::rd32(hd + 4) == 1 && fat32::rd64(hd + 8) == 2048 && fat32::rd64(hd + 16) == 81920 &&
          memcmp(hd + 24, guid, 16) == 0 && hd[40] == 2 && hd[41] == 2, "dual: no HD(1,GPT,guid,2048,81920) conforme UEFI 2.10 §10.3.5.1");
    const uint8_t* fp = hd + 42;
    CHECK(fp[0] == 4 && fp[1] == 4 && fp[4] == '\\' && fp[6] == 'E' && fat32::rd16(fp + 4 + 23 * 2) == 0, "dual: no File Path com caminho UTF-16 terminado em NUL");
    const uint8_t* end = fp + fat32::rd16(fp + 2);
    CHECK(end[0] == 0x7F && end[1] == 0xFF && fat32::rd16(end + 2) == 4 && end + 4 == lo + n, "dual: no final 7F FF 0400 fecha a lista");
    CHECK(dualboot::build_load_option(lo, 40, "GiraOS", 1, 0, 0, guid, "\\x") == 0, "dual: buffer pequeno e recusado sem estouro");
}

inline void test_dualboot_install() {
    block::RamDisk rd{};
    int idx = -1;
    bool ok = make_windows_disk(rd, idx);
    CHECK(ok, "dual: disco simulado com GPT, ESP FAT32 + bootmgfw.efi, NTFS e espaco livre");
    if (!ok) return;
    block::Device* d = block::manager().get(idx);
    const uint64_t MIN = 65536;   // 32 MiB no teste (2 GiB no sistema real)
    dualboot::Analysis a = dualboot::analyze(idx, MIN);
    CHECK(a.gpt_ok && a.has_esp && a.esp_mounts && a.has_windows && !a.already, "dual: analise acha GPT, ESP montavel e Windows");
    CHECK(a.gap.start == WIN_START + WIN_SECTORS && a.gap.start % 2048 == 0 && a.gap.sectors >= 200000 && a.possible(), "dual: espaco livre depois do Windows, alinhado");
    dualboot::Analysis big = dualboot::analyze(idx);
    CHECK(!big.possible() && kstd::contains(big.why, "Diminuir") == false && kstd::contains(big.why, "2 GiB"), "dual: com o minimo real (2 GiB) recusa e explica");
    const uint32_t win_crc = region_crc(*d, WIN_START, 64);
    fat32::PartitionInfo before[8]{};
    int nb = fat32::read_partitions(*d, before, 8);

    constexpr size_t PSZ = 80 * 1024;
    uint8_t* payload = make_payload(PSZ);
    installer::InstallOptions opt{};
    opt.target_block_idx = idx;
    opt.custom_efi_payload = payload; opt.custom_efi_size = PSZ;
    kstd::strcpy_safe(opt.fullname, "Ana Souza", sizeof(opt.fullname));
    kstd::strcpy_safe(opt.username, "ana", sizeof(opt.username));
    kstd::strcpy_safe(opt.hostname, "inspiron-5558", sizeof(opt.hostname));
    // 1000 iteracoes aqui e intencional: este registro so e criado, nunca verificado
    // (kernel/installer_dual.hpp nao referencia pw_record; a producao usa DEFAULT_ITER=310000
    // em ui/apps/app_installer.hpp:259). Nao "corrigir" para 310000 sem medir o custo do teste.
    uint8_t salt[16]{}; pbkdf2::make_record("Senha-Forte#2026", salt, 1000, opt.pw_record, sizeof(opt.pw_record));
    opt.tz_min = -180; opt.tz_valid = true;
    NvCapture nv{};
    int last = -1;
    auto prog = [](void* c, int p, const char*) { *static_cast<int*>(c) = p; };
    dualboot::Result r = dualboot::install_alongside(opt, prog, &last, nv_capture, &nv, MIN);
    CHECK(r.ok && last == 100 && r.gpt_added && r.data_formatted && r.efi_written && r.cfg_written && r.verified, "dual: instalacao ao lado do Windows completa (SHA-256 conferido)");
    CHECK(r.boot_num == 3 && nv.calls == 1 && nv.first, "dual: entrada de boot entregue ao firmware (primeira no BootOrder)");

    // GPT primaria e backup validas e consistentes
    uint8_t h1[512], h2[512];
    bool hv = d->read(1, 1, h1) && fat32::gpt_header_valid(*d, h1, 1) && d->read(d->sector_count - 1, 1, h2) && fat32::gpt_header_valid(*d, h2, d->sector_count - 1);
    CHECK(hv && fat32::rd32(h1 + 88) == fat32::rd32(h2 + 88), "dual: GPT primaria e backup validas com o mesmo CRC de entradas");
    fat32::PartitionInfo after[8]{};
    int na = fat32::read_partitions(*d, after, 8);
    bool same = na == nb + 1;
    for (int i = 0; i < nb && same; ++i) same = after[i].start_lba == before[i].start_lba && after[i].sector_count == before[i].sector_count && memcmp(after[i].unique_guid, before[i].unique_guid, 16) == 0;
    CHECK(same, "dual: particoes existentes intactas (inicio, tamanho e GUID)");
    const fat32::PartitionInfo& np = after[na - 1];
    CHECK(kstd::streq(np.name, "GiraOS Data") && np.start_lba == a.gap.start && np.sector_count == a.gap.sectors && memcmp(np.type_guid, fat32::GUID_BASIC_DATA, 16) == 0,
          "dual: nova particao \"GiraOS Data\" exatamente no espaco livre");
    CHECK(region_crc(*d, WIN_START, 64) == win_crc, "dual: setores do Windows (NTFS) byte a byte iguais");

    fat32::Volume ev{};
    bool m = ev.open(d, ESP_START);
    char path[48] = "EFI/GiraOS/"; kstd::strcat_safe(path, installer::native_boot_file(), sizeof(path));
    static char wb[64]; size_t got = 0;
    CHECK(m && ev.read_file("EFI/Microsoft/Boot/bootmgfw.efi", wb, sizeof(wb), got) && got == 33 && kstd::starts_with(wb, "MZ-Windows"), "dual: bootmgfw.efi do Windows preservado");
    CHECK(m && ev.exists(path) && !ev.exists("EFI/BOOT"), "dual: carregador so em \\EFI\\GiraOS (\\EFI\\BOOT nao foi criado)");
    static char cfg[1024]; got = 0;
    bool rc = m && ev.read_file("EFI/GiraOS/giraos.cfg", cfg, sizeof(cfg) - 1, got);
    cfg[got] = 0;
    char dl[48] = "dados="; kstd::strcat_safe(dl, r.data_guid, sizeof(dl));
    CHECK(rc && kstd::contains(cfg, "dualboot=1") && kstd::contains(cfg, dl) && kstd::contains(cfg, "nome=Ana Souza") && kstd::contains(cfg, "usuario=ana") &&
          kstd::contains(cfg, "hostname=inspiron-5558") && kstd::contains(cfg, "fuso=-180") && kstd::contains(cfg, "senha=pbkdf2-sha256$1000$"),
          "dual: giraos.cfg com dualboot, dados=GUID, conta, fuso e senha PBKDF2");
    CHECK(!kstd::contains(cfg, "Senha-Forte"), "dual: senha em texto nunca vai para o disco");
    fat32::Volume dv{};
    static const char retained_data[] = "user-data-survives-reinstall";
    bool data_seeded = dv.open(d, np.start_lba) && dv.exists("giraos_disk") &&
                       dv.write_file("giraos_disk/userdata.txt", retained_data, sizeof(retained_data));
    CHECK(data_seeded, "dual: particao de dados FAT32 com giraos_disk/ e arquivo persistente de usuario");
    // Entrada de boot aponta para a ESP certa
    const uint8_t* hd = nv.opt + 6 + 7 * 2;
    CHECK(fat32::rd32(hd + 4) == 1 && fat32::rd64(hd + 8) == ESP_START && fat32::rd64(hd + 16) == ESP_SECTORS && memcmp(hd + 24, before[0].unique_guid, 16) == 0,
          "dual: Boot#### aponta HD(1) = ESP do Windows pelo GUID");
    // Reinstalar no mesmo disco: reutiliza GiraOS Data, sem nova GPT nem formatacao.
    const uint32_t gpt_primary_crc = region_crc(*d, 1, 33);
    const uint32_t gpt_backup_crc = region_crc(*d, d->sector_count - 33, 33);
    dualboot::Result r2 = dualboot::install_alongside(opt, nullptr, nullptr, nullptr, nullptr, MIN);
    CHECK(r2.ok && r2.verified && !r2.gpt_added && !r2.data_formatted &&
          r2.data_index == r.data_index && kstd::streq(r2.data_guid, r.data_guid) &&
          region_crc(*d, 1, 33) == gpt_primary_crc &&
          region_crc(*d, d->sector_count - 33, 33) == gpt_backup_crc,
          "dual: reinstalacao reutiliza a particao e preserva GPT primaria/backup");
    char retained_buf[64]{};
    size_t retained_n = 0;
    fat32::Volume dv_after{};
    bool data_preserved = dv_after.open(d, np.start_lba) &&
                          dv_after.read_file("giraos_disk/userdata.txt", retained_buf, sizeof(retained_buf), retained_n) &&
                          retained_n == sizeof(retained_data) &&
                          memcmp(retained_buf, retained_data, sizeof(retained_data)) == 0;
    CHECK(data_preserved, "dual: reinstalacao preserva arquivo de usuario na particao GiraOS Data");
    // Sobreposicao recusada
    dualboot::Gpt g{};
    CHECK(dualboot::gpt_load(*d, g) && dualboot::gpt_add(*d, g, WIN_START + 10, 4096, fat32::GUID_BASIC_DATA, "x", nullptr) < 0, "dual: entrada sobreposta e recusada");
    g.release();
    if (payload) kfree(payload);
    block::manager().reset();
    rd.release();
}

inline InputEvent ch(uint32_t cp) { InputEvent e; e.type = InputEvent::Type::KEY; e.key = Key::CHAR; e.cp = cp; return e; }
inline InputEvent k(Key key) { InputEvent e; e.type = InputEvent::Type::KEY; e.key = key; return e; }
inline void type(InstallerApp& app, const char* s) { while (*s) { uint32_t cp = 0; int n = 1; uint8_t c = static_cast<uint8_t>(*s); if (c < 0x80) cp = c; else if ((c & 0xE0) == 0xC0) { cp = ((c & 0x1Fu) << 6) | (static_cast<uint8_t>(s[1]) & 0x3Fu); n = 2; } app.key(ch(cp)); s += n; } }

inline void test_gui_flow() {
    static InstallerApp app;     // ~40 KiB: fora da pilha
    app.init_once();
    app.body_ = {0, 0, 980, 620};
    app.dual_min_sectors_ = 65536;
    using A = InstallerApp;
    CHECK(app.step_ == A::S_WELCOME, "gui: comeca nas boas-vindas");
    app.click(A::C_NEXT, 0, 0);
    CHECK(app.step_ == A::S_REGION, "gui: boas-vindas -> regiao");
    app.click(A::C_ZONE_BASE + 2, 0, 0);
    CHECK(app.zone_ == 2, "gui: escolhe fuso de Manaus");
    app.click(A::C_NEXT, 0, 0);
    CHECK(app.step_ == A::S_ACCOUNT && app.focus_ == A::F_NAME, "gui: regiao -> conta, foco no nome");
    app.click(A::C_NEXT, 0, 0);
    CHECK(app.step_ == A::S_ACCOUNT, "gui: sem nome nao avanca");
    type(app, "Ana Souza");
    CHECK(kstd::streq(app.f_[A::F_USER].buf, "ana") && kstd::streq(app.f_[A::F_HOST].buf, "ana-pc"), "gui: usuario e computador sugeridos ao digitar o nome");
    app.click(static_cast<int32_t>(A::C_FIELD_BASE) + static_cast<int32_t>(A::F_PW), 0, 0);
    type(app, "123456");
    const char* why = nullptr;
    CHECK(!app.account_ok(&why) && why && kstd::contains(why, "fraca"), "gui: senha muito fraca bloqueia");
    for (int i = 0; i < 6; ++i) app.key(k(Key::BACKSPACE));
    type(app, "Gira#Ceu-Azul-77");
    app.key(k(Key::TAB));
    type(app, "Gira#Ceu-Azul-7");
    CHECK(!app.account_ok(&why) && kstd::contains(why, "conferem"), "gui: confirmacao diferente bloqueia");
    type(app, "7");
    CHECK(app.account_ok() && app.strength_.level >= instacc::Level::FORTE, "gui: senha forte e confirmada libera");
    app.key(k(Key::ESC));
    app.click(A::C_NEXT, 0, 0);
    CHECK(app.step_ == A::S_DISK, "gui: conta -> disco");

    block::RamDisk rd{};
    int idx = -1;
    bool ok = make_windows_disk(rd, idx);
    constexpr size_t PSZ = 64 * 1024;
    uint8_t* payload = make_payload(PSZ);
    installer::BootImage saved = installer::boot_image();
    installer::boot_image() = {payload, PSZ};
    app.click(A::C_RESCAN, 0, 0);
    app.click(A::C_INST_DUAL, 0, 0);
    CHECK(ok && app.ndisks_ == 1 && app.mode_ == A::Mode::ALONGSIDE && app.dual_.possible(), "gui: modo dual boot acha espaco livre no disco");
    app.click(A::C_NEXT, 0, 0);
    CHECK(app.step_ == A::S_SUMMARY && app.precheck_.ok, "gui: disco -> resumo com pre-checagem ok");

    app.set_goose(true);
    app.tick(1000);
    app.click(A::C_INSTALL_NOW, 0, 0);
    CHECK(app.step_ == A::S_PROGRESS && app.busy(), "gui: instalar inicia as fases");
    uint32_t honks = app.goose_.honk_count;
    app.click(A::C_GOOSE, 0, 0);
    CHECK(app.goose_.honk_count == honks, "gui: durante a gravacao o ganso nao recebe cliques");
    app.tick(1100);
    CHECK(app.goose_.st == Companion::SLEEP && app.prank_ == A::Prank::NONE && app.steal_dx_ == 0, "gui: ganso dorme e nao rouba nada enquanto grava");
    for (int i = 0; i < 6 && app.busy(); ++i) app.tick(1200 + static_cast<uint64_t>(i) * 16);
    CHECK(app.step_ == A::S_DONE && app.outcome_.ok, "gui: instalacao dual boot concluida pela GUI");
    CHECK(app.f_[A::F_PW].len == 0 && app.f_[A::F_PW].buf[0] == 0 && app.f_[A::F_PW2].buf[3] == 0, "gui: senha apagada da memoria ao terminar");
    CHECK(kstd::contains(app.summary_buf_, "Windows preservado") && app.nlog_ >= 5, "gui: resumo do dual boot e registro detalhado");
    CHECK(app.opt_.tz_min == -240 && kstd::starts_with(app.opt_.pw_record, "pbkdf2-sha256$310000$") && pbkdf2::verify("Gira#Ceu-Azul-77", app.opt_.pw_record),
          "gui: fuso de Manaus e senha PBKDF2 (310 mil iteracoes) verificavel");

    // Travessura do botao: so nas 3 primeiras etapas; fora delas e devolvido.
    app.step_ = A::S_WELCOME; app.phase_ = A::Phase::IDLE;
    app.next_btn_ = {700, 560, 160, 32};
    app.prank_ = A::Prank::STEAL_HOLD; app.steal_dx_ = -170; app.prank_t0_ = 2000;
    app.tick(2100);
    CHECK(app.prank_ == A::Prank::STEAL_HOLD && app.steal_dx_ < -100, "gui: ganso segura o botao Continuar");
    app.click(A::C_GOOSE, 0, 0);
    CHECK(app.prank_ == A::Prank::NONE, "gui: cutucar o ganso devolve o botao");
    for (int i = 0; i < 200; ++i) app.tick(2200 + static_cast<uint64_t>(i) * 16);
    CHECK(app.steal_dx_ == 0, "gui: botao volta por mola amortecida ate repousar");
    app.prank_ = A::Prank::STEAL_DRAG; app.step_ = A::S_SUMMARY; app.next_prank_ms_ = 1ull << 40;
    app.tick(6000);
    CHECK(app.prank_ == A::Prank::NONE, "gui: no resumo o ganso larga o botao na hora");

    installer::boot_image() = saved;
    if (payload) kfree(payload);
    block::manager().reset();
    rd.release();
}

// Regressao (achado no QEMU): pendrive FAT sem tabela + SSD com Windows. Sem identidade do
// firmware, o disco de boot tem de ser o pendrive — nunca a ESP do Windows.
inline void test_boot_detection() {
    block::RamDisk win{}, usb{};
    int wi = -1;
    bool ok = make_windows_disk(win, wi);
    ok = ok && usb.init(81920, 512);
    int ui = block::manager().register_device("sata0", "QEMU HARDDISK", "USB1", block::BusType::USB_MSC, 512, usb.sectors, false, false, true,
                                              &usb, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    uint8_t bpb[512]{};
    bpb[0] = 0xEB; bpb[1] = 0x3C; bpb[2] = 0x90; memcpy(bpb + 3, "mkfs.fat", 8);
    fat32::wr16(bpb + 11, 512); bpb[13] = 4; fat32::wr16(bpb + 14, 4); bpb[16] = 2; fat32::wr16(bpb + 19, 0); fat32::wr32(bpb + 32, 81920);
    memcpy(bpb + 54, "FAT16   ", 8); bpb[510] = 0x55; bpb[511] = 0xAA;
    block::Device* ud = block::manager().get(ui);
    ok = ok && ud && ud->write(0, 1, bpb);
    CHECK(ok, "boot: SSD com Windows + pendrive FAT16 superfloppy");
    fat32::auto_mount_native_boot(fat32::BootPartId{});
    CHECK(block::manager().boot_device() == ud, "boot: sem identidade do firmware o pendrive e o disco de boot (nao a ESP do Windows)");
    int idx[8]; int n = block::manager().list_install_targets(idx, 8);
    CHECK(n == 1 && idx[0] == wi, "boot: so o SSD e oferecido para instalar; o pendrive nao");
    // So o disco do Windows: nunca vira disco de boot por sondagem
    block::manager().reset();
    wi = block::manager().register_device("nvme0", "SSD", "W", block::BusType::NVME, 512, win.sectors, false, false, true,
                                          &win, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    block::manager().set_boot_device(-1);
    CHECK(!fat32::auto_mount_native_boot(fat32::BootPartId{}) && block::manager().boot_device() == nullptr, "boot: ESP com bootmgfw.efi nunca e adotada por sondagem");
    block::manager().reset();
    win.release(); usb.release();
}

inline void test_installer26() {
    test_boot_detection();
    test_pbkdf2();
    test_strength();
    test_account();
    test_gap_and_option();
    test_dualboot_install();
    test_gui_flow();
}

} // namespace inst26test
