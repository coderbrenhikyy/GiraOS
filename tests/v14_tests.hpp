#pragma once
// Testes unitarios e de seguranca da v1.4 (sob ASan + UBSan):
//   * Codificador GIF89a (LZW variavel, corte mediano, NETSCAPE2.0) + ida e volta;
//   * Limite maximo de arquivo de 48 MiB (OmniFS + HTTP);
//   * Perfil com GIF animado (avanco de quadros, mascara circular, persistencia);
//   * Pilha IPv6 / ICMPv6 / NDP / SLAAC + 5000 quadros hostis mutados;
//   * Driver Intel e1000/e1000e (MMIO simulado, TX/RX, descritores hostis);
//   * Deteccao de hardware, categorias (Desktop/Notebook/Tablet/Celular/TV/Hibrido),
//     catalogo .gdrv, verificacao criptografica SHA-256 e rejeicao de pacote adulterado.
#include "../arch/e1000.hpp"
#include "../arch/hw_detect.hpp"
#include "../kernel/driver_mgr.hpp"

namespace v14_t {

struct FakeE1000Pci : pci::ConfigAccess {
    uint64_t mmio = 0;
    uint16_t cmd = 0;
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        if (b != 0 || d != 4 || f != 0) return 0xFFFFFFFFu;
        if (o == 0x00) return (0x100Eu << 16) | 0x8086u; // Intel 82540EM
        if (o == 0x04) return cmd;
        if (o == 0x08) return 0x02000000u; // Ethernet
        if (o == 0x10) return static_cast<uint32_t>(mmio & ~0xFu) | 0x4u; // 64-bit BAR0
        if (o == 0x14) return static_cast<uint32_t>(mmio >> 32);
        return 0;
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        if (b == 0 && d == 4 && f == 0 && o == 0x04) cmd = static_cast<uint16_t>(v);
    }
};

struct NullNic : net::Nic {
    uint8_t m[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    uint8_t last_tx[1514]{};
    size_t  last_tx_len = 0;
    int     tx_count = 0;
    bool    saw_ipv6_rs = false;
    const char* name() const override { return "TestNic"; }
    const uint8_t* mac() const override { return m; }
    bool link_up() const override { return true; }
    bool send(const uint8_t* f, size_t n) override {
        if (n <= sizeof(last_tx)) { memcpy(last_tx, f, n); last_tx_len = n; }
        if (n >= 55 && net::rd16(f + 12) == net::ETH_IPV6 && f[54] == net::ICMP6_RS) saw_ipv6_rs = true;
        ++tx_count;
        return true;
    }
    size_t recv(uint8_t*, size_t) override { return 0; }
};

} // namespace v14_t

void test_v14() {
    printf("-- v1.4: GIF89a encoder, perfil GIF, limite 48 MiB, IPv6/NDP/SLAAC, e1000, hardware e drivers .gdrv\n");

    // 1. Codificador GIF89a animado (tamanhos impares para testar fronteiras de largura LZW)
    {
        constexpr int W = 49, H = 47;
        uint32_t* fr = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * W * H));
        CHECK(fr != nullptr, "v14: alocacao de quadro para GIF encoder");
        if (fr) {
            img::GifEncoder enc;
            CHECK(enc.begin(W, H, 0), "v14: GifEncoder::begin");
            static constexpr uint32_t COLS[4] = {0xFFE82020u, 0xFF20D830u, 0xFF2050F0u, 0xFFF0D020u};
            bool added = true;
            for (int f = 0; f < 4; ++f) {
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        uint32_t c = COLS[f];
                        int r = kstd::clamp_i32(static_cast<int>((c >> 16) & 255) + (x - W / 2), 0, 255);
                        int g = kstd::clamp_i32(static_cast<int>((c >> 8) & 255) + (y - H / 2), 0, 255);
                        int b = static_cast<int>(c & 255);
                        fr[y * W + x] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
                    }
                added = added && enc.add_frame(fr, 90);
            }
            kbuf gif;
            CHECK(added && enc.finish(gif) && gif.size > 100 && memcmp(gif.data, "GIF89a", 6) == 0,
                  "v14: GifEncoder gera GIF89a animado valido");
            // Decodifica de volta com o GifPlayer real do sistema
            img::GifPlayer* gp = static_cast<img::GifPlayer*>(kmalloc(sizeof(img::GifPlayer)));
            if (gp) {
                new (gp) img::GifPlayer();
                const char* err = nullptr;
                bool ok = gp->open(reinterpret_cast<const uint8_t*>(gif.data), gif.size, &err, true);
                CHECK(ok && gp->width() == W && gp->height() == H && gp->frame_count() == 4 && gp->loops() == 0 && gp->delay_ms() == 90,
                      "v14: GifPlayer reabre GIF89a gerado com 4 quadros, loop infinito e atraso 90 ms");
                uint32_t c0 = ok ? gp->pixels()[(H / 2) * W + (W / 2)] : 0;
                bool n1 = ok && gp->next(&err);
                uint32_t c1 = n1 ? gp->pixels()[(H / 2) * W + (W / 2)] : 0;
                CHECK(((c0 >> 16) & 255) > 180 && ((c1 >> 8) & 255) > 170,
                      "v14: cores dos quadros do GIF gerado preservadas na ida e volta");
                gp->release();
                kfree(gp);
            }
            // Perfil com GIF animado: tick avanca quadros e salva/recarrega /disco/usuario/foto.gif
            {
                OmniFS fs;
                BootInfo bi{};
                fs.init(bi, "x86_64", "sim");
                UserProfile& up = user_profile();
                up.clear_photo();
                CHECK(up.set_gif(reinterpret_cast<const uint8_t*>(gif.data), gif.size) && up.is_animated() && up.frame_count() == 4,
                      "v14: UserProfile aceita GIF animado");
                const uint32_t* m0 = up.circle(84);
                uint32_t p0 = m0 ? m0[42 * 84 + 42] : 0;
                CHECK(up.tick(100) == false && up.tick(200) == true && up.current_frame() == 1,
                      "v14: UserProfile::tick avanca quadro do GIF animado no tempo certo");
                const uint32_t* m1 = up.circle(84);
                uint32_t p1 = m1 ? m1[42 * 84 + 42] : 0;
                CHECK(p0 != p1 && ((p0 >> 16) & 255) > 170 && ((p1 >> 8) & 255) > 160,
                      "v14: avatar circular animado muda de quadro (tela de bloqueio/Iniciar)");
                CHECK(up.save(fs, &bi) && fs.resolve("/disco/usuario/foto.gif", OmniFS::ROOT) >= 0,
                      "v14: perfil GIF animado gravado em /disco/usuario/foto.gif");
                up.clear_photo();
                CHECK(!up.has_photo() && up.load(fs) && up.is_animated() && up.frame_count() == 4,
                      "v14: perfil GIF animado recarregado no boot a partir de foto.gif");
                up.clear_photo();
            }
            gif.release();
            kfree(fr);
        }
    }

    // 2. Limite maximo de arquivo de 48 MiB (OmniFS + HTTP)
    {
        CHECK(OmniFS::MAX_FILE_BYTES == (48ULL << 20) && net::http::Client::MAX_BODY == (48u << 20),
              "v14: limite maximo de arquivo configurado para 48 MiB no OmniFS e HTTP");
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "x86_64", "sim");
        int tmp = fs.resolve("/tmp", OmniFS::ROOT);
        constexpr size_t SZ48 = 48u << 20;
        uint8_t* big = static_cast<uint8_t*>(kmalloc(SZ48));
        CHECK(big != nullptr, "v14: alocacao de 48 MiB para teste de limite");
        if (big) {
            big[0] = 0x5A; big[SZ48 / 2] = 0xA5; big[SZ48 - 1] = 0x3C;
            int id = fs.create_bin(tmp, "max48.bin", false, big, SZ48);
            CHECK(id >= 0 && fs.node(id).size_bytes == SZ48 &&
                  static_cast<uint8_t>(fs.node(id).content[0]) == 0x5A &&
                  static_cast<uint8_t>(fs.node(id).content[SZ48 - 1]) == 0x3C,
                  "v14: OmniFS grava e le arquivo de exatamente 48 MiB");
            uint8_t extra = 1;
            CHECK(fs.write_bin(id, &extra, 1, true) == FsError::TOO_LARGE,
                  "v14: OmniFS recusa ultrapassar 48 MiB com FsError::TOO_LARGE");
            CHECK(fs.remove(id) == FsError::OK, "v14: remocao limpa do arquivo de 48 MiB");
            kfree(big);
        }
    }

    // 3. IPv6 / ICMPv6 / NDP / SLAAC + fuzzing
    {
        net::Ipv6Addr a{};
        char buf[64];
        CHECK(net::parse_ipv6("2001:db8::8a2e:370:7334", a), "v14 ipv6: parse comprimido");
        net::format_ipv6(a, buf, sizeof(buf));
        CHECK(kstd::streq(buf, "2001:db8::8a2e:370:7334"), "v14 ipv6: formatacao RFC 5952");
        CHECK(net::parse_ipv6("[fe80::1]", a) && a.b[0] == 0xFE && a.b[1] == 0x80 && a.b[15] == 1, "v14 ipv6: colchetes");
        CHECK(!net::parse_ipv6("1::2::3", a) && !net::parse_ipv6("gggg::1", a) && !net::parse_ipv6("1:2:3", a),
              "v14 ipv6: rejeita literais invalidos");

        v14_t::NullNic nic;
        static net::Stack st;
        st.attach(&nic);
        st.poll(100000);
        CHECK(nic.saw_ipv6_rs, "v14 ipv6: envia Router Solicitation ao subir enlace");

        // Injeta Router Advertisement (SLAAC /64)
        uint8_t ra[14 + 40 + 16 + 32]{};
        uint8_t rmac[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, 0x02};
        memcpy(ra, nic.m, 6);
        memcpy(ra + 6, rmac, 6);
        net::wr16(ra + 12, net::ETH_IPV6);
        ra[14] = 0x60;
        net::wr16(ra + 18, 16 + 32);
        ra[20] = net::IPV6_NEXT_ICMPV6;
        ra[21] = 255;
        net::Ipv6Addr rsrc{}, rdst = net::ipv6_all_nodes();
        net::parse_ipv6("fe80::1", rsrc);
        memcpy(ra + 22, rsrc.b, 16);
        memcpy(ra + 38, rdst.b, 16);
        uint8_t* ic = ra + 54;
        ic[0] = net::ICMP6_RA;
        ic[16] = 3; ic[17] = 4; ic[18] = 64; ic[19] = 0xC0; // Prefix Info /64, L+A
        net::wr32(ic + 20, 86400u);                         // Valid Lifetime = 24h (RFC 4862)
        net::wr32(ic + 24, 14400u);                         // Preferred Lifetime = 4h
        net::Ipv6Addr pfx{};
        net::parse_ipv6("2001:db8:cafe:1::", pfx);
        memcpy(ic + 32, pfx.b, 16);
        net::wr16(ic + 2, net::ipv6_checksum(rsrc, rdst, net::IPV6_NEXT_ICMPV6, ic, 48));
        st.input(ra, sizeof(ra));
        CHECK(st.ipv6().has_global() && memcmp(st.ipv6().global().b, pfx.b, 8) == 0,
              "v14 ipv6: SLAAC configura endereco global /64 a partir de Router Advertisement");

        // Injeta ICMPv6 Echo Request -> verifica Echo Reply
        uint8_t er[14 + 40 + 16]{};
        memcpy(er, nic.m, 6); memcpy(er + 6, rmac, 6); net::wr16(er + 12, net::ETH_IPV6);
        er[14] = 0x60; net::wr16(er + 18, 16); er[20] = net::IPV6_NEXT_ICMPV6; er[21] = 64;
        memcpy(er + 22, rsrc.b, 16); memcpy(er + 38, st.ipv6().link_local().b, 16);
        er[54] = net::ICMP6_ECHO_REQ; net::wr16(er + 58, 0x1234); net::wr16(er + 60, 7);
        net::wr16(er + 56, net::ipv6_checksum(rsrc, st.ipv6().link_local(), net::IPV6_NEXT_ICMPV6, er + 54, 16));
        int txb = nic.tx_count;
        st.input(er, sizeof(er));
        CHECK(nic.tx_count == txb + 1 && nic.last_tx[54] == net::ICMP6_ECHO_REP && net::rd16(nic.last_tx + 60) == 7,
              "v14 ipv6: responde ICMPv6 Echo Request com Echo Reply valido");

        // Fuzzing de 5000 quadros IPv6 mutados sob ASan + UBSan
        uint32_t rng = 0xC0FFEE14u;
        uint8_t mut[120];
        for (int it = 0; it < 5000; ++it) {
            memcpy(mut, ra, sizeof(ra));
            for (int k = 0; k < 6; ++k) {
                rng = rng * 1664525u + 1013904223u;
                mut[14 + (rng % (sizeof(ra) - 14))] ^= static_cast<uint8_t>(rng >> 16);
            }
            st.input(mut, 14 + (rng % (sizeof(ra) - 13)));
        }
        CHECK(true, "v14 ipv6: 5000 quadros IPv6/ICMPv6/NDP mutados sem erro de memoria");
    }

    // 4. Driver Intel e1000/e1000e (MMIO simulado + descritores RX/TX + entrada hostil)
    {
        CHECK(e1000::Driver::is_supported_id(0x8086, 0x100E) && e1000::Driver::is_supported_id(0x8086, 0x10D3) &&
              !e1000::Driver::is_supported_id(0x10EC, 0x8168), "v14 e1000: tabela de IDs Intel");
        uint8_t* mmio = static_cast<uint8_t*>(kmalloc(0x8000));
        void* rings_raw = kmalloc(sizeof(e1000::Rings) + 128);
        e1000::Rings* rings = rings_raw ? reinterpret_cast<e1000::Rings*>((reinterpret_cast<uintptr_t>(rings_raw) + 127u) & ~static_cast<uintptr_t>(127u)) : nullptr;
        if (mmio && rings) {
            memset(mmio, 0, 0x8000);
            new (rings) e1000::Rings();
            // Simula STATUS.LU=1 e MAC em RAL0/RAH0
            *reinterpret_cast<uint32_t*>(mmio + e1000::REG_STATUS) = 0x02u;
            *reinterpret_cast<uint32_t*>(mmio + e1000::REG_RAL0) = 0x12005452u;
            *reinterpret_cast<uint32_t*>(mmio + e1000::REG_RAH0) = 0x80005634u;
            v14_t::FakeE1000Pci fpci;
            fpci.mmio = reinterpret_cast<uintptr_t>(mmio);
            e1000::Driver drv;
            CHECK(drv.attach(fpci, *rings) && drv.link_up() && drv.mac()[0] == 0x52 && drv.mac()[5] == 0x56,
                  "v14 e1000: attach PCI, leitura de MAC e enlace ativo");
            uint8_t frame[60]{};
            frame[0] = 0xFF; frame[12] = 0x08; frame[13] = 0x06;
            CHECK(drv.send(frame, sizeof(frame)) && drv.stats().tx == 1, "v14 e1000: transmissao de quadro no anel TX");
            // Injeta 1 quadro valido e 1 quadro hostil (tamanho > FRAME_MAX) no anel RX
            memcpy(rings->rxbuf[0], frame, sizeof(frame));
            rings->rx[0].length = sizeof(frame); rings->rx[0].status = 0x03; // DD | EOP
            rings->rx[1].length = 4096; rings->rx[1].status = 0x03;          // hostil
            uint8_t out[1514];
            CHECK(drv.recv(out, sizeof(out)) == sizeof(frame) && drv.recv(out, sizeof(out)) == 0 && drv.stats().bad == 1,
                  "v14 e1000: recepcao valida e descarte de descritor RX hostil");
        }
        if (mmio) kfree(mmio);
        if (rings_raw) kfree(rings_raw);
    }

    // 5. Deteccao de hardware, categorias de dispositivo e gerenciador de drivers .gdrv com SHA-256
    {
        CHECK(devc::classify(1920, 1080, false, 2) == devc::Kind::NOTEBOOK, "v14 devc: notebook pelo SMBIOS/ACPI");
        CHECK(devc::classify(1920, 1080, false, 5) == devc::Kind::TV && devc::tv_mode(devc::Kind::TV), "v14 devc: TV 10-foot");
        CHECK(devc::classify(1280, 800, true, 6) == devc::Kind::HYBRID && devc::touch_targets(devc::Kind::HYBRID), "v14 devc: hibrido com toque");

        BootInfo bi{};
        bi.arch = CpuArch::X86_64;
        bi.fb.width = 1920; bi.fb.height = 1080; bi.fb.base_addr = 0x80000000ULL;
        bi.total_ram_bytes = 2048ULL << 20;
        bi.smbios_chassis = 10; // Notebook
        kstd::strcpy_safe(bi.cpu_vendor, "Intel Core", sizeof(bi.cpu_vendor));
        OmniFS fs;
        fs.init(bi, "x86_64", "sim");
        Settings st{};
        drvmgr::Manager& dm = drvmgr::manager();
        dm.init(bi, fs, st);
        CHECK(hw::inventory().form_factor() == hw::FormFactor::NOTEBOOK && hw::inventory().count() >= 3,
              "v14 hw: detecta categoria Notebook (SMBIOS chassi 10) e inventario real");

        // Manifesto com 1 pacote compativel, 1 incompativel, 1 tentativa de path traversal e 1 sem SHA-256
        const char* payload = "GDRV1\nprefetch=384\nrep_min=64\nprofile=Notebook Ultra\n";
        uint8_t dig[32];
        crypto::Sha256::hash(payload, kstd::strlen(payload), dig);
        char hex[65];
        static constexpr char H[] = "0123456789abcdef";
        for (int i = 0; i < 32; ++i) { hex[i * 2] = H[dig[i] >> 4]; hex[i * 2 + 1] = H[dig[i] & 15]; }
        hex[64] = 0;

        char man[768];
        kstd::strcpy_safe(man, "pkg|x64-opt|arch:x86_64|x86_64|Perfil x64 Turbo|1.4|http://local/x64.gdrv|", sizeof(man));
        kstd::strcat_safe(man, hex, sizeof(man));
        kstd::strcat_safe(man, "|prefetch=384\n", sizeof(man));
        kstd::strcat_safe(man, "pkg|fake-hw|pci:9999:9999|x86_64|Hardware Ausente|1.0|http://local/no.gdrv|", sizeof(man));
        kstd::strcat_safe(man, hex, sizeof(man));
        kstd::strcat_safe(man, "|\n", sizeof(man));
        kstd::strcat_safe(man, "pkg|../../EFI/evil|arch:x86_64|x86_64|Traversal|1.0|http://local/ev.gdrv|", sizeof(man));
        kstd::strcat_safe(man, hex, sizeof(man));
        kstd::strcat_safe(man, "|\n", sizeof(man));
        kstd::strcat_safe(man, "pkg|no-hash|arch:x86_64|x86_64|Sem Hash|1.0|http://local/nh.gdrv||\n", sizeof(man));

        CHECK(dm.parse_manifest(man, kstd::strlen(man)) == 2 && dm.matched_count() == 1,
              "v14 drvmgr: rejeita path traversal e sem SHA-256, e filtra hardware presente");

        // Rejeita pacote adulterado (1 bit trocado)
        char bad_payload[128];
        kstd::strcpy_safe(bad_payload, payload, sizeof(bad_payload));
        bad_payload[10] ^= 1;
        drvmgr::Package pk = dm.pkg(0);
        CHECK(!dm.install_verified_bytes(pk, reinterpret_cast<const uint8_t*>(bad_payload), kstd::strlen(bad_payload)) &&
              pk.state == drvmgr::PkgState::FAILED,
              "v14 drvmgr: rejeita pacote .gdrv adulterado (SHA-256 invalido)");

        // Rejeita pacote com ID inseguro ou sem hash diretamente
        drvmgr::Package bad_pk = dm.pkg(0);
        kstd::strcpy_safe(bad_pk.id, "../escape", sizeof(bad_pk.id));
        CHECK(!dm.install_verified_bytes(bad_pk, reinterpret_cast<const uint8_t*>(payload), kstd::strlen(payload)),
              "v14 drvmgr: bloqueia path traversal em install_verified_bytes");
        bad_pk = dm.pkg(0);
        bad_pk.sha256[0] = 0;
        CHECK(!dm.install_verified_bytes(bad_pk, reinterpret_cast<const uint8_t*>(payload), kstd::strlen(payload)),
              "v14 drvmgr: bloqueia instalacao sem SHA-256");

        // Instala pacote integro -> salva em /disco/drivers/x64-opt.gdrv e aplica prefetch=384
        pk = dm.pkg(0);
        CHECK(dm.install_verified_bytes(pk, reinterpret_cast<const uint8_t*>(payload), kstd::strlen(payload)) &&
              pk.state == drvmgr::PkgState::INSTALLED &&
              fs.resolve("/disco/drivers/x64-opt.gdrv", OmniFS::ROOT) >= 0 &&
              soc::tune().prefetch == 384 && soc::tune().rep_min == 64,
              "v14 drvmgr: verifica SHA-256, instala em /disco/drivers e aplica otimizacao no kernel");
    }
}

