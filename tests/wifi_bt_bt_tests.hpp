// Testes da frente Wi-Fi/Bluetooth — Bluetooth AR3012 (GiraOS Elite v4.5).
//
// Cobre o que o implementador Bluetooth entregou nesta frente:
// SSP (confirmacao numerica + rejeicao + criptografia do enlace),
// A2DP Sink (caps SBC, Config Request do peer, midia valida/invalida),
// HID boot (teclado/mouse), firmware AR3012 com SHA-256, pareados
// salvos com link key selada (nunca em claro no store nem em log),
// app Bluetooth ligada ao estado real, e a verificacao da hipotese
// "SBC A2DP" da v2.2 (largura do console).
//
// Standalone, sem Makefile:
//   g++ -std=c++20 -fsanitize=address,undefined -Wall -Wextra -Werror
//       -x c++ tests/wifi_bt_bt_tests.hpp -o /tmp/wifi_bt_bt_tests
//       && /tmp/wifi_bt_bt_tests
// (o main vem incluido; para incluir este arquivo numa suite maior,
// defina WIFI_BT_BT_NO_MAIN antes do include.)
// Tudo roda com backends simulados; nada aqui toca em hardware fisico,
// QEMU ou rede real.

#ifndef WIFI_BT_BT_TESTS_HPP
#define WIFI_BT_BT_TESTS_HPP
#include <cstdio>
#include <cstring>
#include "../include/types.hpp"
#include "../arch/bt_hci.hpp"
#include "../net/bt_profiles.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "../net/bt_saved.hpp"
#include "../net/bt_hci_transport.hpp"
#include "../net/bt_detect.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../kernel/console.hpp"
#include "../ui/app_bluetooth.hpp"

// Stub de saida serial: o Console referencia hal::serial_write, mas o
// teste nunca liga o espelho serial (mirror_serial_ = false).
namespace hal {
void serial_write(const char* /*str*/) {}
}  // namespace hal

namespace wifibt_bt_t {

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); } \
    else { ++g_fail; printf("  FALHOU: %s (linha %d)\n", (msg), __LINE__); } \
} while (0)

static void sha256_fn(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}

// Entropia deterministica para os testes (xorshift64; NAO e aleatoriedade
// real — so faz o sal/nonce avancar entre gravacoes, como o RNG do
// kernel faria em producao). O estado global avancando garante que duas
// gravacoes seguidas nunca repetem sal/nonce.
static uint64_t g_test_rng = 0x9E3779B97F4A7C15ull;
static bool test_entropy(void*, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        g_test_rng ^= g_test_rng << 13;
        g_test_rng ^= g_test_rng >> 7;
        g_test_rng ^= g_test_rng << 17;
        out[i] = static_cast<uint8_t>(g_test_rng >> 56);
    }
    return true;
}

// ---- fakes ------------------------------------------------------------
struct FakeCmdSink {
    uint8_t last_pkt[32] = {};
    size_t last_len = 0;
    static bool send_fn(void* ctx, const uint8_t* pkt, size_t len) {
        FakeCmdSink* f = static_cast<FakeCmdSink*>(ctx);
        if (!pkt || len > sizeof(f->last_pkt)) return false;
        memcpy(f->last_pkt, pkt, len);
        f->last_len = len;
        return true;
    }
    btprof::CmdSink sink() {
        btprof::CmdSink s{};
        s.ctx = this;
        s.send = &send_fn;
        return s;
    }
    bool last_was(uint16_t op) const {
        return last_len >= 3 &&
               static_cast<uint16_t>(last_pkt[0] | (last_pkt[1] << 8)) == op;
    }
};

struct FakeAclSink {
    uint16_t last_cid = 0;
    uint8_t last_payload[64] = {};
    size_t last_len = 0;
    static bool send_fn(void* ctx, uint16_t cid, const uint8_t* payload, uint16_t len) {
        FakeAclSink* f = static_cast<FakeAclSink*>(ctx);
        if (!payload || len > sizeof(f->last_payload)) return false;
        f->last_cid = cid;
        memcpy(f->last_payload, payload, len);
        f->last_len = len;
        return true;
    }
    btprof::AclSink sink() {
        btprof::AclSink s{};
        s.ctx = this;
        s.send = &send_fn;
        return s;
    }
};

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
};

// Leitor de firmware em memoria (mesmo contrato de fwverify::Reader).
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

static void hci_event_conn_request(uint8_t* out, const uint8_t addr[6]) {
    out[0] = 0x04; out[1] = 10;
    memcpy(out + 2, addr, 6);
    out[8] = 0x00; out[9] = 0x04; out[10] = 0x24;  // CoD: audio
    out[11] = 0x00;
}
static void hci_event_conn_complete(uint8_t* out, const uint8_t addr[6], uint16_t handle) {
    out[0] = 0x03; out[1] = 11;
    out[2] = 0x00;
    out[3] = static_cast<uint8_t>(handle & 0xFFu);
    out[4] = static_cast<uint8_t>(handle >> 8);
    memcpy(out + 5, addr, 6);
    out[11] = 0x01; out[12] = 0x00;
}

// Quadro SBC valido (mesma construcao de tests/drivers_v22_tests.hpp):
// 44,1 kHz, 16 blocos, joint stereo, 8 sub-bandas, bitpool 53, 119 bytes.
static size_t build_sbc_frame(uint8_t* out) {
    out[0] = 0x9C;
    out[1] = 0xBD;
    out[2] = 53;
    out[3] = 0x00;
    for (int i = 4; i < 119; ++i) out[i] = 0;
    uint8_t buf[16] = {};
    buf[0] = out[1];
    buf[1] = out[2];
    memcpy(buf + 2, out + 4, 9);
    out[3] = bt::crc8_sbc(buf, 16 + 72);
    return 119;
}

// ------------------------------------------------------------------ SSP
static void test_ssp() {
    printf("-- SSP: confirmacao numerica, rejeicao, criptografia\n");
    const uint8_t peer[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    uint8_t evt[32] = {};

    // Fluxo completo com codigo 123456 + confirmacao explicita.
    FakeCmdSink fake{};
    btprof::CmdSink sink = fake.sink();
    btprof::SspManager ssp{};
    ssp.bind(&sink);
    hci_event_conn_request(evt, peer);
    CHECK(ssp.feed_event(evt, 12), "SSP: Connection Request aceito");
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(ssp.feed_event(evt, 13), "SSP: Connection Complete");
    uint8_t ucr[12] = {0x33, 10, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x40, 0xE2, 0x01, 0x00};
    CHECK(ssp.feed_event(ucr, 12), "SSP: User Confirmation Request");
    CHECK(ssp.state() == btprof::SspState::WAIT_USER_CONFIRM, "SSP: WAIT_USER_CONFIRM");
    CHECK(ssp.numeric_value() == 123456, "SSP: codigo numerico = 123456");
    CHECK(ssp.confirm_pairing(true), "SSP: confirmacao explicita aceita");
    CHECK(fake.last_was(btprof::HCI_OP_USER_CONFIRM_REPLY), "SSP: User Confirmation Reply");
    uint8_t spc[9] = {0x36, 7, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(ssp.feed_event(spc, 9), "SSP: Simple Pairing Complete");
    CHECK(ssp.state() == btprof::SspState::PAIRED, "SSP: PAIRED");
    // Criptografia do enlace: Auth Requested -> Auth Complete -> Set Encryption.
    CHECK(ssp.request_encryption(), "SSP: request_encryption envia Auth Requested");
    CHECK(fake.last_was(btprof::HCI_OP_AUTH_REQUESTED), "SSP: opcode Auth Requested");
    uint8_t auth[5] = {0x06, 3, 0x00, 0x42, 0x00};
    CHECK(ssp.feed_event(auth, 5), "SSP: Auth Complete processado");
    CHECK(fake.last_was(btprof::HCI_OP_SET_CONN_ENCRYPTION), "SSP: Set Connection Encryption");
    CHECK(fake.last_pkt[5] == 0x01, "SSP: criptografia ligada (enable=1)");
    uint8_t enc[6] = {0x08, 4, 0x00, 0x42, 0x00, 0x01};
    CHECK(ssp.feed_event(enc, 6), "SSP: Encryption Change processado");
    CHECK(ssp.encrypted(), "SSP: enlace criptografado");

    // Rejeicao: o usuario diz que o codigo nao bate.
    btprof::SspManager s2{};
    s2.bind(&sink);
    hci_event_conn_request(evt, peer);
    CHECK(s2.feed_event(evt, 12), "SSP rejeicao: Connection Request");
    hci_event_conn_complete(evt, peer, 0x0043);
    CHECK(s2.feed_event(evt, 13), "SSP rejeicao: Connection Complete");
    CHECK(s2.feed_event(ucr, 12), "SSP rejeicao: User Confirmation Request");
    CHECK(s2.confirm_pairing(false), "SSP rejeicao: recusa explicita");
    CHECK(fake.last_was(btprof::HCI_OP_USER_CONFIRM_NEG_REPLY), "SSP rejeicao: Negative Reply");
    CHECK(s2.state() == btprof::SspState::FAILED, "SSP rejeicao: FAILED");

    // Codigo fora do intervalo nao entra em confirmacao (com conexao
    // ativa: em IDLE o evento e ignorado, nao falha).
    btprof::SspManager s3{};
    s3.bind(&sink);
    hci_event_conn_request(evt, peer);
    CHECK(s3.feed_event(evt, 12), "SSP: conecta p/ valor invalido");
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(s3.feed_event(evt, 13), "SSP: Connection Complete p/ valor invalido");
    uint8_t bad_num[12] = {0x33, 10, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F};
    CHECK(!s3.feed_event(bad_num, 12), "SSP: valor numerico > 999999 recusado");
    CHECK(s3.state() == btprof::SspState::FAILED, "SSP: valor invalido -> FAILED");

    // Sem conexao, pedir criptografia recusa.
    btprof::SspManager s4{};
    s4.bind(&sink);
    CHECK(!s4.request_encryption(), "SSP: criptografia sem conexao recusa");

    // restore_key: chave salva volta a tabela e responde Link Key Request.
    btprof::SspManager s5{};
    s5.bind(&sink);
    const uint8_t key[16] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                             0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10};
    CHECK(s5.restore_key(peer, key, 0), "SSP: restore_key aceita chave salva");
    uint8_t lkr[8] = {0x17, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s5.feed_event(lkr, 8), "SSP: Link Key Request com chave restaurada");
    CHECK(fake.last_was(btprof::HCI_OP_LINK_KEY_REPLY), "SSP: Link Key Reply da chave restaurada");
    CHECK(fake.last_pkt[9] == 0x01 && fake.last_pkt[24] == 0x10, "SSP: chave restaurada intacta");

    // [WIFI-BT 2026-12-08] C1 P1-3: LKN/SPC/UCR/UPR sem conexao ativa
    // sao IGNORADOS (nada muda, nada e marcado pareado).
    btprof::SspManager s6{};
    s6.bind(&sink);
    uint8_t lkn_idle[25] = {0x18, 23, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
                            0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                            0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x00};
    CHECK(!s6.feed_event(lkn_idle, 25), "SSP gate: LKN em IDLE recusado");
    uint8_t spc_idle[9] = {0x36, 7, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(!s6.feed_event(spc_idle, 9), "SSP gate: SPC em IDLE recusado");
    CHECK(!s6.feed_event(ucr, 12), "SSP gate: UCR em IDLE recusado");
    uint8_t upr_idle[8] = {0x34, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(!s6.feed_event(upr_idle, 8), "SSP gate: Passkey Request em IDLE recusado");
    CHECK(s6.state() == btprof::SspState::IDLE && s6.key_count() == 0,
          "SSP gate: IDLE intacto, nenhuma chave guardada");

    // [WIFI-BT 2026-12-08] C1 P0-5: link key de depuracao (0x03) e
    // sem MITM (0x04) sao RECUSADAS; 0x05 (autenticada) e aceita e
    // registra protecao MITM; 0x00 e aceita como sem MITM.
    auto connect_peer = [&](btprof::SspManager& m, uint16_t handle) {
        hci_event_conn_request(evt, peer);
        (void)m.feed_event(evt, 12);
        hci_event_conn_complete(evt, peer, handle);
        return m.feed_event(evt, 13);
    };
    btprof::SspManager s7a{};
    s7a.bind(&sink);
    CHECK(connect_peer(s7a, 0x0042), "SSP MITM: conecta p/ LKN debug");
    uint8_t lkn_dbg[25] = {0x18, 23, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
                           0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                           0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x03};
    CHECK(!s7a.feed_event(lkn_dbg, 25), "SSP MITM: LKN tipo 0x03 (debug) recusada");
    CHECK(s7a.state() == btprof::SspState::FAILED && s7a.key_count() == 0,
          "SSP MITM: debug -> FAILED sem guardar chave");
    btprof::SspManager s7b{};
    s7b.bind(&sink);
    CHECK(connect_peer(s7b, 0x0042), "SSP MITM: conecta p/ LKN 0x04");
    lkn_dbg[24] = 0x04;
    CHECK(!s7b.feed_event(lkn_dbg, 25), "SSP MITM: LKN tipo 0x04 (sem MITM) recusada");
    CHECK(s7b.key_count() == 0, "SSP MITM: 0x04 nao guarda chave");
    btprof::SspManager s7c{};
    s7c.bind(&sink);
    CHECK(connect_peer(s7c, 0x0042), "SSP MITM: conecta p/ LKN 0x05");
    lkn_dbg[24] = 0x05;
    CHECK(s7c.feed_event(lkn_dbg, 25), "SSP MITM: LKN tipo 0x05 aceita");
    CHECK(s7c.has_key(peer) && s7c.key_type_for(peer) == 0x05 && s7c.mitm_protected(),
          "SSP MITM: 0x05 registra com protecao MITM");
    uint8_t back_key[16] = {};
    CHECK(s7c.key_for(peer, back_key) && memcmp(back_key, lkn_dbg + 8, 16) == 0,
          "SSP MITM: key_for expos a chave guardada");
    btprof::SspManager s7d{};
    s7d.bind(&sink);
    CHECK(connect_peer(s7d, 0x0042), "SSP MITM: conecta p/ LKN 0x00");
    lkn_dbg[24] = 0x00;
    CHECK(s7d.feed_event(lkn_dbg, 25), "SSP MITM: LKN tipo 0x00 aceita");
    CHECK(!s7d.mitm_protected(), "SSP MITM: 0x00 e sem protecao MITM");

    // [WIFI-BT 2026-12-08] C1 P2-1: a 9a chave RECUSA (nada e
    // sobrescrito em silencio; a 1a continua intacta).
    btprof::SspManager s8{};
    s8.bind(&sink);
    for (int i = 0; i < 8; ++i) {
        uint8_t a[6] = {0x10, 0x20, 0x30, 0x40, 0x50, static_cast<uint8_t>(i)};
        uint8_t k[16] = {};
        for (int j = 0; j < 16; ++j) k[j] = static_cast<uint8_t>(i * 16 + j);
        CHECK(s8.restore_key(a, k, 0), "SSP cheia: chave 1..8 aceita");
    }
    uint8_t ninth[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x08};
    uint8_t k9[16] = {0xFF};
    CHECK(!s8.restore_key(ninth, k9, 0), "SSP cheia: 9a chave recusa");
    CHECK(s8.key_count() == 8, "SSP cheia: 8 chaves, nenhuma sobrescrita");
    uint8_t first[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x00};
    uint8_t lkr8[8] = {0x17, 6, 0x10, 0x20, 0x30, 0x40, 0x50, 0x00};
    CHECK(s8.feed_event(lkr8, 8), "SSP cheia: 1a chave ainda responde LKR");
    CHECK(s8.key_for(first, back_key) && back_key[0] == 0x00 && back_key[15] == 0x0F,
          "SSP cheia: 1a chave intacta");

    // [WIFI-BT 2026-12-08] C1 P2-3: Encryption Change com status != 0
    // ou handle errado nao liga a criptografia; com status 0 e modo 0,
    // desliga.
    btprof::SspManager s9{};
    s9.bind(&sink);
    CHECK(connect_peer(s9, 0x0042), "SSP enc: conecta");
    uint8_t enc_bad[6] = {0x08, 4, 0x05, 0x42, 0x00, 0x01};  // status 5
    CHECK(!s9.feed_event(enc_bad, 6), "SSP enc: status != 0 recusado");
    CHECK(!s9.encrypted(), "SSP enc: status != 0 nao criptografa");
    uint8_t enc_other[6] = {0x08, 4, 0x00, 0x43, 0x00, 0x01};  // outro handle
    CHECK(!s9.feed_event(enc_other, 6), "SSP enc: outro handle recusado");
    CHECK(!s9.encrypted(), "SSP enc: outro handle nao criptografa");
    uint8_t enc_off[6] = {0x08, 4, 0x00, 0x42, 0x00, 0x00};  // modo 0
    CHECK(s9.feed_event(enc_off, 6), "SSP enc: modo 0 aceito");
    CHECK(!s9.encrypted(), "SSP enc: modo 0 deixa sem criptografia");
    CHECK(s9.feed_event(enc, 6), "SSP enc: modo 1 aceito");
    CHECK(s9.encrypted(), "SSP enc: modo 1 criptografa");

    // [WIFI-BT 2026-12-08] C1 P2-10: confirmacao com prazo de 30 s
    // amarrado ao (peer, numerico); segundo UCR de outro peer recusa.
    btprof::SspManager s10{};
    s10.bind(&sink);
    s10.set_clock(1000);
    CHECK(connect_peer(s10, 0x0042), "SSP prazo: conecta");
    CHECK(s10.feed_event(ucr, 12), "SSP prazo: UCR");
    CHECK(s10.confirm_deadline_ms() == 1000 + 30000, "SSP prazo: deadline = t+30s");
    CHECK(s10.confirm_pending_for(peer, 123456), "SSP prazo: pendente p/ (peer, 123456)");
    uint8_t other[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    uint8_t ucr_other[12] = {0x33, 10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x40, 0xE2, 0x01, 0x00};
    CHECK(!s10.feed_event(ucr_other, 12), "SSP prazo: 2o UCR de outro peer recusa");
    CHECK(s10.numeric_value() == 123456, "SSP prazo: numerico original intacto");
    CHECK(!s10.confirm_pairing(true, 1000 + 30001), "SSP prazo: confirmar 1 ms apos o prazo recusa");
    CHECK(s10.state() == btprof::SspState::FAILED, "SSP prazo: expirou -> FAILED");
    btprof::SspManager s10b{};
    s10b.bind(&sink);
    s10b.set_clock(1000);
    CHECK(connect_peer(s10b, 0x0042), "SSP prazo: conecta (2)");
    CHECK(s10b.feed_event(ucr, 12), "SSP prazo: UCR (2)");
    CHECK(!s10b.confirm_expired(), "SSP prazo: nao expirou dentro do prazo");
    CHECK(s10b.confirm_pairing(true, 1000 + 30000), "SSP prazo: confirmar exatamente no limite aceita");
    CHECK(s10b.state() == btprof::SspState::WAIT_USER_CONFIRM,
          "SSP prazo: segue aguardando o SPC apos confirmar no limite");

    // [WIFI-BT 2026-12-08] C2 P2-5: segundo pareamento concorrente recusa.
    btprof::SspManager s11{};
    s11.bind(&sink);
    CHECK(connect_peer(s11, 0x0042), "SSP conc: conecta");
    CHECK(!s11.start_pairing(other), "SSP conc: start_pairing em curso recusa");
    CHECK(s11.state() == btprof::SspState::CONNECTED, "SSP conc: start espurio nao mata o pareamento");
    CHECK(!s11.confirm_pairing(true), "SSP conc: confirmar fora da janela recusa");
    CHECK(s11.state() == btprof::SspState::CONNECTED, "SSP conc: confirmar espurio nao mata o pareamento");
    uint8_t cr_other[12] = {0x04, 10, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00};
    CHECK(!s11.feed_event(cr_other, 12), "SSP conc: Connection Request em curso recusa");
    CHECK(s11.state() == btprof::SspState::CONNECTED, "SSP conc: pareamento original segue vivo");
    // Connection Complete sem tentativa (IDLE) nao cria conexao do nada.
    btprof::SspManager s11b{};
    s11b.bind(&sink);
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(!s11b.feed_event(evt, 13), "SSP conc: Connection Complete em IDLE recusa");
    CHECK(s11b.state() == btprof::SspState::IDLE, "SSP conc: IDLE intacto apos Complete espurio");
    // Connection Request cruzado (outro peer paginando enquanto nos
    // paginamos) e ignorado, sem derrubar a tentativa em curso.
    btprof::SspManager s11c{};
    s11c.bind(&sink);
    CHECK(s11c.start_pairing(peer), "SSP conc: start_pairing p/ cruzado");
    CHECK(!s11c.feed_event(cr_other, 12), "SSP conc: Connection Request cruzado recusa");
    CHECK(s11c.state() == btprof::SspState::WAIT_CONN_COMPLETE, "SSP conc: segue aguardando apos cruzado");
    // Connection Complete de outro peer e ignorado, sem derrubar.
    hci_event_conn_complete(evt, other, 0x0043);
    CHECK(!s11c.feed_event(evt, 13), "SSP conc: Connection Complete de outro peer recusa");
    CHECK(s11c.state() == btprof::SspState::WAIT_CONN_COMPLETE, "SSP conc: segue aguardando apos outro peer");

    // [WIFI-BT 2026-12-08] C1 P0-5/C2 P2-5: peer sem entrada/saida
    // (NoIO) nao faz UCR; passkey request e NEGADO (nunca PIN fixo).
    btprof::SspManager s12{};
    s12.bind(&sink);
    CHECK(connect_peer(s12, 0x0042), "SSP noio: conecta");
    uint8_t iocap_noio[11] = {0x32, 9, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x03, 0x00, 0x00};
    CHECK(s12.feed_event(iocap_noio, 11), "SSP noio: IO Capability Response NoIO aceito");
    CHECK(s12.peer_announced_no_io(), "SSP noio: peer marcado NoIO");
    CHECK(!s12.feed_event(ucr, 12), "SSP noio: UCR de peer NoIO recusado");
    btprof::SspManager s13{};
    s13.bind(&sink);
    CHECK(connect_peer(s13, 0x0042), "SSP upr: conecta");
    uint8_t upr[8] = {0x34, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(s13.feed_event(upr, 8), "SSP upr: Passkey Request com conexao aceito");
    CHECK(fake.last_was(btprof::HCI_OP_USER_PASSKEY_NEG_REPLY),
          "SSP upr: Passkey NEGADO (nunca PIN fixo)");
    CHECK(s13.state() == btprof::SspState::CONNECTED, "SSP upr: estado segue, sem PAIRED");
}

// ------------------------------------------------------------------ A2DP
static void test_a2dp() {
    printf("-- A2DP Sink: caps SBC, Config Request do peer, midia\n");
    // Caps: 44,1k + 48k, joint + stereo, blocos 16, sub-bandas 8, loudness, bp 2..53.
    uint8_t info[4] = {0x20 | 0x10 | 0x01 | 0x02, 0x10 | 0x04 | 0x02, 2, 53};
    btprof::SbcCaps caps{};
    CHECK(btprof::parse_sbc_caps(info, 4, caps) && caps.valid, "A2DP: caps SBC validas");
    btprof::SbcCaps cfg{};
    uint8_t chosen[4] = {};
    CHECK(btprof::choose_sbc_config(caps, cfg, chosen), "A2DP: configuracao SBC escolhida");
    CHECK(chosen[0] == 0x21 && chosen[1] == 0x16 && chosen[2] == 53 && chosen[3] == 53,
          "A2DP: SBC 44,1k joint bp 53");
    CHECK(!btprof::parse_sbc_caps(info, 3, caps), "A2DP: caps curtas recusadas");
    uint8_t bad_info[4] = {0x00, 0x00, 0, 0};
    CHECK(!btprof::parse_sbc_caps(bad_info, 4, caps), "A2DP: caps vazias invalidas");

    FakeAclSink fake{};
    btprof::AclSink sink = fake.sink();
    btprof::A2dpSink a2dp{};
    a2dp.bind(&sink);
    CHECK(a2dp.start(), "A2DP: start envia Connect Request");
    uint8_t conn_rsp[12] = {0x03, 0x01, 0x08, 0x00, 0x41, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(a2dp.feed_l2cap(0x0001, conn_rsp, sizeof(conn_rsp)), "A2DP: Connect Response");
    CHECK(fake.last_payload[0] == 0x04, "A2DP: Config Request enviado");
    // NOVO: o peer envia o Config Request dele e espera resposta.
    uint8_t cfg_req[12] = {0x04, 0x09, 0x08, 0x00, 0x40, 0x00, 0x00, 0x00, 0x01, 0x02, 0x00, 0x04};
    CHECK(a2dp.feed_l2cap(0x0001, cfg_req, sizeof(cfg_req)), "A2DP: Config Request do peer aceito");
    CHECK(fake.last_cid == 0x0001 && fake.last_payload[0] == 0x05, "A2DP: Config Response enviado");
    CHECK(fake.last_payload[1] == 0x09, "A2DP: Config Response com o ident do pedido");
    CHECK(fake.last_payload[8] == 0x00 && fake.last_payload[9] == 0x00,
          "A2DP: Config Response com result 0 (sucesso)");
    CHECK(a2dp.peer_config_ok(), "A2DP: peer_config_ok apos responder");
    CHECK(a2dp.state() == btprof::A2dpState::L2CAP_CONFIGURING,
          "A2DP: ainda configurando ate a nossa Config Response");
    uint8_t cfg_rsp[10] = {0x05, 0x02, 0x06, 0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(a2dp.feed_l2cap(0x0001, cfg_rsp, sizeof(cfg_rsp)), "A2DP: Config Response aceito");
    CHECK(fake.last_payload[1] == 0x01, "A2DP: Discover enviado");
    uint8_t disc_rsp[6] = {0x12, 0x01, 0x04, 0x00, 0x08, 0x08};
    CHECK(a2dp.feed_l2cap(0x0040, disc_rsp, sizeof(disc_rsp)), "A2DP: Discover Response");
    CHECK(a2dp.acp_seid() == 2, "A2DP: SEP sink de audio = SEID 2");
    // [WIFI-BT 2026-12-08] C1 P2-5: cada resposta traz o rotulo do
    // comando que a gerou (Discover=1, GetCaps=2, SetConfig=3, Open=4,
    // Start=5). Resposta com rotulo errado e ignorada.
    uint8_t caps_rsp[12] = {0x22, 0x02, 0x01, 0x00, 0x07, 0x06, 0x00, 0x00, 0x33, 0x16, 0x02, 0x35};
    CHECK(a2dp.feed_l2cap(0x0040, caps_rsp, sizeof(caps_rsp)), "A2DP: GetCapabilities Response");
    CHECK(a2dp.peer_caps().rate_44100 && a2dp.peer_caps().bitpool_max == 53, "A2DP: caps do peer");
    uint8_t setcfg_rsp[2] = {0x32, 0x03};
    CHECK(a2dp.feed_l2cap(0x0040, setcfg_rsp, sizeof(setcfg_rsp)), "A2DP: SetConfig Response");
    uint8_t open_rsp[2] = {0x42, 0x06};
    CHECK(a2dp.feed_l2cap(0x0040, open_rsp, sizeof(open_rsp)), "A2DP: Open Response");
    uint8_t start_rsp[2] = {0x52, 0x07};
    CHECK(a2dp.feed_l2cap(0x0040, start_rsp, sizeof(start_rsp)), "A2DP: Start Response");
    CHECK(a2dp.state() == btprof::A2dpState::STREAMING, "A2DP: STREAMING");
    CHECK(a2dp.sample_rate() == 44100, "A2DP: taxa 44100 Hz");

    // Midia: quadro valido, CRC ruim, versao RTP errada.
    uint8_t sbc[119];
    CHECK(build_sbc_frame(sbc) == 119, "A2DP: quadro SBC tem 119 bytes");
    CHECK(bt::validate_sbc_crc(sbc, 119), "A2DP: CRC do quadro SBC valido");
    uint8_t media[12 + 119];
    media[0] = 0x80; media[1] = 0x60;
    media[2] = 0x00; media[3] = 0x01;
    for (int i = 4; i < 12; ++i) media[i] = 0;
    memcpy(media + 12, sbc, 119);
    CHECK(a2dp.feed_media(media, sizeof(media)), "A2DP: midia com quadro valido");
    CHECK(a2dp.frames_ok() == 1 && a2dp.frames_bad() == 0, "A2DP: 1 quadro valido");
    media[3] = 0x04;
    media[12 + 3] ^= 0xFF;
    CHECK(!a2dp.feed_media(media, sizeof(media)), "A2DP: quadro com CRC ruim rejeitado");
    CHECK(a2dp.frames_bad() == 1, "A2DP: quadro ruim contabilizado");
    media[12 + 3] ^= 0xFF;
    media[0] = 0x40;
    CHECK(!a2dp.feed_media(media, sizeof(media)), "A2DP: versao RTP errada rejeitada");
    media[0] = 0x80;
    // [WIFI-BT 2026-12-08] C2 P2-5: payload type != 96 e SSRC que
    // troca no meio do fluxo sao rejeitados e contados.
    uint8_t bad_pt[12 + 119];
    memcpy(bad_pt, media, sizeof(bad_pt));
    bad_pt[1] = 0x00;  // PT 0 (PCMU), nao SBC
    bad_pt[3] = 0x05;
    CHECK(!a2dp.feed_media(bad_pt, sizeof(bad_pt)), "A2DP: PT != 96 rejeitado");
    CHECK(a2dp.frames_bad() == 3, "A2DP: PT errado contabilizado");
    uint8_t bad_ssrc[12 + 119];
    memcpy(bad_ssrc, media, sizeof(bad_ssrc));
    bad_ssrc[3] = 0x05;
    bad_ssrc[8] = 0x11; bad_ssrc[9] = 0x22; bad_ssrc[10] = 0x33; bad_ssrc[11] = 0x44;
    CHECK(!a2dp.feed_media(bad_ssrc, sizeof(bad_ssrc)), "A2DP: SSRC trocado rejeitado");
    CHECK(a2dp.frames_bad() == 4, "A2DP: SSRC trocado contabilizado");
    // [WIFI-BT 2026-12-08] C1 P2-5: resposta AVDTP com rotulo/sinal
    // de comando ja respondido e ignorada (nao muda o estado).
    uint8_t stale[2] = {0x32, 0x03};  // SetConfig accept, rotulo 3 (velho)
    CHECK(!a2dp.feed_l2cap(0x0040, stale, sizeof(stale)), "A2DP: resposta com rotulo velho ignorada");
    CHECK(a2dp.state() == btprof::A2dpState::STREAMING, "A2DP: rotulo velho nao muda o estado");
    uint8_t wrong_sig[2] = {0x52, 0x06};  // rotulo 5, sinal Open (nao Start)
    CHECK(!a2dp.feed_l2cap(0x0040, wrong_sig, sizeof(wrong_sig)), "A2DP: sinal errado ignorado");
    CHECK(a2dp.state() == btprof::A2dpState::STREAMING, "A2DP: sinal errado nao muda o estado");
    // NOVO: Disconnect Request do peer responde e volta ao ocioso.
    uint8_t disc_req[8] = {0x06, 0x05, 0x04, 0x00, 0x41, 0x00, 0x40, 0x00};
    CHECK(a2dp.feed_l2cap(0x0001, disc_req, sizeof(disc_req)), "A2DP: Disconnect Request aceito");
    CHECK(fake.last_payload[0] == 0x07, "A2DP: Disconnect Response enviado");
    CHECK(a2dp.state() == btprof::A2dpState::IDLE, "A2DP: apos Disconnect: IDLE");

    // [WIFI-BT 2026-12-08] C1 P0-5: com o gate de criptografia armado,
    // o sink nao inicia sem enlace criptografado.
    btprof::A2dpSink a2dp2{};
    a2dp2.bind(&sink);
    a2dp2.require_encryption(true);
    CHECK(!a2dp2.start(), "A2DP gate: start sem criptografia recusa");
    CHECK(a2dp2.state() == btprof::A2dpState::FAILED, "A2DP gate: start recusado poe FAILED");
    a2dp2.set_link_encrypted(true);
    CHECK(a2dp2.start(), "A2DP gate: start com criptografia aceita");
    a2dp2.set_link_encrypted(false);
    CHECK(!a2dp2.start(), "A2DP gate: start apos perder a criptografia recusa");
    CHECK(a2dp2.state() == btprof::A2dpState::FAILED, "A2DP gate: 2a recusa tambem poe FAILED");
    a2dp2.set_link_encrypted(true);
    CHECK(a2dp2.start(), "A2DP gate: com criptografia de volta, start recupera");
}

// ------------------------------------------------------------------ HFP
static void test_hfp() {
    printf("-- HFP: SLC pronta, audio SCO ausente (honesto)\n");
    FakeHfpSink fake{};
    btprof::HfpSink sink = fake.sink();
    btprof::HfpHf hfp{};
    hfp.bind(&sink);
    CHECK(!hfp.audio_sco(), "HFP: sem audio SCO (sem isocrono USB)");
    CHECK(hfp.start_slc(), "HFP: start_slc envia AT+BRSF");
    const char* brsf = "+BRSF: 63\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(brsf), kstd::strlen(brsf)), "HFP: +BRSF");
    const char* cind_test = "+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0,3)),(\"signal\",(0,5)),(\"roam\",(0,1)),(\"battchg\",(0,5)),(\"callheld\",(0,2))\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(cind_test), kstd::strlen(cind_test)), "HFP: +CIND=?");
    const char* cind_read = "+CIND: 1,0,0,3,0,5\r\nOK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(cind_read), kstd::strlen(cind_read)), "HFP: +CIND?");
    CHECK(hfp.ind_service() == 1 && hfp.ind_signal() == 3 && hfp.ind_battchg() == 5,
          "HFP: indicadores lidos");
    const char* ok = "OK\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)), "HFP: OK do CMER");
    CHECK(hfp.slc_ready(), "HFP: SLC pronta");
    const char* ring = "RING\r\n";
    CHECK(hfp.feed(reinterpret_cast<const uint8_t*>(ring), kstd::strlen(ring)), "HFP: RING");
    CHECK(hfp.call() == btprof::HfpCall::RINGING, "HFP: tocando");
    CHECK(hfp.answer(), "HFP: answer envia ATA");
    CHECK(hfp.hangup(), "HFP: hangup envia AT+CHUP");

    // [WIFI-BT 2026-12-08] C1 P2-4: "OK" sozinho nao avanca a SLC:
    // cada passo exige a resposta intermediaria correspondente.
    btprof::HfpHf h2{};
    h2.bind(&sink);
    CHECK(h2.start_slc(), "HFP gate: start_slc");
    CHECK(!h2.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)),
          "HFP gate: OK sem +BRSF nao avanca");
    CHECK(!h2.slc_ready(), "HFP gate: SLC nao pronta apos OK solto");
    const char* brsf_only = "+BRSF: 63\r\n";
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(brsf_only), kstd::strlen(brsf_only)),
          "HFP gate: +BRSF sozinho aceito");
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)),
          "HFP gate: OK apos +BRSF avanca");
    const char* cind_read_no_ok = "+CIND: 1,0,0,3,0,5\r\n";
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(cind_read_no_ok), kstd::strlen(cind_read_no_ok)),
          "HFP gate: +CIND lido fora de ordem e ignorado (nao falha o feed)");
    CHECK(!h2.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)),
          "HFP gate: OK apos +CIND fora de ordem nao avanca (falta o teste)");
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(cind_test), kstd::strlen(cind_test)),
          "HFP gate: +CIND=? aceito no passo certo");
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(cind_read), kstd::strlen(cind_read)),
          "HFP gate: +CIND? apos o teste avanca");
    CHECK(h2.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)),
          "HFP gate: OK do CMER fecha a SLC");
    CHECK(h2.slc_ready(), "HFP gate: SLC pronta com a sequencia certa");

    // [WIFI-BT 2026-12-08] C1 P2-4: indicador fora do intervalo falha.
    btprof::HfpHf h3{};
    h3.bind(&sink);
    CHECK(h3.start_slc(), "HFP range: start_slc");
    CHECK(h3.feed(reinterpret_cast<const uint8_t*>(brsf), kstd::strlen(brsf)), "HFP range: +BRSF");
    CHECK(h3.feed(reinterpret_cast<const uint8_t*>(cind_test), kstd::strlen(cind_test)),
          "HFP range: +CIND=?");
    const char* cind_bad = "+CIND: 1,0,0,9,0,5\r\nOK\r\n";  // signal 9 > 5
    CHECK(!h3.feed(reinterpret_cast<const uint8_t*>(cind_bad), kstd::strlen(cind_bad)),
          "HFP range: +CIND com signal 9 recusado");
    CHECK(!h3.slc_ready(), "HFP range: SLC nao fecha com indicador invalido");
    const char* ciev_bad = "+CIEV: 8,1\r\n";  // indice 8 nao existe
    CHECK(h3.feed(reinterpret_cast<const uint8_t*>(ciev_bad), kstd::strlen(ciev_bad)),
          "HFP range: +CIEV de indice desconhecido ignorado (nao falha)");
    const char* ciev_range = "+CIEV: 4,9\r\n";  // signal max 5
    CHECK(!h3.feed(reinterpret_cast<const uint8_t*>(ciev_range), kstd::strlen(ciev_range)),
          "HFP range: +CIEV com valor fora do intervalo falha");

    // [WIFI-BT 2026-12-08] C2 P2-5: linha partida entre dois feeds funciona.
    btprof::HfpHf h4{};
    h4.bind(&sink);
    CHECK(h4.start_slc(), "HFP split: start_slc");
    CHECK(h4.feed(reinterpret_cast<const uint8_t*>("+BRS"), 4), "HFP split: 1a metade aceita");
    CHECK(!h4.slc_ready(), "HFP split: nada pronto no meio da linha");
    CHECK(h4.feed(reinterpret_cast<const uint8_t*>("F: 63\r\nOK\r\n"), kstd::strlen("F: 63\r\nOK\r\n")),
          "HFP split: 2a metade completa a linha");
    CHECK(h4.feed(reinterpret_cast<const uint8_t*>(cind_test), kstd::strlen(cind_test)),
          "HFP split: +CIND=? apos linha partida");
    CHECK(h4.feed(reinterpret_cast<const uint8_t*>(cind_read), kstd::strlen(cind_read)),
          "HFP split: +CIND? apos linha partida");
    CHECK(h4.feed(reinterpret_cast<const uint8_t*>(ok), kstd::strlen(ok)), "HFP split: OK do CMER");
    CHECK(h4.slc_ready(), "HFP split: SLC pronta com linha partida");

    // [WIFI-BT 2026-12-08] C1 P0-5: gate de criptografia no HFP.
    btprof::HfpHf h5{};
    h5.bind(&sink);
    h5.require_encryption(true);
    CHECK(!h5.start_slc(), "HFP gate: start_slc sem criptografia recusa");
    h5.set_link_encrypted(true);
    CHECK(h5.start_slc(), "HFP gate: start_slc com criptografia aceita");
}

// ------------------------------------------------------------------ HID
static void test_hid() {
    printf("-- HID boot: teclado e mouse pelo L2CAP\n");
    bt_stack::Ar3012BluetoothStack st{};
    static const uint8_t fw[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                   17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
    uint8_t fw_sha[32];
    sha256_fn(fw, sizeof(fw), fw_sha);
    CHECK(st.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), fw_sha, sha256_fn),
          "HID: stack com firmware verificado");
    const uint8_t kbd[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t mouse[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(st.add_discovered(kbd, "Teclado BT", bt_stack::DeviceClass::KEYBOARD, -60, false),
          "HID: teclado descoberto");
    CHECK(st.add_discovered(mouse, "Mouse BT", bt_stack::DeviceClass::OTHER, -65, false),
          "HID: mouse descoberto");
    CHECK(st.mark_paired_after_ssp(kbd) && st.mark_paired_after_ssp(mouse),
          "HID: dispositivos marcados pareados/conectados");
    // [WIFI-BT 2026-12-08] C1 P2-6: sem canal L2CAP de interrupcao
    // (PSM 0x0013) aberto, o relatorio HID recusa mesmo pareado.
    uint8_t kbd_rep_pre[8] = {0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(!st.feed_hid_interrupt(kbd, kbd_rep_pre, sizeof(kbd_rep_pre)),
          "HID gate: sem canal, relatorio recusa");
    CHECK(st.open_l2cap(kbd, bt_stack::PSM_HID_INTR), "HID: abre canal de interrupcao do teclado");
    CHECK(st.open_l2cap(mouse, bt_stack::PSM_HID_INTR), "HID: abre canal de interrupcao do mouse");
    CHECK(st.has_l2cap_channel(kbd, bt_stack::PSM_HID_INTR), "HID: canal de interrupcao aberto");
    CHECK(!st.has_l2cap_channel(kbd, bt_stack::PSM_HID_CTRL), "HID: sem canal de controle");
    // Teclado: Shift + 'a' (modificador 0x02, usage 0x04).
    uint8_t kbd_rep[8] = {0x02, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(st.feed_hid_interrupt(kbd, kbd_rep, sizeof(kbd_rep)), "HID: relatorio de teclado aceito");
    CHECK(st.hid_input().is_pressed(0x04), "HID: tecla 'a' pressionada");
    CHECK(st.hid_input().key_state().modifiers == 0x02, "HID: modificador Shift");
    CHECK(st.hid_input().pressed_count() == 1, "HID: 1 tecla pressionada");
    char nm[16] = "";
    CHECK(bt_stack::BtHidInput::key_name(0x04, nm, sizeof(nm)) && kstd::streq(nm, "a"),
          "HID: usage 0x04 = 'a'");
    CHECK(bt_stack::BtHidInput::key_name(0x28, nm, sizeof(nm)) && kstd::streq(nm, "Enter"),
          "HID: usage 0x28 = Enter");
    CHECK(!bt_stack::BtHidInput::key_name(0x00, nm, sizeof(nm)), "HID: usage 0x00 sem nome");
    // Solta tudo.
    uint8_t kbd_rel[8] = {};
    CHECK(st.feed_hid_interrupt(kbd, kbd_rel, sizeof(kbd_rel)), "HID: relatorio vazio aceito");
    CHECK(st.hid_input().pressed_count() == 0, "HID: nenhuma tecla apos soltar");
    // Mouse: botao esquerdo + dx 5 + dy -3 + roda 1.
    uint8_t mouse_rep[4] = {0x01, 0x05, 0xFD, 0x01};
    CHECK(st.feed_hid_interrupt(mouse, mouse_rep, sizeof(mouse_rep)), "HID: relatorio de mouse aceito");
    CHECK(st.hid_input().mouse_state().buttons == 0x01, "HID: botao esquerdo");
    CHECK(st.hid_input().mouse_state().dx == 5 && st.hid_input().mouse_state().dy == -3,
          "HID: dx=5 dy=-3");
    CHECK(st.hid_input().mouse_state().wheel == 1, "HID: roda=1");
    // Relatorios curtos sao rejeitados e contados.
    uint8_t curto[2] = {0x01, 0x02};
    CHECK(!st.feed_hid_interrupt(kbd, curto, sizeof(curto)), "HID: relatorio curto rejeitado");
    CHECK(st.hid_input().reports_bad() == 1, "HID: relatorio ruim contabilizado");
    // Desconhecido nao alimenta HID.
    const uint8_t ghost[6] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    CHECK(!st.feed_hid_interrupt(ghost, kbd_rep, sizeof(kbd_rep)), "HID: desconhecido recusado");
    // [WIFI-BT 2026-12-08] C1 P2-6: canal nao abre para desconhecido.
    CHECK(!st.open_l2cap(ghost, bt_stack::PSM_HID_INTR), "HID gate: canal p/ desconhecido recusa");
    CHECK(!st.has_l2cap_channel(ghost, bt_stack::PSM_HID_INTR), "HID gate: sem canal p/ desconhecido");
}

// ------------------------------------------------------- firmware AR3012
static void test_firmware() {
    printf("-- Firmware AR3012: SHA-256 verificado antes de carregar\n");
    static const uint8_t fw[64] = {
        0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
        0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
        0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0,
        0xB0, 0xC0, 0xD0, 0xE0, 0xF0, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B};
    uint8_t good_sha[32];
    sha256_fn(fw, sizeof(fw), good_sha);
    uint8_t bad_sha[32];
    for (int i = 0; i < 32; ++i) bad_sha[i] = good_sha[i];
    bad_sha[31] ^= 0x01;

    CHECK(bt_stack::Ar3012BluetoothStack::verify_firmware_blob(fw, sizeof(fw), good_sha, sha256_fn),
          "FW: blob com SHA certo verifica");
    CHECK(!bt_stack::Ar3012BluetoothStack::verify_firmware_blob(fw, sizeof(fw), bad_sha, sha256_fn),
          "FW: blob com SHA errado recusado");
    CHECK(!bt_stack::Ar3012BluetoothStack::verify_firmware_blob(fw, sizeof(fw), nullptr, sha256_fn),
          "FW: sem hash fixado recusado (UNPINNED)");
    CHECK(!bt_stack::Ar3012BluetoothStack::verify_firmware_blob(fw, sizeof(fw), good_sha, nullptr),
          "FW: sem funcao SHA recusado");

    bt_stack::Ar3012BluetoothStack st{};
    CHECK(!st.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), bad_sha, sha256_fn),
          "FW: init com SHA errado recusa");
    CHECK(st.firmware_status() == fwverify::Status::HASH_MISMATCH,
          "FW: status HASH_MISMATCH apos SHA errado");
    CHECK(!st.firmware_loaded(), "FW: firmware nao carregado apos SHA errado");
    CHECK(st.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), good_sha, sha256_fn),
          "FW: init com SHA certo carrega");
    CHECK(st.firmware_loaded() && st.firmware_status() == fwverify::Status::OK,
          "FW: status OK apos SHA certo");

    // Via leitor (padrao drivers_tests.hpp:116-161): arquivo em /disco/firmware/.
    static const MemFile files[] = {
        {"/disco/firmware/ar3k-ramps.bin", fw, sizeof(fw)},
    };
    MemStore ms{files, 1};
    fwverify::Reader reader = ms.reader();
    uint8_t buf[128];
    bt_stack::Ar3012BluetoothStack st2{};
    CHECK(st2.load_firmware_verified(0x0CF3, 0xE005, "ar3k-ramps.bin", good_sha, &reader,
                                    sha256_fn, buf, sizeof(buf)),
          "FW: load via leitor com SHA certo carrega");
    CHECK(st2.firmware_loaded(), "FW: firmware carregado via leitor");
    bt_stack::Ar3012BluetoothStack st3{};
    CHECK(!st3.load_firmware_verified(0x0CF3, 0xE005, "ar3k-ramps.bin", bad_sha, &reader,
                                     sha256_fn, buf, sizeof(buf)),
          "FW: load via leitor com SHA errado recusa");
    CHECK(st3.firmware_status() == fwverify::Status::HASH_MISMATCH,
          "FW: load via leitor: HASH_MISMATCH");
    bt_stack::Ar3012BluetoothStack st4{};
    CHECK(!st4.load_firmware_verified(0x0CF3, 0xE005, "ausente.bin", good_sha, &reader,
                                     sha256_fn, buf, sizeof(buf)),
          "FW: firmware ausente recusa");
    CHECK(st4.firmware_status() == fwverify::Status::MISSING, "FW: status MISSING");
    bt_stack::Ar3012BluetoothStack st5{};
    CHECK(!st5.load_firmware_verified(0x0CF3, 0xE005, "ar3k-ramps.bin", nullptr, &reader,
                                     sha256_fn, buf, sizeof(buf)),
          "FW: sem hash fixado recusa (UNPINNED)");
    CHECK(st5.firmware_status() == fwverify::Status::UNPINNED, "FW: status UNPINNED");

    // [WIFI-BT 2026-12-08] C1 P1-6: blob com 1 byte trocado recusa
    // (regressao do caminho nao-verificado removido: nao existe mais
    // `init_with_firmware` nesta pilha).
    uint8_t flipped[64];
    memcpy(flipped, fw, sizeof(fw));
    flipped[37] ^= 0x01;
    bt_stack::Ar3012BluetoothStack st6{};
    CHECK(!st6.init_with_firmware_verified_blob(0x0CF3, 0xE005, flipped, sizeof(flipped),
                                                good_sha, sha256_fn),
          "FW: blob com 1 byte trocado recusa");
    CHECK(st6.firmware_status() == fwverify::Status::HASH_MISMATCH,
          "FW: 1 byte trocado -> HASH_MISMATCH");
    CHECK(!st6.firmware_loaded(), "FW: radio nao sobe com blob adulterado");

    // [WIFI-BT 2026-12-08] C1 P1-6: o AR3012 nao tem SHA fixado na
    // arvore (arch/wireless_db.hpp nao tem entrada AR3012) — o
    // detector nunca liga `has_pinned_sha` e `check_firmware()`
    // devolve UNPINNED, para o radio nao subir sem hash real.
    btdet::Controller ctl{};
    btdet::FakeController fc{};
    fc.attach_intel_ax210_bt_for_test();
    ctl = fc.ctl;
    ctl.has_pinned_sha = true;  // estado velho simulado: from_chip limpa
    for (int i = 0; i < 32; ++i) ctl.pinned_sha256[i] = 0xAB;
    btdet::from_chip(ctl, true, 0x8087, 0x0032, fc.ctl.chip);
    CHECK(!ctl.has_pinned_sha, "FW detect: from_chip zera o hash fixado (sem entrada AR3012)");
    bool all_zero = true;
    for (int i = 0; i < 32; ++i) if (ctl.pinned_sha256[i] != 0) all_zero = false;
    CHECK(all_zero, "FW detect: bytes do hash zerados no reset");
    // Sem hash fixado, check_firmware = UNPINNED (o reader precisa
    // existir: verify() devolve NO_READER antes de checar o hash
    // quando nao ha leitor — o UNPINNED e o caso "leitor ok, sem hash").
    MemStore empty_ms{};
    fwverify::Reader empty_reader = empty_ms.reader();
    uint8_t fw_buf[128];
    CHECK(btdet::check_firmware(ctl, &empty_reader, sha256_fn, fw_buf, sizeof(fw_buf)) ==
              fwverify::Status::UNPINNED,
          "FW detect: sem hash fixado, check_firmware = UNPINNED");
}

// ------------------------------------------------------- pareados salvos
static void test_saved() {
    printf("-- Pareados salvos: link key selada, nunca em claro\n");
    static const uint8_t wrap[32] = {
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
        0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
    static const uint8_t other_wrap[32] = {
        0xFF, 0xFE, 0xFD, 0xFC, 0xFB, 0xFA, 0xF9, 0xF8, 0xF7, 0xF6, 0xF5, 0xF4, 0xF3, 0xF2, 0xF1, 0xF0,
        0xEF, 0xEE, 0xED, 0xEC, 0xEB, 0xEA, 0xE9, 0xE8, 0xE7, 0xE6, 0xE5, 0xE4, 0xE3, 0xE2, 0xE1, 0xE0};
    const uint8_t fone[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    const uint8_t teclado[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    const uint8_t key[16] = {0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03, 0x04,
                             0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C};
    const uint8_t key2[16] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                              0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF, 0x00};

    // Sem wrap key, salvar recusa (nunca persiste em claro).
    persist::SilentPersistStore store{};
    store.mount_rw();
    btsaved::SavedDevices no_wrap{};
    no_wrap.bind_store(&store);
    no_wrap.set_entropy(test_entropy, nullptr);
    CHECK(!no_wrap.save(fone, "Fone", key, 0, true, 1000), "Salvos: sem wrap key, save recusa");

    // [WIFI-BT 2026-12-08] C1 P1-9: sem fonte de entropia, salvar
    // recusa (o selo precisa de sal e nonce frescos por gravacao).
    btsaved::SavedDevices no_ent{};
    no_ent.bind_wrap_key(wrap);
    no_ent.bind_store(&store);
    CHECK(!no_ent.save(fone, "Fone", key, 0, true, 1000), "Salvos: sem entropia, save recusa");
    // [WIFI-BT 2026-12-08] C1 P1-9: wrap key nula ou toda zero recusa.
    static const uint8_t zero_wrap[32] = {};
    btsaved::SavedDevices zero_w{};
    CHECK(!zero_w.bind_wrap_key(zero_wrap), "Salvos: wrap key toda zero recusa");
    CHECK(!zero_w.bind_wrap_key(nullptr), "Salvos: wrap key nula recusa");

    btsaved::SavedDevices sv{};
    sv.bind_wrap_key(wrap);
    sv.bind_store(&store);
    sv.set_entropy(test_entropy, nullptr);
    CHECK(sv.save(fone, "Fone BT", key, 0, true, 1000), "Salvos: fone salvo");
    CHECK(sv.save(teclado, "Teclado BT", key2, 0, true, 2000), "Salvos: teclado salvo");
    CHECK(sv.count() == 2, "Salvos: 2 pareados");
    // O blob persistido NAO contem a link key em claro.
    uint8_t blob[256];
    size_t got = 0;
    CHECK(store.get("bt.FFEEDDCCBBAA", blob, sizeof(blob), got), "Salvos: blob do fone no store");
    CHECK(got == 113, "Salvos: blob v2 tem 113 bytes");
    CHECK(blob[0] == 2, "Salvos: blob v2 marcado com versao 2");
    bool key_in_blob = false;
    for (size_t i = 0; i + 16 <= got; ++i)
        if (memcmp(blob + i, key, 16) == 0) key_in_blob = true;
    CHECK(!key_in_blob, "Salvos: link key NUNCA em claro no blob persistido");
    // Nem a descricao (log/UI) contem a chave.
    char desc[128] = "";
    btsaved::SavedDevices::describe(sv.entry(0), desc, sizeof(desc));
    CHECK(!kstd::contains(desc, "DEAD") && !kstd::contains(desc, "dead"),
          "Salvos: describe() nao expoe a chave");
    // O endereco e exibido MSB primeiro (igual a bt::format_bdaddr):
    // addr {0xAA..0xFF} vira "FF:EE:DD:CC:BB:AA".
    CHECK(kstd::contains(desc, "FF:EE:DD:CC:BB:AA"), "Salvos: describe() mostra o endereco");

    // Nova instancia, mesma wrap key: carrega do indice e dessela.
    btsaved::SavedDevices sv2{};
    sv2.bind_wrap_key(wrap);
    sv2.bind_store(&store);
    CHECK(sv2.load_index() == 2, "Salvos: load_index carrega 2 pareados");
    uint8_t back[16] = {};
    CHECK(sv2.key_for(fone, back) && memcmp(back, key, 16) == 0,
          "Salvos: link key recuperada intacta apos reload");
    // Wrap key errada: o tag nao confere, nada e devolvido.
    btsaved::SavedDevices sv3{};
    sv3.bind_wrap_key(other_wrap);
    sv3.bind_store(&store);
    CHECK(sv3.load_index() == 0, "Salvos: wrap key errada nao carrega nada");
    CHECK(sv3.corrupt_count() == 2, "Salvos: 2 registros contados como corrompidos");
    CHECK(!sv3.key_for(fone, back), "Salvos: sem chave apos falha de autenticacao");
    // Blob adulterado: 1 byte trocado no texto cifrado (offset 90) e
    // 1 byte trocado no sal (offset 60) -> recusados.
    uint8_t tampered[256];
    size_t tgot = 0;
    CHECK(store.get("bt.FFEEDDCCBBAA", tampered, sizeof(tampered), tgot), "Salvos: le blob p/ adulterar");
    tampered[90] ^= 0x01;
    CHECK(store.put_silent("bt.FFEEDDCCBBAA", tampered, tgot, 3000), "Salvos: grava blob adulterado");
    btsaved::SavedDevices sv4{};
    sv4.bind_wrap_key(wrap);
    sv4.bind_store(&store);
    CHECK(!sv4.load(fone), "Salvos: blob adulterado (ct) recusado");
    CHECK(sv4.corrupt_count() == 1, "Salvos: adulteracao contada");
    uint8_t tampered2[256];
    memcpy(tampered2, blob, got);
    tampered2[60] ^= 0x01;
    CHECK(store.put_silent("bt.FFEEDDCCBBAA", tampered2, got, 3000), "Salvos: grava blob c/ sal adulterado");
    btsaved::SavedDevices sv4b{};
    sv4b.bind_wrap_key(wrap);
    sv4b.bind_store(&store);
    CHECK(!sv4b.load(fone), "Salvos: blob adulterado (sal) recusado");
    // [WIFI-BT 2026-12-08] C1 P2-2: o load que falha NAO destroi a
    // entrada de RAM que ja estava la.
    btsaved::SavedDevices sv4c{};
    sv4c.bind_wrap_key(wrap);
    sv4c.bind_store(&store);
    sv4c.set_entropy(test_entropy, nullptr);
    CHECK(sv4c.save(fone, "Fone BT", key, 0, true, 3100), "Salvos: fone salvo na RAM p/ teste de load");
    CHECK(store.put_silent("bt.FFEEDDCCBBAA", tampered2, got, 3101), "Salvos: corrompe o blob no disco");
    CHECK(!sv4c.load(fone), "Salvos: load do blob corrompido recusa");
    uint8_t kept[16] = {};
    CHECK(sv4c.key_for(fone, kept) && memcmp(kept, key, 16) == 0,
          "Salvos: load falho preserva a chave da RAM");
    CHECK(sv4c.count() == 1, "Salvos: load falho nao apaga a entrada de RAM");
    // Restaura o blob bom e o indice (o save do sv4c reescreveu o
    // indice com so o fone — sem restaurar, o teclado sumiria da lista).
    CHECK(store.put_silent("bt.FFEEDDCCBBAA", blob, got, 3001), "Salvos: restaura blob bom");
    uint8_t idx_restore[13] = {2, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
                               0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(store.put_silent("bt.index", idx_restore, sizeof(idx_restore), 3001),
          "Salvos: restaura indice [fone, teclado]");
    btsaved::SavedDevices sv5{};
    sv5.bind_wrap_key(wrap);
    sv5.bind_store(&store);
    sv5.set_entropy(test_entropy, nullptr);
    CHECK(sv5.load_index() == 2, "Salvos: reload apos restaurar");
    uint8_t cand[6] = {};
    CHECK(sv5.auto_reconnect_candidate(nullptr, 0, cand) &&
          memcmp(cand, teclado, 6) == 0,
          "Salvos: auto-reconnect escolhe o mais recente (teclado)");
    const uint8_t skip[][6] = {{0x11, 0x22, 0x33, 0x44, 0x55, 0x66}};
    CHECK(sv5.auto_reconnect_candidate(skip, 1, cand) && memcmp(cand, fone, 6) == 0,
          "Salvos: auto-reconnect pula o ja conectado");
    CHECK(sv5.set_auto_connect(fone, false, 3002), "Salvos: desliga auto do fone");
    CHECK(sv5.auto_reconnect_candidate(nullptr, 0, cand) &&
          memcmp(cand, teclado, 6) == 0,
          "Salvos: fone manual sai dos candidatos");
    // [WIFI-BT 2026-12-08] C2 P1-3: esquecer zera o slot persistido
    // ANTES de remover (zeros PUT + DELETE + indice PUT = +3
    // gravacoes silenciosas; um remove comum seria +2).
    const uint32_t w_before = store.stats().silent_writes;
    CHECK(sv5.forget(fone, 3003), "Salvos: esquecer fone");
    CHECK(store.stats().silent_writes == w_before + 3, "Salvos: forget zera o slot (+3 escritas)");
    CHECK(sv5.count() == 1 && !sv5.has(fone), "Salvos: fone esquecido");
    size_t gone = 0;
    CHECK(!store.get("bt.FFEEDDCCBBAA", blob, sizeof(blob), gone),
          "Salvos: blob do fone removido do store");
    CHECK(!sv5.key_for(fone, back), "Salvos: chave some da RAM ao esquecer");
    btsaved::SavedDevices sv6{};
    sv6.bind_wrap_key(wrap);
    sv6.bind_store(&store);
    CHECK(sv6.load_index() == 1, "Salvos: indice atualizado apos esquecer (1 restante)");

    // [WIFI-BT 2026-12-08] C2 P1-5/C1 P1-9: re-parear (salvar de novo
    // a mesma chave) gera sal/nonce novos — o selo muda inteiro.
    uint8_t blob_a[256], blob_b[256];
    size_t ga = 0, gb = 0;
    CHECK(store.get("bt.665544332211", blob_a, sizeof(blob_a), ga), "Salvos: blob do teclado (1a)");
    CHECK(sv5.save(teclado, "Teclado BT", key2, 0, true, 4000), "Salvos: re-pareia o teclado");
    CHECK(store.get("bt.665544332211", blob_b, sizeof(blob_b), gb), "Salvos: blob do teclado (2a)");
    CHECK(ga == 113 && gb == 113, "Salvos: blobs v2 com 113 bytes");
    CHECK(memcmp(blob_a + 81, blob_b + 81, 16) != 0, "Salvos: re-pareamento muda o texto cifrado");
    CHECK(memcmp(blob_a + 97, blob_b + 97, 16) != 0, "Salvos: re-pareamento muda o tag");
    CHECK(memcmp(blob_a + 53, blob_b + 53, 16) != 0, "Salvos: re-pareamento muda o sal");
    CHECK(memcmp(blob_a + 69, blob_b + 69, 12) != 0, "Salvos: re-pareamento muda o nonce");
    btsaved::SavedDevices sv7{};
    sv7.bind_wrap_key(wrap);
    sv7.bind_store(&store);
    CHECK(sv7.load(teclado), "Salvos: blob re-selado carrega");
    uint8_t back2[16] = {};
    CHECK(sv7.key_for(teclado, back2) && memcmp(back2, key2, 16) == 0,
          "Salvos: chave intacta apos re-selo");

    // [WIFI-BT 2026-12-08] C1 P2-2: blob v1 (85 bytes, KDF fraco)
    // e recusado no load — re-parear e obrigatorio, sem migracao que
    // preserve o selo fraco.
    uint8_t v1[85] = {};
    v1[0] = 1;
    CHECK(store.put_silent("bt.FFEEDDCCBBAA", v1, sizeof(v1), 5000), "Salvos: grava blob v1");
    btsaved::SavedDevices sv8{};
    sv8.bind_wrap_key(wrap);
    sv8.bind_store(&store);
    CHECK(!sv8.load(fone), "Salvos: blob v1 recusado");
    CHECK(sv8.corrupt_count() == 1, "Salvos: blob v1 contado como corrompido");
    CHECK(store.remove_silent("bt.FFEEDDCCBBAA", 5001), "Salvos: limpa blob v1");

    // [WIFI-BT 2026-12-08] C1 P2-2: forget limpa orfaos — blob no
    // disco sem entrada na RAM nem no indice some; forget_all limpa tudo.
    const uint8_t orfao[6] = {0x99, 0x88, 0x77, 0x66, 0x55, 0x44};
    btsaved::SavedDevices sv9{};
    sv9.bind_wrap_key(wrap);
    sv9.bind_store(&store);
    sv9.set_entropy(test_entropy, nullptr);
    CHECK(sv9.load_index() == 1, "Salvos: sv9 carrega o teclado");
    CHECK(sv9.save(orfao, "Orfao", key, 0, true, 6000), "Salvos: orfao salvo p/ teste");
    // Simula crash entre a gravacao do blob e a do indice: o indice
    // volta a listar so o teclado, mas o blob do orfao fica no disco.
    uint8_t idx1[7] = {1, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(store.put_silent("bt.index", idx1, sizeof(idx1), 6001), "Salvos: simula indice sem o orfao");
    btsaved::SavedDevices sv10{};
    sv10.bind_wrap_key(wrap);
    sv10.bind_store(&store);
    sv10.set_entropy(test_entropy, nullptr);
    CHECK(sv10.load_index() == 1, "Salvos: sv10 carrega 1 (teclado)");
    CHECK(!sv10.has(orfao), "Salvos: orfao nao esta na RAM do sv10");
    uint8_t orphan_blob[256];
    size_t ogot = 0;
    CHECK(store.get("bt.445566778899", orphan_blob, sizeof(orphan_blob), ogot),
          "Salvos: blob do orfao existe no disco");
    CHECK(sv10.forget(orfao, 6002), "Salvos: forget de orfao devolve true");
    CHECK(!store.get("bt.445566778899", orphan_blob, sizeof(orphan_blob), ogot),
          "Salvos: blob do orfao removido do disco");
    // forget_all zera e remove o restante.
    sv10.forget_all(6002);
    CHECK(sv10.count() == 0, "Salvos: nada restante apos forget_all");
    btsaved::SavedDevices sv11{};
    sv11.bind_wrap_key(wrap);
    sv11.bind_store(&store);
    CHECK(sv11.load_index() == 0, "Salvos: indice vazio apos forget_all");

    // [WIFI-BT 2026-12-08] C1 P2-2: save atomico sob store cheio —
    // blob cabe, indice nao: nada persiste e a RAM volta ao que era.
    persist::SilentPersistStore full{};
    full.mount_rw();
    for (int i = 0; i < 127; ++i) {
        char k[16] = "";
        kstd::strcpy_safe(k, "dummy.", sizeof(k));
        char n[8] = "";
        kstd::cat_u64(n, static_cast<uint64_t>(i), sizeof(n));
        kstd::strcat_safe(k, n, sizeof(k));
        uint8_t v = static_cast<uint8_t>(i);
        CHECK(full.put_silent(k, &v, 1, 7000), "Salvos: enche o store");
    }
    btsaved::SavedDevices sv12{};
    sv12.bind_wrap_key(wrap);
    sv12.bind_store(&full);
    sv12.set_entropy(test_entropy, nullptr);
    CHECK(!sv12.save(fone, "Fone BT", key, 0, true, 7001), "Salvos: save com indice cheio recusa");
    CHECK(sv12.count() == 0 && !sv12.has(fone), "Salvos: RAM restaurada apos falha atomica");
    size_t og = 0;
    CHECK(!full.get("bt.FFEEDDCCBBAA", blob, sizeof(blob), og),
          "Salvos: sem blob orfao apos falha atomica");
    uint8_t idx[256];
    size_t igot = 0;
    CHECK(!full.get("bt.index", idx, sizeof(idx), igot), "Salvos: indice nao gravado apos falha");
}

// ------------------------------------------------------- app Bluetooth
static void test_app() {
    printf("-- App Bluetooth: modelo ligado ao estado real\n");
    // Transporte HCI real (FakeUsb) -> READY, com 1 peer via EIR.
    btdet::Controller ctl{};
    btdet::FakeController fc{};
    fc.attach_intel_ax210_bt_for_test();
    ctl = fc.ctl;
    ctl.state = btdet::State::READY;
    bthci::FakeUsb fake_usb{};
    bthci::UsbHciIo io = fake_usb.io();
    bthci::Transport tr{};
    tr.bind(&ctl, &io);
    CHECK(tr.start(), "App: transporte inicia");
    for (int i = 0; i < 4 && !tr.ready(); ++i) CHECK(tr.pump(), "App: pump avanca");
    CHECK(tr.ready(), "App: transporte READY");
    CHECK(tr.hci().has_bd_addr(), "App: BD_ADDR lido");
    // Peer via Extended Inquiry Result: "Fone Simulado", CoD audio fone (0x240404).
    // EIR completo: [len=14][0x09][13 bytes de nome] = 15 bytes; plen total = 30.
    uint8_t eir[32] = {};
    eir[0] = 0x2F; eir[1] = 30; eir[2] = 1;
    const uint8_t peer_addr[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    memcpy(eir + 3, peer_addr, 6);
    eir[9] = 0x00; eir[10] = 0x00;  // page scan modes
    eir[11] = 0x04; eir[12] = 0x04; eir[13] = 0x24;  // CoD 0x240404
    eir[14] = 0x00; eir[15] = 0x00;  // clock
    eir[16] = static_cast<uint8_t>(-55);  // RSSI
    eir[17] = 0x0E; eir[18] = 0x09;  // EIR: len 14, tipo nome completo
    memcpy(eir + 19, "Fone Simulado", 13);
    CHECK(tr.hci().feed_event(eir, sizeof(eir)), "App: Extended Inquiry Result");
    CHECK(tr.hci().peer_count() == 1, "App: 1 peer no HCI");
    CHECK(kstd::streq(tr.hci().peer(0).name, "Fone Simulado"), "App: nome do peer via EIR");

    bt_stack::Ar3012BluetoothStack st{};
    static const uint8_t fw[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                   17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
    uint8_t fw_sha[32];
    sha256_fn(fw, sizeof(fw), fw_sha);
    CHECK(st.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), fw_sha, sha256_fn),
          "App: stack com firmware verificado");
    FakeCmdSink fake{};
    btprof::CmdSink sink = fake.sink();
    btprof::SspManager ssp{};
    ssp.bind(&sink);
    static const uint8_t wrap[32] = {
        0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F,
        0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x5F};
    persist::SilentPersistStore store{};
    store.mount_rw();
    btsaved::SavedDevices saved{};
    saved.bind_wrap_key(wrap);
    saved.bind_store(&store);
    saved.set_entropy(test_entropy, nullptr);
    const uint8_t key[16] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                             0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10};
    const uint8_t old[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(saved.save(old, "Fone Antigo", key, 0, true, 1000), "App: pareado salvo");

    btui::Ctx ctx{};
    ctx.ctl = &ctl;
    ctx.transport = &tr;
    ctx.stack = &st;
    ctx.ssp = &ssp;
    ctx.saved = &saved;
    btui::Model m{};
    btui::build_model(m, ctx);
    bool has_fone = false, has_saved = false, has_power = false;
    for (int i = 0; i < m.n; ++i) {
        if (kstd::contains(m.lines[i].label, "Fone Simulado")) has_fone = true;
        if (kstd::contains(m.lines[i].label, "Fone Antigo")) has_saved = true;
        if (kstd::streq(m.lines[i].label, "Bluetooth")) has_power = true;
    }
    CHECK(has_power, "App: linha Bluetooth presente");
    CHECK(has_fone, "App: peer descoberto aparece com o nome real");
    CHECK(has_saved, "App: pareado salvo aparece");
    // O peer "Fone Simulado" tem CoD 0x240404: major 4 (audio), minor 1
    // = Headset (Bluetooth Assigned Numbers). Fones de ouvido sao minor 6.
    bool icon_ok = false;
    for (int i = 0; i < m.n; ++i)
        if (kstd::contains(m.lines[i].label, "Fone Simulado") &&
            kstd::contains(m.lines[i].value, "Headset"))
            icon_ok = true;
    CHECK(icon_ok, "App: icone/tipo do peer = Headset");
    CHECK(kstd::streq(btui::device_icon(0x002540), "Teclado"), "App: CoD teclado -> Teclado");
    CHECK(kstd::streq(btui::device_icon(0x240418), "Fones de ouvido"), "App: CoD fone -> Fones");
    CHECK(kstd::streq(btui::device_icon(0x240404), "Headset"), "App: CoD 0x240404 -> Headset");
    // Nota honesta: o fake de bt_detect.hpp usa CoD 0x050C80 para o
    // "Teclado Simulado", que decodifica major 12 (reservado) — dado
    // simulado solto, nao um CoD valido de teclado (o certo e 0x002540).

    // Parear pela acao: start_pairing; codigo de 6 digitos aparece no modelo.
    char pair_act[32] = "bt_pair:605040302010";
    CHECK(btui::handle_action(ctx, pair_act, 2000), "App: acao bt_pair dispara pareamento");
    CHECK(fake.last_was(btprof::HCI_OP_CREATE_CONNECTION), "App: Create Connection enviado");
    uint8_t evt[32] = {};
    uint8_t cc[13] = {0x03, 11, 0x00, 0x42, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x01, 0x00};
    CHECK(ssp.feed_event(cc, 13), "App: Connection Complete");
    uint8_t ucr[12] = {0x33, 10, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x40, 0xE2, 0x01, 0x00};
    CHECK(ssp.feed_event(ucr, 12), "App: User Confirmation Request");
    btui::Model m2{};
    btui::build_model(m2, ctx);
    bool has_code = false;
    for (int i = 0; i < m2.n; ++i)
        if (kstd::contains(m2.lines[i].value, "123456")) has_code = true;
    CHECK(has_code, "App: codigo 123456 de 6 digitos aparece no modelo");
    CHECK(btui::handle_action(ctx, "bt_confirm_yes", 2001), "App: confirmar pareamento");
    CHECK(fake.last_was(btprof::HCI_OP_USER_CONFIRM_REPLY), "App: User Confirmation Reply");
    // [WIFI-BT 2026-12-08] C2 P1-2: o pareamento SSP completo SALVA a
    // link key sozinho (via btui::feed_ssp_event) — o teste NAO salva a
    // mao; o dispositivo aparece em `saved`.
    uint8_t spc[9] = {0x36, 7, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    CHECK(btui::feed_ssp_event(ctx, spc, 9, 2005), "App: Simple Pairing Complete via UI");
    CHECK(ssp.state() == btprof::SspState::PAIRED, "App: PAIRED apos SPC");
    CHECK(fake.last_was(btprof::HCI_OP_AUTH_REQUESTED),
          "App: criptografia pedida sozinha apos PAIRED");
    uint8_t lkn[25] = {0x18, 23, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60,
                       0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                       0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x05};
    CHECK(btui::feed_ssp_event(ctx, lkn, 25, 2006), "App: Link Key Notification tipo 0x05");
    CHECK(saved.has(peer_addr), "App: peer pareado esta em saved (salvo pelo fluxo SSP)");
    CHECK(saved.count() == 2, "App: saved tem o antigo + o pareado agora");
    uint8_t saved_key[16] = {};
    CHECK(saved.key_for(peer_addr, saved_key) && memcmp(saved_key, key, 16) == 0,
          "App: link key salva e a do pareamento");
    CHECK(saved.entry(1).key_type == 0x05, "App: tipo da chave salva = 0x05 (com MITM)");
    // Criptografia: Auth Complete + Encryption Change -> enlace seguro.
    uint8_t auth[5] = {0x06, 3, 0x00, 0x42, 0x00};
    CHECK(btui::feed_ssp_event(ctx, auth, 5, 2007), "App: Auth Complete");
    uint8_t enc[6] = {0x08, 4, 0x00, 0x42, 0x00, 0x01};
    CHECK(btui::feed_ssp_event(ctx, enc, 6, 2008), "App: Encryption Change");
    CHECK(ssp.encrypted(), "App: enlace criptografado");
    btui::Model m4{};
    btui::build_model(m4, ctx);
    bool has_mitm = false, has_enc = false;
    for (int i = 0; i < m4.n; ++i) {
        if (kstd::contains(m4.lines[i].value, "com MITM")) has_mitm = true;
        if (kstd::contains(m4.lines[i].value, "criptografado")) has_enc = true;
    }
    CHECK(has_mitm, "App: modelo exibe 'com MITM' no pareamento");
    CHECK(has_enc, "App: modelo exibe 'criptografado' no pareamento");
    // [WIFI-BT 2026-12-08] C1 P2-10: parear peer nao descoberto recusa.
    CHECK(!btui::handle_action(ctx, "bt_pair:010203040506", 2009),
          "App: bt_pair de peer nao descoberto recusa");
    // Esquecer pela acao some com o pareado.
    CHECK(btui::handle_action(ctx, "bt_forget:FFEEDDCCBBAA", 2010), "App: acao bt_forget");
    CHECK(saved.count() == 1 && saved.has(peer_addr), "App: pareado antigo esquecido, o novo fica");
    // Esquecer o peer corrente faz teardown do SSP (volta a IDLE).
    CHECK(btui::handle_action(ctx, "bt_forget:605040302010", 2011), "App: esquecer o peer corrente");
    CHECK(saved.count() == 0, "App: pareado esquecido via acao");
    CHECK(ssp.state() == btprof::SspState::IDLE, "App: teardown do SSP apos esquecer");
    // Sem transporte, o modelo diz por que (nada inventado).
    btui::Ctx ctx2{};
    ctx2.stack = &st;
    btui::Model m3{};
    btui::build_model(m3, ctx2);
    bool no_transport = false;
    for (int i = 0; i < m3.n; ++i)
        if (kstd::contains(m3.lines[i].value, "sem transporte HCI")) no_transport = true;
    CHECK(no_transport, "App: sem transporte, modelo honesto");
    // Acao invalida recusa.
    CHECK(!btui::handle_action(ctx, "bt_pair:ZZZ", 2003), "App: endereco invalido recusa");
    CHECK(!btui::handle_action(ctx, "bt_inexistente", 2003), "App: acao desconhecida recusa");
    (void)evt;
}

// ------------------------------------------- hipotese "SBC A2DP" (v2.2)
//
// [WIFI-BT 2026-12-08] C2 P1-4 (honesto): este teste prova SO o lema
// do Console — que a linha com o token "SBC A2DP" nao se quebra nem
// corta codepoints ao meio. Ele NAO prova a causa da quebra vista na
// v2.2 (que segue DESCONHECIDA) e NAO refuta a hipotese de que o
// token tenha quebrado na v2.2: a v2.2 pode ter usado outra largura,
// outra fonte ou outro caminho de impressao. O que o teste estabelece
// e so: com o Console desta arvore, na largura padrao de 80 colunas,
// o token fica intacto.
static void test_console_sbc_token() {
    printf("-- Console: lema do token \"SBC A2DP\" (causa da v2.2 desconhecida)\n");
    // A linha exata que o Shell imprime (ui/shell.hpp:2910, via kv):
    // chave "Pilha BT" alinhada na coluna 16 + valor.
    char line[288] = "";
    kstd::strcpy_safe(line, "Pilha BT", sizeof(line));
    size_t n = kstd::utf8_len("Pilha BT");
    while (n++ < 16) kstd::strcat_safe(line, " ", sizeof(line));
    kstd::strcat_safe(line, "HCI USB · ACL/L2CAP · SBC A2DP", sizeof(line));
    Console con{};
    con.line(line);
    bool found = false;
    for (int32_t i = 0; i < con.line_count(); ++i) {
        Tone t{};
        const char* ln = con.text_at(i, t);
        if (kstd::contains(ln, "SBC A2DP")) found = true;
    }
    CHECK(found, "Console: token \"SBC A2DP\" intacto numa linha (largura padrao 80)");
    CHECK(con.columns() == 80, "Console: largura padrao e 80 colunas");
    // Com a largura minima (20) a linha QUEBRA entre codepoints (o token
    // "SBC A2DP" se divide entre linhas) — mas nenhum codepoint e cortado
    // ao meio: concatenar as linhas reproduz a linha original byte a byte
    // (o "·" multi-byte nunca se parte). Isto mostra que a quebra DEPENDE
    // da largura: o teste nao decide o que aconteceu na v2.2.
    Console narrow{};
    narrow.set_columns(20);
    narrow.line(line);
    char joined[288] = "";
    for (int32_t i = 0; i < narrow.line_count(); ++i) {
        Tone t{};
        kstd::strcat_safe(joined, narrow.text_at(i, t), sizeof(joined));
    }
    CHECK(kstd::streq(joined, line), "Console: quebra de 20 colunas nao corta codepoints");
    CHECK(narrow.line_count() > 1, "Console: com 20 colunas a linha de fato quebra");
}

// ------------------------------------------- transporte HCI (C1 P2-7)
//
// Fake USB com fila de eventos roteirizada: os eventos sao entregues
// na ordem da fila, independente dos comandos enviados — permite
// injetar um Complete velho (outro opcode) e um Complete com erro.
struct ScriptedUsb {
    uint8_t events[8][32] = {};
    size_t event_lens[8] = {};
    int n_events = 0;
    int next_event = 0;
    uint16_t last_op = 0;
    int n_cmds = 0;

    void queue(const uint8_t* e, size_t len) {
        if (n_events >= 8) return;
        memcpy(events[n_events], e, len);
        event_lens[n_events] = len;
        ++n_events;
    }
    static bool control_fn(void* ctx, const uint8_t* pkt, size_t len) {
        ScriptedUsb* f = static_cast<ScriptedUsb*>(ctx);
        if (!pkt || len < 3) return false;
        f->last_op = static_cast<uint16_t>(pkt[0] | (static_cast<uint16_t>(pkt[1]) << 8));
        ++f->n_cmds;
        return true;
    }
    static bool interrupt_fn(void* ctx, uint8_t* buf, size_t cap, size_t* out_len) {
        ScriptedUsb* f = static_cast<ScriptedUsb*>(ctx);
        if (f->next_event >= f->n_events) return false;
        size_t el = f->event_lens[f->next_event];
        if (el > cap) return false;
        memcpy(buf, f->events[f->next_event], el);
        *out_len = el;
        ++f->next_event;
        return true;
    }
    bthci::UsbHciIo io() {
        bthci::UsbHciIo io{};
        io.ctx = this;
        io.control_out = control_fn;
        io.interrupt_in = interrupt_fn;
        return io;
    }
};

static void test_transport() {
    printf("-- Transporte HCI: comando casa com o Complete (C1 P2-7)\n");
    btdet::Controller ctl{};
    btdet::FakeController fc{};
    fc.attach_intel_ax210_bt_for_test();
    ctl = fc.ctl;
    ctl.state = btdet::State::READY;
    ScriptedUsb usb{};
    bthci::UsbHciIo io = usb.io();
    bthci::Transport tr{};
    tr.bind(&ctl, &io);
    CHECK(tr.start(), "Transp: start envia Reset");
    CHECK(usb.last_op == bt::HCI_OP_RESET, "Transp: primeiro comando e Reset");
    CHECK(tr.state() == bthci::TransportState::RESETTING, "Transp: RESETTING");
    // Complete VELHO (Read Local Version) enquanto o pendente e Reset:
    // ignorado, sem avancar e sem falhar.
    uint8_t stale[14] = {0x0E, 12, 0x01, 0x01, 0x10, 0x00, 12, 0, 0, 0, 2, 0, 0, 0};
    usb.queue(stale, sizeof(stale));
    CHECK(tr.pump(), "Transp: Complete velho ignorado (pump true)");
    CHECK(tr.state() == bthci::TransportState::RESETTING, "Transp: segue RESETTING apos velho");
    CHECK(usb.last_op == bt::HCI_OP_RESET, "Transp: nenhum comando novo apos velho");
    // Reset Complete certo -> avanca para a versao.
    uint8_t reset_ok[6] = {0x0E, 4, 0x01, 0x03, 0x0C, 0x00};
    usb.queue(reset_ok, sizeof(reset_ok));
    CHECK(tr.pump(), "Transp: Reset Complete avanca");
    CHECK(tr.state() == bthci::TransportState::READING_VERSION, "Transp: READING_VERSION");
    CHECK(usb.last_op == bt::HCI_OP_READ_LOCAL_VERSION, "Transp: enviou Read Local Version");
    // Versao com status != 0: falha SO o passo (nao mata o transporte).
    uint8_t ver_bad[14] = {0x0E, 12, 0x01, 0x01, 0x10, 0x05, 0, 0, 0, 0, 0, 0, 0, 0};
    usb.queue(ver_bad, sizeof(ver_bad));
    CHECK(!tr.pump(), "Transp: versao com erro devolve false");
    CHECK(tr.state() == bthci::TransportState::READING_VERSION, "Transp: passo falhado nao mata");
    CHECK(tr.last_error()[0] != 0, "Transp: erro do passo registrado");
    // Retry reenvia o comando do passo; o Complete bom avanca.
    CHECK(tr.retry_step(), "Transp: retry_step reenvia");
    CHECK(usb.last_op == bt::HCI_OP_READ_LOCAL_VERSION, "Transp: retry reenviou a versao");
    uint8_t ver_ok[14] = {0x0E, 12, 0x01, 0x01, 0x10, 0x00, 12, 0, 0, 0, 2, 0, 0, 0};
    usb.queue(ver_ok, sizeof(ver_ok));
    CHECK(tr.pump(), "Transp: versao boa apos retry avanca");
    CHECK(tr.state() == bthci::TransportState::READING_ADDR, "Transp: READING_ADDR");
    uint8_t addr_ok[12] = {0x0E, 10, 0x01, 0x09, 0x10, 0x00, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00};
    usb.queue(addr_ok, sizeof(addr_ok));
    CHECK(tr.pump(), "Transp: BD_ADDR Complete avanca");
    CHECK(tr.ready(), "Transp: READY no fim da sequencia");
    CHECK(tr.hci().has_bd_addr(), "Transp: BD_ADDR lido");

    // Reset com erro mata o transporte (nao ha o que tentar de novo).
    ScriptedUsb usb2{};
    bthci::UsbHciIo io2 = usb2.io();
    bthci::Transport tr2{};
    tr2.bind(&ctl, &io2);
    CHECK(tr2.start(), "Transp reset: start");
    uint8_t reset_bad[6] = {0x0E, 4, 0x01, 0x03, 0x0C, 0x01};
    usb2.queue(reset_bad, sizeof(reset_bad));
    CHECK(!tr2.pump(), "Transp reset: Reset com erro devolve false");
    CHECK(tr2.state() == bthci::TransportState::FAILED, "Transp reset: Reset falho -> FAILED");
    CHECK(!tr2.retry_step(), "Transp reset: sem retry apos FAILED");
}

// ------------------------------------------- pilha: fluxo SSP (C1 P0-3)
static void test_stack_ssp() {
    printf("-- Pilha: pareamento SSP ponta a ponta (C1 P0-3, C2 P1-2)\n");
    const uint8_t peer[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    const uint8_t key[16] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                             0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10};
    static const uint8_t wrap[32] = {
        0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F,
        0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F};
    static const uint8_t fw[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                   17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
    uint8_t fw_sha[32];
    sha256_fn(fw, sizeof(fw), fw_sha);

    bt_stack::Ar3012BluetoothStack st{};
    CHECK(st.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), fw_sha, sha256_fn),
          "Pilha SSP: stack com firmware verificado");
    CHECK(st.add_discovered(peer, "Fone SSP", bt_stack::DeviceClass::AUDIO, -55, false),
          "Pilha SSP: peer descoberto");
    // Sem sink HCI ligado, pair_via_ssp RECUSA (nunca marca pareado).
    CHECK(!st.pair_via_ssp(peer), "Pilha SSP: sem sink, pair_via_ssp recusa");
    CHECK(st.ssp().state() == btprof::SspState::IDLE, "Pilha SSP: segue IDLE sem sink");
    CHECK(!st.is_paired(peer), "Pilha SSP: nada pareado sem sink");
    // Liga sink + cofre e refaz o fluxo completo.
    FakeCmdSink fake{};
    btprof::CmdSink sink = fake.sink();
    st.bind_ssp_sink(&sink);
    persist::SilentPersistStore store{};
    store.mount_rw();
    st.bind_saved_store(&store);
    CHECK(st.bind_bt_wrap_key(wrap), "Pilha SSP: wrap key ligada");
    st.bind_bt_entropy(test_entropy, nullptr);
    CHECK(st.pair_via_ssp(peer), "Pilha SSP: pair_via_ssp inicia");
    CHECK(fake.last_was(btprof::HCI_OP_CREATE_CONNECTION), "Pilha SSP: Create Connection");
    uint8_t evt[32] = {};
    // (Sem Connection Request: o pareamento partiu daqui, entao o
    // proximo evento e o Connection Complete da conexao criada.)
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(st.feed_ssp_event(evt, 13, 1001), "Pilha SSP: Connection Complete");
    uint8_t ucr[12] = {0x33, 10, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x40, 0xE2, 0x01, 0x00};
    CHECK(st.feed_ssp_event(ucr, 12, 1002), "Pilha SSP: User Confirmation Request");
    CHECK(st.ssp().numeric_value() == 123456, "Pilha SSP: codigo 123456");
    CHECK(st.confirm_ssp(true, 1003), "Pilha SSP: confirm_ssp aceita");
    uint8_t spc[9] = {0x36, 7, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    CHECK(st.feed_ssp_event(spc, 9, 1004), "Pilha SSP: Simple Pairing Complete");
    uint8_t lkn[25] = {0x18, 23, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60,
                       0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                       0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x05};
    CHECK(st.feed_ssp_event(lkn, 25, 1005), "Pilha SSP: Link Key Notification 0x05");
    CHECK(st.is_paired(peer), "Pilha SSP: peer marcado pareado pelo fluxo");
    CHECK(st.saved_devices().has(peer), "Pilha SSP: peer salvo no cofre (C2 P1-2)");
    CHECK(st.pairing_persisted(), "Pilha SSP: pairing_persisted true");
    uint8_t back[16] = {};
    CHECK(st.saved_devices().key_for(peer, back) && memcmp(back, key, 16) == 0,
          "Pilha SSP: link key salva e a do pareamento");
    CHECK(st.ssp().mitm_protected(), "Pilha SSP: pareamento com MITM");
    // Sem wrap key, o pareamento completa na RAM mas NAO persiste.
    bt_stack::Ar3012BluetoothStack st2{};
    CHECK(st2.init_with_firmware_verified_blob(0x0CF3, 0xE005, fw, sizeof(fw), fw_sha, sha256_fn),
          "Pilha SSP: stack 2 com firmware");
    CHECK(st2.add_discovered(peer, "Fone SSP", bt_stack::DeviceClass::AUDIO, -55, false),
          "Pilha SSP: peer 2 descoberto");
    FakeCmdSink fake2{};
    btprof::CmdSink sink2 = fake2.sink();
    st2.bind_ssp_sink(&sink2);
    persist::SilentPersistStore store2{};
    store2.mount_rw();
    st2.bind_saved_store(&store2);
    st2.bind_bt_entropy(test_entropy, nullptr);  // entropia sim, wrap nao
    CHECK(st2.pair_via_ssp(peer), "Pilha SSP: pair 2 inicia");
    hci_event_conn_complete(evt, peer, 0x0042);
    CHECK(st2.feed_ssp_event(evt, 13, 2001), "Pilha SSP: conn complete 2");
    CHECK(st2.feed_ssp_event(ucr, 12, 2002), "Pilha SSP: UCR 2");
    CHECK(st2.confirm_ssp(true, 2003), "Pilha SSP: confirm 2");
    CHECK(st2.feed_ssp_event(spc, 9, 2004), "Pilha SSP: SPC 2");
    CHECK(st2.feed_ssp_event(lkn, 25, 2005), "Pilha SSP: LKN 2");
    CHECK(st2.is_paired(peer), "Pilha SSP: peer 2 pareado na RAM");
    CHECK(!st2.saved_devices().has(peer), "Pilha SSP: sem wrap key, nada persiste");
    CHECK(!st2.pairing_persisted(), "Pilha SSP: pairing_persisted false sem wrap key");
    // Power off faz teardown do SSP (sessao some; o salvo fica).
    st.set_powered(false);
    CHECK(st.ssp().state() == btprof::SspState::IDLE, "Pilha SSP: power off limpa a sessao SSP");
    CHECK(st.saved_devices().has(peer), "Pilha SSP: o salvo sobrevive ao power off");
}

static int run_all() {
    printf("== Bluetooth AR3012 — frente Wi-Fi/Bluetooth ==\n");
    test_ssp();
    test_a2dp();
    test_hfp();
    test_hid();
    test_firmware();
    test_saved();
    test_app();
    test_console_sbc_token();
    test_transport();
    test_stack_ssp();
    printf("== resultado: %d ok, %d falharam ==\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

}  // namespace wifibt_bt_t

#ifndef WIFI_BT_BT_NO_MAIN
int main() {
    return wifibt_bt_t::run_all();
}
#endif

#endif  // WIFI_BT_BT_TESTS_HPP
