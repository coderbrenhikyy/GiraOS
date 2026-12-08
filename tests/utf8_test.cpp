#include "../include/types.hpp"
extern "C" int printf(const char*, ...);

int main() {
    uint64_t valid_ok = 0, rejected_ok = 0;
    char buf[8];
    for (uint32_t cp = 0; cp <= 0x110000; ++cp) {
        bool is_valid = !(cp >= 0xD800 && cp <= 0xDFFF) && cp <= 0x10FFFF;
        int n = kstd::utf8_encode(cp, buf);
        if (!is_valid) {
            if (n != 0) { printf("FAIL: encode aceitou U+%X\n", cp); return 1; }
            ++rejected_ok;
            continue;
        }
        int expected = (cp < 0x80) ? 1 : (cp < 0x800) ? 2 : (cp < 0x10000) ? 3 : 4;
        if (n != expected) { printf("FAIL: len U+%X got %d exp %d\n", cp, n, expected); return 1; }
        buf[n] = 0;
        const char* p = buf;
        uint32_t dec = kstd::utf8_next(p);
        if (dec != cp || (p - buf) != n) {
            printf("FAIL: roundtrip U+%X got U+%X\n", cp, dec);
            return 1;
        }
        ++valid_ok;
    }
    // Overlongs must decode to U+FFFD
    const char* overlongs[] = { "\xC0\xAF", "\xE0\x80\xAF", "\xF0\x80\x80\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80" };
    for (const char* s : overlongs) {
        const char* p = s;
        if (kstd::utf8_next(p) != 0xFFFD) { printf("FAIL: overlong/surrogate aceito\n"); return 1; }
    }
    printf("PASS: UTF-8 roundtrip U+0000..U+10FFFF ok (valid=%llu, rejected=%llu, overlongs=5/5)\n",
           (unsigned long long)valid_ok, (unsigned long long)rejected_ok);
    return 0;
}
