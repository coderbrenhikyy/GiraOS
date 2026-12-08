#pragma once
// GiraForge CC — runtime nativo embutido (compilado junto de cada programa).
// Escrito no proprio subconjunto C aceito pelo compilador; fala com o sistema
// apenas por chamadas de sistema Linux (write/read/open/close/mmap/exit),
// traduzidas pelo GiraCompat no GiraOS ou executadas diretamente num Linux.
namespace forge::cc {
inline constexpr const char RUNTIME_SRC[] = R"GIRA(
typedef unsigned long size_t;
typedef long ssize_t;
typedef long intptr_t;
typedef unsigned long uintptr_t;
typedef long int64_t;
typedef unsigned long uint64_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef char int8_t;
typedef unsigned char uint8_t;
typedef struct __gira_file FILE;
#define NULL 0
#define EOF (-1)
#define stdin ((FILE*)0)
#define stdout ((FILE*)1)
#define stderr ((FILE*)2)
#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX 2147483647
#define INT_MAX 2147483647
#define INT_MIN (-2147483647 - 1)
#define LONG_MAX 9223372036854775807L
#define UINT_MAX 4294967295U
#define CHAR_BIT 8
#define assert(x) ((x) ? 0 : __assert_fail(#x))

long __sys_write(long fd, long buf, long n);
long __sys_read(long fd, long buf, long n);
long __sys_open(long path, long flags, long mode);
long __sys_close(long fd);
long __sys_mmap(long len);
long __sys_exit(long code);

size_t strlen(const char* s) { const char* p = s; while (*p) p++; return p - s; }
int strcmp(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char* a, const char* b, size_t n) { while (n && *a && *a == *b) { a++; b++; n--; } if (!n) return 0; return (unsigned char)*a - (unsigned char)*b; }
char* strcpy(char* d, const char* s) { char* r = d; while ((*d++ = *s++)) {} return r; }
char* strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
char* strcat(char* d, const char* s) { strcpy(d + strlen(d), s); return d; }
char* strchr(const char* s, int c) { for (;; s++) { if (*s == (char)c) return (char*)s; if (!*s) return 0; } }
char* strrchr(const char* s, int c) { const char* r = 0; for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char*)r; } }
char* strstr(const char* h, const char* n) { size_t l = strlen(n); if (!l) return (char*)h; for (; *h; h++) if (!strncmp(h, n, l)) return (char*)h; return 0; }
void* memcpy(void* d, const void* s, size_t n) { char* dd = d; const char* ss = s; while (n--) *dd++ = *ss++; return d; }
void* memmove(void* d, const void* s, size_t n) { char* dd = d; const char* ss = s; if (dd < ss) { while (n--) *dd++ = *ss++; } else { dd += n; ss += n; while (n--) *--dd = *--ss; } return d; }
void* memset(void* d, int c, size_t n) { char* p = d; while (n--) *p++ = (char)c; return d; }
int memcmp(const void* a, const void* b, size_t n) { const unsigned char* x = a; const unsigned char* y = b; for (; n; n--, x++, y++) if (*x != *y) return *x - *y; return 0; }

int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isalnum(int c) { return isdigit(c) || isalpha(c); }
int isspace(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int isprint(int c) { return c >= 32 && c < 127; }
int ispunct(int c) { return isprint(c) && !isalnum(c) && c != ' '; }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }

// [S-08] strtol com saturacao (estilo libc): acumula a magnitude em unsigned
// long; digitos longos vindos do programa convidado nao estouram `long` (UB).
static const long kLongMax = 9223372036854775807L;
static const long kLongMin = (-9223372036854775807L - 1);
static long strtol_sat(const char* s, char** end, int base, int neg) {
    unsigned long acc = 0; int over = 0;
    const char* p = s;
    for (;; ++p) { int d; if (isdigit(*p)) d = *p - '0'; else if (isalpha(*p)) d = tolower(*p) - 'a' + 10; else break; if (d >= base) break;
        if (!over) { if (acc > (0xFFFFFFFFFFFFFFFFul - (unsigned long)d) / (unsigned long)base) over = 1; else acc = acc * (unsigned long)base + (unsigned long)d; } }
    if (end) *end = (char*)p;
    if (over) return neg ? kLongMin : kLongMax;
    if (neg) { if (acc >= 9223372036854775808ul) return kLongMin; return -(long)acc; }
    if (acc > 9223372036854775807ul) return kLongMax;
    return (long)acc;
}
int abs(int v) { return v == (-2147483647 - 1) ? (-2147483647 - 1) : (v < 0 ? -v : v); }  // [S-08] abs(INT_MIN) e UB
long labs(long v) { return v == kLongMin ? kLongMin : (v < 0 ? -v : v); }  // [S-08]
long atol(const char* s) { int neg = 0; while (isspace(*s)) s++; if (*s == '-' || *s == '+') { neg = *s == '-'; s++; } return strtol_sat(s, 0, 10, neg);  /* NULL = 0 neste runtime C */ }  // [S-08]
int atoi(const char* s) { return (int)atol(s); }
long strtol(const char* s, char** end, int base) {
    long r = 0; int neg = 0;
    while (isspace(*s)) s++;
    if (*s == '-' || *s == '+') { neg = *s == '-'; s++; }
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
    if (base == 0) base = s[0] == '0' ? 8 : 10;
    (void)r;
    return strtol_sat(s, end, base, neg);  // [S-08]
}

static unsigned long __rand_state = 1;
void srand(unsigned int s) { __rand_state = s; }
int rand(void) { __rand_state = __rand_state * 1103515245 + 12345; return (int)((__rand_state / 65536) % 2147483648); }

/* alocador: blocos de mmap com cabecalho de tamanho; free devolve o ultimo bloco */
static char* __heap_cur = 0;
static char* __heap_end = 0;
static char* __heap_last = 0;
void* malloc(size_t n) {
    size_t need = (n + 16 + 15) & ~(size_t)15;
    if (!__heap_cur || __heap_cur + need > __heap_end) {
        size_t chunk = need > 1048576 ? need : 1048576;
        long p = __sys_mmap((long)chunk);
        if (p < 0 && p > -4096) return 0;
        __heap_cur = (char*)p;
        __heap_end = __heap_cur + chunk;
    }
    char* b = __heap_cur;
    *(size_t*)b = n;
    __heap_last = b;
    __heap_cur += need;
    return b + 16;
}
void free(void* p) {
    if (!p) return;
    char* b = (char*)p - 16;
    if (b == __heap_last) { __heap_cur = b; __heap_last = 0; }
}
void* calloc(size_t n, size_t s) { char* p = malloc(n * s); if (p) memset(p, 0, n * s); return p; }
void* realloc(void* p, size_t n) {
    if (!p) return malloc(n);
    size_t old = *(size_t*)((char*)p - 16);
    char* b = (char*)p - 16;
    if (b == __heap_last && b + ((n + 31) & ~(size_t)15) <= __heap_end) { *(size_t*)b = n; __heap_cur = b + ((n + 31) & ~(size_t)15); return p; }
    char* q = malloc(n);
    if (q) memcpy(q, p, old < n ? old : n);
    return q;
}
char* strdup(const char* s) { size_t n = strlen(s) + 1; char* d = malloc(n); if (d) memcpy(d, s, n); return d; }
void exit(int code) { __sys_exit(code); }
void abort(void) { __sys_exit(134); }
int __assert_fail(const char* e) { __sys_write(2, (long)"assert falhou: ", 15); __sys_write(2, (long)e, strlen(e)); __sys_write(2, (long)"\n", 1); __sys_exit(134); return 0; }

void qsort(void* base, size_t n, size_t sz, int (*cmp)(const void*, const void*)) {
    char* a = base;
    char tmp[256];
    if (sz > 256) return;
    for (size_t i = 1; i < n; i++) {
        memcpy(tmp, a + i * sz, sz);
        size_t j = i;
        while (j > 0 && cmp(a + (j - 1) * sz, tmp) > 0) { memcpy(a + j * sz, a + (j - 1) * sz, sz); j--; }
        memcpy(a + j * sz, tmp, sz);
    }
}

/* formatacao printf: escreve em buffer (cap) ou direto no descritor fd */
struct __fmt_sink { char* out; long cap; long len; int fd; char chunk[256]; int used; };
static void __sink_put(struct __fmt_sink* s, char c) {
    if (s->fd >= 0) { s->chunk[s->used++] = c; if (s->used == 256) { __sys_write(s->fd, (long)s->chunk, 256); s->used = 0; } }
    else if (s->len + 1 < s->cap) s->out[s->len] = c;
    s->len++;
}
static void __sink_pad(struct __fmt_sink* s, char c, int n) { while (n-- > 0) __sink_put(s, c); }
long __vformat(int fd, char* out, long cap, const char* f, char* ap, long stride) {
    struct __fmt_sink s;
    s.out = out; s.cap = cap; s.len = 0; s.fd = fd; s.used = 0;
    for (; *f; f++) {
        if (*f != '%') { __sink_put(&s, *f); continue; }
        f++;
        int left = 0, zero = 0, plus = 0, space = 0, alt = 0, width = 0, prec = -1, lng = 0;
        for (;; f++) { if (*f == '-') left = 1; else if (*f == '0') zero = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else if (*f == '#') alt = 1; else break; }
        if (*f == '*') { width = (int)*(long*)ap; ap += stride; f++; if (width < 0) { left = 1; width = -width; } }
        while (isdigit(*f)) width = width * 10 + (*f++ - '0');
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = (int)*(long*)ap; ap += stride; f++; } while (isdigit(*f)) prec = prec * 10 + (*f++ - '0'); }
        while (*f == 'l' || *f == 'h' || *f == 'z' || *f == 'j' || *f == 't') { if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't') lng = 1; f++; }
        char c = *f;
        if (!c) break;
        if (c == '%') { __sink_put(&s, '%'); continue; }
        if (c == 'c') { long v = *(long*)ap; ap += stride; if (!left) __sink_pad(&s, ' ', width - 1); __sink_put(&s, (char)v); if (left) __sink_pad(&s, ' ', width - 1); continue; }
        if (c == 's') {
            const char* str = *(char**)ap; ap += stride;
            if (!str) str = "(null)";
            int n = (int)strlen(str);
            if (prec >= 0 && n > prec) n = prec;
            if (!left) __sink_pad(&s, ' ', width - n);
            for (int i = 0; i < n; i++) __sink_put(&s, str[i]);
            if (left) __sink_pad(&s, ' ', width - n);
            continue;
        }
        char digits[32];
        int nd = 0, neg = 0;
        unsigned long u;
        long raw = *(long*)ap; ap += stride;
        int base = 10, upper = 0;
        if (c == 'd' || c == 'i') { long v = lng ? raw : (long)(int)raw; if (v < 0) { neg = 1; u = (unsigned long)(-v); } else u = (unsigned long)v; }
        else if (c == 'u' || c == 'x' || c == 'X' || c == 'o' || c == 'p' || c == 'b') {
            u = (lng || c == 'p') ? (unsigned long)raw : (unsigned long)(unsigned int)raw;
            if (c == 'x' || c == 'p') base = 16; if (c == 'X') { base = 16; upper = 1; } if (c == 'o') base = 8; if (c == 'b') base = 2;
            if (c == 'p') alt = 1;
        } else { __sink_put(&s, '%'); __sink_put(&s, c); continue; }
        do { int d = (int)(u % base); digits[nd++] = d < 10 ? '0' + d : (upper ? 'A' : 'a') + d - 10; u /= base; } while (u);
        while (prec > nd) digits[nd++] = '0';
        int prefix = 0;
        char pre[3];
        if (neg) pre[prefix++] = '-'; else if (plus && (c == 'd' || c == 'i')) pre[prefix++] = '+'; else if (space && (c == 'd' || c == 'i')) pre[prefix++] = ' ';
        if (alt && base == 16) { pre[prefix++] = '0'; pre[prefix++] = upper ? 'X' : 'x'; }
        int total = nd + prefix;
        if (!left && !(zero && prec < 0)) __sink_pad(&s, ' ', width - total);
        for (int i = 0; i < prefix; i++) __sink_put(&s, pre[i]);
        if (!left && zero && prec < 0) __sink_pad(&s, '0', width - total);
        while (nd) __sink_put(&s, digits[--nd]);
        if (left) __sink_pad(&s, ' ', width - total);
    }
    if (s.fd >= 0 && s.used) __sys_write(s.fd, (long)s.chunk, s.used);
    if (s.fd < 0 && s.cap > 0) s.out[s.len < s.cap ? s.len : s.cap - 1] = 0;
    return s.len;
}
int printf(const char* f, ...) { return (int)__vformat(1, 0, 0, f, __va_ptr(1), __va_stride()); }
int fprintf(FILE* fp, const char* f, ...) { return (int)__vformat((int)(long)fp, 0, 0, f, __va_ptr(2), __va_stride()); }
int sprintf(char* o, const char* f, ...) { return (int)__vformat(-1, o, 2147483647, f, __va_ptr(2), __va_stride()); }
int snprintf(char* o, size_t n, const char* f, ...) { return (int)__vformat(-1, o, (long)n, f, __va_ptr(3), __va_stride()); }
int putchar(int c) { char b = (char)c; __sys_write(1, (long)&b, 1); return c; }
int fputc(int c, FILE* fp) { char b = (char)c; __sys_write((long)fp, (long)&b, 1); return c; }
int putc(int c, FILE* fp) { return fputc(c, fp); }
int puts(const char* s) { __sys_write(1, (long)s, strlen(s)); __sys_write(1, (long)"\n", 1); return 0; }
int fputs(const char* s, FILE* fp) { __sys_write((long)fp, (long)s, strlen(s)); return 0; }
int fflush(FILE* fp) { return 0; }
int getchar(void) { char c; if (__sys_read(0, (long)&c, 1) != 1) return -1; return (unsigned char)c; }
long __cout_str(long os, const char* s) { __sys_write(os, (long)s, strlen(s)); return os; }
long __cout_char(long os, long c) { char b = (char)c; __sys_write(os, (long)&b, 1); return os; }
long __cout_long(long os, long v) { char t[24]; int n = 0; unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v; do { t[n++] = '0' + u % 10; u /= 10; } while (u); if (v < 0) t[n++] = '-'; char o[24]; for (int i = 0; i < n; i++) o[i] = t[n - 1 - i]; __sys_write(os, (long)o, n); return os; }
long __cout_bool(long os, long v) { return __cout_str(os, v ? "1" : "0"); }
)GIRA";
} // namespace forge::cc

