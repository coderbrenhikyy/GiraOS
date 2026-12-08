// GiraOS Elite v2.4 (T-34) — Harness unificado compativel com libFuzzer (LLVMFuzzerTestOneInput)
// Cobre parsers criticos: HID, ACPI AML _S5_, TLS Proxy HTTP CONNECT, IPv4 Reassembler e EFI path.
// Compilar com libFuzzer: clang++ -std=c++20 -O1 -g -fsanitize=fuzzer,address,undefined tests/fuzz_libfuzzer_targets.cpp
// Compilar standalone:    g++ -std=c++20 -O2 -DFUZZ_STANDALONE -fsanitize=address,undefined tests/fuzz_libfuzzer_targets.cpp
#include "../arch/hid.hpp"
#include "../arch/efi_fw.hpp"
#include "../net/tls_proxy.hpp"
#include "../net/ipv4_reasm.hpp"
#include "../experimental/v30_foundations.hpp"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (!data || size < 2) return 0;
    uint8_t sel = data[0] % 5u;
    const uint8_t* p = data + 1;
    size_t n = size - 1;
    switch (sel) {
        case 0: {
            hid::Device dev{};
            (void)hid::parse(p, n, dev);
            break;
        }
        case 1: {
            (void)v30_foundations::parse_aml_s5(p, n);
            break;
        }
        case 2: {
            (void)tls_proxy::parse_connect_response(p, n);
            break;
        }
        case 3: {
            net_hardening::Ipv4Reassembler r{};
            uint8_t out[64]{};
            uint16_t off = (n >= 2) ? static_cast<uint16_t>((p[0] & 0x3Fu) * 8u) : 0;
            bool mf = (n >= 2) && ((p[1] & 1u) != 0);
            if (n > 2) (void)r.feed(1, 2, 7, 17, off, mf, p + 2, n - 2, 1000, out, sizeof(out));
            break;
        }
        case 4: {
            char path[128]{};
            size_t l = n < 127 ? n : 127;
            memcpy(path, p, l);
            path[l] = '\0';
            (void)fw::is_safe_boot_relpath(path);
            (void)fw::is_reserved_boot_path(path);
            uint16_t u16[128]{};
            (void)fw::utf8_to_utf16_path(path, u16, 128);
            break;
        }
    }
    return 0;
}

#ifdef FUZZ_STANDALONE
#include <stdio.h>
int main() {
    uint64_t rng = 0xCAFEBABE12345678ULL;
    uint8_t buf[128]{};
    for (int it = 0; it < 200000; ++it) {
        rng ^= rng >> 12; rng ^= rng << 25; rng ^= rng >> 27;
        size_t len = 2 + static_cast<size_t>(rng % 126);
        for (size_t i = 0; i < len; ++i) {
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            buf[i] = static_cast<uint8_t>(rng >> 56);
        }
        LLVMFuzzerTestOneInput(buf, len);
    }
    printf("PASS: T-34 libFuzzer multi-parser harness (200.000 entradas, 5 parsers) ok\n");
    return 0;
}
#endif
