#pragma once
#include "cc.hpp"

// GiraForge CC — backends de codigo de maquina (x86_64 e AArch64) e ligador
// ELF64 estatico. Cada operacao da IR vira uma sequencia fixa de instrucoes
// reais; saltos, chamadas e enderecos absolutos sao corrigidos na ligacao.
namespace forge::cc {

enum class Target : uint8_t { X86_64, ARM64 };
constexpr uint64_t LOAD_BASE = 0x400000;
constexpr uint64_t CODE_OFF = 0x80;

struct Image {
    kbuf bytes;           // arquivo ELF completo
    uint64_t entry = 0;
    uint64_t code_size = 0, data_size = 0, bss_size = 0;
    uint32_t functions = 0;
    void release() { bytes.release(); }
};

class Backend {
public:
    Target target;
    explicit Backend(Target t) : target(t) {}
    const char* error = nullptr;

    bool build(Program& p, Image& img) {
        code_.clear();
        func_off_.resize(p.funcs.size);
        // _start
        size_t main_call;
        if (target == Target::X86_64) {
            b(0x48); b(0x8B); b(0x04); b(0x24);                 // mov rax,[rsp]   (argc)
            b(0x48); b(0x8D); b(0x4C); b(0x24); b(0x08);        // lea rcx,[rsp+8] (argv)
            b(0x51); b(0x50);                                    // push rcx ; push rax
            b(0xE8); main_call = code_.size; d32(0);             // call main
            b(0x48); b(0x89); b(0xC7);                           // mov rdi,rax
            b(0xB8); d32(60); b(0x0F); b(0x05);                  // exit
        } else {
            w(0xF94003E0); w(0x910023E1); w(0xF81F0FE1); w(0xF81F0FE0);
            main_call = code_.size; w(0x94000000);
            w(0xD2800BA8); w(0xD4000001);
        }
        calls_.push({main_call, p.main_idx});
        // eliminacao de codigo morto: so liga funcoes alcancaveis a partir de main
        kvec<uint8_t> live;
        live.resize(p.funcs.size);
        kvec<int> work;
        live[static_cast<size_t>(p.main_idx)] = 1;
        work.push(p.main_idx);
        for (size_t i = 0; i < p.relocs.size; ++i) if (p.relocs[i].to_func && !live[static_cast<size_t>(p.relocs[i].target)]) { live[static_cast<size_t>(p.relocs[i].target)] = 1; work.push(static_cast<int>(p.relocs[i].target)); }
        while (work.size) {
            int f = work.back();
            work.size--;
            kvec<IrOp>& ir = p.code[static_cast<size_t>(f)];
            for (size_t i = 0; i < ir.size; ++i)
                if ((ir[i].op == I_CALL || ir[i].op == I_LEA_FUNC) && !live[static_cast<size_t>(ir[i].v)]) { live[static_cast<size_t>(ir[i].v)] = 1; work.push(static_cast<int>(ir[i].v)); }
        }
        work.release();
        uint32_t nlive = 0;
        for (size_t f = 0; f < p.funcs.size; ++f) {
            if (!live[f]) { func_off_[f] = 0; continue; }
            ++nlive;
            align(16);
            func_off_[f] = static_cast<int64_t>(code_.size);
            if (!lower(p.code[f])) { live.release(); return false; }
        }
        align(16);
        uint64_t code_size = code_.size;
        uint64_t data_va = LOAD_BASE + CODE_OFF + code_size;
        uint64_t data_size = p.data.size;
        uint64_t bss_va = (data_va + data_size + 15) & ~uint64_t(15);
        uint64_t bss_size = static_cast<uint64_t>(p.bss);
        // correcoes
        for (size_t i = 0; i < calls_.size; ++i) {
            int64_t from = static_cast<int64_t>(calls_[i].at);
            int64_t to = func_off_[static_cast<size_t>(calls_[i].func)];
            if (target == Target::X86_64) put32(calls_[i].at, static_cast<uint32_t>(to - (from + 4)));
            else { int64_t rel = (to - from) / 4; patch_w(calls_[i].at, 0x94000000u | (static_cast<uint32_t>(rel) & 0x3FFFFFF)); }
        }
        for (size_t i = 0; i < abs_.size; ++i) {
            uint64_t v;
            if (abs_[i].to_func) v = LOAD_BASE + CODE_OFF + static_cast<uint64_t>(func_off_[static_cast<size_t>(abs_[i].v)]);
            else if (abs_[i].v >= BSS_FLAG) v = bss_va + static_cast<uint64_t>(abs_[i].v - BSS_FLAG);
            else v = data_va + static_cast<uint64_t>(abs_[i].v);
            set_abs(abs_[i].at, v);
        }
        // dados: ponteiros absolutos
        kbuf data;
        data.append(p.data.c_str(), p.data.size);
        for (size_t i = 0; i < p.relocs.size; ++i) {
            const Program::Reloc& r = p.relocs[i];
            uint64_t v = r.to_func ? LOAD_BASE + CODE_OFF + static_cast<uint64_t>(func_off_[static_cast<size_t>(r.target)])
                                   : (r.target >= BSS_FLAG ? bss_va + static_cast<uint64_t>(r.target - BSS_FLAG) : data_va + static_cast<uint64_t>(r.target));
            for (int k = 0; k < 8; ++k) data.data[r.at + k] = static_cast<char>(v >> (8 * k));
        }
        // ELF
        kbuf& o = img.bytes;
        o.clear();
        uint64_t filesz = CODE_OFF + code_size + data_size;
        uint64_t memsz = (bss_va - LOAD_BASE) + bss_size;
        uint8_t eh[64] = {0x7F, 'E', 'L', 'F', 2, 1, 1, 0};
        auto p16 = [](uint8_t* d, uint16_t v) { d[0] = static_cast<uint8_t>(v); d[1] = static_cast<uint8_t>(v >> 8); };
        auto p32 = [](uint8_t* d, uint32_t v) { for (int k = 0; k < 4; ++k) d[k] = static_cast<uint8_t>(v >> (8 * k)); };
        auto p64 = [](uint8_t* d, uint64_t v) { for (int k = 0; k < 8; ++k) d[k] = static_cast<uint8_t>(v >> (8 * k)); };
        p16(eh + 16, 2);
        p16(eh + 18, target == Target::X86_64 ? 62 : 183);
        p32(eh + 20, 1);
        p64(eh + 24, LOAD_BASE + CODE_OFF);
        p64(eh + 32, 64);
        p16(eh + 52, 64);
        p16(eh + 54, 56);
        p16(eh + 56, 1);
        p16(eh + 58, 64);
        uint8_t ph[56] = {0};
        p32(ph, 1);
        p32(ph + 4, 7);
        p64(ph + 8, 0);
        p64(ph + 16, LOAD_BASE);
        p64(ph + 24, LOAD_BASE);
        p64(ph + 32, filesz);
        p64(ph + 40, memsz);
        p64(ph + 48, target == Target::X86_64 ? 0x1000 : 0x10000);
        o.append(eh, 64);
        o.append(ph, 56);
        while (o.size < CODE_OFF) o.push(0);
        o.append(code_.data, code_.size);
        o.append(data.c_str(), data.size);
        data.release();
        img.entry = LOAD_BASE + CODE_OFF;
        img.code_size = code_size;
        img.data_size = data_size;
        img.bss_size = bss_size;
        img.functions = nlive;
        live.release();
        return true;
    }

    void release() { code_.release(); func_off_.release(); calls_.release(); abs_.release(); labels_.release(); jfix_.release(); }

private:
    kvec<uint8_t> code_{};
    kvec<int64_t> func_off_{};
    struct CallFix { size_t at; int func; };
    kvec<CallFix> calls_{};
    struct AbsFix { size_t at; bool to_func; int64_t v; };
    kvec<AbsFix> abs_{};
    kvec<int64_t> labels_{};
    struct JFix { size_t at; int label; uint8_t kind; }; // kind: 0 rel32 x86 ; 1 b ; 2 cbz/cbnz
    kvec<JFix> jfix_{};

    void b(uint8_t v) { code_.push(v); }
    void d32(uint32_t v) { for (int k = 0; k < 4; ++k) b(static_cast<uint8_t>(v >> (8 * k))); }
    void d64(uint64_t v) { for (int k = 0; k < 8; ++k) b(static_cast<uint8_t>(v >> (8 * k))); }
    void w(uint32_t v) { d32(v); }
    void put32(size_t at, uint32_t v) { for (int k = 0; k < 4; ++k) code_[at + k] = static_cast<uint8_t>(v >> (8 * k)); }
    void patch_w(size_t at, uint32_t v) { put32(at, v); }
    uint32_t get32(size_t at) const { return static_cast<uint32_t>(code_[at]) | (static_cast<uint32_t>(code_[at + 1]) << 8) | (static_cast<uint32_t>(code_[at + 2]) << 16) | (static_cast<uint32_t>(code_[at + 3]) << 24); }
    void align(size_t a) {
        while (code_.size % a) { if (target == Target::X86_64) b(0xCC); else w(0xD503201F); }
    }

    // ---------- x86_64
    void x_imm(int64_t v) {
        if (v >= -2147483648LL && v <= 2147483647LL) { b(0x48); b(0xC7); b(0xC0); d32(static_cast<uint32_t>(v)); }
        else { b(0x48); b(0xB8); d64(static_cast<uint64_t>(v)); }
    }
    void x_lea_rbp(int64_t disp) { b(0x48); b(0x8D); b(0x85); d32(static_cast<uint32_t>(disp)); }
    void x_abs(bool fn, int64_t v) { b(0x48); b(0xB8); abs_.push({code_.size, fn, v}); d64(0); }
    void x_pop_rcx() { b(0x59); }

    // ---------- AArch64
    void a_imm(int reg, int64_t v, bool fixed4 = false) {
        uint64_t u = static_cast<uint64_t>(v);
        uint32_t rd = static_cast<uint32_t>(reg);
        if (!fixed4 && v < 0 && v >= -65536) { w(0x92800000u | (static_cast<uint32_t>(~u & 0xFFFF) << 5) | rd); return; } // movn
        w(0xD2800000u | (static_cast<uint32_t>(u & 0xFFFF) << 5) | rd);
        for (uint32_t hw = 1; hw < 4; ++hw) {
            uint32_t chunk = static_cast<uint32_t>((u >> (16 * hw)) & 0xFFFF);
            if (chunk || fixed4) w(0xF2800000u | (hw << 21) | (chunk << 5) | rd);
        }
    }
    void a_abs(bool fn, int64_t v) { abs_.push({code_.size, fn, v}); a_imm(0, 0, true); }
    void a_pop_x1() { w(0xF84107E1); }

    void set_abs(size_t at, uint64_t v) {
        if (target == Target::X86_64) { for (int k = 0; k < 8; ++k) code_[at + k] = static_cast<uint8_t>(v >> (8 * k)); return; }
        for (uint32_t hw = 0; hw < 4; ++hw) {
            uint32_t ins = get32(at + 4 * hw);
            ins = (ins & ~(0xFFFFu << 5)) | (static_cast<uint32_t>((v >> (16 * hw)) & 0xFFFF) << 5);
            put32(at + 4 * hw, ins);
        }
    }

    static uint32_t a_cond(int ck) {
        switch (ck) { case CK_EQ: return 0; case CK_NE: return 1; case CK_SLT: return 11; case CK_SLE: return 13; case CK_SGT: return 12; case CK_SGE: return 10;
                      case CK_ULT: return 3; case CK_ULE: return 9; case CK_UGT: return 8; default: return 2; }
    }
    static uint8_t x_setcc(int ck) {
        switch (ck) { case CK_EQ: return 0x94; case CK_NE: return 0x95; case CK_SLT: return 0x9C; case CK_SLE: return 0x9E; case CK_SGT: return 0x9F; case CK_SGE: return 0x9D;
                      case CK_ULT: return 0x92; case CK_ULE: return 0x96; case CK_UGT: return 0x97; default: return 0x93; }
    }

    void jump(int kind_op, int label) {
        // kind_op: 0 jmp, 1 jz, 2 jnz
        if (target == Target::X86_64) {
            if (kind_op == 0) b(0xE9);
            else { b(0x48); b(0x85); b(0xC0); b(0x0F); b(kind_op == 1 ? 0x84 : 0x85); }
            jfix_.push({code_.size, label, 0});
            d32(0);
        } else {
            if (kind_op == 0) { jfix_.push({code_.size, label, 1}); w(0x14000000); }
            else { jfix_.push({code_.size, label, 2}); w(kind_op == 1 ? 0xB4000000 : 0xB5000000); }
        }
    }

    bool lower(kvec<IrOp>& ir) {
        labels_.clear();
        jfix_.clear();
        int maxl = 0;
        for (size_t i = 0; i < ir.size; ++i) if (ir[i].op == I_LABEL && ir[i].v > maxl) maxl = static_cast<int>(ir[i].v);
        for (size_t i = 0; i < ir.size; ++i) if ((ir[i].op == I_JMP || ir[i].op == I_JZ || ir[i].op == I_JNZ) && ir[i].v > maxl) maxl = static_cast<int>(ir[i].v);
        labels_.resize(static_cast<size_t>(maxl) + 1);
        for (size_t i = 0; i <= static_cast<size_t>(maxl); ++i) labels_[i] = -1;
        bool x = target == Target::X86_64;
        for (size_t i = 0; i < ir.size; ++i) {
            const IrOp& o = ir[i];
            switch (o.op) {
                case I_IMM: if (x) x_imm(o.v); else a_imm(0, o.v); break;
                case I_LEA_LOCAL:
                    if (x) x_lea_rbp(o.v);
                    else { a_imm(9, o.v); w(0x8B090000u | (29u << 5)); } // add x0, x29, x9
                    break;
                case I_LEA_ARG:
                    if (x) x_lea_rbp(16 + 8 * o.v);
                    else { int64_t off = 16 + 16 * o.v; if (off < 4096) w(0x91000000u | (static_cast<uint32_t>(off) << 10) | (29u << 5)); else { a_imm(9, off); w(0x8B090000u | (29u << 5)); } }
                    break;
                case I_LEA_DATA: if (x) x_abs(false, o.v); else a_abs(false, o.v); break;
                case I_LEA_FUNC: if (x) x_abs(true, o.v); else a_abs(true, o.v); break;
                case I_LOAD:
                    if (x) {
                        switch (o.sz) {
                            case 1: b(0x48); b(0x0F); b(o.sgn ? 0xBE : 0xB6); b(0x00); break;
                            case 2: b(0x48); b(0x0F); b(o.sgn ? 0xBF : 0xB7); b(0x00); break;
                            case 4: if (o.sgn) { b(0x48); b(0x63); b(0x00); } else { b(0x8B); b(0x00); } break;
                            default: b(0x48); b(0x8B); b(0x00); break;
                        }
                    } else {
                        switch (o.sz) {
                            case 1: w(o.sgn ? 0x39800000 : 0x39400000); break;
                            case 2: w(o.sgn ? 0x79800000 : 0x79400000); break;
                            case 4: w(o.sgn ? 0xB9800000 : 0xB9400000); break;
                            default: w(0xF9400000); break;
                        }
                    }
                    break;
                case I_STORE:
                    if (x) {
                        x_pop_rcx();
                        switch (o.sz) { case 1: b(0x88); b(0x01); break; case 2: b(0x66); b(0x89); b(0x01); break; case 4: b(0x89); b(0x01); break; default: b(0x48); b(0x89); b(0x01); break; }
                    } else {
                        a_pop_x1();
                        switch (o.sz) { case 1: w(0x39000020); break; case 2: w(0x79000020); break; case 4: w(0xB9000020); break; default: w(0xF9000020); break; }
                    }
                    break;
                case I_PUSH: if (x) b(0x50); else w(0xF81F0FE0); break;
                case I_POP: if (x) x_pop_rcx(); else a_pop_x1(); break;
                case I_BIN:
                    if (x) {
                        x_pop_rcx();
                        switch (o.v) {
                            case BK_ADD: b(0x48); b(0x01); b(0xC8); break;
                            case BK_SUB: b(0x48); b(0x29); b(0xC1); b(0x48); b(0x89); b(0xC8); break;
                            case BK_MUL: b(0x48); b(0x0F); b(0xAF); b(0xC1); break;
                            case BK_AND: b(0x48); b(0x21); b(0xC8); break;
                            case BK_OR: b(0x48); b(0x09); b(0xC8); break;
                            case BK_XOR: b(0x48); b(0x31); b(0xC8); break;
                            case BK_SDIV: case BK_SMOD: b(0x48); b(0x91); b(0x48); b(0x99); b(0x48); b(0xF7); b(0xF9); if (o.v == BK_SMOD) { b(0x48); b(0x89); b(0xD0); } break;
                            case BK_UDIV: case BK_UMOD: b(0x48); b(0x91); b(0x31); b(0xD2); b(0x48); b(0xF7); b(0xF1); if (o.v == BK_UMOD) { b(0x48); b(0x89); b(0xD0); } break;
                            case BK_SHL: b(0x48); b(0x91); b(0x48); b(0xD3); b(0xE0); break;
                            case BK_SAR: b(0x48); b(0x91); b(0x48); b(0xD3); b(0xF8); break;
                            case BK_SHR: b(0x48); b(0x91); b(0x48); b(0xD3); b(0xE8); break;
                            default: error = "operacao binaria desconhecida"; return false;
                        }
                    } else {
                        a_pop_x1();
                        switch (o.v) {
                            case BK_ADD: w(0x8B000020); break;
                            case BK_SUB: w(0xCB000020); break;
                            case BK_MUL: w(0x9B007C20); break;
                            case BK_AND: w(0x8A000020); break;
                            case BK_OR: w(0xAA000020); break;
                            case BK_XOR: w(0xCA000020); break;
                            case BK_SDIV: w(0x9AC00C20); break;
                            case BK_UDIV: w(0x9AC00820); break;
                            case BK_SMOD: w(0x9AC00C22); w(0x9B008440); break;
                            case BK_UMOD: w(0x9AC00822); w(0x9B008440); break;
                            case BK_SHL: w(0x9AC02020); break;
                            case BK_SHR: w(0x9AC02420); break;
                            case BK_SAR: w(0x9AC02820); break;
                            default: error = "operacao binaria desconhecida"; return false;
                        }
                    }
                    break;
                case I_CMP:
                    if (x) { x_pop_rcx(); b(0x48); b(0x39); b(0xC1); b(0x0F); b(x_setcc(static_cast<int>(o.v))); b(0xC0); b(0x48); b(0x0F); b(0xB6); b(0xC0); }
                    else { a_pop_x1(); w(0xEB00003F); w(0x9A9F07E0u | ((a_cond(static_cast<int>(o.v)) ^ 1u) << 12)); }
                    break;
                case I_NEG: if (x) { b(0x48); b(0xF7); b(0xD8); } else w(0xCB0003E0); break;
                case I_NOT: if (x) { b(0x48); b(0xF7); b(0xD0); } else w(0xAA2003E0); break;
                case I_LNOT:
                    if (x) { b(0x48); b(0x85); b(0xC0); b(0x0F); b(0x94); b(0xC0); b(0x48); b(0x0F); b(0xB6); b(0xC0); }
                    else { w(0xF100001F); w(0x9A9F17E0); }
                    break;
                case I_CAST:
                    if (x) {
                        switch (o.sz) {
                            case 1: b(0x48); b(0x0F); b(o.sgn ? 0xBE : 0xB6); b(0xC0); break;
                            case 2: b(0x48); b(0x0F); b(o.sgn ? 0xBF : 0xB7); b(0xC0); break;
                            case 4: if (o.sgn) { b(0x48); b(0x63); b(0xC0); } else { b(0x89); b(0xC0); } break;
                            default: break;
                        }
                    } else {
                        switch (o.sz) {
                            case 1: w(o.sgn ? 0x93401C00 : 0x53001C00); break;
                            case 2: w(o.sgn ? 0x93403C00 : 0x53003C00); break;
                            case 4: w(o.sgn ? 0x93407C00 : 0x2A0003E0); break;
                            default: break;
                        }
                    }
                    break;
                case I_JMP: jump(0, static_cast<int>(o.v)); break;
                case I_JZ: jump(1, static_cast<int>(o.v)); break;
                case I_JNZ: jump(2, static_cast<int>(o.v)); break;
                case I_LABEL: labels_[static_cast<size_t>(o.v)] = static_cast<int64_t>(code_.size); break;
                case I_CALL:
                    if (x) { b(0xE8); calls_.push({code_.size, static_cast<int>(o.v)}); d32(0); }
                    else { calls_.push({code_.size, static_cast<int>(o.v)}); w(0x94000000); }
                    break;
                case I_CALLACC: if (x) { b(0xFF); b(0xD0); } else w(0xD63F0000); break;
                case I_ADDSP:
                    if (x) { b(0x48); b(0x81); b(0xC4); d32(static_cast<uint32_t>(8 * o.v)); }
                    else { int64_t n = 16 * o.v; if (n >= 4096) { error = "argumentos demais"; return false; } w(0x910003FFu | (static_cast<uint32_t>(n) << 10)); }
                    break;
                case I_ENTER:
                    if (x) { b(0x55); b(0x48); b(0x89); b(0xE5); if (o.v) { b(0x48); b(0x81); b(0xEC); d32(static_cast<uint32_t>(o.v)); } }
                    else {
                        w(0xA9BF7BFD); w(0x910003FD);
                        if (o.v > 0 && o.v < 4096) w(0xD10003FFu | (static_cast<uint32_t>(o.v) << 10));
                        else if (o.v >= 4096) { a_imm(9, o.v); w(0xCB2963FF); }
                    }
                    break;
                case I_RET: if (x) { b(0xC9); b(0xC3); } else { w(0x910003BF); w(0xA8C17BFD); w(0xD65F03C0); } break;
                case I_VAPTR: if (x) { b(0x48); b(0x8D); b(0x44); b(0xC5); b(0x10); } else { w(0xD37CEC00); w(0x8B1D0000); w(0x91004000); } break;
                case I_VASTRIDE: if (x) x_imm(8); else a_imm(0, 16); break;
                case I_SYSCALL: if (!syscall(static_cast<int>(o.v))) return false; break;
                case I_COPY:
                    if (x) { b(0x48); b(0x89); b(0xC6); b(0x5F); b(0x48); b(0xC7); b(0xC1); d32(static_cast<uint32_t>(o.v)); b(0xF3); b(0xA4); }
                    else { a_pop_x1(); a_imm(2, o.v); w(0xB40000A2); w(0x38401403); w(0x38001423); w(0xD1000442); w(0x17FFFFFC); }
                    break;
                case I_ZERO:
                    if (x) { b(0x48); b(0x89); b(0xC7); b(0x31); b(0xC0); b(0x48); b(0xC7); b(0xC1); d32(static_cast<uint32_t>(o.v)); b(0xF3); b(0xAA); }
                    else { a_imm(2, o.v); w(0xB4000082); w(0x3800141F); w(0xD1000442); w(0x17FFFFFD); }
                    break;
                default: error = "operacao IR desconhecida"; return false;
            }
        }
        for (size_t i = 0; i < jfix_.size; ++i) {
            int64_t to = labels_[static_cast<size_t>(jfix_[i].label)];
            if (to < 0) { error = "rotulo indefinido (goto para rotulo inexistente?)"; return false; }
            int64_t from = static_cast<int64_t>(jfix_[i].at);
            if (jfix_[i].kind == 0) put32(jfix_[i].at, static_cast<uint32_t>(to - (from + 4)));
            else if (jfix_[i].kind == 1) patch_w(jfix_[i].at, 0x14000000u | (static_cast<uint32_t>((to - from) / 4) & 0x3FFFFFF));
            else {
                int64_t rel = (to - from) / 4;
                if (rel < -(1 << 18) || rel >= (1 << 18)) { error = "funcao grande demais para desvio condicional AArch64"; return false; }
                patch_w(jfix_[i].at, get32(jfix_[i].at) | ((static_cast<uint32_t>(rel) & 0x7FFFF) << 5));
            }
        }
        return true;
    }

    bool syscall(int kind) {
        if (target == Target::X86_64) {
            auto ld = [&](uint8_t modrm_reg, uint8_t disp) { b(0x48); b(0x8B); b(static_cast<uint8_t>(0x45 | (modrm_reg << 3))); b(disp); }; // mov r64,[rbp+disp8]
            switch (kind) {
                case SYS_WRITE: case SYS_READ: case SYS_OPEN:
                    ld(7, 16); ld(6, 24); ld(2, 32);
                    b(0xB8); d32(kind == SYS_WRITE ? 1 : kind == SYS_READ ? 0 : 2);
                    break;
                case SYS_CLOSE: ld(7, 16); b(0xB8); d32(3); break;
                case SYS_EXIT: ld(7, 16); b(0xB8); d32(60); break;
                case SYS_MMAP:
                    b(0x31); b(0xFF);                                  // xor edi,edi
                    ld(6, 16);                                         // rsi = len
                    b(0xBA); d32(3);                                   // edx = PROT_READ|WRITE
                    b(0x41); b(0xBA); d32(0x22);                       // r10d = MAP_PRIVATE|ANON
                    b(0x49); b(0xC7); b(0xC0); d32(0xFFFFFFFF);        // r8 = -1
                    b(0x45); b(0x31); b(0xC9);                         // r9d = 0
                    b(0xB8); d32(9);
                    break;
                default: error = "syscall desconhecida"; return false;
            }
            b(0x0F); b(0x05);
            return true;
        }
        auto ldx = [&](uint32_t rt, uint32_t off) { w(0xF9400000u | ((off / 8) << 10) | (29u << 5) | rt); };
        switch (kind) {
            case SYS_WRITE: case SYS_READ: ldx(0, 16); ldx(1, 32); ldx(2, 48); a_imm(8, kind == SYS_WRITE ? 64 : 63); break;
            case SYS_OPEN: ldx(1, 16); ldx(2, 32); ldx(3, 48); a_imm(0, -100); a_imm(8, 56); break;
            case SYS_CLOSE: ldx(0, 16); a_imm(8, 57); break;
            case SYS_EXIT: ldx(0, 16); a_imm(8, 93); break;
            case SYS_MMAP: a_imm(0, 0); ldx(1, 16); a_imm(2, 3); a_imm(3, 0x22); a_imm(4, -1); a_imm(5, 0); a_imm(8, 222); break;
            default: error = "syscall desconhecida"; return false;
        }
        w(0xD4000001);
        return true;
    }
};

// ------------------------------------------------------------------ driver
struct CompileResult {
    bool ok = false;
    char error[300] = {0};
    Image x64, a64;
    uint32_t units = 0, functions = 0, lines = 0;
    void release() { x64.release(); a64.release(); }
};

inline bool is_cpp_name(const char* n) {
    size_t l = kstd::strlen(n);
    auto ends = [&](const char* e) { size_t m = kstd::strlen(e); if (l < m) return false; for (size_t i = 0; i < m; ++i) { char c = n[l - m + i]; if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32); if (c != e[i]) return false; } return true; };
    return ends(".cpp") || ends(".cc") || ends(".cxx") || ends(".hpp") || ends(".hh");
}

inline CompileResult compile_project(OmniFS& fs, int project_dir, const kvec<int>& sources, bool want_x64, bool want_a64, const char* runtime = RUNTIME_SRC) {
    CompileResult R;
    Compiler cc;
    auto report = [&](const Diag& d) {
        R.error[0] = 0;
        if (d.file[0]) { kstd::strcat_safe(R.error, d.file, sizeof(R.error)); kstd::strcat_safe(R.error, ":", sizeof(R.error)); char ln[16]; kstd::i64_to_str(d.line, ln); kstd::strcat_safe(R.error, ln, sizeof(R.error)); kstd::strcat_safe(R.error, ": ", sizeof(R.error)); }
        kstd::strcat_safe(R.error, "erro: ", sizeof(R.error));
        kstd::strcat_safe(R.error, d.msg, sizeof(R.error));
    };
    auto run_unit = [&](Preprocessor& pp, const char* name) {
        bool ok = !pp.diag->failed() && cc.unit(pp.out, name);
        return ok;
    };
    {   // runtime embutido
        Preprocessor pp;
        pp.fs = &fs; pp.project_dir = project_dir; pp.diag = &cc.diag;
        char* nm = static_cast<char*>(kmalloc(64));
        kstd::strcpy_safe(nm, "<runtime>", 64);
        pp.file_names.push(nm);
        kvec<Tok> toks;
        pp.lex_text(runtime, kstd::strlen(runtime), 0, toks);
        bool ok = !cc.diag.failed() && pp.process_tokens(toks, project_dir);
        toks.release();
        if (ok) ok = run_unit(pp, "<runtime>");
        ++R.units;
        if (!ok) { report(cc.diag); pp.release(); cc.release(); return R; }
        pp.release();
    }
    for (size_t i = 0; i < sources.size; ++i) {
        Preprocessor pp;
        pp.fs = &fs; pp.project_dir = project_dir; pp.diag = &cc.diag;
        pp.define("__GIRAOS__", "1");
        pp.define("__STDC__", "1");
        const OmniNode& n = fs.node(sources[i]);
        cc.cpp = is_cpp_name(n.name);
        if (cc.cpp) pp.define("__cplusplus", "201703L");
        bool ok = pp.process_file(sources[i]) && run_unit(pp, n.name);
        ++R.units;
        pp.release();
        if (!ok) { report(cc.diag); cc.release(); return R; }
    }
    if (!cc.finish()) { report(cc.diag); cc.release(); return R; }
    R.functions = 0;
    R.lines = cc.lines_parsed;
    if (want_x64) {
        Backend be(Target::X86_64);
        if (!be.build(cc.prog, R.x64)) { kstd::strcpy_safe(R.error, be.error ? be.error : "falha no backend x86_64", sizeof(R.error)); be.release(); cc.release(); return R; }
        R.functions = R.x64.functions;
        be.release();
    }
    if (want_a64) {
        Backend be(Target::ARM64);
        if (!be.build(cc.prog, R.a64)) { kstd::strcpy_safe(R.error, be.error ? be.error : "falha no backend AArch64", sizeof(R.error)); be.release(); cc.release(); return R; }
        R.functions = R.a64.functions;
        be.release();
    }
    cc.release();
    R.ok = true;
    return R;
}
} // namespace forge::cc

