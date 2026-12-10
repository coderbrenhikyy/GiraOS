// Testes host (standalone) — redes Wi-Fi salvas cifradas + UI da Central
// de Conectividade (frente Wi-Fi/Bluetooth, 2026-12-08).
//
// Compilar e rodar direto, sem Makefile:
//   g++ -std=c++20 -fsanitize=address,undefined -Wall -Wextra -Werror -x c++ tests/wifi_bt_saved_ui_tests.hpp -o /tmp/wifi_bt_saved_ui_tests
//   /tmp/wifi_bt_saved_ui_tests
//
// Tudo roda com backends SIMULADOS em memoria; nenhum hardware fisico,
// QEMU ou rede real e tocado. A entropia aqui e um PRNG deterministico
// (xorshift) — SOMENTE para teste; em producao a fonte e crypto::Rng
// (ver wifi_saved.hpp). As varreduras Wi-Fi usadas nos testes de UI sao
// dados explicitos construidos no teste (fixtures), EXCETO
// test_ui_refresh_with_live_driver(), que liga o driver real contra o
// FakeAp do teste de radio e chama refresh() pelo caminho de producao.
// O segredo do cofre nestes testes e a SENHA DA CONTA (ver
// ACCOUNT_PASSWORD), como em producao; o MAC so aparece como segredo
// LEGADO no teste de migracao WFS1 -> WFS2.
#include <cstdio>
#include <cstdint>
#include <cstring>

#include "../net/wifi_saved.hpp"
#include "../ui/app_wifi.hpp"
#include "../ui/app_connect_drivers.hpp"
// FakeAp + Harness do teste de radio, REAPROVEITADOS (nao duplicados):
// o header tem main() proprio, renomeado aqui para nao colidir com o
// main() deste arquivo; o CHECK dele e desfeito logo depois.
#define main wifi_radio_tests_main_disabled
#include "wifi_bt_radio_tests.hpp"
#undef main
#undef CHECK

// Stubs minimos de hal:: para linkar ui/desktop.hpp no host (mesmo padrao
// de tests/host_sim.cpp). Nunca usados pelos testes — so satisfazem o
// linker, porque desktop.hpp puxa o mundo do desktop/kernel.
// (hal::entropy e hal::read_ticks ja vem do header do teste de radio.)
namespace hal {
inline const char* arch_name() { return "host-test"; }
inline const char* hw_bus_info() { return ""; }
inline uint64_t ticks_per_second() { return 1000; }
inline void cpu_relax() {}
inline void serial_write(const char*) {}
inline bool can_write_boot_volume() { return false; }
inline bool write_boot_file(const char*, const void*, size_t) { return false; }
inline int usb_devices(UsbDevRecord*, int) { return 0; }
inline void* usb_bus() { return nullptr; }   // sem xHCI no teste (Bluetooth nativo fica NO_BUS)
inline net::Nic* net_nic() { return nullptr; }
inline audio::Sink* audio_sink() { return nullptr; }
inline uint32_t thread_create(const char*, void (*)(void*), void*, bool) { return 0; }
inline void thread_reap() {}
inline nvme::Bus* nvme_bus() { return nullptr; }
// v4.8: o Assistente roda linhas no GiraShell (DesktopEnvironment::run_shell), o que passa a linkar o Shell inteiro.
inline const char* timer_source() { return "host-test"; }
inline void set_keyboard_layout(KbLayout) {}
inline KbLayout keyboard_layout() { return KbLayout{}; }
inline uint32_t cpu_count() { return 1; }
inline bool save_settings(const BootInfo&, const PersistedSettings&) { return false; }
inline const char* net_status() { return ""; }
inline const char* usb_status() { return ""; }
inline const char* nvme_status() { return ""; }
inline const char* kernel_status() { return ""; }
} // namespace hal

#include "../ui/desktop.hpp"

namespace wifi_bt_saved_ui_tests {

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; printf("FAIL: %s (linha %d)\n", (msg), __LINE__); } \
} while (0)

// ---- Backend em memoria (imita persist::SilentPersistStore) ------------
// remove() marca como nao usado MAS MANTEM os bytes — igual ao store
// real — para que o teste de forget() prove a sobrescrita com zeros.
struct MemBackend {
    struct Slot { char key[64]{}; uint8_t val[256]{}; size_t len = 0; bool used = false; };
    Slot slots[32]{};
    int find(const char* key) const {
        for (int i = 0; i < 32; ++i)
            if (slots[i].key[0] && kstd::streq(slots[i].key, key)) return i;
        return -1;
    }
    bool contains_bytes(const uint8_t* needle, size_t nlen) const {
        if (!needle || nlen == 0) return false;
        for (int i = 0; i < 32; ++i) {
            if (slots[i].len < nlen) continue;
            for (size_t off = 0; off + nlen <= slots[i].len; ++off)
                if (memcmp(slots[i].val + off, needle, nlen) == 0) return true;
        }
        return false;
    }
};
static bool mem_put(void* ctx, const char* key, const uint8_t* data, size_t len, uint32_t) {
    auto* m = static_cast<MemBackend*>(ctx);
    int s = m->find(key);
    if (s < 0) {
        for (int i = 0; i < 32; ++i) if (!m->slots[i].key[0]) { s = i; break; }
        if (s < 0) return false;
        kstd::strcpy_safe(m->slots[s].key, key, sizeof(m->slots[s].key));
    }
    if (len > sizeof(m->slots[s].val)) return false;
    memset(m->slots[s].val, 0, sizeof(m->slots[s].val));
    if (len) memcpy(m->slots[s].val, data, len);
    m->slots[s].len = len;
    m->slots[s].used = true;
    return true;
}
static bool mem_get(void* ctx, const char* key, uint8_t* out, size_t cap, size_t* out_len) {
    auto* m = static_cast<MemBackend*>(ctx);
    const int s = m->find(key);
    if (s < 0 || !m->slots[s].used) return false;
    if (m->slots[s].len > cap) return false;
    if (m->slots[s].len) memcpy(out, m->slots[s].val, m->slots[s].len);
    *out_len = m->slots[s].len;
    return true;
}
static bool mem_remove(void* ctx, const char* key, uint32_t) {
    auto* m = static_cast<MemBackend*>(ctx);
    const int s = m->find(key);
    if (s < 0 || !m->slots[s].used) return false;
    m->slots[s].used = false;  // bytes mantidos de proposito (ver comentario acima)
    return true;
}
static wifi_saved::StoreBackend mem_backend(MemBackend* m) {
    wifi_saved::StoreBackend b{};
    b.ctx = m;
    b.put = &mem_put;
    b.get = &mem_get;
    b.remove = &mem_remove;
    return b;
}

// ---- Entropia deterministica (TESTE ONLY) -------------------------------
static uint64_t g_rng_state = 0x9E3779B97F4A7C15ull;
static bool test_random(void*, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        g_rng_state ^= g_rng_state << 13;
        g_rng_state ^= g_rng_state >> 7;
        g_rng_state ^= g_rng_state << 17;
        out[i] = static_cast<uint8_t>(g_rng_state >> 56);
    }
    return true;
}

static const uint8_t DEVICE_SECRET[6] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55}; // MAC do 5558 (fixture)
// Senha da conta do usuario (fixture): e ESTE o segredo do cofre em
// producao (ver wifi_saved.hpp). O MAC acima so e usado como segredo
// LEGADO no teste de migracao WFS1 -> WFS2 — nunca como chave nova.
static const char ACCOUNT_PASSWORD[] = "senha-da-conta-123";
static const char OTHER_PASSWORD[] = "outra-senha-da-conta";

// ---- MMIO falso para o driver -------------------------------------------
static uint32_t fake_rd(void*, uint32_t) { return 0; }
static void fake_wr(void*, uint32_t, uint32_t) {}
static wifi_qca95xx::Qca95xxPcieDriver make_driver() {
    wifi_qca95xx::Qca95xxPcieDriver d;
    wifi_qca95xx::MmioOps mmio{nullptr, &fake_rd, &fake_wr};
    d.init_pci(0x168C, 0x0036, 0x1028, 0x020E, 0x01, mmio, DEVICE_SECRET);
    return d;
}

static void test_gcm_known_vector() {
    // Vetor conhecido NIST GCM (McGrew-Viega, caso 1), conferido contra
    // OpenSSL (node crypto): chave 128 bits zero, IV 96 bits zero,
    // plaintext vazio -> tag 58e2fccefa7e3061367f1d57a4e7455a.
    const uint8_t key[16]{};
    const uint8_t iv[12]{};
    uint8_t out[16]{};
    CHECK(crypto::AesGcm::seal(key, 16, iv, nullptr, 0, nullptr, 0, out),
          "gcm: seal do vetor conhecido");
    const uint8_t expect_tag[16] = {0x58, 0xe2, 0xfc, 0xce, 0xfa, 0x7e, 0x30, 0x61,
                                    0x36, 0x7f, 0x1d, 0x57, 0xa4, 0xe7, 0x45, 0x5a};
    CHECK(memcmp(out, expect_tag, 16) == 0, "gcm: tag do vetor conhecido NIST");
    uint8_t dec[1]{};
    CHECK(crypto::AesGcm::open(key, 16, iv, nullptr, 0, out, 16, dec),
          "gcm: open do vetor conhecido");
    out[0] ^= 1;
    CHECK(!crypto::AesGcm::open(key, 16, iv, nullptr, 0, out, 16, dec),
          "gcm: tag adulterada rejeitada");
    // Segundo vetor (16 bytes zero, tambem conferido contra OpenSSL):
    // ct 0388dace60b6a392f328c2b971b2fe78, tag ab6e47d42cec13bdf53a67b21257bddf.
    const uint8_t pt16[16]{};
    uint8_t out32[32]{};
    CHECK(crypto::AesGcm::seal(key, 16, iv, nullptr, 0, pt16, 16, out32),
          "gcm: seal 16B zero");
    const uint8_t expect_ct[16] = {0x03, 0x88, 0xda, 0xce, 0x60, 0xb6, 0xa3, 0x92,
                                   0xf3, 0x28, 0xc2, 0xb9, 0x71, 0xb2, 0xfe, 0x78};
    const uint8_t expect_tag16[16] = {0xab, 0x6e, 0x47, 0xd4, 0x2c, 0xec, 0x13, 0xbd,
                                      0xf5, 0x3a, 0x67, 0xb2, 0x12, 0x57, 0xbd, 0xdf};
    CHECK(memcmp(out32, expect_ct, 16) == 0, "gcm: ciphertext do vetor 16B");
    CHECK(memcmp(out32 + 16, expect_tag16, 16) == 0, "gcm: tag do vetor 16B");
}

static void test_vault_roundtrip_and_wrong_secret() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(!store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "cofre: save antes do unlock recusa");
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "cofre: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 1, 1000),
          "cofre: save Casa");
    CHECK(store.save("Trabalho", "outra-senha-456", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "cofre: save Trabalho");
    CHECK(store.save("CafeAberto", "", wifi_qca95xx::Security::OPEN, false, false, 2, 1000),
          "cofre: save rede aberta sem senha");
    CHECK(store.save_hidden("Oculta5G", "oculta-senha-789", wifi_qca95xx::Security::WPA2_PSK, true, 3, 1000),
          "cofre: save rede oculta");
    CHECK(store.count() == 4, "cofre: 4 redes salvas");
    CHECK(store.find("Oculta5G") && store.find("Oculta5G")->hidden, "cofre: oculta marcada");
    CHECK(store.find("Casa") && store.find("Casa")->priority == 1, "cofre: prioridade guardada");

    char pass[64]{};
    size_t n = store.reveal("Casa", pass, sizeof(pass));
    CHECK(n == 15 && memcmp(pass, "senha-forte-123", 15) == 0, "cofre: reveal Casa round-trip");
    crypto::secure_zero(pass, sizeof(pass));
    n = store.reveal("Trabalho", pass, sizeof(pass));
    CHECK(n == 15 && memcmp(pass, "outra-senha-456", 15) == 0, "cofre: reveal Trabalho round-trip");
    crypto::secure_zero(pass, sizeof(pass));
    CHECK(store.reveal("Inexistente", pass, sizeof(pass)) == 0, "cofre: reveal de rede ausente falha");
    CHECK(store.reveal("CafeAberto", pass, sizeof(pass)) == 0, "cofre: rede aberta nao tem senha");

    // Senha/chave errada nao decifra: outra senha de conta. O unlock
    // FALHA explicitamente (verificador HMAC nao confere) — nada de
    // unlock true com o cofre esvaziado em silencio (P2-8).
    wifi_saved::WifiSavedStore wrong;
    wrong.bind(mem_backend(&mem));
    wrong.set_entropy(&test_random, nullptr);
    CHECK(!wrong.unlock_with_password(OTHER_PASSWORD, 1000),
          "cofre: unlock com outra senha FALHA (verificador)");
    CHECK(wrong.count() == 0 && wrong.corrupt_count() == 0,
          "cofre: chave errada -> unlock recusado, load nem roda");
    CHECK(wrong.reveal("Casa", pass, sizeof(pass)) == 0, "cofre: chave errada nao revela senha");
    crypto::secure_zero(pass, sizeof(pass));

    // Adulteracao de 1 byte do ciphertext -> registro rejeitado.
    const int slot = mem.find("wifi.saved.00");
    CHECK(slot >= 0, "cofre: slot 00 existe");
    uint8_t rec[135]{};
    size_t rlen = 0;
    CHECK(mem_get(&mem, "wifi.saved.00", rec, sizeof(rec), &rlen) && rlen == 135, "cofre: le registro bruto");
    rec[60] ^= 0x01;
    CHECK(mem_put(&mem, "wifi.saved.00", rec, rlen, 2000), "cofre: grava registro adulterado");
    wifi_saved::WifiSavedStore tamp;
    tamp.bind(mem_backend(&mem));
    tamp.set_entropy(&test_random, nullptr);
    CHECK(tamp.unlock_with_password(ACCOUNT_PASSWORD, 1000), "cofre: unlock apos adulteracao");
    CHECK(tamp.count() == 3 && tamp.corrupt_count() == 1,
          "cofre: 1 registro adulterado rejeitado, 3 intactos");
}

static void test_forget_zeroes_and_sweep() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "forget: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "forget: save Casa");
    CHECK(store.save("Trabalho", "outra-senha-456", wifi_qca95xx::Security::WPA2_PSK, true, false, 1, 1000),
          "forget: save Trabalho");

    // Varredura: nenhuma senha em claro em nenhum valor persistido.
    const char* secrets[] = {"senha-forte-123", "outra-senha-456"};
    for (const char* s : secrets) {
        CHECK(!mem.contains_bytes(reinterpret_cast<const uint8_t*>(s), strlen(s)),
              "sweep: senha nunca aparece em claro no backend");
    }
    // O registro bruto nao e a senha nem contem o SSID cifrado junto a ela.
    const int slot = mem.find("wifi.saved.00");
    CHECK(slot >= 0 && memcmp(mem.slots[slot].val, "senha-forte-123", 15) != 0,
          "sweep: registro bruto difere da senha");

    CHECK(store.forget("Casa", 2000), "forget: esquecer Casa");
    CHECK(!store.contains("Casa") && store.count() == 1, "forget: Casa sumiu do cofre");
    CHECK(store.reveal("Casa", nullptr, 0) == 0, "forget: reveal apos esquecer falha");
    // O slot foi sobrescrito com zeros ANTES da remocao (o backend mantem
    // os bytes apos remove, como o store real — ver MemBackend).
    bool all_zero = true;
    for (size_t i = 0; i < sizeof(mem.slots[slot].val); ++i)
        if (mem.slots[slot].val[i] != 0) { all_zero = false; break; }
    CHECK(all_zero, "forget: slot sobrescrito com zeros");
    CHECK(!store.forget("Casa", 2000), "forget: esquecer de novo falha");
    CHECK(!mem.contains_bytes(reinterpret_cast<const uint8_t*>("senha-forte-123"), 15),
          "sweep: senha esquecida nao resta em claro no backend");

    // Validacoes de save().
    CHECK(!store.save("", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 3000),
          "validacao: SSID vazio recusa");
    CHECK(!store.save("Curta", "1234567", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 3000),
          "validacao: WPA2 com 7 caracteres recusa");
    CHECK(!store.save("Longa", "1234567890123456789012345678901234567890123456789012345678901234",
                      wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 3000),
          "validacao: WPA2 com 64 caracteres recusa");
    CHECK(!store.save("AbertaComSenha", "senha-forte-123", wifi_qca95xx::Security::OPEN, true, false, 0, 3000),
          "validacao: rede aberta com senha recusa");
    // Cofre cheio: 16 redes no maximo.
    for (int i = 0; i < 15; ++i) {
        char ssid[16]{};
        snprintf(ssid, sizeof(ssid), "Rede%02d", i);
        CHECK(store.save(ssid, "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0xFF, 3000),
              "validacao: enche o cofre");
    }
    CHECK(store.count() == 16, "validacao: cofre com 16 redes");
    CHECK(!store.save("DecimaSetima", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 3000),
          "validacao: 17a rede recusa (cofre cheio)");
}

static void test_auto_reconnect_order() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "auto: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 2, 1000), "auto: Casa prio 2");
    CHECK(store.save("Trabalho", "outra-senha-456", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000), "auto: Trabalho prio 0");
    CHECK(store.save("Cafe", "cafe-senha-789", wifi_qca95xx::Security::WPA2_PSK, true, false, 1, 1000), "auto: Cafe prio 1");
    CHECK(store.save("Oculta5G", "oculta-senha-789", wifi_qca95xx::Security::WPA2_PSK, true, true, 0, 1000), "auto: Oculta prio 0");
    CHECK(store.save("SemAuto", "semauto-senha-1", wifi_qca95xx::Security::WPA2_PSK, false, false, 0, 1000), "auto: SemAuto off");

    char order[16][33]{};
    size_t n = store.auto_connect_order(order, 16);
    CHECK(n == 4, "auto: 4 redes com auto_connect");
    CHECK(kstd::streq(order[0], "Trabalho") && kstd::streq(order[1], "Oculta5G") &&
          kstd::streq(order[2], "Cafe") && kstd::streq(order[3], "Casa"),
          "auto: ordem de preferencia (prio, desempate slot)");

    const char* vis1[] = {"Cafe", "Casa"};
    const wifi_saved::SavedEntry* pick = store.pick_visible(vis1, 2);
    CHECK(pick && kstd::streq(pick->ssid, "Cafe"), "auto: pick_visible prefere Cafe a Casa");
    const char* vis2[] = {"Casa"};
    pick = store.pick_visible(vis2, 1);
    CHECK(pick && kstd::streq(pick->ssid, "Casa"), "auto: pick_visible com 1 visivel");
    const char* vis3[] = {"Oculta5G"};
    pick = store.pick_visible(vis3, 1);
    CHECK(pick == nullptr, "auto: oculta nao e escolhida pela varredura");
    const char* vis4[] = {"Desconhecida"};
    pick = store.pick_visible(vis4, 1);
    CHECK(pick == nullptr, "auto: nenhuma salva visivel -> nullptr");
    // Oculta continua na ordem de boot (tentativa direta apos a varredura).
    CHECK(n == 4 && kstd::streq(order[1], "Oculta5G"), "auto: oculta presente na ordem de boot");

    CHECK(store.set_auto_connect("Trabalho", false, 2000), "auto: desliga auto de Trabalho");
    n = store.auto_connect_order(order, 16);
    CHECK(n == 3 && kstd::streq(order[0], "Oculta5G"), "auto: Trabalho sai da ordem");
    CHECK(store.set_priority("Casa", 0, 2000), "auto: Casa vira prio 0");
    n = store.auto_connect_order(order, 16);
    CHECK(n == 3 && kstd::streq(order[0], "Casa") && kstd::streq(order[1], "Oculta5G"),
          "auto: reordenacao por prioridade");
    char pass[64]{};
    CHECK(store.reveal("Casa", pass, sizeof(pass)) == 15, "auto: senha intacta apos reseal");
    crypto::secure_zero(pass, sizeof(pass));
}

static wifi_qca95xx::NetworkInfo mk_net(const char* ssid, int8_t rssi,
                                        wifi_qca95xx::Security sec, bool connected = false) {
    wifi_qca95xx::NetworkInfo n{};
    kstd::strcpy_safe(n.ssid, ssid, sizeof(n.ssid));
    n.rssi_dbm = rssi;
    n.security = sec;
    n.connected = connected;
    return n;
}

static void test_ui_model_rows_and_states() {
    CHECK(appwifi::signal_bars(-50) == 4, "ui: -50 dBm = 4 barras");
    CHECK(appwifi::signal_bars(-60) == 3, "ui: -60 dBm = 3 barras");
    CHECK(appwifi::signal_bars(-70) == 2, "ui: -70 dBm = 2 barras");
    CHECK(appwifi::signal_bars(-80) == 1, "ui: -80 dBm = 1 barra");
    CHECK(appwifi::signal_bars(-90) == 0, "ui: -90 dBm = 0 barras");

    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "ui: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "ui: salva Casa");

    wifi_qca95xx::Qca95xxPcieDriver drv_off;  // nunca inicializado
    wifi_qca95xx::Qca95xxPcieDriver drv = make_driver();  // inicializado, radio off
    appwifi::WifiApp app;
    app.bind(&drv_off, &store);

    // Sem driver: estado honesto.
    app.refresh();
    CHECK(app.empty_state() == appwifi::EmptyState::NO_DRIVER, "ui: refresh sem driver -> NO_DRIVER");
    CHECK(kstd::streq(app.empty_message(), "Sem adaptador Wi-Fi"), "ui: mensagem sem adaptador");
    // Radio desligado (driver inicializado, radio off por padrao).
    app.bind(&drv, &store);
    app.refresh();
    CHECK(app.empty_state() == appwifi::EmptyState::RADIO_OFF, "ui: radio desligado -> RADIO_OFF");
    CHECK(kstd::streq(app.empty_message(), "Wi-Fi desligado"), "ui: mensagem Wi-Fi desligado");
    char st[128]{};
    app.status_line(st, sizeof(st));
    CHECK(kstd::streq(st, "Wi-Fi desligado"), "ui: status Wi-Fi desligado");
    CHECK(app.auto_connect_candidate() == nullptr, "ui: sem radio nao ha candidata");

    drv.set_radio_enabled(true);
    app.refresh();
    CHECK(app.empty_state() == appwifi::EmptyState::NO_NETWORKS, "ui: radio on, scan 0 -> NO_NETWORKS");
    CHECK(kstd::streq(app.empty_message(), "Nenhuma rede encontrada"), "ui: mensagem nenhuma rede");
    app.status_line(st, sizeof(st));
    CHECK(kstd::contains(st, "nenhuma rede encontrada"), "ui: status nenhuma rede");

    // Varredura explicita (fixture): conectada primeiro, depois RSSI.
    wifi_qca95xx::NetworkInfo scan[4];
    scan[0] = mk_net("Vizinho", -80, wifi_qca95xx::Security::WPA2_PSK);
    scan[1] = mk_net("Casa", -60, wifi_qca95xx::Security::WPA2_PSK, true);
    scan[2] = mk_net("CafeAberto", -70, wifi_qca95xx::Security::OPEN);
    scan[3] = mk_net("Trabalho", -50, wifi_qca95xx::Security::WPA3_SAE);
    // A marcacao de conectada vem do flag do fixture aqui (o driver
    // real conecta de verdade — ver test_ui_refresh_with_live_driver,
    // que usa o FakeAp do teste de radio).
    app.refresh_from(scan, 4);
    CHECK(app.empty_state() == appwifi::EmptyState::OK, "ui: 4 redes -> OK");
    CHECK(app.row_count() == 4, "ui: 4 linhas");
    CHECK(kstd::streq(app.rows()[0].ssid, "Casa") && app.rows()[0].connected,
          "ui: conectada primeiro");
    CHECK(app.rows()[0].saved && app.rows()[0].auto_connect, "ui: Casa marcada como salva");
    CHECK(kstd::streq(app.rows()[1].ssid, "Trabalho") && app.rows()[1].bars == 4,
          "ui: maior RSSI depois (-50 = 4 barras)");
    CHECK(app.rows()[2].security == wifi_qca95xx::Security::OPEN, "ui: rede aberta depois");
    CHECK(kstd::streq(app.rows()[3].ssid, "Vizinho"), "ui: menor RSSI por ultimo");
    char det[128]{};
    appwifi::row_detail(app.rows()[1], det, sizeof(det));
    CHECK(kstd::contains(det, "sinal 4/4") && kstd::contains(det, "WPA3") && kstd::contains(det, "cadeado"),
          "ui: detalhe WPA3 com sinal e cadeado");
    appwifi::row_detail(app.rows()[2], det, sizeof(det));
    CHECK(kstd::contains(det, "aberta") && !kstd::contains(det, "cadeado"),
          "ui: rede aberta sem cadeado");
    app.status_line(st, sizeof(st));
    CHECK(kstd::contains(st, "4 redes disponíveis"), "ui: status 4 redes");

    const wifi_saved::SavedEntry* cand = app.auto_connect_candidate();
    CHECK(cand && kstd::streq(cand->ssid, "Casa"), "ui: candidata auto-reconnect e Casa");
}

static void test_password_prompt_and_open_and_hidden() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "prompt: unlock");
    wifi_qca95xx::Qca95xxPcieDriver drv = make_driver();
    drv.set_radio_enabled(true);
    appwifi::WifiApp app;
    app.bind(&drv, &store);
    wifi_qca95xx::NetworkInfo scan[2];
    scan[0] = mk_net("Casa", -60, wifi_qca95xx::Security::WPA2_PSK);
    scan[1] = mk_net("CafeAberto", -70, wifi_qca95xx::Security::OPEN);
    app.refresh_from(scan, 2);

    CHECK(!app.open_password("Inexistente"), "prompt: rede fora da lista nao abre");
    CHECK(!app.open_password("CafeAberto"), "prompt: rede aberta nao abre prompt de senha");
    CHECK(app.open_password("Casa"), "prompt: abre para rede WPA2");
    CHECK(app.prompt_open() && kstd::streq(app.prompt_ssid(), "Casa"), "prompt: SSID do prompt");
    CHECK(!app.vkeyboard_visible(false, 0), "prompt: sem toque nao mostra teclado virtual");
    CHECK(app.vkeyboard_visible(true, 0), "prompt: com toque mostra teclado virtual");

    // Senha curta demais.
    app.password_field().set("1234567");
    char out[65]{};
    size_t olen = 0;
    CHECK(app.submit_password(out, sizeof(out), olen) == appwifi::SubmitResult::TOO_SHORT,
          "prompt: 7 caracteres rejeitado");
    CHECK(app.prompt_open(), "prompt: continua aberto apos erro");
    // Mostrar/ocultar.
    app.password_field().set("senha-forte-123");
    char disp[65]{};
    app.password_display(disp, sizeof(disp));
    CHECK(kstd::streq(disp, "***************"), "prompt: senha mascarada por padrao");
    app.toggle_show_password();
    app.password_display(disp, sizeof(disp));
    CHECK(kstd::streq(disp, "senha-forte-123"), "prompt: mostrar senha exibe o texto");
    app.toggle_show_password();
    CHECK(app.submit_password(out, sizeof(out), olen) == appwifi::SubmitResult::OK && olen == 15 &&
          memcmp(out, "senha-forte-123", 15) == 0,
          "prompt: submit entrega a senha");
    crypto::secure_zero(out, sizeof(out));
    CHECK(!app.prompt_open(), "prompt: fecha apos submit");
    CHECK(app.password_field().len == 0, "prompt: campo zerado apos submit");

    // Rede aberta: aviso + confirmacao explicita.
    CHECK(app.open_network("CafeAberto"), "aberta: abre aviso");
    CHECK(app.open_pending(), "aberta: confirmacao pendente");
    CHECK(kstd::contains(app.open_warning_text(), "sem criptografia"),
          "aberta: aviso menciona falta de criptografia");
    char ssid[33]{};
    CHECK(app.confirm_open(ssid, sizeof(ssid)) && kstd::streq(ssid, "CafeAberto"),
          "aberta: confirmacao devolve SSID");
    CHECK(!app.open_pending(), "aberta: pendencia limpa");
    CHECK(!app.confirm_open(ssid, sizeof(ssid)), "aberta: segunda confirmacao falha");

    // Rede oculta: SSID digitado + senha.
    app.open_hidden_prompt();
    CHECK(app.hidden_open(), "oculta: prompt aberto");
    app.hidden_ssid_field().set("Oculta5G");
    app.hidden_password_field().set("curta");
    char hs[33]{}, hp[65]{};
    size_t hplen = 0;
    CHECK(!app.submit_hidden(wifi_qca95xx::Security::WPA2_PSK, hs, sizeof(hs), hp, sizeof(hp), hplen),
          "oculta: senha curta rejeitada");
    app.hidden_password_field().set("oculta-senha-789");
    CHECK(app.submit_hidden(wifi_qca95xx::Security::WPA2_PSK, hs, sizeof(hs), hp, sizeof(hp), hplen) &&
          kstd::streq(hs, "Oculta5G") && hplen == 16 &&
          memcmp(hp, "oculta-senha-789", 16) == 0,
          "oculta: submit entrega SSID + senha");
    crypto::secure_zero(hp, sizeof(hp));
    CHECK(!app.hidden_open() && app.hidden_password_field().len == 0, "oculta: campo zerado apos submit");

    // Esquecer pela UI: some do cofre e do driver.
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "forget-ui: salva Casa");
    CHECK(app.forget("Casa", 2000), "forget-ui: esquecer pela UI");
    CHECK(!store.contains("Casa"), "forget-ui: fora do cofre");
    CHECK(app.toggle_auto_connect("CafeAberto", 2000) == false, "forget-ui: auto de rede nao salva falha");
}

static void test_connect_tab_with_networks() {
    wifidet::Device d{};
    CHECK(wifidet::scan_pci_one(0x8086, 0x2723, 0x02, 0x80, 0, 3, 0, d), "tab: dispositivo Wi-Fi");
    d.state = wifidet::State::READY;

    // Aba antiga continua igual (regressao).
    connectui::TabModel t = connectui::wifi_tab(d, 2, 0);
    bool has_aviso = false;
    for (int i = 0; i < t.n; ++i)
        if (kstd::contains(t.lines[i].value, "nao conectado")) has_aviso = true;
    CHECK(has_aviso, "tab: wifi_tab antiga intacta");

    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "tab: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "tab: salva Casa");
    wifi_qca95xx::Qca95xxPcieDriver drv = make_driver();
    drv.set_radio_enabled(true);
    appwifi::WifiApp app;
    app.bind(&drv, &store);

    // Sem redes: linha honesta de estado vazio.
    app.refresh();
    connectui::TabModel t2 = connectui::wifi_tab_with_networks(d, app);
    bool has_empty = false;
    for (int i = 0; i < t2.n; ++i)
        if (kstd::streq(t2.lines[i].label, "Redes") &&
            kstd::contains(t2.lines[i].value, "Nenhuma rede encontrada")) has_empty = true;
    CHECK(has_empty, "tab: sem redes mostra 'Nenhuma rede encontrada'");

    wifi_qca95xx::NetworkInfo scan[3];
    scan[0] = mk_net("Casa", -60, wifi_qca95xx::Security::WPA2_PSK, true);
    scan[1] = mk_net("Trabalho", -50, wifi_qca95xx::Security::WPA3_SAE);
    scan[2] = mk_net("CafeAberto", -70, wifi_qca95xx::Security::OPEN);
    app.refresh_from(scan, 3);
    connectui::TabModel t3 = connectui::wifi_tab_with_networks(d, app);
    bool has_casa = false, has_trab = false, has_cafe = false;
    for (int i = 0; i < t3.n; ++i) {
        if (kstd::streq(t3.lines[i].label, "Casa") &&
            kstd::contains(t3.lines[i].value, "Conectada") && kstd::contains(t3.lines[i].value, "Salva"))
            has_casa = true;
        if (kstd::streq(t3.lines[i].label, "Trabalho") &&
            kstd::contains(t3.lines[i].value, "sinal 4/4") && kstd::contains(t3.lines[i].value, "cadeado"))
            has_trab = true;
        if (kstd::streq(t3.lines[i].label, "CafeAberto") &&
            kstd::contains(t3.lines[i].value, "aberta")) has_cafe = true;
    }
    CHECK(has_casa, "tab: Casa com Conectada + Salva");
    CHECK(has_trab, "tab: Trabalho com sinal 4/4 + cadeado");
    CHECK(has_cafe, "tab: CafeAberto como aberta");
}

static void test_menu_icon() {
    // Sobrecarga de valores puros: todos os ramos.
    wifi_menu_icon::State s = wifi_menu_icon::compute(false, false, false, -90, "");
    CHECK(s.alpha == 115 && s.bars == 0 && !s.present && kstd::streq(s.hint, "Sem Wi-Fi"),
          "icone: sem adaptador");
    s = wifi_menu_icon::compute(true, false, false, -90, "");
    CHECK(s.alpha == 115 && s.bars == 0 && kstd::streq(s.hint, "Wi-Fi desligado"),
          "icone: radio desligado");
    s = wifi_menu_icon::compute(true, true, false, -60, "");
    CHECK(s.alpha == 180 && s.bars == 0 && kstd::contains(s.hint, "sem conexão"),
          "icone: radio ligado sem conexao");
    s = wifi_menu_icon::compute(true, true, true, -60, "Casa");
    CHECK(s.alpha == 235 && s.bars == 3 && kstd::contains(s.hint, "Casa"),
          "icone: conectado -60 dBm = 3 barras");
    s = wifi_menu_icon::compute(true, true, true, -50, "Casa");
    CHECK(s.bars == 4, "icone: conectado -50 dBm = 4 barras");

    // A partir do driver real sem transporte: nao inicializado, radio
    // off, radio on sem conexao. O ramo conectado (connected() true)
    // e coberto pelo caminho de producao em
    // test_ui_refresh_with_live_driver().
    wifi_qca95xx::Qca95xxPcieDriver drv;
    s = wifi_menu_icon::compute_from_driver(drv);
    CHECK(!s.present && s.alpha == 115, "icone: driver nao inicializado");
    drv = make_driver();
    s = wifi_menu_icon::compute_from_driver(drv);
    CHECK(s.present && !s.radio_on && kstd::streq(s.hint, "Wi-Fi desligado"),
          "icone: driver inicializado, radio off");
    drv.set_radio_enabled(true);
    s = wifi_menu_icon::compute_from_driver(drv);
    CHECK(s.present && s.radio_on && !s.connected && s.alpha == 180,
          "icone: radio on, sem conexao");
}

// ---- P0-4 + P1-1: cofre amarrado a senha da conta; fluxo do driver ----
// O driver vai chamar save() no connect e reveal() no reconnect_auto;
// o login destrava o cofre com a senha digitada. Sem senha, tudo recusa.
static void test_vault_password_binding_and_driver_flow() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    // Fail-closed: sem senha de conta, sem cofre.
    CHECK(!store.unlock_with_password("", 1000), "p0-4: senha vazia recusa o unlock");
    CHECK(!store.unlock_with_password(nullptr, 1000), "p0-4: senha nula recusa o unlock");
    CHECK(!store.save("Casa-5G", "senha-teste-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "p0-4: save com cofre trancado recusa");
    char pass[64]{};
    CHECK(store.reveal("Casa-5G", pass, sizeof(pass)) == 0, "p0-4: reveal com cofre trancado falha");

    // Login: destrava com a senha da conta; driver grava no connect.
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p0-4: unlock com senha da conta");
    CHECK(store.save("Casa-5G", "senha-teste-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "p1-1: save no connect (driver)");
    CHECK(store.save("Casa-5G", "nova-senha-999", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 2000),
          "p1-1: save atualiza a senha da mesma rede");
    // Fim da sessao: tranca; reconnect no boot: destrava e revela.
    store.lock();
    CHECK(!store.unlocked() && store.count() == 0, "p1-1: lock limpa a RAM do cofre");
    CHECK(store.reveal("Casa-5G", pass, sizeof(pass)) == 0, "p1-1: reveal trancado falha");
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p1-1: unlock no boot");
    CHECK(store.count() == 1, "p1-1: rede persiste entre sessoes");
    size_t n = store.reveal("Casa-5G", pass, sizeof(pass));
    CHECK(n == 14 && memcmp(pass, "nova-senha-999", 14) == 0,
          "p1-1: reveal no reconnect_auto devolve a senha atual");
    crypto::secure_zero(pass, sizeof(pass));
}

// ---- P2-8: sal nunca recriado com registros; senha errada falha --------
static void test_vault_salt_never_recreated() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p2-8: unlock");
    CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "p2-8: save Casa");
    uint8_t salt[16]{};
    size_t slen = 0;
    CHECK(mem_get(&mem, "wifi.vault.salt", salt, sizeof(salt), &slen) && slen == 16, "p2-8: sal existe");
    // Corrompe o sal (trunca para 8 bytes) e tenta destravar com a
    // senha CORRETA: o unlock deve recusar, sem recriar o sal.
    const uint8_t trunc[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(mem_put(&mem, "wifi.vault.salt", trunc, sizeof(trunc), 2000), "p2-8: trunca o sal");
    wifi_saved::WifiSavedStore s2;
    s2.bind(mem_backend(&mem));
    s2.set_entropy(&test_random, nullptr);
    CHECK(!s2.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p2-8: sal truncado + registros -> unlock recusa");
    uint8_t salt2[16]{};
    size_t slen2 = 0;
    CHECK(mem_get(&mem, "wifi.vault.salt", salt2, sizeof(salt2), &slen2) && slen2 == 8,
          "p2-8: sal NAO foi recriado (continua com 8 bytes)");
    // Restaura o sal original: o cofre volta a abrir, nada se perdeu.
    CHECK(mem_put(&mem, "wifi.vault.salt", salt, sizeof(salt), 3000), "p2-8: restaura o sal");
    wifi_saved::WifiSavedStore s3;
    s3.bind(mem_backend(&mem));
    s3.set_entropy(&test_random, nullptr);
    CHECK(s3.unlock_with_password(ACCOUNT_PASSWORD, 1000) && s3.count() == 1,
          "p2-8: sal restaurado -> cofre intacto");
}

// ---- P1-5: TODOS os campos do cabecalho entram no AAD ------------------
// Adulterar versao, flags, security, priority ou ssid_len rejeita o
// registro (o GCM falha), mesmo com ciphertext/tag intactos.
static void test_vault_aad_covers_header() {
    static const size_t kOffsets[] = {4, 5, 6, 7, 8}; // ver, flags, security, priority, ssid_len
    static const char* kNames[] = {"versao", "flags", "security", "priority", "ssid_len"};
    for (size_t t = 0; t < 5; ++t) {
        MemBackend mem;
        wifi_saved::WifiSavedStore store;
        store.bind(mem_backend(&mem));
        store.set_entropy(&test_random, nullptr);
        CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p1-5: unlock");
        CHECK(store.save("Casa", "senha-forte-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 1, 1000),
              "p1-5: save Casa");
        uint8_t rec[135]{};
        size_t rlen = 0;
        CHECK(mem_get(&mem, "wifi.saved.00", rec, sizeof(rec), &rlen) && rlen == 135, "p1-5: le registro");
        rec[kOffsets[t]] ^= 0x01; // 1 bit no campo do cabecalho
        CHECK(mem_put(&mem, "wifi.saved.00", rec, rlen, 2000), "p1-5: grava registro adulterado");
        wifi_saved::WifiSavedStore reopen;
        reopen.bind(mem_backend(&mem));
        reopen.set_entropy(&test_random, nullptr);
        CHECK(reopen.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p1-5: unlock apos adulteracao");
        char msg[96]{};
        snprintf(msg, sizeof(msg), "p1-5: %s adulterado -> registro rejeitado", kNames[t]);
        CHECK(reopen.count() == 0 && reopen.corrupt_count() == 1, msg);
    }
}

// ---- P0-4: registros legados WFS1 (chave de MAC) sao recusados e migram
static void test_vault_legacy_migration() {
    // Constroi a mao um registro WFS1, exatamente como o cofre antigo
    // fazia: chave = PBKDF2(MAC || "GiraOS-WiFi-Vault-v1", sal, 1000),
    // AAD = "GiraOS-WiFi-v1" + SSID.
    MemBackend mem;
    uint8_t salt[16]{};
    CHECK(test_random(nullptr, salt, sizeof(salt)), "legado: sal deterministico");
    CHECK(mem_put(&mem, "wifi.vault.salt", salt, sizeof(salt), 500), "legado: grava sal");
    uint8_t km[64]{};
    size_t kml = 0;
    for (size_t i = 0; i < sizeof(DEVICE_SECRET); ++i) km[kml++] = DEVICE_SECRET[i];
    const char* dom = "GiraOS-WiFi-Vault-v1";
    for (size_t i = 0; dom[i]; ++i) km[kml++] = static_cast<uint8_t>(dom[i]);
    uint8_t legacy_key[32]{};
    pbkdf2::sha256(km, kml, salt, sizeof(salt), 1000, legacy_key, 32);
    crypto::secure_zero(km, sizeof(km));
    const char* ssid = "Casa";
    const char* pass = "senha-forte-123";
    uint8_t nonce[12]{};
    CHECK(test_random(nullptr, nonce, sizeof(nonce)), "legado: nonce");
    uint8_t aad[14 + 32]{};
    size_t aad_len = 0;
    const char* pre = "GiraOS-WiFi-v1";
    for (size_t i = 0; pre[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(pre[i]);
    for (size_t i = 0; ssid[i]; ++i) aad[aad_len++] = static_cast<uint8_t>(ssid[i]);
    uint8_t sealed[64 + 16]{};
    CHECK(crypto::AesGcm::seal(legacy_key, 32, nonce, aad, aad_len,
                               reinterpret_cast<const uint8_t*>(pass), 15, sealed),
          "legado: sela registro WFS1");
    uint8_t rec[135]{};
    rec[0] = 'W'; rec[1] = 'F'; rec[2] = 'S'; rec[3] = '1';
    rec[4] = 1; rec[5] = 1; // versao 1, flags auto_connect
    rec[6] = static_cast<uint8_t>(wifi_qca95xx::Security::WPA2_PSK);
    rec[7] = 0; rec[8] = 4;
    for (size_t i = 0; i < 4; ++i) rec[9 + i] = static_cast<uint8_t>(ssid[i]);
    for (size_t i = 0; i < 12; ++i) rec[41 + i] = nonce[i];
    rec[53] = 15; rec[54] = 0;
    for (size_t i = 0; i < 15; ++i) rec[55 + i] = sealed[i];
    for (size_t i = 0; i < 16; ++i) rec[119 + i] = sealed[15 + i];
    CHECK(mem_put(&mem, "wifi.saved.00", rec, sizeof(rec), 600), "legado: grava registro WFS1");

    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    // O cofre novo NAO abre o legado com a senha: recusa e marca.
    CHECK(!store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "legado: unlock recusa cofre WFS1");
    CHECK(store.legacy_pending(), "legado: legacy_pending marcado");
    CHECK(store.count() == 0, "legado: 0 redes validas antes de migrar");
    // Segredo legado errado nao migra nada.
    const uint8_t wrong_mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    CHECK(!store.migrate_legacy(wrong_mac, sizeof(wrong_mac),
                                reinterpret_cast<const uint8_t*>(ACCOUNT_PASSWORD),
                                kstd::strlen(ACCOUNT_PASSWORD), 1000, 1000),
          "legado: MAC errado nao migra");
    // Migracao com o MAC certo + senha nova: re-cifra como WFS2.
    CHECK(store.migrate_legacy(DEVICE_SECRET, sizeof(DEVICE_SECRET),
                              reinterpret_cast<const uint8_t*>(ACCOUNT_PASSWORD),
                              kstd::strlen(ACCOUNT_PASSWORD), 1000, 1000),
          "legado: migracao WFS1 -> WFS2");
    CHECK(store.unlocked() && store.count() == 1 && store.legacy_count() == 0,
          "legado: 1 rede migrada, 0 legadas restantes");
    char out[64]{};
    size_t n = store.reveal("Casa", out, sizeof(out));
    CHECK(n == 15 && memcmp(out, "senha-forte-123", 15) == 0, "legado: senha intacta apos migracao");
    crypto::secure_zero(out, sizeof(out));
    crypto::secure_zero(legacy_key, sizeof(legacy_key));
    // Cofre novo abre direto com a senha (verificador persistido).
    wifi_saved::WifiSavedStore reopen;
    reopen.bind(mem_backend(&mem));
    reopen.set_entropy(&test_random, nullptr);
    CHECK(reopen.unlock_with_password(ACCOUNT_PASSWORD, 1000) && reopen.count() == 1,
          "legado: unlock com senha apos migracao");
}

// ---- P1-6: UI ligada ao driver real conectado (FakeAp) ------------------
// refresh() pelo caminho de producao: ordenacao "conectada primeiro,
// depois RSSI" e status_line com o SSID ativo.
static void test_ui_refresh_with_live_driver() {
    wifi_radio_tests::Harness h;
    CHECK(h.setup(), "live: harness FakeAp + driver");
    const uint8_t bssid2[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
    const uint8_t bssid3[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0x03};
    // A rede conectada (Casa-5G, -70 dBm) NAO e a mais forte: a ordem
    // tem de vir do flag de conectada, nao do RSSI.
    h.inject_beacon("Casa-5G", h.ap.bssid, 1, -70);
    h.inject_beacon("GiraOS-Aberta", bssid2, 0, -61);
    h.inject_beacon("Vizinho-WPA3", bssid3, 2, -50);
    CHECK(h.drv.scan_count() == 3, "live: 3 redes ouvidas pelo radio");
    CHECK(h.drv.connect("Casa-5G", "senha-teste-123", true, 1000), "live: connect WPA2 via FakeAp");
    CHECK(h.drv.connected(), "live: driver conectado");
    CHECK(kstd::streq(h.drv.active_ssid(), "Casa-5G"), "live: SSID ativo = Casa-5G");

    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "live: unlock do cofre");
    CHECK(store.save("Casa-5G", "senha-teste-123", wifi_qca95xx::Security::WPA2_PSK, true, false, 0, 1000),
          "live: Casa-5G salva no cofre (o que o connect grava)");
    appwifi::WifiApp app;
    app.bind(&h.drv, &store);
    app.refresh(); // caminho de producao (scan_list do driver)
    CHECK(app.empty_state() == appwifi::EmptyState::OK, "live: refresh() -> OK");
    CHECK(app.row_count() == 3, "live: 3 linhas do driver");
    CHECK(kstd::streq(app.rows()[0].ssid, "Casa-5G") && app.rows()[0].connected,
          "live: conectada primeiro (mesmo com RSSI menor)");
    CHECK(app.rows()[0].saved && app.rows()[0].auto_connect, "live: Casa-5G marcada como salva");
    CHECK(kstd::streq(app.rows()[1].ssid, "Vizinho-WPA3") && app.rows()[1].bars == 4,
          "live: maior RSSI depois (-50 = 4 barras)");
    CHECK(kstd::streq(app.rows()[2].ssid, "GiraOS-Aberta"), "live: menor RSSI por ultimo");
    char st[128]{};
    app.status_line(st, sizeof(st));
    CHECK(kstd::contains(st, "Casa-5G"), "live: status_line com SSID ativo");
    const wifi_saved::SavedEntry* cand = app.auto_connect_candidate();
    CHECK(cand && kstd::streq(cand->ssid, "Casa-5G"), "live: candidata auto e a rede conectada");
}

// ---- P2-14: submit_hidden exige radio ligado ---------------------------
static void test_submit_hidden_requires_radio() {
    MemBackend mem;
    wifi_saved::WifiSavedStore store;
    store.bind(mem_backend(&mem));
    store.set_entropy(&test_random, nullptr);
    CHECK(store.unlock_with_password(ACCOUNT_PASSWORD, 1000), "p2-14: unlock");
    wifi_qca95xx::Qca95xxPcieDriver drv = make_driver(); // radio off
    appwifi::WifiApp app;
    app.bind(&drv, &store);
    app.open_hidden_prompt();
    app.hidden_ssid_field().set("Oculta5G");
    app.hidden_password_field().set("oculta-senha-789");
    char hs[33]{}, hp[65]{};
    size_t hplen = 0;
    CHECK(!app.submit_hidden(wifi_qca95xx::Security::WPA2_PSK, hs, sizeof(hs), hp, sizeof(hp), hplen),
          "p2-14: submit_hidden com radio off recusa");
    CHECK(app.hidden_open(), "p2-14: prompt continua aberto apos recusa");
    drv.set_radio_enabled(true);
    CHECK(app.submit_hidden(wifi_qca95xx::Security::WPA2_PSK, hs, sizeof(hs), hp, sizeof(hp), hplen) &&
          kstd::streq(hs, "Oculta5G") && hplen == 16,
          "p2-14: submit_hidden com radio on entrega");
    crypto::secure_zero(hp, sizeof(hp));
}

} // namespace wifi_bt_saved_ui_tests

int main() {
    using namespace wifi_bt_saved_ui_tests;
    test_gcm_known_vector();
    test_vault_roundtrip_and_wrong_secret();
    test_forget_zeroes_and_sweep();
    test_auto_reconnect_order();
    test_ui_model_rows_and_states();
    test_password_prompt_and_open_and_hidden();
    test_connect_tab_with_networks();
    test_menu_icon();
    test_vault_password_binding_and_driver_flow();
    test_vault_salt_never_recreated();
    test_vault_aad_covers_header();
    test_vault_legacy_migration();
    test_ui_refresh_with_live_driver();
    test_submit_hidden_requires_radio();
    printf("wifi_bt_saved_ui: PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
