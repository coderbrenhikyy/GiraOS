// Harness de auditoria do instalador v1.8 (independente da suite oficial).
// Usa o codigo REAL de kernel/installer.hpp e kernel/fat32_rw.hpp sobre imagens
// de disco mapeadas em arquivo (mmap), para depois validar com fsck.fat/mtools/sgdisk.
#include "../kernel/kernel.hpp"
#include "../arch/host/hal_host.hpp"
#include <cstring>
#include <csignal>
#include <unistd.h>
#include "../kernel/block.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/installer.hpp"
extern "C" {
void* malloc(size_t);
int   printf(const char*, ...);
int   snprintf(char*, size_t, const char*, ...);
void* audit_map(const char* path, unsigned long long sz, int fill, int* fd_out);
void exit(int);  // [S-12] saida de emergencia do harness
void  audit_unmap(void* p, unsigned long long sz, int fd);
void  audit_unlink(const char* path);
void* audit_map_existing(const char* path, unsigned long long sz, int* fd_out);
void* audit_read_file(const char* path, unsigned long long* sz);
unsigned long long audit_file_size(const char* path);
}

static const char* OUT = "audit_out";
static int g_fail = 0, g_pass = 0;

// "BUG" = o defeito foi reproduzido; "OK" = comportamento correto.
static void report(bool bug, const char* id, const char* msg) {
    printf("[%s] %s: %s\n", bug ? "BUG" : "OK ", id, msg);
    if (bug) ++g_fail; else ++g_pass;
}

struct Img {
    uint8_t* p = nullptr; uint64_t bytes = 0; int fd = -1;
    block::RamDisk rd{};
    bool open(const char* name, uint64_t sz, int fill = -1) {
        char path[256]; snprintf(path, sizeof path, "%s/%s", OUT, name);
        p = static_cast<uint8_t*>(audit_map(path, sz, fill, &fd));
        // [S-12] todos os ~20 call sites ignoram o retorno de open() e usam
        // im.p sem checar; sem audit_out/ ou sem espaco, im.p era nulo e o
        // audit morria com SEGV em memcmp(im.p + 512, ...) (linha 146).
        // Falhar rapido com mensagem clara, em vez de segfault.
        if (!p) { printf("installer_audit: nao foi possivel criar %s (%llu bytes); crie o diretorio %s e libere espaco em disco\n", path, static_cast<unsigned long long>(sz), OUT); exit(2); }
        if (!p) return false;
        bytes = sz;
        rd.attach_external(p, sz / 512, 512);
        return true;
    }
    void close() { if (p) audit_unmap(p, bytes, fd); p = nullptr; fd = -1; }
};

static int reg(Img& im, const char* name, block::BusType bus, bool removable, uint32_t secb = 512) {
    return block::manager().register_device(name, "Disco Auditoria", "SN", bus, secb,
        im.rd.sectors * 512 / secb, removable, false, false,
        &im.rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
}

static bool is_pe_x64(const uint8_t* d, size_t n) {
    if (n < 0x40 || d[0] != 'M' || d[1] != 'Z') return false;
    uint32_t lfa = fat32::rd32(d + 0x3C);
    if (lfa + 6 > n) return false;
    return memcmp(d + lfa, "PE\0\0", 4) == 0 && fat32::rd16(d + lfa + 4) == 0x8664;
}

// Dispositivo com falha de escrita programavel (simula queda de energia / erro de I/O).
struct FlakyCtx { block::RamDisk* rd; int64_t writes_left; };
static bool flaky_wr(void* c, uint64_t lba, uint32_t n, const void* b) {
    auto* f = static_cast<FlakyCtx*>(c);
    if (f->writes_left == 0) return false;
    if (f->writes_left > 0) --f->writes_left;
    return block::RamDisk::wr_cb(f->rd, lba, n, b);
}
static bool flaky_rd(void* c, uint64_t lba, uint32_t n, void* b) { return block::RamDisk::rd_cb(static_cast<FlakyCtx*>(c)->rd, lba, n, b); }

static OmniFS g_fs{};

// PE32+ minimo valido (MZ, PE, AMD64, PE32+, subsistema 10 = aplicacao EFI) para os cenarios
// que precisam de uma instalacao bem-sucedida; o resto do arquivo e preenchimento deterministico.
static uint8_t g_pe[96 * 1024];
static const uint8_t* valid_pe() {
    for (size_t i = 0; i < sizeof g_pe; ++i) g_pe[i] = static_cast<uint8_t>(i * 131 + 17);
    memset(g_pe, 0, 0x200);
    g_pe[0] = 'M'; g_pe[1] = 'Z'; fat32::wr32(g_pe + 0x3C, 0x80);
    memcpy(g_pe + 0x80, "PE\0\0", 4); fat32::wr16(g_pe + 0x84, 0x8664);
    fat32::wr16(g_pe + 0x80 + 24, 0x20B); fat32::wr16(g_pe + 0x80 + 24 + 68, 10);
    return g_pe;
}

static int phase2(const char* img_name) {
    // Reabre uma imagem alterada por outra ferramenta (mtools) e grava um arquivo novo pelo GiraOS.
    char msg[1024];
    Img im; char path[256]; snprintf(path, sizeof path, "%s", img_name);
    int fd = -1; uint64_t sz = audit_file_size(path);
    im.p = static_cast<uint8_t*>(audit_map_existing(path, sz, &fd)); im.fd = fd; im.bytes = sz;
    if (!im.p) { printf("nao abriu %s\n", path); return 1; }
    im.rd.attach_external(im.p, sz / 512, 512);
    block::manager().reset();
    int idx = reg(im, "nvme0", block::BusType::NVME, false);
    block::Device* d = block::manager().get(idx);
    fat32::Volume v{}; v.open(d, 2048);
    int before = 0; v.list_dir("disco", [&](const fat32::DirEntryInfo&) { ++before; });
    static uint8_t nb[128 * 1024]; memset(nb, 'N', sizeof nb);
    bool w = v.write_file("disco/novo.bin", nb, sizeof nb);
    d->flush();
    fat32::Volume v2{}; v2.open(d, 2048);
    int root_n = 0; char names[400] = "";
    v2.list_dir("", [&](const fat32::DirEntryInfo& e) { ++root_n; kstd::strcat_safe(names, e.name, sizeof names); kstd::strcat_safe(names, " ", sizeof names); });
    fat32::DirEntryInfo st{};
    bool efi = v2.stat_file("EFI/BOOT/BOOTX64.EFI", st);
    bool cfg = v2.stat_file("giraos.cfg", st);
    int after = 0; v2.list_dir("disco", [&](const fat32::DirEntryInfo&) { ++after; });
    snprintf(msg, sizeof msg, "write_file(novo.bin)=%d; raiz agora tem %d entradas [%s]; EFI/BOOT/BOOTX64.EFI encontrado=%d; giraos.cfg=%d; disco/: %d -> %d entradas",
             w, root_n, names, efi, cfg, before, after);
    report(!efi || !cfg, "T3b gravacao apos outro SO liberar espaco corrompe o diretorio raiz", msg);
    audit_unmap(im.p, sz, fd);
    return 0;
}

int main(int argc, char** argv) {
    // [SEGURANCA-v2.2 2026-12-06] S-12 (camada 3): mesmo com a pre-checagem
    // de espaco em audit_map(), uma escrita posterior numa imagem esparsa
    // (fill < 0, ex.: T11) ou numa condicao de corrida pode gerar SIGBUS se
    // o disco encher no meio do teste. Sem handler, o processo morre com o
    // sinal e nenhum diagnostico aparece; com ele, a morte vira uma saida
    // limpa (codigo 2, o mesmo de "nao foi possivel criar a imagem") com
    // mensagem em stderr. O handler so usa chamadas seguras para sinais
    // (write/_exit) e nao retorna.
    {
        struct sigaction sa;
        sa.sa_handler = [](int) {
            static const char msg[] = "installer_audit: SIGBUS ao escrever na imagem (disco cheio ou arquivo truncado); abortando com codigo 2\n";
            (void)!write(2, msg, sizeof(msg) - 1);
            _exit(2);
        };
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        sigaction(SIGBUS, &sa, nullptr);
    }
    static void* arena = malloc(1024ULL << 20);
    kheap().init(arena, 1024ULL << 20);
    if (argc >= 3 && kstd::streq(argv[1], "phase2")) return phase2(argv[2]);
    if (argc >= 3 && kstd::streq(argv[1], "install")) {
        // install <nome.img> [payload.efi]: instala com o codigo real (GUI usa fs=OmniFS, sem payload)
        Img im; im.open(argv[2], 256ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = false;
        unsigned long long psz = 0;
        if (argc >= 4) { o.custom_efi_payload = audit_read_file(argv[3], &psz); o.custom_efi_size = psz; }
        else { BootInfo bi{}; g_fs.init(bi, "x86_64", "NVMe"); }
        auto r = installer::install_to_disk(o, argc >= 4 ? nullptr : &g_fs);
        block::manager().get(idx)->flush();
        printf("install %s: ok=%d sha256_verified=%d efi_bytes=%llu msg=\"%s\"\n", argv[2], r.ok, r.sha256_verified,
               static_cast<unsigned long long>(r.bytes_written), r.error);
        im.close();
        return 0;
    }
    char msg[1024];

    // ---------- T1: instalacao sem payload EFI (caminho padrao da GUI) ----------
    {
        Img im; im.open("t1_stub.img", 64ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = false;
        auto r = installer::install_to_disk(o, nullptr);
        fat32::Volume v{}; v.open(block::manager().get(idx), 2048);
        uint8_t buf[256]{}; size_t got = 0; v.read_file("EFI/BOOT/BOOTX64.EFI", buf, sizeof buf, got);
        snprintf(msg, sizeof msg, "sem OmniFS: ok=%d sha256_verified=%d, BOOTX64.EFI=%zu bytes, PE x64 valido=%d, conteudo=\"%.*s\"",
                 r.ok, r.sha256_verified, got, is_pe_x64(buf, got), static_cast<int>(got > 4 ? got - 4 : 0), buf + 4);
        kstd::strcat_safe(msg, r.ok ? "" : " [instalacao recusada antes de gravar]", sizeof msg);
        if (!r.ok) { snprintf(msg + kstd::strlen(msg), sizeof msg - kstd::strlen(msg), " erro=\"%s\"; setor GPT (LBA1) gravado=%d", r.error, memcmp(im.p + 512, "EFI PART", 8) == 0); }
        report(r.ok && !is_pe_x64(buf, got), "T1a instalacao reporta sucesso com BOOTX64.EFI invalido", msg);
        im.close();
    }
    {
        Img im; im.open("t1_omnifs.img", 64ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        BootInfo bi{}; g_fs.init(bi, "x86_64", "NVMe");
        installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = false;
        auto r = installer::install_to_disk(o, &g_fs);
        fat32::Volume v{}; v.open(block::manager().get(idx), 2048);
        uint8_t buf[256]{}; size_t got = 0; v.read_file("EFI/BOOT/BOOTX64.EFI", buf, sizeof buf - 1, got);
        snprintf(msg, sizeof msg, "com OmniFS real: ok=%d, BOOTX64.EFI=%zu bytes, PE valido=%d, conteudo=\"%s\"",
                 r.ok, got, is_pe_x64(buf, got), reinterpret_cast<char*>(buf));
        if (!r.ok) snprintf(msg + kstd::strlen(msg), sizeof msg - kstd::strlen(msg), " erro=\"%s\"; GPT gravada=%d", r.error, memcmp(im.p + 512, "EFI PART", 8) == 0);
        report(r.ok && !is_pe_x64(buf, got), "T1b BOOTX64.EFI recebe o texto de giraos.bin", msg);
        im.close();
    }

    // ---------- T2: tamanho da FAT x numero de clusters ----------
    const uint64_t sizes_mib[] = {36, 100, 600, 4096};
    for (uint64_t mib : sizes_mib) {
        char nm[64]; snprintf(nm, sizeof nm, "t2_fat_%lluM.img", static_cast<unsigned long long>(mib));
        Img im; im.open(nm, mib << 20);
        block::manager().reset();
        int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
        block::Device* d = block::manager().get(idx);
        bool fok = fat32::format_fat32(*d, 0, d->sector_count, "AUDIT");
        uint8_t b[512]; d->read(0, 1, b);
        if (!fok) { snprintf(msg, sizeof msg, "%llu MiB: format_fat32 recusou", static_cast<unsigned long long>(mib)); report(false, "T2 FAT subdimensionada", msg); im.close(); continue; }
        d->flush();
        uint32_t spc = b[13], rsv = fat32::rd16(b + 14), fatsz = fat32::rd32(b + 36), tot = fat32::rd32(b + 32);
        uint32_t clusters = (tot - rsv - 2 * fatsz) / spc;
        uint64_t cap = static_cast<uint64_t>(fatsz) * 128;
        snprintf(msg, sizeof msg, "%llu MiB: spc=%u fatsz=%u setores -> FAT comporta %llu entradas, volume tem %u clusters (+2) => %.0f%% coberto",
                 static_cast<unsigned long long>(mib), spc, fatsz, static_cast<unsigned long long>(cap), clusters, 100.0 * cap / (clusters + 2.0));
        report(cap < clusters + 2ULL, "T2 FAT subdimensionada", msg);
        im.close();
    }

    // ---------- T3: encher o volume do teste oficial (36 MiB) ----------
    static const uint64_t t3sizes[] = {36ULL, 48ULL};
    for (uint64_t t3mib : t3sizes) {
        char t3n[40]; snprintf(t3n, sizeof t3n, "t3_fill%llu.img", (unsigned long long)t3mib);
        Img im; im.open(t3n, t3mib << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = false;
        const uint8_t* efi = valid_pe(); constexpr size_t EFISZ = sizeof g_pe;
        o.custom_efi_payload = efi; o.custom_efi_size = EFISZ;
        auto r = installer::install_to_disk(o, nullptr);
        block::Device* d = block::manager().get(idx);
        if (!r.ok) {
            snprintf(msg, sizeof msg, "%llu MiB: instalacao recusada: \"%s\"", (unsigned long long)t3mib, r.error);
            report(false, "T3 corrupcao silenciosa ao passar de ~50% de uso", msg); im.close(); continue;
        }
        fat32::Volume v{}; v.open(d, 2048);
        // 400 arquivos de 64 KiB = 25 MiB (~ 75% de uma ESP de 34 MiB)
        constexpr int N = 400; constexpr size_t SZ = 64 * 1024;
        static uint8_t data[SZ];
        int wrote = 0;
        for (int i = 0; i < N; ++i) {
            for (size_t k = 0; k < SZ; ++k) data[k] = static_cast<uint8_t>((k * 7 + i * 13) ^ (k >> 8));
            char p[64]; snprintf(p, sizeof p, "disco/f%03d.bin", i);
            if (v.write_file(p, data, SZ)) ++wrote; else break;
        }
        d->flush();
        // Remonta e confere tudo
        fat32::Volume v2{}; bool mo = v2.open(d, 2048);
        int bad = 0, missing = 0;
        static uint8_t rb[SZ];
        for (int i = 0; i < wrote; ++i) {
            for (size_t k = 0; k < SZ; ++k) data[k] = static_cast<uint8_t>((k * 7 + i * 13) ^ (k >> 8));
            char p[64]; snprintf(p, sizeof p, "disco/f%03d.bin", i);
            size_t got = 0;
            if (!v2.read_file(p, rb, SZ, got)) { ++missing; continue; }
            if (got != SZ || memcmp(rb, data, SZ) != 0) ++bad;
        }
        size_t eg = 0; static uint8_t efirb[EFISZ];
        bool efi_ok = v2.read_file("EFI/BOOT/BOOTX64.EFI", efirb, sizeof efirb, eg) && eg == EFISZ && memcmp(efirb, efi, EFISZ) == 0;
        char cfg[256]{}; size_t cg = 0; bool cfg_ok = v2.read_file("giraos.cfg", cfg, 255, cg) && cg > 10;
        snprintf(msg, sizeof msg, "%llu MiB: install ok=%d; gravados %d/%d arquivos de 64 KiB (write_file retornou true); remontagem=%d; "
                 "ilegiveis=%d, conteudo divergente=%d; BOOTX64.EFI intacto=%d; giraos.cfg legivel=%d",
                 (unsigned long long)t3mib, r.ok, wrote, N, mo, missing, bad, efi_ok, cfg_ok);
        report(missing + bad > 0 || !efi_ok || !cfg_ok || wrote < 300 * static_cast<int>(t3mib) / 48, "T3 corrupcao/\"disco cheio\" falso ao passar de ~50% de uso", msg);
        im.close();
    }

    // ---------- T4: disco previamente usado (lixo na FAT alem dos 512 primeiros setores) ----------
    {
        Img im; im.open("t4_dirty600.img", 600ULL << 20, 7);
        block::manager().reset();
        int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
        block::Device* d = block::manager().get(idx);
        fat32::format_fat32(*d, 0, d->sector_count, "DIRTY");
        uint8_t b[512]; d->read(0, 1, b);
        uint32_t fatsz = fat32::rd32(b + 36);
        uint32_t nz = 0;
        for (uint32_t s = 512; s < fatsz; ++s) { d->read(32 + s, 1, b); bool z = true; for (int k = 0; k < 512; ++k) if (b[k]) { z = false; break; } if (!z) ++nz; }
        snprintf(msg, sizeof msg, "fatsz=%u; setores da FAT1 apos o 512o ainda com lixo: %u de %u", fatsz, nz, fatsz > 512 ? fatsz - 512 : 0);
        report(nz > 0, "T4 FAT nao zerada por inteiro", msg);
        d->flush();
        im.close();
    }

    // ---------- T5: falha de escrita no meio de uma sobrescrita ----------
    {
        Img im; im.open("t5_overwrite.img", 36ULL << 20);
        block::manager().reset();
        FlakyCtx fc{&im.rd, -1};
        int idx = block::manager().register_device("nvme0", "Flaky", "SN", block::BusType::NVME, 512, im.rd.sectors,
                                                   false, false, false, &fc, flaky_rd, flaky_wr, block::RamDisk::fl_cb);
        block::Device* d = block::manager().get(idx);
        fat32::format_fat32(*d, 0, d->sector_count, "FLAKY");
        fat32::Volume v{}; v.open(d, 0);
        static uint8_t oldd[40000], newd[40000];
        for (size_t k = 0; k < sizeof oldd; ++k) { oldd[k] = static_cast<uint8_t>('A' + k % 26); newd[k] = static_cast<uint8_t>('a' + k % 26); }
        v.write_file("importante.txt", oldd, sizeof oldd);
        d->flush();
        fc.writes_left = 3; // a energia "cai" apos 3 escritas fisicas
        bool w = v.write_file("importante.txt", newd, sizeof newd);
        d->flush();
        fc.writes_left = -1;
        d->cache.invalidate();
        fat32::Volume v2{}; v2.open(d, 0);
        static uint8_t rb[40000]; size_t got = 0;
        bool rr = v2.read_file("importante.txt", rb, sizeof rb, got);
        bool is_old = rr && got == sizeof oldd && memcmp(rb, oldd, got) == 0;
        bool is_new = rr && got == sizeof newd && memcmp(rb, newd, got) == 0;
        // segunda tentativa: o que acontece se outro arquivo for gravado depois?
        static uint8_t other[40000]; memset(other, 'Z', sizeof other);
        v2.write_file("outro.txt", other, sizeof other);
        got = 0; v2.read_file("importante.txt", rb, sizeof rb, got);
        bool hijacked = got > 0 && rb[0] == 'Z';
        snprintf(msg, sizeof msg, "write_file=%d; depois da falha o arquivo e: antigo=%d novo=%d (nenhum dos dois=%d); "
                 "apos gravar outro.txt, importante.txt passa a conter 'ZZZ...'=%d", w, is_old, is_new, !is_old && !is_new, hijacked);
        report(!is_old && !is_new, "T5 sobrescrita nao atomica perde o arquivo original", msg);
        im.close();
    }

    // ---------- T5c: queda de energia em CADA ponto possivel da sobrescrita ----------
    {
        Img im; im.open("t5c_sweep.img", 40ULL << 20);
        static uint8_t oldd[40000], newd[40000], rb[40000];
        for (size_t k = 0; k < sizeof oldd; ++k) { oldd[k] = static_cast<uint8_t>('A' + k % 26); newd[k] = static_cast<uint8_t>('a' + k % 26); }
        int points = 0, lost = 0, as_old = 0, as_new = 0, first_lost = -1;
        for (int cut = 0; cut < 400; ++cut) {
            block::manager().reset();
            FlakyCtx fc{&im.rd, -1};
            int idx = block::manager().register_device("nvme0", "Flaky", "SN", block::BusType::NVME, 512, im.rd.sectors,
                                                       false, false, false, &fc, flaky_rd, flaky_wr, block::RamDisk::fl_cb);
            block::Device* d = block::manager().get(idx);
            if (!fat32::format_fat32(*d, 0, d->sector_count, "SWEEP")) break;
            d->flush();
            fat32::Volume v{}; v.open(d, 0);
            v.write_file("importante.txt", oldd, sizeof oldd);
            d->flush();
            fc.writes_left = cut;
            bool w = v.write_file("importante.txt", newd, sizeof newd);
            d->flush();
            fc.writes_left = -1;
            d->cache.invalidate();                    // o que estava so no cache se perde
            fat32::Volume v2{}; v2.open(d, 0);
            size_t got = 0; bool rr = v2.read_file("importante.txt", rb, sizeof rb, got);
            bool is_old = rr && got == sizeof oldd && memcmp(rb, oldd, got) == 0;
            bool is_new = rr && got == sizeof newd && memcmp(rb, newd, got) == 0;
            ++points; if (is_old) ++as_old; else if (is_new) ++as_new; else { ++lost; if (first_lost < 0) first_lost = cut; }
            if (w) break;                             // passou do ultimo ponto de escrita
        }
        snprintf(msg, sizeof msg, "%d pontos de corte testados: arquivo antigo=%d, novo=%d, perdido/misturado=%d (primeiro corte com perda: %d)",
                 points, as_old, as_new, lost, first_lost);
        report(lost > 0, "T5c sobrescrita nao atomica sob queda de energia", msg);
        im.close();
    }

    // ---------- T5b: disco cheio durante sobrescrita (sem erro de I/O) ----------
    {
        Img im; im.open("t5b_full.img", 40ULL << 20);
        block::manager().reset();
        int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
        block::Device* d = block::manager().get(idx);
        fat32::format_fat32(*d, 0, d->sector_count, "FULL");
        fat32::Volume v{}; v.open(d, 0);
        static uint8_t a[2048]; memset(a, 'A', sizeof a);
        v.write_file("doc.txt", a, sizeof a);
        // Arquivo grande o bastante para nao caber
        static uint8_t big[64ULL << 20]; memset(big, 'B', sizeof big);
        bool w = v.write_file("doc.txt", big, 48ULL << 20);
        static uint8_t rb[4096]; size_t got = 0;
        bool rr = v.read_file("doc.txt", rb, sizeof rb, got);
        bool intact = rr && got == sizeof a && memcmp(rb, a, got) == 0;
        fat32::DirEntryInfo st{}; v.stat_file("doc.txt", st);
        static uint8_t z[8192]; memset(z, 'Z', sizeof z);
        v.write_file("outro.txt", z, sizeof z);
        got = 0; v.read_file("doc.txt", rb, sizeof rb, got);
        bool hij = got > 0 && rb[0] == 'Z';
        snprintf(msg, sizeof msg, "write_file(48 MiB num volume de 40 MiB)=%d; doc.txt original intacto=%d (entrada aponta p/ cluster %u, agora livre); "
                 "apos gravar outro.txt, doc.txt passa a mostrar o conteudo de outro.txt=%d", w, intact, st.first_cluster, hij);
        report(!intact, "T5b falta de espaco destroi o arquivo existente", msg);
        im.close();
    }

    // ---------- T6: nomes 8.3 duplicados e UTF-8 ----------
    {
        Img im; im.open("t6_names.img", 36ULL << 20);
        block::manager().reset();
        int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
        block::Device* d = block::manager().get(idx);
        fat32::format_fat32(*d, 0, d->sector_count, "NOMES");
        fat32::Volume v{}; v.open(d, 0);
        v.write_file("relatorio_janeiro.txt", "jan", 3);
        v.write_file("relatorio_fevereiro.txt", "fev", 3);
        v.write_file("m\xC3\xBAsica.mp3", "v1", 2);
        v.write_file("m\xC3\xBAsica.mp3", "v2", 2);
        fat32::DirEntryInfo st{};
        bool found = v.stat_file("m\xC3\xBAsica.mp3", st);
        int n_mus = 0; char names[512] = "";
        v.list_dir("", [&](const fat32::DirEntryInfo& e) {
            if (e.name[0] == 'm' || e.name[0] == 'M') ++n_mus;
            kstd::strcat_safe(names, e.name, sizeof names); kstd::strcat_safe(names, " | ", sizeof names);
        });
        d->flush();
        snprintf(msg, sizeof msg, "stat_file(\"musica.mp3\" com acento) encontrou=%d; entradas \"m*\" apos 2 gravacoes=%d; listagem: %s",
                 found, n_mus, names);
        report(!found || n_mus > 1, "T6 arquivo com acento nao e reencontrado e duplica", msg);
        im.close();
    }

    // ---------- T7: alvo de instalacao inclui o pendrive de boot ----------
    {
        Img a, b; a.open("t7_usb.img", 64ULL << 20); b.open("t7_nvme.img", 64ULL << 20);
        block::manager().reset();
        int iu = reg(a, "usb0", block::BusType::USB_MSC, true);
        reg(b, "nvme0", block::BusType::NVME, false);
        block::manager().set_boot_device(iu);
        installer::DiskSummary ls[4]{};
        int n = installer::scan_disks(ls, 4);
        bool usb_listed = false; for (int i = 0; i < n; ++i) if (ls[i].block_idx == iu) usb_listed = true;
        snprintf(msg, sizeof msg, "%d alvos listados; pendrive removivel DE BOOT (usb0) aparece como alvo=%d, primeiro da lista=%s",
                 n, usb_listed, n ? ls[0].name : "-");
        report(usb_listed, "T7 disco de boot/removivel oferecido como destino", msg);
        a.close(); b.close();
    }

    // ---------- T8: disco 4Kn ----------
    {
        Img im; im.open("t8_4kn.img", 256ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false, 4096);
        installer::InstallOptions o{}; o.target_block_idx = idx;
        auto r = installer::install_to_disk(o, nullptr);
        snprintf(msg, sizeof msg, "disco de 256 MiB com setor de 4096 B -> ok=%d, erro=\"%s\"", r.ok, r.error);
        report(!r.ok && kstd::strlen(r.error) > 0 && memcmp(r.error, "Disco muito pequeno", 19) == 0, "T8 4Kn rejeitado com mensagem enganosa", msg);
        im.close();
    }

    // ---------- T9: GUIDs fixos e CRC32 da GPT nao verificado ----------
    {
        uint8_t g1[32], g2[32];
        for (int k = 0; k < 2; ++k) {
            char nm[32]; snprintf(nm, sizeof nm, "t9_gpt%d.img", k);
            Img im; im.open(nm, 64ULL << 20);
            block::manager().reset();
            int idx = reg(im, "nvme0", block::BusType::NVME, false);
            installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = false;
            o.custom_efi_payload = valid_pe(); o.custom_efi_size = sizeof g_pe;
            installer::install_to_disk(o, nullptr);
            uint8_t* gg = k ? g2 : g1;
            memcpy(gg, im.p + 512 + 56, 16);          // Disk GUID
            memcpy(gg + 16, im.p + 1024 + 16, 16);    // Unique GUID da ESP
            if (k == 1) {
                // corrompe CRC do cabecalho e da tabela no disco 2
                im.p[512 + 16] ^= 0xFF; im.p[512 + 88] ^= 0xFF;
                block::manager().get(idx)->cache.invalidate();
                fat32::PartitionInfo pi[4]{};
                int np = fat32::read_partitions(*block::manager().get(idx), pi, 4);
                bool via_backup = np > 0 && pi[0].is_esp && pi[0].from_backup_gpt;
                // agora corrompe tambem o cabecalho de backup (ultimo LBA): nada deve ser aceito
                uint64_t last = (64ULL << 20) / 512 - 1;
                im.p[last * 512 + 16] ^= 0xFF;
                block::manager().get(idx)->cache.invalidate();
                fat32::PartitionInfo pj[4]{};
                int np2 = fat32::read_partitions(*block::manager().get(idx), pj, 4);
                im.p[last * 512 + 16] ^= 0xFF;
                // e uma entrada da tabela primaria adulterada (sem recalcular CRC) com backup bom
                im.p[512 + 16] ^= 0xFF; im.p[512 + 88] ^= 0xFF;   // restaura o primario
                im.p[1024 + 32] ^= 0x01;                          // muda o LBA inicial da ESP
                block::manager().get(idx)->cache.invalidate();
                fat32::PartitionInfo pk[4]{};
                int np3 = fat32::read_partitions(*block::manager().get(idx), pk, 4);
                bool tamper_ok = np3 > 0 && pk[0].from_backup_gpt && pk[0].start_lba == 2048;
                im.p[1024 + 32] ^= 0x01;
                im.p[512 + 16] ^= 0xFF; im.p[512 + 88] ^= 0xFF;   // volta ao estado do laco
                snprintf(msg, sizeof msg, "primario com CRC corrompido -> %d particao(oes) lidas do BACKUP=%d; "
                         "primario e backup corrompidos -> %d particoes; entrada adulterada sem CRC -> backup usado, ESP em LBA %llu (%s)",
                         np, via_backup, np2, np3 > 0 ? (unsigned long long)pk[0].start_lba : 0ULL, tamper_ok ? "correto" : "ERRADO");
                report(!(via_backup && np2 == 0 && tamper_ok), "T9b CRC32 da GPT ignorado na leitura", msg);
                im.p[512 + 16] ^= 0xFF; im.p[512 + 88] ^= 0xFF;
            }
            im.close();
        }
        snprintf(msg, sizeof msg, "duas instalacoes independentes: Disk GUID igual=%d, GUID unico da ESP igual=%d",
                 memcmp(g1, g2, 16) == 0, memcmp(g1 + 16, g2 + 16, 16) == 0);
        report(memcmp(g1, g2, 32) == 0, "T9a GUIDs GPT constantes", msg);
    }

    // ---------- T10: disco medio (300 MiB): arquivos vao para a ESP, nao para "Dados" ----------
    {
        Img im; im.open("t10_data.img", 300ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        BootInfo bi{}; g_fs.init(bi, "x86_64", "NVMe");
        int adm = g_fs.resolve("/usuarios/admin", OmniFS::ROOT);
        g_fs.create(adm, "notas.txt", false, "minhas notas");
        installer::InstallOptions o{}; o.target_block_idx = idx; o.copy_user_files = true;
        o.custom_efi_payload = valid_pe(); o.custom_efi_size = sizeof g_pe;
        auto r = installer::install_to_disk(o, &g_fs);
        auto plan = installer::compute_plan(*block::manager().get(idx));
        fat32::Volume esp{}, dat{};
        esp.open(block::manager().get(idx), plan.esp_start_lba);
        bool dmo = dat.open(block::manager().get(idx), plan.data_start_lba);
        fat32::DirEntryInfo st{};
        bool in_esp_old = esp.stat_file("disco", st);
        bool in_data = dmo && dat.stat_file("giraos_disk/notas.txt", st);
        char body[64] = ""; size_t got = 0;
        if (in_data) dat.read_file("giraos_disk/notas.txt", body, sizeof body - 1, got);
        bool content_ok = in_data && got == 12 && memcmp(body, "minhas notas", 12) == 0;
        char cfg[1024] = ""; size_t cl = 0;
        esp.read_file("giraos.cfg", cfg, sizeof cfg - 1, cl); cfg[cl] = 0;
        fat32::PartitionInfo pp[4]{};
        int np = fat32::read_partitions(*block::manager().get(idx), pp, 4);
        char want[48] = "dados=";
        if (np >= 2) fat32::guid_to_text(pp[1].unique_guid, want + 6);
        bool cfg_ok = np >= 2 && strstr(cfg, want) != nullptr;
        uint8_t rt[16]{}; bool rt_ok = np >= 2 && fat32::guid_from_text(want + 6, rt) && memcmp(rt, pp[1].unique_guid, 16) == 0;
        snprintf(msg, sizeof msg, "ok=%d; ESP=%llu MiB, Dados=%llu MiB; Dados:giraos_disk/notas.txt=%d (conteudo %s); cfg '%s'=%d; ida-e-volta GUID=%d; ESP:disco existe=%d",
                 r.ok, static_cast<unsigned long long>(plan.esp_mib), static_cast<unsigned long long>(plan.data_mib),
                 in_data, content_ok ? "ok" : "ERRADO", want, cfg_ok, rt_ok, in_esp_old);
        report(!(r.ok && content_ok && cfg_ok && rt_ok && !in_esp_old), "T10 particao de Dados criada mas nunca usada", msg);
        block::manager().get(idx)->flush();
        im.close();
    }

    // ---------- T11: particoes grandes (spc fixo em 8) ----------
    {
        const uint64_t gib[] = {1200, 3000};
        for (uint64_t g : gib) {
            char nm[48]; snprintf(nm, sizeof nm, "t11_%lluG.img", static_cast<unsigned long long>(g));
            Img im; im.open(nm, g << 30);   // arquivo esparso
            block::manager().reset();
            int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
            block::Device* d = block::manager().get(idx);
            bool f = fat32::format_fat32(*d, 0, d->sector_count, "BIG");
            uint8_t b[512]; d->read(0, 1, b);
            if (!f) {
                snprintf(msg, sizeof msg, "%llu GiB: format_fat32 recusou (particao > 2 TiB nao cabe em FAT32)", static_cast<unsigned long long>(g));
                report(false, "T11 spc nao escala / volume truncado", msg);
                im.close(); char pth[256]; snprintf(pth, sizeof pth, "%s/%s", OUT, nm); audit_unlink(pth); continue;
            }
            uint32_t spc = b[13], fatsz = fat32::rd32(b + 36), total32 = fat32::rd32(b + 32);
            uint64_t clusters = (total32 - 32 - 2ULL * fatsz) / spc;
            snprintf(msg, sizeof msg, "%llu GiB: format=%d spc=%u, BPB cobre %.0f GiB, clusters=%llu (limite FAT32 = 268435445)",
                     static_cast<unsigned long long>(g), f, spc, total32 / 2097152.0, static_cast<unsigned long long>(clusters));
            report(clusters > 268435445ULL || total32 < d->sector_count, "T11 spc nao escala / volume truncado", msg);
            im.close();
            char path[256]; snprintf(path, sizeof path, "%s/%s", OUT, nm); audit_unlink(path);
        }
    }

    // ---------- T12: escrita multi-setor descarta setores sujos do SectorCache ----------
    {
        Img im; im.open("t12_cache.img", 4ULL << 20);
        block::manager().reset();
        int idx = reg(im, "ram0", block::BusType::RAM_DISK, false);
        block::Device* d = block::manager().get(idx);
        uint8_t one[512]; memset(one, 0xA5, sizeof one);
        d->write(10, 1, one);                       // fica sujo no cache
        static uint8_t many[8 * 512]; memset(many, 0x5A, sizeof many);
        d->write(100, 8, many);                     // escrita multi-setor em OUTRA regiao
        d->flush();
        bool lost = im.p[10 * 512] != 0xA5;
        snprintf(msg, sizeof msg, "setor 10 gravado (1 setor, via cache) e depois escrita de 8 setores em LBA 100 + flush: setor 10 chegou ao disco=%d", !lost);
        report(lost, "T12 Device::write multi-setor descarta escritas pendentes do cache", msg);
        im.close();
    }

    // ---------- T13 (v1.9): nomes longos UTF-8, alias ~N, entradas entre setores/clusters, rename, rmdir ----------
    {
        Img im; im.open("t13_lfn.img", 64ULL << 20);
        block::manager().reset();
        int idx = reg(im, "nvme0", block::BusType::NVME, false);
        block::Device* d = block::manager().get(idx);
        bool fmt = fat32::format_fat32(*d, 0, d->sector_count, "LFN19");
        d->flush();
        fat32::Volume v{}; bool mo = v.open(d, 0);
        int fails = 0; char why[600] = "";
        auto bad = [&](const char* w) { ++fails; if (kstd::strlen(why) < 400) { kstd::strcat_safe(why, w, sizeof why); kstd::strcat_safe(why, "; ", sizeof why); } };
        static const char* LONG = "Relatório anual de 2026 — versão final com muitos detalhes, acentuação çãõé e símbolos ®.txt";
        static const char* EMOJI = "foto 😀 praia.jpg";
        char n255[256]; memset(n255, 'x', 255); n255[255] = 0; memcpy(n255 + 251, ".txt", 4);
        char n256[257]; memset(n256, 'y', 256); n256[256] = 0;
        if (!v.write_file(LONG, "conteudo longo", 14)) bad("LONG");
        if (!v.write_file(EMOJI, "jpg", 3)) bad("EMOJI");
        if (!v.write_file(n255, "255", 3)) bad("n255");
        if (v.write_file(n256, "256", 3)) bad("n256 aceito");
        if (v.write_file("inval:ido.txt", "x", 1)) bad("':' aceito");
        if (v.write_file("termina com ponto.", "x", 1)) bad("ponto final aceito");
        if (!v.write_file("readme.md", "md", 2)) bad("readme");
        if (!v.write_file("README.MD", "MD2", 3)) bad("README");      // mesmo arquivo (sem diferenciar caixa)
        // 200 arquivos com nomes longos: o diretorio raiz cresce por varios clusters
        char nm[128];
        for (int i = 0; i < 200; ++i) {
            snprintf(nm, sizeof nm, "documento com nome bem comprido número %03d.txt", i);
            char body[32]; int bl = snprintf(body, sizeof body, "corpo-%03d", i);
            if (!v.write_file(nm, body, bl)) { bad("200 arquivos"); break; }
        }
        // apaga os pares (deixa buracos que atravessam setores) e recria com nomes maiores
        for (int i = 0; i < 200; i += 2) { snprintf(nm, sizeof nm, "documento com nome bem comprido número %03d.txt", i); if (!v.delete_file(nm)) { bad("delete"); break; } }
        for (int i = 0; i < 40; ++i) { snprintf(nm, sizeof nm, "substituto com um nome ainda mais comprido para atravessar setores %02d.dat", i); if (!v.write_file(nm, "s", 1)) { bad("recriar"); break; } }
        // pastas, rename e rmdir
        if (!v.mkdir("Música/Álbuns/2026")) bad("mkdir");
        if (!v.write_file("Música/Álbuns/2026/faixa 01 — introdução.mp3", "mp3", 3)) bad("arquivo em subpasta");
        if (!v.rename(LONG, "Música/relatório movido.txt")) bad("rename entre pastas");
        if (v.exists(LONG)) bad("origem ainda existe");
        if (!v.rename("Música/Álbuns", "Discos")) bad("rename de pasta para a raiz");
        if (v.rename("Discos", "Discos/2026/dentro")) bad("pasta movida para dentro de si");
        if (v.rmdir("Discos/2026")) bad("rmdir nao vazio aceito");
        if (!v.delete_file("Discos/2026/faixa 01 — introdução.mp3")) bad("delete em subpasta");
        if (!v.rmdir("Discos/2026")) bad("rmdir vazio");
        if (!v.rename("readme.md", "LEIA-ME.md")) bad("rename simples");
        // ".." da pasta movida aponta para a raiz
        if (!v.mkdir("Discos/novo")) bad("mkdir apos mover");
        d->flush();
        d->cache.invalidate();
        // remonta e confere tudo
        fat32::Volume v2{}; bool mo2 = v2.open(d, 0);
        char rb[64]; size_t got = 0;
        if (!v2.read_file("Música/relatório movido.txt", rb, sizeof rb, got) || got != 14 || memcmp(rb, "conteudo longo", 14)) bad("ler movido");
        got = 0; if (!v2.read_file("FOTO😀~1.JPG", rb, sizeof rb, got)) { /* alias com '_' */ }
        fat32::DirEntryInfo st{};
        if (!v2.stat_file(EMOJI, st) || st.size != 3) bad("stat emoji");
        bool alias_ok = st.short_name[0] && kstd::strlen(st.short_name) <= 12 && [&]{ for (int q = 0; st.short_name[q]; ++q) if (st.short_name[q] == '~') return true; return false; }();
        if (!alias_ok) bad("alias emoji");
        if (!v2.stat_file(st.short_name, st)) bad("busca pelo alias");
        if (!v2.stat_file(n255, st)) bad("stat 255");
        got = 0; if (!v2.read_file("leia-me.md", rb, sizeof rb, got) || got != 3 || memcmp(rb, "MD2", 3)) bad("README sobrescrito");
        int odd_ok = 0;
        for (int i = 1; i < 200; i += 2) {
            snprintf(nm, sizeof nm, "documento com nome bem comprido número %03d.txt", i);
            char want[32]; int wl = snprintf(want, sizeof want, "corpo-%03d", i);
            got = 0; if (v2.read_file(nm, rb, sizeof rb, got) && got == (size_t)wl && !memcmp(rb, want, wl)) ++odd_ok;
        }
        if (odd_ok != 100) bad("impares apos buracos");
        int subs = 0; v2.list_dir("", [&](const fat32::DirEntryInfo& e) { if (!memcmp(e.name, "substituto", 10)) ++subs; });
        if (subs != 40) bad("substitutos listados");
        // aliases unicos no diretorio raiz
        static char seen[400][13]; int ns = 0; bool dup = false;
        v2.list_dir("", [&](const fat32::DirEntryInfo& e) {
            for (int k = 0; k < ns; ++k) if (kstd::streq(seen[k], e.short_name)) dup = true;
            if (ns < 400) kstd::strcpy_safe(seen[ns++], e.short_name, 13);
        });
        if (dup) bad("alias 8.3 duplicado");
        fat32::DirEntryInfo dd{}; v2.stat_file("Discos/novo", dd);
        fat32::DirEntryInfo up{}; bool upok = v2.stat_file("Discos/novo/../../Discos", up) && up.is_dir;
        if (!upok) bad("'..' apos mover");
        uint64_t hint = v2.free_bytes(); v2.recount_free(); uint64_t real = v2.free_bytes();
        if (hint != real) bad("FSInfo divergente");
        if (st.wdate == 0x0000 || ((st.wdate >> 5) & 15) == 0 || (st.wdate & 31) == 0) bad("data invalida");
        snprintf(msg, sizeof msg, "format=%d mount=%d remount=%d; %d falhas [%s]; raiz com %d entradas unicas; livre hint=%llu real=%llu",
                 fmt, mo, mo2, fails, why, ns, (unsigned long long)hint, (unsigned long long)real);
        report(fails != 0 || !fmt || !mo || !mo2, "T13 nomes longos/UTF-8/rename/rmdir", msg);
        im.close();
    }

    // ---------- T14 (v1.9): queda de energia em cada ponto de rename e delete ----------
    {
        Img im; im.open("t14_sweep.img", 40ULL << 20);
        static uint8_t data[20000], rb[20000];
        for (size_t k = 0; k < sizeof data; ++k) data[k] = static_cast<uint8_t>(k * 7 + 3);
        int points = 0, lost = 0, both = 0;
        for (int op = 0; op < 2; ++op) {
            for (int cut = 0; cut < 200; ++cut) {
                block::manager().reset();
                FlakyCtx fc{&im.rd, -1};
                int idx = block::manager().register_device("nvme0", "Flaky", "SN", block::BusType::NVME, 512, im.rd.sectors,
                                                           false, false, false, &fc, flaky_rd, flaky_wr, block::RamDisk::fl_cb);
                block::Device* d = block::manager().get(idx);
                if (!fat32::format_fat32(*d, 0, d->sector_count, "SWEEP")) break;
                d->flush();
                fat32::Volume v{}; v.open(d, 0);
                v.mkdir("pasta destino");
                v.write_file("arquivo original com nome longo.bin", data, sizeof data);
                v.write_file("vizinho.txt", "vizinho", 7);
                d->flush();
                fc.writes_left = cut;
                bool w = op == 0 ? v.rename("arquivo original com nome longo.bin", "pasta destino/novo nome.bin")
                                 : v.delete_file("arquivo original com nome longo.bin");
                d->flush();
                fc.writes_left = -1;
                d->cache.invalidate();
                fat32::Volume v2{}; v2.open(d, 0);
                size_t g1 = 0, g2 = 0;
                bool a = v2.read_file("arquivo original com nome longo.bin", rb, sizeof rb, g1) && g1 == sizeof data && !memcmp(rb, data, g1);
                bool b = v2.read_file("pasta destino/novo nome.bin", rb, sizeof rb, g2) && g2 == sizeof data && !memcmp(rb, data, g2);
                size_t gv = 0; char vz[8]; bool viz = v2.read_file("vizinho.txt", vz, 7, gv) && gv == 7 && !memcmp(vz, "vizinho", 7);
                ++points;
                if (op == 0) { if (!a && !b) ++lost; if (a && b) ++both; }
                if (!viz) ++lost;
                if (op == 1 && !a) {   // apagado: os clusters dele nao podem aparecer em outro arquivo
                    v2.write_file("novo.bin", data, 1000);
                    size_t gg = 0; if (!v2.read_file("vizinho.txt", vz, 7, gg) || memcmp(vz, "vizinho", 7)) ++lost;
                }
                if (w) break;
            }
        }
        snprintf(msg, sizeof msg, "%d pontos de corte (rename + delete): perdido/corrompido=%d, entrada duplicada transitoria=%d",
                 points, lost, both);
        report(lost > 0, "T14 rename/delete sob queda de energia", msg);
        im.close();
    }

    printf("\nRESUMO: %d defeitos reproduzidos, %d comportamentos corretos\n", g_fail, g_pass);
    return g_fail > 0 ? 1 : 0;   // v4.8.2 (TQ-P0-01): o gate precisa reprovar quando um defeito e reproduzido
}

