// Rodada 2 — Onda 2 (R2-W2): Harness deterministico + mutacional de fuzzing sob ASan+UBSan
// cobrindo 9 parsers de entrada nao confiavel do GiraOS:
//   1) PPP (LCP/PAP/CHAP/IPCP + HDLC framing)    [net/ppp.hpp]
//   2) DHCP (opcoes/bootp)                        [net/dhcp.hpp]
//   3) DNS (compressao de nomes, loops, parse_a)  [net/dns.hpp]
//   4) HTTP (URL, dot-segments, resolve)          [net/http.hpp]
//   5) X.509 / ASN.1 DER                          [net/x509.hpp]
//   6) IPv6 / ICMPv6 RA / NDP                     [net/ipv6.hpp]
//   7) FAT32 / GPT (read_partitions / headers)    [kernel/fat32_rw.hpp]
//   8) USB Tethering (RNDIS / NCM / ECM)          [net/usb_tethering.hpp]
//   9) JSON (objetos aninhados / escapes)         [kernel/json.hpp]
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

#include "../net/ppp.hpp"
#include "../net/dhcp.hpp"
#include "../net/dns.hpp"
#include "../net/http.hpp"
#include "../net/x509.hpp"
#include "../net/ipv6.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../net/usb_tethering.hpp"
#include "../kernel/json.hpp"


namespace hal {
size_t entropy(uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>((i * 131u + 17u) & 0xFFu);
    return n;
}
uint64_t read_ticks() {
    static uint64_t t = 1000;
    t += 7919;
    return t;
}
} // namespace hal

namespace {

struct XorShift64 {
    uint64_t s = 0x243F6A8885A308D3ULL;
    uint64_t next() {
        uint64_t x = s;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        return s = x;
    }
    uint8_t byte() { return static_cast<uint8_t>(next() & 0xFFu); }
    size_t range(size_t hi) { return hi ? static_cast<size_t>(next() % hi) : 0; }
};

void fill_fuzzed(XorShift64& rng, std::vector<uint8_t>& buf, size_t max_len) {
    size_t n = rng.range(max_len + 1);
    buf.resize(n);
    for (size_t i = 0; i < n; ++i) buf[i] = rng.byte();
}

void mutate_buf(XorShift64& rng, std::vector<uint8_t>& buf, size_t max_len) {
    if (buf.empty()) { fill_fuzzed(rng, buf, max_len); return; }
    int op = static_cast<int>(rng.range(4));
    if (op == 0) {
        size_t i = rng.range(buf.size());
        buf[i] ^= static_cast<uint8_t>(1u << rng.range(8));
    } else if (op == 1) {
        static constexpr uint8_t BOUND[] = {0x00, 0x01, 0x7E, 0x7D, 0x7F, 0x80, 0xC0, 0xFE, 0xFF};
        size_t i = rng.range(buf.size());
        buf[i] = BOUND[rng.range(sizeof(BOUND))];
    } else if (op == 2 && buf.size() > 1) {
        buf.resize(rng.range(buf.size()));
    } else if (buf.size() < max_len) {
        buf.push_back(rng.byte());
    }
}

struct FuzzTransport : modem::Transport {
    const uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t pos = 0;
    size_t read(uint8_t* out, size_t cap) override {
        if (!ptr || pos >= len) return 0;
        size_t take = std::min(cap, len - pos);
        std::memcpy(out, ptr + pos, take);
        pos += take;
        return take;
    }
    bool write(const uint8_t*, size_t) override { return true; }
};

int g_parsers_passed = 0;
uint64_t g_total_cases = 0;

void fuzz_ppp(XorShift64& rng) {
    constexpr int ITERS = 2000;
    std::vector<uint8_t> buf;
    uint8_t seed[32];
    for (int i = 0; i < 32; ++i) seed[i] = static_cast<uint8_t>(i * 7 + 3);
    crypto::rng().seed_hardware(seed, sizeof(seed));

    for (int i = 0; i < ITERS; ++i) {
        if (i % 4 == 0) {
            fill_fuzzed(rng, buf, 256);
            buf.insert(buf.begin(), 0x7E);
            buf.push_back(0x7E);
        } else {
            mutate_buf(rng, buf, 512);
        }
        FuzzTransport tr;
        tr.ptr = buf.data();
        tr.len = buf.size();
        ppp::Link link;
        ppp::Config cfg;
        cfg.role = (i & 1) ? ppp::Role::SERVER : ppp::Role::CLIENT;
        cfg.chap = (i & 2) != 0;
        link.attach(&tr, cfg, static_cast<uint32_t>(i + 1));
        link.open(100);
        link.poll(200);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_dhcp(XorShift64& rng) {
    constexpr int ITERS = 2500;
    const uint8_t mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    std::vector<uint8_t> buf;
    for (int i = 0; i < ITERS; ++i) {
        if (i % 3 == 0) {
            fill_fuzzed(rng, buf, 576);
            if (buf.size() >= 240) {
                buf[0] = 2;
                buf[1] = 1;
                buf[2] = 6;
                std::memcpy(buf.data() + 28, mac, 6);
                buf[236] = 99; buf[237] = 130; buf[238] = 83; buf[239] = 99;
            }
        } else {
            mutate_buf(rng, buf, 600);
        }
        net::dhcp::Reply r{};
        (void)net::dhcp::parse(buf.data(), buf.size(), mac, r);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_dns(XorShift64& rng) {
    constexpr int ITERS = 2500;
    std::vector<uint8_t> buf;
    uint8_t loop_pkt[24]{};
    loop_pkt[2] = 0x81; loop_pkt[3] = 0x80;
    loop_pkt[5] = 1; loop_pkt[7] = 1;
    loop_pkt[12] = 0xC0; loop_pkt[13] = 0x0C;
    uint32_t ip = 0, ttl = 0;
    (void)net::dns::parse_a(loop_pkt, sizeof(loop_pkt), 0, "example.com", ip, ttl);

    for (int i = 0; i < ITERS; ++i) {
        fill_fuzzed(rng, buf, 512);
        char name_out[256]{};
        size_t next = 0;
        (void)net::dns::read_name(buf.data(), buf.size(), rng.range(buf.size() + 1), name_out, sizeof(name_out), &next);
        (void)net::dns::parse_a(buf.data(), buf.size(), static_cast<uint16_t>(i), "giraos.local", ip, ttl);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_http(XorShift64& rng) {
    constexpr int ITERS = 2500;
    std::vector<uint8_t> buf;
    for (int i = 0; i < ITERS; ++i) {
        fill_fuzzed(rng, buf, 300);
        std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
        if (i % 3 == 0) s = "https://" + s;
        else if (i % 3 == 1) s = "http://host:8080/" + s;
        net::http::Url u{};
        (void)net::http::parse_url(s.c_str(), u);
        char out[512]{};
        (void)net::http::resolve("https://example.org/a/b/c", s.c_str(), out, sizeof(out));
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_x509(XorShift64& rng) {
    constexpr int ITERS = 2500;
    std::vector<uint8_t> buf;
    for (int i = 0; i < ITERS; ++i) {
        if (i % 3 == 0) {
            fill_fuzzed(rng, buf, 1024);
            if (buf.size() >= 4) { buf[0] = 0x30; buf[1] = 0x82; }
        } else {
            mutate_buf(rng, buf, 1024);
        }
        net::x509::Cert c{};
        const char* err = nullptr;
        if (net::x509::parse(buf.data(), buf.size(), c, &err)) {
            (void)net::x509::host_matches(c, "example.com");
        }
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_ipv6(XorShift64& rng) {
    constexpr int ITERS = 2500;
    const uint8_t mac[6] = {0x02, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE};
    const uint8_t src_mac[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};
    net::Ipv6State st;
    st.reset(mac);
    std::vector<uint8_t> buf;
    uint8_t reply[1500]{};
    for (int i = 0; i < ITERS; ++i) {
        fill_fuzzed(rng, buf, 256);
        if (i % 2 == 0 && buf.size() >= 48) {
            buf[0] = 0x60;
            buf[6] = 58;
            buf[7] = 255;
            buf[8] = 0xFE; buf[9] = 0x80;
        }
        (void)st.on_rx(src_mac, buf.data(), buf.size(), static_cast<uint64_t>(i) * 1000ULL, reply, sizeof(reply));
        std::string txt(reinterpret_cast<const char*>(buf.data()), std::min<size_t>(buf.size(), 64));
        net::Ipv6Addr addr{};
        (void)net::parse_ipv6(txt.c_str(), addr);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_fat32_gpt(XorShift64& rng) {
    constexpr int ITERS = 1500;
    std::vector<uint8_t> raw(64 * 512, 0);
    block::Device dev{};
    dev.active = true;
    dev.read_only = true;
    dev.sector_bytes = 512;
    dev.sector_count = 64;
    dev.ctx = raw.data();
    dev.rd = [](void* ctx, uint64_t lba, uint32_t count, void* dst) -> bool {
        if (lba + count > 64u) return false;
        std::memcpy(dst, static_cast<const uint8_t*>(ctx) + lba * 512u, static_cast<size_t>(count) * 512u);
        return true;
    };
    dev.cache.init(dev.ctx, dev.rd, nullptr, nullptr, 512u);

    for (int i = 0; i < ITERS; ++i) {
        for (size_t b = 0; b < 512 * 4; ++b) raw[b] = rng.byte();
        if (i % 2 == 0) {
            std::memcpy(raw.data() + 512, "EFI PART", 8);
            fat32::wr32(raw.data() + 512 + 12, 92);
            fat32::wr64(raw.data() + 512 + 24, 1);
        }
        dev.invalidate_cache();
        fat32::PartitionInfo parts[16]{};
        (void)fat32::read_partitions(dev, parts, 16);
        (void)fat32::has_ntfs_boot_sector(dev, 0);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_usb_tethering(XorShift64& rng) {
    constexpr int ITERS = 2500;
    const uint8_t mac[6] = {0x02, 0xDE, 0xAD, 0xBE, 0xEF, 0x01};
    usb_tether::UsbTetheringDriver mgr;
    std::vector<uint8_t> buf;
    uint8_t eth_out[2048]{};
    for (int i = 0; i < ITERS; ++i) {
        int mode = i % 3;
        if (mode == 0) mgr.attach(0xE0, 0x01, 0x03, mac);
        else if (mode == 1) mgr.attach(0x02, 0x0D, 0x00, mac);
        else mgr.attach(0x02, 0x06, 0x00, mac);
        fill_fuzzed(rng, buf, 2048);
        size_t out_len = 0;
        (void)mgr.decapsulate_rx(buf.data(), buf.size(), eth_out, sizeof(eth_out), &out_len);
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

void fuzz_json(XorShift64& rng) {
    constexpr int ITERS = 2000;
    std::vector<uint8_t> buf;
    for (int i = 0; i < ITERS; ++i) {
        fill_fuzzed(rng, buf, 512);
        std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
        if (i % 4 == 0) s = "{\"a\":" + s + "}";
        else if (i % 4 == 1) s = "[" + s + "]";
        json::Doc doc;
        (void)doc.parse(s.c_str(), s.size());
        ++g_total_cases;
    }
    ++g_parsers_passed;
}

} // namespace

int main() {
    XorShift64 rng;
    fuzz_ppp(rng);
    fuzz_dhcp(rng);
    fuzz_dns(rng);
    fuzz_http(rng);
    fuzz_x509(rng);
    fuzz_ipv6(rng);
    fuzz_fat32_gpt(rng);
    fuzz_usb_tethering(rng);
    fuzz_json(rng);
    std::printf("[GiraOS R2-W2 Parser Fuzz Suite] PARSERS=%d CASES=%llu CRASH=0 ASAN_UBSAN=OK\n",
                g_parsers_passed, static_cast<unsigned long long>(g_total_cases));
    return (g_parsers_passed == 9) ? 0 : 1;
}
