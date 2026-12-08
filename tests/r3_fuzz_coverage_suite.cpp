// Rodada 3 — Bloco B (R3-B2): Fuzzing parametrizavel com corpus de sementes, multi-seed,
// cobertura real via gcov (--coverage) e 13 parsers (9 anteriores + WPA2 EAPOL, BT BNEP, WAL, ELF64).
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <fstream>

#include "../net/ppp.hpp"
#include "../net/dhcp.hpp"
#include "../net/dns.hpp"
#include "../net/http.hpp"
#include "../net/x509.hpp"
#include "../net/ipv6.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../net/usb_tethering.hpp"
#include "../kernel/json.hpp"
#include "../net/wpa2.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "../kernel/persist_journal.hpp"
#include "../kernel/elf_validate.hpp"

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
    uint64_t s;
    explicit XorShift64(uint64_t seed) : s(seed ? seed : 0x243F6A8885A308D3ULL) {}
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

std::vector<std::vector<uint8_t>> load_corpus(const std::string& dir) {
    std::vector<std::vector<uint8_t>> out;
    if (dir.empty() || !std::filesystem::exists(dir)) return out;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (!entry.is_regular_file()) continue;
        std::ifstream ifs(entry.path(), std::ios::binary);
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        if (!data.empty()) out.push_back(std::move(data));
    }
    return out;
}

uint64_t g_total_cases = 0;

void run_all_parsers(XorShift64& rng, const std::vector<std::vector<uint8_t>>& corpus, int iters_per_parser) {
    const uint8_t mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    const uint8_t src_mac[6] = {0x02, 0x10, 0x20, 0x30, 0x40, 0x50};
    uint8_t seed32[32];
    for (int i = 0; i < 32; ++i) seed32[i] = static_cast<uint8_t>(i * 7 + 3);
    crypto::rng().seed_hardware(seed32, sizeof(seed32));

    auto pick_input = [&](std::vector<uint8_t>& buf, int i, size_t max_len) {
        if (!corpus.empty() && (i % 3 == 0)) {
            buf = corpus[static_cast<size_t>(i) % corpus.size()];
            if (i > static_cast<int>(corpus.size())) mutate_buf(rng, buf, max_len);
        } else if (i % 2 == 0) {
            fill_fuzzed(rng, buf, max_len);
        } else {
            mutate_buf(rng, buf, max_len);
        }
    };

    std::vector<uint8_t> buf;
    // 1) PPP
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 300);
        if (i % 4 == 0) { buf.insert(buf.begin(), 0x7E); buf.push_back(0x7E); }
        FuzzTransport tr; tr.ptr = buf.data(); tr.len = buf.size(); tr.pos = 0;
        ppp::Link link;
        ppp::Config cfg;
        cfg.role = (i & 1) ? ppp::Role::SERVER : ppp::Role::CLIENT;
        cfg.chap = (i & 2) != 0;
        link.attach(&tr, cfg, static_cast<uint32_t>(i + 1));
        link.open(100);
        link.poll(200);
        ++g_total_cases;
    }
    // 2) DHCP
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 576);
        net::dhcp::Reply r{};
        (void)net::dhcp::parse(buf.data(), buf.size(), mac, r);
        ++g_total_cases;
    }
    // 3) DNS
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 512);
        char name_out[256]{};
        size_t next = 0;
        uint32_t ip = 0, ttl = 0;
        (void)net::dns::read_name(buf.data(), buf.size(), rng.range(buf.size() + 1), name_out, sizeof(name_out), &next);
        (void)net::dns::parse_a(buf.data(), buf.size(), static_cast<uint16_t>(i), "giraos.local", ip, ttl);
        ++g_total_cases;
    }
    // 4) HTTP
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 300);
        std::string s(reinterpret_cast<const char*>(buf.data()), buf.size());
        net::http::Url u{};
        (void)net::http::parse_url(s.c_str(), u);
        char out[512]{};
        (void)net::http::resolve("https://example.org/a/b/c", s.c_str(), out, sizeof(out));
        ++g_total_cases;
    }
    // 5) X.509
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 1024);
        net::x509::Cert c{};
        const char* err = nullptr;
        if (net::x509::parse(buf.data(), buf.size(), c, &err)) (void)net::x509::host_matches(c, "example.com");
        ++g_total_cases;
    }
    // 6) IPv6 / NDP / RA
    net::Ipv6State st;
    st.reset(mac);
    uint8_t reply[1500]{};
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 256);
        (void)st.on_rx(src_mac, buf.data(), buf.size(), static_cast<uint64_t>(i) * 1000ULL, reply, sizeof(reply));
        std::string txt(reinterpret_cast<const char*>(buf.data()), std::min<size_t>(buf.size(), 64));
        net::Ipv6Addr addr{};
        (void)net::parse_ipv6(txt.c_str(), addr);
        ++g_total_cases;
    }
    // 7) FAT32 / GPT
    std::vector<uint8_t> raw(64 * 512, 0);
    block::Device dev{};
    dev.active = true; dev.read_only = true; dev.sector_bytes = 512; dev.sector_count = 64;
    dev.ctx = raw.data();
    dev.rd = [](void* ctx, uint64_t lba, uint32_t count, void* dst) -> bool {
        if (lba + count > 64u) return false;
        std::memcpy(dst, static_cast<const uint8_t*>(ctx) + lba * 512u, static_cast<size_t>(count) * 512u);
        return true;
    };
    dev.cache.init(dev.ctx, dev.rd, nullptr, nullptr, 512u);
    for (int i = 0; i < iters_per_parser / 2 + 1; ++i) {
        pick_input(buf, i, 1024);
        std::memset(raw.data(), 0, 2048);
        if (!buf.empty()) std::memcpy(raw.data() + 512, buf.data(), std::min<size_t>(buf.size(), 1024));
        dev.invalidate_cache();
        fat32::PartitionInfo parts[16]{};
        (void)fat32::read_partitions(dev, parts, 16);
        ++g_total_cases;
    }
    // 8) USB Tethering (RNDIS/NCM/ECM)
    usb_tether::UsbTetheringDriver ut;
    uint8_t eth_out[2048]{};
    for (int i = 0; i < iters_per_parser; ++i) {
        if (i % 3 == 0) ut.attach(0xE0, 0x01, 0x03, mac);
        else if (i % 3 == 1) ut.attach(0x02, 0x0D, 0x00, mac);
        else ut.attach(0x02, 0x06, 0x00, mac);
        pick_input(buf, i, 1600);
        size_t olen = 0;
        (void)ut.decapsulate_rx(buf.data(), buf.size(), eth_out, sizeof(eth_out), &olen);
        ++g_total_cases;
    }
    // 9) JSON
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 512);
        json::Doc doc;
        (void)doc.parse(reinterpret_cast<const char*>(buf.data()), buf.size());
        ++g_total_cases;
    }
    // 10) WPA2 EAPOL (net/wpa2.hpp)
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 256);
        wpa2::FourWayHandshake hs;
        uint8_t pmk[32]{1,2,3,4};
        hs.init(pmk, src_mac, mac, pmk);
        uint8_t out_frame[256]{};
        size_t out_n = 0;
        const uint8_t rsn[4] = {0x30, 0x02, 0x01, 0x00};
        (void)hs.process_msg1(buf.data(), buf.size(), rsn, sizeof(rsn), out_frame, sizeof(out_frame), out_n);
        (void)hs.process_msg3(buf.data(), buf.size(), out_frame, sizeof(out_frame), out_n);
        ++g_total_cases;
    }
    // 11) BT AR3012 BNEP/PAN (net/bt_ar3012_stack.hpp)
    bt_stack::Ar3012BluetoothStack bt;
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 1600);
        (void)bt.pan_send_ethernet_bnep(buf.data(), buf.size());
        ++g_total_cases;
    }
    // 12) WAL recover_from_disk (kernel/persist_journal.hpp)
    constexpr size_t WAL_SECS = (sizeof(persist::WalRecord) * persist::MAX_WAL_RECS + 511u) / 512u;
    std::vector<uint8_t> wal_disk(WAL_SECS * 2 * 512, 0);
    auto wal_rd = [](void* ctx, uint64_t lba, void* dst, size_t bytes) -> bool {
        auto* d = static_cast<std::vector<uint8_t>*>(ctx);
        if (lba * 512 + bytes > d->size()) return false;
        std::memcpy(dst, d->data() + lba * 512, bytes);
        return true;
    };
    for (int i = 0; i < std::min(iters_per_parser, 100); ++i) {
        pick_input(buf, i, 1024);
        if (!buf.empty()) std::memcpy(wal_disk.data(), buf.data(), std::min<size_t>(buf.size(), wal_disk.size()));
        persist::SilentPersistStore ps;
        ps.mount_rw(100000);
        ps.attach_disk_backend(&wal_disk, 0, nullptr, nullptr, wal_rd);
        (void)ps.recover_from_disk();
        ++g_total_cases;
    }
    // 13) ELF64 validator (kernel/elf_validate.hpp)
    for (int i = 0; i < iters_per_parser; ++i) {
        pick_input(buf, i, 1024);
        elf_val::Summary sum{};
        (void)elf_val::validate_elf64(buf.data(), buf.size(), sum);
        ++g_total_cases;
    }
}

} // namespace

int main(int argc, char** argv) {
    int num_seeds = 3;
    int iters = 300;
    std::string corpus_dir;
    for (int i = 1; i < argc; ++i) {
        if (std::strncmp(argv[i], "--seeds=", 8) == 0) num_seeds = std::atoi(argv[i] + 8);
        else if (std::strncmp(argv[i], "--iters=", 8) == 0) iters = std::atoi(argv[i] + 8);
        else if (std::strncmp(argv[i], "--corpus=", 9) == 0) corpus_dir = argv[i] + 9;
    }
    auto corpus = load_corpus(corpus_dir);
    for (int s = 0; s < num_seeds; ++s) {
        XorShift64 rng(0x9E3779B97F4A7C15ULL * static_cast<uint64_t>(s + 1));
        run_all_parsers(rng, corpus, iters);
    }
    std::printf("[GiraOS R3-B2 Fuzz+Coverage Suite] PARSERS=13 SEEDS=%d CORPUS=%zu CASES=%llu CRASH=0\n",
                num_seeds, corpus.size(), static_cast<unsigned long long>(g_total_cases));
    return 0;
}
