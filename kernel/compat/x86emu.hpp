#pragma once
#include "guestmem.hpp"

// GiraCompat — interpretador x86_64 (modo longo, inteiros). Executa binarios
// x86_64 em qualquer CPU hospedeira (inclusive ARM64): prefixos 66/F2/F3/REX,
// ModRM/SIB/RIP-relativo, ALU com flags exatas, deslocamentos, mul/div,
// instrucoes de string com REP, cmov/setcc/bt/bsf/bsr/bswap, chamadas e syscall.
// SSE/x87 nao sao suportados (os binarios de teste usam -mno-sse).
namespace compat {

struct X86State {
    uint64_t r[16];      // rax rcx rdx rbx rsp rbp rsi rdi r8..r15
    uint64_t rip;
    bool cf, zf, sf, of, pf, df;
    uint64_t fs_base, gs_base;
};

enum class StopReason : uint8_t { RUNNING, EXITED, FAULT, BAD_OPCODE, BUDGET, HALT };

struct X86Hooks {
    virtual bool syscall(X86State&) { return false; }     // false = encerra
    virtual bool thunk(X86State&, uint64_t) { return false; } // RIP caiu numa ponte de API
    virtual bool is_thunk(uint64_t) { return false; }
};

class X86Emu {
public:
    X86State s{};
    GuestMem* mem = nullptr;
    X86Hooks* hooks = nullptr;
    StopReason stop = StopReason::RUNNING;
    uint64_t executed = 0;
    uint64_t bad_rip = 0;
    uint8_t bad_op[4] = {};

    StopReason run(uint64_t budget) {
        stop = StopReason::RUNNING;
        budget_ = budget;
        while (stop == StopReason::RUNNING) {
            if (executed >= budget) { stop = StopReason::BUDGET; break; }
            if (hooks && hooks->is_thunk(s.rip)) {
                if (!hooks->thunk(s, s.rip)) { if (stop == StopReason::RUNNING) stop = StopReason::EXITED; }
                ++executed;
                continue;
            }
            step();
            ++executed;
            if (mem->fault() && stop == StopReason::RUNNING) stop = StopReason::FAULT;
        }
        return stop;
    }

    void push64(uint64_t v) { s.r[4] -= 8; mem->wr<uint64_t>(s.r[4], v); }
    uint64_t pop64() { uint64_t v = mem->rd<uint64_t>(s.r[4]); s.r[4] += 8; return v; }

private:
    // ---------------- decodificacao ----------------
    struct Op {
        bool is_reg;
        int reg;          // registrador (se is_reg)
        uint64_t addr;    // endereco efetivo (se memoria)
    };

    uint8_t fetch8() { uint8_t v = mem->rd<uint8_t>(s.rip); s.rip += 1; return v; }
    uint16_t fetch16() { uint16_t v = mem->rd<uint16_t>(s.rip); s.rip += 2; return v; }
    uint32_t fetch32() { uint32_t v = mem->rd<uint32_t>(s.rip); s.rip += 4; return v; }
    uint64_t fetch64() { uint64_t v = mem->rd<uint64_t>(s.rip); s.rip += 8; return v; }

    uint8_t rex_ = 0;
    uint64_t start_rip_ = 0, budget_ = 0;
    static constexpr int64_t INT64_MIN_ = -9223372036854775807LL - 1;
    bool opsz16_ = false;
    int seg_ = 0; // 0 nenhum, 1 fs, 2 gs
    int rep_ = 0; // 0, 0xF2, 0xF3
    int modrm_reg_ = 0;

    bool rexw() const { return rex_ & 8; }
    int opsize() const { return rexw() ? 8 : (opsz16_ ? 2 : 4); }

    Op decode_modrm(int disp_extra_imm = 0) {
        uint8_t m = fetch8();
        int mod = m >> 6, reg = (m >> 3) & 7, rm = m & 7;
        modrm_reg_ = reg | ((rex_ & 4) ? 8 : 0);
        Op op{};
        if (mod == 3) { op.is_reg = true; op.reg = rm | ((rex_ & 1) ? 8 : 0); return op; }
        uint64_t addr = 0;
        if (rm == 4) {
            uint8_t sib = fetch8();
            int scale = sib >> 6, idx = ((sib >> 3) & 7) | ((rex_ & 2) ? 8 : 0), base = (sib & 7) | ((rex_ & 1) ? 8 : 0);
            if (idx != 4) addr += s.r[idx] << scale;
            if ((base & 7) == 5 && mod == 0) addr += static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(fetch32())));
            else addr += s.r[base];
        } else if (rm == 5 && mod == 0) {
            int32_t d = static_cast<int32_t>(fetch32());
            addr = s.rip + static_cast<uint64_t>(static_cast<int64_t>(d)) + static_cast<uint64_t>(disp_extra_imm); // RIP-relativo
            op.addr = addr;
            if (seg_ == 1) op.addr += s.fs_base; else if (seg_ == 2) op.addr += s.gs_base;
            return op;
        } else {
            addr = s.r[rm | ((rex_ & 1) ? 8 : 0)];
        }
        if (mod == 1) addr += static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(fetch8())));
        else if (mod == 2) addr += static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(fetch32())));
        if (seg_ == 1) addr += s.fs_base; else if (seg_ == 2) addr += s.gs_base;
        op.addr = addr;
        return op;
    }

    static uint64_t mask(int sz) { return sz == 8 ? ~0ULL : ((1ULL << (sz * 8)) - 1); }

    uint64_t get_reg(int reg, int sz) {
        if (sz == 1 && !rex_ && reg >= 4 && reg < 8) return (s.r[reg - 4] >> 8) & 0xFF; // AH..BH
        return s.r[reg] & mask(sz);
    }
    void set_reg(int reg, int sz, uint64_t v) {
        if (sz == 1) {
            if (!rex_ && reg >= 4 && reg < 8) { s.r[reg - 4] = (s.r[reg - 4] & ~0xFF00ULL) | ((v & 0xFF) << 8); return; }
            s.r[reg] = (s.r[reg] & ~0xFFULL) | (v & 0xFF);
        } else if (sz == 2) s.r[reg] = (s.r[reg] & ~0xFFFFULL) | (v & 0xFFFF);
        else if (sz == 4) s.r[reg] = v & 0xFFFFFFFFULL; // escrita de 32 bits zera a parte alta
        else s.r[reg] = v;
    }
    uint64_t get(const Op& o, int sz) {
        if (o.is_reg) return get_reg(o.reg, sz);
        switch (sz) {
            case 1: return mem->rd<uint8_t>(o.addr);
            case 2: return mem->rd<uint16_t>(o.addr);
            case 4: return mem->rd<uint32_t>(o.addr);
            default: return mem->rd<uint64_t>(o.addr);
        }
    }
    void set(const Op& o, int sz, uint64_t v) {
        if (o.is_reg) { set_reg(o.reg, sz, v); return; }
        switch (sz) {
            case 1: mem->wr<uint8_t>(o.addr, static_cast<uint8_t>(v)); break;
            case 2: mem->wr<uint16_t>(o.addr, static_cast<uint16_t>(v)); break;
            case 4: mem->wr<uint32_t>(o.addr, static_cast<uint32_t>(v)); break;
            default: mem->wr<uint64_t>(o.addr, v); break;
        }
    }

    static int64_t sext(uint64_t v, int sz) {
        int sh = 64 - sz * 8;
        return sz == 8 ? static_cast<int64_t>(v) : (static_cast<int64_t>(v << sh) >> sh);
    }

    void set_szp(uint64_t r, int sz) {
        r &= mask(sz);
        s.zf = r == 0;
        s.sf = (r >> (sz * 8 - 1)) & 1;
        uint8_t b = static_cast<uint8_t>(r);
        b ^= b >> 4; b ^= b >> 2; b ^= b >> 1;
        s.pf = !(b & 1);
    }

    // ALU: 0 add 1 or 2 adc 3 sbb 4 and 5 sub 6 xor 7 cmp
    uint64_t alu(int op, uint64_t a, uint64_t b, int sz) {
        uint64_t m = mask(sz), r = 0;
        a &= m; b &= m;
        uint64_t top = 1ULL << (sz * 8 - 1);
        switch (op) {
            case 0: case 2: {
                uint64_t c = (op == 2 && s.cf) ? 1 : 0;
                r = (a + b + c) & m;
                s.cf = sz == 8 ? (r < a || (c && r == a)) : ((a + b + c) >> (sz * 8)) & 1;
                s.of = ((~(a ^ b)) & (a ^ r) & top) != 0;
                break;
            }
            case 3: case 5: case 7: {
                uint64_t c = (op == 3 && s.cf) ? 1 : 0;
                r = (a - b - c) & m;
                s.cf = (b + c > a) || (c && b == m);
                s.of = ((a ^ b) & (a ^ r) & top) != 0;
                break;
            }
            case 1: r = a | b; s.cf = s.of = false; break;
            case 4: r = a & b; s.cf = s.of = false; break;
            case 6: r = a ^ b; s.cf = s.of = false; break;
        }
        set_szp(r, sz);
        return r;
    }

    bool cond(int cc) const {
        switch (cc & 15) {
            case 0: return s.of;
            case 1: return !s.of;
            case 2: return s.cf;
            case 3: return !s.cf;
            case 4: return s.zf;
            case 5: return !s.zf;
            case 6: return s.cf || s.zf;
            case 7: return !s.cf && !s.zf;
            case 8: return s.sf;
            case 9: return !s.sf;
            case 10: return s.pf;
            case 11: return !s.pf;
            case 12: return s.sf != s.of;
            case 13: return s.sf == s.of;
            case 14: return s.zf || (s.sf != s.of);
            default: return !s.zf && (s.sf == s.of);
        }
    }

    void shift(int kind, const Op& o, int sz, uint64_t count) {
        int bits = sz * 8;
        count &= (sz == 8 ? 63 : 31);
        if (!count) return;
        uint64_t m = mask(sz), v = get(o, sz) & m, r = v;
        switch (kind) {
            case 0: { uint64_t c = count % bits; r = c ? ((v << c) | (v >> (bits - c))) & m : v; s.cf = r & 1; s.of = ((r >> (bits - 1)) & 1) ^ s.cf; set(o, sz, r); return; }
            case 1: { uint64_t c = count % bits; r = c ? ((v >> c) | (v << (bits - c))) & m : v; s.cf = (r >> (bits - 1)) & 1; s.of = ((r >> (bits - 1)) ^ (r >> (bits - 2))) & 1; set(o, sz, r); return; }
            case 4: case 6:
                s.cf = count <= static_cast<uint64_t>(bits) ? (v >> (bits - count)) & 1 : 0;
                r = count >= static_cast<uint64_t>(bits) ? 0 : (v << count) & m;
                s.of = ((r >> (bits - 1)) & 1) ^ s.cf;
                break;
            case 5:
                s.cf = (v >> (count - 1)) & 1;
                r = count >= static_cast<uint64_t>(bits) ? 0 : v >> count;
                s.of = (v >> (bits - 1)) & 1;
                break;
            case 7: {
                int64_t sv = sext(v, sz);
                s.cf = (static_cast<uint64_t>(sv >> (count - 1))) & 1;
                r = static_cast<uint64_t>(sv >> (count >= static_cast<uint64_t>(bits) ? bits - 1 : count)) & m;
                s.of = false;
                break;
            }
            default: return; // rcl/rcr nao suportados (raros)
        }
        set_szp(r, sz);
        set(o, sz, r);
    }

    void bad(uint8_t op) { stop = StopReason::BAD_OPCODE; bad_op[0] = op; }

    void step() {
        uint64_t start = s.rip;
        start_rip_ = start;
        rex_ = 0; opsz16_ = false; seg_ = 0; rep_ = 0;
        uint8_t op;
        for (;;) {
            op = fetch8();
            if (op == 0x66) { opsz16_ = true; continue; }
            if (op == 0xF2 || op == 0xF3) { rep_ = op; continue; }
            if (op == 0x2E || op == 0x3E || op == 0x26 || op == 0x36 || op == 0xF0) continue;
            if (op == 0x64) { seg_ = 1; continue; }
            if (op == 0x65) { seg_ = 2; continue; }
            if (op == 0x67) { continue; }
            break;
        }
        if (op >= 0x40 && op <= 0x4F) { rex_ = op; op = fetch8(); }
        int sz = opsize();
        bad_rip = start;

        if (op < 0x40 && (op & 7) < 6) { // ALU classica
            int alu_op = op >> 3, form = op & 7;
            if (form == 4) { uint64_t imm = fetch8(); uint64_t r = alu(alu_op, get_reg(0, 1), imm, 1); if (alu_op != 7) set_reg(0, 1, r); return; }
            if (form == 5) { uint64_t imm = static_cast<uint64_t>(static_cast<int64_t>(sz == 2 ? static_cast<int16_t>(fetch16()) : static_cast<int32_t>(fetch32()))); uint64_t r = alu(alu_op, get_reg(0, sz), imm, sz); if (alu_op != 7) set_reg(0, sz, r); return; }
            int osz = (form & 1) ? sz : 1;
            Op o = decode_modrm();
            if (form < 2) { uint64_t r = alu(alu_op, get(o, osz), get_reg(modrm_reg_, osz), osz); if (alu_op != 7) set(o, osz, r); }
            else { uint64_t r = alu(alu_op, get_reg(modrm_reg_, osz), get(o, osz), osz); if (alu_op != 7) set_reg(modrm_reg_, osz, r); }
            return;
        }
        switch (op) {
            case 0x50: case 0x51: case 0x52: case 0x53: case 0x54: case 0x55: case 0x56: case 0x57: {
                int reg = (op & 7) | ((rex_ & 1) ? 8 : 0);
                push64(s.r[reg]);
                return;
            }
            case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
                int reg = (op & 7) | ((rex_ & 1) ? 8 : 0);
                s.r[reg] = pop64();
                return;
            }
            case 0x63: { Op o = decode_modrm(); set_reg(modrm_reg_, sz, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(get(o, 4))))); return; }
            case 0x68: push64(static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(fetch32())))); return;
            case 0x6A: push64(static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(fetch8())))); return;
            case 0x69: case 0x6B: {
                Op o = decode_modrm(op == 0x69 ? (sz == 2 ? 2 : 4) : 1);
                int64_t b = op == 0x69 ? (sz == 2 ? static_cast<int16_t>(fetch16()) : static_cast<int32_t>(fetch32())) : static_cast<int8_t>(fetch8());
                imul3(modrm_reg_, sext(get(o, sz), sz), b, sz);
                return;
            }
            case 0x84: case 0x85: { int osz = op == 0x84 ? 1 : sz; Op o = decode_modrm(); alu(4, get(o, osz), get_reg(modrm_reg_, osz), osz); return; }
            case 0x86: case 0x87: { int osz = op == 0x86 ? 1 : sz; Op o = decode_modrm(); uint64_t a = get(o, osz), b = get_reg(modrm_reg_, osz); set(o, osz, b); set_reg(modrm_reg_, osz, a); return; }
            case 0x88: { Op o = decode_modrm(); set(o, 1, get_reg(modrm_reg_, 1)); return; }
            case 0x89: { Op o = decode_modrm(); set(o, sz, get_reg(modrm_reg_, sz)); return; }
            case 0x8A: { Op o = decode_modrm(); set_reg(modrm_reg_, 1, get(o, 1)); return; }
            case 0x8B: { Op o = decode_modrm(); set_reg(modrm_reg_, sz, get(o, sz)); return; }
            case 0x8D: { Op o = decode_modrm(); if (seg_) { o.addr -= (seg_ == 1 ? s.fs_base : s.gs_base); } set_reg(modrm_reg_, sz, o.addr); return; }
            case 0x8F: { Op o = decode_modrm(); uint64_t v = pop64(); set(o, 8, v); return; }
            case 0x90: return;
            case 0x91: case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: case 0x97: {
                int reg = (op & 7) | ((rex_ & 1) ? 8 : 0);
                uint64_t a = get_reg(0, sz), b = get_reg(reg, sz);
                set_reg(0, sz, b); set_reg(reg, sz, a);
                return;
            }
            case 0x98: // cbw/cwde/cdqe
                if (sz == 8) s.r[0] = static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(s.r[0])));
                else if (sz == 4) set_reg(0, 4, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int16_t>(s.r[0]))));
                else set_reg(0, 2, static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(s.r[0]))));
                return;
            case 0x99: // cwd/cdq/cqo
                set_reg(2, sz, (sext(get_reg(0, sz), sz) < 0) ? ~0ULL : 0);
                return;
            case 0xA4: case 0xA5: case 0xAA: case 0xAB: case 0xAC: case 0xAD: string_op(op, sz); return;
            case 0xA8: alu(4, get_reg(0, 1), fetch8(), 1); return;
            case 0xA9: alu(4, get_reg(0, sz), static_cast<uint64_t>(static_cast<int64_t>(sz == 2 ? static_cast<int16_t>(fetch16()) : static_cast<int32_t>(fetch32()))), sz); return;
            case 0xB0: case 0xB1: case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: case 0xB7:
                set_reg((op & 7) | ((rex_ & 1) ? 8 : 0), 1, fetch8());
                return;
            case 0xB8: case 0xB9: case 0xBA: case 0xBB: case 0xBC: case 0xBD: case 0xBE: case 0xBF: {
                int reg = (op & 7) | ((rex_ & 1) ? 8 : 0);
                uint64_t v = sz == 8 ? fetch64() : (sz == 2 ? fetch16() : fetch32());
                set_reg(reg, sz, v);
                return;
            }
            case 0xC0: case 0xC1: { int osz = op == 0xC0 ? 1 : sz; Op o = decode_modrm(1); shift(modrm_reg_ & 7, o, osz, fetch8()); return; }
            case 0xD0: case 0xD1: { int osz = op == 0xD0 ? 1 : sz; Op o = decode_modrm(); shift(modrm_reg_ & 7, o, osz, 1); return; }
            case 0xD2: case 0xD3: { int osz = op == 0xD2 ? 1 : sz; Op o = decode_modrm(); shift(modrm_reg_ & 7, o, osz, s.r[1] & 0xFF); return; }
            case 0xC2: { uint16_t n = fetch16(); s.rip = pop64(); s.r[4] += n; return; }
            case 0xC3: s.rip = pop64(); return;
            case 0xC6: { Op o = decode_modrm(1); set(o, 1, fetch8()); return; }
            case 0xC7: { Op o = decode_modrm(sz == 2 ? 2 : 4); uint64_t v = sz == 2 ? fetch16() : static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(fetch32()))); set(o, sz, v); return; }
            case 0xC9: s.r[4] = s.r[5]; s.r[5] = pop64(); return;
            case 0xCC: stop = StopReason::HALT; return;
            case 0xE8: { int32_t d = static_cast<int32_t>(fetch32()); push64(s.rip); s.rip += static_cast<uint64_t>(static_cast<int64_t>(d)); return; }
            case 0xE9: { int32_t d = static_cast<int32_t>(fetch32()); s.rip += static_cast<uint64_t>(static_cast<int64_t>(d)); return; }
            case 0xEB: { int8_t d = static_cast<int8_t>(fetch8()); s.rip += static_cast<uint64_t>(static_cast<int64_t>(d)); return; }
            case 0xF4: stop = StopReason::HALT; return;
            case 0xFC: s.df = false; return;
            case 0xFD: s.df = true; return;
            case 0xF8: s.cf = false; return;
            case 0xF9: s.cf = true; return;
            case 0xF5: s.cf = !s.cf; return;
            case 0x80: case 0x81: case 0x83: {
                int osz = op == 0x80 ? 1 : sz;
                Op o = decode_modrm(op == 0x81 ? (osz == 2 ? 2 : 4) : 1);
                uint64_t imm = op == 0x81 ? static_cast<uint64_t>(static_cast<int64_t>(osz == 2 ? static_cast<int16_t>(fetch16()) : static_cast<int32_t>(fetch32())))
                                          : static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(fetch8())));
                uint64_t r = alu(modrm_reg_ & 7, get(o, osz), imm, osz);
                if ((modrm_reg_ & 7) != 7) set(o, osz, r);
                return;
            }
            case 0xF6: case 0xF7: group3(op == 0xF6 ? 1 : sz); return;
            case 0xFE: case 0xFF: {
                int osz = op == 0xFE ? 1 : sz;
                Op o = decode_modrm();
                int sub = modrm_reg_ & 7;
                if (sub == 0 || sub == 1) {
                    bool cf = s.cf;
                    uint64_t r = alu(sub == 0 ? 0 : 5, get(o, osz), 1, osz);
                    s.cf = cf; // inc/dec preservam CF
                    set(o, osz, r);
                    return;
                }
                if (op == 0xFF) {
                    if (sub == 2) { uint64_t t = get(o, 8); push64(s.rip); s.rip = t; return; }
                    if (sub == 4) { s.rip = get(o, 8); return; }
                    if (sub == 6) { push64(get(o, 8)); return; }
                }
                bad(op);
                return;
            }
            case 0x0F: two_byte(sz); return;
            default:
                if (op >= 0x70 && op <= 0x7F) { int8_t d = static_cast<int8_t>(fetch8()); if (cond(op - 0x70)) s.rip += static_cast<uint64_t>(static_cast<int64_t>(d)); return; }
                bad(op);
                return;
        }
    }

    void imul3(int dst, int64_t a, int64_t b, int sz) {
        int64_t hi = 0; uint64_t lo = 0;
        kstd::imul128(a, b, hi, lo);
        int64_t r = sext(lo, sz);
        int64_t rhi = r < 0 ? -1LL : 0LL;
        s.cf = s.of = (static_cast<uint64_t>(r) != lo) || (rhi != hi);
        set_reg(dst, sz, static_cast<uint64_t>(r));
    }

    void group3(int sz) {
        // RIP-relativo conta a partir do fim da instrucao: TEST traz um imediato depois.
        int peek_sub = (mem->rd<uint8_t>(s.rip) >> 3) & 7;
        int extra = peek_sub <= 1 ? (sz == 1 ? 1 : (sz == 2 ? 2 : 4)) : 0;
        Op o = decode_modrm(extra);
        int sub = modrm_reg_ & 7;
        uint64_t m = mask(sz);
        switch (sub) {
            case 0: case 1: { uint64_t imm = sz == 1 ? fetch8() : (sz == 2 ? fetch16() : static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(fetch32())))); alu(4, get(o, sz), imm, sz); return; }
            case 2: set(o, sz, ~get(o, sz)); return;
            case 3: { uint64_t v = get(o, sz); uint64_t r = alu(5, 0, v, sz); s.cf = (v & m) != 0; set(o, sz, r); return; }
            case 4: case 5: { // mul / imul (um operando)
                uint64_t v = get(o, sz);
                if (sz == 1) {
                    uint16_t r = sub == 4 ? static_cast<uint16_t>((s.r[0] & 0xFF) * v) : static_cast<uint16_t>(static_cast<int16_t>(static_cast<int8_t>(s.r[0])) * static_cast<int8_t>(v));
                    set_reg(0, 2, r);
                    s.cf = s.of = sub == 4 ? (r >> 8) != 0 : static_cast<int16_t>(r) != static_cast<int8_t>(r);
                    return;
                }
                if (sub == 4) {
                    uint64_t hi = 0, lo = 0;
                    kstd::umul128(get_reg(0, sz), v, hi, lo);
                    if (sz == 8) { set_reg(0, 8, lo); set_reg(2, 8, hi); }
                    else { set_reg(0, sz, lo & m); set_reg(2, sz, (lo >> (sz * 8)) & m); }
                    s.cf = s.of = get_reg(2, sz) != 0;
                } else {
                    int64_t hi = 0; uint64_t lo = 0;
                    kstd::imul128(sext(get_reg(0, sz), sz), sext(v, sz), hi, lo);
                    if (sz == 8) { set_reg(0, 8, lo); set_reg(2, 8, static_cast<uint64_t>(hi)); }
                    else { set_reg(0, sz, lo & m); set_reg(2, sz, (lo >> (sz * 8)) & m); }
                    int64_t r = sext(lo, sz);
                    int64_t rhi = r < 0 ? -1LL : 0LL;
                    s.cf = s.of = (static_cast<uint64_t>(r) != lo) || (rhi != hi);
                }
                return;
            }
            case 6: case 7: { // div / idiv
                uint64_t v = get(o, sz) & m;
                if (v == 0) { stop = StopReason::FAULT; return; }
                if (sz == 1) {
                    uint16_t a = static_cast<uint16_t>(s.r[0]);
                    if (sub == 6) { set_reg(0, 1, a / v); set_reg(4, 1, a % v); }
                    else { int16_t sa = static_cast<int16_t>(a); int8_t sv = static_cast<int8_t>(v); set_reg(0, 1, static_cast<uint64_t>(sa / sv)); set_reg(4, 1, static_cast<uint64_t>(sa % sv)); }
                    return;
                }
                if (sub == 6) {
                    if (sz == 8 && get_reg(2, 8) >= v) { stop = StopReason::FAULT; return; }
                    uint64_t q, r;
                    if (sz == 8) udiv128(get_reg(2, 8), get_reg(0, 8), v, q, r);
                    else { uint64_t aa = (get_reg(2, sz) << (sz * 8)) | get_reg(0, sz); q = aa / v; r = aa % v; }
                    set_reg(0, sz, q); set_reg(2, sz, r);
                } else {
                    int64_t sv = sext(v, sz);
                    if (sz == 8) {
                        uint64_t hi = get_reg(2, 8), lo = get_reg(0, 8);
                        bool neg_a = static_cast<int64_t>(hi) < 0;
                        if (sv == INT64_MIN_) { stop = StopReason::FAULT; return; }          // negacao de INT64_MIN estoura
                        if (neg_a) { lo = ~lo + 1; hi = ~hi + (lo == 0 ? 1 : 0); }
                        uint64_t av = sv < 0 ? static_cast<uint64_t>(-sv) : static_cast<uint64_t>(sv);
                        if (hi >= av) { stop = StopReason::FAULT; return; }
                        uint64_t q, r;
                        udiv128(hi, lo, av, q, r);
                        bool neg_q = neg_a != (sv < 0);
                        if (q > (neg_q ? (1ULL << 63) : ((1ULL << 63) - 1))) { stop = StopReason::FAULT; return; }   // quociente nao cabe
                        int64_t qs = static_cast<int64_t>(neg_q ? 0 - q : q);
                        int64_t rs = static_cast<int64_t>(neg_a ? 0 - r : r);
                        set_reg(0, 8, static_cast<uint64_t>(qs)); set_reg(2, 8, static_cast<uint64_t>(rs));
                    } else {
                        int64_t a = static_cast<int64_t>((get_reg(2, sz) << (sz * 8)) | get_reg(0, sz));
                        a = sext(static_cast<uint64_t>(a), sz * 2);
                        if (sv == -1) {
                            if (a == sext(1ULL << (sz * 16 - 1), sz * 2)) { stop = StopReason::FAULT; return; }   // INT_MIN / -1
                            a = -a;
                            sv = 1;
                        }
                        int64_t qq = a / sv, qr = a % sv;
                        int64_t lim = static_cast<int64_t>(1) << (sz * 8 - 1);
                        if (qq < -lim || qq >= lim) { stop = StopReason::FAULT; return; }   // quociente nao cabe
                        set_reg(0, sz, static_cast<uint64_t>(qq)); set_reg(2, sz, static_cast<uint64_t>(qr));
                    }
                }
                return;
            }
        }
    }

    // Divisao 128/64 sem rotinas de runtime (__udivti3 nao existe no alvo UEFI).
    static void udiv128(uint64_t hi, uint64_t lo, uint64_t d, uint64_t& q, uint64_t& r) {
        uint64_t rem = hi, quo = 0;
        for (int i = 63; i >= 0; --i) {
            bool carry = rem >> 63;
            rem = (rem << 1) | ((lo >> i) & 1);
            quo <<= 1;
            if (carry || rem >= d) { rem -= d; quo |= 1; }
        }
        q = quo; r = rem;
    }

    void string_op(uint8_t op, int sz) {
        int esz = (op & 1) ? sz : 1;
        int64_t step = s.df ? -esz : esz;
        uint64_t count = rep_ ? s.r[1] : 1;
        for (uint64_t i = 0; i < count; ++i) {
            switch (op) {
                case 0xA4: case 0xA5: {
                    uint64_t v = 0;
                    uint8_t* src = mem->host(s.r[6], static_cast<uint64_t>(esz));
                    if (src) memcpy(&v, src, static_cast<size_t>(esz));
                    uint8_t* dst = mem->host(s.r[7], static_cast<uint64_t>(esz));
                    if (dst) memcpy(dst, &v, static_cast<size_t>(esz));
                    s.r[6] += static_cast<uint64_t>(step); s.r[7] += static_cast<uint64_t>(step);
                    break;
                }
                case 0xAA: case 0xAB: {
                    uint64_t v = s.r[0];
                    uint8_t* dst = mem->host(s.r[7], static_cast<uint64_t>(esz));
                    if (dst) memcpy(dst, &v, static_cast<size_t>(esz));
                    s.r[7] += static_cast<uint64_t>(step);
                    break;
                }
                default: { // lods
                    uint64_t v = 0;
                    uint8_t* src = mem->host(s.r[6], static_cast<uint64_t>(esz));
                    if (src) memcpy(&v, src, static_cast<size_t>(esz));
                    set_reg(0, esz, v);
                    s.r[6] += static_cast<uint64_t>(step);
                    break;
                }
            }
            if (mem->fault()) return;
            if (rep_) {
                s.r[1] -= 1;                                     // rcx decrementa por iteracao (retomavel)
                if (i + 1 < count) {
                    ++executed;                                  // cada iteracao consome orcamento
                    if (executed >= budget_) { s.rip = start_rip_; stop = StopReason::BUDGET; return; }
                }
            }
        }
    }

    void two_byte(int sz) {
        uint8_t op = fetch8();
        if (op == 0x05) { if (!hooks || !hooks->syscall(s)) { if (stop == StopReason::RUNNING) stop = StopReason::EXITED; } return; }
        if (op == 0x0B) { stop = StopReason::BAD_OPCODE; bad_op[0] = 0x0F; bad_op[1] = 0x0B; return; }
        if (op == 0x1F || op == 0x1E || op == 0x18 || op == 0x0D) { decode_modrm(); return; } // nop / endbr / prefetch
        if (op == 0xA2) { s.r[0] = 0; s.r[3] = 0x6172694F; s.r[2] = 0x45534F61; s.r[1] = 0x6574696C; return; } // cpuid "GiraOSElite"
        if (op == 0x31) { s.r[0] = executed & 0xFFFFFFFF; s.r[2] = executed >> 32; return; }
        if (op >= 0x40 && op <= 0x4F) { Op o = decode_modrm(); uint64_t v = get(o, sz); if (cond(op - 0x40)) set_reg(modrm_reg_, sz, v); else if (sz == 4) set_reg(modrm_reg_, 4, get_reg(modrm_reg_, 4)); return; }
        if (op >= 0x80 && op <= 0x8F) { int32_t d = static_cast<int32_t>(fetch32()); if (cond(op - 0x80)) s.rip += static_cast<uint64_t>(static_cast<int64_t>(d)); return; }
        if (op >= 0x90 && op <= 0x9F) { Op o = decode_modrm(); set(o, 1, cond(op - 0x90) ? 1 : 0); return; }
        if (op == 0xAF) { Op o = decode_modrm(); imul3(modrm_reg_, sext(get_reg(modrm_reg_, sz), sz), sext(get(o, sz), sz), sz); return; }
        if (op == 0xB6 || op == 0xB7) { Op o = decode_modrm(); set_reg(modrm_reg_, sz, get(o, op == 0xB6 ? 1 : 2)); return; }
        if (op == 0xBE || op == 0xBF) { Op o = decode_modrm(); int ssz = op == 0xBE ? 1 : 2; set_reg(modrm_reg_, sz, static_cast<uint64_t>(sext(get(o, ssz), ssz)) & mask(sz)); return; }
        if (op == 0xA3) { Op o = decode_modrm(); uint64_t bit = get_reg(modrm_reg_, sz) & (static_cast<uint64_t>(sz) * 8 - 1); s.cf = (get(o, sz) >> bit) & 1; return; }
        if (op == 0xBA) { Op o = decode_modrm(1); uint64_t bit = fetch8() & (static_cast<uint64_t>(sz) * 8 - 1); uint64_t v = get(o, sz); s.cf = (v >> bit) & 1;
            int sub = modrm_reg_ & 7; if (sub == 5) set(o, sz, v | (1ULL << bit)); else if (sub == 6) set(o, sz, v & ~(1ULL << bit)); else if (sub == 7) set(o, sz, v ^ (1ULL << bit)); return; }
        if (op == 0xBC || op == 0xBD) {
            Op o = decode_modrm();
            uint64_t v = get(o, sz);
            int bits = sz * 8;
            if (rep_ == 0xF3) { // tzcnt / lzcnt
                int c = 0;
                if (op == 0xBC) { while (c < bits && !((v >> c) & 1)) ++c; }
                else { while (c < bits && !((v >> (bits - 1 - c)) & 1)) ++c; }
                s.cf = c == bits; s.zf = c == 0;
                set_reg(modrm_reg_, sz, static_cast<uint64_t>(c));
                return;
            }
            s.zf = v == 0;
            if (v) { int i = op == 0xBC ? 0 : bits - 1; while (!((v >> i) & 1)) i += op == 0xBC ? 1 : -1; set_reg(modrm_reg_, sz, static_cast<uint64_t>(i)); }
            return;
        }
        if (op >= 0xC8 && op <= 0xCF) {
            int reg = (op & 7) | ((rex_ & 1) ? 8 : 0);
            uint64_t v = s.r[reg], r = 0;
            int n = sz == 8 ? 8 : 4;
            for (int i = 0; i < n; ++i) r = (r << 8) | ((v >> (i * 8)) & 0xFF);
            set_reg(reg, sz == 8 ? 8 : 4, r);
            return;
        }
        if (op == 0xC1 || op == 0xC0) { int osz = op == 0xC0 ? 1 : sz; Op o = decode_modrm(); uint64_t a = get(o, osz), b = get_reg(modrm_reg_, osz); uint64_t r = alu(0, a, b, osz); set_reg(modrm_reg_, osz, a); set(o, osz, r); return; } // xadd
        if (op == 0xB1 || op == 0xB0) { // cmpxchg
            int osz = op == 0xB0 ? 1 : sz;
            Op o = decode_modrm();
            uint64_t d = get(o, osz);
            alu(7, get_reg(0, osz), d, osz);
            if (s.zf) set(o, osz, get_reg(modrm_reg_, osz)); else set_reg(0, osz, d);
            return;
        }
        stop = StopReason::BAD_OPCODE;
        bad_op[0] = 0x0F;
        bad_op[1] = op;
    }
};
} // namespace compat

