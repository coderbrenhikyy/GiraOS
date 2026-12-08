// Testes dos drivers com deteccao automatica (arch/tv_cable.hpp,
// arch/radio_fm.hpp, arch/battery.hpp, net/wifi_detect.hpp,
// net/bt_detect.hpp, net/fw_verify.hpp), no estilo do host_sim:
// CHECK(cond, msg) e printf sao fornecidos por quem inclui este arquivo
// (run_drivers_tests.cpp). Tudo roda com backends SIMULADOS.
//
// Regras destes testes:
//   - NENHUM valor esperado fixo de hardware real: so invariantes e valores
//     dos proprios backends simulados (deterministicos, documentados nos
//     headers) e vetores publicados (SHA-256 "abc", EIT construido aqui).
//   - A deteccao real (PCI/USB) so e validada com registros sinteticos de
//     IDs conhecidos da tabela wdb; hardware ausente degrada para SKIP
//     documentado e NUNCA falha por dado ausente — nao ha como testar
//     hardware fisico no host, e isso esta registrado em INTEGRACAO.md §6.
#include "../arch/tv_cable.hpp"
#include "../arch/radio_fm.hpp"
#include "../arch/battery.hpp"
#include "../net/wifi_detect.hpp"
#include "../net/bt_detect.hpp"
#include "../net/fw_verify.hpp"

namespace drv_t {

// ---- leitor de firmware em memoria (substitui o OmniFS nos testes) ----
struct MemFile {
    const char* path;
    const uint8_t* data;
    size_t len;
};
struct MemStore {
    const MemFile* files;
    int n;
};
bool mem_read(void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out_len) {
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

// ---- ganchos de economia capturados (bateria) ----
uint32_t g_hook_hz = 0;
uint8_t  g_hook_brightness = 0;
bool     g_hook_notified = false;
void hook_hz(void*, uint32_t hz) { g_hook_hz = hz; }
void hook_brightness(void*, uint8_t pct) { g_hook_brightness = pct; }
void hook_notify(void*, const char*) { g_hook_notified = true; }

// ---- escritor .ts em memoria (TV) ----
struct MemWriter {
    uint8_t buf[64 * 188];
    size_t  len = 0;
};
bool mem_write(void* ctx, const uint8_t* data, size_t len) {
    MemWriter* w = static_cast<MemWriter*>(ctx);
    if (w->len + len > sizeof(w->buf)) return false;
    memcpy(w->buf + w->len, data, len);
    w->len += len;
    return true;
}

// ---- construtor de secao EIT sintetica (EN 300 468) ----
// MJD 40587 = 1970-01-01 00:00 UTC; hora 01:02:03; duracao 00:30:00;
// titulo "Teste", texto "Descricao". Total 51 bytes, section_length 48.
size_t build_eit(uint8_t* sec) {
    uint8_t tmp[51];
    for (int i = 0; i < 51; ++i) tmp[i] = 0;
    tmp[0] = 0x4E; tmp[1] = 0x80; tmp[2] = 48;
    tmp[3] = 0x00; tmp[4] = 0x01;               // service_id 1
    tmp[5] = 0xC1;                              // versao 0, current
    tmp[6] = 0; tmp[7] = 0;                     // section / last_section
    tmp[8] = 0x00; tmp[9] = 0x01;               // transport_stream_id
    tmp[10] = 0x00; tmp[11] = 0x01;             // original_network_id
    tmp[12] = 0; tmp[13] = 0x4E;                // segment_last, last_table_id
    tmp[14] = 0x00; tmp[15] = 0x01;             // event_id 1
    tmp[16] = 0x9E; tmp[17] = 0x8B;             // MJD 40587
    tmp[18] = 0x01; tmp[19] = 0x02; tmp[20] = 0x03;  // 01:02:03 BCD
    tmp[21] = 0x00; tmp[22] = 0x30; tmp[23] = 0x00;  // 00:30:00 BCD
    tmp[24] = 0xE0; tmp[25] = 21;               // descritores: 21 bytes
    tmp[26] = 0x4D; tmp[27] = 19;               // short event descriptor
    tmp[28] = 'p'; tmp[29] = 'o'; tmp[30] = 'r';
    tmp[31] = 5;                                // nome: 5 letras
    tmp[32] = 'T'; tmp[33] = 'e'; tmp[34] = 's'; tmp[35] = 't'; tmp[36] = 'e';
    tmp[37] = 9;                                // texto: 9 letras
    const char* txt = "Descricao";
    for (int i = 0; i < 9; ++i) tmp[38 + i] = static_cast<uint8_t>(txt[i]);
    // bytes 47..50: CRC (o parser nao valida CRC; zeros de proposito)
    for (int i = 0; i < 51; ++i) sec[i] = tmp[i];
    return 51;
}

[[maybe_unused]] bool sha256_eq(const uint8_t a[32], const uint8_t b[32]) {  // v2.1: helper sem uso no host_sim (usado no harness standalone)
    for (int i = 0; i < 32; ++i) if (a[i] != b[i]) return false;
    return true;
}

} // namespace drv_t

void test_drivers(fwverify::Sha256Fn sha256) {
    using namespace drv_t;
    printf("-- Drivers: firmware, Wi-Fi, Bluetooth, TV a cabo, radio FM/AM, bateria\n");

    // ============================================ fw_verify
    {
        static const uint8_t kBlob[] = "firmware-simulado-para-teste";
        uint8_t digest[32];
        sha256(kBlob, sizeof(kBlob) - 1, digest);
        static const MemFile kFiles[] = {
            {"/disco/firmware/iwlwifi-test.ucode", kBlob, sizeof(kBlob) - 1},
            {"/firmware/so-fallback.bin", kBlob, sizeof(kBlob) - 1},
            {"/disco/firmware/vazio.bin", kBlob, 0},
            {"/disco/firmware/grande.bin", kBlob, sizeof(kBlob) - 1},
        };
        MemStore store{kFiles, 4};
        fwverify::Reader reader{&store, mem_read};
        uint8_t buf[256];
        size_t got = 0;
        char tried[160];

        CHECK(fwverify::name_ok("iwlwifi-ty-a0-gf-a0-70.ucode"), "fw: nome simples aceito");
        CHECK(!fwverify::name_ok("../etc/passwd") && !fwverify::name_ok("/absoluto.bin") &&
                  !fwverify::name_ok("a/../../b.bin") && !fwverify::name_ok(""),
              "fw: nome com '..', absoluto ou vazio recusado antes de ler");
        CHECK(fwverify::name_ok("intel/ibt-0041-0041.sfi") &&
                  fwverify::name_ok("rtw88/rtw8822b_fw.bin"),
              "fw: subdiretorio dentro de /disco/firmware/ e legitimo");
        CHECK(fwverify::ct_equal32(digest, digest), "fw: hash igual a si mesmo");
        uint8_t other[32];
        for (int i = 0; i < 32; ++i) other[i] = digest[i];
        other[31] ^= 1;
        CHECK(!fwverify::ct_equal32(digest, other), "fw: um byte diferente ja reprova");

        CHECK(fwverify::verify("iwlwifi-test.ucode", digest, &reader, sha256, buf, sizeof(buf), &got, tried, sizeof(tried)) == fwverify::Status::OK &&
                  got == sizeof(kBlob) - 1,
              "fw: blob no diretorio primario com SHA-256 certo -> OK");
        CHECK(kstd::streq(tried, "/disco/firmware/iwlwifi-test.ucode"), "fw: caminho tentado e o primario");
        CHECK(fwverify::verify("so-fallback.bin", digest, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::OK,
              "fw: blob so no fallback /firmware/ tambem vale");
        CHECK(fwverify::verify("ausente.bin", digest, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::MISSING,
              "fw: firmware ausente -> MISSING (recusado)");
        CHECK(fwverify::verify("iwlwifi-test.ucode", other, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::HASH_MISMATCH,
              "fw: SHA-256 diferente -> HASH_MISMATCH (corrompido/trocado, recusado)");
        CHECK(fwverify::verify("vazio.bin", digest, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::EMPTY,
              "fw: arquivo de 0 bytes -> EMPTY (recusado)");
        CHECK(fwverify::verify("iwlwifi-test.ucode", nullptr, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::UNPINNED,
              "fw: sem hash fixado -> UNPINNED (recusado por politica)");
        CHECK(fwverify::verify("../x.bin", digest, &reader, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::BAD_NAME,
              "fw: nome com '..' -> BAD_NAME sem tocar no disco");
        uint8_t tiny[4];
        CHECK(fwverify::verify("grande.bin", digest, &reader, sha256, tiny, sizeof(tiny), &got, nullptr, 0) == fwverify::Status::TOO_BIG,
              "fw: blob maior que o buffer -> TOO_BIG (nunca truncado)");
        CHECK(fwverify::verify("iwlwifi-test.ucode", digest, nullptr, sha256, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::NO_READER,
              "fw: sem leitor -> NO_READER");
        CHECK(fwverify::verify("iwlwifi-test.ucode", digest, &reader, nullptr, buf, sizeof(buf), &got, nullptr, 0) == fwverify::Status::NO_HASHER,
              "fw: sem SHA-256 -> NO_HASHER");
    }

    // ============================================ Wi-Fi
    {
        // PCI: Intel AX200 (tabela) e generico por classe 02/80; VGA nao e Wi-Fi.
        wifidet::Device d{};
        CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d) && d.present &&
                  kstd::contains(d.name, "AX200") && d.needs_firmware && d.state == wifidet::State::DETECTED,
              "wifi: PCI Intel AX200 detectado pela tabela (DETECTED, firmware exigido)");
        wifidet::Device g{};
        CHECK(wifidet::scan_pci_one(0x1234, 0x5678, 0x02, 0x80, 0, 5, 0, g) && g.present &&
                  g.state == wifidet::State::UNSUPPORTED,
              "wifi: PCI classe 02/80 desconhecido vira generico UNSUPPORTED (sem nome inventado)");
        wifidet::Device v{};
        CHECK(!wifidet::scan_pci_one(0x10DE, 0x1234, 0x03, 0x00, 0, 0, 0, v) && !v.present,
              "wifi: VGA (classe 03/00) nao e Wi-Fi");

        // USB: Realtek RTL8188EUS (tabela); registro BT nao e Wi-Fi.
        UsbDevRecord recs[2] = {};
        recs[0] = {0x0BDA, 0x8179, 0, 0, 0, 0, 0, 0, 0, 0};
        recs[1] = {0x8087, 0x0032, 0xE0, 0x01, 0x01, 0, 0, 0, 0, 0};
        wifidet::Device outs[2];
        int n = wifidet::scan_usb(recs, 2, outs, 2);
        CHECK(n == 1 && kstd::contains(outs[0].name, "RTL8188EUS"),
              "wifi: USB RTL8188EUS detectado; registro Bluetooth ignorado");

        // Firmware: sem hash fixado recusa; com hash certo libera; errado/corrompido recusa.
        static const uint8_t kFw[] = "blob-wifi-simulado";
        uint8_t digest[32];
        sha256(kFw, sizeof(kFw) - 1, digest);
        static const MemFile kFiles[] = {{"/disco/firmware/iwlwifi-ty-a0-gf-a0-70.ucode", kFw, sizeof(kFw) - 1}};
        MemStore store{kFiles, 1};
        fwverify::Reader reader{&store, mem_read};
        uint8_t buf[512];
        wifidet::FakeAdapter fa;
        fa.attach_intel_ax210_for_test();
        CHECK(fa.dev.state == wifidet::State::DETECTED, "wifi: FakeAdapter AX210 comeca DETECTED");
        // O firmware da tabela do AX210 usa curinga ("*.ucode"): o teste fixa
        // o nome concreto da versao e o hash do blob simulado.
        kstd::strcpy_safe(fa.dev.firmware, "iwlwifi-ty-a0-gf-a0-70.ucode", sizeof(fa.dev.firmware));
        fa.dev.needs_firmware = true;
        CHECK(wifidet::check_firmware(fa.dev, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::UNPINNED &&
                  fa.dev.state == wifidet::State::FIRMWARE_UNPINNED,
              "wifi: firmware sem hash fixado -> UNPINNED (recusado)");
        for (int i = 0; i < 32; ++i) fa.dev.pinned_sha256[i] = digest[i];
        fa.dev.has_pinned_sha = true;
        CHECK(wifidet::check_firmware(fa.dev, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::OK &&
                  fa.dev.state == wifidet::State::READY,
              "wifi: firmware com SHA-256 certo -> READY");
        uint8_t wrong[32];
        for (int i = 0; i < 32; ++i) wrong[i] = static_cast<uint8_t>(digest[i] ^ 0xFF);
        for (int i = 0; i < 32; ++i) fa.dev.pinned_sha256[i] = wrong[i];
        fa.dev.state = wifidet::State::DETECTED;
        CHECK(wifidet::check_firmware(fa.dev, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::HASH_MISMATCH &&
                  fa.dev.state == wifidet::State::FIRMWARE_CORRUPT,
              "wifi: firmware com SHA-256 errado -> FIRMWARE_CORRUPT");
        kstd::strcpy_safe(fa.dev.firmware, "inexistente.bin", sizeof(fa.dev.firmware));
        fa.dev.state = wifidet::State::DETECTED;
        CHECK(wifidet::check_firmware(fa.dev, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::MISSING &&
                  fa.dev.state == wifidet::State::FIRMWARE_MISSING,
              "wifi: firmware ausente -> FIRMWARE_MISSING");

        // Ciclo simulado: associacao so com READY e com rede conhecida.
        wifidet::FakeAdapter fa2;
        fa2.attach_intel_ax210_for_test();
        fa2.dev.needs_firmware = false;
        CHECK(!fa2.associate_for_test("GiraOS-Teste"), "wifi: associar antes de READY falha");
        fa2.dev.state = wifidet::State::READY;
        // Politica v4.1 (net/wifi_detect.hpp): o backend de teste nunca
        // retorna redes Wi-Fi falsas e nunca associa — scan vazio e
        // associacao recusada mesmo com READY. Redes reais so no hardware;
        // nao restaurar backend falso.
        wifidet::FakeNetwork nets[3];
        int nn = wifidet::FakeAdapter::scan_networks(nets, 3);
        CHECK(nn == 0,
              "wifi: varredura simulada nao devolve redes falsas (politica v4.1)");
        CHECK(!fa2.associate_for_test("GiraOS-Teste") && !fa2.associated,
              "wifi: associacao simulada recusada mesmo quando READY (politica v4.1)");
        CHECK(!fa2.associate_for_test("Rede-Que-Nao-Existe"), "wifi: associacao simulada recusa SSID desconhecido");
        fa2.disassociate();
        CHECK(!fa2.associated, "wifi: desassociar limpa o estado");
    }

    // ============================================ Bluetooth
    {
        UsbDevRecord recs[3] = {};
        recs[0] = {0x8087, 0x0032, 0xE0, 0x01, 0x01, 0, 0, 0, 0, 0};  // Intel AX210 BT
        recs[1] = {0x0BDA, 0x8179, 0, 0, 0, 0, 0, 0, 0, 0};            // Wi-Fi, nao BT
        recs[2] = {0x1234, 0x9999, 0xE0, 0x01, 0x01, 0, 0, 0, 0, 0};  // HCI generico
        btdet::Controller outs[3];
        int n = btdet::scan_usb(recs, 3, outs, 3);
        CHECK(n == 2, "bt: scan USB acha 2 controladores (AX210 + HCI generico), ignora o Wi-Fi");
        CHECK(kstd::contains(outs[0].name, "AX210") && outs[0].needs_firmware &&
                  outs[0].state == btdet::State::DETECTED,
              "bt: Intel AX210 Bluetooth 5.3 detectado (DETECTED, firmware exigido)");
        CHECK(outs[1].state == btdet::State::UNSUPPORTED && kstd::contains(outs[1].name, "generico"),
              "bt: HCI generico (classe E0/01/01) vira UNSUPPORTED sem nome inventado");
        btdet::Controller pc{};
        CHECK(btdet::scan_pci_one(0x1234, 0x5678, 0x0D, 0x11, pc) && pc.state == btdet::State::UNSUPPORTED,
              "bt: PCI classe 0D/11 desconhecido vira generico UNSUPPORTED");
        btdet::Controller nv{};
        CHECK(!btdet::scan_pci_one(0x10DE, 0x1234, 0x03, 0x00, nv), "bt: VGA nao e Bluetooth");

        CHECK(kstd::streq(btdet::hci_version_name(9), "5.0") &&
                  kstd::streq(btdet::hci_version_name(12), "5.3") &&
                  kstd::streq(btdet::hci_version_name(0), "legado"),
              "bt: nomes de versao HCI (5.0/5.3/legado)");

        btdet::FakeController fc;
        fc.attach_intel_ax210_bt_for_test();
        CHECK(fc.ctl.hci_version == 12 && fc.ctl.has_addr, "bt: FakeController AX210 com HCI 5.3 e endereco");
        char addr[18];
        btdet::format_bdaddr(fc.ctl.bd_addr, addr);
        CHECK(kstd::streq(addr, "AB:89:67:45:23:01"), "bt: BD_ADDR formatado MSB primeiro");
        btdet::FakePeer peers[2];
        int np = btdet::FakeController::inquiry(peers, 2);
        CHECK(np == 2 && kstd::streq(peers[0].name, "Fone Simulado") && peers[0].rssi_dbm < 0 &&
                  kstd::streq(peers[1].name, "Teclado Simulado"),
              "bt: inquiry simulada devolve 2 pares fixos com RSSI negativo");

        // Firmware: mesmo ciclo do Wi-Fi (OK / ausente / corrompido / sem hash).
        static const uint8_t kFw[] = "blob-bt-simulado";
        uint8_t digest[32];
        sha256(kFw, sizeof(kFw) - 1, digest);
        static const MemFile kFiles[] = {{"/disco/firmware/intel/ibt-0041-0041.sfi", kFw, sizeof(kFw) - 1}};
        MemStore store{kFiles, 1};
        fwverify::Reader reader{&store, mem_read};
        uint8_t buf[512];
        CHECK(btdet::check_firmware(fc.ctl, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::UNPINNED &&
                  fc.ctl.state == btdet::State::FIRMWARE_UNPINNED,
              "bt: firmware sem hash fixado -> UNPINNED (recusado)");
        for (int i = 0; i < 32; ++i) fc.ctl.pinned_sha256[i] = digest[i];
        fc.ctl.has_pinned_sha = true;
        CHECK(btdet::check_firmware(fc.ctl, &reader, sha256, buf, sizeof(buf)) == fwverify::Status::OK &&
                  fc.ctl.state == btdet::State::READY,
              "bt: firmware com SHA-256 certo -> READY (HCI pode iniciar)");
    }

    // ============================================ TV a cabo
    {
        tvcable::TunerDevice d{};
        UsbDevRecord siano = {0x187F, 0x0201, 0, 0, 0, 0, 0, 0, 0, 0};
        CHECK(tvcable::detect_usb(siano, d) && d.present && d.kind == tvcable::Kind::ISDB_T &&
                  d.needs_firmware && kstd::contains(d.name, "SMS1130"),
              "tv: USB Siano SMS1130 detectado como ISDB-T (firmware exigido)");
        tvcable::TunerDevice r{};
        UsbDevRecord rtl = {0x0BDA, 0x2838, 0, 0, 0, 0, 0, 0, 0, 0};
        CHECK(tvcable::detect_usb(rtl, r) && r.kind == tvcable::Kind::DVB_T,
              "tv: USB RTL2832U detectado como DVB-T");
        tvcable::TunerDevice u{};
        UsbDevRecord unk = {0x1234, 0x5678, 0, 0, 0, 0, 0, 0, 0, 0};
        CHECK(!tvcable::detect_usb(unk, u) && !u.present, "tv: USB desconhecido nao e sintonizador");
        tvcable::TunerDevice p{};
        CHECK(tvcable::detect_pci(0x14F1, 0x8852, 0x04, 0x00, p) && p.kind == tvcable::Kind::DVB_C &&
                  p.needs_firmware,
              "tv: PCI Conexant CX23885 detectado como DVB-C");
        tvcable::TunerDevice g{};
        CHECK(tvcable::detect_pci(0x1234, 0x5678, 0x04, 0x00, g) && g.kind == tvcable::Kind::UNKNOWN,
              "tv: PCI classe 04/00 desconhecida vira captura generica");
        tvcable::TunerDevice nv{};
        CHECK(!tvcable::detect_pci(0x10DE, 0x1234, 0x03, 0x00, nv), "tv: VGA nao e sintonizador");

        CHECK(tvcable::dvbt_uhf_khz(21) == 474000 && tvcable::dvbt_uhf_khz(69) == 858000 &&
                  tvcable::dvbt_uhf_khz(20) == 0 && tvcable::dvbt_uhf_khz(70) == 0,
              "tv: DVB-T UHF 21=474 MHz, 69=858 MHz; fora da faixa retorna 0");
        CHECK(wdb::isdbt_br_channel_khz(14) == 473143 && wdb::isdbt_br_channel_khz(51) == 695143 &&
                  wdb::isdbt_br_channel_khz(6) == 0,
              "tv: ISDB-T Brasil canal 14=473,143 MHz (wdb), canal 6 invalido");

        // FakeTuner: sintonia, trava, sinal e pacotes TS validos.
        tvcable::FakeTuner ft;
        CHECK(!ft.locked() && ft.signal() == -1, "tv: sem sintonia nao ha trava nem sinal");
        CHECK(!ft.tune(10000) && !ft.tune(2000000), "tv: fora da faixa de cabo (47–1002 MHz) recusa");
        CHECK(ft.tune(600000) && ft.locked(), "tv: sintonia em 600 MHz trava");
        int8_t s = ft.signal();
        CHECK(s >= 30 && s <= 95, "tv: sinal do FakeTuner fica em 30..95");
        CHECK(ft.signal() == tvcable::FakeTuner::fake_signal(600000), "tv: sinal deterministico por frequencia");
        uint8_t ts[188 * 4];
        size_t got = ft.read_ts(ts, sizeof(ts));
        CHECK(got == sizeof(ts), "tv: read_ts devolve multiplo de 188");
        bool sync_ok = true, cont_ok = true;
        for (int i = 0; i < 4; ++i) {
            if (ts[i * 188] != 0x47) sync_ok = false;
            if ((ts[i * 188 + 3] & 0x0F) != static_cast<uint8_t>(i)) cont_ok = false;
            if (ts[i * 188 + 1] != 0x41 || ts[i * 188 + 2] != 0x00) sync_ok = false;
        }
        CHECK(sync_ok && cont_ok, "tv: pacotes TS com sync 0x47, PID 0x0100 e continuidade 0..3");
        size_t got2 = ft.read_ts(ts, sizeof(ts));
        CHECK(got2 == sizeof(ts) && (ts[3] & 0x0F) == 4,
              "tv: contador de continuidade continua entre leituras (4..7)");
        CHECK(ft.read_ts(ts, 100) == 0, "tv: leitura menor que 188 bytes devolve 0");

        // Lista de canais: capacidade, duplicata, busca e ordem.
        tvcable::ChannelList cl;
        for (int i = 0; i < tvcable::ChannelList::MAX; ++i) {
            tvcable::Channel c{};
            c.number = static_cast<uint16_t>(i + 1);
            c.freq_khz = 500000 + static_cast<uint32_t>(i) * 8000;
            CHECK(cl.add(c), "tv: lista aceita ate 64 canais");
        }
        tvcable::Channel extra{};
        extra.number = 99; extra.freq_khz = 999000;
        CHECK(!cl.add(extra), "tv: lista cheia recusa o 65o. canal sem estourar");
        tvcable::Channel dup{};
        dup.number = 1; dup.freq_khz = 500000;
        CHECK(!cl.add(dup), "tv: canal duplicado (numero+frequencia) recusado");
        CHECK(cl.by_number(64) && cl.by_number(64)->freq_khz == 500000 + 63u * 8000 &&
                  cl.by_freq(500000) && !cl.by_number(100),
              "tv: busca por numero e por frequencia; inexistente retorna nulo");
        // Desordena dois e reordena.
        tvcable::Channel tmp = cl.ch[0];
        cl.ch[0] = cl.ch[63]; cl.ch[63] = tmp;
        cl.sort_by_number();
        bool sorted = true;
        for (int i = 0; i < cl.n; ++i) if (cl.ch[i].number != i + 1) sorted = false;
        CHECK(sorted, "tv: sort_by_number reordena 1..64");

        // EPG: parse da secao sintetica + rejeicao de secao ruim.
        uint8_t sec[51];
        drv_t::build_eit(sec);
        CHECK(tvcable::eit_first_event_size(sec, sizeof(sec)) == 33,
              "tv: EIT: primeiro evento tem 33 bytes (12 fixos + 21 de descritor)");
        tvcable::EitEvent ev{};
        CHECK(tvcable::parse_eit(sec, sizeof(sec), ev) && ev.service_id == 1 && ev.event_id == 1 &&
                  ev.start_unix == 3723 && ev.duration_s == 1800 &&
                  kstd::streq(ev.title, "Teste") && kstd::streq(ev.text, "Descricao"),
              "tv: EIT: MJD 40587 01:02:03 -> epoch 3723, 30 min, titulo e texto");
        uint8_t bad[51];
        drv_t::build_eit(bad);
        bad[0] = 0x00;
        CHECK(!tvcable::parse_eit(bad, sizeof(bad), ev), "tv: EIT: table_id invalido recusado");
        drv_t::build_eit(bad);
        bad[19] = 0x1A;   // BCD invalido (nibble A)
        CHECK(!tvcable::parse_eit(bad, sizeof(bad), ev), "tv: EIT: BCD invalido recusado");
        drv_t::build_eit(bad);
        CHECK(!tvcable::parse_eit(bad, 20, ev), "tv: EIT: secao truncada recusada");
        drv_t::build_eit(bad);
        bad[16] = 0; bad[17] = 0;   // MJD 0 = sem horario
        CHECK(tvcable::parse_eit(bad, sizeof(bad), ev) && ev.start_unix == -1,
              "tv: EIT: MJD 0 vira start_unix -1 (sem horario), nao data inventada");

        // Gravacao: .ts em memoria com metadados.
        tvcable::FakeTuner ft2;
        ft2.tune(600000);
        tvcable::Manager mgr;
        tvcable::TunerDevice dev{};
        tvcable::detect_pci(0x14F1, 0x8852, 0x04, 0x00, dev);
        mgr.attach(dev, &ft2);
        MemWriter w{};
        tvcable::TsWriter tw{&w, mem_write};
        tvcable::Channel ch{};
        ch.number = 7; ch.freq_khz = 600000; ch.kind = tvcable::Kind::DVB_C;
        CHECK(mgr.rec.start(tw, "/disco/tv/canal7.ts", ch, 1000000), "tv: gravacao inicia");
        CHECK(!mgr.rec.start(tw, "/disco/tv/outro.ts", ch, 1000000), "tv: segunda gravacao simultanea recusada");
        uint8_t chunk[188 * 2];
        ft2.read_ts(chunk, sizeof(chunk));
        CHECK(mgr.rec.feed(chunk, sizeof(chunk)), "tv: feed de 2 pacotes aceito");
        CHECK(!mgr.rec.feed(chunk, 100), "tv: feed fora de multiplo de 188 recusado");
        tvcable::RecordingMeta meta = mgr.rec.stop(1000060);
        CHECK(meta.complete && meta.bytes == 376 && meta.packets == 2 && meta.duration_s == 60 &&
                  meta.channel_number == 7 && kstd::streq(meta.path, "/disco/tv/canal7.ts") &&
                  w.len == 376 && w.buf[0] == 0x47,
              "tv: stop fecha com metadados (376 B, 2 pacotes, 60 s, .ts valido)");

        // Varredura do gerente com o FakeTuner.
        tvcable::FakeTuner ft3;
        tvcable::Manager mgr2;
        mgr2.attach(dev, &ft3);
        int found_all = mgr2.scan(474000, 490000, 8000, 30);
        CHECK(found_all == 3, "tv: scan com limiar 30 (minimo do FakeTuner) acha as 3 frequencias");
        bool all_above = true;
        for (int i = 0; i < mgr2.channels.n; ++i) if (mgr2.channels.ch[i].signal < 30) all_above = false;
        CHECK(all_above, "tv: todos os canais do scan tem sinal >= limiar");
        CHECK(mgr2.tune_channel(1) && mgr2.locked(), "tv: tune_channel(1) sintoniza o canal da lista");
        CHECK(!mgr2.tune_channel(99), "tv: tune_channel de canal inexistente falha");
    }

    // ============================================ Radio FM/AM
    {
        CHECK(radiofm::freq_in_band(radiofm::Band::FM, 76000) &&
                  radiofm::freq_in_band(radiofm::Band::FM, 108000) &&
                  !radiofm::freq_in_band(radiofm::Band::FM, 75999) &&
                  radiofm::freq_in_band(radiofm::Band::AM, 530) &&
                  radiofm::freq_in_band(radiofm::Band::AM, 1700) &&
                  !radiofm::freq_in_band(radiofm::Band::AM, 1701),
              "radio: faixas FM 76–108 MHz e AM 530–1700 kHz (limites incluidos)");
        CHECK(wdb::lookup(true, 0x10C4, 0x818A) != nullptr &&
                  wdb::lookup(true, 0x10C4, 0x818A)->kind == wdb::Kind::FM_RADIO,
              "radio: Si470x (USB 10C4:818A) esta na tabela wdb como FM_RADIO");

        radiofm::FakeRadio fr;
        radiofm::Manager rm;
        rm.attach(&fr);
        CHECK(!rm.tune(radiofm::Band::FM, 200000), "radio: FM fora da faixa recusa");
        CHECK(rm.tune(radiofm::Band::FM, 87500) && rm.signal() >= 90 && rm.stereo(),
              "radio: 87.5 MHz (Gira FM) com sinal alto e estereo");
        int8_t at_station = rm.signal();
        CHECK(rm.tune(radiofm::Band::FM, 87600) && rm.signal() < at_station,
              "radio: 100 kHz ao lado o sinal ja cai (pico na estacao)");
        CHECK(rm.tune(radiofm::Band::FM, 94300) && rm.signal() < 50,
              "radio: no meio do nada (94,3 MHz, a 6,8 MHz da estacao mais proxima) o sinal fica baixo");
        CHECK(rm.tune(radiofm::Band::AM, 720) && rm.signal() >= 90 && !rm.stereo(),
              "radio: AM 720 kHz com sinal alto e sem estereo");

        // RDS: 4 grupos 0A montam o PS "Gira FM ".
        CHECK(rm.tune(radiofm::Band::FM, 87500), "radio: volta para 87.5 MHz");
        rm.poll_rds();
        radiofm::Station cur = rm.current();
        CHECK(radiofm::rds_ps_complete(rm.rds) && kstd::streq(cur.rds_ps, "Gira FM ") &&
                  kstd::streq(cur.name, "Gira FM ") && cur.pi_code == 0x4321,
              "radio: RDS 0A monta PS 'Gira FM ' e PI 0x4321");
        // Grupo 2A sintetico: segmento 0, "Ola!".
        {
            radiofm::RdsState st{};
            uint8_t g[8] = {0x12, 0x34, 0x20, 0x00, 'O', 'l', 'a', '!'};
            CHECK(radiofm::rds_feed(st, g) && kstd::streq(st.text, "Ola!"),
                  "radio: RDS 2A monta radiotexto 'Ola!' no segmento 0");
            uint8_t gB[8] = {0x12, 0x34, 0x28, 0x00, 'X', 'X', 'X', 'X'};  // versao B
            CHECK(!radiofm::rds_feed(st, gB), "radio: RDS versao B (2B) ignorado, nao inventado");
            uint8_t gBad[8] = {0x12, 0x34, 0x00, 0x00, 0x00, 0x00, 0x01, 'X'};  // char 0x01
            radiofm::RdsState st2{};
            CHECK(!radiofm::rds_feed(st2, gBad), "radio: RDS com caractere nao imprimivel recusado");
            uint8_t gPi[8] = {0x99, 0x99, 0x00, 0x00, 0x00, 0x00, 'A', 'B'};   // outro PI
            CHECK(!radiofm::rds_feed(st, gPi), "radio: RDS com PI diferente ignorado");
        }

        // Varredura com deteccao de picos: exatamente as estacoes simuladas.
        radiofm::Station found[8];
        int nfm = rm.scan(radiofm::Band::FM, 50, found, 8);
        CHECK(nfm == 3 && found[0].freq_khz == 87500 && found[1].freq_khz == 101100 &&
                  found[2].freq_khz == 106500,
              "radio: scan FM (limiar 50) acha exatamente as 3 estacoes simuladas");
        int nam = rm.scan(radiofm::Band::AM, 50, found, 8);
        CHECK(nam == 2 && found[0].freq_khz == 720 && found[1].freq_khz == 1010,
              "radio: scan AM (limiar 50) acha exatamente as 2 estacoes simuladas");
        int none = rm.scan(radiofm::Band::FM, 95, found, 8);
        CHECK(none == 0, "radio: scan FM com limiar 95 nao acha nada (maximo simulado e 92)");
        CHECK(rm.freq_khz == 87500, "radio: apos o scan o dial volta para 87.5 MHz");

        // Presets.
        radiofm::Station s = rm.current();
        CHECK(rm.presets.save(0, s) && rm.presets.count() == 1, "radio: preset 0 salvo");
        const radiofm::Station* p0 = rm.presets.recall(0);
        CHECK(p0 && p0->freq_khz == 87500, "radio: preset 0 recordado com a frequencia certa");
        CHECK(!rm.presets.recall(1) && !rm.presets.save(12, s) && !rm.presets.save(-1, s),
              "radio: preset vazio retorna nulo; indice fora de 0..11 recusado");
        CHECK(rm.presets.clear(0) && rm.presets.count() == 0 && !rm.presets.recall(0),
              "radio: limpar preset zera o slot");
    }

    // ============================================ Bateria
    {
        // Conversores puros a partir do BootInfo.
        SmbiosBattery sb{};
        sb.present = 1; sb.chemistry = 6;
        sb.design_cap_mwh = 50000; sb.design_volt_mv = 11400;
        kstd::strcpy_safe(sb.manufacturer, "Fabricante", sizeof(sb.manufacturer));
        kstd::strcpy_safe(sb.device_name, "Modelo X", sizeof(sb.device_name));
        battery::Reading r = battery::from_smbios(sb);
        CHECK(r.has_battery && r.pct == -1 && r.state == battery::State::UNKNOWN_CHARGE &&
                  r.source == battery::Source::SMBIOS && r.design_cap_mwh == 50000 &&
                  kstd::streq(r.model, "Modelo X"),
              "bateria: SMBIOS Tipo 22 confirma bateria, mas pct fica -1 (sem telemetria)");
        SmbiosBattery sb0{};
        CHECK(!battery::from_smbios(sb0).has_battery, "bateria: SMBIOS ausente -> sem bateria");

        EfiBatterySnap eb{};
        eb.present = 1; eb.soc_pct = 80; eb.charging = 1; eb.ac_online = 1;
        eb.charge_current_ma = 2000; eb.rated_cap_mwh = 50000;
        battery::Reading re = battery::from_efi(eb);
        CHECK(re.has_battery && re.pct == 80 && re.state == battery::State::CHARGING &&
                  re.ac_online && re.source == battery::Source::UEFI && re.current_ma == 2000,
              "bateria: EFI com 80% carregando -> CHARGING, telemetria viva");
        EfiBatterySnap ef{};
        ef.present = 1; ef.soc_pct = 100; ef.ac_online = 1; ef.charging = 0;
        CHECK(battery::from_efi(ef).state == battery::State::FULL, "bateria: EFI 100% + AC -> FULL");
        EfiBatterySnap eu{};
        eu.present = 1; eu.soc_pct = 0xFF;
        CHECK(battery::from_efi(eu).pct == -1 && battery::from_efi(eu).state == battery::State::UNKNOWN_CHARGE,
              "bateria: EFI SoC 0xFF (desconhecido) -> pct -1, nunca inventado");

        BootInfo bi{};
        bi.efi_battery = eb;
        bi.smbios_battery = sb;
        CHECK(battery::detect_from_bootinfo(bi).source == battery::Source::UEFI,
              "bateria: deteccao prefere UEFI (telemetria viva) ao SMBIOS");
        BootInfo bi2{};
        bi2.smbios_battery = sb;
        CHECK(battery::detect_from_bootinfo(bi2).source == battery::Source::SMBIOS,
              "bateria: sem UEFI, deteccao usa SMBIOS Tipo 22");
        BootInfo bi3{};
        CHECK(!battery::detect_from_bootinfo(bi3).has_battery,
              "bateria: sem UEFI nem SMBIOS, nenhuma bateria detectavel aqui (ACPI fica com power::Manager)");

        // Estimativa: metodo 1 (potencia) e metodo 2 (tendencia).
        CHECK(battery::minutes_from_power(50, 50000, -1200, 11400, false) == 109,
              "bateria: 50% de 50 Wh a 1200 mA/11,4 V -> 109 min (potencia)");
        CHECK(battery::minutes_from_power(50, 50000, 2000, 11400, true) == 65,
              "bateria: carregando 50% a 2000 mA -> 65 min para encher");
        CHECK(battery::minutes_from_power(-1, 50000, -1200, 11400, false) == -1 &&
                  battery::minutes_from_power(50, 50000, 0, 11400, false) == -1 &&
                  battery::minutes_from_power(50, 0, -1200, 11400, false) == -1,
              "bateria: sem pct, sem corrente ou sem capacidade -> sem estimativa (-1)");
        CHECK(battery::minutes_from_slope(50, -10.0) == 300 &&
                  battery::minutes_from_slope(50, 20.0) == 150 &&
                  battery::minutes_from_slope(-1, -10.0) == -1,
              "bateria: tendencia -10%/h com 50% -> 300 min; +20%/h -> 150 min");
        CHECK(battery::alert_for(20, true) == 1 && battery::alert_for(10, true) == 2 &&
                  battery::alert_for(5, true) == 3 && battery::alert_for(21, true) == 0 &&
                  battery::alert_for(5, false) == 0,
              "bateria: alertas 20/10/5% (so descarregando)");
        {
            battery::Estimator est;
            double b = 0;
            est.add(0, 80); est.add(3600, 70); est.add(7200, 60);
            CHECK(!est.slope_pct_per_hour(b), "bateria: estimador exige >= 4 amostras");
            est.add(10800, 50);
            CHECK(est.slope_pct_per_hour(b) && b < -9.99 && b > -10.01,
                  "bateria: regressao de 80->50% em 3 h -> -10%/h");
            battery::Estimator e2;
            e2.add(0, 80); e2.add(10, 80); e2.add(20, 80); e2.add(30, 80);
            CHECK(!e2.slope_pct_per_hour(b), "bateria: sem variacao de carga nao ha tendencia");
        }

        // FakeBattery: descarga e carga deterministicas.
        battery::FakeBattery fb;
        fb.configure(80, false, false, 50000, 11400, 60);
        battery::Reading f0 = fb.tick(0);
        CHECK(f0.pct == 80 && f0.state == battery::State::DISCHARGING, "bateria: simulador comeca em 80% descarregando");
        CHECK(fb.tick(59).pct == 80, "bateria: 59 s depois ainda 80% (1 ponto a cada 60 s)");
        CHECK(fb.tick(60).pct == 79, "bateria: 60 s depois cai para 79%");
        CHECK(fb.tick(600).pct == 70, "bateria: 600 s depois esta em 70% (9 pontos)");
        battery::FakeBattery fb2;
        fb2.configure(90, true, true, 50000, 11400, 60);
        CHECK(fb2.tick(0).pct == 90 && fb2.tick(120).pct == 92 &&
                  fb2.tick(120).state == battery::State::CHARGING,
              "bateria: carregando sobe 1 ponto a cada 60 s (90 -> 92 em 120 s)");
        battery::FakeBattery fb3;
        fb3.configure(1, false, false, 50000, 11400, 60);
        fb3.tick(0);
        CHECK(fb3.tick(6000).pct == 0, "bateria: descarga nao passa de 0% (piso)");

        // Gerente: estimativa, alerta e economia automatica com ganchos.
        battery::Manager bm;
        battery::SaverHooks hooks{nullptr, hook_hz, hook_brightness, hook_notify};
        g_hook_hz = 0; g_hook_brightness = 0; g_hook_notified = false;
        bm.set_hooks(hooks);
        battery::Reading low{};
        low.has_battery = true; low.pct = 15; low.state = battery::State::DISCHARGING;
        low.ac_online = false; low.design_cap_mwh = 50000; low.design_volt_mv = 11400;
        low.current_ma = -1200;
        bm.update(low, 1000);
        CHECK(bm.saver() && g_hook_hz == 30 && g_hook_brightness == 50 && g_hook_notified,
              "bateria: 15% descarregando liga economia (30 Hz, brilho 50%)");
        CHECK(bm.reading().minutes_left == 32 && bm.reading().estimate_method == 1,
              "bateria: 15% de 50 Wh a 1200 mA -> 32 min restantes (metodo potencia)");
        CHECK(bm.reading().alert_level == 1, "bateria: 15% descarregando -> alerta nivel 1");
        battery::Reading chg = low;
        chg.pct = 16; chg.state = battery::State::CHARGING; chg.ac_online = true; chg.current_ma = 2000;
        g_hook_notified = false;
        bm.update(chg, 2000);
        CHECK(!bm.saver() && g_hook_hz == 60 && g_hook_brightness == 100,
              "bateria: ao carregar, economia desliga (60 Hz, brilho 100%)");
        battery::Reading unk{};
        unk.has_battery = true; unk.pct = -1; unk.state = battery::State::UNKNOWN_CHARGE;
        bm.update(unk, 3000);
        CHECK(bm.reading().minutes_left == -1 && bm.reading().estimate_method == 0,
              "bateria: sem pct nao ha estimativa nem metodo");
        CHECK(battery::should_enable_saver(low) && !battery::should_enable_saver(chg),
              "bateria: economia so liga descarregando com <= 15%");
    }

    printf("   (SKIP documentado: nenhum teste acima toca hardware fisico; "
           "deteccao real PCI/USB, sintonia, HCI e telemetria de bateria "
           "dependem de hardware e firmware — ver INTEGRACAO.md §6.)\n");
}
