/* Programa convidado dos testes do GiraCompat: o mesmo fonte vira ELF Linux
 * (x86_64/ARM64) e Mach-O macOS (x86_64/ARM64). Sem libc: so syscalls.
 * Reconstruido na v1.2 (o original nao veio no pacote da v1.1). */
#if defined(GUEST_LINUX_X86)
#  define SYS_WRITE 1
#  define SYS_EXIT 60
#elif defined(GUEST_LINUX_A64)
#  define SYS_WRITE 64
#  define SYS_EXIT 93
#elif defined(GUEST_DARWIN_X86)
#  define SYS_WRITE 0x2000004
#  define SYS_EXIT 0x2000001
#else
#  define SYS_WRITE 4
#  define SYS_EXIT 1
#endif

static long sys3(long n, long a, long b, long c) {
#if defined(__x86_64__)
    long r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory");
    return r;
#else
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
#  if defined(GUEST_DARWIN_A64)
    register long x16 __asm__("x16") = n;
    __asm__ volatile("svc #0x80" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x16) : "memory");
#  else
    register long x8 __asm__("x8") = n;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x8) : "memory");
#  endif
    return x0;
#endif
}

static unsigned long slen(const char* s) { unsigned long n = 0; while (s[n]) ++n; return n; }
static void put(const char* s) { sys3(SYS_WRITE, 1, (long)s, (long)slen(s)); }
static void putnum(unsigned long v) {
    char b[24]; int i = 23; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    put(b + i);
}
static unsigned long fib(unsigned long n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
static int primo(unsigned n) {
    if (n < 2) return 0;
    for (unsigned d = 2; d * d <= n; ++d) if (n % d == 0) return 0;
    return 1;
}
static volatile unsigned long tabela[16];

void _start(void) {
    put("Ola do " TARGET_NAME "!\n");
    put("fib(20)="); putnum(fib(20)); put("\n");
    unsigned long s = 0;
    for (unsigned n = 0; n < 1000; ++n) if (primo(n)) s += n;
    put("primos<1000="); putnum(s); put("\n");
    unsigned long t = 0;
    for (unsigned long i = 1; i <= 15; ++i) tabela[i] = i * 2148;
    for (unsigned long i = 1; i <= 15; ++i) t += tabela[i] / 3;   /* divisao por constante (umulh) */
    put("tabela="); putnum(t); put("\n");
    sys3(SYS_EXIT, 42, 0, 0);
    for (;;) {}
}

