#pragma once
#include "x86emu.hpp"
#include "a64emu.hpp"
#include "../vfs.hpp"

// GiraCompat — carregadores ELF64 / PE32+ / Mach-O 64 e pontes de chamadas:
// syscalls Linux (x86_64 e ARM64), syscalls Darwin (x86_64 e ARM64) e APIs Win32
// (kernel32, msvcrt, user32) traduzidas para operacoes nativas do GiraOS
// (saida no console, arquivos no OmniFS, memoria do convidado).
// Binarios dinamicos (que exigem ld.so/dyld/DLLs reais) sao detectados e
// reportados com clareza: as importacoes Win32 suportadas sao resolvidas aqui.
namespace compat {

enum class BinFormat : uint8_t { UNKNOWN, ELF, PE, MACHO };
enum class Arch : uint8_t { UNKNOWN, X86_64, ARM64 };
enum class Personality : uint8_t { LINUX, WINDOWS, DARWIN };

inline const char* format_name(BinFormat f) {
    switch (f) { case BinFormat::ELF: return "ELF64 (Linux)"; case BinFormat::PE: return "PE32+ (Windows)"; case BinFormat::MACHO: return "Mach-O 64 (macOS)"; default: return "?"; }
}
inline const char* arch_name(Arch a) { return a == Arch::X86_64 ? "x86_64" : (a == Arch::ARM64 ? "ARM64" : "?"); }

struct Import { char dll[32]; char name[48]; uint64_t iat; uint64_t thunk; uint32_t calls; bool known; };

struct Program {
    BinFormat fmt = BinFormat::UNKNOWN;
    Arch arch = Arch::UNKNOWN;
    Personality os = Personality::LINUX;
    uint64_t entry = 0;
    uint64_t image_base = 0, image_end = 0;
    uint32_t sections = 0, relocs_applied = 0, symbols = 0;
    bool dynamic = false;
    char dylibs[160] = {0};
    kvec<Import> imports{};
    kbuf report{};
    const char* error = nullptr;
    void release() { imports.release(); report.release(); }
};

constexpr uint64_t THUNK_BASE = 0x00007FFE00000000ULL;
constexpr uint64_t STACK_TOP  = 0x00007FFFFFF00000ULL;
constexpr uint64_t STACK_SIZE = 1ULL << 20;
constexpr uint64_t MMAP_BASE  = 0x0000700000000000ULL;

inline uint16_t u16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t u32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }
inline uint64_t u64(const uint8_t* p) { return u32(p) | (static_cast<uint64_t>(u32(p + 4)) << 32); }

// ------------------------------------------------------------------ ELF64
inline bool load_elf(const uint8_t* d, size_t n, GuestMem& m, Program& P) {
    if (n < 64 || memcmp(d, "\x7f" "ELF", 4) || d[4] != 2 || d[5] != 1) { P.error = "ELF invalido (exige ELF64 little-endian)"; return false; }
    uint16_t type = u16(d + 16), mach = u16(d + 18);
    P.fmt = BinFormat::ELF;
    P.os = Personality::LINUX;
    P.arch = mach == 62 ? Arch::X86_64 : (mach == 183 ? Arch::ARM64 : Arch::UNKNOWN);
    if (P.arch == Arch::UNKNOWN) { P.error = "arquitetura ELF nao suportada"; return false; }
    uint64_t phoff = u64(d + 32), shoff = u64(d + 40);
    uint16_t phentsize = u16(d + 54), phnum = u16(d + 56), shentsize = u16(d + 58), shnum = u16(d + 60);
    uint64_t bias = type == 3 ? 0x0000555555554000ULL : 0; // PIE: base fixa
    uint64_t lo = ~0ULL, hi = 0;
    uint64_t dyn_off = 0, dyn_size = 0;
    // cabecalhos de programa: tudo conferido em 64 bits sem somas que dao a volta
    // (os valores vem do arquivo; um binario hostil nao pode fazer o carregador ler/escrever fora)
    if (phentsize < 56 || phoff > n) phnum = 0;
    uint16_t ph_ok = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        if (static_cast<uint64_t>(i + 1) * phentsize > n - phoff) break;
        const uint8_t* ph = d + phoff + static_cast<uint64_t>(i) * phentsize;
        ph_ok = static_cast<uint16_t>(i + 1);
        uint32_t pt = u32(ph);
        if (pt == 3) P.dynamic = true; // PT_INTERP
        if (pt == 2) { dyn_off = u64(ph + 8); dyn_size = u64(ph + 32); }
        if (pt != 1) continue;
        uint64_t off = u64(ph + 8), va = u64(ph + 16) + bias, fsz = u64(ph + 32), msz = u64(ph + 40);
        if (off > n || fsz > n - off || fsz > msz || msz > (1ULL << 31) || va > (1ULL << 47) || va + msz < va) { P.error = "segmento PT_LOAD invalido"; return false; }
        if (va < lo) lo = va;
        if (va + msz > hi) hi = va + msz;
    }
    if (P.dynamic) { P.error = "binario ELF dinamico (exige ld.so e libc). Compile com -static"; return false; }
    if (lo >= hi) { P.error = "nenhum segmento carregavel"; return false; }
    lo &= ~0xFFFULL;
    hi = (hi + 0xFFF) & ~0xFFFULL;
    if (hi - lo > (1ULL << 31)) { P.error = "imagem ELF grande demais"; return false; }
    uint8_t* img = m.map(lo, hi - lo, "imagem");
    if (!img) { P.error = "sem memoria para a imagem"; return false; }
    for (uint16_t i = 0; i < ph_ok; ++i) {
        const uint8_t* ph = d + phoff + static_cast<uint64_t>(i) * phentsize;
        if (u32(ph) != 1) continue;
        uint64_t off = u64(ph + 8), va = u64(ph + 16) + bias, fsz = u64(ph + 32);
        if (va < lo || va - lo > hi - lo || fsz > (hi - lo) - (va - lo)) continue;   // ja validado acima; confere de novo antes de copiar
        memcpy(img + (va - lo), d + off, fsz);
    }
    // Realocacoes RELATIVE (static-pie) via PT_DYNAMIC: DT_RELA(7)/DT_RELASZ(8).
    if (dyn_off && dyn_off <= n && dyn_size <= n - dyn_off) {
        uint64_t rela = 0, relasz = 0;
        for (uint64_t o = dyn_off; o + 16 <= dyn_off + dyn_size; o += 16) {
            uint64_t tag = u64(d + o), val = u64(d + o + 8);
            if (tag == 7) rela = val; else if (tag == 8) relasz = val; else if (tag == 0) break;
        }
        if (relasz > (64u << 20)) relasz = 64u << 20;
        for (uint64_t r = 0; r + 24 <= relasz; r += 24) {
            uint8_t* e = m.host(rela + bias + r, 24);
            if (!e) break;
            uint32_t rtype = static_cast<uint32_t>(u64(e + 8));
            if (rtype == 8 || rtype == 1027) { m.wr<uint64_t>(u64(e) + bias, bias + u64(e + 16)); ++P.relocs_applied; }
        }
    }
    P.sections = shnum;
    // simbolos (.symtab)
    for (uint16_t i = 0; i < shnum && shentsize >= 40 && shoff <= n && static_cast<uint64_t>(i + 1) * shentsize <= n - shoff; ++i) {
        const uint8_t* sh = d + shoff + static_cast<uint64_t>(i) * shentsize;
        if (u32(sh + 4) == 2) P.symbols += static_cast<uint32_t>(u64(sh + 32) / 24);
    }
    P.entry = u64(d + 24) + bias;
    P.image_base = lo;
    P.image_end = hi;
    return true;
}

// Le uma string C dentro da imagem com verificacao de limites (RVAs nao confiaveis).
inline void image_str(const uint8_t* img, uint64_t size, uint64_t rva, char* out, size_t cap) {
    size_t k = 0;
    while (rva + k < size && k + 1 < cap && img[rva + k]) { out[k] = static_cast<char>(img[rva + k]); ++k; }
    out[k] = 0;
}

// ------------------------------------------------------------------ PE32+
inline bool load_pe(const uint8_t* d, size_t n, GuestMem& m, Program& P) {
    if (n < 0x40 || memcmp(d, "MZ", 2)) { P.error = "PE sem cabecalho MZ"; return false; }
    uint64_t pe = u32(d + 0x3C);                                     // 64 bits: pe + 24 nao da a volta
    if (pe + 24 > n || memcmp(d + pe, "PE\0\0", 4)) { P.error = "assinatura PE ausente"; return false; }
    uint16_t machine = u16(d + pe + 4), nsec = u16(d + pe + 6), optsz = u16(d + pe + 20);
    const uint8_t* opt = d + pe + 24;
    if (optsz < 112 + 16 || pe + 24 + optsz > n || u16(opt) != 0x20B) { P.error = "somente PE32+ (64 bits) e suportado"; return false; }
    P.fmt = BinFormat::PE;
    P.os = Personality::WINDOWS;
    P.arch = machine == 0x8664 ? Arch::X86_64 : (machine == 0xAA64 ? Arch::ARM64 : Arch::UNKNOWN);
    if (P.arch == Arch::UNKNOWN) { P.error = "maquina PE nao suportada"; return false; }
    uint64_t base = u64(opt + 24);
    uint32_t entry_rva = u32(opt + 16), size_img = u32(opt + 56), size_hdr = u32(opt + 60);
    uint32_t ndirs = u32(opt + 108);
    if (size_img == 0 || size_img > (512u << 20) || optsz < 112 + 16) { P.error = "SizeOfImage/cabecalho opcional invalido"; return false; }
    if (ndirs > 16) ndirs = 16;
    uint8_t* img = m.map(base, (static_cast<uint64_t>(size_img) + 0xFFF) & ~0xFFFULL, "imagem PE");
    if (!img) { P.error = "sem memoria para a imagem"; return false; }
    memcpy(img, d, kstd::min_u64(kstd::min_u64(size_hdr, n), size_img));   // cabecalhos nunca alem da imagem mapeada
    uint64_t sec_off = pe + 24 + optsz;
    for (uint16_t i = 0; i < nsec; ++i, sec_off += 40) {
        if (sec_off + 40 > n) break;
        const uint8_t* sec = d + sec_off;
        uint32_t va = u32(sec + 12), raw = u32(sec + 16), ptr = u32(sec + 20);
        if (ptr + static_cast<uint64_t>(raw) <= n && va + static_cast<uint64_t>(raw) <= size_img) memcpy(img + va, d + ptr, raw);
        ++P.sections;
    }
    // importacoes: cada funcao recebe uma ponte (THUNK_BASE + 16*i) escrita na IAT
    if (ndirs > 1) {
        uint32_t imp = u32(opt + 112 + 8);
        for (uint64_t desc = imp; imp && desc + 20 <= size_img; desc += 20) {
            uint32_t oft = u32(img + desc), name = u32(img + desc + 12), ft = u32(img + desc + 16);
            if (!name && !ft) break;
            if (name >= size_img || ft >= size_img || oft >= size_img) break;
            char dll[32];
            image_str(img, size_img, name, dll, sizeof(dll));
            for (char* c = dll; *c; ++c) *c = kstd::to_lower(*c);
            uint64_t lookup = oft ? oft : ft;
            for (uint64_t k = 0; lookup + k * 8 + 8 <= size_img; ++k) {
                uint64_t th = u64(img + lookup + k * 8);
                if (!th) break;
                Import im{};
                kstd::strcpy_safe(im.dll, dll, sizeof(im.dll));
                if (th >> 63) { kstd::strcpy_safe(im.name, "#ordinal", sizeof(im.name)); }
                else image_str(img, size_img, (th & 0x7FFFFFFF) + 2, im.name, sizeof(im.name));
                if (ft + static_cast<uint64_t>(k) * 8 + 8 > size_img || P.imports.size > 4096) break;
                im.iat = base + ft + k * 8;
                im.thunk = THUNK_BASE + P.imports.size * 16;
                m.wr<uint64_t>(im.iat, im.thunk);
                P.imports.push(im);
            }
        }
    }
    if (ndirs > 5 && optsz >= 160) { // realocacoes (carregado na ImageBase preferida: apenas contadas)
        uint32_t rel = u32(opt + 112 + 40), relsz = u32(opt + 112 + 44);
        for (uint64_t o = 0; rel && o + 8 <= relsz && static_cast<uint64_t>(rel) + o + 8 <= size_img;) {
            uint32_t blk = u32(img + rel + o + 4);
            if (blk < 8) break;
            P.relocs_applied += (blk - 8) / 2;
            o += blk;
        }
    }
    P.entry = base + entry_rva;
    P.image_base = base;
    P.image_end = base + size_img;
    return true;
}

// ------------------------------------------------------------------ Mach-O 64
inline bool load_macho(const uint8_t* d, size_t n, GuestMem& m, Program& P) {
    if (n < 32 || u32(d) != 0xFEEDFACF) { P.error = "somente Mach-O 64 bits (fat/universal: extraia a fatia)"; return false; }
    uint32_t cpu = u32(d + 4), ncmds = u32(d + 16);
    P.fmt = BinFormat::MACHO;
    P.os = Personality::DARWIN;
    P.arch = cpu == 0x01000007 ? Arch::X86_64 : (cpu == 0x0100000C ? Arch::ARM64 : Arch::UNKNOWN);
    if (P.arch == Arch::UNKNOWN) { P.error = "CPU Mach-O nao suportada"; return false; }
    uint64_t text_base = 0, entryoff = 0, thread_pc = 0;
    bool have_main = false;
    size_t p = 32;
    for (uint32_t c = 0; c < ncmds && p + 8 <= n; ++c) {
        uint32_t cmd = u32(d + p), size = u32(d + p + 4);
        if (size < 8 || p + size > n) break;
        if (cmd == 0x19 && size >= 72) { // LC_SEGMENT_64
            char seg[17] = {0};
            memcpy(seg, d + p + 8, 16);
            uint64_t vm = u64(d + p + 24), vms = u64(d + p + 32), fo = u64(d + p + 40), fs = u64(d + p + 48);
            uint32_t nsects = u32(d + p + 64);
            P.sections += nsects;
            if (kstd::streq(seg, "__TEXT")) text_base = vm;
            if (vm == 0 || vms == 0 || kstd::streq(seg, "__PAGEZERO")) { p += size; continue; }
            uint8_t* h = m.map(vm, (vms + 0xFFF) & ~0xFFFULL, seg);
            if (!h) { P.error = "segmento Mach-O sobreposto"; return false; }
            if (fo <= n && fs <= n - fo) memcpy(h, d + fo, kstd::min_u64(fs, (vms + 0xFFF) & ~0xFFFULL));
            if (P.image_base == 0 || vm < P.image_base) P.image_base = vm;
            if (vm + vms > P.image_end) P.image_end = vm + vms;
        } else if (cmd == 0x80000028 && size >= 16) { entryoff = u64(d + p + 8); have_main = true; }   // LC_MAIN
        else if (cmd == 0x5 && size >= 16) {                                                 // LC_UNIXTHREAD
            uint32_t flavor = u32(d + p + 8);
            if (flavor == 4 && size >= 16 + 17 * 8) thread_pc = u64(d + p + 16 + 16 * 8);    // x86_THREAD_STATE64.rip
            else if (flavor == 6 && size >= 16 + 33 * 8) thread_pc = u64(d + p + 16 + 32 * 8); // ARM_THREAD_STATE64.pc
        } else if (cmd == 0xC && size >= 24) {                                               // LC_LOAD_DYLIB
            // nome dentro do proprio comando, sem confiar no terminador
            uint32_t noff = u32(d + p + 8);
            char nm[96];
            size_t k = 0;
            for (uint32_t q = noff; q < size && k + 1 < sizeof(nm) && d[p + q]; ++q) nm[k++] = static_cast<char>(d[p + q]);
            nm[k] = 0;
            if (P.dylibs[0]) kstd::strcat_safe(P.dylibs, ", ", sizeof(P.dylibs));
            kstd::strcat_safe(P.dylibs, nm, sizeof(P.dylibs));
        } else if (cmd == 0x2 && size >= 16) { P.symbols = u32(d + p + 12); }              // LC_SYMTAB
        p += size;
    }
    P.entry = have_main ? text_base + entryoff : thread_pc;
    if (!P.entry) { P.error = "ponto de entrada Mach-O ausente"; return false; }
    return true;
}

// ------------------------------------------------------------------ pontes de chamadas
class Bridge : public X86Hooks, public A64Hooks {
public:
    GuestMem* mem = nullptr;
    Program* prog = nullptr;
    OmniFS* fs = nullptr;
    int cwd = 0;
    kbuf out{};
    kbuf events{};      // MessageBox etc.
    bool exited = false;
    int64_t exit_code = 0;
    uint64_t brk_base = 0, brk_cur = 0, mmap_next = MMAP_BASE;
    uint32_t syscalls = 0, api_calls = 0, unsupported = 0;
    X86Emu* x86 = nullptr;

    struct Fd { int node; uint64_t off; bool used; bool write; };
    Fd fds[32]{};

    void init_fds() { for (auto& f : fds) f = {-1, 0, false, false}; fds[0].used = fds[1].used = fds[2].used = true; fds[1].write = fds[2].write = true; }

    void emit(const char* s, size_t n) { out.append(s, n); }

    // Verdadeiro se o no for /disco/certificados, /disco/drivers ou estiver dentro de um deles.
    bool is_protected(int node) const {
        static const char* const roots[2] = {"/disco/certificados", "/disco/drivers"};
        for (const char* r : roots) {
            int pr = fs->resolve(r, 0);
            if (pr < 0) continue;
            int cur = node;
            for (int depth = 0; cur >= 0 && depth < 64; ++depth) {
                if (cur == pr) return true;
                cur = fs->node(cur).parent_idx;
            }
        }
        return false;
    }

    // ---------------- Linux / Darwin ----------------
    int64_t sys_write(int64_t fd, uint64_t buf, uint64_t len) {
        if (len > (16u << 20)) return -22;
        uint8_t* p = mem->host(buf, len);
        if (!p && len) { mem->clear_fault(); return -14; }
        if (fd == 1 || fd == 2) { emit(reinterpret_cast<const char*>(p), len); return static_cast<int64_t>(len); }
        if (fd < 0 || fd >= 32 || !fds[fd].used || fds[fd].node < 0 || !fds[fd].write) return -9;
        Fd& f = fds[fd];
        if (is_protected(f.node)) return -13;
        if (f.off > OmniFS::MAX_FILE_BYTES || len > OmniFS::MAX_FILE_BYTES - f.off) return -27;   // EFBIG
        const OmniNode& nd = fs->node(f.node);
        kbuf merged;
        merged.append(nd.content, kstd::min_u64(f.off, nd.size_bytes));
        while (merged.size < f.off) { if (!merged.push(0)) { merged.release(); return -12; } }
        merged.append(p, len);
        if (f.off + len < nd.size_bytes) merged.append(nd.content + f.off + len, nd.size_bytes - f.off - len);
        fs->write_bin(f.node, merged.data, merged.size, false);
        merged.release();
        f.off += len;
        return static_cast<int64_t>(len);
    }
    int64_t sys_read(int64_t fd, uint64_t buf, uint64_t len) {
        if (fd == 0) return 0; // stdin vazio
        if (fd < 0 || fd >= 32 || !fds[fd].used || fds[fd].node < 0) return -9;
        Fd& f = fds[fd];
        const OmniNode& nd = fs->node(f.node);
        uint64_t avail = nd.size_bytes > f.off ? nd.size_bytes - f.off : 0;
        uint64_t take = kstd::min_u64(avail, len);
        if (take && !mem->copy_in(buf, nd.content + f.off, take)) { mem->clear_fault(); return -14; }
        f.off += take;
        return static_cast<int64_t>(take);
    }
    int64_t sys_open(uint64_t path_ptr, int64_t flags) {
        char path[256];
        if (!mem->read_str(path_ptr, path, sizeof(path))) { mem->clear_fault(); return -14; }
        int node = fs->resolve(path, cwd);
        bool create = flags & 0x40, trunc = flags & 0x200, wr = (flags & 3) != 0;
        if (node < 0 && create) {
            char leaf[64];
            int parent = fs->resolve_parent(path, cwd, leaf, sizeof(leaf));
            if (parent >= 0 && !(is_protected(parent))) node = fs->create(parent, leaf, false);
            else if (parent >= 0) return -13;
        }
        if (node < 0) return -2;
        if (fs->node(node).is_dir) return -21;
        if ((wr || create || trunc) && is_protected(node)) return -13;   // EACCES: certificados/drivers somente leitura
        if (trunc && wr) fs->write(node, "", false);
        for (int i = 3; i < 32; ++i) if (!fds[i].used) { fds[i] = {node, 0, true, wr}; return i; }
        return -24;
    }
    int64_t sys_close(int64_t fd) { if (fd >= 3 && fd < 32 && fds[fd].used) { fds[fd].used = false; return 0; } return fd < 3 ? 0 : -9; }
    int64_t sys_mmap(uint64_t addr, uint64_t len) {
        (void)addr;
        len = (len + 0xFFF) & ~0xFFFULL;
        if (!len || len > (256ULL << 20)) return -12;
        uint64_t at = mmap_next;
        if (!mem->map(at, len, "mmap")) return -12;
        mmap_next += len + 0x10000;
        return static_cast<int64_t>(at);
    }
    int64_t sys_brk(uint64_t want) {
        if (want <= brk_cur) return static_cast<int64_t>(brk_cur);
        uint64_t end = (want + 0xFFFF) & ~0xFFFFULL;
        uint64_t cur_end = (brk_cur + 0xFFFF) & ~0xFFFFULL;
        if (end > cur_end && !mem->map(cur_end, end - cur_end, "brk")) return static_cast<int64_t>(brk_cur);
        brk_cur = want;
        return static_cast<int64_t>(brk_cur);
    }

    int64_t linux_call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2, bool arm) {
        ++syscalls;
        // numeros normalizados para a tabela x86_64
        if (arm) {
            switch (nr) {
                case 63: nr = 0; break; case 64: nr = 1; break; case 57: nr = 3; break; case 62: nr = 8; break;
                case 222: nr = 9; break; case 215: nr = 11; break; case 214: nr = 12; break; case 66: nr = 20; break;
                case 172: nr = 39; break; case 93: nr = 60; break; case 160: nr = 63; break; case 17: nr = 79; break;
                case 113: nr = 228; break; case 94: nr = 231; break; case 56: nr = 257; break; case 29: nr = 16; break;
                default: nr = 9999; break;
            }
        }
        switch (nr) {
            case 0: return sys_read(static_cast<int64_t>(a0), a1, a2);
            case 1: return sys_write(static_cast<int64_t>(a0), a1, a2);
            case 2: return sys_open(a0, static_cast<int64_t>(a1));
            case 257: return sys_open(a1, static_cast<int64_t>(a2));
            case 3: return sys_close(static_cast<int64_t>(a0));
            case 8: return 0;
            case 9: return sys_mmap(a0, a1);
            case 11: return 0;
            case 12: return sys_brk(a0);
            case 16: return -25;
            case 20: { // writev
                int64_t total = 0;
                for (uint64_t k = 0; k < a2 && k < 64; ++k) {
                    uint64_t base = mem->rd<uint64_t>(a1 + k * 16), len = mem->rd<uint64_t>(a1 + k * 16 + 8);
                    int64_t r = sys_write(static_cast<int64_t>(a0), base, len);
                    if (r < 0) return r;
                    total += r;
                }
                return total;
            }
            case 39: return 4242;
            case 60: case 231: exited = true; exit_code = static_cast<int64_t>(a0); return 0;
            case 63: { uint8_t z[390] = {0}; memcpy(z, "GiraOS", 6); memcpy(z + 65, "giraos", 6); memcpy(z + 130, "0.4.1", 5); memcpy(z + 260, arm ? "aarch64" : "x86_64", arm ? 7 : 6); mem->copy_in(a0, z, sizeof(z)); return 0; }
            case 79: { char p[128]; fs->build_path(cwd, p, sizeof(p)); mem->copy_in(a0, p, kstd::strlen(p) + 1); return static_cast<int64_t>(a0); }
            case 158: if (a0 == 0x1002 && x86) x86->s.fs_base = a1; return 0; // arch_prctl(ARCH_SET_FS)
            case 228: { uint64_t ts[2] = {0, 0}; mem->copy_in(a1, ts, 16); return 0; }
            default: ++unsupported; return -38; // ENOSYS
        }
    }

    int64_t darwin_call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
        ++syscalls;
        switch (nr & 0xFFFFFF) {
            case 1: exited = true; exit_code = static_cast<int64_t>(a0); return 0;
            case 3: return sys_read(static_cast<int64_t>(a0), a1, a2);
            case 4: return sys_write(static_cast<int64_t>(a0), a1, a2);
            case 5: return sys_open(a0, static_cast<int64_t>(a1));
            case 6: return sys_close(static_cast<int64_t>(a0));
            case 20: return 4242;
            case 197: return sys_mmap(a0, a1);
            default: ++unsupported; return -78;
        }
    }

    bool syscall(X86State& s) override {
        int64_t r;
        if (prog->os == Personality::DARWIN) {
            r = darwin_call(s.r[0], s.r[7], s.r[6], s.r[2]);
            s.cf = r < 0;
            s.r[0] = static_cast<uint64_t>(r < 0 ? -r : r);
        } else {
            r = linux_call(s.r[0], s.r[7], s.r[6], s.r[2], false);
            s.r[0] = static_cast<uint64_t>(r);
        }
        s.r[1] = s.rip;  // syscall destroi rcx/r11
        s.r[11] = 0x202;
        return !exited;
    }

    bool svc(A64State& s, uint32_t imm) override {
        int64_t r;
        if (prog->os == Personality::DARWIN || imm == 0x80) {
            r = darwin_call(s.x[16], s.x[0], s.x[1], s.x[2]);
            s.c = r < 0;
            s.x[0] = static_cast<uint64_t>(r < 0 ? -r : r);
        } else {
            r = linux_call(s.x[8], s.x[0], s.x[1], s.x[2], true);
            s.x[0] = static_cast<uint64_t>(r);
        }
        return !exited;
    }

    // ---------------- Win32 (x86_64, convencao Microsoft x64) ----------------
    bool is_thunk(uint64_t a) override { return prog && a >= THUNK_BASE && a < THUNK_BASE + prog->imports.size * 16 + 16; }

    uint64_t win_arg(X86State& s, int i) {
        switch (i) {
            case 0: return s.r[1];
            case 1: return s.r[2];
            case 2: return s.r[8];
            case 3: return s.r[9];
            default: return mem->rd<uint64_t>(s.r[4] + 8 + 32 + 8 * static_cast<uint64_t>(i - 4));
        }
    }

    // printf do convidado (formatos inteiros, %s, %c, %p, largura e '0'/'-').
    template <typename ArgFn>
    void format(const char* f, ArgFn next_arg, kbuf& dst) {
        for (; *f; ++f) {
            if (*f != '%') { dst.push(*f); continue; }
            ++f;
            if (*f == '%') { dst.push('%'); continue; }
            bool left = false, zero = false;
            while (*f == '-' || *f == '0') { if (*f == '-') left = true; else zero = true; ++f; }
            int width = 0;
            while (*f >= '0' && *f <= '9') { if (width < 4096) width = width * 10 + (*f - '0'); ++f; }
            if (width > 4096) width = 4096;
            int lng = 0;
            while (*f == 'l' || *f == 'h' || *f == 'z') { if (*f == 'l') ++lng; ++f; }
            char tmp[400];
            tmp[0] = 0;
            uint64_t v = (*f == 's' || *f == 'c' || *f == 'd' || *f == 'i' || *f == 'u' || *f == 'x' || *f == 'X' || *f == 'p') ? next_arg() : 0;
            switch (*f) {
                case 'd': case 'i': kstd::i64_to_str(lng ? static_cast<int64_t>(v) : static_cast<int64_t>(static_cast<int32_t>(v)), tmp); break;
                case 'u': kstd::u64_to_str(lng ? v : (v & 0xFFFFFFFFULL), tmp); break;
                case 'x': case 'X': case 'p': {
                    uint64_t x = (*f == 'p' || lng) ? v : (v & 0xFFFFFFFFULL);
                    char h[24]; kstd::u64_to_hex(x, h);
                    kstd::strcpy_safe(tmp, *f == 'p' ? h : h + 2, sizeof(tmp));
                    if (*f == 'x') for (char* c = tmp; *c; ++c) *c = kstd::to_lower(*c);
                    break;
                }
                case 'c': tmp[0] = static_cast<char>(v); tmp[1] = 0; break;
                case 's': if (!mem->read_str(v, tmp, sizeof(tmp))) { mem->clear_fault(); kstd::strcpy_safe(tmp, "(null)", sizeof(tmp)); } break;
                default: tmp[0] = '%'; tmp[1] = *f; tmp[2] = 0; break;
            }
            int len = static_cast<int>(kstd::strlen(tmp));
            if (!left) for (int k = len; k < width; ++k) dst.push(zero ? '0' : ' ');
            dst.append(tmp);
            if (left) for (int k = len; k < width; ++k) dst.push(' ');
            if (!*f) break;
        }
    }

    bool thunk(X86State& s, uint64_t addr) override {
        size_t idx = static_cast<size_t>((addr - THUNK_BASE) / 16);
        uint64_t ret = mem->rd<uint64_t>(s.r[4]);
        s.r[4] += 8;
        s.rip = ret;
        if (idx >= prog->imports.size) { exited = true; exit_code = static_cast<int64_t>(static_cast<int32_t>(s.r[0])); return false; } // retorno do entry
        Import& im = prog->imports[idx];
        ++im.calls;
        ++api_calls;
        const char* n = im.name;
        uint64_t r = 0;
        im.known = true;
        if (kstd::streq(n, "GetStdHandle")) r = 0x10 + ((0 - static_cast<uint32_t>(s.r[1])) - 10);
        else if (kstd::streq(n, "WriteFile") || kstd::streq(n, "WriteConsoleA")) {
            uint64_t h = s.r[1], buf = s.r[2], len = s.r[8] & 0xFFFFFFFF, wr = s.r[9];
            if (h == 0x11 || h == 0x12) { uint8_t* p = mem->host(buf, len); if (p) emit(reinterpret_cast<char*>(p), len); else mem->clear_fault(); }
            if (wr) mem->wr<uint32_t>(wr, static_cast<uint32_t>(len));
            r = 1;
        } else if (kstd::streq(n, "ExitProcess") || kstd::streq(n, "exit") || kstd::streq(n, "_exit")) {
            exited = true; exit_code = static_cast<int64_t>(static_cast<int32_t>(s.r[1])); s.r[0] = 0; return false;
        } else if (kstd::streq(n, "puts")) {
            char t[1024]; if (!mem->read_str(s.r[1], t, sizeof(t))) mem->clear_fault();
            out.append(t); out.push('\n'); r = 0;
        } else if (kstd::streq(n, "printf")) {
            char fmt[1024]; if (!mem->read_str(s.r[1], fmt, sizeof(fmt))) mem->clear_fault();
            int k = 1;
            kbuf tmp;
            format(fmt, [&]() { return win_arg(s, k++); }, tmp);
            out.append(tmp.c_str(), tmp.size);
            r = tmp.size;
            tmp.release();
        } else if (kstd::streq(n, "putchar")) { char c = static_cast<char>(s.r[1]); emit(&c, 1); r = s.r[1]; }
        else if (kstd::streq(n, "strlen") || kstd::streq(n, "lstrlenA")) { char t[4096]; mem->read_str(s.r[1], t, sizeof(t)); r = kstd::strlen(t); }
        else if (kstd::streq(n, "MessageBoxA")) {
            char text[256], cap[128];
            mem->read_str(s.r[2], text, sizeof(text));
            if (!mem->read_str(s.r[8], cap, sizeof(cap))) cap[0] = 0;
            mem->clear_fault();
            events.append("[MessageBox] "); events.append(cap); events.append(": "); events.append(text); events.push('\n');
            out.append("[MessageBox] "); out.append(cap); out.append(": "); out.append(text); out.push('\n');
            r = 1;
        } else if (kstd::streq(n, "GetCommandLineA")) r = cmdline_addr;
        else if (kstd::streq(n, "GetLastError") || kstd::streq(n, "Sleep") || kstd::streq(n, "SetConsoleOutputCP")) r = 0;
        else if (kstd::streq(n, "GetTickCount") || kstd::streq(n, "GetTickCount64")) r = x86 ? x86->executed / 1000 : 0;
        else if (kstd::streq(n, "GetProcessHeap")) r = 0x7000;
        else if (kstd::streq(n, "HeapAlloc") || kstd::streq(n, "malloc") || kstd::streq(n, "VirtualAlloc")) {
            uint64_t sz = kstd::streq(n, "HeapAlloc") ? s.r[8] : (kstd::streq(n, "VirtualAlloc") ? s.r[2] : s.r[1]);
            int64_t a = sys_mmap(0, sz ? sz : 16);
            r = a < 0 ? 0 : static_cast<uint64_t>(a);
        } else if (kstd::streq(n, "HeapFree") || kstd::streq(n, "free") || kstd::streq(n, "VirtualFree")) r = 1;
        else { im.known = false; ++unsupported; r = 0; }
        s.r[0] = r;
        return true;
    }

    uint64_t cmdline_addr = 0;

    void release() { out.release(); events.release(); }
};

// ------------------------------------------------------------------ execucao
struct RunResult {
    bool loaded = false, ok = false;
    BinFormat fmt = BinFormat::UNKNOWN;
    Arch arch = Arch::UNKNOWN;
    int64_t exit_code = 0;
    uint64_t instructions = 0;
    uint32_t syscalls = 0, api_calls = 0, unsupported = 0;
    StopReason stop = StopReason::RUNNING;
    char error[160] = {0};
    kbuf output{};
    kbuf events{};
    void release() { output.release(); events.release(); }
};

inline BinFormat sniff(const uint8_t* d, size_t n) {
    if (n >= 4 && !memcmp(d, "\x7f" "ELF", 4)) return BinFormat::ELF;
    if (n >= 2 && !memcmp(d, "MZ", 2)) return BinFormat::PE;
    if (n >= 4 && u32(d) == 0xFEEDFACF) return BinFormat::MACHO;
    return BinFormat::UNKNOWN;
}

// Carrega e executa um binario nativo no motor de CPU apropriado (interpretado),
// independentemente da arquitetura hospedeira.
inline RunResult run_native(const uint8_t* d, size_t n, OmniFS& fs, int cwd, uint64_t budget = 2000000000ULL) {
    RunResult R;
    GuestMem mem;
    Program P;
    BinFormat f = sniff(d, n);
    bool ok = f == BinFormat::ELF ? load_elf(d, n, mem, P) : f == BinFormat::PE ? load_pe(d, n, mem, P) : f == BinFormat::MACHO ? load_macho(d, n, mem, P) : false;
    R.fmt = P.fmt; R.arch = P.arch;
    if (!ok) {
        kstd::strcpy_safe(R.error, P.error ? P.error : "formato executavel desconhecido", sizeof(R.error));
        mem.release(); P.release();
        return R;
    }
    R.loaded = true;
    // pilha + paginas de ponte
    uint8_t* stack = mem.map(STACK_TOP - STACK_SIZE, STACK_SIZE, "pilha");
    if (P.imports.size) mem.map(THUNK_BASE, (P.imports.size * 16 + 0x1000) & ~0xFFFULL, "pontes");
    if (!stack) { kstd::strcpy_safe(R.error, "sem memoria para a pilha", sizeof(R.error)); mem.release(); P.release(); return R; }
    Bridge B;
    B.mem = &mem; B.prog = &P; B.fs = &fs; B.cwd = cwd;
    B.init_fds();
    B.brk_base = B.brk_cur = (P.image_end + 0x100000) & ~0xFFFFULL;
    // argv/envp/auxv no topo da pilha (ABI System V / Darwin)
    uint64_t sp = STACK_TOP - 256;
    const char* argv0 = "programa";
    mem.copy_in(sp, argv0, 9);
    uint64_t argv0_addr = sp;
    mem.copy_in(sp + 32, "programa", 9);
    B.cmdline_addr = sp + 32;
    sp -= 128;
    sp &= ~15ULL;
    uint64_t frame[] = {1, argv0_addr, 0, 0, 6, 4096, 25, argv0_addr, 0, 0};
    mem.copy_in(sp, frame, sizeof(frame));
    if (P.arch == Arch::X86_64) {
        X86Emu cpu;
        cpu.mem = &mem; cpu.hooks = &B;
        B.x86 = &cpu;
        cpu.s.rip = P.entry;
        cpu.s.r[4] = sp;
        if (P.os == Personality::WINDOWS || (P.os == Personality::DARWIN && P.entry)) {
            // Win64: rsp = 8 mod 16 na entrada; endereco de retorno = ponte de saida
            uint64_t s2 = (sp - 64) & ~15ULL;
            cpu.s.r[4] = s2 - 8;
            mem.wr<uint64_t>(cpu.s.r[4], THUNK_BASE + P.imports.size * 16);
            if (P.os == Personality::DARWIN) { cpu.s.r[7] = 1; cpu.s.r[6] = sp + 8; }
            if (!P.imports.size) mem.map(THUNK_BASE, 0x1000, "pontes");
        }
        cpu.run(budget);
        R.stop = cpu.stop; R.instructions = cpu.executed;
        if (cpu.stop == StopReason::BAD_OPCODE) {
            char hx[24]; kstd::strcpy_safe(R.error, "opcode x86 nao suportado ", sizeof(R.error));
            kstd::u64_to_hex(cpu.bad_op[0], hx, 2); kstd::strcat_safe(R.error, hx, sizeof(R.error));
            kstd::strcat_safe(R.error, " ", sizeof(R.error)); kstd::u64_to_hex(cpu.bad_op[1], hx, 2); kstd::strcat_safe(R.error, hx, sizeof(R.error));
            kstd::strcat_safe(R.error, " em ", sizeof(R.error)); kstd::u64_to_hex(cpu.bad_rip, hx); kstd::strcat_safe(R.error, hx, sizeof(R.error));
        }
    } else {
        A64Emu cpu;
        cpu.mem = &mem; cpu.hooks = &B;
        cpu.s.pc = P.entry;
        cpu.s.sp = sp;
        if (P.os == Personality::DARWIN) {
            // LC_MAIN: main(argc, argv); retorno via ponte que chama exit
            uint8_t* t = mem.map(THUNK_BASE, 0x1000, "pontes");
            uint32_t exit_thunk[] = {0xD2800030u, 0xD4001001u}; // mov x16,#1 ; svc #0x80
            if (t) memcpy(t, exit_thunk, sizeof(exit_thunk));
            cpu.s.x[30] = THUNK_BASE;
            cpu.s.x[0] = 1; cpu.s.x[1] = sp + 8;
        }
        cpu.run(budget);
        R.stop = cpu.stop; R.instructions = cpu.executed;
        if (cpu.stop == StopReason::BAD_OPCODE) {
            char hx[24]; kstd::strcpy_safe(R.error, "instrucao ARM64 nao suportada ", sizeof(R.error));
            kstd::u64_to_hex(cpu.bad_insn, hx, 8); kstd::strcat_safe(R.error, hx, sizeof(R.error));
            kstd::strcat_safe(R.error, " em ", sizeof(R.error)); kstd::u64_to_hex(cpu.bad_pc, hx); kstd::strcat_safe(R.error, hx, sizeof(R.error));
        }
    }
    if (R.stop == StopReason::FAULT && !R.error[0]) {
        char hx[24]; kstd::strcpy_safe(R.error, "falha de memoria do convidado em ", sizeof(R.error));
        kstd::u64_to_hex(mem.fault_addr(), hx); kstd::strcat_safe(R.error, hx, sizeof(R.error));
    }
    if (R.stop == StopReason::BUDGET) kstd::strcpy_safe(R.error, "limite de instrucoes atingido", sizeof(R.error));
    R.ok = B.exited;
    R.exit_code = B.exit_code;
    R.syscalls = B.syscalls; R.api_calls = B.api_calls; R.unsupported = B.unsupported;
    R.output.append(B.out.c_str(), B.out.size);
    R.events.append(B.events.c_str(), B.events.size);
    B.release();
    mem.release();
    P.release();
    return R;
}
} // namespace compat

