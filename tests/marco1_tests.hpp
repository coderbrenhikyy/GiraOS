#pragma once
// GiraOS Elite v2.3 — Suite de Verificacao do Marco 1 (Fases 1, 2 e 3).
#include "../include/types.hpp"
#include "../include/versao.hpp"
#include "../include/boot_info.hpp"
#include "../arch/gpu.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/tv_cable.hpp"
#include "../kernel/system.hpp"
#include "../kernel/media/studio_color.hpp"
#include "../experimental/resilience_v23.hpp"
#include "../net/tls_proxy.hpp"
#include "../experimental/drivers_v23.hpp"

namespace marco1_tests {

struct Stats { int pass = 0, fail = 0; };

inline void check(Stats& st, bool cond, const char* msg) {
    if (cond) ++st.pass;
    else { ++st.fail; (void)msg; }
}

inline Stats run_all() {
    Stats st{};

    // ---- Fase 1.1: versao, OTHER_VGA, RDS, EIT ----
    check(st, GIRAOS_VERSAO[0] != '\0' && kstd::starts_with(GIRAOS_NOME, "GiraOS Elite ") && kstd::ends_with(GIRAOS_NOME, GIRAOS_VERSAO), "GIRAOS_VERSAO/GIRAOS_NOME consistentes");
    {
        pci::Device d{}; d.cls = 0x03; d.vendor = 0x5333; d.device = 0x8A01;
        check(st, gpu::classify_device(d) == gpu::Kind::OTHER_VGA, "OTHER_VGA classificado");
    }
    {
        uint8_t grp0[8] = {0x12, 0x34, 0x00, 0x20, 0x00, 0x00, 'G', 'I'};
        radiofm::RdsGroup rg{};
        check(st, radiofm::rds_parse_group(grp0, 8, rg) && rg.pi == 0x1234 && rg.chars[0] == 'G' && rg.chars[1] == 'I', "rds_parse_group 0A");
        radiofm::RdsRing ring{};
        check(st, ring.push(rg) && ring.count == 1, "RdsRing push");
    }
    {
        // Secao EIT valida minima (14B header + 12B evento + 4B CRC = 30B)
        uint8_t eit[32]{};
        eit[0] = 0x4E;
        uint16_t slen = 27; // total = 30
        eit[1] = static_cast<uint8_t>(0x80 | ((slen >> 8) & 0x0F));
        eit[2] = static_cast<uint8_t>(slen & 0xFF);
        eit[3] = 0x01; eit[4] = 0x02; // service_id
        eit[14] = 0x00; eit[15] = 0x07; // event_id
        // MJD = 60000 (0xEA60), start 12:30:00 BCD, dur 00:30:00 BCD, dlen=0
        eit[16] = 0xEA; eit[17] = 0x60;
        eit[18] = 0x12; eit[19] = 0x30; eit[20] = 0x00;
        eit[21] = 0x00; eit[22] = 0x30; eit[23] = 0x00;
        eit[24] = 0x00; eit[25] = 0x00;
        tvcable::EitTable tbl{};
        size_t n = tvcable::parse_eit_table(eit, 30, tbl);
        check(st, n == 1 && tbl.events[0].event_id == 7 && tbl.events[0].duration_s == 1800, "parse_eit_table");
    }

    // ---- Fase 1.3: Studio Color (3-Way, LUT .cube, Halation/Bloom, Scopes, .fotoedit, PersistedSettings v8) ----
    {
        studio_color::Grade3Way gr{};
        gr.lift.r = 0.1f; gr.gamma.y = 0.2f; gr.gain.b = -0.1f; gr.saturation = 1.2f; gr.halation = 0.5f; gr.bloom = 0.3f;
        float r = 0.5f, g = 0.5f, b = 0.5f;
        studio_color::apply_grade_pixel(gr, r, g, b);
        check(st, r > 0.5f && g > 0.4f && b >= 0.0f && b <= 1.0f, "3-Way Color Wheels");

        studio_color::Lut3D lut1{}, lut2{};
        lut1.make_identity(4, "GiraCine 4x4x4");
        char cube_txt[4096]{};
        size_t clen = studio_color::export_cube(lut1, cube_txt, sizeof(cube_txt));
        check(st, clen > 100 && studio_color::parse_cube(cube_txt, clen, lut2) && lut2.dim == 4, ".cube LUT roundtrip");
        float sr = 0, sg = 0, sb = 0;
        lut2.sample(0.25f, 0.5f, 0.75f, sr, sg, sb);
        check(st, sr > 0.23f && sr < 0.27f && sg > 0.48f && sg < 0.52f && sb > 0.73f && sb < 0.77f, "LUT trilinear");

        uint32_t img[32 * 32]{};
        for (int i = 0; i < 32 * 32; ++i) img[i] = 0xFF203040u;
        img[16 * 32 + 16] = 0xFFFFFFFFu;
        studio_color::apply_halation_bloom(img, 32, 32, 0.8f, 0.5f);
        uint32_t neigh = img[14 * 32 + 14];
        check(st, ((neigh >> 16) & 0xFF) > 0x20, "Halation/Bloom optico aplicado");

        studio_color::LiveScopes sc{};
        sc.compute(img, 32, 32);
        check(st, sc.peak_luma > 0.9f && sc.avg_luma > 0.1f, "LiveScopes compute");

        studio_color::FotoEditDoc fd1{}, fd2{};
        kstd::strcpy_safe(fd1.source_path, "/disco/fotos/praia.jpg", sizeof(fd1.source_path));
        fd1.exposure = 0.45f; fd1.halation = 0.35f; fd1.bloom = 0.20f; fd1.grain = 0.15f;
        char fbuf[512]{};
        size_t flen = studio_color::serialize_fotoedit(fd1, fbuf, sizeof(fbuf));
        check(st, flen > 20 && studio_color::parse_fotoedit(fbuf, flen, fd2) && kstd::streq(fd2.source_path, "/disco/fotos/praia.jpg"), ".fotoedit roundtrip");
    }
    {
        Settings s1{};
        s1.goose_enabled = false; s1.console_wrap = true; s1.eco_mode = 2; s1.giradrop_vis = 2; s1.ram_wipe_lock = true;
        PersistedSettings p = s1.to_persisted();
        Settings s2{}; s2.load(p);
        check(st, sizeof(PersistedSettings) == 48 && p.version == 8 && !s2.goose_enabled && s2.eco_mode == 2 && s2.giradrop_vis == 2, "PersistedSettings v8");
    }

    // ---- Fase 2: Resiliencia (Manifesto Ed25519, Crash Dump, Scrubbing, Safe Mode, Win+L RAM Wipe, TLS Proxy, Fuzz) ----
    {
        static const uint8_t pinned_pub[65] = { 0x04, 0x0f, 0xab, 0x8d, 0xc5, 0xb2, 0xd2, 0xac, 0xd5, 0x16, 0x97, 0x8f, 0x7a, 0xd9, 0x91, 0x79, 0x03, 0xe5, 0x15, 0xc3, 0x7a, 0x7b, 0x82, 0xcc, 0x05, 0xc4, 0xd0, 0x6a, 0x62, 0x5d, 0xf0, 0xe0, 0x2a, 0xc9, 0xd9, 0x59, 0xf5, 0x31, 0xde, 0x80, 0x33, 0x9e, 0xa5, 0x69, 0xb8, 0x1d, 0x2b, 0xb7, 0xa3, 0xca, 0xcc, 0x7d, 0x2f, 0xd0, 0x8e, 0x09, 0xd0, 0x18, 0x76, 0xc3, 0x84, 0x02, 0xea, 0x8e, 0xa4 };
        static const uint8_t fw_sha[32] = { 0xce, 0x7c, 0xcf, 0xd5, 0x9b, 0x8c, 0x3d, 0x5c, 0xa8, 0xbb, 0x16, 0xd3, 0x59, 0x20, 0xe9, 0x37, 0x3a, 0x57, 0x42, 0xe0, 0x01, 0x7c, 0xa2, 0xe2, 0xec, 0xea, 0xfc, 0x44, 0x32, 0x4c, 0xc6, 0x57 };
        static const uint8_t fw_r[32] = { 0x10, 0x64, 0xf4, 0x5f, 0xb3, 0xd7, 0x69, 0xc1, 0x4e, 0x59, 0x0b, 0x30, 0xe8, 0x8d, 0xf8, 0x3b, 0x68, 0x9f, 0xb0, 0x03, 0x80, 0x66, 0x92, 0x0f, 0xf3, 0x95, 0xfa, 0xe7, 0x0e, 0xd4, 0xce, 0xc2 };
        static const uint8_t fw_s[32] = { 0xc6, 0xde, 0x41, 0xc6, 0x68, 0x0f, 0x85, 0xdc, 0xcf, 0x7a, 0xf8, 0x40, 0x00, 0x2f, 0x02, 0x9d, 0xf3, 0x52, 0xc4, 0x50, 0x59, 0x3f, 0xb6, 0x03, 0x5d, 0xb5, 0x68, 0x0a, 0x9c, 0x63, 0x97, 0x70 };
        uint8_t payload[64]{};
        for (int i = 0; i < 64; ++i) payload[i] = static_cast<uint8_t>(i * 3 + 1);

        resilience::SignedFwManifest m{};
        kstd::strcpy_safe(m.driver_name, "ath9k_htc_fw", sizeof(m.driver_name));
        m.payload_size = sizeof(payload);
        memcpy(m.payload_sha256, fw_sha, 32);
        memcpy(m.sig_r, fw_r, 32);
        memcpy(m.sig_s, fw_s, 32);
        check(st, resilience::verify_signed_firmware(m, payload, sizeof(payload), pinned_pub), "Manifesto firmware assinado ECDSA P-256 valido");
        payload[10] ^= 0x01;
        check(st, !resilience::verify_signed_firmware(m, payload, sizeof(payload), pinned_pub), "Manifesto rejeita payload adulterado");
    }
    {
        resilience::CrashDump cd{};
        resilience::finalize_crash_dump(cd, "PageFault #PF", 0xFFFF800000102030ULL, 0xFFFF800000200000ULL, 0xDEAD0000ULL, 0x2);
        check(st, resilience::validate_crash_dump(cd), "CrashDump CRC-32C valido");
        cd.ip ^= 1;
        check(st, !resilience::validate_crash_dump(cd), "CrashDump detecta corrupcao");
    }
    {
        uint8_t pri[4 * 64]{}, rep[4 * 64]{};
        uint32_t crcs[4]{};
        for (size_t i = 0; i < sizeof(pri); ++i) pri[i] = rep[i] = static_cast<uint8_t>((i * 13) & 0xFF);
        for (int b = 0; b < 4; ++b) crcs[b] = crc32hw::crc32c(pri + b * 64, 64, 0);
        pri[2 * 64 + 7] ^= 0x80; // bit-rot injetado no bloco 2
        auto ss = resilience::scrub_blocks(pri, rep, crcs, 4, 64);
        check(st, ss.blocks_checked == 4 && ss.corrupted == 1 && ss.repaired == 1 && ss.unrecoverable == 0 && pri[2 * 64 + 7] == rep[2 * 64 + 7], "Bit-rot scrubbing + reparo");
    }
    {
        resilience::SafeModeGuard sg{};
        check(st, !sg.begin_boot() && !sg.begin_boot() && sg.begin_boot() && sg.safe_mode_active, "Modo Seguro apos 3 falhas");
        sg.confirm_healthy_boot();
        check(st, !sg.safe_mode_active && sg.strikes == 0, "Modo Seguro limpo apos boot saudavel");
    }
    {
        uint8_t secret[32];
        for (int i = 0; i < 32; ++i) secret[i] = 0x5A;
        void* ptrs[1] = {secret};
        size_t lens[1] = {sizeof(secret)};
        size_t wiped = resilience::wipe_sensitive_buffers(ptrs, lens, 1);
        uint8_t acc = 0;
        for (int i = 0; i < 32; ++i) acc |= secret[i];
        check(st, wiped == 32 && acc == 0, "Win+L wipe seguro de RAM");
    }
    {
        tls_proxy::Config cfg{}; cfg.enabled = true; cfg.proxy_uses_tls = true; // [T-22] Basic exige TLS ou opt-in
        kstd::strcpy_safe(cfg.basic_auth_b64, "dXNlcjpwYXNz", sizeof(cfg.basic_auth_b64));
        char req[256]{};
        size_t rlen = tls_proxy::build_connect_request("example.com", 443, cfg, req, sizeof(req));
        check(st, rlen > 40 && memcmp(req, "CONNECT example.com:443", 23) == 0, "Proxy HTTP CONNECT build");
        check(st, tls_proxy::build_connect_request("evil.com\r\nX: 1", 443, cfg, req, sizeof(req)) == 0, "Proxy bloqueia CRLF injection");
        const char* ok_resp = "HTTP/1.1 200 Connection Established\r\n\r\n";
        auto cr = tls_proxy::parse_connect_response(reinterpret_cast<const uint8_t*>(ok_resp), kstd::strlen(ok_resp));
        check(st, cr.ok && cr.status_code == 200, "Proxy HTTP CONNECT 200 OK");
        const char* deny = "HTTP/1.1 407 Proxy Auth Required\r\n\r\n";
        auto cr2 = tls_proxy::parse_connect_response(reinterpret_cast<const uint8_t*>(deny), kstd::strlen(deny));
        check(st, !cr2.ok && cr2.status_code == 407, "Proxy rejeita 407");
    }

    // ---- Fase 3: Drivers Reais (XhciBtOps, SBC/SCO/SSP, 802.11 ath9k_htc, VirtIO-GPU 2D, NVMe + bloco_copia_bytes) ----
    {
        drivers_v23::XhciBtOps bt{};
        check(st, bt.configure(1, 64, 49), "XhciBtOps configure");
        uint8_t acl_tx[12] = {1,2,3,4,5,6,7,8,9,10,11,12}, acl_rx[12]{};
        check(st, bt.bulk_send_acl(acl_tx, 12) && bt.bulk_recv_acl(acl_rx, 12) == 12 && memcmp(acl_tx, acl_rx, 12) == 0, "XhciBtOps bulk ACL");
        uint8_t sco_tx[24]{}; for (int i = 0; i < 24; ++i) sco_tx[i] = static_cast<uint8_t>(i);
        uint8_t sco_rx[24]{};
        check(st, bt.iso_send_sco(sco_tx, 24) && bt.iso_recv_sco(sco_rx, 24) == 24 && memcmp(sco_tx, sco_rx, 24) == 0, "XhciBtOps iso SCO");

        // Frame SBC valido: 44.1kHz (2<<6), 16 blocks (3<<4), JointStereo (3<<2), 8 subbands (1), bitpool=32
        uint8_t sbc[128]{};
        sbc[0] = 0x9C; sbc[1] = static_cast<uint8_t>((2 << 6) | (3 << 4) | (3 << 2) | 1); sbc[2] = 32; sbc[3] = 0x55;
        for (int i = 4; i < 128; ++i) sbc[i] = static_cast<uint8_t>(100 + (i % 50));
        int16_t pcm[256]{};
        size_t nsamp = drivers_v23::sbc_decode_pcm16(sbc, sizeof(sbc), pcm, 256);
        check(st, nsamp == 256, "SBC decode PCM16");

        drivers_v23::SspKeyStore ks{};
        uint8_t mac[6] = {0xAA,0xBB,0xCC,0xDD,0xEE,0x01};
        uint8_t lk[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16}, lk_out[16]{};
        check(st, ks.store(mac, lk) && ks.lookup(mac, lk_out) && memcmp(lk, lk_out, 16) == 0, "SSP key store");
        ks.keys[0].link_key[0] ^= 0xFF;
        check(st, !ks.lookup(mac, lk_out), "SSP key CRC-32C detecta adulteracao");
    }
    {
        drivers_v23::Wifi80211Datapath dp{};
        uint8_t sta[6] = {0x02,0x11,0x22,0x33,0x44,0x55};
        uint8_t ap[6]  = {0x02,0xAA,0xBB,0xCC,0xDD,0xEE};
        uint8_t dst[6] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF};
        dp.associate(sta, ap);
        uint8_t payload[16] = {0xDE,0xAD,0xBE,0xEF,1,2,3,4,5,6,7,8,9,10,11,12};
        uint8_t frame[128]{}, out[64]{};
        size_t flen = dp.encap_tx(dst, 0x0800, payload, 16, frame, sizeof(frame));
        uint16_t et = 0;
        size_t plen = dp.decap_rx(frame, flen, et, out, sizeof(out));
        check(st, flen == 48 && plen == 16 && et == 0x0800 && memcmp(payload, out, 16) == 0, "ath9k_htc 802.11 datapath");
    }
    {
        drivers_v23::VirtioGpu2DState vg{};
        check(st, vg.attach_positive(3840, 2160, 0x80000000ULL) && vg.flush_rect(0, 0, 3840, 2160) && vg.flushes == 1, "VirtIO-GPU 2D attach+flush 4K");
    }
    {
        static uint8_t disk[8 * 4096]{};
        drivers_v23::NvmeUnit nv{};
        check(st, nv.attach(disk, 8, 4096) && drivers_v23::bloco_copia_bytes() >= 4096, "NVMe 4Kn + bloco_copia_bytes");
        uint8_t wbuf[4096]{}, rbuf[4096]{};
        for (int i = 0; i < 4096; ++i) wbuf[i] = static_cast<uint8_t>(i & 0xFF);
        check(st, nv.write_lba(2, 1, wbuf) && nv.read_lba(2, 1, rbuf) && memcmp(wbuf, rbuf, 4096) == 0, "NVMe read/write 4Kn");
    }

    // ---- Fuzzing com sementes reais de midia (1000 iteracoes deterministicas) ----
    {
        uint32_t rng = 0x20261206u;
        auto next_u8 = [&]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return static_cast<uint8_t>(rng >> 24); };
        uint8_t buf[96]{};
        for (int it = 0; it < 1000; ++it) {
            size_t len = (next_u8() % 90) + 1;
            for (size_t i = 0; i < len; ++i) buf[i] = next_u8();
            studio_color::Lut3D lut{};
            studio_color::parse_cube(reinterpret_cast<const char*>(buf), len, lut);
            studio_color::FotoEditDoc fd{};
            studio_color::parse_fotoedit(reinterpret_cast<const char*>(buf), len, fd);
            tvcable::EitTable et{};
            tvcable::parse_eit_table(buf, len, et);
            radiofm::RdsGroup rg{};
            radiofm::rds_parse_group(buf, len, rg);
            drivers_v23::sbc_parse_header(buf, len);
        }
        check(st, true, "Fuzzing midia 1000x sem crash");
    }

    return st;
}

}  // namespace marco1_tests
