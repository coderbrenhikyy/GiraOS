// GiraOS Elite — rotinas de runtime de inteiros de 128 bits + atexit (freestanding).
//
// Por que este arquivo existe
// ---------------------------
// O link freestanding UEFI (clang++, -nostdlib, lld-link, -subsystem:efi_application)
// falhava no alvo x86_64 (CI, run 47705510031) com:
//   lld-link: error: undefined symbol: __divti3
//   lld-link: error: undefined symbol: __udivti3
//   lld-link: error: undefined symbol: atexit
// O codigo v2.2 usa divisao de __int128 em kernel/media/editor.hpp (Timeline) e
// kernel/media/broadcast.hpp (pts * 90000 / ts), e o kernel freestanding nao linka
// compiler-rt nem libgcc. Este arquivo fornece as rotinas que faltam, com o mesmo
// nome e a mesma assinatura que o compiler-rt/libgcc, para os 4 alvos do build.sh
// (x86_64, ARM64, ARMv7 e RISC-V). Ele entra em SOURCES_COMMON.
//
// Regras de implementacao (para o proprio arquivo nao gerar chamadas a rotinas
// de runtime — seria recursao infinita no link):
//   * __int128 / unsigned __int128 aparecem SOMENTE nos tipos dos parametros e
//     dos retornos. Dentro das funcoes tudo e decomposto em membros uint64_t
//     (struct U128 { lo, hi }) e, na multiplicacao, em membros uint32_t.
//   * Nenhuma expressao com '/' ou '%' sobre tipos de 64 bits: no ARMv7 (32 bits)
//     isso chamaria __divdi3/__udivdi3, que tambem nao existem no alvo.
//   * Nenhuma divisao de 128 bits dentro das implementacoes: a divisao e feita
//     por divisao longa bit a bit (128 iteracoes de shift, comparacao e
//     subtracao sobre uint64_t).
//   * Nenhuma multiplicacao 64x64: a multiplicacao usa produtos 32x32 -> 64
//     (umull no ARM, mul no x86_64/AArch64/RISC-V), como faz o proprio compiler-rt.
//   * Nenhuma chamada a memcpy/memset: a conversao entre __int128 e U128 usa
//     uniao (type-punning suportado por GCC/Clang, mesmo padrao do compiler-rt).
//   * Assume little-endian (todos os 4 alvos sao LE); verificado em tempo de
//     compilacao abaixo.
//
// Divisao por zero
// ----------------
// Dividir por zero e comportamento indefinido em C e no compiler-rt. Aqui as
// funcoes de divisao/modulo retornam 0 nesse caso (quociente 0 e resto 0), em
// vez de travar o kernel. Documentado e coberto pelo harness de teste.
//
// Contagem de shift fora de [0, 128)
// ----------------------------------
// Tambem e indefinido em C. Aqui: __ashlti3/__lshrti3 retornam 0 para qualquer
// contagem fora do intervalo; __ashrti3 retorna -1 se o operando for negativo
// e 0 caso contrario (o mesmo que "deslocar tudo para fora", igual a semantica
// do libgcc para contagens grandes).
//
// atexit / __cxa_atexit
// ----------------------
// No-ops que retornam 0. O kernel nunca sai, entao destrutores de objetos
// estaticos nunca rodam; registrar um destrutor seria apenas vazar a entrada.
// O __cxa_atexit existe para os alvos ELF (RISC-V) e o atexit para o codigo
// gerado pelo compilador (_GLOBAL__sub_I_*) nos alvos UEFI.
//
// Verificacao: work/github-v2.2/fix-build/test_runtime_rt.cpp confronta cada
// funcao contra a aritmetica nativa de __int128 do hospedeiro (valores
// aleatorios + bordas). O teste no CI real (clang/lld, 4 alvos) fica para o
// coordenador: este arquivo nunca foi compilado com clang neste ambiente.

#include <cstdint>

#if defined(__BYTE_ORDER__) && defined(__ORDER_LITTLE_ENDIAN__)
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "runtime_rt.cpp assume little-endian (todos os alvos GiraOS sao LE)"
#endif
#endif

namespace {

// Um __int128 decomposto em dois membros de 64 bits. A uniao abaixo converte
// entre as duas representacoes sem nenhuma chamada de funcao.
struct U128 {
    std::uint64_t lo;
    std::uint64_t hi;
};

union U128Bits {
    unsigned __int128 v;
    U128 w;
};

U128 to_u128(unsigned __int128 v) {
    U128Bits b;
    b.v = v;
    return b.w;
}

unsigned __int128 from_u128(U128 w) {
    U128Bits b;
    b.w = w;
    return b.v;
}

// Negacao (complemento de dois) so com aritmetica de 64 bits.
// -x = ~x + 1; o carry para o membro alto existe se e somente se lo era 0.
U128 neg_u128(U128 a) {
    U128 r;
    r.lo = static_cast<std::uint64_t>(0) - a.lo;
    r.hi = ~a.hi + ((r.lo == 0) ? std::uint64_t{1} : std::uint64_t{0});
    return r;
}

// Subtracao com borrow, so com aritmetica de 64 bits.
U128 sub_u128(U128 a, U128 b) {
    U128 r;
    r.lo = a.lo - b.lo;
    r.hi = a.hi - b.hi - ((a.lo < b.lo) ? std::uint64_t{1} : std::uint64_t{0});
    return r;
}

// Divisao longa bit a bit (128 iteracoes). Devolve o quociente; se rem_out nao
// for nulo, recebe o resto. Divisor zero: quociente 0 e resto 0 (ver cabecalho).
//
// Invariante: apos cada iteracao o resto parcial R satisfaz R < d, logo antes
// do proximo shift vale R < d e o valor deslocado 2*R + bit < 2*d + 1 <= 2^129 - 1,
// ou seja, cabe em 128 bits + 1 bit de carry (rem_carry). Quando rem_carry e 1,
// o resto verdadeiro e >= 2^128 > d, entao a subtracao sempre acontece; e nesse
// caso o membro baixo do resto e < d (senao R - d seria >= 2^128, contradizendo
// R < 2*d + 1), de modo que a subtracao de 128 bits com wrap produz exatamente
// R - d e o carry zera. Sem esse bit extra, divisores > 2^127 dariam quociente
// errado.
U128 udivmod128(U128 n, U128 d, U128* rem_out) {
    U128 q{0, 0};
    U128 rem{0, 0};
    std::uint64_t rem_carry = 0;
    if (d.lo == 0 && d.hi == 0) {
        if (rem_out != nullptr) {
            *rem_out = rem;
        }
        return q;
    }
    for (int i = 127; i >= 0; --i) {
        rem_carry = rem.hi >> 63;
        rem.hi = (rem.hi << 1) | (rem.lo >> 63);
        std::uint64_t bit = 0;
        if (i >= 64) {
            bit = (n.hi >> (i - 64)) & std::uint64_t{1};
        } else {
            bit = (n.lo >> i) & std::uint64_t{1};
        }
        rem.lo = (rem.lo << 1) | bit;
        bool ge = (rem_carry != 0) || (rem.hi > d.hi) ||
                  (rem.hi == d.hi && rem.lo >= d.lo);
        if (ge) {
            rem = sub_u128(rem, d);
            rem_carry = 0;
            if (i >= 64) {
                q.hi |= (std::uint64_t{1} << (i - 64));
            } else {
                q.lo |= (std::uint64_t{1} << i);
            }
        }
    }
    if (rem_out != nullptr) {
        *rem_out = rem;
    }
    return q;
}

// Multiplicacao 128x128 -> 128 (bits baixos) por membros de 32 bits.
// Cada acumulador cur = r + a*b + carry satisfaz cur <= 2^64 - 1:
//   r <= 2^32 - 1, a*b <= (2^32 - 1)^2 = 2^64 - 2^33 + 1 e, por inducao,
//   carry = cur >> 32 <= 2^32 - 1. Logo nao ha overflow de uint64_t e o
//   produto 32x32 -> 64 nunca vira uma multiplicacao 64x64.
U128 mul128(U128 a, U128 b) {
    std::uint32_t al[4] = {
        static_cast<std::uint32_t>(a.lo),
        static_cast<std::uint32_t>(a.lo >> 32),
        static_cast<std::uint32_t>(a.hi),
        static_cast<std::uint32_t>(a.hi >> 32),
    };
    std::uint32_t bl[4] = {
        static_cast<std::uint32_t>(b.lo),
        static_cast<std::uint32_t>(b.lo >> 32),
        static_cast<std::uint32_t>(b.hi),
        static_cast<std::uint32_t>(b.hi >> 32),
    };
    std::uint32_t r[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; ++i) {
        std::uint64_t carry = 0;
        for (int j = 0; j < 4 - i; ++j) {
            std::uint64_t cur = static_cast<std::uint64_t>(r[i + j]) +
                                static_cast<std::uint64_t>(al[i]) * bl[j] + carry;
            r[i + j] = static_cast<std::uint32_t>(cur);
            carry = cur >> 32;
        }
    }
    U128 out;
    out.lo = static_cast<std::uint64_t>(r[0]) |
             (static_cast<std::uint64_t>(r[1]) << 32);
    out.hi = static_cast<std::uint64_t>(r[2]) |
             (static_cast<std::uint64_t>(r[3]) << 32);
    return out;
}

}  // namespace

extern "C" {

// --- divisao / modulo (assinaturas identicas as do compiler-rt/libgcc) ---

unsigned __int128 __udivti3(unsigned __int128 a, unsigned __int128 b) {
    return from_u128(udivmod128(to_u128(a), to_u128(b), nullptr));
}

unsigned __int128 __umodti3(unsigned __int128 a, unsigned __int128 b) {
    U128 rem{0, 0};
    (void)udivmod128(to_u128(a), to_u128(b), &rem);
    return from_u128(rem);
}

__int128 __divti3(__int128 a, __int128 b) {
    U128 ua = to_u128(static_cast<unsigned __int128>(a));
    U128 ub = to_u128(static_cast<unsigned __int128>(b));
    bool neg_a = (ua.hi >> 63) != 0;
    bool neg_b = (ub.hi >> 63) != 0;
    if (ub.lo == 0 && ub.hi == 0) {
        return 0;  // divisao por zero: 0 (ver cabecalho)
    }
    if (neg_a) {
        ua = neg_u128(ua);
    }
    if (neg_b) {
        ub = neg_u128(ub);
    }
    U128 q = udivmod128(ua, ub, nullptr);
    if (neg_a != neg_b) {
        q = neg_u128(q);
    }
    return static_cast<__int128>(from_u128(q));
}

__int128 __modti3(__int128 a, __int128 b) {
    U128 ua = to_u128(static_cast<unsigned __int128>(a));
    U128 ub = to_u128(static_cast<unsigned __int128>(b));
    bool neg_a = (ua.hi >> 63) != 0;
    bool neg_b = (ub.hi >> 63) != 0;
    if (ub.lo == 0 && ub.hi == 0) {
        return 0;  // divisao por zero: 0 (ver cabecalho)
    }
    if (neg_a) {
        ua = neg_u128(ua);
    }
    if (neg_b) {
        ub = neg_u128(ub);
    }
    U128 rem{0, 0};
    (void)udivmod128(ua, ub, &rem);
    if (neg_a) {
        rem = neg_u128(rem);
    }
    return static_cast<__int128>(from_u128(rem));
}

// Divisao+modulo combinadas (mesma assinatura do compiler-rt/libgcc). O
// clang nao costuma emitir estas, mas o GCC sim quando quociente e resto do
// mesmo par sao usados juntos; defini-las evita um futuro erro de link.
unsigned __int128 __udivmodti4(unsigned __int128 a, unsigned __int128 b,
                               unsigned __int128* rem) {
    U128 r{0, 0};
    U128 q = udivmod128(to_u128(a), to_u128(b), &r);
    if (rem != nullptr) {
        *rem = from_u128(r);
    }
    return from_u128(q);
}

__int128 __divmodti4(__int128 a, __int128 b, __int128* rem) {
    U128 ua = to_u128(static_cast<unsigned __int128>(a));
    U128 ub = to_u128(static_cast<unsigned __int128>(b));
    bool neg_a = (ua.hi >> 63) != 0;
    bool neg_b = (ub.hi >> 63) != 0;
    U128 q{0, 0};
    U128 r{0, 0};
    if (ub.lo != 0 || ub.hi != 0) {
        if (neg_a) {
            ua = neg_u128(ua);
        }
        if (neg_b) {
            ub = neg_u128(ub);
        }
        q = udivmod128(ua, ub, &r);
        if (neg_a != neg_b) {
            q = neg_u128(q);
        }
        if (neg_a) {
            r = neg_u128(r);
        }
    }
    if (rem != nullptr) {
        *rem = static_cast<__int128>(from_u128(r));
    }
    return static_cast<__int128>(from_u128(q));
}

// --- multiplicacao (o resultado em bits e o mesmo com sinal ou sem) ---

__int128 __multi3(__int128 a, __int128 b) {
    U128 r = mul128(to_u128(static_cast<unsigned __int128>(a)),
                    to_u128(static_cast<unsigned __int128>(b)));
    return static_cast<__int128>(from_u128(r));
}

// --- shifts (contagem fora de [0, 128): ver cabecalho) ---

__int128 __ashlti3(__int128 a, int b) {
    if (b < 0 || b >= 128) {
        return 0;
    }
    if (b == 0) {
        return a;
    }
    U128 u = to_u128(static_cast<unsigned __int128>(a));
    U128 r;
    if (b < 64) {
        r.hi = (u.hi << b) | (u.lo >> (64 - b));
        r.lo = u.lo << b;
    } else {
        r.hi = u.lo << (b - 64);
        r.lo = 0;
    }
    return static_cast<__int128>(from_u128(r));
}

unsigned __int128 __lshrti3(unsigned __int128 a, int b) {
    if (b < 0 || b >= 128) {
        return 0;
    }
    if (b == 0) {
        return a;
    }
    U128 u = to_u128(a);
    U128 r;
    if (b < 64) {
        r.lo = (u.lo >> b) | (u.hi << (64 - b));
        r.hi = u.hi >> b;
    } else {
        r.lo = u.hi >> (b - 64);
        r.hi = 0;
    }
    return from_u128(r);
}

__int128 __ashrti3(__int128 a, int b) {
    U128 u = to_u128(static_cast<unsigned __int128>(a));
    bool neg = (u.hi >> 63) != 0;
    if (b < 0 || b >= 128) {
        return neg ? -1 : 0;
    }
    if (b == 0) {
        return a;
    }
    U128 r;
    if (b < 64) {
        r.lo = (u.lo >> b) | (u.hi << (64 - b));
        r.hi = (u.hi >> b) |
               (neg ? (~std::uint64_t{0} << (64 - b)) : std::uint64_t{0});
    } else if (b == 64) {
        r.lo = u.hi;
        r.hi = neg ? ~std::uint64_t{0} : std::uint64_t{0};
    } else {
        r.lo = (u.hi >> (b - 64)) |
               (neg ? (~std::uint64_t{0} << (128 - b)) : std::uint64_t{0});
        r.hi = neg ? ~std::uint64_t{0} : std::uint64_t{0};
    }
    return static_cast<__int128>(from_u128(r));
}

// --- fim de programa (o kernel nunca sai) ---

int atexit(void (*)(void)) {
    return 0;
}

int __cxa_atexit(void (*)(void*), void*, void*) {
    return 0;
}

}  // extern "C"
