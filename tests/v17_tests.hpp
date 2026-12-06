#pragma once
// Testes unitarios, seguranca, criptografia HW/SW, pipelines Unix, benchmarks
// bare-metal, paleta de comandos (Ctrl+K) e regressoes da v1.7 (sob ASan + UBSan).
#include "../kernel/crypto/aes.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/bench.hpp"
#include "../kernel/fat.hpp"
#include "../kernel/driver_mgr.hpp"
#include "../ui/profile.hpp"

static void test_v17() {
    printf("== Testes v1.7 (cripto HW, pipelines Unix, bench, paleta, integridade) ==\n");

    // 1. SHA-256 FIPS 180-4 + HW vs SW bit-a-bit
    {
        static constexpr uint8_t EXP_EMPTY[32] = {
            0xe3,0xb0,0xc4,0x42,0x98,0xfc,0x1c,0x14,0x9a,0xfb,0xf4,0xc8,0x99,0x6f,0xb9,0x24,
            0x27,0xae,0x41,0xe4,0x64,0x9b,0x93,0x4c,0xa4,0x95,0x99,0x1b,0x78,0x52,0xb8,0x55
        };
        static constexpr uint8_t EXP_ABC[32] = {
            0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
            0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
        };
        uint8_t d_sw[32], d_hw[32];
        bool prev = crypto::Sha256::hw_accel_enabled();

        crypto::Sha256::hw_accel_enabled() = false;
        crypto::Sha256::hash("", 0, d_sw);
        crypto::Sha256::hw_accel_enabled() = true;
        crypto::Sha256::hash("", 0, d_hw);
        CHECK(memcmp(d_sw, EXP_EMPTY, 32) == 0 && memcmp(d_hw, EXP_EMPTY, 32) == 0,
              "v17 sha256: vetor vazio FIPS 180-4 (HW==SW)");

        crypto::Sha256::hw_accel_enabled() = false;
        crypto::Sha256::hash("abc", 3, d_sw);
        crypto::Sha256::hw_accel_enabled() = true;
        crypto::Sha256::hash("abc", 3, d_hw);
        CHECK(memcmp(d_sw, EXP_ABC, 32) == 0 && memcmp(d_hw, EXP_ABC, 32) == 0,
              "v17 sha256: vetor 'abc' FIPS 180-4 (HW==SW)");

        uint8_t big[4096];
        for (size_t i = 0; i < sizeof(big); ++i) big[i] = static_cast<uint8_t>((i * 131u + 7u) ^ (i >> 2));
        crypto::Sha256::hw_accel_enabled() = false;
        crypto::Sha256::hash(big, sizeof(big), d_sw);
        crypto::Sha256::hw_accel_enabled() = true;
        crypto::Sha256::hash(big, sizeof(big), d_hw);
        CHECK(memcmp(d_sw, d_hw, 32) == 0, "v17 sha256: multi-bloco 4 KiB bit-a-bit identico (HW==SW)");
        CHECK(crypto::Aes::hw_aes_label()[0] != 0 && crypto::Sha256::hw_sha_label()[0] != 0,
              "v17 crypto: rotulos de aceleracao HW/SW preenchidos");
        crypto::Sha256::hw_accel_enabled() = prev;
    }

    // 2. driver_mgr: preserva aviso de persistencia (persistent=false + err) apos refresh de catalogo
    {
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "host", "sim");
        static constexpr const char* PAYLOAD = "gira-driver-v17-payload";
        char hex[65];
        v16_t::sha256_hex(PAYLOAD, kstd::strlen(PAYLOAD), hex);
        int ddir = fs.mkdirs(OmniFS::ROOT, "/disco/drivers");
        int df = fs.create(ddir, "v17-test.gdrv", false);
        fs.write_bin(df, PAYLOAD, kstd::strlen(PAYLOAD), false);

        Settings cfg;
        drvmgr::Manager mgr;
        mgr.init(bi, fs, cfg);
        char manifest[512];
        kstd::strcpy_safe(manifest, "pkg|v17-test|*|any|Driver V17|1.7|https://example.com/v17.bin|", sizeof(manifest));
        kstd::strcat_safe(manifest, hex, sizeof(manifest));
        kstd::strcat_safe(manifest, "\n", sizeof(manifest));

        CHECK(mgr.parse_manifest(manifest, kstd::strlen(manifest)) == 1, "v17 drvmgr: parse inicial do manifesto");
        // Simula pacote instalado na sessao mas nao persistido no volume de boot
        drvmgr::Package* pkg = const_cast<drvmgr::Package*>(&mgr.pkg(0));
        pkg->state = drvmgr::PkgState::INSTALLED;
        pkg->persistent = false;
        kstd::strcpy_safe(pkg->err, "instalado na sessao (volume de boot somente leitura)", sizeof(pkg->err));

        // Refresh do catalogo com mesmo id e sha256 deve preservar persistent=false e err
        CHECK(mgr.parse_manifest(manifest, kstd::strlen(manifest)) == 1, "v17 drvmgr: refresh do manifesto");
        const drvmgr::Package& after = mgr.pkg(0);
        CHECK(after.state == drvmgr::PkgState::INSTALLED && !after.persistent,
              "v17 drvmgr: refresh preserva estado INSTALLED e persistent=false");
        CHECK(kstd::contains(after.err, "somente leitura"),
              "v17 drvmgr: refresh preserva aviso de falha de persistencia");
    }

    // 3. FAT: ignora arquivos maiores que OmniFS::MAX_FILE_BYTES e sinaliza truncated + skipped
    {
        // Imagem FAT16 minima de 64 KiB com 1 arquivo declarando tamanho > 48 MiB (50 MiB)
        constexpr size_t IMG_SZ = 64u * 1024u;
        uint8_t* img = static_cast<uint8_t*>(kheap().alloc(IMG_SZ));
        CHECK(img != nullptr, "v17 fat: alocacao imagem FAT16");
        if (img) {
            memset(img, 0, IMG_SZ);
            // Boot sector FAT16 (BPB)
            img[0] = 0xEB; img[1] = 0x3C; img[2] = 0x90;
            v16_t::wr16le(img + 11, 512);  // bytes/sector
            img[13] = 1;                   // sectors/cluster
            v16_t::wr16le(img + 14, 1);    // reserved sectors
            img[16] = 1;                   // num FATs
            v16_t::wr16le(img + 17, 16);   // root entries (1 sector)
            v16_t::wr16le(img + 19, 128);  // total sectors (64 KiB)
            v16_t::wr16le(img + 22, 1);    // sectors/FAT
            img[510] = 0x55; img[511] = 0xAA;
            // FAT sector at offset 512: cluster 2 = EOC (0xFFFF)
            img[512 + 0] = 0xF8; img[512 + 1] = 0xFF;
            img[512 + 2] = 0xFF; img[512 + 3] = 0xFF;
            img[512 + 4] = 0xFF; img[512 + 5] = 0xFF;
            // Root dir at sector 2 (offset 1024): entrada 0 = BIG.BIN com tamanho 50 MiB, entrada 1 = OK.TXT (4 B)
            uint8_t* e0 = img + 1024;
            memcpy(e0, "BIG     BIN", 11);
            e0[11] = 0x20;
            v16_t::wr16le(e0 + 26, 2);
            v16_t::wr32le(e0 + 28, 50u * 1024u * 1024u); // > OmniFS::MAX_FILE_BYTES (48 MiB)

            uint8_t* e1 = img + 1024 + 32;
            memcpy(e1, "OK      TXT", 11);
            e1[11] = 0x20;
            v16_t::wr16le(e1 + 26, 2);
            v16_t::wr32le(e1 + 28, 4);
            // Cluster 2 data at sector 3 (offset 1536)
            memcpy(img + 1536, "v17!", 4);

            OmniFS fs;
            BootInfo bi{};
            fs.init(bi, "host", "sim");
            int mnt = fs.create(OmniFS::ROOT, "mnt_v17", true);
            fat::MountResult r = fat::mount_image(fs, img, IMG_SZ, mnt);
            CHECK(r.ok, "v17 fat: montagem FAT16 bem-sucedida");
            CHECK(r.truncated && r.skipped == 1, "v17 fat: arquivo >48 MiB ignorado com truncated=true e skipped=1");
            CHECK(fs.resolve("BIG.BIN", mnt) < 0, "v17 fat: arquivo >48 MiB nao importado truncado");
            int fok = fs.resolve("OK.TXT", mnt);
            CHECK(fok >= 0 && fs.node(fok).size_bytes == 4 && memcmp(fs.node(fok).content, "v17!", 4) == 0,
                  "v17 fat: arquivo normal importado integralmente");
            kheap().free(img);
        }
    }

    // 4. GiraShell v1.7: redirecionamento sem perdas (>200 cols e >450 linhas), grep linha completa,
    //    alias com aspas, Ctrl+R preservando consulta, pipes Unix (|), ; / && e bench real
    {
        OmniFS fs;
        BootInfo bi{};
        fs.init(bi, "host", "sim");
        fs.mkdirs(OmniFS::ROOT, "/tmp");
        TaskScheduler sched;
        MemoryManager mm;
        Settings cfg;
        SystemStats stats;
        Console con;
        con.set_columns(80);
        Shell sh;
        ShellContext sctx{};
        sctx.fs = &fs; sctx.sched = &sched; sctx.mm = &mm; sctx.settings = &cfg; sctx.stats = &stats;
        sh.init(sctx, &con);

        // 4a. Linha longa > 260 chars: cat > arquivo NAO pode quebrar em 80 ou 160 colunas,
        //     e grep precisa casar padrao apos a coluna 230!
        char longline[300];
        memset(longline, 'x', 240);
        memcpy(longline + 240, "ALVO_FINAL_V17", 14);
        longline[254] = '\0';
        int fl = fs.create(fs.resolve("/tmp", OmniFS::ROOT), "longa.txt", false);
        fs.write(fl, longline, false);

        sh.execute("cat /tmp/longa.txt > /tmp/longa_copy.txt");
        int flc = fs.resolve("/tmp/longa_copy.txt", OmniFS::ROOT);
        CHECK(flc >= 0 && kstd::contains(fs.node(flc).content, "ALVO_FINAL_V17") && fs.node(flc).size_bytes >= 254,
              "v17 shell: redirecionamento '>' sem quebra de coluna (>250 chars)");

        sh.execute("grep ALVO_FINAL_V17 /tmp/longa.txt > /tmp/grep_longa.txt");
        int fgl = fs.resolve("/tmp/grep_longa.txt", OmniFS::ROOT);
        CHECK(fgl >= 0 && kstd::contains(fs.node(fgl).content, "ALVO_FINAL_V17"),
              "v17 shell: grep encontra padrao alem da coluna 200");

        // 4b. Mais de 450 linhas (> Console::MAX_LINES=400): redirecionamento '>' nao perde nenhuma linha
        kbuf many;
        for (int i = 1; i <= 450; ++i) {
            char row[32] = "linha_";
            kstd::cat_u64(row, static_cast<uint64_t>(i), sizeof(row));
            many.append(row);
            many.push('\n');
        }
        int fm = fs.create(fs.resolve("/tmp", OmniFS::ROOT), "muitas.txt", false);
        fs.write_bin(fm, many.c_str(), many.size, false);
        many.release();

        sh.execute("cat /tmp/muitas.txt > /tmp/muitas_copy.txt");
        sh.execute("wc -l /tmp/muitas_copy.txt > /tmp/muitas_wc.txt");
        int fwc = fs.resolve("/tmp/muitas_wc.txt", OmniFS::ROOT);
        CHECK(fwc >= 0 && kstd::contains(fs.node(fwc).content, "450"),
              "v17 shell: redirecionamento '>' preserva 450 linhas (> scrollback de 400)");

        // 4c. Pipeline Unix completo: cat | grep | sort | uniq -c | head 2 > out
        int fp = fs.create(fs.resolve("/tmp", OmniFS::ROOT), "itens.txt", false);
        fs.write(fp, "item_c\nignorar\nitem_a\nitem_b\nitem_a\nitem_b\nitem_a\n", false);
        sh.execute("cat /tmp/itens.txt | grep item | sort | uniq -c | head 2 > /tmp/pipe_out.txt");
        int fpo = fs.resolve("/tmp/pipe_out.txt", OmniFS::ROOT);
        CHECK(fpo >= 0 && kstd::contains(fs.node(fpo).content, "3 item_a") && kstd::contains(fs.node(fpo).content, "2 item_b")
              && !kstd::contains(fs.node(fpo).content, "item_c"),
              "v17 shell: pipeline Unix (cat | grep | sort | uniq -c | head 2 > arq)");

        // Pipeline reverso com tail e wc -l
        sh.execute("cat /tmp/itens.txt | grep -v ignorar | sort -r | tail 2 | wc -l > /tmp/pipe_wc.txt");
        int fpwc = fs.resolve("/tmp/pipe_wc.txt", OmniFS::ROOT);
        CHECK(fpwc >= 0 && kstd::contains(fs.node(fpwc).content, "2"),
              "v17 shell: pipeline Unix (grep -v | sort -r | tail 2 | wc -l)");

        // 4d. Encadeamento ';' e '&&'
        sh.execute("echo primeiro > /tmp/ch1.txt ; echo segundo > /tmp/ch2.txt");
        int c1 = fs.resolve("/tmp/ch1.txt", OmniFS::ROOT);
        int c2 = fs.resolve("/tmp/ch2.txt", OmniFS::ROOT);
        CHECK(c1 >= 0 && kstd::contains(fs.node(c1).content, "primeiro") &&
              c2 >= 0 && kstd::contains(fs.node(c2).content, "segundo"),
              "v17 shell: encadeamento ';' executa todos os comandos");

        sh.execute("cat /tmp/inexistente_v17 && echo falhou > /tmp/ch3.txt");
        CHECK(fs.resolve("/tmp/ch3.txt", OmniFS::ROOT) < 0,
              "v17 shell: encadeamento '&&' interrompe em caso de erro");

        sh.execute("cat /tmp/ch1.txt && echo passou > /tmp/ch4.txt");
        int c4 = fs.resolve("/tmp/ch4.txt", OmniFS::ROOT);
        CHECK(c4 >= 0 && kstd::contains(fs.node(c4).content, "passou"),
              "v17 shell: encadeamento '&&' prossegue quando comando tem sucesso");

        // 4e. alias com aspas duplas: alias ll="ls -la"
        sh.execute("alias ll=\"ls -la\"");
        sh.execute("ll /tmp > /tmp/ll_out.txt");
        int fll = fs.resolve("/tmp/ll_out.txt", OmniFS::ROOT);
        CHECK(fll >= 0 && kstd::contains(fs.node(fll).content, "longa.txt") && kstd::contains(fs.node(fll).content, "rw"),
              "v17 shell: alias ll=\"ls -la\" remove aspas e executa ls -la");

        // 4f. Ctrl+R preserva consulta original em pressionamentos repetidos
        auto type_enter = [&](const char* s) {
            for (const char* p = s; *p; ++p) {
                InputEvent ev{}; ev.type = InputEvent::Type::KEY; ev.key = Key::CHAR; ev.cp = static_cast<uint8_t>(*p);
                sh.handle_key(ev);
            }
            InputEvent ent{}; ent.type = InputEvent::Type::KEY; ent.key = Key::ENTER;
            sh.handle_key(ent);
        };
        type_enter("echo alpha_hist");
        type_enter("echo beta_hist");
        for (const char* p = "echo"; *p; ++p) {
            InputEvent ev{}; ev.type = InputEvent::Type::KEY; ev.key = Key::CHAR; ev.cp = static_cast<uint8_t>(*p);
            sh.handle_key(ev);
        }
        InputEvent ctrl_r{}; ctrl_r.type = InputEvent::Type::KEY; ctrl_r.key = Key::CHAR; ctrl_r.cp = 'r'; ctrl_r.mods = Mod::CTRL;
        sh.handle_key(ctrl_r);
        CHECK(kstd::streq(sh.input(), "echo beta_hist"), "v17 shell: Ctrl+R (1o) encontra 'echo beta_hist'");
        sh.handle_key(ctrl_r);
        CHECK(kstd::streq(sh.input(), "echo alpha_hist"), "v17 shell: Ctrl+R (2o) preserva consulta 'echo' e encontra 'echo alpha_hist'");

        // 4g. audit reporta Cripto AES e Cripto SHA; bench crypto/mem/heap/vfs executam sem erro
        sh.execute("audit > /tmp/audit_v17.txt");
        int fau = fs.resolve("/tmp/audit_v17.txt", OmniFS::ROOT);
        CHECK(fau >= 0 && kstd::contains(fs.node(fau).content, "Cripto AES") && kstd::contains(fs.node(fau).content, "Cripto SHA"),
              "v17 shell: audit reporta Cripto AES e Cripto SHA");

        sh.execute("bench all > /tmp/bench_v17.txt");
        int fbn = fs.resolve("/tmp/bench_v17.txt", OmniFS::ROOT);
        CHECK(fbn >= 0 && kstd::contains(fs.node(fbn).content, "AES-256-GCM")
              && kstd::contains(fs.node(fbn).content, "SHA-256")
              && kstd::contains(fs.node(fbn).content, "[HW==SW OK]")
              && kstd::contains(fs.node(fbn).content, "OmniFS VFS"),
              "v17 bench: suite completa (mem/heap/crypto/vfs) executa e valida HW==SW OK");
        CHECK(fs.resolve("/.bench_tmp", OmniFS::ROOT) < 0, "v17 bench: diretorio temporario removido apos bench vfs");
    }

    // 5. PaintApp: numeracao desenho_N evita colisao com /disco/imagens e espelha arquivo
    {
        OmniFS fs;
        BootInfo bi{};
        bi.disk_from_subdir = 1;
        fs.init(bi, "host", "sim");
        int disco_img = fs.mkdirs(OmniFS::ROOT, "/disco/imagens");
        int pre = fs.create(disco_img, "desenho_1.png", false);
        fs.write(pre, "EXISTENTE", false);
        AppEnv env{}; env.fs = &fs; env.info = &bi;
        PaintApp pa;
        pa.attach(env);
        pa.on_open();
        uint64_t bw0 = host_boot_writes();
        pa.click(54, 0, 0); // exporta PNG
        int f1 = fs.resolve("/disco/imagens/desenho_1.png", OmniFS::ROOT);
        int f2_user = fs.resolve("/usuarios/admin/Imagens/desenho_2.png", OmniFS::ROOT);
        int f2_disc = fs.resolve("/disco/imagens/desenho_2.png", OmniFS::ROOT);
        CHECK(f1 >= 0 && kstd::streq(fs.node(f1).content, "EXISTENTE"),
              "v17 paint: desenho_1.png preexistente em /disco/imagens preservado");
        CHECK(f2_user >= 0 && f2_disc >= 0 && host_boot_writes() > bw0
              && kstd::streq(host_last_boot_write(), "giraos_disk/imagens/desenho_2.png"),
              "v17 paint: avanca para desenho_2.png, espelha em /disco/imagens e persiste no boot");
    }

    // 6. Integridade do heap apos toda a suite v1.7
    CHECK(kheap().check(), "v17: KHeap integro (zero corrupcao ou vazamento critico)");
}

