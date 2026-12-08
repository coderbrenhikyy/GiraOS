#pragma once
// GiraOS Elite v2.0 — bateria de testes automatizados para todos os recursos novos da v2.0:
//   1. AES-128/256 ECB decrypt + AES-CBC + PKCS#7 (tempo constante)
//   2. HLS AES-128-CBC de ponta a ponta (IV explicito e IV padrao MEDIA-SEQUENCE) + recusa SAMPLE-AES
//   3. HLS fMP4 / CMAF (#EXT-X-MAP + moof/mdat) com fixtures reais do ffmpeg (H.264 + AAC)
//   4. HLS faixa de audio separada (#EXT-X-MEDIA TYPE=AUDIO) de ponta a ponta
//   5. Radio HLS (.m3u8) com emenda AAC sem cliques
//   6. WPA2-PSK: SHA-1 (FIPS 180-4), PBKDF2-HMAC-SHA1 (vetor oficial IEEE 802.11i),
//      PRF-384, RFC 3394 Key Wrap/Unwrap (vetor oficial), CCMP-AES (seal/open/tamper),
//      4-Way Handshake EAPOL-Key completo (Msg1->Msg2->Msg3->Msg4 + GTK) e carregador de firmware
//   7. Bluetooth HCI sobre USB (comandos, eventos, EIR/RSSI) e parser de cabecalho SBC A2DP
//   8. ISDB-T Brasil (sintonizadores USB + tabela de canais ABNT NBR 15601)

#include "../kernel/crypto/aes.hpp"
#include "../net/wpa2.hpp"
#include "../arch/bt_hci.hpp"
#include "../arch/wireless_db.hpp"
#include "../kernel/media/broadcast.hpp"
#include "../kernel/media/iptv.hpp"
#include "../kernel/audio/radio.hpp"
#include "../arch/host/vrouter.hpp"

namespace v20t {

struct NullSink : audio::Sink {
    uint64_t frames = 0;
    void write(const int16_t*, uint32_t n) override { frames += n; }
    uint32_t writable() override { return 4096; }
};

struct Files {
    kbuf aes_list, aes_key, aes_seg, drm_list;
    kbuf fmp4_list, fmp4_init, fmp4_seg0;
    kbuf sep_master, sep_vid_list, sep_vid_seg, sep_aud_list, sep_aud_seg;
    kbuf rad_hls_master, rad_hls_media, rad_hls_seg, rad_hls_aes_list, rad_hls_aes_seg, rad_ogg;

    static void http(kbuf& o, const char* ctype, const void* body, size_t n) {
        o.clear();
        o.append("HTTP/1.1 200 OK\r\nServer: RoteadorV20\r\nContent-Type: ");
        o.append(ctype);
        o.append("\r\nContent-Length: ");
        char cl[24] = ""; kstd::cat_u64(cl, n, sizeof(cl));
        o.append(cl);
        o.append("\r\nConnection: close\r\n\r\n");
        if (n) o.append(reinterpret_cast<const char*>(body), n);
    }
    static const uint8_t* route(void* ctx, const char* path, size_t* len) {
        auto& f = *static_cast<Files*>(ctx);
        const kbuf* r = nullptr;
        if      (kstd::streq(path, "/aes/index.m3u8"))     r = &f.aes_list;
        else if (kstd::streq(path, "/aes/k.key"))          r = &f.aes_key;
        else if (kstd::streq(path, "/aes/seg0.ts"))        r = &f.aes_seg;
        else if (kstd::streq(path, "/drm/index.m3u8"))     r = &f.drm_list;
        else if (kstd::streq(path, "/fmp4/index.m3u8"))    r = &f.fmp4_list;
        else if (kstd::streq(path, "/fmp4/init.mp4"))      r = &f.fmp4_init;
        else if (kstd::streq(path, "/fmp4/seg0.m4s"))      r = &f.fmp4_seg0;
        else if (kstd::streq(path, "/sep/master.m3u8"))    r = &f.sep_master;
        else if (kstd::streq(path, "/sep/vid.m3u8"))       r = &f.sep_vid_list;
        else if (kstd::streq(path, "/sep/vid0.ts"))        r = &f.sep_vid_seg;
        else if (kstd::streq(path, "/sep/aud.m3u8"))       r = &f.sep_aud_list;
        else if (kstd::streq(path, "/sep/aud0.aac"))       r = &f.sep_aud_seg;
        else if (kstd::streq(path, "/rad/master.m3u8"))    r = &f.rad_hls_master;
        else if (kstd::streq(path, "/rad/media.m3u8"))     r = &f.rad_hls_media;
        else if (kstd::streq(path, "/rad/seg0.aac"))       r = &f.rad_hls_seg;
        else if (kstd::streq(path, "/rad/aes.m3u8"))       r = &f.rad_hls_aes_list;
        else if (kstd::streq(path, "/rad/aes0.aac"))       r = &f.rad_hls_aes_seg;
        else if (kstd::streq(path, "/rad/vorbis.ogg"))     r = &f.rad_ogg;
        if (!r || !r->size) return nullptr;
        *len = r->size;
        return reinterpret_cast<const uint8_t*>(r->data);
    }
    void release() {
        aes_list.release(); aes_key.release(); aes_seg.release(); drm_list.release();
        fmp4_list.release(); fmp4_init.release(); fmp4_seg0.release();
        sep_master.release(); sep_vid_list.release(); sep_vid_seg.release(); sep_aud_list.release(); sep_aud_seg.release();
        rad_hls_master.release(); rad_hls_media.release(); rad_hls_seg.release(); rad_hls_aes_list.release(); rad_hls_aes_seg.release(); rad_ogg.release();
    }
};

static bool hex_eq(const uint8_t* a, const char* hex, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        auto h = [](char c) -> uint8_t {
            if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(10 + c - 'a');
            return static_cast<uint8_t>(10 + c - 'A');
        };
        uint8_t exp = static_cast<uint8_t>((h(hex[2 * i]) << 4) | h(hex[2 * i + 1]));
        if (a[i] != exp) return false;
    }
    return true;
}

} // namespace v20t

static void test_v20() {
    printf("\n=== v20 — AES-CBC, HLS AES-128/fMP4/Audio-Separado, Radio HLS, WPA2-PSK, BT HCI e ISDB-T ===\n");

    // ------------------------------------------------------------ 1. AES-128/256 decrypt + CBC + PKCS#7
    {
        // Vetor FIPS 197 Apendice B (AES-128)
        const uint8_t k128[16] = {0x2b,0x7e,0x15,0x16,0x28,0xae,0xd2,0xa6,0xab,0xf7,0x15,0x88,0x09,0xcf,0x4f,0x3c};
        const uint8_t pt[16]   = {0x32,0x43,0xf6,0xa8,0x88,0x5a,0x30,0x8d,0x31,0x31,0x98,0xa2,0xe0,0x37,0x07,0x34};
        uint8_t ct[16], dec[16];
        crypto::Aes a; a.set_key(k128, 16);
        a.encrypt(pt, ct);
        a.decrypt(ct, dec);
        CHECK(v20t::hex_eq(ct, "3925841d02dc09fbdc118597196a0b32", 16) && memcmp(dec, pt, 16) == 0,
              "v20 AES-128: FIPS 197 encrypt/decrypt em tempo constante exatos");

        // AES-256 round-trip
        uint8_t k256[32]; for (int i = 0; i < 32; ++i) k256[i] = static_cast<uint8_t>(i);
        crypto::Aes a2; a2.set_key(k256, 32);
        a2.encrypt(pt, ct); a2.decrypt(ct, dec);
        CHECK(memcmp(dec, pt, 16) == 0, "v20 AES-256: encrypt/decrypt em tempo constante exatos");
        // Prova cruzada AES decrypt HW == SW bit a bit
        uint8_t dec_sw[16], dec_hw[16];
        a.encrypt(pt, ct);
        a.decrypt_sw(ct, dec_sw);
        a.decrypt(ct, dec_hw);
        CHECK(memcmp(dec_sw, dec_hw, 16) == 0 && memcmp(dec_hw, pt, 16) == 0,
              "v20 AES decrypt: [HW==SW OK] bit a bit em AES-128");

        // AES-CBC com PKCS#7 (mensagem de 37 bytes -> 48 bytes cifrados -> 37 bytes decifrados)
        const uint8_t iv[16] = {0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
        const char msg[] = "GiraOS Elite v2.0 HLS AES-128-CBC OK!"; // 37 bytes
        uint8_t cbc_ct[64], cbc_pt[64];
        size_t ct_len = 0, pt_len = 0;
        bool ok_e = crypto::AesCbc::encrypt(k128, 16, iv, reinterpret_cast<const uint8_t*>(msg), 37, cbc_ct, &ct_len, true);
        bool ok_d = crypto::AesCbc::decrypt(k128, 16, iv, cbc_ct, ct_len, cbc_pt, &pt_len, true);
        CHECK(ok_e && ok_d && ct_len == 48 && pt_len == 37 && memcmp(cbc_pt, msg, 37) == 0,
              "v20 AES-CBC + PKCS#7: ida e volta exata (37 B -> 48 B -> 37 B)");
        cbc_ct[ct_len - 1] ^= 0x01; // corrompe padding
        CHECK(!crypto::AesCbc::decrypt(k128, 16, iv, cbc_ct, ct_len, cbc_pt, &pt_len, true),
              "v20 AES-CBC + PKCS#7: padding adulterado rejeitado");
    }

    // ------------------------------------------------------------ 2. WPA2-PSK (SHA-1, PBKDF2, PRF-384, RFC 3394, CCMP, 4-Way)
    {
        // FIPS 180-4 SHA-1("abc")
        uint8_t h[20];
        wpa2::Sha1::hash(reinterpret_cast<const uint8_t*>("abc"), 3, h);
        CHECK(v20t::hex_eq(h, "a9993e364706816aba3e25717850c26c9cd0d89d", 20),
              "v20 WPA2: SHA-1(\"abc\") bate com vetor FIPS 180-4");

        // IEEE 802.11i oficial: PBKDF2("password", "IEEE", 4096, 32)
        uint8_t pmk[32];
        wpa2::derive_pmk("password", "IEEE", pmk);
        CHECK(v20t::hex_eq(pmk, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e", 32),
              "v20 WPA2: PBKDF2-HMAC-SHA1 (4096 it.) bate bit a bit com vetor IEEE 802.11i");

        // RFC 3394 AES-128 Key Wrap / Unwrap vetor oficial (§4.1)
        const uint8_t kek[16] = {0x00,0x01,0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F};
        const uint8_t kd[16]  = {0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF};
        uint8_t wrapped[24], unwrapped[16];
        bool w_ok = wpa2::aes_key_wrap(kek, kd, 16, wrapped);
        bool u_ok = wpa2::aes_key_unwrap(kek, wrapped, 24, unwrapped);
        CHECK(w_ok && u_ok && v20t::hex_eq(wrapped, "1FA68B0A8112B447AEF34BD8FB5A7B829D3E862371D2CFE5", 24) &&
              memcmp(unwrapped, kd, 16) == 0,
              "v20 WPA2: RFC 3394 AES-128 Key Wrap/Unwrap bate bit a bit com vetor oficial");
        wrapped[5] ^= 0x80;
        CHECK(!wpa2::aes_key_unwrap(kek, wrapped, 24, unwrapped),
              "v20 WPA2: RFC 3394 Key Unwrap rejeita chave adulterada");

        // CCMP-AES-128 (IEEE 802.11i / RFC 3610)
        uint8_t tk[16] = {0xC0,0xC1,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xCB,0xCC,0xCD,0xCE,0xCF};
        uint8_t a2[6]  = {0x00,0x11,0x22,0x33,0x44,0x55};
        uint8_t nonce[13]; wpa2::Ccmp::build_nonce(0, a2, 0x010203040506ULL, nonce);
        const uint8_t aad[22] = {0x08,0x41,0x00,0x00,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF,0x00,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xAA,0xBB};
        const char plain[] = "Quadro Wi-Fi 802.11 protegido por CCMP-AES!";
        uint8_t ccmp_out[128], ccmp_dec[128];
        bool s_ok = wpa2::Ccmp::seal(tk, nonce, aad, sizeof(aad), reinterpret_cast<const uint8_t*>(plain), sizeof(plain), ccmp_out);
        bool o_ok = wpa2::Ccmp::open(tk, nonce, aad, sizeof(aad), ccmp_out, sizeof(plain) + 8, ccmp_dec);
        CHECK(s_ok && o_ok && memcmp(ccmp_dec, plain, sizeof(plain)) == 0,
              "v20 WPA2 CCMP-AES: seal + open de quadro 802.11 com MIC de 8 bytes");
        ccmp_out[3] ^= 1;
        CHECK(!wpa2::Ccmp::open(tk, nonce, aad, sizeof(aad), ccmp_out, sizeof(plain) + 8, ccmp_dec),
              "v20 WPA2 CCMP-AES: quadro adulterado rejeitado");
        // 802.11i AAD builder: 3-addr Data (22 B), QoS Data (24 B), 4-addr QoS Data (30 B)
        uint8_t mac3[24] = {0x08, 0x79, 0,0, 1,2,3,4,5,6, 7,8,9,10,11,12, 13,14,15,16,17,18, 0xF3, 0xAB};
        uint8_t aad_out[30]; size_t al = 0;
        bool a3 = wpa2::Ccmp::build_aad(mac3, 24, aad_out, al) && al == 22 && (aad_out[1] & 0x38) == 0 && (aad_out[1] & 0x40) == 0x40 && aad_out[20] == 0x03 && aad_out[21] == 0;
        uint8_t mac4q[32] = {0x88, 0x43}; // QoS Data + ToDS + FromDS
        mac4q[30] = 0x55; mac4q[31] = 0xFF;
        bool a4 = wpa2::Ccmp::build_aad(mac4q, 32, aad_out, al) && al == 30 && aad_out[28] == 0x05 && aad_out[29] == 0;
        CHECK(a3 && a4, "v20 WPA2 AAD 802.11i: mascaramento de FC/Seq/QoS em quadros 3-addr e 4-addr");

        // 4-Way Handshake EAPOL-Key completo (Msg1 -> Msg2 -> Msg3 com GTK -> Msg4)
        const uint8_t sta[6] = {0x02,0x00,0x00,0x00,0x00,0x01};
        const uint8_t ap[6]  = {0x02,0x00,0x00,0x00,0x00,0xAA};
        uint8_t snonce[32], anonce[32], gtk_orig[16];
        for (int i = 0; i < 32; ++i) { snonce[i] = static_cast<uint8_t>(0x10 + i); anonce[i] = static_cast<uint8_t>(0xA0 + i); }
        for (int i = 0; i < 16; ++i) gtk_orig[i] = static_cast<uint8_t>(0x50 + i);

        wpa2::FourWayHandshake hs;
        hs.init(pmk, sta, ap, snonce);

        // Constroi M1 do AP
        uint8_t m1[99] = {};
        m1[0] = 0x02; m1[1] = 0x03; m1[2] = 0x00; m1[3] = 95; m1[4] = 0x02;
        uint16_t ki1 = static_cast<uint16_t>(wpa2::FourWayHandshake::KI_DESC_VER_HMAC_SHA1 | wpa2::FourWayHandshake::KI_PAIRWISE | wpa2::FourWayHandshake::KI_ACK);
        m1[5] = static_cast<uint8_t>(ki1 >> 8); m1[6] = static_cast<uint8_t>(ki1);
        m1[16] = 1; // replay = 1
        memcpy(m1 + 17, anonce, 32);

        const uint8_t rsn_ie[22] = {0x30,20, 1,0, 0x00,0x0F,0xAC,4, 1,0, 0x00,0x0F,0xAC,4, 1,0, 0x00,0x0F,0xAC,2, 0,0};
        uint8_t m2[160]; size_t m2_len = 0;
        bool ok1 = hs.process_msg1(m1, sizeof(m1), rsn_ie, sizeof(rsn_ie), m2, sizeof(m2), m2_len);

        // AP verifica MIC da M2 usando o mesmo PTK derivado
        wpa2::Ptk ap_ptk; wpa2::derive_ptk(pmk, ap, sta, anonce, snonce, ap_ptk);
        uint8_t m2_chk[160]; memcpy(m2_chk, m2, m2_len); memset(m2_chk + 81, 0, 16);
        uint8_t m2_mic[20]; wpa2::hmac_sha1(ap_ptk.kck, 16, m2_chk, m2_len, m2_mic);
        CHECK(ok1 && m2_len == 99 + 22 && memcmp(m2_mic, m2 + 81, 16) == 0 && hs.state() == wpa2::HandshakeState::WAIT_M3,
              "v20 WPA2 4-Way: Msg1 -> Msg2 com MIC HMAC-SHA1-128 verificado pelo AP");

        // AP constroi M3 com KDE do GTK encapsulado por RFC 3394
        uint8_t kde[24] = {0xDD, 22, 0x00, 0x0F, 0xAC, 0x01, 0x01, 0x00};
        memcpy(kde + 8, gtk_orig, 16);
        uint8_t kd_wrap[32];
        wpa2::aes_key_wrap(ap_ptk.kek, kde, 24, kd_wrap);
        uint8_t m3[99 + 32] = {};
        m3[0] = 0x02; m3[1] = 0x03; m3[2] = 0x00; m3[3] = 95 + 32; m3[4] = 0x02;
        uint16_t ki3 = static_cast<uint16_t>(wpa2::FourWayHandshake::KI_DESC_VER_HMAC_SHA1 | wpa2::FourWayHandshake::KI_PAIRWISE |
                                             wpa2::FourWayHandshake::KI_INSTALL | wpa2::FourWayHandshake::KI_ACK |
                                             wpa2::FourWayHandshake::KI_MIC | wpa2::FourWayHandshake::KI_SECURE |
                                             wpa2::FourWayHandshake::KI_ENC_DATA);
        m3[5] = static_cast<uint8_t>(ki3 >> 8); m3[6] = static_cast<uint8_t>(ki3);
        m3[16] = 2; // replay = 2
        memcpy(m3 + 17, anonce, 32);
        m3[97] = 0; m3[98] = 32;
        memcpy(m3 + 99, kd_wrap, 32);
        uint8_t m3_mic[20]; wpa2::hmac_sha1(ap_ptk.kck, 16, m3, sizeof(m3), m3_mic);
        memcpy(m3 + 81, m3_mic, 16);

        uint8_t m4[128]; size_t m4_len = 0;
        bool ok3 = hs.process_msg3(m3, sizeof(m3), m4, sizeof(m4), m4_len);
        CHECK(ok3 && hs.state() == wpa2::HandshakeState::ESTABLISHED && m4_len == 99 &&
              hs.gtk_len() == 16 && memcmp(hs.gtk(), gtk_orig, 16) == 0,
              "v20 WPA2 4-Way: Msg3 -> Msg4 estabelecido com GTK desencapsulado bit a bit");

        // Carregador de firmware em /disco/firmware/
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        int d_disco = fs.resolve("/disco", OmniFS::ROOT); if (d_disco < 0) d_disco = fs.create(OmniFS::ROOT, "disco", true, "");
        int d_fw    = fs.create(d_disco, "firmware", true, "");
        const char fw_bytes[] = "IWLWIFI-FIRMWARE-BLOB-V20";
        fs.create_bin(d_fw, "iwlwifi-cc-a0-72.ucode", false, fw_bytes, sizeof(fw_bytes) - 1);
        kbuf fwb; uint8_t fwh[32] = {};
        bool fw_ok = wpa2::load_firmware(fs, "iwlwifi-cc-a0-72.ucode", fwb, fwh);
        CHECK(fw_ok && fwb.size == sizeof(fw_bytes) - 1 && (fwh[0] | fwh[1] | fwh[2]) != 0,
              "v20 WPA2 Firmware: carregado de /disco/firmware/ com hash SHA-256");
        fwb.release();
    }

    // ------------------------------------------------------------ 3. Bluetooth HCI sobre USB + SBC A2DP
    {
        bt::HciController hci;
        hci.reset_state();
        uint8_t c_rst[4], c_ver[4], c_bd[4], c_inq[9];
        CHECK(bt::HciController::cmd_reset(c_rst) == 3 && c_rst[0] == 0x03 && c_rst[1] == 0x0C &&
              bt::HciController::cmd_read_local_version(c_ver) == 3 &&
              bt::HciController::cmd_read_bd_addr(c_bd) == 3 &&
              bt::HciController::cmd_inquiry(4, 8, c_inq) == 8 && c_inq[3] == 0x33,
              "v20 BT HCI: construcao de comandos Reset/Version/BD_ADDR/Inquiry");

        // Evento Command Complete (Reset)
        const uint8_t e_rst[] = {0x0E, 4, 1, 0x03, 0x0C, 0x00};
        // Evento Command Complete (Read Local Version: HCI 5.2 = 11, Intel = 0x0002)
        const uint8_t e_ver[] = {0x0E, 12, 1, 0x01, 0x10, 0x00, 11, 0,0, 11, 0x02,0x00, 0,0};
        // Evento Command Complete (Read BD_ADDR)
        const uint8_t e_bd[]  = {0x0E, 10, 1, 0x09, 0x10, 0x00, 0x66,0x55,0x44,0x33,0x22,0x11};
        // Evento Command Status (Inquiry)
        const uint8_t e_st[]  = {0x0F, 4, 0x00, 1, 0x01, 0x04};
        // Evento Extended Inquiry Result com EIR Complete Local Name "Fone GiraOS"
        uint8_t e_eir[32] = {0x2F, 30, 1, 0xAA,0xBB,0xCC,0xDD,0xEE,0xFF, 0,0, 0x04,0x04,0x24, 0,0, static_cast<uint8_t>(-52),
                             12, 0x09, 'F','o','n','e',' ','G','i','r','a','O','S', 0};
        const uint8_t e_done[] = {0x01, 1, 0x00};

        hci.feed_event(e_rst, sizeof(e_rst));
        hci.feed_event(e_ver, sizeof(e_ver));
        hci.feed_event(e_bd, sizeof(e_bd));
        hci.feed_event(e_st, sizeof(e_st));
        bool was_scan = hci.scanning();
        hci.feed_event(e_eir, sizeof(e_eir));
        hci.feed_event(e_done, sizeof(e_done));
        char bdstr[18]; bt::format_bdaddr(hci.bd_addr(), bdstr);
        CHECK(hci.ready() && hci.hci_version() == 11 && hci.manufacturer() == 0x0002 &&
              kstd::streq(bdstr, "11:22:33:44:55:66") && was_scan && !hci.scanning() &&
              hci.peer_count() == 1 && kstd::streq(hci.peer(0).name, "Fone GiraOS") && hci.peer(0).rssi == -52,
              "v20 BT HCI: eventos Reset/Version/BD_ADDR/Inquiry/EIR interpretados");

        // SBC A2DP: 44.1 kHz (2), 16 blocks (3), Joint Stereo (3), 8 subbands (1), bitpool 53
        // b1 = (2<<6)|(3<<4)|(3<<2)|1 = 0xBD; frame_bytes = 4 + (4*8*2)/8 + (8 + 16*53 + 7)/8 = 4 + 8 + 107 = 119
        const uint8_t sbc_hdr[4] = {0x9C, 0xBD, 53, 0x00};
        bt::SbcHeader sh{};
        CHECK(bt::parse_sbc_header(sbc_hdr, 4, sh) && sh.sample_rate == 44100 && sh.blocks == 16 &&
              sh.channels == 2 && sh.subbands == 8 && sh.frame_bytes == 119,
              "v20 BT SBC A2DP: cabecalho 44.1kHz Joint Stereo bitpool 53 -> 119 bytes/quadro");
        // SBC CRC-8 + HCI ACL + L2CAP
        uint8_t sbc_frame[119] = {0x9C, 0xBD, 53, 0x00};
        for (int i = 4; i < 13; ++i) sbc_frame[i] = static_cast<uint8_t>(i * 17);
        uint8_t crc_in[11]; crc_in[0] = sbc_frame[1]; crc_in[1] = sbc_frame[2]; memcpy(crc_in + 2, sbc_frame + 4, 9);
        sbc_frame[3] = bt::crc8_sbc(crc_in, 16 + 72); // 2*8*4 + 8 join = 72 bits
        bool crc_ok = bt::validate_sbc_crc(sbc_frame, sizeof(sbc_frame));
        sbc_frame[5] ^= 1;
        bool crc_bad = !bt::validate_sbc_crc(sbc_frame, sizeof(sbc_frame));
        uint8_t l2[8] = {4, 0, 0x40, 0x00, 0xAA, 0xBB, 0xCC, 0xDD};
        uint8_t acl_raw[16];
        size_t acl_n = bt::build_acl_packet(0x0042, 2, 0, l2, sizeof(l2), acl_raw, sizeof(acl_raw));
        bt::AclPacket acl{}; bt::L2capFrame lf{};
        bool acl_ok = acl_n == 12 && bt::parse_acl_packet(acl_raw, acl_n, acl) && acl.handle == 0x0042 && acl.pb_flag == 2 &&
                      bt::parse_l2cap(acl.payload, acl.payload_len, lf) && lf.cid == 0x0040 && lf.length == 4 && lf.data[0] == 0xAA;
        CHECK(crc_ok && crc_bad && acl_ok, "v20 BT A2DP: CRC-8 SBC (polinomio 0x1D), HCI ACL e L2CAP validados");
    }

    // ------------------------------------------------------------ 4. ISDB-T Brasil
    {
        const wdb::Chip* sms = wdb::lookup(true, 0x187F, 0x0202);
        const wdb::Chip* dib = wdb::lookup(true, 0x10B8, 0x1E14);
        CHECK(sms && sms->kind == wdb::Kind::TV_TUNER && dib && dib->kind == wdb::Kind::TV_TUNER &&
              wdb::isdbt_br_channel_khz(7) == 177143u && wdb::isdbt_br_channel_khz(14) == 473143u &&
              wdb::isdbt_br_channel_khz(32) == 581143u && wdb::isdbt_br_channel_khz(52) == 0,
              "v20 ISDB-T Brasil: sintonizadores USB e tabela de canais ABNT NBR 15601");
    }

    // ------------------------------------------------------------ 5. HLS AES-128, fMP4, Audio Separado e Radio HLS (rede real)
    {
        kbuf ts_seg, fmp4_init, fmp4_seg0, vidonly, aac_raw;
        bool have = host_read("v19/hls/seg0.ts", ts_seg) && host_read("v19/fmp4/init.mp4", fmp4_init) &&
                    host_read("v19/fmp4/seg0.m4s", fmp4_seg0) && host_read("v19/tv_vidonly.ts", vidonly) &&
                    host_read("v19/radio.aac", aac_raw);
        CHECK(have, "v20 fixtures: fMP4 (init.mp4 + seg0.m4s), tv_vidonly.ts, seg0.ts e radio.aac presentes");
        if (have) {
            static v20t::Files F; F.release();

            // 5a. HLS AES-128-CBC (chave real + segmento TS cifrado com IV padrao MEDIA-SEQUENCE=7)
            const uint8_t key16[16] = {0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x99,0xAA,0xBB,0xCC,0xDD,0xEE,0xFF,0x00};
            uint8_t iv[16]; bcast::hls_aes128_iv(7, iv);
            kbuf enc_seg; enc_seg.reserve(ts_seg.size + 32);
            size_t enc_len = 0;
            crypto::AesCbc::encrypt(key16, 16, iv, reinterpret_cast<const uint8_t*>(ts_seg.data), ts_seg.size,
                                    reinterpret_cast<uint8_t*>(enc_seg.data), &enc_len, true);
            enc_seg.size = enc_len;
            const char aes_m3u8[] = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:7\n"
                                    "#EXT-X-KEY:METHOD=AES-128,URI=\"k.key\"\n#EXTINF:1.0,\nseg0.ts\n#EXT-X-ENDLIST\n";
            const char drm_m3u8[] = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"k.key\"\n#EXTINF:1.0,\nseg0.ts\n";
            v20t::Files::http(F.aes_list, "application/vnd.apple.mpegurl", aes_m3u8, sizeof(aes_m3u8) - 1);
            v20t::Files::http(F.aes_key,  "application/octet-stream", key16, 16);
            v20t::Files::http(F.aes_seg,  "video/mp2t", enc_seg.data, enc_seg.size);
            v20t::Files::http(F.drm_list, "application/vnd.apple.mpegurl", drm_m3u8, sizeof(drm_m3u8) - 1);
            enc_seg.release();

            // 5b. HLS fMP4 / CMAF
            const char fmp4_m3u8[] = "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:2\n#EXT-X-MAP:URI=\"init.mp4\"\n"
                                     "#EXTINF:1.0,\nseg0.m4s\n#EXT-X-ENDLIST\n";
            v20t::Files::http(F.fmp4_list, "application/vnd.apple.mpegurl", fmp4_m3u8, sizeof(fmp4_m3u8) - 1);
            v20t::Files::http(F.fmp4_init, "video/mp4", fmp4_init.data, fmp4_init.size);
            v20t::Files::http(F.fmp4_seg0, "video/iso.segment", fmp4_seg0.data, fmp4_seg0.size);

            // 5c. HLS com faixa de audio separada (#EXT-X-MEDIA TYPE=AUDIO)
            const char sep_m[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Portugues\",LANGUAGE=\"pt\",DEFAULT=YES,URI=\"aud.m3u8\"\n"
                                 "#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=160x96,AUDIO=\"aud\"\nvid.m3u8\n";
            const char sep_v[] = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:1.0,\nvid0.ts\n#EXT-X-ENDLIST\n";
            const char sep_a[] = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:1.0,\naud0.aac\n#EXT-X-ENDLIST\n";
            size_t aac_chunk = aac_raw.size > 32768 ? bcast::adts_cut(reinterpret_cast<const uint8_t*>(aac_raw.data), 32768) : aac_raw.size;
            v20t::Files::http(F.sep_master,   "application/vnd.apple.mpegurl", sep_m, sizeof(sep_m) - 1);
            v20t::Files::http(F.sep_vid_list, "application/vnd.apple.mpegurl", sep_v, sizeof(sep_v) - 1);
            v20t::Files::http(F.sep_vid_seg,  "video/mp2t", vidonly.data, vidonly.size);
            v20t::Files::http(F.sep_aud_list, "application/vnd.apple.mpegurl", sep_a, sizeof(sep_a) - 1);
            v20t::Files::http(F.sep_aud_seg,  "audio/aac", aac_raw.data, aac_chunk);

            // 5d. Radio HLS (.m3u8)
            const char rh_m[] = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=128000\nmedia.m3u8\n";
            const char rh_i[] = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXTINF:2.0,\nseg0.aac\n#EXT-X-ENDLIST\n";
            v20t::Files::http(F.rad_hls_master, "application/vnd.apple.mpegurl", rh_m, sizeof(rh_m) - 1);
            v20t::Files::http(F.rad_hls_media,  "application/vnd.apple.mpegurl", rh_i, sizeof(rh_i) - 1);
            v20t::Files::http(F.rad_hls_seg,    "audio/aac", aac_raw.data, aac_chunk);

            static vnet::Bench B; static net::Stack S;
            const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x20};
            vnet::Router& R = B.dev.router;
            B.init(&net_clock, mac);
            S.attach(&B.nic);
            net_until(S, [&] { return S.up(); }, 200000);
            R.file_route = &v20t::Files::route;
            R.file_route_ctx = &F;
            static iptv::TvPlayer tvp;
            v20t::NullSink sink;
            tvp.set_sink(&sink);
            auto run_tv = [&](auto cond, uint64_t lim) {
                return net_until(S, [&] { tvp.poll(S, host_now_us()); return cond(); }, lim, 500);
            };

            // Teste HLS AES-128-CBC real
            tvp.play(S, "http://servidor.giraos.test/aes/index.m3u8", "Canal AES-128");
            bool aes_ok = run_tv([&] { return tvp.frames() >= 10 && sink.frames > 0; }, 12000000);
            CHECK(aes_ok && tvp.is_aes128() && tvp.frame_w() == 160 && tvp.frame_h() == 96,
                  "v20 TV HLS AES-128: busca chave, decifra CBC (IV=MEDIA-SEQUENCE) e toca video+audio");

            // Teste SAMPLE-AES continua recusado
            tvp.play(S, "http://servidor.giraos.test/drm/index.m3u8");
            CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000),
                  "v20 TV HLS SAMPLE-AES: DRM nao suportado recusado com clareza");

            // Teste HLS fMP4 / CMAF real
            sink.frames = 0;
            tvp.play(S, "http://servidor.giraos.test/fmp4/index.m3u8", "Canal fMP4");
            bool fmp4_ok = run_tv([&] { return tvp.frames() >= 10 && sink.frames > 0; }, 12000000);
            CHECK(fmp4_ok && tvp.is_fmp4() && tvp.frame_w() == 160 && tvp.frame_h() == 96,
                  "v20 TV HLS fMP4/CMAF: le init.mp4 (avcC+esds), demuxa moof/mdat e toca video+audio");

            // Teste HLS faixa de audio separada (#EXT-X-MEDIA TYPE=AUDIO)
            sink.frames = 0;
            tvp.play(S, "http://servidor.giraos.test/sep/master.m3u8", "Canal Audio Separado");
            bool sep_ok = run_tv([&] { return tvp.frames() >= 5 && sink.frames > 0; }, 12000000);
            CHECK(sep_ok && tvp.has_separate_audio() && tvp.frame_w() == 160,
                  "v20 TV HLS #EXT-X-MEDIA: video + faixa de audio separada reproduzidos juntos");
            tvp.stop(S); tvp.release();

            // Teste Radio HLS (.m3u8)
            static audio::RadioPlayer rp;
            v20t::NullSink rsink;
            rp.set_sink(&rsink);
            rp.play(S, "http://servidor.giraos.test/rad/master.m3u8", "Radio HLS Brasil");
            bool rh_ok = net_until(S, [&] { rp.poll(S, host_now_us()); return rp.state() == audio::RadioState::PLAYING && rsink.frames > 1000; }, 10000000, 500);
            CHECK(rh_ok && rp.is_hls() && kstd::streq(rp.codec(), "AAC"),
                  "v20 Radio HLS: lista mestra -> midia -> segmentos AAC reproduzidos");
            rp.stop(S);

            // Teste Radio HLS com criptografia AES-128-CBC
            kbuf rad_enc; rad_enc.reserve(aac_chunk + 32);
            size_t rad_enc_len = 0;
            uint8_t rad_iv[16]; bcast::hls_aes128_iv(1, rad_iv);
            crypto::AesCbc::encrypt(key16, 16, rad_iv, reinterpret_cast<const uint8_t*>(aac_raw.data), aac_chunk,
                                    reinterpret_cast<uint8_t*>(rad_enc.data), &rad_enc_len, true);
            rad_enc.size = rad_enc_len;
            const char ra_m3u8[] = "#EXTM3U\n#EXT-X-TARGETDURATION:2\n#EXT-X-MEDIA-SEQUENCE:1\n"
                                   "#EXT-X-KEY:METHOD=AES-128,URI=\"../aes/k.key\"\n#EXTINF:2.0,\naes0.aac\n#EXT-X-ENDLIST\n";
            v20t::Files::http(F.rad_hls_aes_list, "application/vnd.apple.mpegurl", ra_m3u8, sizeof(ra_m3u8) - 1);
            v20t::Files::http(F.rad_hls_aes_seg,  "audio/aac", rad_enc.data, rad_enc.size);
            rad_enc.release();
            rsink.frames = 0;
            rp.play(S, "http://servidor.giraos.test/rad/aes.m3u8", "Radio HLS AES-128");
            bool rha_ok = net_until(S, [&] { rp.poll(S, host_now_us()); return rp.state() == audio::RadioState::PLAYING && rsink.frames > 1000; }, 10000000, 500);
            CHECK(rha_ok && rp.is_hls() && rp.is_aes128() && kstd::streq(rp.codec(), "AAC"),
                  "v20 Radio HLS AES-128: chave + decifragem CBC + reproducao AAC");
            rp.stop(S);

            // Teste Radio Ogg Vorbis real (fixture ffmpeg)
            kbuf ogg_raw;
            if (host_read("v19/radio.ogg", ogg_raw)) {
                v20t::Files::http(F.rad_ogg, "audio/ogg", ogg_raw.data, ogg_raw.size);
                rsink.frames = 0;
                rp.play(S, "http://servidor.giraos.test/rad/vorbis.ogg", "Radio Ogg Vorbis");
                bool ogg_ok = net_until(S, [&] { rp.poll(S, host_now_us()); return rp.state() == audio::RadioState::PLAYING && rsink.frames > 1000; }, 10000000, 500);
                CHECK(ogg_ok && kstd::streq(rp.codec(), "Vorbis") && rp.sample_rate() == 44100,
                      "v20 Radio Ogg Vorbis: stream audio/ogg real decodificado pelo VorbisDecoder");
                rp.stop(S);
                ogg_raw.release();
            }

            // Teste Shell v2.0: wifi pmk, wifi fw, tv isdbt e bt
            {
                OmniFS sfs; BootInfo sbi{}; sfs.init(sbi, "x86_64", "sim");
                int dd = sfs.resolve("/disco", OmniFS::ROOT);
                int dfw = sfs.create(dd, "firmware", true, "");
                sfs.create_bin(dfw, "teste.ucode", false, "FWBLOB1234", 10);
                Settings sst{}; SystemStats sstats{};
                static Console scon; scon.clear();
                static Shell ssh;
                ShellContext sctx{}; sctx.fs = &sfs; sctx.info = &sbi; sctx.stats = &sstats; sctx.settings = &sst;
                ssh.init(sctx, &scon);
                ssh.execute("wifi pmk IEEE password");
                ssh.execute("wifi fw teste.ucode");
                ssh.execute("tv isdbt 32");
                ssh.execute("bt");
                bool has_pmk = false, has_fw = false, has_isdbt = false, has_bt = false;
                for (int32_t i = 0; i < scon.line_count(); ++i) {
                    Tone tt{}; const char* ln = scon.text_at(i, tt);
                    if (kstd::contains(ln, "f42c6fc52df0ebef")) has_pmk = true;
                    if (kstd::contains(ln, "10 bytes")) has_fw = true;
                    if (kstd::contains(ln, "581,143 MHz")) has_isdbt = true;
                    if (kstd::contains(ln, "SBC A2DP")) has_bt = true;
                }
                CHECK(has_pmk && has_fw && has_isdbt && has_bt,
                      "v20 Shell: wifi pmk, wifi fw, tv isdbt e bt integrados");
            }

            F.release();
        }
        ts_seg.release(); fmp4_init.release(); fmp4_seg0.release(); vidonly.release(); aac_raw.release();
    }
}

