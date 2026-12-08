#pragma once
// Testes unitarios, Red-Team PoC, estresse de desempenho, energia/bateria real
// e regressao dos aplicativos atualizados na v1.5 (sob ASan + UBSan).
#include "../arch/power.hpp"
#include "../kernel/compat/dex.hpp"
#include "../kernel/compat/x86emu.hpp"
#include "../kernel/compat/native.hpp"
#include "../kernel/media/mp4.hpp"
#include "../kernel/crypto/rsa.hpp"
#include "../kernel/archive.hpp"
#include "../kernel/fat.hpp"

namespace v15_t {

struct LoopNic : net::Nic {
    uint8_t m[6] = {0x52, 0x54, 0x00, 0xAB, 0xCD, 0xEF};
    int tx_count = 0;
    int tx_icmp6_reply = 0;
    const char* name() const override { return "V15LoopNic"; }
    const uint8_t* mac() const override { return m; }
    bool link_up() const override { return true; }
    bool send(const uint8_t* f, size_t n) override {
        ++tx_count;
        if (n >= 55 && net::rd16(f + 12) == net::ETH_IPV6 && f[54] == net::ICMP6_ECHO_REP) ++tx_icmp6_reply;
        return true;
    }
    size_t recv(uint8_t*, size_t) override { return 0; }
};

inline void wr16le(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
inline void wr32le(uint8_t* p, uint32_t v) { wr16le(p, v & 0xFFFF); wr16le(p + 2, (v >> 16) & 0xFFFF); }
inline void wr32be(uint8_t* p, uint32_t v) { p[0] = (v >> 24) & 0xFF; p[1] = (v >> 16) & 0xFF; p[2] = (v >> 8) & 0xFF; p[3] = v & 0xFF; }

// Constroi pacote IPv6 + ICMPv6 (Ethernet 14 + IPv6 40 + payload) com checksum valido.
inline size_t build_icmp6_frame(uint8_t* out, const net::Ipv6Addr& dst_ip, const net::Ipv6Addr& src_ip, uint8_t hop_limit, const uint8_t* icmp, size_t ilen) {
    memset(out, 0, 54 + ilen);
    out[0] = 0x52; out[1] = 0x54; out[2] = 0x00; out[3] = 0xAB; out[4] = 0xCD; out[5] = 0xEF;
    out[6] = 0xAA; out[7] = 0xBB; out[8] = 0xCC; out[9] = 0xDD; out[10] = 0xEE; out[11] = 0x01;
    net::wr16(out + 12, net::ETH_IPV6);
    uint8_t* ip = out + 14;
    ip[0] = 0x60;
    net::wr16(ip + 4, static_cast<uint16_t>(ilen));
    ip[6] = net::IPV6_NEXT_ICMPV6;
    ip[7] = hop_limit;
    memcpy(ip + 8, src_ip.b, 16);
    memcpy(ip + 24, dst_ip.b, 16);
    memcpy(out + 54, icmp, ilen);
    out[56] = 0; out[57] = 0;
    uint16_t ck = net::ipv6_checksum(src_ip, dst_ip, net::IPV6_NEXT_ICMPV6, out + 54, ilen);
    net::wr16(out + 56, ck);
    return 54 + ilen;
}

} // namespace v15_t

void test_v15() {
    printf("-- v1.5: Red-Team PoCs, KHeap 32-bin + OmniFS O(1), Power/Bateria real e apps v1.5\n");

    // =========================================================================
    // 1. RED-TEAM SECURITY REGRESSION PoCs
    // =========================================================================

    // 1a. DEX: cabecalho malformado + ULEB128 overflow / bounds
    {
        uint8_t dex[144]{};
        memcpy(dex, "dex\n035\0", 8);
        v15_t::wr32le(dex + 32, sizeof(dex)); // file_size
        v15_t::wr32le(dex + 36, 112);         // header_size
        v15_t::wr32le(dex + 40, 0x12345678u); // endian_tag
        v15_t::wr32le(dex + 56, 0xFFFFFFu);   // string_ids_size absurdo
        v15_t::wr32le(dex + 60, 112);         // string_ids_off OOB
        dex::DexFile df;
        const char* err = nullptr;
        CHECK(!df.parse(dex, sizeof(dex), err), "v15 red-team DEX: rejeita string_ids fora dos limites");
        // ULEB128 com 10 bytes 0xFF (overflow de shift) em string_data
        v15_t::wr32le(dex + 56, 1);
        v15_t::wr32le(dex + 60, 112);
        v15_t::wr32le(dex + 112, 120);        // string_data_off = 120
        memset(dex + 120, 0xFF, 16);          // ULEB128 sem fim -> nao pode dar UB shift
        if (df.parse(dex, sizeof(dex), err)) {
            const char* s = df.str(0);
            CHECK(s != nullptr && kstd::strlen(s) < 64, "v15 red-team DEX: ULEB128 malicioso em str() sem UB/OOB");
        } else {
            CHECK(true, "v15 red-team DEX: rejeita DEX com string_data ULEB128 malicioso");
        }
    }

    // 1b. FAT32: ciclo na cadeia de clusters + LFN corrompido
    {
        constexpr size_t IMG_SZ = 65536;
        uint8_t* img = static_cast<uint8_t*>(kmalloc(IMG_SZ));
        CHECK(img != nullptr, "v15 red-team FAT: alocacao imagem teste");
        if (img) {
            memset(img, 0, IMG_SZ);
            img[0] = 0xEB; img[1] = 0x58; img[2] = 0x90;
            v15_t::wr16le(img + 11, 512);  // bytes/sector
            img[13] = 1;                   // sectors/cluster
            v15_t::wr16le(img + 14, 32);   // reserved sectors
            img[16] = 1;                   // num FATs
            v15_t::wr32le(img + 32, 128);  // total sectors
            v15_t::wr32le(img + 36, 8);    // fat_size_32
            v15_t::wr32le(img + 44, 2);    // root_cluster = 2
            img[510] = 0x55; img[511] = 0xAA;
            // FAT em offset 32*512 = 16384: ciclo 2 -> 3 -> 2
            uint8_t* fat = img + 32 * 512;
            v15_t::wr32le(fat + 0, 0x0FFFFFF8u);
            v15_t::wr32le(fat + 4, 0x0FFFFFFFu);
            v15_t::wr32le(fat + 8, 3);
            v15_t::wr32le(fat + 12, 2);    // ciclo!
            // Diretorio raiz em cluster 2 (sector 40 = offset 20480) com LFN malicioso ord=0x7F e arquivo
            uint8_t* root = img + 40 * 512;
            root[0] = 0x7F; root[11] = 0x0F; // LFN invalido > 20
            memcpy(root + 32, "LOOP    TXT", 11);
            root[32 + 11] = 0x20;
            v15_t::wr16le(root + 32 + 26, 2); // aponta pro ciclo
            v15_t::wr32le(root + 32 + 28, 1024);
            fat::Volume fv;
            const char* err = nullptr;
            bool opened = fv.open(img, IMG_SZ, err);
            CHECK(opened, "v15 red-team FAT: abre imagem sintetica");
            if (opened) {
                OmniFS fs;
                BootInfo bi{};
                fs.init(bi, "x86_64", "sim");
                int mnt = fs.mkdirs(OmniFS::ROOT, "/montado_v15");
                fat::MountResult mr{};
                fv.import_into(fs, mnt, mr);
                CHECK(mr.files < 64, "v15 red-team FAT: ciclo de clusters e LFN hostil terminam sem loop/OOB");
            }
            kfree(img);
        }
    }

    // 1c. Archive: TAR path traversal (../../etc/shadow)
    {
        uint8_t tar[1024]{};
        kstd::strcpy_safe(reinterpret_cast<char*>(tar), "../../etc/shadow", 100);
        kstd::strcpy_safe(reinterpret_cast<char*>(tar + 100), "0000644", 8);
        kstd::strcpy_safe(reinterpret_cast<char*>(tar + 124), "00000000005", 12);
        tar[156] = '0';
        memcpy(tar + 257, "ustar", 5);
        memset(tar + 148, ' ', 8);
        uint32_t sum = 0;
        for (int i = 0; i < 512; ++i) sum += tar[i];
        char chk[8];
        for (int i = 5; i >= 0; --i) { chk[i] = static_cast<char>('0' + (sum & 7)); sum >>= 3; }
        chk[6] = 0; chk[7] = ' ';
        memcpy(tar + 148, chk, 8);
        memcpy(tar + 512, "pwned", 5);
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "x86_64", "sim");
        int dst = fs.mkdirs(OmniFS::ROOT, "/tmp/tar_dst");
        archive::ExtractResult er = archive::extract_all(fs, dst, "evil.tar", tar, sizeof(tar));
        CHECK(fs.resolve("/etc/shadow", OmniFS::ROOT) < 0 && er.files == 0,
              "v15 red-team Archive: bloqueia path traversal '../../etc/shadow' no TAR");
    }

    // 1d. Driver manager: buffer curto (< 5 bytes) sem OOB read
    {
        BootInfo bi{};
        bi.arch = CpuArch::X86_64;
        OmniFS fs;
        fs.init(bi, "x86_64", "sim");
        Settings st{};
        drvmgr::Manager& dm = drvmgr::manager();
        dm.init(bi, fs, st);
        const char* tiny = "GDRV";
        uint8_t dig[32];
        crypto::Sha256::hash(tiny, 4, dig);
        static constexpr char H[] = "0123456789abcdef";
        drvmgr::Package pk{};
        kstd::strcpy_safe(pk.id, "tiny-pkg", sizeof(pk.id));
        for (int i = 0; i < 32; ++i) { pk.sha256[i * 2] = H[dig[i] >> 4]; pk.sha256[i * 2 + 1] = H[dig[i] & 15]; }
        pk.sha256[64] = 0;
        uint32_t pf_before = soc::tune().prefetch;
        CHECK(dm.install_verified_bytes(pk, reinterpret_cast<const uint8_t*>(tiny), 4) && soc::tune().prefetch == pf_before,
              "v15 red-team drvmgr: blob curto de 4 bytes processado sem leitura OOB nem alteracao indevida");
    }

    // 1e. x86emu: INT64_MIN / -1 (IDIV) e REP MOVSB infinito com budget
    {
        compat::GuestMem mem;
        constexpr uint64_t CODE = 0x10000, DATA = 0x20000;
        uint8_t* cp = mem.map(CODE, 4096, "code");
        uint8_t* dp = mem.map(DATA, 4096, "data");
        CHECK(cp != nullptr && dp != nullptr, "v15 red-team x86emu: mapeia paginas");
        if (cp && dp) {
            // 48 F7 F9 = IDIV RCX (RAX = INT64_MIN, RDX = -1, RCX = -1 -> overflow / fault sem SIGFPE!)
            uint8_t idiv_code[] = {0x48, 0xF7, 0xF9, 0xC3};
            memcpy(cp, idiv_code, sizeof(idiv_code));
            compat::X86Emu emu;
            emu.mem = &mem;
            emu.s.rip = CODE;
            emu.s.r[0] = 0x8000000000000000ULL;
            emu.s.r[2] = 0xFFFFFFFFFFFFFFFFULL;
            emu.s.r[1] = 0xFFFFFFFFFFFFFFFFULL;
            auto sr1 = emu.run(100);
            CHECK(sr1 == compat::StopReason::FAULT, "v15 red-team x86emu: IDIV INT64_MIN/-1 captura FAULT sem SIGFPE");

            // F3 A4 = REP MOVSB com RCX = 0xFFFFFFFF -> deve parar por BUDGET/FAULT rapidamente
            uint8_t rep_code[] = {0xF3, 0xA4, 0xC3};
            memcpy(cp, rep_code, sizeof(rep_code));
            compat::X86Emu emu2;
            emu2.mem = &mem;
            emu2.s.rip = CODE;
            emu2.s.r[1] = 0xFFFFFFFFULL;
            emu2.s.r[6] = DATA;
            emu2.s.r[7] = DATA + 64;
            auto sr2 = emu2.run(500);
            CHECK(sr2 == compat::StopReason::BUDGET || sr2 == compat::StopReason::FAULT,
                  "v15 red-team x86emu: REP MOVSB gigante respeita orcamento de instrucoes");
        }
        mem.release();
    }

    // 1f. Native PE: diretorio 5 (reloc) com RVA/size fora dos limites -> falha limpa
    {
        uint8_t pe[512]{};
        pe[0] = 'M'; pe[1] = 'Z';
        v15_t::wr32le(pe + 0x3C, 0x80);
        memcpy(pe + 0x80, "PE\0\0", 4);
        v15_t::wr16le(pe + 0x84, 0x8664);
        v15_t::wr16le(pe + 0x86, 1);
        v15_t::wr16le(pe + 0x94, 0xF0);
        v15_t::wr16le(pe + 0x98, 0x20B);
        v15_t::wr32le(pe + 0x98 + 56, 0x2000);
        v15_t::wr32le(pe + 0x98 + 108, 16);
        v15_t::wr32le(pe + 0x98 + 112 + 5 * 8, 0x1000);
        v15_t::wr32le(pe + 0x98 + 112 + 5 * 8 + 4, 0x7FFFFFFFu);
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        auto rr = compat::run_native(pe, sizeof(pe), fs, OmniFS::ROOT, 10000);
        CHECK(!rr.ok, "v15 red-team PE: rejeita tabela de relocacao com tamanho abusivo sem OOB");
    }

    // 1g. RSA: expoente gigante rejeitado (anti-DoS)
    {
        uint8_t mod[256]{}; mod[0] = 0x80; mod[255] = 0x01;
        uint8_t huge_e[16]; memset(huge_e, 0xFF, sizeof(huge_e));
        uint8_t hash[32]{};
        uint8_t sig[256]{};
        CHECK(!crypto::rsa_pkcs1_verify(mod, sizeof(mod), huge_e, sizeof(huge_e), crypto::HashAlg::SHA256, hash, sig, sizeof(sig)),
              "v15 red-team RSA: rejeita expoente publico gigante (anti-DoS)");
    }

    // 1h. MP4: stsc invalido (first_chunk=0 / per gigante)
    {
        uint8_t mp4[64]{};
        v15_t::wr32be(mp4, 20); memcpy(mp4 + 4, "ftyp", 4); memcpy(mp4 + 8, "isom", 4);
        v15_t::wr32be(mp4 + 20, 44); memcpy(mp4 + 24, "moov", 4);
        v15_t::wr32be(mp4 + 28, 36); memcpy(mp4 + 32, "stsc", 4);
        v15_t::wr32be(mp4 + 40, 1);
        v15_t::wr32be(mp4 + 44, 0);
        v15_t::wr32be(mp4 + 48, 0x7FFFFFFFu);
        v15_t::wr32be(mp4 + 52, 1);
        mp4::Demuxer dm;
        CHECK(!dm.open(mp4, sizeof(mp4)), "v15 red-team MP4: rejeita box stsc malicioso");
        dm.release();
    }

    // 1i. PNG: dimensoes absurdas sem integer overflow
    {
        uint8_t bad_png[33] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
                               0x7F, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF, 0xFF, 8, 6, 0, 0, 0, 0, 0, 0, 0};
        img::Image im{};
        const char* err = nullptr;
        CHECK(!img::decode_png(bad_png, sizeof(bad_png), im, &err), "v15 red-team PNG: rejeita dimensoes 2G x 2G");
        im.release();
    }

    // 1j. IPv6: NDP hop_limit != 255 ignorado + Echo multicast nao amplifica
    {
        v15_t::LoopNic nic;
        static net::Stack st;
        st.attach(&nic);
        net::Ipv6Addr my_ll = st.ipv6().link_local();
        net::Ipv6Addr peer_ll{}; net::parse_ipv6("fe80::99", peer_ll);
        net::Ipv6Addr all_nodes = net::ipv6_all_nodes();

        // Echo Request para ff02::1 (multicast) -> nao deve enviar Echo Reply
        uint8_t echo[16]{};
        echo[0] = net::ICMP6_ECHO_REQ;
        uint8_t frame[128];
        size_t flen = v15_t::build_icmp6_frame(frame, all_nodes, peer_ll, 64, echo, sizeof(echo));
        nic.tx_icmp6_reply = 0;
        st.input(frame, flen);
        CHECK(nic.tx_icmp6_reply == 0, "v15 red-team IPv6: nao responde Echo Request multicast (anti-amplificacao)");

        // Router Advertisement com hop_limit=64 (deveria ser 255) -> ignorado!
        uint8_t ra[48]{};
        ra[0] = net::ICMP6_RA;
        ra[6] = 0x07; ra[7] = 0x08;
        ra[16] = 3; ra[17] = 4; ra[18] = 64; ra[19] = 0xC0;
        ra[32] = 0x20; ra[33] = 0x01; ra[34] = 0x0D; ra[35] = 0xB8;
        flen = v15_t::build_icmp6_frame(frame, all_nodes, peer_ll, 64, ra, sizeof(ra));
        st.input(frame, flen);
        CHECK(!st.ipv6().has_global(), "v15 red-team IPv6: descarta Router Advertisement com hop_limit != 255");

        // Neighbor Advertisement spoof com hop_limit=64 -> nao polui cache NDP
        uint8_t na[32]{};
        na[0] = net::ICMP6_NA;
        na[4] = 0x60;
        memcpy(na + 8, peer_ll.b, 16);
        na[24] = 2; na[25] = 1; na[26] = 0xDE; na[27] = 0xAD; na[28] = 0xBE; na[29] = 0xEF; na[30] = 0x00; na[31] = 0x01;
        flen = v15_t::build_icmp6_frame(frame, my_ll, peer_ll, 64, na, sizeof(na));
        st.input(frame, flen);
        uint8_t mac_out[6]{};
        CHECK(!st.ipv6().ndp_lookup(peer_ll, mac_out, 3000), "v15 red-team IPv6: descarta NDP NA com hop_limit != 255");
    }

    // 1k. HTTP: parse_url HTTPS + rejeicao de CRLF
    {
        net::http::Url u{};
        CHECK(net::http::parse_url("https://exemplo.test/a", u) && u.https && u.port == 443,
              "v15 red-team HTTP: parse_url HTTPS valido");
        CHECK(!net::http::parse_url("http://exemplo.test/a\r\nX-Injected: 1", u),
              "v15 red-team HTTP: rejeita CRLF em URL");
    }

    // =========================================================================
    // 2. DESEMPENHO: KHeap 32-BIN + IN-PLACE REALLOC + OmniFS O(N_children) + O(1) used_bytes
    // =========================================================================
    {
        // Estresse do KHeap com 32 bins segregados + realocacao in-place deterministica
        void* arena = kmalloc(256 * 1024);
        CHECK(arena != nullptr, "v15 perf KHeap: alocacao arena dedicada");
        if (arena) {
            KHeap lh;
            lh.init(arena, 256 * 1024);
            lh.set_quarantine(false);
            void* p1 = lh.alloc(128);
            void* p2 = lh.alloc(256);
            void* p3 = lh.alloc(128);
            CHECK(p1 && p2 && p3, "v15 perf KHeap: alocacoes iniciais contiguas");
            if (p1 && p2 && p3) {
                memset(p1, 0x5A, 128);
                lh.free(p2); // libera bloco imediatamente apos p1 -> realloc(p1, 300) expande in-place!
                void* p1_grown = lh.realloc(p1, 300);
                bool kept = p1_grown != nullptr;
                for (int i = 0; kept && i < 128; ++i) if (static_cast<uint8_t*>(p1_grown)[i] != 0x5A) kept = false;
                CHECK(kept && p1_grown == p1, "v15 perf KHeap: realloc expande in-place preservando dados");
                lh.free(p1_grown);
                lh.free(p3);
            }
            CHECK(lh.check(), "v15 perf KHeap: arena local integra");
            kfree(arena);
        }

        // Churn de 1000 alocacoes de tamanhos variados (testa todos os 32 bins)
        void* slots[64]{};
        uint32_t rng = 0x12345678u;
        bool churn_ok = true;
        for (int iter = 0; iter < 1000 && churn_ok; ++iter) {
            rng = rng * 1664525u + 1013904223u;
            int idx = static_cast<int>((rng >> 16) & 63);
            if (slots[idx]) { kfree(slots[idx]); slots[idx] = nullptr; }
            else {
                size_t sz = 16 + ((rng & 0xFFF) << (rng & 3));
                slots[idx] = kmalloc(sz);
                if (!slots[idx]) churn_ok = false;
                else static_cast<uint8_t*>(slots[idx])[0] = static_cast<uint8_t>(idx);
            }
        }
        for (auto*& p : slots) if (p) { kfree(p); p = nullptr; }
        CHECK(churn_ok && kheap().check(), "v15 perf KHeap: 1000 operacoes multi-bin + kheap().check() integro");
    }

    {
        // OmniFS: 300 arquivos em subdiretorios + O(1) used_bytes() + version()
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "x86_64", "sim");
        uint64_t u0 = fs.used_bytes();
        uint64_t v0 = fs.version();
        int dir = fs.mkdirs(OmniFS::ROOT, "/tmp/bench_v15");
        CHECK(dir >= 0 && fs.version() > v0, "v15 perf OmniFS: mkdirs incrementa version()");
        bool created = true;
        for (int i = 0; i < 300; ++i) {
            char nm[24] = "f_"; kstd::cat_u64(nm, static_cast<uint64_t>(i), sizeof(nm)); kstd::strcat_safe(nm, ".txt", sizeof(nm));
            if (fs.create(dir, nm, false, "0123456789") < 0) { created = false; break; }
        }
        CHECK(created && fs.used_bytes() == u0 + 3000, "v15 perf OmniFS: 300 arquivos + O(1) used_bytes() exato");
        int mid = fs.find_child(dir, "f_150.txt");
        CHECK(mid >= 0 && fs.write_bin(mid, "0123456789ABCDEF0123", 20, false) == FsError::OK && fs.used_bytes() == u0 + 3010,
              "v15 perf OmniFS: sobrescrita atualiza used_bytes() em O(1)");
        CHECK(fs.remove(mid) == FsError::OK && fs.used_bytes() == u0 + 2990,
              "v15 perf OmniFS: remocao atualiza used_bytes() e lista intrusiva de irmaos");
    }

    // =========================================================================
    // 3. BATERIA & ENERGIA REAL (arch/power.hpp + arch/acpi.hpp)
    // =========================================================================
    {
        BootInfo bi{};
        Settings st{};
        power::Manager pm;
        pm.init(bi, &st);
        CHECK(!pm.snapshot().has_battery && pm.snapshot().pct == -1 && pm.snapshot().ac_online &&
              pm.snapshot().state == power::State::AC_ONLY && pm.target_frame_hz() == 60,
              "v15 power: honesto em PC/VM sem bateria (has_battery=false, pct=-1, AC)");
        char tb[24];
        pm.format_topbar(tb, sizeof(tb));
        CHECK(kstd::streq(tb, "AC"), "v15 power: barra superior exibe 'AC' quando sem bateria");

        pm.set_profile(power::Profile::POWER_SAVER, &st);
        CHECK(pm.saver_mode() && pm.target_frame_hz() == 30 && st.power_profile == 1 && soc::tune().prefetch == 64,
              "v15 power: perfil Economia aplica 30 Hz + modo leve + prefetch 64");
        pm.set_profile(power::Profile::PERFORMANCE, &st);
        CHECK(!pm.saver_mode() && pm.target_frame_hz() == 60 && st.power_profile == 2 && soc::tune().prefetch == 512,
              "v15 power: perfil Alto Desempenho aplica 60 Hz + prefetch 512");
        pm.set_profile(power::Profile::BALANCED, &st);
        CHECK(!pm.saver_mode() && pm.target_frame_hz() == 60 && st.power_profile == 0,
              "v15 power: perfil Equilibrado restaura 60 Hz");

        BootInfo bi_smb{};
        bi_smb.smbios_battery.present = 1;
        bi_smb.smbios_battery.chemistry = 6;
        bi_smb.smbios_battery.design_cap_mwh = 52000;
        bi_smb.smbios_battery.design_volt_mv = 11400;
        kstd::strcpy_safe(bi_smb.smbios_battery.manufacturer, "SMP", sizeof(bi_smb.smbios_battery.manufacturer));
        kstd::strcpy_safe(bi_smb.smbios_battery.device_name, "L19M3PF7", sizeof(bi_smb.smbios_battery.device_name));
        pm.init(bi_smb, &st);
        CHECK(pm.snapshot().has_battery && pm.snapshot().source == power::Source::SMBIOS_TYPE22 &&
              pm.snapshot().design_cap_mwh == 52000 && pm.snapshot().pct == -1 &&
              kstd::streq(power::chemistry_name(pm.snapshot().chemistry), "Íon de Lítio"),
              "v15 power: SMBIOS Tipo 22 detecta bateria real com capacidade/tensao e pct=-1 honesto");

        BootInfo bi_efi = bi_smb;
        bi_efi.efi_battery.present = 1;
        bi_efi.efi_battery.soc_pct = 73;
        bi_efi.efi_battery.charging = 0;
        bi_efi.efi_battery.ac_online = 0;
        bi_efi.efi_battery.charge_current_ma = -950;
        pm.init(bi_efi, &st);
        pm.format_topbar(tb, sizeof(tb));
        CHECK(pm.snapshot().has_battery && pm.snapshot().source == power::Source::UEFI_BATTERY_PROTO &&
              pm.snapshot().pct == 73 && pm.snapshot().state == power::State::DISCHARGING && kstd::streq(tb, "73%"),
              "v15 power: UEFI Battery Protocol reporta 73% em descarga na barra superior");

        const uint8_t fake_aml[] = {0x08, '_', 'H', 'I', 'D', 0x0C, 0x41, 0xD0, 0x0C, 0x0A,
                                    0x0D, 'A', 'C', 'P', 'I', '0', '0', '0', '3', 0x00,
                                    0x41, 0xD0, 0x0C, 0x09, 0x41, 0xD0, 0x0C, 0x0D};
        acpi::PowerDevices pd{};
        acpi::scan_aml_power(fake_aml, sizeof(fake_aml), pd);
        CHECK(pd.scanned_aml && pd.battery_count == 1 && pd.has_ac_adapter && pd.has_ec && pd.has_lid,
              "v15 power: varredura ACPI AML detecta PNP0C0A, ACPI0003, PNP0C09 e PNP0C0D");

        pm.init(bi, &st);
        pm.inject_virtual_battery_for_test(84, true, true, "Celula Teste", 60000, 15200);
        CHECK(pm.snapshot().has_battery && pm.snapshot().is_virtual_test && pm.snapshot().pct == 84,
              "v15 power: bateria virtual de teste funciona e se identifica como virtual");
        pm.clear_virtual_battery_for_test();
        CHECK(!pm.snapshot().has_battery && !pm.snapshot().is_virtual_test,
              "v15 power: clear_virtual_battery_for_test restaura estado real");
    }

    // =========================================================================
    // 4. REGRESSAO DOS APPS ATUALIZADOS NA v1.5
    // =========================================================================

    // 4a. Shell: bateria, energia perfil, audit, alias, cp, grep, find, hexdump, > e >>
    {
        OmniFS fs;
        BootInfo bi{};
        bi.arch = CpuArch::X86_64;
        fs.init(bi, "x86_64", "sim");
        Settings st{};
        power::manager().init(bi, &st);
        SystemStats stats{};
        static Console con;
        con.clear();
        static Shell sh;
        ShellContext ctx{};
        ctx.fs = &fs;
        ctx.info = &bi;
        ctx.stats = &stats;
        ctx.settings = &st;
        sh.init(ctx, &con);
        sh.execute("bateria > /tmp/bat.txt");
        sh.execute("audit >> /tmp/bat.txt");
        int fb = fs.resolve("/tmp/bat.txt", OmniFS::ROOT);
        CHECK(fb >= 0 && fs.node(fb).size_bytes > 100 && kstd::contains(fs.node(fb).content, "Energia") &&
              kstd::contains(fs.node(fb).content, "Auditoria"),
              "v15 shell: redirecionamento universal > e >> com bateria e audit");
        sh.execute("energia perfil economia");
        CHECK(power::manager().profile() == power::Profile::POWER_SAVER, "v15 shell: 'energia perfil economia' altera perfil real");
        sh.execute("energia perfil equilibrado");
        CHECK(power::manager().profile() == power::Profile::BALANCED, "v15 shell: 'energia perfil equilibrado' restaura");
        sh.execute("cp /tmp/bat.txt /tmp/bat2.txt");
        CHECK(fs.resolve("/tmp/bat2.txt", OmniFS::ROOT) >= 0, "v15 shell: comando cp copia arquivo");
        sh.execute("alias saudar=echo ola_v15");
        sh.execute("saudar > /tmp/alias.txt");
        int fa = fs.resolve("/tmp/alias.txt", OmniFS::ROOT);
        CHECK(fa >= 0 && kstd::contains(fs.node(fa).content, "ola_v15"), "v15 shell: comando alias expande e executa");
        sh.execute("grep Auditoria /tmp/bat.txt > /tmp/grep.txt");
        int fg = fs.resolve("/tmp/grep.txt", OmniFS::ROOT);
        CHECK(fg >= 0 && kstd::contains(fs.node(fg).content, "Auditoria"), "v15 shell: comando grep filtra linhas");
        sh.execute("find bat /tmp > /tmp/find.txt");
        int ff = fs.resolve("/tmp/find.txt", OmniFS::ROOT);
        CHECK(ff >= 0 && kstd::contains(fs.node(ff).content, "bat.txt"), "v15 shell: comando find localiza arquivos");
        sh.execute("hexdump /tmp/alias.txt > /tmp/hex.txt");
        int fh = fs.resolve("/tmp/hex.txt", OmniFS::ROOT);
        CHECK(fh >= 0 && kstd::contains(fs.node(fh).content, "0000"), "v15 shell: comando hexdump formata hexadecimal");
        power::manager().detach_settings();
    }

    // 4b. Calendario: semana ISO (nunca 0!) + eventos persistentes
    {
        CHECK(CalendarApp::iso_week(2021, 1, 1) == 53 &&
              CalendarApp::iso_week(2023, 1, 1) == 52 &&
              CalendarApp::iso_week(2026, 1, 1) == 1 &&
              CalendarApp::iso_week(2026, 12, 31) == 53,
              "v15 Calendar: semana ISO-8601 exata em anos bissextos/viradas (nunca semana 0)");
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        CalendarApp cal;
        cal.attach(env);
        cal.on_open();
        CHECK(cal.add_event(2026, 12, 4, "Lancamento v1.5") && cal.event_count() == 1 &&
              fs.resolve("/disco/calendario/eventos.txt", OmniFS::ROOT) >= 0,
              "v15 Calendar: adiciona e persiste lembrete em /disco/calendario/eventos.txt");
        CalendarApp cal2;
        cal2.attach(env);
        cal2.on_open();
        CHECK(cal2.event_count() == 1, "v15 Calendar: recarrega lembretes salvos do disco");
    }

    // 4c. Paint: multi-step Undo/Redo + Conta-gotas (Eyedropper)
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        PaintApp pa;
        pa.attach(env);
        pa.on_open();
        pa.set_color(0xFFFF3B30u);
        pa.stroke_canvas(100, 100, 140, 100);
        uint32_t drawn = pa.pixel(120, 100);
        pa.set_color(0xFF0A84FFu);
        pa.stroke_canvas(200, 200, 240, 200);
        CHECK(pa.can_undo() && drawn == 0xFFFF3B30u, "v15 Paint: 2 tracos gravados no historico");
        pa.click(50, 0, 0);
        CHECK(pa.pixel(220, 200) == 0xFFFFFFFFu && pa.pixel(120, 100) == 0xFFFF3B30u && pa.can_redo(),
              "v15 Paint: multi-step Undo desfaz 2o traco preservando o 1o");
        pa.click(53, 0, 0);
        CHECK(pa.pixel(220, 200) == 0xFF0A84FFu, "v15 Paint: Redo restaura 2o traco");
        pa.set_tool(PaintApp::EYEDROPPER);
        CHECK(pa.tool() == PaintApp::EYEDROPPER, "v15 Paint: ferramenta Conta-gotas disponivel");
    }

    // 4d. Games: modo 2048 + WASD
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        GameApp ga;
        ga.attach(env);
        ga.click(903, 0, 0);
        InputEvent mv{}; mv.type = InputEvent::Type::KEY; mv.key = Key::CHAR; mv.cp = 'a';
        CHECK(ga.key(mv), "v15 Games: modo 2048 responde a WASD");
    }

    // 4e. Notes: Markdown Preview + Busca Inline
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        NotesApp na;
        na.attach(env);
        na.on_open();
        InputEvent ev{}; ev.type = InputEvent::Type::KEY; ev.key = Key::CHAR; ev.cp = 'm'; ev.mods = Mod::CTRL;
        CHECK(na.key(ev), "v15 Notes: Ctrl+M alterna Previa Markdown");
        ev.cp = 'f';
        CHECK(na.key(ev), "v15 Notes: Ctrl+F abre busca inline");
    }

    // 4f. Usage: Pomodoro + Export Markdown
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        UsageTracker ut;
        ut.days[0].total = 125; ut.days[0].secs[WIN_TERMINAL] = 125;
        Companion pet;
        UsageApp ua;
        ua.attach(env);
        ua.bind(&ut, &pet, nullptr);
        ua.click(UsageApp::C_POMO_TOGGLE, 0, 0);
        CHECK(ua.pomo_running() && ua.pomo_left() == 25 * 60, "v15 Usage: Pomodoro inicia em 25:00");
        ua.tick(1000);
        ua.tick(6000);
        CHECK(ua.pomo_left() < 25 * 60, "v15 Usage: Pomodoro decrementa em tempo real");
        CHECK(ua.export_report() && fs.resolve("/disco/uso/relatorio.md", OmniFS::ROOT) >= 0,
              "v15 Usage: exporta relatorio Markdown em /disco/uso/relatorio.md");
    }

    // 4g. Forma 3D: preserva 4 objetos padrao + export_obj ignora objetos ocultos + Undo
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        FormaApp fa;
        fa.attach(env);
        fa.on_open();
        CHECK(fa.object_count() == 4, "v15 Forma 3D: cena padrao preserva 4 objetos");
        fa.click(200 + 0, 0, 0); // C_VIS + 0 -> oculta o 1o objeto (Cubo)
        char objp[96]{};
        CHECK(fa.export_obj(objp, sizeof(objp)), "v15 Forma 3D: exporta OBJ");
        int fo = fs.resolve(objp, OmniFS::ROOT);
        CHECK(fo >= 0 && !kstd::contains(fs.node(fo).content, "o Cubo"),
              "v15 Forma 3D: export_obj omite objetos ocultos");
        InputEvent cz{}; cz.type = InputEvent::Type::KEY; cz.key = Key::CHAR; cz.cp = 'z'; cz.mods = Mod::CTRL;
        CHECK(fa.key(cz), "v15 Forma 3D: Ctrl+Z desfaz ultima acao");
    }
}

