#pragma once
// Testes EXTRAS dos drivers (novidades dos modulos fundidos em
// integrate-m1), no estilo do host_sim: CHECK(cond, msg) e printf sao
// fornecidos por quem inclui este arquivo. Nao substitui
// tests/drivers_tests.hpp (suite integrada da v2.1, que continua
// valendo); cobre so o que os modulos acrescentaram e foi fundido:
// manifesto fwverify (Pinned/verify/parse_manifest_line), scan_usb_one /
// scan_pci_list / check_radio / check_transport, combo Wi-Fi+BT,
// associacao WPA2 (wifiassoc), transporte HCI (bthci), utilitarios
// puros de TV/radio/bateria, Shell e Central adaptados as APIs da v2.1.
// Tudo roda com backends SIMULADOS; nenhum hardware fisico e tocado.
// O hash SHA-256 vem do parametro (crypto::Sha256::hash no harness).
#include "../arch/tv_cable.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/battery.hpp"
#include "../net/wifi_detect.hpp"
#include "../net/bt_detect.hpp"
#include "../net/wifi_bt_combo.hpp"
#include "../net/wifi_assoc.hpp"
#include "../net/bt_hci_transport.hpp"
#include "../net/fw_verify.hpp"
#include "../arch/bt_hci.hpp"
#include "../net/wpa2.hpp"
#include "../ui/shell_drivers.hpp"
#include "../ui/app_connect_drivers.hpp"

namespace drv_extra {

// ---- leitor de firmware em memoria (contrato de Reader da v2.1) ----
struct MemFile {
    const char* path;
    const uint8_t* data;
    size_t len;
};
struct MemStore {
    const MemFile* files;
    int n;
};
inline bool mem_read(void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out_len) {
    MemStore* s = static_cast<MemStore*>(ctx);
    for (int i = 0; i < s->n; ++i) {
        if (kstd::streq(s->files[i].path, path)) {
            if (s->files[i].len > cap) { *out_len = s->files[i].len; return false; }
            if (buf && s->files[i].len) memcpy(buf, s->files[i].data, s->files[i].len);
            *out_len = s->files[i].len;
            return true;
        }
    }
    *out_len = 0;
    return false;
}

// ---- escritor .ts em memoria (TV) ----
struct MemWriter {
    uint8_t buf[64 * 188];
    size_t len = 0;
};
inline bool mem_write(void* ctx, const uint8_t* data, size_t len) {
    MemWriter* w = static_cast<MemWriter*>(ctx);
    if (w->len + len > sizeof(w->buf)) return false;
    memcpy(w->buf + w->len, data, len);
    w->len += len;
    return true;
}

// ---- sink do Shell em memoria ----
struct MemSink {
    char lines[16][192];
    int n = 0;
};
inline void sink_line(void* ctx, const char* text, int) {
    MemSink* s = static_cast<MemSink*>(ctx);
    if (s->n < 16) kstd::strcpy_safe(s->lines[s->n++], text, sizeof(s->lines[0]));
}
inline bool sink_has(const MemSink& s, const char* sub) {
    for (int i = 0; i < s.n; ++i) if (kstd::contains(s.lines[i], sub)) return true;
    return false;
}

// ---- secao EIT sintetica (EN 300 468; MJD 40587 = 1970-01-01 00:00 UTC,
// hora 01:02:03, duracao 00:30:00, titulo "Teste", texto "Descricao") ----
inline size_t build_eit(uint8_t* sec) {
    uint8_t tmp[51];
    for (int i = 0; i < 51; ++i) tmp[i] = 0;
    tmp[0] = 0x4E; tmp[1] = 0x80; tmp[2] = 48;
    tmp[3] = 0x00; tmp[4] = 0x01;
    tmp[5] = 0xC1;
    tmp[6] = 0; tmp[7] = 0;
    tmp[8] = 0x00; tmp[9] = 0x01;
    tmp[10] = 0x00; tmp[11] = 0x01;
    tmp[12] = 0; tmp[13] = 0x4E;
    tmp[14] = 0x00; tmp[15] = 0x01;
    tmp[16] = 0x9E; tmp[17] = 0x8B;             // MJD 40587
    tmp[18] = 0x01; tmp[19] = 0x02; tmp[20] = 0x03;
    tmp[21] = 0x00; tmp[22] = 0x30; tmp[23] = 0x00;
    tmp[24] = 0xE0; tmp[25] = 21;
    tmp[26] = 0x4D; tmp[27] = 19;
    tmp[28] = 'p'; tmp[29] = 'o'; tmp[30] = 'r';
    tmp[31] = 5;
    tmp[32] = 'T'; tmp[33] = 'e'; tmp[34] = 's'; tmp[35] = 't'; tmp[36] = 'e';
    tmp[37] = 9;
    const char* txt = "Descricao";
    for (int i = 0; i < 9; ++i) tmp[38 + i] = static_cast<uint8_t>(txt[i]);
    for (int i = 0; i < 51; ++i) sec[i] = tmp[i];
    return 51;
}

void test_drivers_extra(fwverify::HashFn hash_fn) {
    printf("-- fw manifesto (Pinned/verify/parse) --\n");
    {
        CHECK(!fwverify::valid_name(""), "fw: nome vazio recusado");
        CHECK(!fwverify::valid_name("/absoluto.bin"), "fw: caminho absoluto recusado");
        CHECK(!fwverify::valid_name("../fuga.bin"), "fw: '..' recusado");
        CHECK(!fwverify::valid_name("sub/../fuga.bin"), "fw: '..' no meio recusado");
        CHECK(!fwverify::valid_name("a\\b.bin"), "fw: barra invertida recusada");
        CHECK(!fwverify::valid_name("a:b.bin"), "fw: ':' recusado");
        CHECK(fwverify::valid_name("intel/ibt-20-1-3.sfi"), "fw: subdiretorio valido aceito");
        char path[160] = "";
        CHECK(fwverify::join_path("/disco/firmware/", "intel/ibt-20-1-3.sfi", path, sizeof(path)) &&
              kstd::streq(path, "/disco/firmware/intel/ibt-20-1-3.sfi"), "fw: join_path monta caminho");
        CHECK(!fwverify::join_path("/disco/firmware/", "../fuga.bin", path, sizeof(path)), "fw: join_path recusa fuga");

        fwverify::Pinned m{};
        CHECK(fwverify::parse_manifest_line("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  3  teste.bin", m) &&
              m.has_sha && m.max_bytes == 3 && kstd::streq(m.name, "teste.bin"),
              "fw: manifesto com tamanho parseia");
        CHECK(fwverify::parse_manifest_line("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  teste.bin", m) &&
              m.has_sha && m.max_bytes == 0, "fw: manifesto sem tamanho parseia");
        CHECK(!fwverify::parse_manifest_line("# comentario", m), "fw: comentario ignorado");
        CHECK(!fwverify::parse_manifest_line("ba7816bf  teste.bin", m), "fw: hash curto recusado no manifesto");
        CHECK(!fwverify::parse_manifest_line("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad  ../fuga.bin", m),
              "fw: manifesto com fuga recusado");

        static const uint8_t blob[] = {'a', 'b', 'c'};
        static const MemFile files[] = {
            {"/disco/firmware/iwlwifi-cc-a0-46.ucode", blob, 3},
            {"/firmware/so-fallback.bin", blob, 3},
        };
        MemStore store{files, 2};
        fwverify::Reader reader{&store, mem_read};
        uint8_t scratch[8192];
        fwverify::Pinned pin{};
        kstd::strcpy_safe(pin.name, "iwlwifi-cc-a0-46.ucode", sizeof(pin.name));
        pin.has_sha = true;
        hash_fn(blob, 3, pin.sha256);
        fwverify::VerifyResult vr = fwverify::verify(pin, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::OK && vr.size_bytes == 3, "fw: blob correto com hash fixado aceito");
        pin.sha256[0] ^= 0xFF;
        vr = fwverify::verify(pin, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::HASH_MISMATCH, "fw: hash diferente recusado");
        pin.sha256[0] ^= 0xFF;
        fwverify::Pinned miss{};
        kstd::strcpy_safe(miss.name, "ausente.bin", sizeof(miss.name));
        miss.has_sha = true;
        hash_fn(blob, 3, miss.sha256);
        vr = fwverify::verify(miss, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::MISSING, "fw: arquivo ausente recusado");
        fwverify::Pinned unpin{};
        kstd::strcpy_safe(unpin.name, "iwlwifi-cc-a0-46.ucode", sizeof(unpin.name));
        vr = fwverify::verify(unpin, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::UNPINNED, "fw: sem hash fixado recusado");
        fwverify::Pinned big{};
        kstd::strcpy_safe(big.name, "iwlwifi-cc-a0-46.ucode", sizeof(big.name));
        big.has_sha = true;
        hash_fn(blob, 3, big.sha256);
        big.max_bytes = 2;
        vr = fwverify::verify(big, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::TOO_BIG, "fw: acima do max_bytes recusado");
        fwverify::Pinned fb{};
        kstd::strcpy_safe(fb.name, "so-fallback.bin", sizeof(fb.name));
        fb.has_sha = true;
        hash_fn(blob, 3, fb.sha256);
        vr = fwverify::verify(fb, &reader, hash_fn, scratch, sizeof(scratch));
        CHECK(vr.reason == fwverify::Reason::OK, "fw: fallback /firmware funciona");
        uint8_t tiny[2];
        vr = fwverify::verify(pin, &reader, hash_fn, tiny, sizeof(tiny));
        CHECK(vr.reason == fwverify::Reason::TOO_BIG, "fw: scratch menor que o arquivo recusado");
    }

    printf("-- Wi-Fi novo (scan_usb_one/scan_pci_list/check_radio) --\n");
    {
        wifidet::Device d{};
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d) && d.present && d.combo && d.chip,
              "wifi: PCI AX200 detectado como combo");
        CHECK(wifidet::scan_pci_one(0x1234, 0x5678, 0x02, 0x80, 0, 5, 0, d) && d.present && !d.chip && !d.combo,
              "wifi: PCI generico detectado sem chip/combo");
        CHECK(!wifidet::scan_pci_one(0x1234, 0x5678, 0x02, 0x00, 0, 0, 0, d), "wifi: PCI Ethernet nao e Wi-Fi");
        CHECK(wifidet::scan_usb_one(0x0BDA, 0x8179, d) && d.present, "wifi: USB RTL8188EUS detectado");
        CHECK(!wifidet::scan_usb_one(0x1234, 0x5678, d), "wifi: USB desconhecido nao detectado");
        uint16_t vids[3] = {0x8086, 0x10EC, 0x1234};
        uint16_t pids[3] = {0x2723, 0xB822, 0x5678};
        uint8_t clss[3] = {0x02, 0x02, 0x02};
        uint8_t subs[3] = {0x80, 0x80, 0x00};
        wifidet::Device list[8];
        CHECK(wifidet::scan_pci_list(vids, pids, clss, subs, 3, list, 8) == 2,
              "wifi: scan_pci_list encontra 2 Wi-Fi em 3 dispositivos");
        // check_firmware (API Status da v2.1) registra fw_reason/fw_size_bytes.
        static const uint8_t blob[] = {'a', 'b', 'c'};
        static const MemFile files[] = {{"/disco/firmware/iwlwifi-cc-a0-46.ucode", blob, 3}};
        MemStore store{files, 1};
        fwverify::Reader reader{&store, mem_read};
        uint8_t buf[8192];
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d), "wifi: AX200 para firmware");
        d.has_pinned_sha = true;
        hash_fn(blob, 3, d.pinned_sha256);
        // O firmware fixado na tabela tem '*' (curinga): o arquivo em disco
        // aqui usa o nome literal da tabela, como no MemStore acima.
        kstd::strcpy_safe(d.firmware, "iwlwifi-cc-a0-46.ucode", sizeof(d.firmware));
        CHECK(wifidet::check_firmware(d, &reader, hash_fn, buf, sizeof(buf)) == fwverify::Status::OK &&
              d.state == wifidet::State::READY && d.fw_reason == fwverify::Reason::OK && d.fw_size_bytes == 3,
              "wifi: firmware correto -> READY + fw_reason OK");
        CHECK(wifidet::check_radio(d, false) == wifidet::State::NO_RADIO,
              "wifi: READY sem driver de radio vira NO_RADIO (honesto)");
        CHECK(wifidet::check_radio(d, true) == wifidet::State::NO_RADIO,
              "wifi: check_radio nao regride NO_RADIO sem novo check");
    }

    printf("-- Bluetooth novo (scan_usb_one/check_transport) --\n");
    {
        btdet::Controller c{};
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, c) && c.present,
              "bt: USB Intel AX200 BT detectado");
        CHECK(kstd::streq(c.driver, "btusb/btintel"), "bt: driver AX200 BT = btusb/btintel");
        CHECK(btdet::scan_usb_one(0x1234, 0x5678, 0xE0, 0x01, 0x01, 0x00, 0x00, 0x00, c) && c.present && !c.chip,
              "bt: USB classe HCI generico detectado sem chip");
        CHECK(!btdet::scan_usb_one(0x1234, 0x5678, 0x09, 0x00, 0x00, 0x09, 0x00, 0x00, c),
              "bt: USB hub nao e Bluetooth");
        CHECK(btdet::scan_pci_one(0x1234, 0x5678, 0x0D, 0x11, c) && c.present,
              "bt: PCI classe 0D/11 generico detectado");
        static const uint8_t blob[] = {'a', 'b', 'c'};
        static const MemFile files[] = {{"/disco/firmware/intel/ibt-20-1-3.sfi", blob, 3}};
        MemStore store{files, 1};
        fwverify::Reader reader{&store, mem_read};
        uint8_t buf[8192];
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, c), "bt: AX200 BT para firmware");
        c.has_pinned_sha = true;
        hash_fn(blob, 3, c.pinned_sha256);
        CHECK(btdet::check_firmware(c, &reader, hash_fn, buf, sizeof(buf)) == fwverify::Status::OK &&
              c.state == btdet::State::READY && c.fw_reason == fwverify::Reason::OK,
              "bt: firmware correto -> READY + fw_reason OK");
        CHECK(btdet::check_transport(c, false) == btdet::State::NO_TRANSPORT,
              "bt: READY sem transporte vira NO_TRANSPORT (honesto)");
        // Hash errado -> FIRMWARE_CORRUPT (vocabulario da v2.1; o modulo
        // chamava de FIRMWARE_BAD — ver DECISOES.md).
        c.has_pinned_sha = true;
        c.pinned_sha256[0] = 0x00;
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, c), "bt: AX200 BT para hash errado");
        c.has_pinned_sha = true;
        c.pinned_sha256[0] = 0x00;
        CHECK(btdet::check_firmware(c, &reader, hash_fn, buf, sizeof(buf)) == fwverify::Status::HASH_MISMATCH &&
              c.state == btdet::State::FIRMWARE_CORRUPT, "bt: hash errado -> FIRMWARE_CORRUPT");
    }

    printf("-- Combo Wi-Fi+BT --\n");
    {
        wifidet::Device w{};
        btdet::Controller b{};
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, w), "combo: lado Wi-Fi AX200");
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, b), "combo: lado BT AX200");
        combo::Pair p{};
        CHECK(combo::pair_from_chip(w, b, p) && p.paired, "combo: AX200 casa pelo token de modelo");
        CHECK(kstd::streq(p.family, "Intel Wi-Fi 6 AX200"), "combo: familia vem do lado Wi-Fi");
        CHECK(kstd::streq(combo::pair_state_name(p), "detectado"), "combo: estado agregado 'detectado'");
        CHECK(combo::pair_explicit(w, b, p) && p.paired, "combo: correlacao explicita casa o par");
        wifidet::Device w3{};
        btdet::Controller b3{};
        CHECK(wifidet::scan_pci_one(0x10EC, 0xB822, 0x02, 0x80, 0, 3, 0, w3), "combo: lado Wi-Fi RTL8822BE");
        CHECK(btdet::scan_usb_one(0x0BDA, 0x8771, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, b3), "combo: lado BT RTL8761B");
        CHECK(!combo::pair_from_chip(w3, b3, p), "combo: RTL8822BE/RTL8761B nao casam sozinhos");
        CHECK(combo::pair_explicit(w3, b3, p) && p.paired, "combo: RTL casa por correlacao explicita");
        wifidet::Device w2{};
        CHECK(!combo::pair_explicit(w2, b, p), "combo: lado Wi-Fi ausente nao casa");
        w.state = wifidet::State::FIRMWARE_MISSING;
        b.state = btdet::State::READY;
        CHECK(combo::pair_explicit(w, b, p) && kstd::streq(combo::pair_state_name(p), "firmware pendente"),
              "combo: firmware pendente vence no agregado");
    }

    printf("-- Associacao Wi-Fi (WPA2) --\n");
    {
        wifidet::Device d{};
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d), "assoc: dispositivo AX200");
        d.state = wifidet::State::READY;
        wifiassoc::FakeRadio fake{};
        wifiassoc::RadioBackend be = fake.backend();
        wifiassoc::Associator a{};
        a.bind(&d, &be);
        CHECK(a.scan(), "assoc: varredura ok");
        CHECK(a.networks() == 2, "assoc: 2 redes encontradas");
        CHECK(kstd::streq(a.network(0).ssid, "Casa-5G"), "assoc: rede mais forte primeiro (Casa-5G)");
        CHECK(a.network(0).rssi_dbm == -42, "assoc: RSSI -42 dBm");
        CHECK(kstd::streq(wifiassoc::security_name(a.network(0)), "WPA2"), "assoc: Casa-5G = WPA2");
        CHECK(kstd::streq(wifiassoc::security_name(a.network(1)), "aberta"), "assoc: GiraOS-Aberta = aberta");
        CHECK(!a.select("Rede-Inexistente"), "assoc: SSID fora da varredura recusado");
        CHECK(a.select("GiraOS-Aberta"), "assoc: seleciona rede aberta");
        CHECK(a.connect(nullptr), "assoc: rede aberta conecta sem senha");
        CHECK(a.connected(), "assoc: estado CONNECTED na rede aberta");
        a.disconnect();
        CHECK(a.state() == wifiassoc::AssocState::IDLE, "assoc: disconnect volta a IDLE");

        CHECK(a.scan(), "assoc: segunda varredura ok");
        CHECK(a.select("Casa-5G"), "assoc: seleciona Casa-5G");
        uint8_t sta_mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xAA};
        uint8_t snonce[32];
        for (int i = 0; i < 32; ++i) snonce[i] = static_cast<uint8_t>(0x10 + i);
        a.set_identity(sta_mac, snonce);
        uint8_t m1[99] = {};
        m1[0] = 0x01; m1[1] = 0x03;
        m1[2] = 0x00; m1[3] = 95;
        m1[4] = 0x02;
        m1[5] = 0x00; m1[6] = 0x88;
        m1[7] = 0x00; m1[8] = 16;
        m1[16] = 0x01;
        for (int i = 0; i < 32; ++i) m1[17 + i] = static_cast<uint8_t>(0xA0 + i);
        for (size_t i = 0; i < sizeof(m1); ++i) fake.pending_m1[i] = m1[i];
        fake.pending_m1_len = sizeof(m1);
        CHECK(a.connect("senha-teste-123"), "assoc: connect() WPA2 inicia e processa Msg 1");
        CHECK(fake.last_sent_len == 99, "assoc: Msg 2 enviada (99 bytes)");
        CHECK(a.state() == wifiassoc::AssocState::HANDSHAKE, "assoc: em HANDSHAKE apos Msg 1");
        uint8_t m3[99] = {};
        m3[0] = 0x01; m3[1] = 0x03;
        m3[2] = 0x00; m3[3] = 95;
        m3[4] = 0x02;
        // key-info 0x03C8 = PAIRWISE|INSTALL|ACK|MIC|SECURE (desc ver 0):
        // process_msg3 exige exatamente esses 5 bits (net/wpa2.hpp:445).
        // (Nao confundir com a Msg 4 do proprio codigo, que usa
        // KI_DESC_VER_HMAC_SHA1|KI_PAIRWISE|KI_MIC|KI_SECURE = 0x030A.)
        m3[5] = 0x03; m3[6] = 0xC8;
        m3[7] = 0x00; m3[8] = 16;
        m3[16] = 0x02;
        for (int i = 0; i < 32; ++i) m3[17 + i] = static_cast<uint8_t>(0xA0 + i);
        m3[97] = 0x00; m3[98] = 0x00;
        uint8_t mic[20];
        wpa2::hmac_sha1(a.ptk_for_test().kck, 16, m3, 99, mic);
        for (int i = 0; i < 16; ++i) m3[81 + i] = mic[i];
        for (size_t i = 0; i < sizeof(m3); ++i) fake.pending_m3[i] = m3[i];
        fake.pending_m3_len = sizeof(m3);
        CHECK(a.pump_handshake(), "assoc: pump() processa Msg 3");
        CHECK(a.connected(), "assoc: CONNECTED apos Msg 3 com MIC valido");
        CHECK(fake.last_sent_len == 99, "assoc: Msg 4 enviada (99 bytes)");
        a.disconnect();
        CHECK(a.scan() && a.select("Casa-5G"), "assoc: rescan para o teste de MIC invalida");
        a.set_identity(sta_mac, snonce);
        for (size_t i = 0; i < sizeof(m1); ++i) fake.pending_m1[i] = m1[i];
        fake.pending_m1_len = sizeof(m1);
        fake.eapol_step = 0;
        CHECK(a.connect("senha-teste-123"), "assoc: segundo connect() ok");
        m3[81] ^= 0xFF;
        for (size_t i = 0; i < sizeof(m3); ++i) fake.pending_m3[i] = m3[i];
        fake.pending_m3_len = sizeof(m3);
        const uint32_t junk_before = a.eapol_junk();
        CHECK(a.pump_handshake() && !a.connected(), "assoc: Msg 3 com MIC invalida recusada sem conectar (anti-DoS)");
        CHECK(a.state() == wifiassoc::AssocState::HANDSHAKE && a.eapol_junk() > junk_before, "assoc: recupera em HANDSHAKE e contabiliza quadro forjado");
        a.disconnect();
        CHECK(a.scan() && a.select("Casa-5G"), "assoc: rescan para o teste sem identidade");
        wifiassoc::Associator b{};
        b.bind(&d, &be);
        CHECK(b.scan() && b.select("Casa-5G"), "assoc: segundo associator varre e seleciona");
        CHECK(!b.connect("senha-teste-123"), "assoc: sem identidade, WPA2 recusa");
    }

    printf("-- Transporte HCI Bluetooth --\n");
    {
        btdet::Controller c{};
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, c), "hci: controlador AX200 BT");
        c.state = btdet::State::READY;
        bthci::FakeUsb fake{};
        bthci::UsbHciIo io = fake.io();
        bthci::Transport t{};
        t.bind(&c, &io);
        CHECK(t.start(), "hci: start() envia Reset");
        CHECK(fake.last_cmd_len == 3 && fake.last_cmd[0] == 0x03 && fake.last_cmd[1] == 0x0C,
              "hci: Reset = opcode 0x0C03 (3 bytes, sem byte H4)");
        CHECK(t.pump(), "hci: pump() processa Command Complete do Reset");
        CHECK(t.state() == bthci::TransportState::READING_VERSION, "hci: apos Reset, le versao");
        CHECK(t.pump(), "hci: pump() processa Read Local Version");
        CHECK(t.hci().hci_version() == 12, "hci: versao HCI 5.3 (12)");
        CHECK(t.hci().manufacturer() == 0x0002, "hci: fabricante 0x0002");
        CHECK(t.state() == bthci::TransportState::READING_ADDR, "hci: apos versao, le endereco");
        CHECK(t.pump(), "hci: pump() processa Read BD_ADDR");
        CHECK(t.ready(), "hci: transporte READY");
        CHECK(t.hci().has_bd_addr(), "hci: BD_ADDR recebido");
        CHECK(c.has_addr && c.hci_version == 12, "hci: controlador atualizado com BD_ADDR e versao");
        char addr[18] = "";
        bt::format_bdaddr(c.bd_addr, addr);
        CHECK(kstd::streq(addr, "00:11:22:33:44:55"), "hci: BD_ADDR 00:11:22:33:44:55");
        CHECK(t.set_discoverable(true), "hci: Write Scan Enable enviado");
        CHECK(t.pump(), "hci: pump() sem eventos em READY e no-op");
    }

    printf("-- TV: utilitarios puros + Manager v2.1 --\n");
    {
        CHECK(tvcable::freq_valid(tvcable::Kind::DVB_C, 559000), "tv: 559 MHz valido no cabo");
        CHECK(!tvcable::freq_valid(tvcable::Kind::DVB_C, 46000), "tv: 46 MHz fora do cabo");
        CHECK(!tvcable::freq_valid(tvcable::Kind::DVB_C, 1002001), "tv: 1002 MHz+ fora do cabo");
        CHECK(tvcable::freq_valid(tvcable::Kind::ISDB_T, 473143), "tv: canal 14 ISDB-T valido");
        CHECK(!tvcable::freq_valid(tvcable::Kind::ISDB_T, 400000), "tv: 400 MHz fora do ISDB-T");
        CHECK(kstd::streq(tvcable::qam_name(tvcable::Qam::QAM64), "QAM64"), "tv: qam_name QAM64");
        uint32_t y = 0, mo = 0, dd = 0;
        CHECK(tvcable::mjd_to_ymd(58849, y, mo, dd) && y == 2020 && mo == 1 && dd == 1, "tv: MJD 58849 = 2020-01-01");
        CHECK(tvcable::mjd_to_ymd(40587, y, mo, dd) && y == 1970 && mo == 1 && dd == 1, "tv: MJD 40587 = 1970-01-01");
        CHECK(!tvcable::mjd_to_ymd(0, y, mo, dd), "tv: MJD 0 invalido");
        CHECK(tvcable::bcd_to_bin(0x59) == 59 && tvcable::bcd_valid(0x59) && !tvcable::bcd_valid(0x5A),
              "tv: BCD 0x59 = 59, 0x5A invalido");
        char txt[32] = "";
        const uint8_t raw[] = {'A', 0x01, 'B', 0x00, 'C'};
        tvcable::eit_copy_text(raw, sizeof(raw), txt, sizeof(txt));
        CHECK(kstd::streq(txt, "ABC"), "tv: eit_copy_text descarta controles");
        uint8_t sec[64];
        size_t slen = build_eit(sec);
        tvcable::EitEvent ev{};
        CHECK(tvcable::parse_eit(sec, slen, ev) && ev.service_id == 1 && ev.event_id == 1 &&
              ev.start_unix == 3723 && ev.duration_s == 1800 &&
              kstd::streq(ev.title, "Teste") && kstd::streq(ev.text, "Descricao"),
              "tv: parse_eit da v2.1 le o evento sintetico");
        uint8_t pkt[188] = {};
        pkt[0] = 0x47;
        CHECK(tvcable::ts_packet_valid(pkt, sizeof(pkt)), "tv: pacote TS com sync 0x47 valido");
        pkt[0] = 0x00;
        CHECK(!tvcable::ts_packet_valid(pkt, sizeof(pkt)), "tv: pacote sem sync invalido");
        tvcable::TunerDevice d{};
        CHECK(tvcable::detect_usb(0x187F, 0x0201, d) && d.present && d.kind == tvcable::Kind::ISDB_T,
              "tv: USB Siano detectado como ISDB-T (sobrecarga vid/pid)");
        CHECK(tvcable::detect_usb(0x0BDA, 0x2838, d) && d.present && d.kind == tvcable::Kind::DVB_T,
              "tv: USB RTL2832U detectado como DVB_T");
        CHECK(!tvcable::detect_usb(0x1234, 0x5678, d) && !d.present, "tv: USB desconhecido nao detectado");
        tvcable::TunerDevice dev{};
        CHECK(tvcable::detect_pci(0x14F1, 0x8852, 0x04, 0x00, dev), "tv: dispositivo para o Manager");
        tvcable::FakeTuner ft{};
        tvcable::Manager mgr{};
        mgr.attach(dev, &ft);
        CHECK(mgr.present(), "tv: Manager presente apos attach");
        CHECK(mgr.tune_freq(600000) && mgr.tuned() && mgr.freq_khz() == 600000, "tv: tune_freq guarda frequencia");
        int n = mgr.scan(tvcable::CABLE_MIN_KHZ, tvcable::CABLE_MAX_KHZ, 8000, 50);
        CHECK(n > 0 && mgr.channels_count() == n && mgr.channel(0) != nullptr, "tv: scan encontra canais");
        tvcable::Channel ch{};
        ch.number = 7; ch.freq_khz = 600000; ch.kind = tvcable::Kind::DVB_C;
        MemWriter w{};
        tvcable::TsWriter tw{&w, mem_write};
        CHECK(mgr.rec.start(tw, "rec.ts", ch, 1000000), "tv: Recorder inicia");
        uint8_t tsbuf[188];
        CHECK(ft.read_ts(tsbuf, sizeof(tsbuf)) == 188 && tvcable::ts_packet_valid(tsbuf, sizeof(tsbuf)),
              "tv: FakeTuner gera pacote TS valido");
        CHECK(mgr.rec.feed(tsbuf, sizeof(tsbuf)), "tv: Recorder alimenta pacote");
        tvcable::RecordingMeta meta = mgr.rec.stop(1000060);
        CHECK(meta.complete && meta.duration_s == 60 && meta.packets == 1, "tv: Recorder para com 60 s e 1 pacote");
    }

    printf("-- Radio: utilitarios puros + Manager v2.1 --\n");
    {
        CHECK(radiofm::round_freq(radiofm::Band::FM, 88950) == 88900, "radio: FM arredonda para o passo de 100 kHz");
        CHECK(radiofm::round_freq(radiofm::Band::FM, 75999) == 0, "radio: FM abaixo de 76 MHz invalido");
        CHECK(radiofm::round_freq(radiofm::Band::AM, 1005) == 1000, "radio: AM arredonda para o passo de 10 kHz");
        CHECK(!radiofm::freq_valid(radiofm::Band::AM, 1710), "radio: AM acima de 1700 kHz invalido");
        CHECK(radiofm::freq_valid(radiofm::Band::FM, 87500), "radio: FM 87,5 MHz valido");
        radiofm::RadioDevice d{};
        CHECK(radiofm::detect_usb(0x10C4, 0x818A, d) && d.present, "radio: USB Si470x detectado");
        CHECK(radiofm::detect_usb(0x0BDA, 0x2838, d) && d.present, "radio: USB RTL2832U (SDR) aceito como radio");
        CHECK(!radiofm::detect_usb(0x1234, 0x5678, d), "radio: USB desconhecido nao detectado");
        radiofm::FakeRadio fr{};
        radiofm::Manager rm{};
        rm.attach(&fr);
        CHECK(rm.present(), "radio: Manager presente apos attach");
        CHECK(!rm.tune(radiofm::Band::FM, 200000), "radio: FM fora da faixa recusa");
        CHECK(rm.tune(radiofm::Band::FM, 87500) && rm.tuned() && rm.signal() >= 90 && rm.stereo(),
              "radio: FM 87,5 MHz com sinal >= 90 e estereo");
        rm.poll_rds();
        CHECK(radiofm::rds_ps_complete(rm.rds) && kstd::contains(rm.current().name, "Gira FM"),
              "radio: RDS completo apos poll (Gira FM)");
        radiofm::Station found[8];
        CHECK(rm.scan(radiofm::Band::FM, 50, found, 8) == 3, "radio: scan FM encontra 3 estacoes");
        CHECK(rm.presets.save(0, rm.current()), "radio: preset 0 salvo");
        const radiofm::Station* s = rm.presets.recall(0);
        CHECK(s && s->freq_khz == 87500, "radio: preset 0 carregado");
        CHECK(!rm.presets.save(12, rm.current()), "radio: preset 12 invalido recusado");
    }

    printf("-- Bateria: quimica + Manager v2.1 --\n");
    {
        CHECK(kstd::streq(battery::chemistry_name(6), "Li-Ion"), "bateria: quimica 6 = Li-Ion");
        CHECK(kstd::streq(battery::chemistry_name(1), "outra"), "bateria: quimica 1 = outra");
        CHECK(kstd::streq(battery::chemistry_name(99), "desconhecida"), "bateria: quimica invalida = desconhecida");
        battery::FakeBattery fb{};
        fb.configure(80, false, false, 50000, 11400, 180);
        battery::Manager bm{};
        battery::SaverHooks hooks{};
        bm.set_hooks(hooks);
        bm.update(fb.tick(0), 0);
        CHECK(bm.reading().pct == 80 && bm.reading().has_battery, "bateria: leitura 80% do FakeBattery");
        CHECK(bm.reading().minutes_left == battery::minutes_from_power(80, 50000, -1200, 11400, false) &&
              bm.reading().minutes_left > 0, "bateria: autonomia coerente com minutes_from_power");
        CHECK(bm.reading().estimate_method == 1, "bateria: estimativa por potencia");
    }

    printf("-- Shell (comandos adaptados a v2.1) --\n");
    {
        MemSink sink{};
        shelldrv::LineSink out{&sink, &sink_line};
        tvcable::TunerDevice dev{};
        CHECK(tvcable::detect_pci(0x14F1, 0x8852, 0x04, 0x00, dev), "shell: sintonizador para o teste");
        tvcable::FakeTuner fake{};
        tvcable::Manager tv{};
        tv.attach(dev, &fake);
        char* argv1[] = {const_cast<char*>("tv"), const_cast<char*>("cabo"), const_cast<char*>("559")};
        shelldrv::cmd_tv_cable(tv, 3, argv1, out);
        CHECK(sink_has(sink, "Sintonizado em 559 MHz"), "shell: 'tv cabo 559' sintoniza");
        sink.n = 0;
        char* argv2[] = {const_cast<char*>("tv"), const_cast<char*>("cabo"), const_cast<char*>("10")};
        shelldrv::cmd_tv_cable(tv, 3, argv2, out);
        CHECK(sink_has(sink, "uso: tv cabo"), "shell: frequencia fora da faixa mostra uso");
        sink.n = 0;
        char* argv3[] = {const_cast<char*>("tv"), const_cast<char*>("cabo"), const_cast<char*>("scan")};
        shelldrv::cmd_tv_cable(tv, 3, argv3, out);
        CHECK(sink_has(sink, "canal(is) encontrado"), "shell: 'tv cabo scan' relata canais");
        sink.n = 0;
        char* argv4[] = {const_cast<char*>("tv"), const_cast<char*>("cabo"), const_cast<char*>("epg")};
        shelldrv::cmd_tv_cable(tv, 3, argv4, out);
        CHECK(sink_has(sink, "EPG"), "shell: 'tv cabo epg' responde com a situacao do EPG");

        radiofm::FakeRadio fradio{};
        radiofm::Manager fm{};
        fm.attach(&fradio);
        sink.n = 0;
        char* argv5[] = {const_cast<char*>("radio"), const_cast<char*>("fm"), const_cast<char*>("88.9")};
        shelldrv::cmd_radio_fm(fm, 3, argv5, out);
        CHECK(sink_has(sink, "uso: radio fm"), "shell: 'radio fm 88.9' (decimal) mostra uso");
        sink.n = 0;
        char* argv6[] = {const_cast<char*>("radio"), const_cast<char*>("fm"), const_cast<char*>("scan")};
        shelldrv::cmd_radio_fm(fm, 3, argv6, out);
        CHECK(sink_has(sink, "3 estacao"), "shell: 'radio fm scan' encontra 3 estacoes");
        sink.n = 0;
        char* argv7[] = {const_cast<char*>("radio"), const_cast<char*>("fm"), const_cast<char*>("89")};
        shelldrv::cmd_radio_fm(fm, 3, argv7, out);
        CHECK(sink_has(sink, "Sintonizado"), "shell: 'radio fm 89' sintoniza");
        sink.n = 0;
        char* argv8[] = {const_cast<char*>("radio"), const_cast<char*>("fm"), const_cast<char*>("salvar"), const_cast<char*>("0")};
        shelldrv::cmd_radio_fm(fm, 4, argv8, out);
        CHECK(sink_has(sink, "Preset salvo"), "shell: 'radio fm salvar 0' salva preset");
        sink.n = 0;
        char* argv9[] = {const_cast<char*>("radio"), const_cast<char*>("fm"), const_cast<char*>("preset"), const_cast<char*>("0")};
        shelldrv::cmd_radio_fm(fm, 4, argv9, out);
        CHECK(sink_has(sink, "Preset sintonizado"), "shell: 'radio fm preset 0' sintoniza preset");

        battery::Manager bm{};
        battery::SaverHooks hooks{};
        bm.set_hooks(hooks);
        battery::FakeBattery fb{};
        fb.configure(80, false, false, 50000, 11400, 180);
        bm.update(fb.tick(0), 0);
        sink.n = 0;
        char* argv10[] = {const_cast<char*>("bateria")};
        shelldrv::cmd_battery(bm, 1, argv10, out);
        CHECK(sink_has(sink, "80%"), "shell: 'bateria' mostra 80%");
        sink.n = 0;
        char* argv11[] = {const_cast<char*>("bateria"), const_cast<char*>("estimativa")};
        shelldrv::cmd_battery(bm, 2, argv11, out);
        CHECK(sink_has(sink, "min"), "shell: 'bateria estimativa' mostra minutos");
    }

    printf("-- Central de Conectividade (modelo adaptado a v2.1) --\n");
    {
        battery::Manager bm{};
        battery::SaverHooks hooks{};
        bm.set_hooks(hooks);
        battery::FakeBattery fb{};
        fb.configure(80, false, false, 50000, 11400, 180);
        bm.update(fb.tick(0), 0);
        connectui::TabModel t = connectui::battery_tab(bm);
        CHECK(t.n >= 5, "connect: aba Bateria tem linhas");
        bool has_carga = false, has_autonomia = false;
        for (int i = 0; i < t.n; ++i) {
            if (kstd::streq(t.lines[i].label, "Carga")) has_carga = true;
            if (kstd::streq(t.lines[i].label, "Autonomia")) has_autonomia = true;
        }
        CHECK(has_carga && has_autonomia, "connect: aba Bateria mostra carga e autonomia");

        wifidet::Device d{};
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d), "connect: Wi-Fi para o modelo");
        d.state = wifidet::State::NO_RADIO;
        t = connectui::wifi_tab(d, 2, 0);
        bool has_aviso = false;
        for (int i = 0; i < t.n; ++i)
            if (kstd::contains(t.lines[i].value, "sem driver de radio")) has_aviso = true;
        CHECK(has_aviso, "connect: aba Wi-Fi avisa 'sem driver de radio' em NO_RADIO");

        btdet::Controller c{};
        CHECK(btdet::scan_usb_one(0x8087, 0x0029, 0xE0, 0x01, 0x01, 0xE0, 0x01, 0x01, c), "connect: BT para o modelo");
        c.state = btdet::State::READY;
        c.has_addr = true;
        c.bd_addr[0] = 0x55; c.bd_addr[1] = 0x44; c.bd_addr[2] = 0x33; c.bd_addr[3] = 0x22; c.bd_addr[4] = 0x11; c.bd_addr[5] = 0x00;
        t = connectui::bt_tab(c, 1);
        bool has_addr = false, has_pareamento = false;
        for (int i = 0; i < t.n; ++i) {
            if (kstd::contains(t.lines[i].value, "00:11:22:33:44:55")) has_addr = true;
            // [v2.2] SSP agora existe: sem gerente ligado a aba mostra
            // "SSP disponivel (gerente nao ligado)" — a v2.1 mostrava
            // "pareamento nao disponivel" porque o SSP nao existia.
            if (kstd::contains(t.lines[i].value, "SSP disponivel")) has_pareamento = true;
        }
        CHECK(has_addr && has_pareamento, "connect: aba BT mostra endereco e 'SSP disponivel'");

        radiofm::FakeRadio fradio{};
        radiofm::Manager fm{};
        fm.attach(&fradio);
        fm.tune(radiofm::Band::FM, 87500);
        fm.poll_rds();
        t = connectui::radio_tab(fm);
        bool has_rds = false;
        for (int i = 0; i < t.n; ++i)
            if (kstd::streq(t.lines[i].label, "RDS")) has_rds = true;
        CHECK(has_rds, "connect: aba Radio mostra RDS");

        tvcable::TunerDevice tdev{};
        CHECK(tvcable::detect_pci(0x14F1, 0x8852, 0x04, 0x00, tdev), "connect: TV para o modelo");
        tvcable::FakeTuner ftuner{};
        tvcable::Manager tv{};
        tv.attach(tdev, &ftuner);
        tv.tune_freq(559000);
        t = connectui::tv_tab(tv);
        CHECK(t.n >= 4, "connect: aba TV tem linhas");
    }
}

} // namespace drv_extra
