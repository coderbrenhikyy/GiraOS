#pragma once
#include "native.hpp"
#include "dex.hpp"

// GiraCompat — ponto de entrada unico: detecta o formato (ELF, PE, Mach-O, DEX,
// APK, .gapp) e executa no motor correto, devolvendo saida e telemetria.
namespace compat {

struct Result {
    bool ok = false;
    char kind[48] = {0};
    char arch[16] = {0};
    int64_t exit_code = 0;
    uint64_t instructions = 0;
    uint32_t calls = 0, unsupported = 0;
    char error[160] = {0};
    char detail[128] = {0};
    kbuf output{};
    kbuf events{};
    void release() { output.release(); events.release(); }
};

// Fatia de um container .gapp (ver GiraForge): "GAPP" + secoes [tag u32][tam u32][dados].
inline const uint8_t* gapp_section(const uint8_t* d, size_t n, const char tag[4], size_t& len) {
    if (n < 16 || memcmp(d, "GAPP", 4)) return nullptr;
    size_t p = 8;
    while (p + 8 <= n) {
        uint32_t sz = u32(d + p + 4);
        if (p + 8 + sz > n) return nullptr;
        if (!memcmp(d + p, tag, 4)) { len = sz; return d + p + 8; }
        p += 8 + sz;
    }
    return nullptr;
}

inline Arch host_arch() {
#if defined(__aarch64__)
    return Arch::ARM64;
#else
    return Arch::X86_64;
#endif
}

inline Result run_bytes(const char* name, const uint8_t* d, size_t n, OmniFS& fs, int cwd) {
    Result R;
    archive::Kind k = archive::detect(name, d, n).kind;
    if (k == archive::Kind::GAPP) {
        // prefere a fatia da arquitetura do hospedeiro; a outra roda no tradutor
        size_t len = 0;
        const uint8_t* elf = gapp_section(d, n, host_arch() == Arch::ARM64 ? "EA64" : "EX64", len);
        if (!elf) elf = gapp_section(d, n, host_arch() == Arch::ARM64 ? "EX64" : "EA64", len);
        if (!elf) { kstd::strcpy_safe(R.error, ".gapp sem codigo nativo", sizeof(R.error)); return R; }
        Result inner = run_bytes("app.elf", elf, len, fs, cwd);
        kstd::strcpy_safe(inner.kind, "Aplicativo GiraOS (.gapp)", sizeof(inner.kind));
        return inner;
    }
    if (k == archive::Kind::DEX || k == archive::Kind::APK) {
        dex::DexRun D = k == archive::Kind::DEX ? dex::run_dex(d, n) : dex::run_apk(d, n);
        R.ok = D.ok;
        kstd::strcpy_safe(R.kind, k == archive::Kind::APK ? "Android APK (Dalvik)" : "Android DEX (Dalvik)", sizeof(R.kind));
        kstd::strcpy_safe(R.arch, "Dalvik", sizeof(R.arch));
        R.instructions = D.instructions;
        R.calls = D.bridged;
        R.unsupported = D.unsupported;
        if (D.error) kstd::strcpy_safe(R.error, D.error, sizeof(R.error));
        kstd::strcpy_safe(R.detail, D.entry, sizeof(R.detail));
        if (D.package[0]) { kstd::strcat_safe(R.detail, " (", sizeof(R.detail)); kstd::strcat_safe(R.detail, D.package, sizeof(R.detail)); kstd::strcat_safe(R.detail, ")", sizeof(R.detail)); }
        R.output.append(D.output.c_str(), D.output.size);
        R.events.append(D.events.c_str(), D.events.size);
        D.release();
        return R;
    }
    if (k == archive::Kind::ELF || k == archive::Kind::PE || k == archive::Kind::MACHO) {
        RunResult N = run_native(d, n, fs, cwd);
        R.ok = N.ok;
        kstd::strcpy_safe(R.kind, format_name(N.fmt), sizeof(R.kind));
        kstd::strcpy_safe(R.arch, arch_name(N.arch), sizeof(R.arch));
        R.exit_code = N.exit_code;
        R.instructions = N.instructions;
        R.calls = N.syscalls + N.api_calls;
        R.unsupported = N.unsupported;
        kstd::strcpy_safe(R.error, N.error, sizeof(R.error));
        kstd::strcpy_safe(R.detail, N.arch == host_arch() ? "mesma arquitetura (interpretado)" : "arquitetura traduzida", sizeof(R.detail));
        R.output.append(N.output.c_str(), N.output.size);
        R.events.append(N.events.c_str(), N.events.size);
        N.release();
        return R;
    }
    kstd::strcpy_safe(R.error, "nao e um executavel suportado (ELF, PE, Mach-O, DEX, APK, .gapp)", sizeof(R.error));
    return R;
}

// Relatorio estrutural (cabecalhos, secoes, importacoes) sem executar.
inline void inspect(const char* name, const uint8_t* d, size_t n, kbuf& out) {
    archive::Kind k = archive::detect(name, d, n).kind;
    if (k == archive::Kind::DEX || k == archive::Kind::APK) {
        kbuf dexbuf;
        const uint8_t* dd = d;
        size_t dn = n;
        char pkg[96] = {0};
        if (k == archive::Kind::APK) {
            archive::Listing L;
            if (archive::list_zip(d, n, L)) {
                out.append("APK: "); out.append_u64(L.entries.size); out.append(" entradas\n");
                for (size_t i = 0; i < L.entries.size; ++i) {
                    const char* err;
                    if (kstd::streq(L.entries[i].name, "classes.dex")) archive::extract_entry(d, n, archive::Kind::ZIP, L.entries[i], dexbuf, &err);
                    if (kstd::streq(L.entries[i].name, "AndroidManifest.xml")) { kbuf m; archive::extract_entry(d, n, archive::Kind::ZIP, L.entries[i], m, &err); dex::manifest_package(reinterpret_cast<const uint8_t*>(m.data), m.size, pkg, sizeof(pkg)); m.release(); }
                }
            }
            L.release();
            dd = reinterpret_cast<const uint8_t*>(dexbuf.data);
            dn = dexbuf.size;
            if (pkg[0]) { out.append("Pacote: "); out.append(pkg); out.push('\n'); }
        }
        dex::DexFile f;
        const char* err = nullptr;
        if (f.parse(dd, dn, err)) {
            out.append("DEX: "); out.append_u64(f.classes()); out.append(" classes, "); out.append_u64(f.method_count()); out.append(" metodos ("); out.append_u64(f.code_method_count()); out.append(" com codigo), "); out.append_u64(f.string_count()); out.append(" strings\n");
            for (uint32_t c = 0; c < f.classes() && c < 16; ++c) { out.append("  classe "); out.append(f.class_name(c)); out.append(" extends "); out.append(f.class_super(c)); out.push('\n'); }
        } else { out.append("DEX invalido: "); out.append(err); out.push('\n'); }
        f.release();
        dexbuf.release();
        return;
    }
    GuestMem mem;
    Program P;
    BinFormat f = sniff(d, n);
    bool ok = f == BinFormat::ELF ? load_elf(d, n, mem, P) : f == BinFormat::PE ? load_pe(d, n, mem, P) : f == BinFormat::MACHO ? load_macho(d, n, mem, P) : false;
    out.append("Formato: "); out.append(format_name(P.fmt)); out.append("  Arquitetura: "); out.append(arch_name(P.arch)); out.push('\n');
    if (!ok) { out.append("Erro: "); out.append(P.error ? P.error : "desconhecido"); out.push('\n'); mem.release(); P.release(); return; }
    char hx[24];
    kstd::u64_to_hex(P.entry, hx); out.append("Entrada: "); out.append(hx);
    kstd::u64_to_hex(P.image_base, hx); out.append("  Base: "); out.append(hx); out.push('\n');
    out.append("Secoes: "); out.append_u64(P.sections); out.append("  Simbolos: "); out.append_u64(P.symbols); out.append("  Realocacoes: "); out.append_u64(P.relocs_applied); out.push('\n');
    for (size_t i = 0; i < mem.region_count(); ++i) {
        const GuestMem::Region& r = mem.region(i);
        out.append("  segmento "); out.append(r.name); kstd::u64_to_hex(r.base, hx); out.append(" @ "); out.append(hx); out.append(" ("); out.append_u64(r.size >> 10); out.append(" KiB)\n");
    }
    if (P.imports.size) {
        out.append("Importacoes ("); out.append_u64(P.imports.size); out.append("):\n");
        for (size_t i = 0; i < P.imports.size; ++i) { out.append("  "); out.append(P.imports[i].dll); out.append("!"); out.append(P.imports[i].name); out.push('\n'); }
    }
    if (P.dylibs[0]) { out.append("Bibliotecas dinamicas: "); out.append(P.dylibs); out.push('\n'); }
    mem.release();
    P.release();
}
} // namespace compat

