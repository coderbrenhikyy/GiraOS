// Rodada 3 — Bloco B (R3-B2): Alvo libFuzzer pronto para CI/maquina com clang++
// Compilar fora do sandbox:
//   clang++ -std=c++20 -O2 -g -fsanitize=fuzzer,address,undefined -I. -DFUZZ_TARGET=0 tests/fuzz_libfuzzer_r3.cpp -o build/fuzz/fuzz_ppp
// STATUS NO SANDBOX: PENDENTE (sem clang++ no sandbox).
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <string>

#include "../net/dhcp.hpp"
#include "../net/dns.hpp"
#include "../net/http.hpp"
#include "../net/x509.hpp"
#include "../net/ipv6.hpp"
#include "../net/usb_tethering.hpp"
#include "../kernel/json.hpp"
#include "../kernel/elf_validate.hpp"

#ifndef FUZZ_TARGET
#define FUZZ_TARGET 0
#endif

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const uint8_t mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
#if FUZZ_TARGET == 0
    net::dhcp::Reply r{};
    (void)net::dhcp::parse(data, size, mac, r);
#elif FUZZ_TARGET == 1
    uint32_t ip = 0, ttl = 0;
    (void)net::dns::parse_a(data, size, 1, "giraos.local", ip, ttl);
#elif FUZZ_TARGET == 2
    std::string s(reinterpret_cast<const char*>(data), size);
    net::http::Url u{};
    (void)net::http::parse_url(s.c_str(), u);
#elif FUZZ_TARGET == 3
    net::x509::Cert c{};
    const char* err = nullptr;
    (void)net::x509::parse(data, size, c, &err);
#elif FUZZ_TARGET == 4
    net::Ipv6State st;
    st.reset(mac);
    uint8_t reply[1500]{};
    (void)st.on_rx(mac, data, size, 1000, reply, sizeof(reply));
#elif FUZZ_TARGET == 5
    usb_tether::UsbTetheringDriver ut;
    ut.attach(0xE0, 0x01, 0x03, mac);
    uint8_t eth[2048]{};
    size_t olen = 0;
    (void)ut.decapsulate_rx(data, size, eth, sizeof(eth), &olen);
#elif FUZZ_TARGET == 6
    json::Doc doc;
    (void)doc.parse(reinterpret_cast<const char*>(data), size);
#elif FUZZ_TARGET == 7
    elf_val::Summary sum{};
    (void)elf_val::validate_elf64(data, size, sum);
#endif
    return 0;
}
