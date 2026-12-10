// Testes host (standalone) — telas dedicadas de Wi-Fi e Bluetooth em tela cheia
// (ui/net_pages.hpp, frente Wi-Fi/Bluetooth, 2026-12-09).
//
// Compilar e rodar direto, sem Makefile:
//   g++ -std=c++20 -fsanitize=address,undefined -Wall -Wextra -Werror -I. -x c++ tests/wifi_bt_dedicated_ui_tests.hpp -o scratchpad/ui/wifi_bt_dedicated_ui_tests
//   scratchpad/ui/wifi_bt_dedicated_ui_tests
//
// Cobre a logica pura da pagina: validacao de senha (8..63), ordenacao por sinal,
// rotulos de seguranca, mensagens de erro (sem vazar a senha) e o estado de
// Bluetooth derivado da sessao SSP (sem sessao: nao conectado; desconectar recusa).
// Os fluxos de tela (abrir pagina, dialogo, esquecer no cofre, pareamento pela
// interface) rodam no simulador real: tests/a11y_tests.hpp, secao "telas dedicadas".
// Tudo simulado em memoria; nenhum hardware fisico e tocado.
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../ui/net_pages.hpp"

namespace wifi_bt_dedicated_ui_tests {

static int g_pass = 0, g_fail = 0;
#define CHECK(c, msg) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("  FAIL: %s\n", msg); } } while (0)

using Sec = wifi_qca95xx::Security;
using CRes = wifi_qca95xx::ConnectResult;

static void mk(wifi_qca95xx::NetworkInfo& n, const char* ssid, int8_t rssi, Sec sec = Sec::WPA2_PSK) {
    n = wifi_qca95xx::NetworkInfo{};
    kstd::strcpy_safe(n.ssid, ssid, sizeof(n.ssid));
    n.rssi_dbm = rssi;
    n.security = sec;
}

// Senha WPA2/WPA3-PSK: 8 a 63 caracteres (abaixo de 8 e acima de 63 sao recusados).
static void test_pass_len() {
    std::printf("-- senha: 8..63 caracteres\n");
    CHECK(!netpg::pass_len_ok(0), "senha vazia recusada");
    CHECK(!netpg::pass_len_ok(7), "7 caracteres recusados");
    CHECK(netpg::pass_len_ok(8), "8 caracteres aceitos (minimo)");
    CHECK(netpg::pass_len_ok(63), "63 caracteres aceitos (maximo)");
    CHECK(!netpg::pass_len_ok(64), "64 caracteres recusados");
}

// Redes em ordem de sinal (mais forte primeiro); a conectada nao entra na lista.
static void test_order_by_signal() {
    std::printf("-- lista: ordenada por sinal, sem a rede conectada\n");
    wifi_qca95xx::NetworkInfo scan[4];
    mk(scan[0], "Fraca", -70);
    mk(scan[1], "Forte", -40);
    mk(scan[2], "Casa-GiraOS", -55);
    mk(scan[3], "Forte-2", -40);
    uint8_t out[8] = {};
    size_t k = netpg::order_by_signal(scan, 4, "Casa-GiraOS", out, sizeof(out));
    CHECK(k == 3, "3 redes listadas (a conectada fica no cartao proprio)");
    CHECK(k == 3 && out[0] == 1 && out[1] == 3 && out[2] == 0,
          "ordem: Forte(-40), Forte-2(-40, mantem a ordem da varredura), Fraca(-70)");
    size_t kc = netpg::order_by_signal(scan, 4, "", out, 2);
    CHECK(kc <= 2, "respeita a capacidade do vetor de saida");
    size_t none = netpg::order_by_signal(scan, 0, "", out, sizeof(out));
    CHECK(none == 0, "varredura vazia: nenhuma linha (sem dado ficticio)");
}

static void test_labels() {
    std::printf("-- rotulos de seguranca\n");
    CHECK(kstd::streq(netpg::security_label(Sec::OPEN, false), "Aberta · sem senha"), "rede aberta");
    CHECK(kstd::streq(netpg::security_label(Sec::WPA3_SAE, false), "WPA3 · SAE"),
          "WPA3-SAE agora e rotulado como SAE (o driver conecta)");
    CHECK(kstd::streq(netpg::security_label(Sec::WPA2_PSK, true), "Protegida · WPA (antiga)"),
          "WPA legado diferenciado do WPA2");
    CHECK(kstd::streq(netpg::bt_type_label(bt_stack::DeviceClass::PHONE), "Celular"), "tipo: celular");
    CHECK(kstd::streq(netpg::bt_type_label(bt_stack::DeviceClass::OTHER), "Dispositivo"), "tipo: outro");
}

// Mensagens de erro: texto fixo em portugues; nunca ecoam a senha.
static void test_error_text() {
    std::printf("-- mensagens de erro (sem vazar a senha)\n");
    char m[160] = "";
    netpg::connect_error_text(CRes::WRONG_PASSWORD, "senha-secreta-123", m, sizeof(m));
    CHECK(kstd::streq(m, "Senha incorreta. Confira e tente de novo."), "senha errada: texto fixo");
    CHECK(!kstd::contains(m, "senha-secreta"), "a senha nunca aparece na mensagem");
    netpg::connect_error_text(CRes::WPA3_UNSUPPORTED, "", m, sizeof(m));
    CHECK(!kstd::contains(m, "não é suportada"), "WPA3 nao e mais descrito como nao suportado");
    CHECK(kstd::contains(m, "WPA3"), "mensagem WPA3 cita WPA3");
    netpg::connect_error_text(CRes::DHCP_TIMEOUT, "", m, sizeof(m));
    CHECK(kstd::contains(m, "DHCP"), "falha de DHCP explicada");
    netpg::connect_error_text(CRes::WPS_FAILED, "pin 12345670 rejeitado", m, sizeof(m));
    CHECK(kstd::contains(m, "WPS"), "falha de WPS explicada em portugues");
    CHECK(!kstd::contains(m, "12345670"), "o PIN do WPS nunca aparece na mensagem");
    netpg::connect_error_text(CRes::WPS_UNSUPPORTED_KEY, "", m, sizeof(m));
    CHECK(kstd::contains(m, "WPS") && kstd::contains(m, "suporta"), "chave WPS nao suportada explicada");
}

// Bluetooth sem sessao SSP: nenhum enlace "conectado"; desconectar recusa com mensagem clara.
static void test_bt_without_session() {
    std::printf("-- bluetooth sem sessao: conectado e desconectar\n");
    bt_stack::Ar3012BluetoothStack st{};
    const uint8_t a[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    CHECK(!netpg::bt_link_up(st, a), "sem sessao SSP: nao conectado");
    CHECK(!netpg::bt_link_up(st, nullptr), "endereco nulo: nao conectado");
    char msg[80] = "";
    CHECK(!netpg::bt_disconnect(st, a, msg, sizeof(msg)), "desconectar sem enlace e recusado");
    CHECK(kstd::streq(msg, "Este dispositivo não está conectado."), "mensagem: dispositivo nao conectado");
}

}  // namespace wifi_bt_dedicated_ui_tests

int main() {
    using namespace wifi_bt_dedicated_ui_tests;
    std::printf("== telas dedicadas Wi-Fi/Bluetooth (logica pura) ==\n");
    test_pass_len();
    test_order_by_signal();
    test_labels();
    test_error_text();
    test_bt_without_session();
    std::printf("RESULTADO: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
