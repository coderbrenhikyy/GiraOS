#pragma once
#include "guestmem.hpp"
#include "x86emu.hpp" // StopReason

// GiraCompat — interpretador ARM64 (AArch64, inteiros). Executa binarios ARM64 em
// qualquer CPU hospedeira (inclusive x86_64): processamento de dados com imediato
// (ADR/ADRP, add/sub, logicos com bitmask, MOVZ/MOVK/MOVN, UBFM/SBFM/BFM, EXTR),
// desvios (B/BL/B.cond/CBZ/TBZ/BR/BLR/RET), loads/stores (todos os modos de
// enderecamento, pares, literal, exclusivos), registradores (logicos, add/sub com
// shift/extend, ADC/SBC, CCMP, CSEL, divisao, shifts variaveis, MADD/UMULH) e SVC.
// SIMD/ponto flutuante nao suportados (binarios de teste com -mgeneral-regs-only).
namespace compat {

struct A64State {
    uint64_t x[31];
    uint64_t sp, pc;
    bool n, z, c, v;
    uint64_t tpidr;
};

struct A64Hooks {
    virtual bool svc(A64State&, uint32_t) { return false; }
};

class A64Emu {
public:
    A64State s{};
    GuestMem* mem = nullptr;
    A64Hooks* hooks = nullptr;
    StopReason stop = StopReason::RUNNING;
    uint64_t executed = 0;
    uint32_t bad_insn = 0;
    uint64_t bad_pc = 0;

    StopReason run(uint64_t budget) {
        stop = StopReason::RUNNING;
        while (stop == StopReason::RUNNING) {
            if (executed >= budget) { stop = StopReason::BUDGET; break; }
            uint32_t insn = mem->rd<uint32_t>(s.pc);
            if (mem->fault()) { stop = StopReason::FAULT; break; }
            uint64_t pc = s.pc;
            s.pc += 4;
            exec(insn, pc);
            ++executed;
            if (mem->fault() && stop == StopReason::RUNNING) stop = StopReason::FAULT;
        }
        return stop;
    }

private:
    // registrador 31 = XZR (zero) ou SP, conforme a instrucao
    uint64_t xr(int r) const { return r == 31 ? 0 : s.x[r]; }
    uint64_t xsp(int r) const { return r == 31 ? s.sp : s.x[r]; }
    void wx(int r, uint64_t v, bool sf) { if (r != 31) s.x[r] = sf ? v : (v & 0xFFFFFFFFULL); }
    void wsp(int r, uint64_t v, bool sf) { if (r == 31) s.sp = v; else s.x[r] = sf ? v : (v & 0xFFFFFFFFULL); }

    static uint64_t ones(int n) { return n >= 64 ? ~0ULL : ((1ULL << n) - 1); }
    static int64_t sext(uint64_t v, int bits) { return bits >= 64 ? static_cast<int64_t>(v) : static_cast<int64_t>(v << (64 - bits)) >> (64 - bits); }
    static uint64_t ror(uint64_t v, int r, int w) { r %= w; if (!r) return v & ones(w); return ((v >> r) | (v << (w - r))) & ones(w); }

    bool cond(int c) const {
        bool r;
        switch (c >> 1) {
            case 0: r = s.z; break;
            case 1: r = s.c; break;
            case 2: r = s.n; break;
            case 3: r = s.v; break;
            case 4: r = s.c && !s.z; break;
            case 5: r = s.n == s.v; break;
            case 6: r = !s.z && s.n == s.v; break;
            default: r = true; break;
        }
        if ((c & 1) && c != 15) r = !r;
        return r;
    }

    uint64_t addsub(uint64_t a, uint64_t b, bool sub, bool setf, bool sf, bool carry_in = false, bool use_carry = false) {
        uint64_t m = sf ? ~0ULL : 0xFFFFFFFFULL;
        a &= m; b &= m;
        if (sub) b = ~b & m;
        uint64_t cin = use_carry ? (s.c ? 1 : 0) : (sub ? 1 : 0);
        (void)carry_in;
        uint64_t r = (a + b + cin) & m;
        if (setf) {
            int top = sf ? 63 : 31;
            s.n = (r >> top) & 1;
            s.z = r == 0;
            uint64_t s1 = a + b;
            uint64_t s2 = s1 + cin;
            s.c = sf ? ((s1 < a) || (s2 < s1)) : static_cast<bool>((a + b + cin) >> 32);
            s.v = (((a ^ r) & (b ^ r)) >> top) & 1;
        }
        return r;
    }

    uint64_t shift_reg(uint64_t v, int type, int amt, bool sf) {
        int w = sf ? 64 : 32;
        v &= ones(w);
        amt &= w - 1;
        switch (type) {
            case 0: return (v << amt) & ones(w);
            case 1: return v >> amt;
            case 2: return static_cast<uint64_t>(sext(v, w) >> amt) & ones(w);
            default: return ror(v, amt, w);
        }
    }

    uint64_t extend(uint64_t v, int opt, int sh) {
        switch (opt) {
            case 0: v &= 0xFF; break;
            case 1: v &= 0xFFFF; break;
            case 2: v &= 0xFFFFFFFFULL; break;
            case 3: break;
            case 4: v = static_cast<uint64_t>(sext(v, 8)); break;
            case 5: v = static_cast<uint64_t>(sext(v, 16)); break;
            case 6: v = static_cast<uint64_t>(sext(v, 32)); break;
            default: break;
        }
        return v << sh;
    }

    bool decode_bitmask(int N, int imms, int immr, bool sf, uint64_t& out) {
        int len = -1;
        uint32_t combined = (static_cast<uint32_t>(N) << 6) | (~static_cast<uint32_t>(imms) & 0x3F);
        for (int i = 6; i >= 0; --i) if (combined & (1u << i)) { len = i; break; }
        if (len < 1) return false;
        int levels = static_cast<int>(ones(len));
        int S = imms & levels, R = immr & levels;
        int esize = 1 << len;
        if (S == levels) return false;
        uint64_t welem = ones(S + 1);
        uint64_t elem = ror(welem, R, esize);
        uint64_t res = 0;
        int w = sf ? 64 : 32;
        for (int i = 0; i < w; i += esize) res |= elem << i;
        out = res & ones(w);
        return true;
    }

    void bad(uint32_t insn, uint64_t pc) { stop = StopReason::BAD_OPCODE; bad_insn = insn; bad_pc = pc; }

    uint64_t load(uint64_t addr, int size, bool sign, bool to64) {
        uint64_t v;
        switch (size) {
            case 0: v = mem->rd<uint8_t>(addr); break;
            case 1: v = mem->rd<uint16_t>(addr); break;
            case 2: v = mem->rd<uint32_t>(addr); break;
            default: v = mem->rd<uint64_t>(addr); break;
        }
        if (sign) { v = static_cast<uint64_t>(sext(v, 8 << size)); if (!to64) v &= 0xFFFFFFFFULL; }
        return v;
    }
    void store(uint64_t addr, int size, uint64_t v) {
        switch (size) {
            case 0: mem->wr<uint8_t>(addr, static_cast<uint8_t>(v)); break;
            case 1: mem->wr<uint16_t>(addr, static_cast<uint16_t>(v)); break;
            case 2: mem->wr<uint32_t>(addr, static_cast<uint32_t>(v)); break;
            default: mem->wr<uint64_t>(addr, v); break;
        }
    }

    void exec(uint32_t i, uint64_t pc) {
        uint32_t op0 = (i >> 25) & 0xF;
        int rd = static_cast<int>(i & 31), rn = static_cast<int>((i >> 5) & 31), rm = static_cast<int>((i >> 16) & 31);
        bool sf = (i >> 31) & 1;

        if ((op0 & 0xE) == 0x8) { // ---------------- processamento com imediato
            uint32_t op = (i >> 23) & 7;
            if ((op & 6) == 0) {
                uint64_t imm = static_cast<uint64_t>(sext((((i >> 5) & 0x7FFFF) << 2) | ((i >> 29) & 3), 21));
                if (i & 0x80000000u) wx(rd, (pc & ~0xFFFULL) + (imm << 12), true);
                else wx(rd, pc + imm, true);
                return;
            }
            if (op == 2) {
                bool sub = (i >> 30) & 1, S = (i >> 29) & 1;
                uint64_t imm = (i >> 10) & 0xFFF;
                if ((i >> 22) & 1) imm <<= 12;
                uint64_t r = addsub(xsp(rn), imm, sub, S, sf);
                if (S) wx(rd, r, sf); else wsp(rd, r, sf);
                return;
            }
            if (op == 4) {
                uint64_t imm;
                if (!decode_bitmask(static_cast<int>((i >> 22) & 1), static_cast<int>((i >> 10) & 63), static_cast<int>((i >> 16) & 63), sf, imm)) { bad(i, pc); return; }
                uint32_t opc = (i >> 29) & 3;
                uint64_t a = xr(rn), r = 0;
                if (opc == 0 || opc == 3) r = a & imm; else if (opc == 1) r = a | imm; else r = a ^ imm;
                if (!sf) r &= 0xFFFFFFFFULL;
                if (opc == 3) { s.n = (r >> (sf ? 63 : 31)) & 1; s.z = r == 0; s.c = s.v = false; wx(rd, r, sf); }
                else wsp(rd, r, sf);
                return;
            }
            if (op == 5) {
                uint32_t opc = (i >> 29) & 3, hw = (i >> 21) & 3;
                uint64_t imm = static_cast<uint64_t>((i >> 5) & 0xFFFF) << (hw * 16);
                if (opc == 0) wx(rd, ~imm, sf);
                else if (opc == 2) wx(rd, imm, sf);
                else if (opc == 3) wx(rd, (xr(rd) & ~(0xFFFFULL << (hw * 16))) | imm, sf);
                else bad(i, pc);
                return;
            }
            if (op == 6) {
                uint32_t opc = (i >> 29) & 3;
                int immr = static_cast<int>((i >> 16) & 63), imms = static_cast<int>((i >> 10) & 63);
                int w = sf ? 64 : 32;
                uint64_t src = xr(rn) & ones(w), r;
                if (opc == 2) { // UBFM
                    if (imms >= immr) r = (src >> immr) & ones(imms - immr + 1);
                    else r = (src & ones(imms + 1)) << (w - immr);
                } else if (opc == 0) { // SBFM
                    if (imms >= immr) r = static_cast<uint64_t>(sext((src >> immr) & ones(imms - immr + 1), imms - immr + 1));
                    else r = static_cast<uint64_t>(sext(src & ones(imms + 1), imms + 1)) << (w - immr);
                } else if (opc == 1) { // BFM
                    uint64_t dst = xr(rd);
                    if (imms >= immr) { int wd = imms - immr + 1; r = (dst & ~ones(wd)) | ((src >> immr) & ones(wd)); }
                    else { int pos = w - immr, wd = imms + 1; uint64_t m = ones(wd) << pos; r = (dst & ~m) | ((src & ones(wd)) << pos); }
                } else { bad(i, pc); return; }
                wx(rd, r & ones(w), sf);
                return;
            }
            if (op == 7) { // EXTR
                int lsb = static_cast<int>((i >> 10) & 63), w = sf ? 64 : 32;
                uint64_t hi = xr(rn) & ones(w), lo = xr(rm) & ones(w);
                uint64_t r = lsb ? ((lo >> lsb) | (hi << (w - lsb))) & ones(w) : lo;
                wx(rd, r, sf);
                return;
            }
            bad(i, pc);
            return;
        }

        if ((op0 & 0xE) == 0xA) { // ---------------- desvios e sistema
            if ((i & 0x7C000000u) == 0x14000000u) {
                uint64_t off = static_cast<uint64_t>(sext(i & 0x3FFFFFF, 26) * 4);
                if (i & 0x80000000u) s.x[30] = pc + 4;
                s.pc = pc + off;
                return;
            }
            if ((i & 0xFF000010u) == 0x54000000u) {
                if (cond(static_cast<int>(i & 15))) s.pc = pc + static_cast<uint64_t>(sext((i >> 5) & 0x7FFFF, 19) * 4);
                return;
            }
            if ((i & 0x7E000000u) == 0x34000000u) {
                uint64_t v = xr(rd);
                if (!sf) v &= 0xFFFFFFFFULL;
                bool nz = (i >> 24) & 1;
                if ((v != 0) == nz) s.pc = pc + static_cast<uint64_t>(sext((i >> 5) & 0x7FFFF, 19) * 4);
                return;
            }
            if ((i & 0x7E000000u) == 0x36000000u) {
                int bit = static_cast<int>(((i >> 31) << 5) | ((i >> 19) & 31));
                bool nz = (i >> 24) & 1;
                if ((((xr(rd) >> bit) & 1) != 0) == nz) s.pc = pc + static_cast<uint64_t>(sext((i >> 5) & 0x3FFF, 14) * 4);
                return;
            }
            if ((i & 0xFE000000u) == 0xD6000000u) {
                uint32_t opc = (i >> 21) & 15;
                uint64_t target = xr(rn);
                if (opc == 0 || opc == 2) { s.pc = target; return; }
                if (opc == 1) { s.x[30] = pc + 4; s.pc = target; return; }
                bad(i, pc);
                return;
            }
            if ((i & 0xFFE0001Fu) == 0xD4000001u) { // SVC
                if (!hooks || !hooks->svc(s, (i >> 5) & 0xFFFF)) { if (stop == StopReason::RUNNING) stop = StopReason::EXITED; }
                return;
            }
            if ((i & 0xFFE0001Fu) == 0xD4200000u) { stop = StopReason::HALT; return; } // BRK
            if ((i & 0xFFC00000u) == 0xD5000000u) { // sistema
                if ((i & 0xFFFFF01Fu) == 0xD503201Fu) return;                 // HINT (NOP, YIELD, BTI...)
                if ((i & 0xFFFFF0FFu) == 0xD503309Fu || (i & 0xFFFFF0FFu) == 0xD50330BFu || (i & 0xFFFFF0FFu) == 0xD50330DFu) return; // DSB/DMB/ISB
                uint32_t sysreg = (i >> 5) & 0x7FFF;
                bool read = (i >> 21) & 1;
                if (sysreg == 0x5E82) { if (read) wx(rd, s.tpidr, true); else s.tpidr = xr(rd); return; } // TPIDR_EL0
                if (sysreg == 0x5F02 && read) { wx(rd, executed, true); return; }                       // CNTVCT_EL0
                if (sysreg == 0x5F00 && read) { wx(rd, 1000000000ULL, true); return; }                  // CNTFRQ_EL0
                if (read) { wx(rd, 0, true); return; }
                return;
            }
            bad(i, pc);
            return;
        }

        if ((op0 & 0x5) == 0x4) { // ---------------- loads e stores
            if ((i >> 26) & 1) { bad(i, pc); return; } // SIMD/FP
            uint32_t size = i >> 30;
            if ((i & 0x3B000000u) == 0x39000000u) { // imediato sem sinal
                uint32_t opc = (i >> 22) & 3;
                uint64_t addr = xsp(rn) + (static_cast<uint64_t>((i >> 10) & 0xFFF) << size);
                ldst(opc, static_cast<int>(size), addr, rd);
                return;
            }
            if ((i & 0x3B200000u) == 0x38000000u) { // imm9: unscaled/post/pre
                uint32_t opc = (i >> 22) & 3, mode = (i >> 10) & 3;
                int64_t imm = sext((i >> 12) & 0x1FF, 9);
                uint64_t base = xsp(rn);
                uint64_t addr = mode == 1 ? base : base + static_cast<uint64_t>(imm);
                ldst(opc, static_cast<int>(size), addr, rd);
                if (mode == 1 || mode == 3) wsp(rn, base + static_cast<uint64_t>(imm), true);
                return;
            }
            if ((i & 0x3B200C00u) == 0x38200800u) { // offset de registrador
                uint32_t opc = (i >> 22) & 3;
                int opt = static_cast<int>((i >> 13) & 7);
                int sh = ((i >> 12) & 1) ? static_cast<int>(size) : 0;
                uint64_t addr = xsp(rn) + extend(xr(rm), opt, sh);
                ldst(opc, static_cast<int>(size), addr, rd);
                return;
            }
            if ((i & 0x3B000000u) == 0x18000000u) { // literal
                uint32_t opc = i >> 30;
                uint64_t addr = pc + static_cast<uint64_t>(sext((i >> 5) & 0x7FFFF, 19) * 4);
                if (opc == 0) wx(rd, load(addr, 2, false, false), false);
                else if (opc == 1) wx(rd, load(addr, 3, false, true), true);
                else if (opc == 2) wx(rd, load(addr, 2, true, true), true);
                return;
            }
            if ((i & 0x3A000000u) == 0x28000000u) { // pares
                uint32_t opc = i >> 30, mode = (i >> 23) & 3;
                bool L = (i >> 22) & 1;
                int rt2 = static_cast<int>((i >> 10) & 31);
                int scale = opc == 2 ? 3 : 2;
                int64_t imm = sext((i >> 15) & 0x7F, 7) << scale;
                uint64_t base = xsp(rn);
                uint64_t addr = mode == 1 ? base : base + static_cast<uint64_t>(imm);
                int bytes = 1 << scale;
                if (L) {
                    bool sgn = opc == 1;
                    uint64_t a = load(addr, scale, sgn, true), b = load(addr + static_cast<uint64_t>(bytes), scale, sgn, true);
                    wx(rd, a, scale == 3 || sgn); wx(rt2, b, scale == 3 || sgn);
                } else {
                    store(addr, scale, xr(rd)); store(addr + static_cast<uint64_t>(bytes), scale, xr(rt2));
                }
                if (mode == 1 || mode == 3) wsp(rn, base + static_cast<uint64_t>(imm), true);
                return;
            }
            if ((i & 0x3F000000u) == 0x08000000u) { // exclusivos / acquire-release (monoprocessado)
                bool L = (i >> 22) & 1;
                int rs = rm;
                uint64_t addr = xsp(rn);
                if (L) wx(rd, load(addr, static_cast<int>(size), false, true), size == 3);
                else { store(addr, static_cast<int>(size), xr(rd)); if (!((i >> 23) & 1)) wx(rs, 0, false); } // STXR: status 0
                return;
            }
            bad(i, pc);
            return;
        }

        if ((op0 & 0x7) == 0x5) { // ---------------- processamento com registradores
            uint32_t op28_21 = (i >> 21) & 0xFF;
            if ((i & 0x1F000000u) == 0x0A000000u) { // logicos com shift
                uint32_t opc = (i >> 29) & 3;
                uint64_t b = shift_reg(xr(rm), static_cast<int>((i >> 22) & 3), static_cast<int>((i >> 10) & 63), sf);
                if ((i >> 21) & 1) b = ~b;
                if (!sf) b &= 0xFFFFFFFFULL;
                uint64_t a = xr(rn), r = opc == 1 ? (a | b) : (opc == 2 ? (a ^ b) : (a & b));
                if (!sf) r &= 0xFFFFFFFFULL;
                if (opc == 3) { s.n = (r >> (sf ? 63 : 31)) & 1; s.z = r == 0; s.c = s.v = false; }
                wx(rd, r, sf);
                return;
            }
            if ((i & 0x1F200000u) == 0x0B000000u) { // add/sub com shift
                bool sub = (i >> 30) & 1, S = (i >> 29) & 1;
                uint64_t b = shift_reg(xr(rm), static_cast<int>((i >> 22) & 3), static_cast<int>((i >> 10) & 63), sf);
                wx(rd, addsub(xr(rn), b, sub, S, sf), sf);
                return;
            }
            if ((i & 0x1F200000u) == 0x0B200000u) { // add/sub estendido
                bool sub = (i >> 30) & 1, S = (i >> 29) & 1;
                uint64_t b = extend(xr(rm), static_cast<int>((i >> 13) & 7), static_cast<int>((i >> 10) & 7));
                uint64_t r = addsub(xsp(rn), b, sub, S, sf);
                if (S) wx(rd, r, sf); else wsp(rd, r, sf);
                return;
            }
            if ((op28_21 & 0xFF) == 0xD0) { // ADC/SBC
                bool sub = (i >> 30) & 1, S = (i >> 29) & 1;
                wx(rd, addsub(xr(rn), xr(rm), sub, S, sf, false, true), sf);
                return;
            }
            if (op28_21 == 0xD2) { // CCMP/CCMN
                bool sub = (i >> 30) & 1;
                int c = static_cast<int>((i >> 12) & 15);
                if (cond(c)) {
                    uint64_t b = ((i >> 11) & 1) ? static_cast<uint64_t>(rm) : xr(rm);
                    addsub(xr(rn), b, sub, true, sf);
                } else {
                    uint32_t nzcv = i & 15;
                    s.n = nzcv & 8; s.z = nzcv & 4; s.c = nzcv & 2; s.v = nzcv & 1;
                }
                return;
            }
            if (op28_21 == 0xD4) { // CSEL/CSINC/CSINV/CSNEG
                bool op = (i >> 30) & 1;
                uint32_t op2 = (i >> 10) & 3;
                uint64_t r;
                if (cond(static_cast<int>((i >> 12) & 15))) r = xr(rn);
                else {
                    r = xr(rm);
                    if (!op && op2 == 1) r += 1;
                    else if (op && op2 == 0) r = ~r;
                    else if (op && op2 == 1) r = ~r + 1;
                }
                wx(rd, r, sf);
                return;
            }
            if (op28_21 == 0xD6) {
                uint32_t opc = (i >> 10) & 63;
                int w = sf ? 64 : 32;
                if (!((i >> 30) & 1)) { // 2 fontes
                    uint64_t a = xr(rn) & ones(w), b = xr(rm) & ones(w), r;
                    switch (opc) {
                        case 2: r = b ? a / b : 0; break;
                        case 3: {
                            int64_t sa = sext(a, w), sb = sext(b, w);
                            if (sb == 0) r = 0;
                            else if (sb == -1) r = static_cast<uint64_t>(-sa);
                            else r = static_cast<uint64_t>(sa / sb);
                            break;
                        }
                        case 8: r = shift_reg(a, 0, static_cast<int>(b), sf); break;
                        case 9: r = shift_reg(a, 1, static_cast<int>(b), sf); break;
                        case 10: r = shift_reg(a, 2, static_cast<int>(b), sf); break;
                        case 11: r = shift_reg(a, 3, static_cast<int>(b), sf); break;
                        default: bad(i, pc); return;
                    }
                    wx(rd, r & ones(w), sf);
                } else { // 1 fonte
                    uint64_t a = xr(rn) & ones(w), r = 0;
                    switch (opc) {
                        case 0: for (int k = 0; k < w; ++k) if ((a >> k) & 1) r |= 1ULL << (w - 1 - k); break;
                        case 1: for (int k = 0; k < w; k += 16) r |= (((a >> k) & 0xFF) << (k + 8)) | (((a >> (k + 8)) & 0xFF) << k); break;
                        case 2: case 3: {
                            int chunk = (opc == 2 && sf) ? 32 : w;
                            for (int base = 0; base < w; base += chunk)
                                for (int k = 0; k < chunk; k += 8) r |= ((a >> (base + k)) & 0xFF) << (base + chunk - 8 - k);
                            break;
                        }
                        case 4: { int c = 0; while (c < w && !((a >> (w - 1 - c)) & 1)) ++c; r = static_cast<uint64_t>(c); break; }
                        case 5: { int top = (a >> (w - 1)) & 1, c = 0; while (c < w - 1 && (((a >> (w - 2 - c)) & 1) == static_cast<uint64_t>(top))) ++c; r = static_cast<uint64_t>(c); break; }
                        default: bad(i, pc); return;
                    }
                    wx(rd, r, sf);
                }
                return;
            }
            if ((i & 0x1F000000u) == 0x1B000000u) { // 3 fontes
                uint32_t op31 = (i >> 21) & 7;
                bool o0 = (i >> 15) & 1;
                int ra = static_cast<int>((i >> 10) & 31);
                uint64_t a = xr(rn), b = xr(rm), acc = xr(ra), r;
                switch (op31) {
                    case 0: r = o0 ? acc - a * b : acc + a * b; break;
                    case 1: { int64_t p = static_cast<int64_t>(static_cast<int32_t>(a)) * static_cast<int32_t>(b); r = o0 ? acc - static_cast<uint64_t>(p) : acc + static_cast<uint64_t>(p); break; }
                    case 2: { int64_t hi = 0; uint64_t lo = 0; kstd::imul128(static_cast<int64_t>(a), static_cast<int64_t>(b), hi, lo); r = static_cast<uint64_t>(hi); break; }
                    case 5: { uint64_t p = (a & 0xFFFFFFFFULL) * (b & 0xFFFFFFFFULL); r = o0 ? acc - p : acc + p; break; }
                    case 6: { uint64_t hi = 0, lo = 0; kstd::umul128(a, b, hi, lo); r = hi; break; }
                    default: bad(i, pc); return;
                }
                wx(rd, r, sf);
                return;
            }
            bad(i, pc);
            return;
        }
        bad(i, pc); // SIMD/FP
    }

    void ldst(uint32_t opc, int size, uint64_t addr, int rt) {
        if (opc == 0) { store(addr, size, xr(rt)); return; }
        if (opc == 1) { wx(rt, load(addr, size, false, true), size == 3); return; }
        if (size == 3) return;                              // PRFM
        if (opc == 2) { wx(rt, load(addr, size, true, true), true); return; } // LDRS* para X
        wx(rt, load(addr, size, true, false), false);       // LDRS* para W
    }
};
} // namespace compat

