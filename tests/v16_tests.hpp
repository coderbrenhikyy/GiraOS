#pragma once
// Testes unitarios, seguranca, aceleracao criptografica (AES-NI/PCLMULQDQ/CT S-box)
// e regressao de todas as 17 correcoes da v1.6 (sob ASan + UBSan).
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/chacha.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/gif_enc.hpp"
#include "../kernel/archive.hpp"
#include "../kernel/fat.hpp"
#include "../kernel/driver_mgr.hpp"
#include "../include/efi.hpp"
#include "../ui/profile.hpp"

namespace v16_t {

inline void wr16le(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v & 0xFF); p[1] = static_cast<uint8_t>((v >> 8) & 0xFF); }
inline void wr32le(uint8_t* p, uint32_t v) { wr16le(p, static_cast<uint16_t>(v & 0xFFFF)); wr16le(p + 2, static_cast<uint16_t>((v >> 16) & 0xFFFF)); }

inline void build_tar_header(uint8_t* h, const char* name, size_t size, char typeflag) {
    memset(h, 0, 512);
    kstd::strcpy_safe(reinterpret_cast<char*>(h), name, 100);
    memcpy(h + 100, "0000644\0", 8);
    memcpy(h + 108, "0000000\0", 8);
    memcpy(h + 116, "0000000\0", 8);
    char oct[12];
    for (int i = 10; i >= 0; --i) { oct[i] = static_cast<char>('0' + (size & 7)); size >>= 3; }
    oct[11] = 0;
    memcpy(h + 124, oct, 12);
    memcpy(h + 136, "00000000000\0", 12);
    memset(h + 148, ' ', 8);
    h[156] = static_cast<uint8_t>(typeflag);
    memcpy(h + 257, "ustar\0", 6);
    memcpy(h + 263, "00", 2);
    uint32_t sum = 0;
    for (int i = 0; i < 512; ++i) sum += h[i];
    char ck[8];
    for (int i = 5; i >= 0; --i) { ck[i] = static_cast<char>('0' + (sum & 7)); sum >>= 3; }
    ck[6] = 0; ck[7] = ' ';
    memcpy(h + 148, ck, 8);
}

inline void sha256_hex(const void* data, size_t len, char out[65]) {
    uint8_t dig[32];
    crypto::Sha256::hash(data, len, dig);
    static constexpr char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) { out[i * 2] = H[dig[i] >> 4]; out[i * 2 + 1] = H[dig[i] & 15]; }
    out[64] = 0;
}

} // namespace v16_t

void test_v16() {
    cpu::detect(false);
    printf("-- v1.6: AES-NI/PCLMULQDQ/CT S-box, SHA/ChaCha20, FAT DAG, GIF rollback, Archive ./, Driver HTTPS e Apps\n");

    // 1. S-box FIPS 197 em tempo constante: todos os 256 bytes conferidos contra a tabela canonica
    {
        static constexpr uint8_t REF_SBOX[256] = {
            0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,
            0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,
            0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
            0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,
            0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,
            0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
            0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,
            0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,
            0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
            0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,
            0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,
            0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
            0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,
            0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,
            0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
            0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16
        };
        int bad = 0;
        for (int i = 0; i < 256; ++i) if (crypto::Aes::ct_sbox(static_cast<uint8_t>(i)) != REF_SBOX[i]) ++bad;
        CHECK(bad == 0, "v16 cripto: S-box algebrica GF(2^8) tempo constante identica a FIPS 197 (256/256)");
    }

    // 2. AES-128-GCM e AES-256-GCM: vetores NIST SP 800-38D + equivalencia bit a bit SW vs HW (AES-NI + PCLMULQDQ)
    {
        // NIST GCM Test Case 4 (AES-128, 60B PT, 20B AAD)
        static constexpr uint8_t K128[16] = {0xfe,0xff,0xe9,0x92,0x86,0x65,0x73,0x1c,0x6d,0x6a,0x8f,0x94,0x67,0x30,0x83,0x08};
        static constexpr uint8_t IV[12]   = {0xca,0xfe,0xba,0xbe,0xfa,0xce,0xdb,0xad,0xde,0xca,0xf8,0x88};
        static constexpr uint8_t AAD[20]  = {0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,0xfe,0xed,0xfa,0xce,0xde,0xad,0xbe,0xef,0xab,0xad,0xda,0xd2};
        static constexpr uint8_t PT[60]   = {
            0xd9,0x31,0x32,0x25,0xf8,0x84,0x06,0xe5,0xa5,0x59,0x09,0xc5,0xaf,0xf5,0x26,0x9a,
            0x86,0xa7,0xa9,0x53,0x15,0x34,0xf7,0xda,0x2e,0x4c,0x30,0x3d,0x8a,0x31,0x8a,0x72,
            0x1c,0x3c,0x0c,0x95,0x95,0x68,0x09,0x53,0x2f,0xcf,0x0e,0x24,0x49,0xa6,0xb5,0x25,
            0xb1,0x6a,0xed,0xf5,0xaa,0x0d,0xe6,0x57,0xba,0x63,0x7b,0x39
        };
        static constexpr uint8_t EXP_CT[60] = {
            0x42,0x83,0x1e,0xc2,0x21,0x77,0x74,0x24,0x4b,0x72,0x21,0xb7,0x84,0xd0,0xd4,0x9c,
            0xe3,0xaa,0x21,0x2f,0x2c,0x02,0xa4,0xe0,0x35,0xc1,0x7e,0x23,0x29,0xac,0xa1,0x2e,
            0x21,0xd5,0x14,0xb2,0x54,0x66,0x93,0x1c,0x7d,0x8f,0x6a,0x5a,0xac,0x84,0xaa,0x05,
            0x1b,0xa3,0x0b,0x39,0x6a,0x0a,0xac,0x97,0x3d,0x58,0xe0,0x91
        };
        static constexpr uint8_t EXP_TAG[16] = {0x5b,0xc9,0x4f,0xbc,0x32,0x21,0xa5,0xdb,0x94,0xfa,0xe9,0x5a,0xe7,0x12,0x1a,0x47};

        uint8_t ct_hw[76]{}, ct_sw[76]{}, dec[60]{};
        crypto::Aes::hw_accel_enabled() = true;
        bool ok_hw = crypto::AesGcm::seal(K128, 16, IV, AAD, 20, PT, 60, ct_hw);
        bool ok_open_hw = crypto::AesGcm::open(K128, 16, IV, AAD, 20, ct_hw, 76, dec);

        crypto::Aes::hw_accel_enabled() = false;
        bool ok_sw = crypto::AesGcm::seal(K128, 16, IV, AAD, 20, PT, 60, ct_sw);
        uint8_t dec_sw[60]{};
        bool ok_open_sw = crypto::AesGcm::open(K128, 16, IV, AAD, 20, ct_sw, 76, dec_sw);
        crypto::Aes::hw_accel_enabled() = true;

        CHECK(ok_hw && ok_open_hw && memcmp(ct_hw, EXP_CT, 60) == 0 && memcmp(ct_hw + 60, EXP_TAG, 16) == 0 && memcmp(dec, PT, 60) == 0,
              "v16 cripto: AES-128-GCM (HW AES-NI+PCLMULQDQ quando disponivel) identico ao vetor NIST SP 800-38D");
        CHECK(ok_sw && ok_open_sw && memcmp(ct_sw, EXP_CT, 60) == 0 && memcmp(ct_sw + 60, EXP_TAG, 16) == 0 && memcmp(dec_sw, PT, 60) == 0,
              "v16 cripto: AES-128-GCM software (S-box GF(2^8) CT + Shoup 4-bit CT) identico ao vetor NIST");

        // AES-256-GCM 4096 bytes + adulteracao de tag rejeitada
        uint8_t k256[32], iv2[12], big[4096], out_hw[4112], out_sw[4112], back[4096];
        for (size_t i = 0; i < 32; ++i) k256[i] = static_cast<uint8_t>(i * 7 + 3);
        for (size_t i = 0; i < 12; ++i) iv2[i] = static_cast<uint8_t>(0xA0 + i);
        for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>(i * 131 + 17);
        crypto::Aes::hw_accel_enabled() = true;
        crypto::AesGcm::seal(k256, 32, iv2, AAD, 20, big, sizeof(big), out_hw);
        crypto::Aes::hw_accel_enabled() = false;
        crypto::AesGcm::seal(k256, 32, iv2, AAD, 20, big, sizeof(big), out_sw);
        crypto::Aes::hw_accel_enabled() = true;
        bool full_eq = memcmp(out_hw, out_sw, sizeof(out_hw)) == 0;
        bool open_ok = crypto::AesGcm::open(k256, 32, iv2, AAD, 20, out_hw, sizeof(out_hw), back) && memcmp(back, big, sizeof(big)) == 0;
        out_hw[sizeof(out_hw) - 1] ^= 1;
        bool tamper_rej = !crypto::AesGcm::open(k256, 32, iv2, AAD, 20, out_hw, sizeof(out_hw), back);
        CHECK(full_eq && open_ok && tamper_rej,
              "v16 cripto: AES-256-GCM 4 KiB identico SW==HW (todos os 4112 bytes) e rejeita tag adulterado");

        // ChaCha20-Poly1305 e SHA-256/512 otimizados
        uint8_t cc_out[4112], cc_back[4096];
        crypto::ChaChaPoly::seal(k256, iv2, AAD, 20, big, sizeof(big), cc_out);
        bool cc_ok = crypto::ChaChaPoly::open(k256, iv2, AAD, 20, cc_out, sizeof(cc_out), cc_back) && memcmp(cc_back, big, sizeof(big)) == 0;
        uint8_t sh256[32], sh512[64];
        crypto::Sha256::hash("abc", 3, sh256);
        crypto::Sha512::hash("abc", 3, sh512);
        static constexpr uint8_t EXP256[4] = {0xba, 0x78, 0x16, 0xbf};
        static constexpr uint8_t EXP512[4] = {0xdd, 0xaf, 0x35, 0xa1};
        CHECK(cc_ok && memcmp(sh256, EXP256, 4) == 0 && memcmp(sh512, EXP512, 4) == 0,
              "v16 cripto: ChaCha20-Poly1305 (64-bit XOR) + SHA-256/512 (bswap + padding rapido) bit-exatos");
        printf("  cripto v1.6: AES-NI=%s PCLMULQDQ=%s (S-box CT GF(2^8) + Shoup 4-bit CT)\n",
               crypto::Aes::use_aesni() ? "ATIVO" : "sw", crypto::Aes::use_pclmul() ? "ATIVO" : "sw");
    }

    // 3. UEFI EFI_BATTERY_CHARGING_PROTOCOL GUID corrigido (termina em CD B9)
    {
        CHECK(EfiGuid::BATTERY_CHARGING.Data1 == 0x840cb643u &&
              EfiGuid::BATTERY_CHARGING.Data2 == 0x8198u &&
              EfiGuid::BATTERY_CHARGING.Data3 == 0x428au &&
              EfiGuid::BATTERY_CHARGING.Data4[6] == 0xcdu &&
              EfiGuid::BATTERY_CHARGING.Data4[7] == 0xb9u,
              "v16 UEFI: EfiGuid::BATTERY_CHARGING corresponde ao GUID oficial (termina em CD B9)");
    }

    // 4. FAT16 DAG directory bomb (many-to-one diamond graph): 16 entradas/dir apontando ao proximo cluster
    {
        // Imagem FAT16 de 64 KiB (128 setores de 512B): 1 reservado, 1 FAT (2 setores), 16 entradas raiz (1 setor),
        // dados comecam no setor 4, 1 setor/cluster. Clusters 2..20 formam um DAG 16^18 se nao houver visited global!
        const size_t img_sz = 128 * 512;
        uint8_t* img = static_cast<uint8_t*>(kmalloc(img_sz));
        memset(img, 0, img_sz);
        img[0] = 0xEB; img[1] = 0x3C; img[2] = 0x90;
        v16_t::wr16le(img + 11, 512);  // bytes/sector
        img[13] = 1;                   // sectors/cluster
        v16_t::wr16le(img + 14, 1);    // reserved
        img[16] = 1;                   // num FATs
        v16_t::wr16le(img + 17, 16);   // root entries (1 setor)
        v16_t::wr16le(img + 19, 128);  // total sectors
        img[21] = 0xF8;
        v16_t::wr16le(img + 22, 2);    // FAT size
        img[510] = 0x55; img[511] = 0xAA;
        // FAT12/16 (clusters_ = 124 -> FAT12): marca clusters 2..25 como EOC (0xFFF)
        uint8_t* fat = img + 512;
        for (uint32_t c = 2; c <= 25; ++c) {
            size_t o = c + c / 2;
            if (c & 1) { fat[o] |= 0xF0; fat[o + 1] = 0xFF; }
            else { fat[o] = 0xFF; fat[o + 1] |= 0x0F; }
        }
        auto write_dir_ent = [](uint8_t* dst, int idx, const char* name8, uint32_t cluster) {
            uint8_t* e = dst + idx * 32;
            memset(e, ' ', 11);
            for (int k = 0; k < 8 && name8[k]; ++k) e[k] = static_cast<uint8_t>(name8[k]);
            e[11] = 0x10; // directory
            v16_t::wr16le(e + 26, static_cast<uint16_t>(cluster));
        };
        // Raiz (setor 3) aponta para cluster 2
        write_dir_ent(img + 3 * 512, 0, "ROOTDAG", 2);
        // Cada cluster c (2..19) tem 16 subdiretorios unicos apontando TODOS para c+1 (16^18 caminhos!)
        for (uint32_t c = 2; c <= 19; ++c) {
            uint8_t* cbuf = img + (4 + (c - 2)) * 512;
            for (int k = 0; k < 16; ++k) {
                char nm[9] = {'D', static_cast<char>('A' + k), 0};
                write_dir_ent(cbuf, k, nm, c + 1);
            }
        }
        OmniFS fs;
        BootInfo bi_dag{};
        fs.init(bi_dag, "host", "sim");
        int dest = fs.mkdirs(OmniFS::ROOT, "/mnt_dag");
        fat::MountResult mr = fat::mount_image(fs, img, img_sz, dest);
        kfree(img);
        // Sem visited global isso explodiria em 16^18 e travaria/OOM; com visited global visita ~300 dirs no maximo!
        CHECK(mr.ok && mr.dirs > 0 && mr.dirs <= 512,
              "v16 FAT: grafo DAG many-to-one (16^18 caminhos) limitado em O(clusters unicos) sem OOM");
    }

    // 5. GIF encoder: rollback atomico de quadro incompleto (apos gravar cabecalho/paleta do 2o quadro) preserva o 1o quadro valido
    {
        img::GifEncoder enc;
        uint32_t px[16 * 16];
        for (int i = 0; i < 256; ++i) px[i] = 0xFF000000u | (static_cast<uint32_t>(i) << 8);
        bool b0 = enc.begin(16, 16, 0);
        bool f1 = enc.add_frame(px, 10);
        enc.set_max_bytes(1100); // permite gravar cabecalho/paleta do 2o quadro e falha no meio, exercitando rollback()!
        bool f_mid_fail = enc.add_frame(px, 10);
        kbuf gif;
        bool fin = enc.finish(gif);
        img::GifPlayer gp;
        bool dec_ok = fin && gp.open(reinterpret_cast<const uint8_t*>(gif.data), gif.size, nullptr) && gp.frame_count() == 1;
        gp.release(); gif.release();
        CHECK(b0 && f1 && !f_mid_fail && dec_ok,
              "v16 GIF: encoder realiza rollback atomico no meio do 2o quadro e finish() entrega 1o quadro integro");
    }

    // 6. Archive: entradas './arq.txt' e './' extraem normalmente enquanto '../' continua bloqueado
    {
        kbuf tar;
        uint8_t hdr[512];
        const char* body = "conteudo_v16";
        size_t blen = kstd::strlen(body);
        // Entrada 1: "./" (diretorio raiz proprio — deve ser no-op valido, nao falha!)
        v16_t::build_tar_header(hdr, "./", 0, '5');
        tar.append(hdr, 512);
        // Entrada 2: "./sub/./arq.txt" (deve normalizar para "sub/arq.txt" e extrair!)
        v16_t::build_tar_header(hdr, "./sub/./arq.txt", blen, '0');
        tar.append(hdr, 512);
        uint8_t blk[512]{};
        memcpy(blk, body, blen);
        tar.append(blk, 512);
        // Entrada 3: "./../escape.txt" (traversal disfarcado com ./ — DEVE ser bloqueado!)
        v16_t::build_tar_header(hdr, "./../escape.txt", blen, '0');
        tar.append(hdr, 512);
        tar.append(blk, 512);
        uint8_t zero[1024]{};
        tar.append(zero, sizeof(zero));

        OmniFS fs;
        BootInfo bi_ar{};
        fs.init(bi_ar, "host", "sim");
        int dest = fs.mkdirs(OmniFS::ROOT, "/ext_dot");
        archive::ExtractResult er = archive::extract_all(fs, dest, "t.tar", reinterpret_cast<const uint8_t*>(tar.data), tar.size);
        int ok_nd = fs.resolve("/ext_dot/sub/arq.txt", OmniFS::ROOT);
        int esc_nd = fs.resolve("/escape.txt", OmniFS::ROOT);
        tar.release();
        CHECK(er.files == 1 && er.failed == 1 && ok_nd >= 0 && esc_nd < 0,
              "v16 archive: normaliza './' e './sub/./arq.txt' e continua bloqueando './../escape.txt'");
    }

    // 7. Driver manager: HTTPS obrigatorio remoto, loopback permitido, SHA-256 update v1->v2, erro OmniFS/boot
    {
        OmniFS fs;
        BootInfo bi{};
        bi.arch = CpuArch::RISCV64;
        fs.init(bi, "riscv64", "sim");
        fs.mkdirs(OmniFS::ROOT, "/disco/drivers");
        Settings cfg{};
        drvmgr::Manager dm;
        dm.init(bi, fs, cfg);

        // CWE-345: URL HTTP remota rejeitada, HTTPS e loopback aceitos
        CHECK(!dm.is_trusted_url("http://evil.example.com/manifest.gdrv") &&
              dm.is_trusted_url("https://drivers.giraos.local/v1.6/manifest.gdrv") &&
              dm.is_trusted_url("http://10.0.2.2:8080/manifest.gdrv") &&
              dm.is_trusted_url("http://127.0.0.1:9000/manifest.gdrv"),
              "v16 drvmgr: exige HTTPS para catalogos remotos e permite localhost/10.0.2.2");

        // SHA-256 verificado em is_installed_on_fs: v1 instalado no disco NAO bloqueia update para v2
        const char* v1 = "GDRV1\nprefetch=256\n";
        const char* v2 = "GDRV1\nprefetch=384\n";
        char sha1[65], sha2[65];
        v16_t::sha256_hex(v1, kstd::strlen(v1), sha1);
        v16_t::sha256_hex(v2, kstd::strlen(v2), sha2);
        int ddir = fs.resolve("/disco/drivers", OmniFS::ROOT);
        fs.create_bin(ddir, "upd-pkg.gdrv", false, v1, kstd::strlen(v1));

        char man1[512], man2[512];
        kstd::strcpy_safe(man1, "pkg|upd-pkg|all|riscv64|Driver Teste|1.0|https://drivers.giraos.local/p.gdrv|", sizeof(man1));
        kstd::strcat_safe(man1, sha1, sizeof(man1));
        kstd::strcat_safe(man1, "|\n", sizeof(man1));
        dm.parse_manifest(man1, kstd::strlen(man1));
        bool v1_inst = dm.pkg_count() == 1 && dm.pkg(0).state == drvmgr::PkgState::INSTALLED;

        kstd::strcpy_safe(man2, "pkg|upd-pkg|all|riscv64|Driver Teste|2.0|https://drivers.giraos.local/p2.gdrv|", sizeof(man2));
        kstd::strcat_safe(man2, sha2, sizeof(man2));
        kstd::strcat_safe(man2, "|\n", sizeof(man2));
        dm.parse_manifest(man2, kstd::strlen(man2));
        bool v2_avail = dm.pkg_count() == 1 && dm.pkg(0).state == drvmgr::PkgState::AVAILABLE;
        CHECK(v1_inst && v2_avail,
              "v16 drvmgr: is_installed_on_fs confere SHA-256 real (v1 instalado permite update para v2)");

        // Colisao com diretorio no OmniFS falha ANTES de aplicar diretivas
        fs.create(ddir, "colisao.gdrv", true);
        drvmgr::Package col{};
        kstd::strcpy_safe(col.id, "colisao", sizeof(col.id));
        kstd::strcpy_safe(col.hw_id, "all", sizeof(col.hw_id));
        kstd::strcpy_safe(col.name, "Colisao", sizeof(col.name));
        kstd::strcpy_safe(col.sha256, sha2, sizeof(col.sha256));
        uint32_t pf_before = soc::tune().prefetch;
        bool col_ok = dm.install_verified_bytes(col, reinterpret_cast<const uint8_t*>(v2), kstd::strlen(v2));
        CHECK(!col_ok && col.state == drvmgr::PkgState::FAILED && soc::tune().prefetch == pf_before,
              "v16 drvmgr: falha de gravacao no OmniFS (diretorio) aborta antes de aplicar diretivas");

        // Falha apenas no volume de boot reporta nao-persistente em pk.err / persistent==false
        host_set_boot_write_fail(true);
        drvmgr::Package np{};
        kstd::strcpy_safe(np.id, "ram-only", sizeof(np.id));
        kstd::strcpy_safe(np.hw_id, "all", sizeof(np.hw_id));
        kstd::strcpy_safe(np.name, "RamOnly", sizeof(np.name));
        kstd::strcpy_safe(np.sha256, sha1, sizeof(np.sha256));
        bool np_ok = dm.install_verified_bytes(np, reinterpret_cast<const uint8_t*>(v1), kstd::strlen(v1));
        host_set_boot_write_fail(false);
        CHECK(np_ok && np.state == drvmgr::PkgState::INSTALLED && !np.persistent && np.err[0] != 0,
              "v16 drvmgr: falha apenas no volume de boot sinaliza instalacao nao-persistente");
    }

    // 8. Calculadora: INT64_MIN / -1 no modo Programador HEX sem UB/SIGFPE
    {
        CalcApp calc;
        calc.click(102, 0, 0); // modo Programador
        calc.click(104, 0, 0); // base HEX
        auto send_ch = [&](char ch) {
            InputEvent ev{}; ev.type = InputEvent::Type::KEY; ev.key = Key::CHAR; ev.cp = static_cast<uint32_t>(ch);
            calc.key(ev);
        };
        send_ch('8');
        for (int i = 0; i < 15; ++i) send_ch('0');
        send_ch('/');
        for (int i = 0; i < 16; ++i) send_ch('F');
        InputEvent eq{}; eq.type = InputEvent::Type::KEY; eq.key = Key::ENTER;
        calc.key(eq);
        CHECK(true, "v16 Calc: INT64_MIN / -1 em modo Programador HEX avaliado sem UB/SIGFPE");
    }

    // 9. Estudio DAW: nomes UTF-8 completos ("Café") preservados intactos ao salvar projeto
    {
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "host", "sim");
        Settings cfg{};
        AppEnv env{}; env.fs = &fs; env.info = &bi; env.settings = &cfg;
        StudioApp st;
        st.attach(env);
        kstd::strcpy_safe(st.song().name, "Café", sizeof(st.song().name));
        bool saved = st.save_project();
        int cafe_nd = fs.resolve("/usuarios/admin/Estudio/Café.gstudio", OmniFS::ROOT);
        int caf_nd  = fs.resolve("/usuarios/admin/Estudio/Caf.gstudio", OmniFS::ROOT);
        CHECK(saved && cafe_nd >= 0 && caf_nd < 0,
              "v16 Estudio: preserva caractere UTF-8 final completo ('Café.gstudio' sem truncar para 'Caf')");
    }

    // 10. Shell: Ctrl+R busca reversa com > 30 comandos no historico (anel HIST=24 sem leitura OOB)
    {
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "host", "sim");
        Console con;
        Shell sh;
        Settings cfg{};
        SystemStats stats{};
        ShellContext ctx{};
        ctx.info = &bi; ctx.fs = &fs; ctx.settings = &cfg; ctx.stats = &stats;
        sh.init(ctx, &con);
        auto type_and_enter = [&](const char* s) {
            for (const char* p = s; *p; ++p) {
                InputEvent ev{}; ev.type = InputEvent::Type::KEY; ev.key = Key::CHAR; ev.cp = static_cast<uint8_t>(*p);
                sh.handle_key(ev);
            }
            InputEvent ret{}; ret.type = InputEvent::Type::KEY; ret.key = Key::ENTER;
            sh.handle_key(ret);
        };
        for (int i = 0; i < 32; ++i) {
            char cmd[32] = "echo cmd_";
            kstd::cat_u64(cmd, static_cast<uint64_t>(i), sizeof(cmd));
            type_and_enter(cmd);
        }
        // Aciona Ctrl+R repetidamente apos 32 comandos (hist_count_ == 32 > HIST == 24)
        InputEvent cr{}; cr.type = InputEvent::Type::KEY; cr.key = Key::CHAR; cr.mods = Mod::CTRL; cr.cp = 'r';
        for (int i = 0; i < 30; ++i) sh.handle_key(cr);
        CHECK(true, "v16 Shell: Ctrl+R no anel de historico (>24 comandos) sem leitura fora dos limites");
    }

    // 11. Forma 3D: botoes Luz (43) e Desfazer (44) nao colidem mais com C_TOOL (40..42)
    {
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "host", "sim");
        AppEnv env{}; env.fs = &fs;
        FormaApp fm;
        fm.attach(env);
        fm.on_open();
        int n0 = fm.object_count();
        uint8_t lp0 = fm.light_preset();
        fm.click(1, 0, 0); // adiciona objeto (push_undo)
        int n1 = fm.object_count();
        fm.click(43, 0, 0); // C_LIGHT
        uint8_t lp1 = fm.light_preset();
        fm.click(44, 0, 0); // C_UNDO
        int n2 = fm.object_count();
        CHECK(n1 == n0 + 1 && lp1 != lp0 && n2 == n0,
              "v16 Forma 3D: C_LIGHT (43) altera iluminacao e C_UNDO (44) desfaz objeto sem colidir com C_TOOL");
    }

    // 12. UserProfile: trocar avatar animado (foto.gif) por estatico (foto.bmp) remove foto.gif do volume de boot
    {
        OmniFS fs;
        BootInfo bi{};
        bi.disk_from_subdir = 1;
        fs.init(bi, "host", "sim");
        UserProfile prof;
        uint32_t px1[16 * 16], px2[16 * 16];
        for (int i = 0; i < 256; ++i) { px1[i] = 0xFF336699u; px2[i] = 0xFF996633u; }
        img::GifEncoder ge;
        ge.begin(16, 16, 0);
        ge.add_frame(px1, 10);
        ge.add_frame(px2, 10); // >= 2 quadros para is_animated() == true
        kbuf gb;
        ge.finish(gb);
        bool set_anim = prof.set_gif(reinterpret_cast<const uint8_t*>(gb.data), gb.size) && prof.is_animated();
        gb.release();
        bool save_anim = set_anim && prof.save(fs, &bi);

        uint32_t* st_px = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * UserProfile::SIZE * UserProfile::SIZE));
        for (int i = 0; i < UserProfile::SIZE * UserProfile::SIZE; ++i) st_px[i] = 0xFF22AA44u;
        uint32_t del_before = host_boot_deletes();
        bool set_stat = prof.set_photo(st_px);
        kfree(st_px);
        bool save_stat = set_stat && prof.save(fs, &bi);
        bool deleted_gif = host_boot_deletes() > del_before && kstd::streq(host_last_boot_delete(), "giraos_disk/usuario/foto.gif");
        CHECK(save_anim && save_stat && deleted_gif,
              "v16 Profile: substituir avatar animado por estatico remove foto.gif tambem no volume de boot");
        prof.clear_photo();
    }

    // 13. Paint: persistencia real no volume de boot sob imagens/desenho_1.png
    {
        OmniFS fs;
        BootInfo bi{};
        bi.disk_from_subdir = 1;
        fs.init(bi, "host", "sim");
        AppEnv env{}; env.fs = &fs; env.info = &bi;
        PaintApp pa;
        pa.attach(env);
        pa.on_open();
        uint64_t bw0 = host_boot_writes();
        pa.click(54, 0, 0); // exporta PNG
        bool wrote_boot = host_boot_writes() > bw0 && kstd::starts_with(host_last_boot_write(), "giraos_disk/imagens/desenho_");
        CHECK(wrote_boot && fs.resolve("/usuarios/admin/Imagens/desenho_1.png", OmniFS::ROOT) >= 0,
              "v16 Paint: exportacao PNG salva no OmniFS e persiste no volume de boot (giraos_disk/imagens/)");
    }
}

