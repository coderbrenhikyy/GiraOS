#ifndef WIFI_BT_RADIO_TESTS_HPP
#define WIFI_BT_RADIO_TESTS_HPP
// GiraOS Elite v4.4 — Testes do radio Wi-Fi QCA9565 (frente Wi-Fi/Bluetooth).
//
// O que e testado aqui (host only, sem hardware fisico nem QEMU):
//   - varredura passiva: so entram na lista redes cujos beacons/probe
//     responses o radio realmente ouviu (nunca rede inventada);
//   - associacao + 4-Way Handshake WPA2-PSK real (wpa2::FourWayHandshake)
//     contra um AP simulado que verifica o MIC da Msg 2 e da Msg 4;
//   - senha errada falha com WRONG_PASSWORD e sem vazar a senha no erro;
//   - rede aberta (OK_OPEN), rede oculta (probe dirigido), WPA3 recusado;
//   - DHCP de verdade sobre o link Wi-Fi (DISCOVER/OFFER/REQUEST/ACK com
//     CCMP/GTK nos dois sentidos) pelo cliente DHCP minimo do proprio
//     driver (dhcp_poll, com as primitivas net::dhcp::build/parse); o
//     driver NAO inclui net::Stack (ver o comentario em
//     net/wifi_qca95xx_pcie.hpp sobre o cliente DHCP minimo).
//   - CCMP adulterado (MIC ou replay) e descartado antes da pilha;
//   - redes salvas em RAM + reconnect_auto + modo aviao + radio on/off.
//
// O AP simulado (FakeAp) implementa wifi_qca95xx::RadioTransport e age
// como um AP 802.11 de verdade no que importa para estes testes: responde
// Authentication/Association/Probe, verifica MIC de M2/M4 com a PTK
// derivada da senha CORRETA, envia M1/M3 (GTK com AES Key Wrap) e atende
// DHCP. Nao ha RF real: os quadros trafegam pelo transporte em memoria.
//
// Compilacao standalone (sem Makefile):
//   g++ -std=c++20 -fsanitize=address,undefined -Wall -Wextra -Werror -I.
//       -x c++ tests/wifi_bt_radio_tests.hpp -o /tmp/wifi_bt_radio_tests
//       && /tmp/wifi_bt_radio_tests

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "net/wifi_qca95xx_pcie.hpp"
#include "net/wifi_ath9k_htc.hpp"
#include "net/wifi_saved.hpp"
#include "net/wpa2.hpp"
#include "net/dhcp.hpp"
#include "net/proto.hpp"

// Stubs de HAL para o host (mesmo padrao de tests/entropy_policy_test.cpp):
// sem RNG de hardware (como qemu64 sem virtio-rng) e ticks deterministicos.
namespace hal {
inline size_t entropy(uint8_t*, size_t) { return 0; }
inline uint64_t read_ticks() {
    static uint64_t t = 1000;
    t += 137;
    return t;
}
} // namespace hal

#include "fake_ap.hpp"

namespace wifi_radio_tests {

int g_run = 0, g_pass = 0, g_fail = 0;

#define CHECK(cond, msg) do { \
    ++g_run; \
    if (cond) { ++g_pass; std::printf("[ok] %s\n", msg); } \
    else { ++g_fail; std::printf("[FALHOU] %s\n", msg); } \
} while (0)

using namespace wifi_fake_ap;

struct Harness {
    wifi_qca95xx::Qca95xxPcieDriver drv;
    MockMmio mmio;
    FakeAp ap;
    uint8_t mac[6] = {0x9C, 0xD2, 0x1E, 0x55, 0x58, 0x01};

    bool setup(const char* ap_ssid = "Casa-5G", const char* ap_pass = "senha-teste-123",
               bool ap_open = false, const uint8_t* ap_bssid = nullptr, bool with_rng = true) {
        const uint8_t def_bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        ap.configure(ap_ssid, ap_pass, ap_open, ap_bssid ? ap_bssid : def_bssid);
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        if (!drv.init(0x168C, 0x0036, ops, mac)) return false;
        drv.bind_transport(ap.transport());
        if (with_rng) {
            wifi_qca95xx::RngOps r{nullptr, TestRng::fill};
            drv.bind_rng(r);
        }
        drv.set_radio_enabled(true);
        return true;
    }

    // Como setup(), mas com um RNG entregue pelo teste (CountingRng para o
    // XID, ZeroRng/FailingRng para falha de RNG).
    bool setup_rng(const char* ap_ssid, const char* ap_pass, bool ap_open,
                   const uint8_t* ap_bssid, wifi_qca95xx::RngOps rng) {
        const uint8_t def_bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        ap.configure(ap_ssid, ap_pass, ap_open, ap_bssid ? ap_bssid : def_bssid);
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        if (!drv.init(0x168C, 0x0036, ops, mac)) return false;
        drv.bind_transport(ap.transport());
        drv.bind_rng(rng);
        drv.set_radio_enabled(true);
        return true;
    }

    void inject_beacon(const char* ssid, const uint8_t bssid[6], int sec, int8_t rssi) {
        uint8_t f[256];
        const size_t n = build_beacon(f, sizeof(f), ssid, bssid, 6, sec);
        if (n) drv.on_rx_frame(f, n, rssi);
    }
};

// ------------------------------------------------------------------ testes
void test_init_radio() {
    std::printf("-- init / radio on-off --\n");
    Harness h;
    CHECK(h.setup(), "init QCA9565 ok");
    CHECK(h.mmio.writes == 5, "MMIO: 4 escritas no init + 1 ao ligar o radio");
    CHECK(h.mmio.irq_enable == 1, "IRQ ligada com o radio (mascara 0x1)");
    CHECK(h.drv.radio_enabled(), "radio ligado");
    CHECK(!h.drv.connected() && h.drv.scan_count() == 0, "sem redes antes de ouvir beacons");
    CHECK(!h.drv.wpa2_active(), "WPA2 inativo antes da conexao");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::IDLE, "estado inicial IDLE");
    h.drv.set_radio_enabled(false);
    CHECK(h.mmio.irq_enable == 0 && !h.drv.radio_enabled(), "radio off desliga IRQ");
    CHECK(!h.drv.start_scan(1000), "start_scan recusa com radio off");
}

void test_no_fake_networks() {
    std::printf("-- sem rede inventada --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    const uint8_t bssid[6] = {0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33};
    CHECK(!h.drv.feed_scan_result("Rede-Falsa", bssid, -30, 6, wifi_qca95xx::Security::WPA2_PSK),
          "feed_scan_result recusa injecao por campos prontos");
    CHECK(h.drv.scan_count() == 0, "nenhuma rede inventada");
    const uint8_t lixo[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    CHECK(!h.drv.on_rx_frame(lixo, sizeof(lixo), -50), "quadro lixo recusado");
    CHECK(h.drv.scan_count() == 0, "quadro lixo nao cria rede");
    uint8_t f[256];
    const size_t n = build_beacon(f, sizeof(f), "Casa-5G", h.ap.bssid, 6, 1);
    CHECK(n > 36, "beacon de teste valido (> 36 bytes)");
    CHECK(!h.drv.on_rx_frame(f, 30, -42), "beacon truncado recusado");
    CHECK(h.drv.scan_count() == 0, "beacon truncado nao cria rede");
    CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect sem varredura recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NETWORK_NOT_FOUND,
          "motivo: rede nao encontrada");
}

void test_scan() {
    std::printf("-- varredura por beacons --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    CHECK(h.drv.start_scan(1000), "start_scan com radio ligado");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    const uint8_t bssid2[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    h.inject_beacon("GiraOS-Aberta", bssid2, 0, -61);
    const uint8_t bssid3[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
    h.inject_beacon("Vizinho-WPA3", bssid3, 2, -70);
    CHECK(h.drv.scan_count() == 3, "scan: 3 redes ouvidas");
    const auto* list = h.drv.scan_list();
    CHECK(kstd::streq(list[0].ssid, "Casa-5G") &&
              list[0].security == wifi_qca95xx::Security::WPA2_PSK &&
              list[0].rssi_dbm == -42 && list[0].channel == 6,
          "rede 1: Casa-5G WPA2 -42 dBm ch6");
    CHECK(kstd::streq(list[1].ssid, "GiraOS-Aberta") &&
              list[1].security == wifi_qca95xx::Security::OPEN,
          "rede 2: GiraOS-Aberta aberta");
    CHECK(kstd::streq(list[2].ssid, "Vizinho-WPA3") &&
              list[2].security == wifi_qca95xx::Security::WPA3_SAE,
          "rede 3: WPA3-SAE detectado pelo AKM do RSN");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -38);
    CHECK(h.drv.scan_count() == 3 && h.drv.scan_list()[0].rssi_dbm == -38,
          "re-beacon atualiza RSSI sem duplicar");
    h.drv.set_radio_enabled(false);
    CHECK(h.drv.scan_count() == 0, "radio off limpa a varredura");
}

void test_connect_wpa2_dhcp() {
    std::printf("-- connect WPA2 + DHCP --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect WPA2 ok");
    CHECK(h.drv.connected(), "conectado");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo apos handshake");
    CHECK(kstd::streq(h.drv.active_ssid(), "Casa-5G"), "SSID ativo = Casa-5G");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP DHCP 192.168.1.100");
    CHECK(h.drv.netmask() == net::ipv4(255, 255, 255, 0), "mascara /24");
    CHECK(h.drv.gateway() == net::ipv4(192, 168, 1, 1), "gateway 192.168.1.1");
    CHECK(h.drv.dns_server() == net::ipv4(192, 168, 1, 1), "DNS 192.168.1.1");
    CHECK(h.ap.handshake_done && h.ap.m2_mic_ok && h.ap.m4_mic_ok,
          "AP: M2/M4 com MIC valido (handshake real)");
    CHECK(h.ap.dhcp_discover_seen == 1 && h.ap.dhcp_request_seen == 1,
          "AP: DISCOVER+REQUEST recebidos via CCMP/GTK");
    CHECK(h.drv.saved_count() == 1, "perfil salvo em RAM apos conectar");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::OK, "resultado OK");
    CHECK(h.drv.scan_list()[0].connected, "rede marcada como conectada na varredura");
}

void test_wrong_password() {
    std::printf("-- senha errada --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(!h.drv.connect("Casa-5G", "senha-errada-123", false, 1000), "senha errada recusa");
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "sem conexao e sem IP");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WRONG_PASSWORD,
          "motivo: senha incorreta");
    CHECK(!h.ap.m2_mic_ok, "AP descartou M2 com MIC invalido (nao enviou M3)");
    CHECK(std::strstr(h.drv.last_error(), "senha-errada-123") == nullptr,
          "senha fora do log de erro");
    CHECK(std::strstr(h.drv.last_error(), "senha") != nullptr, "erro menciona senha");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::FAILED, "estado FAILED");
}

void test_short_password_no_rng_no_transport() {
    std::printf("-- senha curta / sem RNG / sem transporte --\n");
    {
        Harness h;
        CHECK(h.setup(), "setup");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "curta", false, 1000), "senha curta recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
              "motivo: senha invalida (< 8)");
    }
    {
        Harness h;
        CHECK(h.setup("Casa-5G", "senha-teste-123", false, nullptr, false), "setup sem RNG");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "sem RNG recusa WPA2");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem fonte de aleatoriedade");
    }
    {
        wifi_qca95xx::Qca95xxPcieDriver d;
        MockMmio mmio;
        wifi_qca95xx::MmioOps ops{&mmio, MockMmio::rd, MockMmio::wr};
        const uint8_t mac[6] = {0x9C, 0xD2, 0x1E, 0x55, 0x58, 0x01};
        CHECK(d.init(0x168C, 0x0036, ops, mac), "init p/ teste sem transporte");
        wifi_qca95xx::RngOps r{nullptr, TestRng::fill};
        d.bind_rng(r);
        d.set_radio_enabled(true);
        const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
        uint8_t f[256];
        const size_t n = build_beacon(f, sizeof(f), "Casa-5G", bssid, 6, 1);
        CHECK(d.on_rx_frame(f, n, -42), "beacon ouvido sem transporte");
        CHECK(!d.connect("Casa-5G", "senha-teste-123", false, 1000), "sem transporte recusa");
        CHECK(d.connect_result() == wifi_qca95xx::ConnectResult::NO_TRANSPORT,
              "motivo: sem transporte de radio");
    }
}

void test_open_network() {
    std::printf("-- rede aberta --\n");
    Harness h;
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    CHECK(h.setup("GiraOS-Aberta", "", true, bssid), "setup AP aberto");
    h.inject_beacon("GiraOS-Aberta", bssid, 0, -61);
    CHECK(h.drv.connect("GiraOS-Aberta", nullptr, false, 1000), "connect rede aberta ok");
    CHECK(h.drv.connected() && !h.drv.wpa2_active(), "conectado em rede aberta, WPA2 inativo");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP DHCP em rede aberta");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::OK_OPEN,
          "resultado OK_OPEN (aviso p/ UI)");
}

void test_hidden_network() {
    std::printf("-- rede oculta --\n");
    Harness h;
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x05};
    CHECK(h.setup("Rede-Oculta", "senha-teste-123", false, bssid), "setup AP oculto");
    CHECK(h.drv.scan_count() == 0, "rede oculta nao aparece sem probe");
    CHECK(h.drv.connect_hidden("Rede-Oculta", "senha-teste-123", false, 1000),
          "connect rede oculta ok");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "oculta: conectado com DHCP");
    CHECK(h.drv.scan_count() == 1, "probe response alimentou a varredura");
}

// WPA3-SAE ponta a ponta: commit/confirm (auth algoritmo 3) contra o AP SAE
// simulado, depois associacao com AKM 8 e 4-Way com PMK do SAE (PTK por
// KDF-SHA256, MIC por AES-CMAC, descritor versao 3).
void test_wpa3_sae() {
    std::printf("-- WPA3-SAE (commit/confirm + 4-Way AKM 8) --\n");
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
    {
        Harness h;
        CHECK(h.setup("Vizinho-WPA3", "senha-teste-123", false, bssid), "setup AP WPA3");
        h.ap.sae = true;
        h.inject_beacon("Vizinho-WPA3", bssid, 2, -50);
        CHECK(h.drv.connect("Vizinho-WPA3", "senha-teste-123", false, 1000),
              "WPA3: senha certa conecta (SAE + 4-Way)");
        CHECK(h.drv.connected(), "WPA3: link up apos o 4-Way");
        CHECK(h.ap.sae_auth_done, "AP SAE: confirm verificado (mesma senha, mesmo PMK)");
        CHECK(h.ap.handshake_done && h.ap.m4_mic_ok, "AP: M2 e M4 com MIC CMAC validos");
        CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::CONNECTED, "estado CONNECTED");
    }
    {
        Harness h;
        CHECK(h.setup("Vizinho-WPA3", "senha-teste-123", false, bssid), "setup AP WPA3 (senha errada)");
        h.ap.sae = true;
        h.inject_beacon("Vizinho-WPA3", bssid, 2, -50);
        CHECK(!h.drv.connect("Vizinho-WPA3", "senha-errada-999", false, 1000), "WPA3: senha errada falha");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WRONG_PASSWORD,
              "WPA3: motivo WRONG_PASSWORD (AP rejeita o confirm)");
        CHECK(!h.drv.connected(), "WPA3: nao conectou");
        CHECK(!h.ap.sae_auth_done, "AP nao aceitou o confirm");
    }
    {
        Harness h;
        CHECK(h.setup("Vizinho-WPA3", "senha-teste-123", false, bssid), "setup AP WPA3 (sem senha)");
        h.ap.sae = true;
        h.inject_beacon("Vizinho-WPA3", bssid, 2, -50);
        CHECK(!h.drv.connect("Vizinho-WPA3", "", false, 1000), "WPA3: sem senha nao conecta");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
              "WPA3: sem senha -> INVALID_PASSWORD");
        CHECK(h.ap.m2_seen == 0 && !h.ap.sae_commit_done, "WPA3: nenhum quadro SAE sem senha");
    }
    {
        Harness h;
        CHECK(h.setup("Vizinho-WPA3", "senha-teste-123", false, bssid), "setup AP WPA3 (senha curta)");
        h.ap.sae = true;
        h.inject_beacon("Vizinho-WPA3", bssid, 2, -50);
        CHECK(!h.drv.connect("Vizinho-WPA3", "curta", false, 1000), "WPA3: senha curta recusada");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
              "WPA3: senha < 8 -> INVALID_PASSWORD");
    }
}

void test_wps() {
    std::printf("-- WPS (EAP-WSC sobre 802.1X; depois 4-Way WPA2 com a credencial) --\n");
    const uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x05};
    using wifi_qca95xx::ConnectResult;
    {   // PBC
        Harness h;
        CHECK(h.setup("Casa-WPS", "senha-teste-123", false, bssid), "setup AP WPS (PBC)");
        h.ap.enable_wps("12345670");
        h.inject_beacon("Casa-WPS", bssid, 1, -45);
        CHECK(h.drv.connect_wps("Casa-WPS", true, nullptr, 1000) == ConnectResult::STARTED, "WPS PBC inicia");
        CHECK(h.drv.wait_connected(1000, 60000), "WPS PBC: credencial recebida e WPA2 conectado");
        CHECK(h.ap.wps_done, "registrar viu o WSC_Done e mandou EAP-Success");
        CHECK(h.ap.handshake_done && h.ap.m4_mic_ok, "4-Way WPA2 concluido depois do WPS");
        CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "conectado com IP DHCP");
        CHECK(h.drv.saved_count() == 1, "rede salva apos o WPS");
        CHECK(kstd::streq(h.drv.active_ssid(), "Casa-WPS"), "SSID ativo correto");
    }
    {   // PIN certo
        Harness h;
        CHECK(h.setup("Casa-WPS", "senha-teste-123", false, bssid), "setup AP WPS (PIN)");
        h.ap.enable_wps("12345670");
        h.inject_beacon("Casa-WPS", bssid, 1, -45);
        CHECK(h.drv.connect_wps("Casa-WPS", false, "12345670", 1000) == ConnectResult::STARTED, "WPS PIN inicia");
        CHECK(h.drv.wait_connected(1000, 60000), "WPS PIN certo: conectado");
        CHECK(h.ap.wps_done, "PIN: EAP-Success");
    }
    {   // PIN errado (valido, mas diferente do registrar)
        Harness h;
        CHECK(h.setup("Casa-WPS", "senha-teste-123", false, bssid), "setup AP WPS (PIN errado)");
        h.ap.enable_wps("12345670");
        h.inject_beacon("Casa-WPS", bssid, 1, -45);
        CHECK(h.drv.connect_wps("Casa-WPS", false, "00000000", 1000) == ConnectResult::STARTED, "PIN errado inicia");
        CHECK(!h.drv.wait_connected(1000, 60000), "WPS PIN errado nao conecta");
        CHECK(h.drv.connect_result() == ConnectResult::WPS_FAILED, "motivo WPS_FAILED");
        CHECK(!h.ap.wps_done && !h.drv.connected(), "sem credencial e sem link");
    }
    {   // PIN invalido (checksum) e rede ausente
        Harness h;
        CHECK(h.setup("Casa-WPS", "senha-teste-123", false, bssid), "setup AP WPS (validacao)");
        h.ap.enable_wps("12345670");
        h.inject_beacon("Casa-WPS", bssid, 1, -45);
        CHECK(h.drv.connect_wps("Casa-WPS", false, "12345678", 1000) == ConnectResult::INVALID_PASSWORD,
              "PIN com checksum invalido recusado");
        CHECK(h.drv.connect_wps("Outra", true, nullptr, 1000) == ConnectResult::NETWORK_NOT_FOUND,
              "rede ausente da varredura");
    }
}

void test_reconnect_auto() {
    std::printf("-- reconnect_auto + disconnect limpo --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save");
    CHECK(h.drv.saved_count() == 1, "perfil salvo");
    CHECK(h.ap.deauth_seen == 0, "sem deauth antes do disconnect");
    h.drv.disconnect();
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "disconnect limpo (sem IP)");
    CHECK(h.ap.deauth_seen == 1, "deauth enviado ao desconectar");
    CHECK(h.drv.reconnect_auto(5000), "reconnect_auto ok");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "reconectado com DHCP sem passar a senha de novo");
    CHECK(h.drv.forget_network("Casa-5G", 9000), "forget_network ok");
    CHECK(h.drv.saved_count() == 0, "perfil esquecido");
    CHECK(!h.drv.reconnect_auto(10000), "reconnect_auto falha sem perfil salvo");
}

void test_airplane_mode() {
    std::printf("-- modo aviao --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect p/ modo aviao");
    h.drv.set_airplane_mode(true);
    CHECK(!h.drv.radio_enabled() && !h.drv.connected() && h.drv.scan_count() == 0,
          "aviao: radio off, sem conexao, sem scan");
    CHECK(h.drv.airplane_mode(), "modo aviao ativo");
    CHECK(!h.drv.reconnect_auto(5000), "reconnect_auto recusa em modo aviao");
    // A assercao antiga era tautologica (NONE || !connected). A forte: uma
    // tentativa explicita de connect em modo aviao falha com AIRPLANE_MODE
    // e nao deixa conexao nem IP para tras.
    CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 6000),
          "connect em modo aviao recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::AIRPLANE_MODE,
          "motivo: modo aviao ativo (nao NONE generico)");
    CHECK(!h.drv.connected() && h.drv.ip() == 0 && h.drv.connect_state() == wifi_qca95xx::ConnState::FAILED,
          "aviao: sem conexao, sem IP, estado FAILED apos a tentativa");
    CHECK(!h.drv.reconnect_auto(7000) && !h.drv.connected(),
          "reconnect_auto em modo aviao continua recusando");
    h.drv.set_airplane_mode(false);
    CHECK(h.drv.radio_enabled() && !h.drv.airplane_mode(), "aviao off restaura o radio");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.reconnect_auto(8000), "reconecta apos modo aviao");
}

void test_ccmp_tamper() {
    std::printf("-- CCMP adulterado --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ teste CCMP");
    CHECK(h.ap.last_group_len > 0, "AP enviou quadro de grupo (OFFER/ACK)");
    const uint64_t rx_before = h.drv.rx_frames();
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1); // PN novo (passa o replay)
    tampered[40] ^= 0xFF; // adultera 1 byte do texto cifrado
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50),
          "quadro CCMP adulterado recusado (MIC)");
    h.drv.poll(20000);
    CHECK(h.drv.rx_frames() == rx_before,
          "quadro adulterado nao chegou a pilha");
    CHECK(h.drv.rx_dropped() >= 1, "quadro adulterado contado como descartado");
    CHECK(h.drv.connected(), "conexao intacta apos adulteracao");
}

void test_async_api() {
    std::printf("-- API assincrona (connect_start + poll) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
              wifi_qca95xx::ConnectResult::STARTED,
          "connect_start inicia");
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 100; ++i) {
        const auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) { ok = true; break; }
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100),
          "async: poll() ate CONNECTED com DHCP");
}

// ---------------------------------------------------------------------------
// C1 P0-1: dados em claro recusados em rede WPA2+CCMP, mesmo do proprio
// BSSID; EAPOL em claro so em HANDSHAKE e so do BSSID associado.
// ---------------------------------------------------------------------------
void test_plain_data_rejected_wpa2() {
    std::printf("-- dados em claro recusados em WPA2 (C1 P0-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect WPA2 p/ dados em claro");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo");

    // ARP em claro de um BSSID atacante (nunca associado): recusado.
    static const uint8_t kArp[28] = {0x00, 0x01, 0x08, 0x00, 0x06, 0x04, 0x00, 0x01,
                                     0x02, 0x00, 0x00, 0x00, 0x00, 0x99, 192, 168, 1, 1,
                                     0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 192, 168, 1, 100};
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    uint8_t f[256];
    size_t n = build_fromds_data(h.mac, kEvil, 0x0806, kArp, sizeof(kArp), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "ARP em claro de BSSID atacante recusado (WPA2)");
    uint8_t out[1600];
    CHECK(h.drv.recv(out, sizeof(out)) == 0, "nada do atacante chegou a pilha");
    // ARP em claro do proprio BSSID (AP falsificado): tambem recusado — WPA2
    // exige CCMP, mesmo que a origem seja o BSSID associado.
    n = build_fromds_data(h.mac, h.ap.bssid, 0x0806, kArp, sizeof(kArp), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "ARP em claro do BSSID recusado em WPA2");
    CHECK(h.drv.recv(out, sizeof(out)) == 0, "nada em claro chegou a pilha");
    CHECK(h.drv.rx_dropped() >= 2, "quadros em claro contados como descartados");
    CHECK(h.drv.connected(), "conexao WPA2 intacta apos dados em claro");
    // O que continua funcionando: EAPOL em claro do BSSID associado em
    // HANDSHAKE (rekey iniciado pelo AP) e dados CCMP do AP (test_ccmp).
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido");
}

// ---------------------------------------------------------------------------
// C1 P1-2 + C1 P1-8: EAPOL lixo (origem errada, 0xAA, M1 com replay 0 ou
// ANonce zero) nao mata o handshake — descartar-e-continuar com contador.
// ---------------------------------------------------------------------------
void test_eapol_junk_survives() {
    std::printf("-- EAPOL lixo nao mata o handshake (C1 P1-2/P1-8) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    // 1) EAPOL de BSSID errado (atacante): nem entra na fila do driver.
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    static const uint8_t kJunk[99] = {0xAA};
    uint8_t f[512];
    size_t n = build_fromds_data(h.mac, kEvil, 0x888E, kJunk, sizeof(kJunk), f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "EAPOL de BSSID errado recusado");
    CHECK(h.drv.eapol_junk() == 1, "lixo de origem errada contado no driver");
    // 2) EAPOL lixo (0xAA) do BSSID certo: entra na fila, descartado la dentro.
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, kJunk, sizeof(kJunk), f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "EAPOL lixo do AP entra na fila");
    // 3) M1 forjada com replay 0 e 4) M1 forjada com ANonce zero.
    uint8_t m1r[99];
    h.ap.build_m1(m1r);
    std::memset(m1r + 9, 0, 8);  // replay counter = 0
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m1r, 99, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M1 com replay 0 entra na fila");
    uint8_t m1z[99];
    h.ap.build_m1(m1z);
    std::memset(m1z + 17, 0, 32);  // ANonce = 0
    n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m1z, 99, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M1 com ANonce zero entra na fila");
    // Bombeia: a M1 legitima vem depois do lixo na fila e completa.
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "handshake completa apesar do lixo EAPOL");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos handshake com lixo");
    CHECK(h.drv.assoc_eapol_junk_for_test() >= 3,
          "Associator descartou 0xAA + M1 replay 0 + M1 ANonce 0");
    CHECK(h.drv.eapol_junk() == 1, "driver: so 1 lixo de origem errada");
}

// ---------------------------------------------------------------------------
// C1 P1-2: M3 forjada com MIC invalido nao mata o handshake — o Associator
// recupera com a M1 guardada e processa a M3 legitima em seguida.
// ---------------------------------------------------------------------------
void test_forged_m3_recovery() {
    std::printf("-- M3 forjada (MIC invalido) nao mata o handshake (C1 P1-2) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    // Bombeia ate a M2 ser enviada (M1 legitima ja guardada no Associator).
    uint32_t t = 1000;
    while (t < 10000 && h.ap.m2_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.m2_seen == 1, "M2 enviada");
    CHECK(h.ap.m3_sent == 1, "M3 legitima ja esta na fila do AP");
    // Injeta uma M3 forjada (MIC adulterado, mesmo replay/ANonce) ANTES da
    // legitima chegar ao driver: ela entra primeiro na fila EAPOL.
    uint8_t m3[131];
    size_t m3_len = 0;
    h.ap.build_m3(m3, m3_len);
    CHECK(m3_len == 131, "M3 forjada construida");
    m3[81] ^= 0xFF;  // adultera o MIC (bytes 81..96)
    uint8_t f[512];
    const size_t n = build_fromds_data(h.mac, h.ap.bssid, 0x888E, m3, m3_len, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "M3 forjada entra na fila antes da legitima");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "handshake sobrevive a M3 forjada");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos M3 forjada");
    CHECK(h.drv.assoc_eapol_junk_for_test() >= 1, "M3 forjada contada como lixo");
    CHECK(h.ap.m2_seen == 1, "recuperacao nao reenvia M2 (a M3 legitima vem em seguida)");
}

// ---------------------------------------------------------------------------
// C1 P0-2: downgrade WPA2->OPEN por beacon falsificado e TOCTOU entre
// connect_start e begin_association.
// ---------------------------------------------------------------------------
void test_downgrade_blocked() {
    std::printf("-- downgrade WPA2->OPEN por beacon falso bloqueado (C1 P0-2) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect WPA2 com save");
    CHECK(h.drv.saved_count() == 1, "perfil salvo");
    // Beacon falsificado: mesmo SSID+BSSID, sem RSN, RSSI mais forte.
    h.inject_beacon("Casa-5G", h.ap.bssid, 0, -30);
    CHECK(h.drv.scan_list()[0].security == wifi_qca95xx::Security::WPA2_PSK,
          "beacon OPEN nao rebaixa rede WPA2 salva");
    h.drv.disconnect();
    // Sem senha, a rede salva WPA2 recusa (nao conecta em claro).
    CHECK(!h.drv.connect("Casa-5G", nullptr, false, 5000), "sem senha, rede salva WPA2 recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::INVALID_PASSWORD,
          "motivo: senha necessaria");
    CHECK(!h.drv.connected(), "sem conexao em claro");
    // Com a senha correta, conecta em WPA2 apesar do beacon falso.
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 6000), "com senha, conecta apesar do beacon falso");
    CHECK(h.drv.wpa2_active(), "WPA2 ativo (nao OK_OPEN)");

    // TOCTOU: o beacon falso chega ENTRE connect_start e o fim do poll.
    // A decisao de seguranca e um snapshot de connect_start: nao muda.
    Harness h2;
    CHECK(h2.setup(), "setup h2");
    h2.inject_beacon("Casa-5G", h2.ap.bssid, 1, -42);
    CHECK(h2.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start h2");
    h2.inject_beacon("Casa-5G", h2.ap.bssid, 0, -30);  // falso, sem RSN
    uint32_t t = 1000;
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h2.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h2.drv.wpa2_active(), "snapshot: beacon falso no meio nao vira OK_OPEN");
    CHECK(h2.drv.connect_result() == wifi_qca95xx::ConnectResult::OK, "resultado OK (WPA2), nao OK_OPEN");
    CHECK(h2.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos TOCTOU");
}

void test_detect_ready() {
    std::printf("-- deteccao QCA9565 --\n");
    wifidet::Device d{};
    CHECK(wifidet::scan_pci_one(0x168C, 0x0036, 0x02, 0x80, 0, 0, 0, d) &&
              d.state == wifidet::State::READY,
          "detect: QCA9565 READY (driver de radio existe)");
    CHECK(wifidet::check_radio(d, false) == wifidet::State::NO_RADIO,
          "detect: READY sem driver ligado vira NO_RADIO");
}

// ---------------------------------------------------------------------------
// C1 P2-12 + C2 P2-5: SSID vazio, com NUL ou com byte de controle e rejeitado
// no parse; SSID valido de 32 bytes entra na varredura.
// ---------------------------------------------------------------------------
void test_ssid_validation() {
    std::printf("-- SSID vazio/NUL/controle rejeitado; 32 bytes aceito (C1 P2-12) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    uint8_t f[256];
    // Beacon de rede oculta (SSID vazio): ouvido, mas nao entra na varredura
    // (o SSID real so chega por probe response).
    size_t n = build_beacon_raw_ssid(f, sizeof(f), nullptr, 0, h.ap.bssid, 6, 1);
    CHECK(n > 0, "beacon de SSID vazio construido");
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID vazio nao entra na varredura");
    // SSID com NUL embutido.
    const uint8_t ssid_nul[5] = {'A', 0x00, 'B', 'C', 'D'};
    n = build_beacon_raw_ssid(f, sizeof(f), ssid_nul, 5, h.ap.bssid, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID com NUL nao entra na varredura");
    // SSID com byte de controle.
    const uint8_t ssid_ctl[4] = {'A', 0x01, 'B', 'C'};
    n = build_beacon_raw_ssid(f, sizeof(f), ssid_ctl, 4, h.ap.bssid, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 0, "SSID com byte de controle nao entra na varredura");
    // SSID valido de 32 bytes entra (BSSID distinto para nao misturar).
    const char ssid32[] = "0123456789ABCDEF0123456789ABCDEF";
    static const uint8_t kB32[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x0B};
    n = build_beacon_raw_ssid(f, sizeof(f), reinterpret_cast<const uint8_t*>(ssid32), 32,
                              kB32, 6, 1);
    h.drv.on_rx_frame(f, n, -42);
    CHECK(h.drv.scan_count() == 1, "SSID de 32 bytes entra na varredura");
    CHECK(std::strcmp(h.drv.scan_list()[0].ssid, ssid32) == 0, "SSID de 32 bytes intacto");
}

// C2 P2-5: conectar com SSID de 32 caracteres funciona; de 33 e recusado.
void test_ssid_32_bytes() {
    std::printf("-- SSID de 32 bytes conecta; 33 e recusado (C2 P2-5) --\n");
    Harness h;
    const char ssid32[] = "0123456789ABCDEF0123456789ABCDEF";
    CHECK(h.setup(ssid32, "senha-teste-123", false, nullptr), "setup AP com SSID de 32 bytes");
    h.inject_beacon(ssid32, h.ap.bssid, 1, -42);
    CHECK(h.drv.connect(ssid32, "senha-teste-123", false, 1000), "connect com SSID de 32 bytes");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "SSID 32: conectado com DHCP");
    char ssid33[34];
    std::memset(ssid33, 'A', 33);
    ssid33[33] = '\0';
    CHECK(!h.drv.connect(ssid33, "senha-teste-123", false, 5000), "SSID de 33 bytes recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NETWORK_NOT_FOUND,
          "motivo: SSID invalido");
    CHECK(h.drv.connected(), "SSID 33 nao desconectou a rede de 32 bytes");
}

// ---------------------------------------------------------------------------
// C2 P0-1: o PN do primeiro quadro transmitido e 1 (PTK unicast e GTK) e o
// AP nao registra nenhum drop por replay. A mutacao tx_pn=0 DEVE falhar
// esta suíte (first_*_pn == 0 e replay_dropped == 1).
// ---------------------------------------------------------------------------
void test_pn_first_frame() {
    std::printf("-- PN do primeiro quadro e 1, zero drops por replay (C2 P0-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ PN");
    CHECK(h.ap.first_group_seen, "AP viu quadro de grupo (DISCOVER)");
    CHECK(h.ap.first_group_pn == 1, "PN do primeiro quadro de grupo (GTK) e 1");
    CHECK(h.ap.replay_dropped == 0, "nenhum drop por replay no AP (PN inicial valido)");
    // Quadro unicast cifrado com a PTK (via Nic::send).
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "envio unicast via PTK");
    CHECK(h.ap.first_unicast_seen, "AP viu quadro unicast");
    CHECK(h.ap.first_unicast_pn == 1, "PN do primeiro quadro unicast (PTK) e 1");
    CHECK(h.ap.replay_dropped == 0, "nenhum drop por replay no unicast");
}

// ---------------------------------------------------------------------------
// C1 P1-4: XID do DHCP vem do RNG (CountingRng: SNonce consome 32 bytes,
// o primeiro XID e 0x20212223) e OFFER em claro com o XID certo e IP
// diferente e recusado em WPA2 — o IP final e o do OFFER cifrado.
// ---------------------------------------------------------------------------
void test_dhcp_origin_and_xid() {
    std::printf("-- XID do RNG + OFFER em claro recusado em WPA2 (C1 P1-4) --\n");
    Harness h;
    CountingRng crng;
    wifi_qca95xx::RngOps r{&crng, CountingRng::fill};
    CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com CountingRng");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 &&
           !(h.drv.connect_state() == wifi_qca95xx::ConnState::DHCP && h.ap.dhcp_discover_seen == 1)) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_discover_seen == 1, "DISCOVER enviado");
    // SNonce consumiu os bytes 0..31 do RNG; o XID usa os bytes 32..35.
    CHECK(h.ap.last_discover_xid == 0x20212223u, "XID do DISCOVER vem do RNG (0x20212223)");
    // OFFER em claro (DHCP) com o XID certo e IP diferente: recusado em WPA2.
    uint8_t dhcp[300];
    FakeAp::build_dhcp_reply(dhcp, sizeof(dhcp), 2, h.ap.last_discover_xid, h.mac,
                             net::ipv4(192, 168, 1, 200), h.ap.server_ip, h.ap.mask,
                             h.ap.server_ip);
    uint8_t pkt[512];
    static const uint8_t kBcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const size_t pkt_len = FakeAp::build_udp_ip(pkt, sizeof(pkt), kBcast, h.ap.bssid,
                                                h.ap.server_ip, 0xFFFFFFFFu, 67, 68, dhcp, 300);
    uint8_t f[600];
    const size_t n = build_fromds_data(kBcast, h.ap.bssid, 0x0800, pkt + 14, pkt_len - 14, f, sizeof(f));
    CHECK(n > 0, "OFFER em claro construido");
    CHECK(!h.drv.on_rx_frame(f, n, -50), "OFFER em claro recusado em WPA2 (tem PTK)");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "conecta apesar do OFFER em claro");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP e o do OFFER cifrado, nao o do claro");
}

// C1 P1-4 + C2 P2-5: OFFER com XID errado nao gera REQUEST; o driver
// retransmite o DISCOVER e conecta com o OFFER legitimo.
void test_dhcp_wrong_xid() {
    std::printf("-- OFFER com XID errado ignorado (C1 P1-4/C2 P2-5) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 && h.ap.dhcp_discover_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_discover_seen == 1, "DISCOVER enviado");
    // O OFFER legitimo esta na fila do AP; descarta e injeta um com XID errado.
    h.ap.drop_queued();
    h.ap.send_dhcp_reply(2, 0xDEADBEEFu, h.mac);
    h.drv.poll(t);
    t += 100;
    CHECK(h.ap.dhcp_request_seen == 0, "OFFER com XID errado nao gera REQUEST");
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::DHCP, "segue em DHCP apos XID errado");
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "retransmite DISCOVER e conecta");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos XID errado");
}

// C2 P2-5: NAK reinicia o DHCP com DISCOVER novo (XID novo) e conecta.
void test_dhcp_nak() {
    std::printf("-- NAK reinicia o DHCP com XID novo (C2 P2-5) --\n");
    Harness h;
    CountingRng crng;
    wifi_qca95xx::RngOps r{&crng, CountingRng::fill};
    CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com CountingRng");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect_start("Casa-5G", "senha-teste-123", false, 1000) ==
                  wifi_qca95xx::ConnectResult::STARTED,
          "connect_start");
    uint32_t t = 1000;
    while (t < 20000 && h.ap.dhcp_request_seen == 0) {
        h.drv.poll(t);
        t += 100;
    }
    CHECK(h.ap.dhcp_request_seen == 1, "REQUEST enviado");
    const uint32_t xid1 = h.ap.last_discover_xid;
    // O ACK legitimo esta na fila do AP; descarta e injeta NAK com o XID certo.
    h.ap.drop_queued();
    h.ap.send_dhcp_reply(6, xid1, h.mac);
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "NAK reinicia o DHCP e conecta");
    CHECK(h.ap.dhcp_discover_seen == 2, "segundo DISCOVER apos o NAK");
    CHECK(h.ap.last_discover_xid != xid1, "novo XID apos o NAK");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP apos NAK");
}

// ---------------------------------------------------------------------------
// C1 P1-7: PMK/PTK/GTK zeradas em todos os caminhos de falha de connect() e
// apos disconnect().
// ---------------------------------------------------------------------------
void test_pmk_zeroed_on_failure() {
    std::printf("-- PMK zerada em falha e em disconnect (C1 P1-7) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(!h.drv.connect("Casa-5G", "senha-errada-123", false, 1000), "senha errada recusa");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::WRONG_PASSWORD, "motivo: senha incorreta");
    CHECK(h.drv.assoc_secrets_zeroed_for_test(), "PMK/PTK/GTK zeradas apos falha de connect");
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 5000), "connect ok");
    CHECK(!h.drv.assoc_secrets_zeroed_for_test(), "segredos presentes durante a conexao");
    h.drv.disconnect();
    CHECK(h.drv.assoc_secrets_zeroed_for_test(), "PMK/PTK/GTK zeradas apos disconnect");
    CHECK(!h.drv.connected(), "desconectado");
}

// ---------------------------------------------------------------------------
// C1 P1-8: RNG que devolve zeros (SNonce zero) e RNG que falha (fill=false)
// recusam com NO_RANDOM — a falha de aleatoriedade e visivel, nao silenciosa.
// ---------------------------------------------------------------------------
void test_rng_failures_visible() {
    std::printf("-- falha de RNG e visivel (NO_RANDOM) (C1 P1-8) --\n");
    {
        Harness h;
        ZeroRng zrng;
        wifi_qca95xx::RngOps r{&zrng, ZeroRng::fill};
        CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com ZeroRng");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "SNonce zero recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem aleatoriedade (SNonce zero)");
        CHECK(!h.drv.connected(), "sem conexao com SNonce zero");
    }
    {
        Harness h;
        FailingRng frng;
        wifi_qca95xx::RngOps r{&frng, FailingRng::fill};
        CHECK(h.setup_rng("Casa-5G", "senha-teste-123", false, nullptr, r), "setup com FailingRng");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(!h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "RNG com falha recusa");
        CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::NO_RANDOM,
              "motivo: sem aleatoriedade (falha do RNG)");
        CHECK(!h.drv.connected(), "sem conexao com RNG falhando");
    }
}

// ---------------------------------------------------------------------------
// C1 P2-11: deauth/disassoc legitimo desconecta; forjado (BSSID errado) e
// ignorado.
// ---------------------------------------------------------------------------
void test_deauth_disassoc() {
    std::printf("-- deauth/disassoc legitimo desconecta, forjado e ignorado (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ deauth");
    uint8_t f[26];
    size_t n = build_mgmt_deauth(12, h.mac, h.ap.bssid, 7, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "deauth do AP ouvido");
    CHECK(!h.drv.connected() && h.drv.connect_state() == wifi_qca95xx::ConnState::IDLE,
          "deauth legitimo desconecta");
    CHECK(h.drv.ip() == 0, "IP zerado apos deauth");
    CHECK(h.drv.connect_result() == wifi_qca95xx::ConnectResult::AP_REFUSED,
          "motivo: AP recusou (expulsao)");
    // Reconecta; deauth de BSSID estranho (atacante) e ignorado.
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 5000), "reconecta apos deauth");
    static const uint8_t kEvil[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    n = build_mgmt_deauth(12, h.mac, kEvil, 7, f, sizeof(f));
    CHECK(!h.drv.on_rx_frame(f, n, -50), "deauth de BSSID estranho ignorado");
    CHECK(h.drv.connected(), "segue conectado apos deauth forjado");
    // Disassoc do BSSID associado desconecta.
    n = build_mgmt_deauth(10, h.mac, h.ap.bssid, 8, f, sizeof(f));
    CHECK(h.drv.on_rx_frame(f, n, -50), "disassoc do AP ouvido");
    CHECK(!h.drv.connected() && h.drv.ip() == 0, "disassoc legitimo desconecta");
}

// ---------------------------------------------------------------------------
// C1 P2-11: duas falhas seguidas de MIC em grupo disparam o rekey (4-Way de
// novo); o IP e mantido e os PNs resetam.
// ---------------------------------------------------------------------------
void test_group_rekey() {
    std::printf("-- rekey de GTK apos 2 falhas de MIC em grupo (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ rekey");
    CHECK(h.ap.last_group_len > 0, "AP enviou quadro de grupo");
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1);  // PN + 1
    tampered[40] ^= 0xFF;                                          // adultera o ciphertext
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50), "1a falha de MIC em grupo");
    CHECK(h.drv.group_mic_failures() == 1, "1 falha contada, sem rekey ainda");
    CHECK(!h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50), "2a falha de MIC em grupo");
    CHECK(h.drv.group_mic_failures() == 2, "2 falhas contadas");
    uint32_t t = 20000;
    h.drv.poll(t);  // CONNECTED -> start_rekey
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey iniciado (HANDSHAKE)");
    h.ap.prime_rekey_m1();
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "rekey conclui e volta a CONNECTED");
    CHECK(h.drv.rekey_count() == 1, "1 rekey concluido");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido apos rekey (sem DHCP novo)");
    CHECK(h.ap.m2_seen == 2, "M2 do rekey enviada");
    // As chaves novas funcionam: unicast com PN resetado, sem drop por replay.
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "unicast apos rekey");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos rekey");
}

// C1 P2-11: se o AP nunca envia a M1 do rekey, o prazo de 5 s aborta e o
// driver volta a CONNECTED com as chaves ANTIGAS (sem desconectar).
void test_rekey_abort_keeps_keys() {
    std::printf("-- rekey sem M1 aborta e mantem as chaves antigas (C1 P2-11) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ aborto de rekey");
    uint8_t tampered[1600];
    std::memcpy(tampered, h.ap.last_group, h.ap.last_group_len);
    tampered[24] = static_cast<uint8_t>(h.ap.last_group[24] + 1);
    tampered[40] ^= 0xFF;
    h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50);
    h.drv.on_rx_frame(tampered, h.ap.last_group_len, -50);
    CHECK(h.drv.group_mic_failures() == 2, "2 falhas de MIC em grupo");
    uint32_t t = 20000;
    h.drv.poll(t);  // start_rekey, prazo de 5 s
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey iniciado");
    bool back = false;
    for (int i = 0; i < 100; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) {
            back = true;
            break;
        }
        t += 100;
    }
    CHECK(back && h.drv.connected(), "rekey abortado volta a CONNECTED com as chaves antigas");
    CHECK(h.drv.rekey_count() == 0, "nenhum rekey concluido");
    CHECK(h.drv.ip() == net::ipv4(192, 168, 1, 100), "IP mantido apos aborto");
    // As chaves antigas seguem validas: unicast com a PTK antiga e aceito.
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "unicast com chaves antigas apos aborto");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos aborto");
}

// ---------------------------------------------------------------------------
// C1 P2-13: PN CCMP perto do wrap recusa transmitir e forca o rekey antes
// de qualquer reuso de nonce.
// ---------------------------------------------------------------------------
void test_pn_wrap_forces_rekey() {
    std::printf("-- PN perto do wrap recusa transmitir e forca rekey (C1 P2-13) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ PN");
    const uint64_t near_wrap = wifi_qca95xx::Qca95xxPcieDriver::kPnRekeyAt;
    h.drv.set_tx_pn_for_test(near_wrap - 1, near_wrap - 1);
    uint8_t eth[42] = {};
    const uint8_t dst[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x99};
    std::memcpy(eth, dst, 6);
    std::memcpy(eth + 6, h.mac, 6);
    eth[12] = 0x08;
    eth[13] = 0x00;
    CHECK(h.drv.send(eth, sizeof(eth)), "quadro com PN limite-1 transmitido");
    CHECK(!h.drv.send(eth, sizeof(eth)), "quadro no limite do PN recusado (sem reuso de nonce)");
    CHECK(h.drv.tx_pn_ptk_for_test() == near_wrap, "PN nao avancou alem do limite");
    uint32_t t = 20000;
    h.drv.poll(t);  // CONNECTED -> pn_exhausted_ -> start_rekey
    CHECK(h.drv.connect_state() == wifi_qca95xx::ConnState::HANDSHAKE, "rekey forcado pelo PN");
    h.ap.prime_rekey_m1();
    bool ok = false;
    for (int i = 0; i < 300 && !ok; ++i) {
        auto s = h.drv.poll(t);
        if (s == wifi_qca95xx::ConnState::CONNECTED) ok = true;
        if (s == wifi_qca95xx::ConnState::FAILED) break;
        t += 100;
    }
    CHECK(ok && h.drv.connected(), "rekey por PN conclui");
    CHECK(h.drv.rekey_count() == 1, "1 rekey por PN");
    CHECK(h.drv.tx_pn_ptk_for_test() == 1, "PN zerado apos rekey");
    CHECK(h.drv.send(eth, sizeof(eth)), "transmissao volta apos rekey");
    CHECK(h.ap.replay_dropped == 0, "sem drop por replay apos rekey por PN");
}

// ---------------------------------------------------------------------------
// C2 P2-5: replay de M2 e de M4 e rejeitado pelo AP (nenhuma M3 nova,
// nenhuma aceitacao nova).
// ---------------------------------------------------------------------------
void test_eapol_replay_m2_m4() {
    std::printf("-- replay de M2/M4 rejeitado pelo AP (C2 P2-5) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", false, 1000), "connect p/ replay de M2/M4");
    // M2 leva o IE RSN (22 bytes), igual ao do assoc req: exigencia do 802.11i
    // (um AP real recusa a Msg 2 sem ele). M4 segue com 99 bytes.
    CHECK(h.ap.last_m2_len == 99 + 22 && h.ap.last_m4_len == 99, "M2 (com IE RSN) e M4 guardadas pelo AP");
    const int m3_before = h.ap.m3_sent;
    h.ap.on_m2(h.ap.last_m2, h.ap.last_m2_len);
    CHECK(h.ap.m3_sent == m3_before, "M2 repetida nao gera outra M3");
    const int m4_before = h.ap.m4_accepted;
    h.ap.on_m4(h.ap.last_m4, h.ap.last_m4_len);
    CHECK(h.ap.m4_accepted == m4_before, "M4 repetida nao e aceita de novo");
    CHECK(h.ap.handshake_done, "handshake segue estabelecido");
    CHECK(h.drv.connected(), "driver segue conectado");
}

// ---------------------------------------------------------------------------
// P1-1 (lado driver): o cofre e ligado de verdade — connect(save=true)
// persiste cifrado; um driver novo (reboot simulado) reconecta pelo cofre
// sem a senha em RAM; cofre trancado cai para RAM sem afirmar persistencia.
// ---------------------------------------------------------------------------
void test_vault_wiring() {
    std::printf("-- cofre ligado de verdade (P1-1) --\n");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault1;
    vault1.bind(wifi_saved::backend_for(&pstore));
    vault1.set_entropy(&vault_test_random, nullptr);
    CHECK(vault1.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    {
        Harness h;
        CHECK(h.setup(), "setup");
        h.drv.set_saved_store(&vault1);
        CHECK(h.drv.has_saved_store(), "driver com cofre ligado");
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save e cofre");
        CHECK(vault1.contains("Casa-5G"), "cofre: rede persistida cifrada");
        CHECK(h.drv.saved_in_vault("Casa-5G"), "driver: rede marcada como persistida");
        char pass[64]{};
        const size_t n = vault1.reveal("Casa-5G", pass, sizeof(pass));
        CHECK(n == 15 && std::memcmp(pass, "senha-teste-123", 15) == 0, "cofre: reveal devolve a senha");
        crypto::secure_zero(pass, sizeof(pass));
        // A senha NAO fica em RAM: o perfil em RAM tem passphrase vazia.
        CHECK(h.drv.saved_count() == 1, "perfil em RAM existe (sem senha)");
        CHECK(h.drv.saved_list()[0].passphrase[0] == 0, "RAM sem senha em claro (so no cofre)");
        CHECK(h.drv.saved_list()[0].in_vault, "perfil marcado in_vault");
        h.drv.disconnect();
    }
    // Reboot simulado: driver novo, cofre novo no MESMO backend (disco).
    wifi_saved::WifiSavedStore vault2;
    vault2.bind(wifi_saved::backend_for(&pstore));
    vault2.set_entropy(&vault_test_random, nullptr);
    CHECK(vault2.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock apos reboot");
    CHECK(vault2.contains("Casa-5G"), "cofre: rede sobrevive ao reboot");
    {
        Harness h;
        CHECK(h.setup(), "setup apos reboot");
        h.drv.set_saved_store(&vault2);
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        // reconnect_auto sem nunca passar a senha: vem do cofre.
        CHECK(h.drv.reconnect_auto(5000), "reconnect_auto pelo cofre apos reboot");
        CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "reconectado com DHCP pelo cofre");
        // Esquecer remove do cofre tambem.
        CHECK(h.drv.forget_network("Casa-5G", 9000), "forget_network com cofre");
        CHECK(!vault2.contains("Casa-5G"), "cofre: rede esquecida");
        CHECK(h.drv.saved_count() == 0, "RAM: perfil esquecido");
    }
    // Cofre ligado mas trancado: save cai para RAM (sem afirmar persistencia).
    {
        wifi_saved::WifiSavedStore vault3;
        vault3.bind(wifi_saved::backend_for(&pstore));
        vault3.set_entropy(&vault_test_random, nullptr);
        // Sem unlock: trancado.
        Harness h;
        CHECK(h.setup(), "setup com cofre trancado");
        h.drv.set_saved_store(&vault3);
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com cofre trancado");
        CHECK(!vault3.contains("Casa-5G"), "cofre trancado: nada persistido");
        CHECK(h.drv.saved_list()[0].passphrase[0] != 0, "cofre trancado: perfil em RAM (fallback)");
        CHECK(!h.drv.saved_in_vault("Casa-5G"), "cofre trancado: nao afirma persistencia");
    }
}

// P1-1: perfil salvo em RAM migra para o cofre quando ele e ligado destravado.
void test_vault_migration() {
    std::printf("-- perfil em RAM migra para o cofre ao ligar (P1-1) --\n");
    Harness h;
    CHECK(h.setup(), "setup");
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "connect com save em RAM (sem cofre)");
    CHECK(h.drv.saved_list()[0].passphrase[0] != 0, "RAM com senha antes do cofre");
    CHECK(!h.drv.saved_in_vault("Casa-5G"), "sem cofre: nada persistido");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault;
    vault.bind(wifi_saved::backend_for(&pstore));
    vault.set_entropy(&vault_test_random, nullptr);
    CHECK(vault.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    h.drv.set_saved_store(&vault);
    CHECK(vault.contains("Casa-5G"), "migracao: rede no cofre");
    CHECK(h.drv.saved_list()[0].passphrase[0] == 0, "migracao: senha fora da RAM");
    CHECK(h.drv.saved_list()[0].in_vault, "migracao: perfil marcado in_vault");
    char pass[64]{};
    const size_t n = vault.reveal("Casa-5G", pass, sizeof(pass));
    CHECK(n == 15 && std::memcmp(pass, "senha-teste-123", 15) == 0, "migracao: senha intacta no cofre");
    crypto::secure_zero(pass, sizeof(pass));
}

// Integracao (login + flyout): a lista de redes salvas e reconstruida a
// partir do cofre destravado apos o reboot (sync_saved_from_vault); a
// senha continua so no cofre e a entrada sincronizada conecta por reveal.
void test_vault_sync_saved_list() {
    std::printf("-- sync da lista de salvas a partir do cofre (integracao) --\n");
    persist::SilentPersistStore pstore;
    pstore.mount_rw();
    wifi_saved::WifiSavedStore vault1;
    vault1.bind(wifi_saved::backend_for(&pstore));
    vault1.set_entropy(&vault_test_random, nullptr);
    CHECK(vault1.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock");
    CHECK(vault1.save("Casa-5G", "senha-teste-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0xFF, 1000), "cofre: save Casa-5G");
    CHECK(vault1.save("Rede-Oculta", "senha-oculta-123", wifi_qca95xx::Security::WPA2_PSK, true, true, 0xFF, 1000), "cofre: save oculta");
    CHECK(vault1.save("So-Manual", "senha-manual-123", wifi_qca95xx::Security::WPA2_PSK, false, false, 0xFF, 1000), "cofre: save sem auto-connect");
    // Reboot simulado: driver novo, cofre novo no mesmo backend (disco).
    wifi_saved::WifiSavedStore vault2;
    vault2.bind(wifi_saved::backend_for(&pstore));
    vault2.set_entropy(&vault_test_random, nullptr);
    CHECK(vault2.unlock_with_password("senha-da-conta-123", 1000), "cofre: unlock apos reboot");
    {
        Harness h;
        CHECK(h.setup(), "setup apos reboot");
        h.drv.set_saved_store(&vault2);
        CHECK(h.drv.saved_count() == 0, "antes do sync: lista vazia apos reboot");
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 3, "sync: 3 salvas na lista apos reboot");
        const wifi_qca95xx::SavedProfile* casa = nullptr;
        const wifi_qca95xx::SavedProfile* oculta = nullptr;
        const wifi_qca95xx::SavedProfile* manual = nullptr;
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i) {
            const auto& sp = h.drv.saved_list()[i];
            if (!sp.used) continue;
            CHECK(sp.in_vault, "sync: entrada marcada in_vault");
            CHECK(sp.passphrase[0] == 0, "sync: senha nao em RAM");
            if (kstd::streq(sp.ssid, "Casa-5G")) casa = &sp;
            if (kstd::streq(sp.ssid, "Rede-Oculta")) oculta = &sp;
            if (kstd::streq(sp.ssid, "So-Manual")) manual = &sp;
        }
        CHECK(casa && oculta && manual, "sync: as 3 redes presentes");
        CHECK(oculta && oculta->hidden, "sync: oculta preserva hidden");
        CHECK(casa && !casa->hidden, "sync: visivel nao marcada oculta");
        CHECK(manual && !manual->auto_connect, "sync: sem auto-connect preservado");
        // Entrada sincronizada conecta sem a senha em RAM (reveal do cofre).
        h.inject_beacon("Casa-5G", h.ap.bssid, 1, -42);
        CHECK(h.drv.connect("Casa-5G", "", false, 1000), "sync: conecta pela entrada do cofre");
        CHECK(h.drv.connected(), "sync: conectado apos reveal");
        h.drv.disconnect();
        // Poda: esquecida no cofre some da lista no proximo sync.
        CHECK(vault2.forget("So-Manual", 9000), "cofre: forget So-Manual");
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 2, "sync: poda remove esquecida");
        bool manual_gone = true;
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i)
            if (h.drv.saved_list()[i].used && kstd::streq(h.drv.saved_list()[i].ssid, "So-Manual")) manual_gone = false;
        CHECK(manual_gone, "sync: So-Manual fora da lista");
        // Sync idempotente: segunda chamada nao duplica nem rebaixa as
        // entradas do cofre para RAM (senha continua fora da RAM).
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 2, "sync: idempotente");
        for (size_t i = 0; i < wifi_qca95xx::Qca95xxPcieDriver::MAX_SAVED; ++i) {
            const auto& sp = h.drv.saved_list()[i];
            if (!sp.used) continue;
            CHECK(sp.in_vault, "sync: entrada segue in_vault apos 2o sync");
            CHECK(sp.passphrase[0] == 0, "sync: senha segue fora da RAM apos 2o sync");
        }
    }
    // Cofre trancado: sync nao faz nada (fail-closed).
    {
        wifi_saved::WifiSavedStore vault3;
        vault3.bind(wifi_saved::backend_for(&pstore));
        vault3.set_entropy(&vault_test_random, nullptr);
        Harness h;
        CHECK(h.setup(), "setup com cofre trancado");
        h.drv.set_saved_store(&vault3);
        h.drv.sync_saved_from_vault();
        CHECK(h.drv.saved_count() == 0, "sync: cofre trancado nao lista nada");
    }
}

// C2 P2-5: reconnect_auto com perfil oculto (fora da varredura) conecta por
// probe dirigido.
void test_reconnect_auto_hidden() {
    std::printf("-- reconnect_auto com perfil oculto (C2 P2-5) --\n");
    Harness h;
    static const uint8_t kB[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x05};
    CHECK(h.setup("Rede-Oculta", "senha-teste-123", false, kB), "setup AP oculto");
    CHECK(h.drv.connect_hidden("Rede-Oculta", "senha-teste-123", true, 1000),
          "connect oculta com save");
    CHECK(h.drv.saved_count() == 1, "perfil oculto salvo");
    CHECK(h.drv.saved_list()[0].hidden, "perfil marcado oculto");
    // Simula reboot do radio: limpa a varredura (a rede some do scan).
    h.drv.set_radio_enabled(false);
    CHECK(h.drv.scan_count() == 0, "radio off limpa a varredura");
    h.drv.set_radio_enabled(true);
    // reconnect_auto: passo 2 (rede fora da varredura -> probe dirigido).
    CHECK(h.drv.reconnect_auto(5000), "reconnect_auto com perfil oculto");
    CHECK(h.drv.connected() && h.drv.ip() == net::ipv4(192, 168, 1, 100), "oculta reconectada por probe");
}

int run_all() {
    test_init_radio();
    test_no_fake_networks();
    test_scan();
    test_connect_wpa2_dhcp();
    test_wrong_password();
    test_short_password_no_rng_no_transport();
    test_open_network();
    test_hidden_network();
    test_wpa3_sae();
    test_wps();
    test_reconnect_auto();
    test_airplane_mode();
    test_ccmp_tamper();
    test_async_api();
    test_detect_ready();
    // Correcao dos achados dos 2 criticos (C1/C2) + cofre (P1-1):
    test_plain_data_rejected_wpa2();
    test_eapol_junk_survives();
    test_forged_m3_recovery();
    test_downgrade_blocked();
    test_ssid_validation();
    test_ssid_32_bytes();
    test_pn_first_frame();
    test_dhcp_origin_and_xid();
    test_dhcp_wrong_xid();
    test_dhcp_nak();
    test_pmk_zeroed_on_failure();
    test_rng_failures_visible();
    test_deauth_disassoc();
    test_group_rekey();
    test_rekey_abort_keeps_keys();
    test_pn_wrap_forces_rekey();
    test_eapol_replay_m2_m4();
    test_vault_wiring();
    test_vault_migration();
    test_vault_sync_saved_list();
    test_reconnect_auto_hidden();
    std::printf("TOTAL: %d verificacoes, %d ok, %d falhas\n", g_run, g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

} // namespace wifi_radio_tests

#ifndef WIFI_BT_RADIO_TESTS_NO_MAIN
int main() {
    std::printf("GiraOS Wi-Fi QCA9565 — testes do radio (host only)\n");
    return wifi_radio_tests::run_all();
}
#endif

#endif // WIFI_BT_RADIO_TESTS_HPP
