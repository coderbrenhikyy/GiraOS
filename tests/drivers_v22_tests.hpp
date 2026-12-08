// Testes da frente Drivers v2.2 (GiraOS Elite v2.2).
//
// Cobre: hash por hardware (arch/hash_accel.hpp), transporte USB HCI
// real (arch/btusb.hpp), SSP / A2DP-Sink / HFP (net/bt_profiles.hpp),
// Wi-Fi ath9k_htc (net/wifi_ath9k_htc.hpp), virtio-gpu 2D real
// (arch/virtio_gpu_real.hpp + arch/virtio_gpu.hpp), compositor 4K/8K
// (ui/compositor_accel.hpp) e Central/Shell com SSP.
// Estilo do host_sim (v2.1): CHECK(cond, msg) e printf sao fornecidos
// por quem inclui este arquivo (run_drivers_v22_tests.cpp). Tudo roda
// com backends SIMULADOS; nada aqui toca em hardware fisico, QEMU ou
// rede real. Regras: so invariantes, valores dos proprios backends
// simulados (deterministicos) e vetores publicados (CRC32/CRC32C,
// SHA-256 NIST, SBC, 802.11).
#include <new>
#include "../arch/hash_accel.hpp"
#include "../arch/btusb.hpp"
#include "../arch/virtio_gpu_real.hpp"
#include "../net/bt_profiles.hpp"
#include "../net/wifi_ath9k_htc.hpp"
#include "../ui/compositor_accel.hpp"
#include "../ui/shell_drivers.hpp"
#include "../ui/app_connect_drivers.hpp"
#include "../kernel/crypto/sha2.hpp"

namespace drv22_t {

// ---- leitor de firmware em memoria (substitui o OmniFS nos testes) ----
struct MemFile {
    const char* path;
    const uint8_t* data;
    size_t len;
};
struct MemStore {
    const MemFile* files = nullptr;
    int n = 0;
    static bool read_fn(void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out_len) {
        MemStore* s = static_cast<MemStore*>(ctx);
        for (int i = 0; i < s->n; ++i) {
            if (!kstd::streq(s->files[i].path, path)) continue;
            if (s->files[i].len > cap) { *out_len = s->files[i].len; return false; }
            if (buf) memcpy(buf, s->files[i].data, s->files[i].len);
            *out_len = s->files[i].len;
            return true;
        }
        *out_len = 0;
        return false;
    }
    fwverify::Reader reader() {
        fwverify::Reader r{};
        r.ctx = this;
        r.read = &read_fn;
        return r;
    }
};

static void test_sha256_fn(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}

// Preenche um buffer com padrao deterministico (xorshift).
static void fill_pattern(uint8_t* buf, size_t n, uint32_t seed) {
    uint32_t x = seed ? seed : 0x12345678u;
    for (size_t i = 0; i < n; ++i) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        buf[i] = static_cast<uint8_t>(x >> 24);
    }
}

// ------------------------------------------------------------------ hash
static void test_hash_accel() {
    // Vetores publicados.
    const uint8_t abc[] = {'a', 'b', 'c'};
    const uint8_t digits[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    cpu::Features nofeat{};
    CHECK(hashaccel::crc32c(nullptr, 0, nofeat) == 0, "crc32c vazio = 0");
    CHECK(hashaccel::crc32c(digits, 9, nofeat) == 0xE3069283u, "crc32c('123456789')=0xE3069283");
    CHECK(hashaccel::crc32_ieee(digits, 9) == 0xCBF43926u, "crc32 IEEE('123456789')=0xCBF43926");
    CHECK(hashaccel::crc32_ieee(nullptr, 0) == 0, "crc32 IEEE vazio = 0");
    CHECK(hashaccel::crc32_ieee_byte_update(0, digits, 9) == 0xCBF43926u, "crc32 IEEE byte-a-byte = 0xCBF43926");

    // Slicing-by-8 == byte-a-byte para todos os comprimentos 0..1024.
    uint8_t buf[1024];
    fill_pattern(buf, sizeof(buf), 0xA5A5A5A5u);
    bool slic_ok = true;
    for (size_t n = 0; n <= sizeof(buf); ++n) {
        if (hashaccel::crc32_ieee(buf, n) != hashaccel::crc32_ieee_byte_update(0, buf, n)) { slic_ok = false; break; }
    }
    CHECK(slic_ok, "crc32 IEEE slicing-by-8 == byte-a-byte (0..1024)");

    // CRC32C escalar == hardware (quando houver) e composicao por blocos.
    cpu::detect(false);
    const cpu::Features& f = cpu::features();
    CHECK(f.sse42, "host tem SSE4.2 (CRC32 por hardware disponivel)");
    CHECK(f.sha, "host tem SHA-NI disponivel");
    CHECK(dispatch::select_crc_path(f) == dispatch::CrcPath::SSE42_CRC32, "dispatch: CRC32C -> SSE4.2");
    CHECK(dispatch::select_sha_path(f) == dispatch::ShaPath::SHA_NI, "dispatch: SHA-256 -> SHA-NI");
    CHECK(hashaccel::sha256_hw_active(), "crypto::Sha256 usa SHA-NI apos cpu::detect()");
    uint8_t big[65536];
    fill_pattern(big, sizeof(big), 0x77777777u);
    CHECK(hashaccel::crc32c(big, sizeof(big), f) == hashaccel::crc32c_sw_update(0, big, sizeof(big)),
          "crc32c HW == escalar (64 KiB)");
    uint32_t c1 = hashaccel::crc32c_update(0, big, 1000, f);
    uint32_t c2 = hashaccel::crc32c_update(c1, big + 1000, sizeof(big) - 1000, f);
    CHECK(c2 == hashaccel::crc32c(big, sizeof(big), f), "crc32c por blocos == inteiro");
    uint32_t i1 = hashaccel::crc32_ieee_update(0, big, 1000);
    uint32_t i2 = hashaccel::crc32_ieee_update(i1, big + 1000, sizeof(big) - 1000);
    CHECK(i2 == hashaccel::crc32_ieee(big, sizeof(big)), "crc32 IEEE por blocos == inteiro");
    CHECK(kstd::streq(hashaccel::crc32c_path_name(f), "CRC32C por hardware (SSE4.2)"),
          "crc32c_path_name = SSE4.2");
    CHECK(kstd::streq(hashaccel::sha256_path_name(f), "SHA-256 por hardware (SHA-NI)"),
          "sha256_path_name = SHA-NI");

    // SHA-256: vetores NIST + HW == SW em 1 MiB.
    uint8_t digest[32], digest_sw[32];
    hashaccel::sha256(abc, 3, digest);
    static const uint8_t kAbcSha[32] = {0xBA, 0x78, 0x16, 0xBF, 0x8F, 0x01, 0xCF, 0xEA, 0x41, 0x41, 0x40, 0xDE, 0x5D, 0xAE, 0x22, 0x23,
                                        0xB0, 0x03, 0x61, 0xA3, 0x96, 0x17, 0x7A, 0x9C, 0xB4, 0x10, 0xFF, 0x61, 0xF2, 0x00, 0x15, 0xAD};
    CHECK(memcmp(digest, kAbcSha, 32) == 0, "SHA-256('abc') = vetor NIST (SHA-NI ativo)");
    hashaccel::sha256_sw(abc, 3, digest_sw);
    CHECK(memcmp(digest, digest_sw, 32) == 0, "SHA-256 HW == SW ('abc')");
    static uint8_t mib[1024 * 1024];
    fill_pattern(mib, sizeof(mib), 0x13579BDFu);
    hashaccel::sha256(mib, sizeof(mib), digest);
    hashaccel::sha256_sw(mib, sizeof(mib), digest_sw);
    CHECK(memcmp(digest, digest_sw, 32) == 0, "SHA-256 HW == SW (1 MiB)");
    char line[256] = "";
    CHECK(hashaccel::format_hash_paths(line, sizeof(line), f) && line[0] != 0,
          "format_hash_paths produz linha nao vazia");
}

// ------------------------------------------------------------------ btusb
static void test_btusb() {
    // Parse do descritor de configuracao sintetico (dongle tipico).
    uint8_t desc[64];
    size_t dlen = btusb::FakeBtUsbIo::config_descriptor(desc, sizeof(desc));
    CHECK(dlen == 53, "descritor sintetico tem 53 bytes");
    btusb::EndpointSet eps{};
    CHECK(btusb::parse_config_descriptor(desc, dlen, eps), "parse do descritor HCI OK");
    CHECK(eps.found && eps.iface == 0, "interface HCI 0 encontrada");
    CHECK(eps.evt_in.present && eps.evt_in.addr == 0x81 && eps.evt_in.attr == 3 && eps.evt_in.mps == 16,
          "endpoint de eventos: interrupcao IN 0x81, MPS 16");
    CHECK(eps.acl_in.present && eps.acl_in.addr == 0x82 && eps.acl_in.attr == 2 && eps.acl_in.mps == 64,
          "endpoint ACL IN: bulk 0x82, MPS 64");
    CHECK(eps.acl_out.present && eps.acl_out.addr == 0x02 && eps.acl_out.attr == 2,
          "endpoint ACL OUT: bulk 0x02");
    CHECK(eps.has_sco(), "dongle sintetico tem SCO (isocrono IN+OUT)");
    // Descritores invalidos.
    uint8_t trunc[10];
    memcpy(trunc, desc, sizeof(trunc));
    CHECK(!btusb::parse_config_descriptor(trunc, sizeof(trunc), eps), "descritor truncado recusado");
    uint8_t wrong_class[64];
    memcpy(wrong_class, desc, sizeof(wrong_class));
    wrong_class[14] = 0x03;  // classe da interface: HID, nao HCI
    CHECK(!btusb::parse_config_descriptor(wrong_class, sizeof(wrong_class), eps),
          "interface sem classe HCI recusada");
    // Fallback por classe de dispositivo (interface sem classe).
    uint8_t devclass[64];
    memcpy(devclass, desc, sizeof(devclass));
    devclass[14] = 0x00; devclass[15] = 0x00; devclass[16] = 0x00;
    CHECK(!btusb::parse_config_descriptor(devclass, sizeof(devclass), eps),
          "sem classe em lugar nenhum: parse direto recusa");
    CHECK(btusb::parse_config_descriptor_dev_class(devclass, sizeof(devclass), 0xE0, 0x01, 0x01, eps),
          "fallback por classe de dispositivo E0/01/01 aceita");
    CHECK(!btusb::parse_config_descriptor_dev_class(devclass, sizeof(devclass), 0x09, 0x00, 0x00, eps),
          "fallback com classe de dispositivo errada recusa");

    // Transporte HCI real sobre o USB falso: Reset -> Versao -> BD_ADDR.
    btusb::FakeBtUsbIo fake{};
    btusb::BtUsb usb{};
    btusb::BtUsbIo io = fake.io();
    usb.bind(&io, 0);
    bthci::UsbHciIo hio = usb.hci_io();
    btdet::Controller ctl{};
    const wdb::Chip* chip = wdb::lookup(true, 0x8087, 0x0032);
    btdet::from_chip(ctl, true, 0x8087, 0x0032, chip);
    ctl.state = btdet::State::READY;
    bthci::Transport t{};
    t.bind(&ctl, &hio);
    CHECK(t.start(), "bthci::Transport start sobre BtUsb");
    bool ready = false;
    for (int i = 0; i < 10 && !ready; ++i) { t.pump(); ready = t.ready(); }
    CHECK(ready, "sequencia HCI Reset/Versao/BD_ADDR completa via btusb");
    CHECK(ctl.has_addr && ctl.hci_version == 12, "BD_ADDR lido, HCI 5.3");
    CHECK(usb.acl_sent() == 0 && usb.acl_received() == 0, "nenhum ACL na inicializacao");

    // ACL: envio, recebimento unico e remontagem fragmentada.
    uint8_t l2cap[14] = {10, 0, 0x40, 0x00, 'O', 'L', 'A', '!', '1', '2', '3', '4', '5', '6'};
    CHECK(usb.send_acl(0x0042, 2, 0, l2cap, 14), "send_acl OK");
    CHECK(usb.acl_sent() == 1, "acl_sent == 1");
    CHECK(fake.acl_out_count == 1 && fake.last_acl_len == 18, "fake registrou o pacote ACL (4+14)");
    CHECK(fake.last_acl[0] == 0x42 && fake.last_acl[1] == 0x20, "handle ACL 0x0042 com PB=2");
    uint8_t big_payload[1022] = {};
    CHECK(!usb.send_acl(0x0042, 2, 0, big_payload, 1022), "ACL maior que 1021 recusado");
    // Recebimento unico.
    uint8_t acl_pkt[4 + 14];
    bt::build_acl_packet(0x0042, 2, 0, l2cap, 14, acl_pkt, sizeof(acl_pkt));
    fake.enqueue_acl_in(acl_pkt, sizeof(acl_pkt));
    uint16_t h = 0;
    const uint8_t* pl = nullptr;
    uint16_t plen = 0;
    CHECK(usb.recv_acl(&h, &pl, &plen), "recv_acl entrega pacote unico");
    CHECK(h == 0x0042 && plen == 14 && memcmp(pl, l2cap, 14) == 0, "payload ACL unico intacto");
    // Fragmentado: L2CAP anuncia 10 bytes de payload, primeiro
    // fragmento traz 6, continuacao traz 4 (+ cabecalho L2CAP 4).
    uint8_t frag_payload[14] = {10, 0, 0x40, 0x00, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J'};
    uint8_t frag1[4 + 10];
    bt::build_acl_packet(0x0043, 0, 0, frag_payload, 10, frag1, sizeof(frag1));
    uint8_t frag2[4 + 4];
    bt::build_acl_packet(0x0043, 1, 0, frag_payload + 10, 4, frag2, sizeof(frag2));
    fake.enqueue_acl_in(frag1, sizeof(frag1));
    fake.enqueue_acl_in(frag2, sizeof(frag2));
    CHECK(!usb.recv_acl(&h, &pl, &plen), "primeiro fragmento nao entrega pacote incompleto");
    CHECK(usb.reasm_active(), "remontagem ativa apos primeiro fragmento");
    CHECK(usb.recv_acl(&h, &pl, &plen), "continuacao completa o pacote");
    CHECK(h == 0x0043 && plen == 14 && memcmp(pl, frag_payload, 14) == 0, "pacote remontado intacto");
    // Continuacao sem inicio: descartada e contada.
    fake.enqueue_acl_in(frag2, sizeof(frag2));
    CHECK(!usb.recv_acl(&h, &pl, &plen), "continuacao sem inicio nao entrega nada");
    CHECK(usb.acl_dropped() == 1, "continuacao orfa contada como descartada");
}

// ------------------------------------------------------------------ SSP
struct FakeCmdSink {
    uint8_t last_pkt[32] = {};
    size_t last_len = 0;
    uint16_t opcodes[32] = {};
    int n = 0;
    static bool send_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeCmdSink* f = static_cast<FakeCmdSink*>(ctx);
        if (!pkt || len > sizeof(f->last_pkt)) return false;
        memcpy(f->last_pkt, pkt, len);
        f->last_len = len;
        if (f->n < 32) f->opcodes[f->n++] = static_cast<uint16_t>(pkt[0] | (pkt[1] << 8));
        return true;
    }
    btprof::CmdSink sink() {
        btprof::CmdSink s{};
        s.ctx = this;
        s.send = &send_fn;
        return s;
    }
    bool last_was(uint16_t op) const { return n > 0 && opcodes[n - 1] == op; }
};

static void hci_event_conn_request(uint8_t* out, const uint8_t addr[6]) {
    out[0] = 0x04; out[1] = 10;
    memcpy(out + 2, addr, 6);
    out[8] = 0x04; out[9] = 0x04; out[10] = 0x24;  // CoD audio
    out[11] = 0x01;                                  // link type ACL
}
static void hci_event_conn_complete(uint8_t* out, const uint8_t addr[6], uint16_t handle) {
    out[0] = 0x03; out[1] = 11;
    out[2] = 0x00;
    out[3] = static_cast<uint8_t>(handle & 0xFFu);
    out[4] = static_cast<uint8_t>(handle >> 8);
    memcpy(out + 5, addr, 6);
    out[11] = 0x01; out[12] = 0x00;
}

static void test_ssp() {
    FakeCmdSink fake{};
    btprof::CmdSink sink = fake.sink();
    btprof::SspManager ssp{};
    ssp.bind(&sink);
    const uint8_t peer[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    uint8_t evt[32] = {};

    // Confirmacao sem pendencia: recusa.
    CHECK(!ssp.confirm_pairing(true), "confirmar sem pendencia recusa");
    CHECK(ssp.state() == btprof::SspState::FAILED, "confirmar sem pendencia -> FAILED");

    // Fluxo completo do lado receptor: request -> accept -> complete
    // -> IO cap -> user confirm -> paired + link key.
    btprof::SspManager s2{};
    s2.bind(&sink);
    hci_event_conn_request(evt, peer);
    CHECK(s2.feed_event(evt, 12), "Connection Request aceito");
    CHECK(fake.last_was(btprof::HCI_OP_ACCEPT_CONN_REQ), "Accept Connection Request enviado");
    CHECK(fake.last_pkt[9] == 0x01, "Accept com papel slave");
    CHECK(s2.state() == btprof::SspState::WAIT_CONN_COMPLETE, "apos Accept: WAIT_CONN_COMPLETE");
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(s2.feed_event(evt, 13), "Connection Complete processado");
    CHECK(s2.state() == btprof::SspState::CONNECTED && s2.conn_handle() == 0x0042,
          "apos Complete: CONNECTED, handle 0x0042");
    uint8_t io_req[8] = {0x31, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s2.feed_event(io_req, 8), "IO Capability Request processado");
    CHECK(fake.last_was(btprof::HCI_OP_IO_CAP_REPLY), "IO Capability Reply enviado");
    CHECK(fake.last_pkt[9] == 0x01 && fake.last_pkt[10] == 0x00 && fake.last_pkt[11] == 0x05,
          "IO caps: DisplayYesNo, sem OOB, MITM+bonding geral");
    uint8_t ucr[12] = {0x33, 10, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x40, 0xE2, 0x01, 0x00};
    CHECK(s2.feed_event(ucr, 12), "User Confirmation Request processado");
    CHECK(s2.state() == btprof::SspState::WAIT_USER_CONFIRM, "apos User Confirm: WAIT_USER_CONFIRM");
    CHECK(s2.numeric_value() == 123456, "valor numerico SSP = 123456");
    CHECK(s2.confirm_pairing(true), "confirmacao explicita aceita");
    CHECK(fake.last_was(btprof::HCI_OP_USER_CONFIRM_REPLY), "User Confirmation Reply enviado");
    uint8_t spc[9] = {0x36, 7, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s2.feed_event(spc, 9), "Simple Pairing Complete processado");
    CHECK(s2.state() == btprof::SspState::PAIRED, "apos SPC: PAIRED");
    uint8_t lkn[25] = {0x18, 23, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
                       0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                       0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x00};
    CHECK(s2.feed_event(lkn, 25), "Link Key Notification processada");
    CHECK(s2.bonded() && s2.key_count() == 1 && s2.has_key(peer), "chave guardada, bonded");
    // Link Key Request com chave conhecida -> reply com a chave.
    uint8_t lkr[8] = {0x17, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s2.feed_event(lkr, 8), "Link Key Request processado");
    CHECK(fake.last_was(btprof::HCI_OP_LINK_KEY_REPLY), "Link Key Reply com chave guardada");
    CHECK(fake.last_pkt[9] == 0x01 && fake.last_pkt[24] == 0x10, "chave devolvida intacta (bytes 1 e 16)");
    // Link Key Request desconhecido -> negativa.
    const uint8_t other[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    uint8_t lkr2[8] = {0x17, 6, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(s2.feed_event(lkr2, 8), "Link Key Request desconhecido processado");
    CHECK(fake.last_was(btprof::HCI_OP_LINK_KEY_NEG_REPLY), "Link Key Negative Reply");
    // User Passkey Request -> negativa (modelo nao suportado).
    uint8_t upr[8] = {0x34, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s2.feed_event(upr, 8), "User Passkey Request processado");
    CHECK(fake.last_was(btprof::HCI_OP_USER_PASSKEY_NEG_REPLY), "Passkey negado (sem entrada de teclado)");
    // Desconexao volta ao ocioso, chaves ficam.
    uint8_t dc[6] = {0x05, 4, 0x00, 0x42, 0x00, 0x13};
    CHECK(s2.feed_event(dc, 6), "Disconnection Complete processado");
    CHECK(s2.state() == btprof::SspState::IDLE && s2.key_count() == 1, "apos disconnect: IDLE, chave mantida");
    CHECK(s2.forget(peer), "forget remove a chave");
    CHECK(!s2.has_key(peer) && s2.key_count() == 0, "chave esquecida");
    (void)other;

    // Recusa na confirmacao: negativa + FAILED.
    btprof::SspManager s3{};
    s3.bind(&sink);
    hci_event_conn_request(evt, peer);
    CHECK(s3.feed_event(evt, 12), "s3: Connection Request");
    hci_event_conn_complete(evt, peer, 0x0043);
    CHECK(s3.feed_event(evt, 13), "s3: Connection Complete");
    CHECK(s3.feed_event(ucr, 12), "s3: User Confirmation Request");
    CHECK(s3.confirm_pairing(false), "s3: recusa explicita");
    CHECK(fake.last_was(btprof::HCI_OP_USER_CONFIRM_NEG_REPLY), "User Confirmation Negative Reply");
    CHECK(s3.state() == btprof::SspState::FAILED, "recusa -> FAILED");

    // Valor numerico fora do intervalo: evento invalido.
    btprof::SspManager s4{};
    s4.bind(&sink);
    uint8_t bad_num[12] = {0x33, 10, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F};
    CHECK(!s4.feed_event(bad_num, 12), "valor numerico > 999999 recusado");

    // start_pairing como iniciador: Create Connection.
    btprof::SspManager s5{};
    s5.bind(&sink);
    CHECK(s5.start_pairing(peer), "start_pairing envia Create Connection");
    CHECK(fake.last_was(btprof::HCI_OP_CREATE_CONNECTION), "opcode Create Connection");
    CHECK(fake.last_len == 16, "Create Connection: 3 + 13 bytes");
    CHECK(s5.state() == btprof::SspState::WAIT_CONN_COMPLETE, "iniciador: WAIT_CONN_COMPLETE");

    // Tabela de chaves: 8 cabem, a 9a recusa (sem sobrescrever).
    // [WIFI-BT 2026-12-08] C1 P1-3/C1 P2-1: a Link Key Notification so
    // vale com conexao ativa com aquele peer — cada chave deste teste
    // chega numa conexao propria (request + complete + disconnect).
    // Antes, as 9 LKNs vinham em IDLE e a 9a sobrescrevia o indice 0
    // em silencio; agora a 9a e recusada e a 1a fica intacta.
    btprof::SspManager s6{};
    s6.bind(&sink);
    for (int i = 0; i < 9; ++i) {
        uint8_t a[6] = {0x00, 0x00, 0x00, 0x00, 0x00, static_cast<uint8_t>(i + 1)};
        hci_event_conn_request(evt, a);
        CHECK(s6.feed_event(evt, 12), "s6: Connection Request");
        hci_event_conn_complete(evt, a, 0x0042);
        CHECK(s6.feed_event(evt, 13), "s6: Connection Complete");
        uint8_t ev[25] = {0x18, 23};
        memcpy(ev + 2, a, 6);
        for (int k = 0; k < 16; ++k) ev[8 + k] = static_cast<uint8_t>(i);
        ev[24] = 0x00;
        if (i < 8) {
            CHECK(s6.feed_event(ev, 25), "Link Key Notification guardada");
        } else {
            CHECK(!s6.feed_event(ev, 25), "9a Link Key Notification recusada (tabela cheia)");
        }
        uint8_t dc[6] = {0x05, 4, 0x00, 0x42, 0x00, 0x13};
        CHECK(s6.feed_event(dc, 6), "s6: Disconnection Complete");
    }
    CHECK(s6.key_count() == 8, "tabela de chaves limitada a 8");
    const uint8_t first_addr[6] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x01};
    uint8_t first_key[16] = {};
    CHECK(s6.key_for(first_addr, first_key) && first_key[0] == 0x00 && first_key[15] == 0x00,
          "1a chave intacta apos a 9a recusada");
    s6.forget_all();
    CHECK(s6.key_count() == 0, "forget_all zera a tabela");
}

// ------------------------------------------------------------------ A2DP
struct FakeAclSink {
    uint16_t last_cid = 0;
    uint8_t last_payload[64] = {};
    uint16_t last_len = 0;
    uint32_t sends = 0;
    static bool send_fn(void* ctx, uint16_t cid, const uint8_t* payload, uint16_t len) {
        FakeAclSink* f = static_cast<FakeAclSink*>(ctx);
        if (!payload || len > sizeof(f->last_payload)) return false;
        f->last_cid = cid;
        memcpy(f->last_payload, payload, len);
        f->last_len = len;
        ++f->sends;
        return true;
    }
    btprof::AclSink sink() {
        btprof::AclSink s{};
        s.ctx = this;
        s.send = &send_fn;
        return s;
    }
};

// Monta um quadro SBC valido (44,1 kHz, joint stereo, 16 blocos,
// 8 sub-bandas, bitpool 53) com CRC correto. Devolve o tamanho.
static size_t build_sbc_frame(uint8_t* out) {
    out[0] = 0x9C;
    out[1] = 0xBD;  // 44,1k (2) | blocos 16 (3) | joint (3) | subbandas 8 (1)
    out[2] = 53;
    out[3] = 0x00;  // CRC, calculado abaixo
    for (int i = 4; i < 119; ++i) out[i] = 0;
    uint8_t buf[16] = {};
    buf[0] = out[1];
    buf[1] = out[2];
    memcpy(buf + 2, out + 4, 9);  // scale factors (9 bytes)
    out[3] = bt::crc8_sbc(buf, 16 + 72);
    return 119;
}

static void test_a2dp() {
    // Parse e escolha de capacidades SBC (unidade).
    uint8_t info[4] = {0x33, 0x16, 0x02, 0x35};
    btprof::SbcCaps caps{};
    CHECK(btprof::parse_sbc_caps(info, 4, caps), "parse das caps SBC do peer");
    CHECK(caps.rate_44100 && caps.rate_48000 && caps.ch_joint && caps.ch_stereo, "caps: taxas e canais");
    CHECK(caps.blocks_16 && caps.subbands_8 && caps.alloc_loudness, "caps: blocos/subbandas/alloc");
    CHECK(caps.bitpool_min == 2 && caps.bitpool_max == 53, "caps: bitpool 2..53");
    btprof::SbcCaps cfg{};
    uint8_t chosen[4] = {};
    CHECK(btprof::choose_sbc_config(caps, cfg, chosen), "escolha de config SBC");
    CHECK(chosen[0] == 0x21 && chosen[1] == 0x16 && chosen[2] == 53 && chosen[3] == 53,
          "config escolhida: 44,1k joint 16 blocos 8 subbandas bp 53");
    uint8_t info_mono[4] = {0x18, 0x89, 0x05, 0x20};  // 48k, mono, blocos 4, subbandas 4, SNR, bp 5..32
    btprof::SbcCaps caps2{};
    CHECK(btprof::parse_sbc_caps(info_mono, 4, caps2), "parse caps mono");
    CHECK(btprof::choose_sbc_config(caps2, cfg, chosen), "config mono possivel");
    CHECK(chosen[0] == 0x18 && chosen[1] == 0x89 && chosen[2] == 32 && chosen[3] == 32, "config mono: 48k mono blocos 4 subbandas 4 SNR bp 32");
    uint8_t info_bad[4] = {0x33, 0x16, 0x02, 0x01};  // bitpool max 1
    btprof::SbcCaps caps3{};
    CHECK(!btprof::parse_sbc_caps(info_bad, 4, caps3), "bitpool max 1 invalida as caps");
    CHECK(!btprof::choose_sbc_config(caps3, cfg, chosen), "sem config quando caps invalidas");

    // Fluxo completo: L2CAP -> Discover -> GetCaps -> SetConfig ->
    // Open -> Start -> midia -> Suspend -> Close.
    FakeAclSink fake{};
    btprof::AclSink sink = fake.sink();
    btprof::A2dpSink a2dp{};
    a2dp.bind(&sink);
    CHECK(a2dp.start(), "A2DP start envia Connect Request");
    CHECK(fake.last_cid == 0x0001 && fake.last_payload[0] == 0x02, "Connect Request na sinalizacao");
    CHECK(fake.last_payload[4] == 0x19 && fake.last_payload[5] == 0x00, "PSM AVDTP 0x0019");
    CHECK(a2dp.state() == btprof::A2dpState::L2CAP_CONNECTING, "apos start: L2CAP_CONNECTING");
    uint8_t conn_rsp[12] = {0x03, 0x01, 0x08, 0x00, 0x41, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(a2dp.feed_l2cap(0x0001, conn_rsp, sizeof(conn_rsp)), "Connect Response aceito");
    CHECK(a2dp.dcid() == 0x0041, "DCID 0x0041 negociado");
    CHECK(fake.last_payload[0] == 0x04, "Config Request enviado");
    CHECK(a2dp.state() == btprof::A2dpState::L2CAP_CONFIGURING, "apos Connect Rsp: L2CAP_CONFIGURING");
    uint8_t cfg_rsp[10] = {0x05, 0x02, 0x06, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(a2dp.feed_l2cap(0x0001, cfg_rsp, sizeof(cfg_rsp)), "Config Response aceito");
    CHECK(fake.last_cid == 0x0041 && fake.last_payload[1] == 0x01, "Discover enviado no canal AVDTP");
    CHECK(a2dp.state() == btprof::A2dpState::DISCOVERING, "apos Config Rsp: DISCOVERING");
    uint8_t disc_rsp[6] = {0x12, 0x01, 0x04, 0x00, 0x08, 0x08};
    CHECK(a2dp.feed_l2cap(0x0040, disc_rsp, sizeof(disc_rsp)), "Discover Response aceito");
    CHECK(a2dp.acp_seid() == 2, "SEP sink de audio = SEID 2");
    CHECK(fake.last_payload[1] == 0x02 && fake.last_payload[2] == 0x08, "GetCapabilities para SEID 2");
    // [WIFI-BT 2026-12-08] C1 P2-5: a resposta AVDTP traz o rotulo do
    // comando que a gerou (Discover=1, GetCaps=2, SetConfig=3, Open=4,
    // Start=5, Suspend=6, Close=7). Antes, todas usavam 0x12 (rotulo
    // 1) e o sink aceitava qualquer resposta sem conferir.
    uint8_t caps_rsp[13] = {0x22, 0x02, 0x01, 0x00, 0x07, 0x06, 0x00, 0x00, 0x33, 0x16, 0x02, 0x35, 0x00};
    // (o byte extra final e ignorado: LOSC diz 6, o parse para ali)
    CHECK(a2dp.feed_l2cap(0x0040, caps_rsp, 12), "GetCapabilities Response aceito");
    CHECK(a2dp.peer_caps().rate_44100 && a2dp.peer_caps().bitpool_max == 53, "caps do peer guardadas");
    CHECK(fake.last_payload[1] == 0x03, "SetConfiguration enviado");
    CHECK(fake.last_payload[10] == 0x21 && fake.last_payload[11] == 0x16 &&
          fake.last_payload[12] == 53 && fake.last_payload[13] == 53,
          "SetConfiguration com SBC 44,1k joint bp 53");
    CHECK(a2dp.state() == btprof::A2dpState::CONFIGURING, "apos GetCaps: CONFIGURING");
    uint8_t setcfg_rsp[2] = {0x32, 0x03};
    CHECK(a2dp.feed_l2cap(0x0040, setcfg_rsp, sizeof(setcfg_rsp)), "SetConfig Response aceito");
    CHECK(fake.last_payload[1] == 0x06, "Open enviado");
    uint8_t open_rsp[2] = {0x42, 0x06};
    CHECK(a2dp.feed_l2cap(0x0040, open_rsp, sizeof(open_rsp)), "Open Response aceito");
    CHECK(fake.last_payload[1] == 0x07, "Start enviado");
    CHECK(a2dp.state() == btprof::A2dpState::OPEN, "apos Open: OPEN");
    uint8_t start_rsp[2] = {0x52, 0x07};
    CHECK(a2dp.feed_l2cap(0x0040, start_rsp, sizeof(start_rsp)), "Start Response aceito");
    CHECK(a2dp.state() == btprof::A2dpState::STREAMING, "apos Start: STREAMING");
    CHECK(a2dp.sample_rate() == 44100, "taxa da stream = 44100 Hz");

    // Midia: quadro SBC valido, perda de sequencia e CRC ruim.
    uint8_t sbc[119];
    size_t sbc_len = build_sbc_frame(sbc);
    CHECK(sbc_len == 119, "quadro SBC construido tem 119 bytes");
    bt::SbcHeader hdr{};
    CHECK(bt::parse_sbc_header(sbc, sbc_len, hdr) && hdr.frame_bytes == 119, "parse do quadro SBC");
    CHECK(bt::validate_sbc_crc(sbc, sbc_len), "CRC do quadro SBC valido");
    uint8_t media[12 + 119];
    media[0] = 0x80; media[1] = 0x60;
    media[2] = 0x00; media[3] = 0x01;  // seq 1
    for (int i = 4; i < 12; ++i) media[i] = 0;
    memcpy(media + 12, sbc, sbc_len);
    CHECK(a2dp.feed_media(media, sizeof(media)), "midia com quadro SBC valido");
    CHECK(a2dp.frames_ok() == 1 && a2dp.frames_bad() == 0, "1 quadro valido contabilizado");
    media[3] = 0x03;  // seq 3: perdeu o 2
    CHECK(a2dp.feed_media(media, sizeof(media)), "segundo pacote de midia");
    CHECK(a2dp.frames_ok() == 2 && a2dp.packets_lost() == 1, "salto de sequencia contado como perda");
    media[3] = 0x04;
    media[12 + 3] ^= 0xFF;  // corrompe o CRC do quadro
    CHECK(!a2dp.feed_media(media, sizeof(media)), "quadro com CRC ruim rejeitado");
    CHECK(a2dp.frames_bad() == 1, "quadro ruim contabilizado");
    media[0] = 0x40;  // versao RTP != 2
    CHECK(!a2dp.feed_media(media, sizeof(media)), "cabecalho RTP com versao errada rejeitado");

    // Suspend / Close.
    CHECK(a2dp.suspend(), "suspend envia Suspend");
    CHECK(fake.last_payload[1] == 0x09, "comando Suspend enviado");
    uint8_t susp_rsp[2] = {0x62, 0x09};
    CHECK(a2dp.feed_l2cap(0x0040, susp_rsp, sizeof(susp_rsp)), "Suspend Response aceito");
    CHECK(a2dp.state() == btprof::A2dpState::SUSPENDED, "apos Suspend: SUSPENDED");
    CHECK(a2dp.close(), "close envia Close");
    uint8_t close_rsp[2] = {0x72, 0x08};
    CHECK(a2dp.feed_l2cap(0x0040, close_rsp, sizeof(close_rsp)), "Close Response aceito");
    CHECK(a2dp.state() == btprof::A2dpState::IDLE, "apos Close: IDLE");

    // Rejeicao AVDTP leva a FAILED.
    btprof::A2dpSink a2{};
    a2.bind(&sink);
    CHECK(a2.start(), "a2: start");
    CHECK(a2.feed_l2cap(0x0001, conn_rsp, sizeof(conn_rsp)), "a2: Connect Response");
    CHECK(a2.feed_l2cap(0x0001, cfg_rsp, sizeof(cfg_rsp)), "a2: Config Response");
    uint8_t disc_rej[3] = {0x13, 0x01, 0x00};
    CHECK(!a2.feed_l2cap(0x0040, disc_rej, sizeof(disc_rej)), "Discover rejeitado falha");
    CHECK(a2.state() == btprof::A2dpState::FAILED, "rejeicao AVDTP -> FAILED");
    // Midia fora de STREAMING: recusada.
    CHECK(!a2.feed_media(media, sizeof(media)), "midia fora de STREAMING recusada");
}

// ------------------------------------------------------------------ HFP
struct FakeHfpSink {
    char lines[16][40] = {};
    int n = 0;
    static void send_fn(void* ctx, const char* line) {
        FakeHfpSink* f = static_cast<FakeHfpSink*>(ctx);
        if (f->n < 16 && line) kstd::strcpy_safe(f->lines[f->n++], line, sizeof(f->lines[0]));
    }
    btprof::HfpSink sink() {
        btprof::HfpSink s{};
        s.ctx = this;
        s.send = &send_fn;
        return s;
    }
    bool last_is(const char* line) const { return n > 0 && kstd::streq(lines[n - 1], line); }
};

static void test_hfp() {
    FakeHfpSink fake{};
    btprof::HfpSink sink = fake.sink();
    btprof::HfpHf hfp{};
    hfp.bind(&sink);
    CHECK(!hfp.audio_sco(), "HFP: sem audio SCO (sem isocrono USB)");
    CHECK(!hfp.set_speaker_volume(10), "volume sem SLC recusa");
    CHECK(hfp.start_slc(), "start_slc envia AT+BRSF");
    CHECK(fake.last_is("AT+BRSF=215"), "BRSF com features 215");
    CHECK(hfp.slc() == btprof::HfpSlc::WAIT_BRSF, "apos BRSF: WAIT_BRSF");
    const char* brsf = "+BRSF: 63\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(brsf), kstd::strlen(brsf)), "resposta +BRSF processada");
    CHECK(hfp.ag_features() == 63, "features do AG = 63");
    CHECK(fake.last_is("AT+CIND=?"), "apos OK do BRSF: AT+CIND=?");
    const char* cind_test = "+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0,3)),(\"signal\",(0,5)),(\"roam\",(0,1)),(\"battchg\",(0,5)),(\"callheld\",(0,2))\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(cind_test), kstd::strlen(cind_test)), "resposta +CIND=? processada");
    CHECK(fake.last_is("AT+CIND?"), "apos OK do CIND=?: AT+CIND?");
    const char* cind_read = "+CIND: 1,0,0,3,0,5\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(cind_read), kstd::strlen(cind_read)), "resposta +CIND? processada");
    CHECK(hfp.ind_service() == 1 && hfp.ind_signal() == 3 && hfp.ind_battchg() == 5,
          "indicadores lidos: servico 1, sinal 3, bateria 5");
    CHECK(fake.last_is("AT+CMER=3,0,0,1"), "apos OK do CIND?: AT+CMER=3,0,0,1");
    const char* ok = "OK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)), "OK do CMER processado");
    CHECK(hfp.slc() == btprof::HfpSlc::READY && hfp.slc_ready(), "SLC pronta");
    // Indicadores assincronos, toque, atender, desligar.
    const char* ciev = "+CIEV: 2,1\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(ciev), kstd::strlen(ciev)), "+CIEV processado");
    CHECK(hfp.ind_call() == 1 && hfp.call() == btprof::HfpCall::ACTIVE, "+CIEV call=1 -> chamada ativa");
    const char* clip = "+CLIP: \"11999999999\",129\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(clip), kstd::strlen(clip)), "+CLIP processado");
    CHECK(kstd::streq(hfp.clip_number(), "11999999999"), "numero do chamador guardado");
    const char* ring = "RING\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(ring), kstd::strlen(ring)), "RING processado");
    CHECK(hfp.call() == btprof::HfpCall::RINGING && hfp.rings() == 1, "tocando, 1 toque");
    CHECK(hfp.answer(), "atender envia ATA");
    CHECK(fake.last_is("ATA"), "ATA enviado");
    CHECK(hfp.hangup(), "desligar envia AT+CHUP");
    CHECK(fake.last_is("AT+CHUP"), "AT+CHUP enviado");
    // Volume com clamp.
    CHECK(hfp.set_speaker_volume(20), "volume 20 aceito com clamp");
    CHECK(fake.last_is("AT+VGS=15"), "VGS limitado a 15");
    CHECK(hfp.speaker_gain() == 15, "ganho do alto-falante = 15");
    CHECK(hfp.set_mic_volume(-1), "volume -1 aceito com clamp");
    CHECK(fake.last_is("AT+VGM=0"), "VGM limitado a 0");
    // Discagem.
    CHECK(hfp.dial("11987654321"), "discagem aceita");
    CHECK(fake.last_is("ATD11987654321;"), "ATD com numero e ;");
    CHECK(!hfp.dial("abc"), "discagem com letras recusada");
    CHECK(!hfp.dial(""), "discagem vazia recusada");
    // ERROR do AG falha.
    const char* err = "ERROR\r\n";
    CHECK(!hfp.feed(reinterpret_cast<const uint8_t*>(err), kstd::strlen(err)), "ERROR do AG falha");
}

// ------------------------------------------------------------------ Wi-Fi
// Beacon sintetico: SSID, canal 6, RSN (WPA2). Devolve o tamanho.
static size_t build_beacon(uint8_t* out, const uint8_t bssid[6], const char* ssid, bool rsn) {
    out[0] = 0x80; out[1] = 0x00;
    out[2] = 0x00; out[3] = 0x00;
    for (int i = 0; i < 6; ++i) out[4 + i] = 0xFF;
    memcpy(out + 10, bssid, 6);
    memcpy(out + 16, bssid, 6);
    out[22] = 0x00; out[23] = 0x00;
    for (int i = 0; i < 8; ++i) out[24 + i] = 0;
    out[32] = 0x64; out[33] = 0x00;  // beacon interval
    out[34] = 0x01; out[35] = 0x00;  // caps ESS
    size_t o = 36;
    size_t slen = kstd::strlen(ssid);
    out[o++] = 0x00; out[o++] = static_cast<uint8_t>(slen);
    memcpy(out + o, ssid, slen); o += slen;
    out[o++] = 0x01; out[o++] = 0x01; out[o++] = 0x82;  // rates
    out[o++] = 0x03; out[o++] = 0x01; out[o++] = 0x06;  // DS: canal 6
    if (rsn) { out[o++] = 0x30; out[o++] = 0x02; out[o++] = 0x01; out[o++] = 0x00; }
    return o;
}

static void test_wifi_ath9k() {
    // HTC/WMI: framing e cabecalhos.
    uint8_t htc[32];
    const uint8_t pl[] = {'A', 'B', 'C'};
    size_t hn = ath9khtc::build_htc_frame(1, pl, 3, htc, sizeof(htc));
    CHECK(hn == 11, "quadro HTC: 8 + 3");
    CHECK(htc[0] == 1 && htc[2] == 0x00 && htc[3] == 0x03, "HTC: endpoint 1, payload_len BE16 = 3");
    uint8_t epid = 0;
    const uint8_t* pay = nullptr;
    uint16_t plen = 0;
    CHECK(ath9khtc::parse_htc_frame(htc, hn, &epid, &pay, &plen), "parse do quadro HTC");
    CHECK(epid == 1 && plen == 3 && memcmp(pay, pl, 3) == 0, "HTC round-trip intacto");
    CHECK(!ath9khtc::parse_htc_frame(htc, 5, &epid, &pay, &plen), "quadro HTC curto recusado");
    uint8_t ready[8] = {0x00, 0x01, 0x00, 0x10, 0x01, 0x00, 0x04, 0x00};
    uint16_t credits = 0, csize = 0;
    uint8_t max_ep = 0;
    CHECK(ath9khtc::parse_htc_ready(ready, 8, &credits, &csize, &max_ep), "HTC Ready valido");
    CHECK(credits == 16 && csize == 256 && max_ep == 4, "Ready: 16 creditos, 256 B, 4 endpoints");
    uint8_t ready_bad[8] = {0x00, 0x02, 0x00, 0x10, 0x01, 0x00, 0x04, 0x00};
    CHECK(!ath9khtc::parse_htc_ready(ready_bad, 8, &credits, &csize, &max_ep), "Ready com msg_id errado recusado");
    uint8_t ready_nocred[8] = {0x00, 0x01, 0x00, 0x00, 0x01, 0x00, 0x04, 0x00};
    CHECK(!ath9khtc::parse_htc_ready(ready_nocred, 8, &credits, &csize, &max_ep), "Ready sem creditos recusado");
    uint8_t wmi[16];
    size_t wn = ath9khtc::build_wmi_cmd(ath9khtc::WMI_ECHO_CMDID, 7, reinterpret_cast<const uint8_t*>("GIRA"), 4, wmi, sizeof(wmi));
    CHECK(wn == 8, "comando WMI ECHO: 4 + 4");
    CHECK(wmi[0] == 0x00 && wmi[1] == 0x01 && wmi[2] == 0x00 && wmi[3] == 0x07,
          "WMI: command_id BE16 0x0001, seq BE16 7");

    // Deteccao por VID:PID.
    wifidet::Device dev{};
    CHECK(ath9khtc::Driver::detect(0x0CF3, 0x9271, dev), "AR9271 detectado (0x0CF3:0x9271)");
    CHECK(dev.present && kstd::contains(dev.name, "AR9271"), "dispositivo AR9271 na tabela wdb");
    CHECK(kstd::streq(dev.firmware, "ath9k_htc/htc_9271-1.4.0.fw"), "firmware do AR9271");
    CHECK(kstd::streq(dev.driver, "ath9k_htc"), "driver de referencia ath9k_htc");
    CHECK(!ath9khtc::Driver::detect(0x1234, 0x5678, dev), "VID:PID desconhecido nao e AR9271");
    CHECK(!ath9khtc::Driver::detect(0x8086, 0x2725, dev), "AX210 (Intel) nao e ath9k_htc");
    CHECK(!dev.present, "detect falho zera o dispositivo");

    // Firmware: verificacao com hash fixado, download e init.
    static uint8_t fw_blob[2048];
    fill_pattern(fw_blob, sizeof(fw_blob), 0xC0FFEE11u);
    uint8_t fw_sha[32];
    crypto::Sha256::hash(fw_blob, sizeof(fw_blob), fw_sha);
    MemFile files[1] = {{"/disco/firmware/ath9k_htc/htc_9271-1.4.0.fw", fw_blob, sizeof(fw_blob)}};
    MemStore store{};
    store.files = files;
    store.n = 1;
    fwverify::Reader reader = store.reader();
    static uint8_t scratch[4096];

    ath9khtc::Driver drv{};
    wifidet::Device dev2{};
    CHECK(ath9khtc::Driver::detect(0x0CF3, 0x9271, dev2), "dev2: AR9271");
    ath9khtc::FakeHtcUsb fake{};
    ath9khtc::HtcUsbIo io = fake.io();
    drv.bind(&dev2, &io);
    CHECK(drv.state() == ath9khtc::State::DETECTED, "apos bind: DETECTED");
    // Sem hash fixado: UNPINNED.
    CHECK(drv.load_firmware(&reader, test_sha256_fn, scratch, sizeof(scratch)) == fwverify::Reason::UNPINNED,
          "firmware sem hash fixado: UNPINNED");
    // Hash errado: HASH_MISMATCH.
    drv.bind(&dev2, &io);
    uint8_t wrong_sha[32] = {};
    drv.set_pinned_sha(wrong_sha);
    CHECK(drv.load_firmware(&reader, test_sha256_fn, scratch, sizeof(scratch)) == fwverify::Reason::HASH_MISMATCH,
          "firmware com hash errado: HASH_MISMATCH");
    // Hash certo: OK + download em blocos de 512.
    drv.bind(&dev2, &io);
    drv.set_pinned_sha(fw_sha);
    CHECK(drv.load_firmware(&reader, test_sha256_fn, scratch, sizeof(scratch)) == fwverify::Reason::OK,
          "firmware com hash certo: OK");
    CHECK(drv.state() == ath9khtc::State::FW_VERIFIED && drv.fw_len() == 2048, "FW_VERIFIED, 2048 bytes");
    CHECK(drv.download_firmware(), "download do firmware OK");
    CHECK(fake.fw_bytes_received == 2048 && fake.control_calls == 4, "download: 4 blocos de 512");
    CHECK(drv.state() == ath9khtc::State::FW_DOWNLOADED, "apos download: FW_DOWNLOADED");
    // Re-enumeracao + sequencia de inicializacao HTC/WMI.
    drv.bind(&dev2, &io);
    fake.prime_init_sequence();
    CHECK(drv.pump(), "pump 1: HTC Ready");
    CHECK(drv.state() == ath9khtc::State::HTC_READY, "apos Ready: HTC_READY");
    CHECK(drv.pump(), "pump 2: ECHO response");
    CHECK(drv.state() == ath9khtc::State::WMI_READY, "apos ECHO: WMI_READY");
    CHECK(drv.pump(), "pump 3: versao do firmware");
    CHECK(drv.fw_major() == 1 && drv.fw_minor() == 4, "versao do firmware 1.4");
    CHECK(drv.pump(), "pump 4: TGT_RDY");
    CHECK(drv.state() == ath9khtc::State::READY, "apos TGT_RDY: READY");
    CHECK(!drv.pump(), "sem mais quadros: pump devolve false");
    // Firmware ausente no disco.
    MemStore empty_store{};
    fwverify::Reader empty_reader = empty_store.reader();
    ath9khtc::Driver drv2{};
    wifidet::Device dev3{};
    CHECK(ath9khtc::Driver::detect(0x0CF3, 0x9271, dev3), "dev3: AR9271");
    drv2.bind(&dev3, &io);
    drv2.set_pinned_sha(fw_sha);
    CHECK(drv2.load_firmware(&empty_reader, test_sha256_fn, scratch, sizeof(scratch)) == fwverify::Reason::MISSING,
          "firmware ausente: MISSING");

    // Beacon / varredura / associacao.
    const uint8_t bssid[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};
    uint8_t beacon[128];
    size_t blen = build_beacon(beacon, bssid, "Teste-WiFi", true);
    wifiassoc::Network net{};
    CHECK(ath9khtc::parse_mgmt_frame(beacon, blen, net), "parse do beacon");
    CHECK(kstd::streq(net.ssid, "Teste-WiFi"), "SSID do beacon");
    CHECK(memcmp(net.bssid, bssid, 6) == 0, "BSSID do beacon");
    CHECK(net.channel == 6 && net.band == 2, "canal 6, banda 2,4 GHz");
    CHECK(net.rsn && !net.open, "beacon WPA2 (RSN)");
    CHECK(net.rssi_dbm == -100, "RSSI desconhecido (-100), nao inventado");
    uint8_t beacon_open[128];
    size_t olen = build_beacon(beacon_open, bssid, "Aberta", false);
    CHECK(ath9khtc::parse_mgmt_frame(beacon_open, olen, net), "parse do beacon aberto");
    CHECK(net.open && !net.rsn, "beacon aberto");
    uint8_t data_frame[32] = {0x08, 0x01};
    CHECK(!ath9khtc::parse_mgmt_frame(data_frame, sizeof(data_frame), net), "quadro de dados nao e beacon");
    uint8_t short_beacon[20] = {0x80, 0x00};
    CHECK(!ath9khtc::parse_mgmt_frame(short_beacon, sizeof(short_beacon), net), "beacon curto recusado");

    // Scan via pump: beacons chegam como quadros HTC de dados.
    CHECK(drv.start_scan(), "start_scan");
    uint8_t htc_beacon[8 + 128];
    size_t hblen = ath9khtc::build_htc_frame(ath9khtc::HTC_EP_DATA, beacon, static_cast<uint16_t>(blen),
                                            htc_beacon, sizeof(htc_beacon));
    CHECK(drv.on_htc_frame(htc_beacon, hblen), "beacon via HTC DATA");
    CHECK(drv.networks() == 1, "1 rede na varredura");
    CHECK(kstd::streq(drv.network(0).ssid, "Teste-WiFi"), "rede coletada: Teste-WiFi");
    CHECK(drv.on_htc_frame(htc_beacon, hblen), "beacon repetido (mesmo BSSID)");
    CHECK(drv.networks() == 1, "BSSID duplicado nao duplica a rede");
    drv.stop_scan();
    CHECK(drv.state() == ath9khtc::State::READY, "apos stop_scan: READY");

    // Associacao: Authentication + Association Request com tag de TX.
    const uint8_t sta[6] = {0x02, 0x47, 0x49, 0x52, 0x41, 0x4F};
    drv.set_sta_mac(sta);
    uint32_t bulk_before = fake.bulk_out_count;
    CHECK(drv.associate(bssid, "Teste-WiFi", sta), "associate envia Auth + Assoc Req");
    CHECK(fake.bulk_out_count == bulk_before + 2, "2 quadros de gerenciamento enviados");
    CHECK(fake.last_bulk_out[0] == 0x7E && fake.last_bulk_out[1] == 0x69,
          "tag de TX USB 0x697e no bulk OUT");
    CHECK(drv.state() == ath9khtc::State::ASSOCIATING, "apos associate: ASSOCIATING");
    // Respostas: auth OK (status 0) mantem ASSOCIATING; assoc OK -> ASSOCIATED.
    uint8_t auth_rsp[30] = {0xB0, 0x00, 0, 0};
    memcpy(auth_rsp + 4, sta, 6);
    memcpy(auth_rsp + 10, bssid, 6);
    memcpy(auth_rsp + 16, bssid, 6);
    auth_rsp[28] = 0x00; auth_rsp[29] = 0x00;  // status 0
    uint8_t htc_auth[8 + 30];
    size_t halen = ath9khtc::build_htc_frame(ath9khtc::HTC_EP_DATA, auth_rsp, 30, htc_auth, sizeof(htc_auth));
    CHECK(drv.on_htc_frame(htc_auth, halen), "resposta de autenticacao");
    CHECK(drv.state() == ath9khtc::State::ASSOCIATING, "apos auth OK: ainda ASSOCIATING");
    uint8_t assoc_rsp[30] = {0x10, 0x00, 0, 0};
    memcpy(assoc_rsp + 4, sta, 6);
    memcpy(assoc_rsp + 10, bssid, 6);
    memcpy(assoc_rsp + 16, bssid, 6);
    assoc_rsp[26] = 0x00; assoc_rsp[27] = 0x00;  // status 0
    uint8_t htc_assoc[8 + 30];
    size_t aalen = ath9khtc::build_htc_frame(ath9khtc::HTC_EP_DATA, assoc_rsp, 30, htc_assoc, sizeof(htc_assoc));
    CHECK(drv.on_htc_frame(htc_assoc, aalen), "resposta de associacao");
    CHECK(drv.state() == ath9khtc::State::ASSOCIATED, "apos assoc OK: ASSOCIATED");
    // Resposta com status != 0 falha (driver novo).
    ath9khtc::Driver drv3{};
    drv3.bind(&dev2, &io);
    drv3.set_sta_mac(sta);
    // Leva o drv3 a READY pelo mesmo caminho curto: injeta Ready/WMI.
    fake.prime_init_sequence();
    for (int i = 0; i < 4; ++i) drv3.pump();
    CHECK(drv3.state() == ath9khtc::State::READY, "drv3: READY");
    CHECK(drv3.associate(bssid, "Teste-WiFi", sta), "drv3: associate");
    assoc_rsp[26] = 0x01;  // status 1: recusado
    size_t aalen2 = ath9khtc::build_htc_frame(ath9khtc::HTC_EP_DATA, assoc_rsp, 30, htc_assoc, sizeof(htc_assoc));
    CHECK(!drv3.on_htc_frame(htc_assoc, aalen2), "assoc recusada falha");
    CHECK(drv3.state() == ath9khtc::State::FAILED, "assoc recusada -> FAILED");

    // EAPOL via RadioBackend: construcao e extracao.
    uint8_t eapol[32];
    for (int i = 0; i < 32; ++i) eapol[i] = static_cast<uint8_t>(i);
    uint8_t eapol_frame[128];
    size_t eflen = ath9khtc::build_eapol_data_frame(sta, bssid, eapol, 32, eapol_frame, sizeof(eapol_frame));
    CHECK(eflen == 64, "quadro EAPOL: 24 + 8 + 32");
    const uint8_t* ex = nullptr;
    size_t exlen = 0;
    CHECK(ath9khtc::parse_eapol_data_frame(eapol_frame, eflen, &ex, &exlen), "parse do quadro EAPOL");
    CHECK(exlen == 32 && memcmp(ex, eapol, 32) == 0, "payload EAPOL intacto");
    wifiassoc::RadioBackend backend = drv.backend();
    CHECK(backend.send_eapol(backend.ctx, eapol, 32), "send_eapol via backend");
    CHECK(fake.last_bulk_out[0] == 0x7E && fake.last_bulk_out[1] == 0x69, "EAPOL com tag de TX");
    uint8_t htc_eapol[8 + 128];
    size_t helen = ath9khtc::build_htc_frame(ath9khtc::HTC_EP_DATA, eapol_frame, static_cast<uint16_t>(eflen),
                                            htc_eapol, sizeof(htc_eapol));
    CHECK(drv.on_htc_frame(htc_eapol, helen), "EAPOL recebido via HTC DATA");
    uint8_t rx[64];
    size_t rxlen = 0;
    CHECK(drv.recv_eapol(rx, sizeof(rx), &rxlen), "recv_eapol entrega o quadro");
    CHECK(rxlen == 32 && memcmp(rx, eapol, 32) == 0, "EAPOL recebido intacto");
    CHECK(!drv.recv_eapol(rx, sizeof(rx), &rxlen), "fila EAPOL vazia apos consumo");
    // Backend sem MAC da estacao: associate recusa.
    ath9khtc::Driver drv4{};
    drv4.bind(&dev2, &io);
    wifiassoc::RadioBackend b4 = drv4.backend();
    CHECK(!b4.associate(b4.ctx, bssid, 6), "associate sem STA MAC recusa");
    // Scan do backend devolve as redes coletadas.
    CHECK(backend.scan(backend.ctx, nullptr, 0) == 0, "scan com saida nula devolve 0");
    wifiassoc::Network nets[4];
    int nsc = backend.scan(backend.ctx, nets, 4);
    CHECK(nsc == 1 && kstd::streq(nets[0].ssid, "Teste-WiFi"), "scan do backend devolve a rede");
}

// --------------------------------------------------------- virtio-gpu 2D
// Transporte que grava o ultimo comando para inspecao (sem virtio real).
// Responde GET_DISPLAY_INFO com 1920x1080 para o init() passar.
struct RecordingTransport : virtio_gpu::Transport {
    uint8_t last_cmd[512] = {};
    uint32_t last_cmd_len = 0;
    uint32_t calls = 0;
    bool submit(const void* cmd, uint32_t cmd_len, void* resp, uint32_t resp_len) override {
        ++calls;
        last_cmd_len = cmd_len < sizeof(last_cmd) ? cmd_len : static_cast<uint32_t>(sizeof(last_cmd));
        memcpy(last_cmd, cmd, last_cmd_len);
        if (resp && resp_len) memset(resp, 0, resp_len);
        const auto* hdr = static_cast<const virtio_gpu::CtrlHdr*>(cmd);
        if (hdr->type == virtio_gpu::CMD_GET_DISPLAY_INFO && resp &&
            resp_len >= sizeof(virtio_gpu::RespDisplayInfo)) {
            auto* r = static_cast<virtio_gpu::RespDisplayInfo*>(resp);
            r->hdr.type = virtio_gpu::RESP_OK_DISPLAY_INFO;
            r->modes[0].rect = virtio_gpu::Rect{0, 0, 1920, 1080};
            r->modes[0].enabled = 1;
        } else if (resp && resp_len >= sizeof(virtio_gpu::CtrlHdr)) {
            static_cast<virtio_gpu::CtrlHdr*>(resp)->type = virtio_gpu::RESP_OK_NODATA;
        }
        return true;
    }
};

struct FakePciAccess : pci::ConfigAccess {
    uint32_t read32(uint8_t, uint8_t, uint8_t, uint16_t) override { return 0xFFFFFFFFu; }
    void write32(uint8_t, uint8_t, uint8_t, uint16_t, uint32_t) override {}
};

static void test_virtio_gpu_real() {
    using namespace virtio_gpu_real;
    // Camada de transporte real (virtqueue) contra o dispositivo falso.
    // dev_ == nullptr: o pump do dispositivo falso faz o trabalho; o
    // notify MMIO e pulado (seam documentada em virtio_gpu_real.hpp).
    Rings* rings = new (std::nothrow) Rings{};
    CHECK(rings != nullptr, "alocacao das virtqueues");
    FakeVirtioGpuDevice dev{};
    dev.bind(rings, 64);
    dev.disp_w = 1920;
    dev.disp_h = 1080;
    QueueTransportReal tr{};
    tr.bind(nullptr, &rings->ctrl, 64, rings->cmd_buf, sizeof(rings->cmd_buf),
            rings->resp_buf, sizeof(rings->resp_buf));
    tr.set_pump(&FakeVirtioGpuDevice::pump_thunk, &dev);
    virtio_gpu::VirtioGpu gpu{};
    CHECK(gpu.init(&tr), "VirtioGpu init: GET_DISPLAY_INFO");
    CHECK(gpu.width() == 1920 && gpu.height() == 1080, "display 1920x1080 lido");
    CHECK(gpu.create_2d(1, 1920, 1080), "create_resource_2d");
    CHECK(gpu.resource_id() == 1, "recurso 1 guardado");
    uint64_t pages[4] = {0x1000000ull, 0x1001000ull, 0x1002000ull, 0x1003000ull};
    CHECK(gpu.attach_backing(1, pages, 4), "attach_backing de 4 paginas");
    virtio_gpu::Rect full{0, 0, 1920, 1080};
    CHECK(gpu.set_scanout(0, 1, full), "set_scanout 1920x1080");
    CHECK(gpu.present_full(1), "present (transfer + flush)");
    CHECK(dev.commands_seen >= 6, "dispositivo falso viu >= 6 comandos");
    CHECK(tr.submits() >= 6 && tr.timeouts() == 0 && tr.bad_used() == 0, "transporte sem timeout nem erro");

    // present_rects acima do antigo teto de 16 rects.
    virtio_gpu::Rect rects[20];
    for (int i = 0; i < 20; ++i) rects[i] = virtio_gpu::Rect{static_cast<uint32_t>(i * 10), 0, 10, 10};
    CHECK(gpu.present_rects(1, rects, 20), "present_rects com 20 rects (acima do teto antigo 16)");
    CHECK(dev.commands_seen >= 6 + 20 * 2, "20 rects -> 20 transfer + 20 flush");
    // attach_backing_coalesced: 100 paginas contiguas -> 1 run.
    uint64_t big_pages[100];
    for (int i = 0; i < 100; ++i) big_pages[i] = 0x2000000ull + static_cast<uint64_t>(i) * 4096ull;
    uint32_t runs = 0;
    CHECK(gpu.attach_backing_coalesced(1, big_pages, 100, &runs), "attach_backing_coalesced contiguo");
    CHECK(runs == 1, "100 paginas contiguas -> 1 run");
    // Fragmentado: 5 paginas em 2 runs.
    uint64_t frag[5] = {0x1000ull, 0x2000ull, 0x3000ull, 0x5000ull, 0x6000ull};
    CHECK(gpu.attach_backing_coalesced(1, frag, 5, &runs), "attach_backing_coalesced fragmentado");
    CHECK(runs == 2, "5 paginas em 2 runs");
    // Fragmentado demais (> 1024 runs): recusa.
    static uint64_t many[2100];
    for (int i = 0; i < 2100; ++i) many[i] = 0x1000000ull + static_cast<uint64_t>(i) * 8192ull;
    CHECK(!gpu.attach_backing_coalesced(1, many, 2100, &runs), "2100 runs > 1024 recusa");
    // 4K e 8K contiguos: 1 run cada (o caminho antigo recusava > 1024 paginas).
    static uint64_t pages4k[8100];
    for (int i = 0; i < 8100; ++i) pages4k[i] = 0x3000000ull + static_cast<uint64_t>(i) * 4096ull;
    CHECK(gpu.attach_backing_coalesced(1, pages4k, 8100, &runs), "attach 4K (8100 paginas)");
    CHECK(runs == 1, "framebuffer 4K contiguo -> 1 run");
    static uint64_t pages8k[32400];
    for (int i = 0; i < 32400; ++i) pages8k[i] = 0x4000000ull + static_cast<uint64_t>(i) * 4096ull;
    CHECK(gpu.attach_backing_coalesced(1, pages8k, 32400, &runs), "attach 8K (32400 paginas)");
    CHECK(runs == 1, "framebuffer 8K contiguo -> 1 run");
    // Inspecao do comando ATTACH na linha (nr_entries = runs).
    RecordingTransport rec{};
    virtio_gpu::VirtioGpu gpu2{};
    CHECK(gpu2.init(&rec), "gpu2 init via RecordingTransport");
    uint32_t runs2 = 0;
    CHECK(gpu2.attach_backing_coalesced(7, frag, 5, &runs2), "gpu2 attach coalescido");
    CHECK(runs2 == 2, "gpu2: 2 runs");
    CHECK(rec.last_cmd_len == 32 + 2 * 16, "comando ATTACH tem 2 entradas");
    CHECK(rec.last_cmd[0] == 0x06 && rec.last_cmd[1] == 0x01 && rec.last_cmd[2] == 0x00 && rec.last_cmd[3] == 0x00,
          "comando ATTACH tipo 0x0106");
    // Hdr = CtrlHdr (24 B) + resource_id (4) + nr_entries (4): offset 28.
    uint32_t nent = static_cast<uint32_t>(rec.last_cmd[28]) | (static_cast<uint32_t>(rec.last_cmd[29]) << 8) |
                    (static_cast<uint32_t>(rec.last_cmd[30]) << 16) | (static_cast<uint32_t>(rec.last_cmd[31]) << 24);
    CHECK(nent == 2, "ATTACH nr_entries = 2 na linha");
    delete rings;

    // Erros: comando rejeitado, timeout e used id corrompido.
    Rings* rings2 = new (std::nothrow) Rings{};
    CHECK(rings2 != nullptr, "alocacao das virtqueues (erros)");
    FakeVirtioGpuDevice dev2{};
    dev2.bind(rings2, 64);
    dev2.disp_w = 800;
    dev2.disp_h = 600;
    QueueTransportReal tr2{};
    tr2.bind(nullptr, &rings2->ctrl, 64, rings2->cmd_buf, sizeof(rings2->cmd_buf),
             rings2->resp_buf, sizeof(rings2->resp_buf));
    tr2.set_pump(&FakeVirtioGpuDevice::pump_thunk, &dev2);
    virtio_gpu::VirtioGpu gpu3{};
    CHECK(gpu3.init(&tr2), "gpu3 init OK");
    dev2.fail_next_err = 0x1205;
    CHECK(!gpu3.create_2d(1, 64, 64), "comando rejeitado (0x1205) falha");
    dev2.never_respond = true;
    tr2.set_timeout_spins(100);
    CHECK(!gpu3.create_2d(1, 64, 64), "dispositivo sem resposta: timeout");
    CHECK(tr2.timeouts() == 1, "timeout contabilizado");
    dev2.never_respond = false;
    dev2.corrupt_used_id = true;
    CHECK(!gpu3.create_2d(1, 64, 64), "used id corrompido falha");
    CHECK(tr2.bad_used() == 1, "used id corrompido contabilizado");
    dev2.corrupt_used_id = false;
    CHECK(gpu3.create_2d(1, 64, 64), "apos os erros, o transporte se recupera");
    delete rings2;

    // Driver::attach sem dispositivo PCI: falha limpa.
    FakePciAccess pci{};
    Driver drv{};
    Rings rings3{};
    CHECK(!drv.attach(pci, rings3), "Driver::attach sem virtio-gpu PCI falha");
}

// ------------------------------------------------------------ compositor
static bool buffers_equal(const uint32_t* a, const uint32_t* b, size_t n) {
    for (size_t i = 0; i < n; ++i) if (a[i] != b[i]) return false;
    return true;
}

// Caso comparativo: caminho rapido (ladrilhos sujos) vs referencia
// linear. Invariantes: buffers finais bit-identicos; o caminho rapido
// nunca copia mais pixels que a referencia; quadro inteiro visita
// todos os ladrilhos (4K: 60x68 = 4080; 8K: 120x135 = 16200).
static void compositor_case(uint32_t w, uint32_t h, const uint32_t* rects, size_t nrects, bool full_frame) {
    size_t n = static_cast<size_t>(w) * h;
    uint32_t* fb_a = new (std::nothrow) uint32_t[n];
    uint32_t* fb_b = new (std::nothrow) uint32_t[n];
    uint32_t* sh_a = new (std::nothrow) uint32_t[n];
    uint32_t* sh_b = new (std::nothrow) uint32_t[n];
    uint32_t* back = new (std::nothrow) uint32_t[n];
    if (!fb_a || !fb_b || !sh_a || !sh_b || !back) {
        printf("    [SKIP] alocacao %ux%u (%.0f MiB/buffer) falhou no host\n", w, h,
               static_cast<double>(n) * 4.0 / 1048576.0);
        delete[] fb_a; delete[] fb_b; delete[] sh_a; delete[] sh_b; delete[] back;
        return;
    }
    // Contrato do dirty-rect: fora das areas sujas o quadro ja esta
    // apresentado (dst == shadow == src). Dentro das areas sujas o
    // conteudo antigo e 0 e o novo e o padrao. Sem isso a referencia
    // (que apresenta tudo) e o caminho rapido (que so apresenta o
    // sujo) nao seriam comparaveis.
    accel::DirtyList dirty{};
    if (full_frame) {
        dirty.add(accel::Rect{0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h)},
                  static_cast<int32_t>(w), static_cast<int32_t>(h));
    } else {
        for (size_t i = 0; i < nrects; ++i)
            dirty.add(accel::Rect{static_cast<int32_t>(rects[i * 4 + 0]), static_cast<int32_t>(rects[i * 4 + 1]),
                                  static_cast<int32_t>(rects[i * 4 + 2]), static_cast<int32_t>(rects[i * 4 + 3])},
                      static_cast<int32_t>(w), static_cast<int32_t>(h));
    }
    for (size_t i = 0; i < n; ++i) {
        back[i] = 0xFF000000u | static_cast<uint32_t>(i * 2654435761u);
        fb_a[i] = back[i]; fb_b[i] = back[i]; sh_a[i] = back[i]; sh_b[i] = back[i];
    }
    for (int r = 0; r < dirty.count; ++r) {
        const accel::Rect& dr = dirty.rects[r];
        for (int32_t y = dr.y; y < dr.y + dr.h; ++y)
            for (int32_t x = dr.x; x < dr.x + dr.w; ++x) {
                size_t i = static_cast<size_t>(y) * w + static_cast<size_t>(x);
                fb_a[i] = 0; fb_b[i] = 0; sh_a[i] = 0; sh_b[i] = 0;
            }
    }
    accel::CacheParams params{};
    accel::PresentStats st_accel{}, st_ref{};
    CHECK(accel::present_dirty_tiles(fb_a, sh_a, back, static_cast<int32_t>(w), static_cast<int32_t>(h),
                                     static_cast<int32_t>(w), params, false, dirty, &st_accel),
          "present_dirty_tiles executa");
    CHECK(accel::present_reference(fb_b, sh_b, back, static_cast<int32_t>(w), static_cast<int32_t>(h),
                                   static_cast<int32_t>(w), false, &st_ref),
          "present_reference executa");
    CHECK(buffers_equal(fb_a, fb_b, n), "compositor: acelerado == referencia (bit-identico)");
    CHECK(st_accel.pixels_copied == st_ref.pixels_copied, "compositor: pixels copiados iguais");
    if (full_frame) {
        uint32_t tiles_x = (w + 63) / 64, tiles_y = (h + 31) / 32;
        CHECK(st_accel.tiles_total == tiles_x * tiles_y, "compositor: quadro inteiro visita todos os tiles");
        CHECK(st_accel.pixels_copied == n && st_ref.pixels_copied == n,
              "compositor: quadro inteiro com tudo diferente copia todos os px");
    }
    delete[] fb_a; delete[] fb_b; delete[] sh_a; delete[] sh_b; delete[] back;
}

static void test_compositor_4k8k() {
    // Ladrilho com L1d padrao de 32 KiB: 64x32.
    accel::Tile t = accel::tile_for_cache(accel::CacheParams{});
    CHECK(t.w == 64 && t.h == 32, "ladrilho padrao 64x32 (L1d 32 KiB)");
    // 1080p com rects pequenos.
    const uint32_t r1080[8] = {100, 50, 200, 100, 1500, 900, 300, 150};
    compositor_case(1920, 1080, r1080, 2, false);
    // 4K: rect pequeno e quadro inteiro (60x68 = 4080 tiles).
    const uint32_t r4k[8] = {100, 50, 200, 100, 3000, 2000, 100, 100};
    compositor_case(3840, 2160, r4k, 2, false);
    compositor_case(3840, 2160, nullptr, 0, true);
    // 8K: rect pequeno e quadro inteiro (120x135 = 16200 tiles).
    const uint32_t r8k[8] = {100, 50, 200, 100, 7000, 4000, 100, 100};
    compositor_case(7680, 4320, r8k, 2, false);
    compositor_case(7680, 4320, nullptr, 0, true);
    // Rect pequeno em 8K toca poucos tiles: rect 100x100 em (100,50)
    // toca 3x4 = 12 tiles; em (7000,4000) toca 2x4 = 8 tiles.
    {
        const uint32_t w = 7680, h = 4320;
        size_t n = static_cast<size_t>(w) * h;
        uint32_t* fb = new (std::nothrow) uint32_t[n];
        uint32_t* sh = new (std::nothrow) uint32_t[n];
        uint32_t* back = new (std::nothrow) uint32_t[n];
        if (fb && sh && back) {
            for (size_t i = 0; i < n; ++i) { fb[i] = 0; sh[i] = 0; back[i] = 0xFF0000u; }
            accel::DirtyList dirty{};
            dirty.add(accel::Rect{100, 50, 100, 100}, static_cast<int32_t>(w), static_cast<int32_t>(h));
            dirty.add(accel::Rect{7000, 4000, 100, 100}, static_cast<int32_t>(w), static_cast<int32_t>(h));
            accel::PresentStats st{};
            CHECK(accel::present_dirty_tiles(fb, sh, back, static_cast<int32_t>(w), static_cast<int32_t>(h),
                                             static_cast<int32_t>(w), accel::CacheParams{}, false, dirty, &st),
                  "present_dirty_tiles 8K rect pequeno");
            CHECK(st.tiles_total == 20, "rect pequeno em 8K visita 20 tiles");
            CHECK(st.tiles_skipped == 0, "rect pequeno em 8K: nenhum tile pulado");
            CHECK(st.tiles_copied == 20, "rect pequeno em 8K: 20 tiles copiados");
            CHECK(st.pixels_copied > 0 && st.pixels_copied <= 20u * 64u * 32u,
                  "rect pequeno em 8K copia no maximo 20 tiles");
            delete[] fb; delete[] sh; delete[] back;
        } else {
            printf("    [SKIP] alocacao 8K (rect pequeno) falhou no host\n");
            delete[] fb; delete[] sh; delete[] back;
        }
    }
    // Dois rects disjuntos no mesmo tile: visitado uma vez.
    {
        const uint32_t w = 1920, h = 1080;
        size_t n = static_cast<size_t>(w) * h;
        uint32_t* fb = new (std::nothrow) uint32_t[n];
        uint32_t* sh = new (std::nothrow) uint32_t[n];
        uint32_t* back = new (std::nothrow) uint32_t[n];
        if (fb && sh && back) {
            for (size_t i = 0; i < n; ++i) { fb[i] = 0; sh[i] = 0; back[i] = 1; }
            accel::DirtyList dirty{};
            dirty.add(accel::Rect{10, 10, 5, 5}, static_cast<int32_t>(w), static_cast<int32_t>(h));
            dirty.add(accel::Rect{20, 20, 5, 5}, static_cast<int32_t>(w), static_cast<int32_t>(h));
            accel::PresentStats st{};
            CHECK(accel::present_dirty_tiles(fb, sh, back, static_cast<int32_t>(w), static_cast<int32_t>(h),
                                             static_cast<int32_t>(w), accel::CacheParams{}, false, dirty, &st),
                  "present_dirty_tiles tile compartilhado");
            CHECK(st.tiles_total == 1, "dois rects no mesmo tile: 1 visita");
            CHECK(st.tiles_copied == 1, "dois rects no mesmo tile: 1 copia");
            delete[] fb; delete[] sh; delete[] back;
        } else {
            printf("    [SKIP] alocacao 1080p (tile compartilhado) falhou\n");
            delete[] fb; delete[] sh; delete[] back;
        }
    }
    // Quadro inteiro 8K sem mudanca: todos os tiles pulados, 0 px.
    {
        const uint32_t w = 7680, h = 4320;
        size_t n = static_cast<size_t>(w) * h;
        uint32_t* fb = new (std::nothrow) uint32_t[n];
        uint32_t* sh = new (std::nothrow) uint32_t[n];
        uint32_t* back = new (std::nothrow) uint32_t[n];
        if (fb && sh && back) {
            for (size_t i = 0; i < n; ++i) { fb[i] = back[i] = 0x00AABBCCu; sh[i] = 0x00AABBCCu; }
            accel::DirtyList dirty{};
            dirty.add(accel::Rect{0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h)},
                      static_cast<int32_t>(w), static_cast<int32_t>(h));
            accel::PresentStats st{};
            CHECK(accel::present_dirty_tiles(fb, sh, back, static_cast<int32_t>(w), static_cast<int32_t>(h),
                                             static_cast<int32_t>(w), accel::CacheParams{}, false, dirty, &st),
                  "present_dirty_tiles 8K sem mudanca");
            CHECK(st.tiles_total == 16200, "8K: 16200 tiles visitados");
            CHECK(st.tiles_skipped == 16200, "8K sem mudanca: todos os tiles pulados");
            CHECK(st.pixels_copied == 0, "8K sem mudanca: 0 px copiados");
            delete[] fb; delete[] sh; delete[] back;
        } else {
            printf("    [SKIP] alocacao 8K (sem mudanca) falhou no host\n");
            delete[] fb; delete[] sh; delete[] back;
        }
    }
}

// --------------------------------------------------------- Shell / Central
struct CaptureSink {
    char buf[256] = "";
    static void line_fn(void* ctx, const char* text, int) {
        CaptureSink* c = static_cast<CaptureSink*>(ctx);
        kstd::strcpy_safe(c->buf, text, sizeof(c->buf));
    }
    shelldrv::LineSink sink() {
        shelldrv::LineSink s{};
        s.ctx = this;
        s.line = &line_fn;
        return s;
    }
};

static void test_shell_central() {
    btdet::Controller ctl{};
    bthci::Transport tr{};
    CaptureSink cap{};
    shelldrv::LineSink sink = cap.sink();
    shelldrv::cmd_bt_status(ctl, tr, sink, nullptr);
    CHECK(kstd::contains(cap.buf, "nao ligado"), "cmd_bt_status sem gerente: 'nao ligado'");
    // Gerente em espera de confirmacao: numero + dica.
    btprof::SspManager ssp{};
    const uint8_t peer[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    FakeCmdSink fake{};
    btprof::CmdSink cs = fake.sink();
    ssp.bind(&cs);
    uint8_t evt[32] = {};
    hci_event_conn_request(evt, peer);
    ssp.feed_event(evt, 12);
    hci_event_conn_complete(evt, peer, 0x0042);
    ssp.feed_event(evt, 13);
    uint8_t ucr[12] = {0x33, 10, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x40, 0xE2, 0x01, 0x00};
    ssp.feed_event(ucr, 12);
    CHECK(ssp.state() == btprof::SspState::WAIT_USER_CONFIRM, "SSP em espera de confirmacao");
    shelldrv::cmd_bt_status(ctl, tr, sink, &ssp);
    CHECK(kstd::contains(cap.buf, "123456"), "status mostra o numero 123456");
    CHECK(kstd::contains(cap.buf, "bt confirmar"), "status mostra a dica 'bt confirmar'");
    shelldrv::cmd_bt_confirm(ssp, true, sink);
    CHECK(kstd::contains(cap.buf, "confirmado"), "confirmacao aceita: 'confirmado'");
    CHECK(ssp.state() == btprof::SspState::WAIT_USER_CONFIRM, "apos confirmar: ainda WAIT_USER_CONFIRM ate o Simple Pairing Complete");
    // Confirmar sem pendencia: erro claro.
    btprof::SspManager idle{};
    shelldrv::cmd_bt_confirm(idle, true, sink);
    CHECK(kstd::contains(cap.buf, "nenhuma confirmacao pendente"), "erro: 'nenhuma confirmacao pendente'");
    // Central: aba Bluetooth com e sem texto de pareamento.
    btdet::Controller c2{};
    connectui::TabModel tab = connectui::bt_tab(c2, 0, "Aguardando confirmacao do usuario (123456)", 2);
    bool found = false;
    for (int i = 0; i < tab.n; ++i)
        if (kstd::contains(tab.lines[i].value, "123456")) found = true;
    CHECK(found, "bt_tab mostra o texto de pareamento SSP");
    connectui::TabModel tab2 = connectui::bt_tab(c2, 0);
    bool found2 = false;
    for (int i = 0; i < tab2.n; ++i)
        if (kstd::contains(tab2.lines[i].value, "SSP disponivel (gerente nao ligado)")) found2 = true;
    CHECK(found2, "bt_tab sem gerente: texto padrao");
}

} // namespace drv22_t

inline void test_drivers_v22() {
    drv22_t::test_hash_accel();
    drv22_t::test_btusb();
    drv22_t::test_ssp();
    drv22_t::test_a2dp();
    drv22_t::test_hfp();
    drv22_t::test_wifi_ath9k();
    drv22_t::test_virtio_gpu_real();
    drv22_t::test_compositor_4k8k();
    drv22_t::test_shell_central();
}
