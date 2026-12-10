// GiraOS Elite v4.7.1 — Suite de testes host (ASan + UBSan) da Caixa-Preta (Flight Recorder).
// Valida: captura no boot, espelhamento de diaglog, cliques/anomalias de UI, redacao de senhas,
// ScopedOp, stalls, misroute/invariantes, wraparound preservando o boot, modo panico lock-free
// e persistencia automatica com rotacao (voo-atual -> voo-anterior) em GiraOS Data + ESP.

#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

#include "../kernel/diaglog.hpp"
#include "../kernel/flight_persist.hpp"
#include "../ui/ui_trace.hpp"

namespace {

int g_pass = 0;
int g_fail = 0;

void check(bool cond, const char* name) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::fprintf(stderr, "[FAIL] %s\n", name);
    }
}

uint64_t g_fake_ms = 0;
uint64_t g_fake_us = 0;

uint64_t fake_clock_ms() { return g_fake_ms; }
uint64_t fake_clock_us() { return g_fake_us; }

std::string dump_full_str() {
    std::string out;
    flightlog::dump_full([&](const char* s, size_t n) { out.append(s, n); });
    return out;
}

std::string dump_prob_str() {
    std::string out;
    flightlog::dump_problems([&](const char* s, size_t n) { out.append(s, n); });
    return out;
}

struct MockDisks {
    std::unordered_map<std::string, std::string> data_files;
    std::unordered_map<std::string, std::string> boot_files;
    bool shared_esp = true;
    int flush_count = 0;
};

bool mock_mk(void*, const char*) { return true; }
bool mock_ex_data(void* ctx, const char* path) {
    auto* m = static_cast<MockDisks*>(ctx);
    return m->data_files.find(path) != m->data_files.end();
}
bool mock_rd_data(void* ctx, const char* path, void* out, size_t cap, size_t& out_len) {
    auto* m = static_cast<MockDisks*>(ctx);
    auto it = m->data_files.find(path);
    if (it == m->data_files.end()) return false;
    size_t n = it->second.size() < cap ? it->second.size() : cap;
    std::memcpy(out, it->second.data(), n);
    out_len = n;
    return true;
}
bool mock_wr_data(void* ctx, const char* path, const void* data, size_t len) {
    auto* m = static_cast<MockDisks*>(ctx);
    m->data_files[path] = std::string(static_cast<const char*>(data), len);
    return true;
}
bool mock_wr_boot(void* ctx, const char* path, const void* data, size_t len) {
    auto* m = static_cast<MockDisks*>(ctx);
    m->boot_files[path] = std::string(static_cast<const char*>(data), len);
    return true;
}
bool mock_is_esp(void* ctx) { return static_cast<MockDisks*>(ctx)->shared_esp; }
void mock_flush(void* ctx) { ++static_cast<MockDisks*>(ctx)->flush_count; }

void setup_clean() {
    diaglog::reset_for_tests();
    flightlog::reset_for_tests();
    g_fake_ms = 100;
    g_fake_us = 100000;
    diaglog::set_clock(fake_clock_ms);
    flightlog::set_clock_us(fake_clock_us);
    flightlog::set_machine_banner("Dell Inspiron 5558 | x86_64 | nativo");
}

void test_serial_mirror_and_classification() {
    setup_clean();
    diaglog::capture("[GiraOS Elite] Arquitetura: x86_64 (AMD64)\n");
    diaglog::capture("[GiraOS] Wi-Fi QCA9565: 0 erros no autoteste\n");
    diaglog::capture("[GiraOS] Bluetooth AR3012: firmware ausente (AVISO)\n");
    diaglog::capture("[GiraOS] GPU HD 5500: FALHA ao mapear BAR0\n");

    auto full = dump_full_str();
    auto prob = dump_prob_str();
    auto st = flightlog::snapshot_stats();

    check(full.find("[BOOT   ]") != std::string::npos, "serial mirror classifica BOOT");
    check(full.find("[WIFI   ]") != std::string::npos, "serial mirror classifica WIFI");
    check(full.find("[BT     ]") != std::string::npos, "serial mirror classifica BT");
    check(full.find("[GPU    ]") != std::string::npos, "serial mirror classifica GPU");
    check(st.error_count == 1, "apenas 1 erro real ('0 erros' nao conta como erro)");
    check(st.warn_count == 1, "1 aviso capturado");
    check(prob.find("FALHA ao mapear BAR0") != std::string::npos, "erros-anomalias contem erro GPU");
    check(prob.find("0 erros no autoteste") == std::string::npos, "erros-anomalias nao inclui linha INFO normal");
}

void test_ui_clicks_and_anomaly_detectors() {
    setup_clean();

    // 1. Clique normal
    flightlog::ClickEvent ok{};
    ok.x = 120; ok.y = 40; ok.hit_kind = uitrace::hit_name(Hit::MENUBAR_LOGO);
    ok.hit_label = "Menu GiraOS"; ok.handled = true;
    flightlog::log_click(ok);

    // 2. Clique nao tratado
    g_fake_ms = 500;
    flightlog::ClickEvent un{};
    un.x = 300; un.y = 300; un.hit_kind = "NONE"; un.handled = false;
    flightlog::log_click(un);

    // 3. Clique de frustracao (3x no mesmo ponto sem efeito em < 1500ms)
    g_fake_ms = 800;
    flightlog::log_click(un);
    g_fake_ms = 1100;
    flightlog::log_click(un);

    // 4. Clique vazando atras de modal
    g_fake_ms = 2000;
    flightlog::ClickEvent leak{};
    leak.x = 500; leak.y = 200; leak.hit_kind = uitrace::hit_name(Hit::WIN_CLOSE);
    leak.overlay = "WIFI_PAGE"; leak.modal_active = true;
    leak.hit_is_background_win = uitrace::is_background_window_hit(Hit::WIN_CLOSE);
    flightlog::log_click(leak);

    // 5. Alvo APP invalido
    flightlog::ClickEvent inv{};
    inv.x = 400; inv.y = 400; inv.hit_kind = "APP"; inv.hit_arg = (99 << 16);
    inv.invalid_target = true;
    flightlog::log_click(inv);

    auto st = flightlog::snapshot_stats();
    auto prob = dump_prob_str();
    check(st.click_count == 6, "6 cliques contabilizados");
    check(st.unhandled_clicks == 3, "3 cliques nao tratados contabilizados");
    check(st.frustration_clicks == 1, "1 clique de frustracao detectado");
    check(st.modal_leak_clicks == 1, "1 vazamento atras de modal detectado");
    check(prob.find("UI_UNHANDLED_CLICK") != std::string::npos, "anomalia UI_UNHANDLED_CLICK registrada");
    check(prob.find("UI_CLICK_FRUSTRATION") != std::string::npos, "anomalia UI_CLICK_FRUSTRATION registrada");
    check(prob.find("UI_CLICK_BEHIND_MODAL") != std::string::npos, "anomalia UI_CLICK_BEHIND_MODAL registrada");
    check(prob.find("UI_INVALID_TARGET") != std::string::npos, "anomalia UI_INVALID_TARGET registrada");
}

void test_password_redaction() {
    setup_clean();
    const char* secret = "MinhaSenhaUltraSecreta987!";
    for (size_t i = 0; secret[i]; ++i) {
        flightlog::KeyEventLog k{};
        k.key_name = "CHAR";
        k.cp = static_cast<uint32_t>(secret[i]);
        k.is_secret_field = true;
        k.screen = "LOCK_SCREEN";
        k.route = "lock_screen";
        flightlog::log_key(k);
    }
    auto full = dump_full_str();
    auto prob = dump_prob_str();
    auto st = flightlog::snapshot_stats();

    check(st.redacted_keys == std::strlen(secret), "todas as teclas de senha contabilizadas como redigidas");
    check(full.find("[REDACTED]") != std::string::npos, "marcador [REDACTED] presente no log");
    check(full.find("MinhaSenha") == std::string::npos, "nenhum trecho da senha vazou no log completo");
    check(full.find("cp=0x4D") == std::string::npos && full.find("ch='M'") == std::string::npos, "caractere 'M' da senha nao vazou");
    check(prob.find("MinhaSenha") == std::string::npos, "nenhum trecho da senha vazou em erros-anomalias");
    // Fora de campo secreto (ex.: um app de notas) o caractere tambem nao vai para o log: so o nome da tecla.
    const char* nota = "segredo";
    for (size_t i = 0; nota[i]; ++i) {
        flightlog::KeyEventLog k{};
        k.key_name = "CHAR";
        k.cp = static_cast<uint32_t>(nota[i]);
        k.route = "Notas";
        flightlog::log_key(k);
    }
    auto full2 = dump_full_str();
    check(full2.find("segredo") == std::string::npos && full2.find("ch='s'") == std::string::npos &&
          full2.find("[texto]") != std::string::npos, "texto digitado fora de campo secreto tambem nao vaza (so [texto])");
}

void test_scoped_op_stalls_focus_actions_and_macros() {
    setup_clean();
    {
        g_fake_us = 100000;
        flightlog::ScopedOp op("wifi_scan", flightlog::Cat::WIFI, "canal 1..13");
        g_fake_us = 115000; // 15 ms -> INFO
        op.set_result(5, true, "5 redes");
    }
    {
        g_fake_us = 200000;
        flightlog::ScopedOp op("fat32_sync", flightlog::Cat::FS);
        g_fake_us = 350000; // 150 ms -> WARN (lento >= 100 ms)
        op.set_result(0, true, "lento");
    }
    {
        g_fake_us = 400000;
        flightlog::ScopedOp op("bt_fw_load", flightlog::Cat::BT);
        g_fake_us = 405000;
        op.set_result(-2, false, "ENOENT");
    }

    flightlog::log_frame_stall(120, "compositor_frame", 2, 12);
    flightlog::log_frame_stall(310, "input_drain", 2, 3);
    flightlog::log_focus(0, "Arquivos", 99, "INVALID", "focus_oob", false);
    flightlog::log_action("menu", 777, "ACT_UNKNOWN", 0, false, "desviada");
    FLOG_ASSERT(1 == 2, "ponteiro nulo inesperado");
    FLOG_MISROUTE("router_dispatch", "WIN_TERMINAL", "WIN_EXPLORER", "atalho foi para janela errada");
    flightlog::log_fault("x86_64", 14, "#PF", 0xFFFFFFFF80012345ULL, 0xDEADBEEFULL, 0x2, 0, "worker_ui", false);

    auto prob = dump_prob_str();
    auto st = flightlog::snapshot_stats();
    check(st.stall_count == 2, "2 stalls contabilizados");
    check(st.fault_count == 1, "1 fault contabilizado");
    check(st.action_fail_count == 1, "1 falha de acao contabilizada");
    check(prob.find("op=fat32_sync") != std::string::npos, "ScopedOp lento aparece em problemas");
    check(prob.find("op=bt_fw_load") != std::string::npos, "ScopedOp falho aparece em problemas");
    check(prob.find("UI_STALL") != std::string::npos, "stalls aparecem em problemas");
    check(prob.find("INVARIANT_FAIL") != std::string::npos, "FLOG_ASSERT registrado");
    check(prob.find("OP_MISROUTE") != std::string::npos, "FLOG_MISROUTE registrado");
    check(prob.find("THREAD_FAULT") != std::string::npos, "THREAD_FAULT registrado");
}

void test_ring_wraparound_preserves_boot_and_problems() {
    setup_clean();
    flightlog::log(flightlog::Level::INFO, flightlog::Cat::BOOT, "BOOT_SENTINEL_PRIMEIRA_LINHA_DO_BOOT");
    flightlog::log(flightlog::Level::ERROR, flightlog::Cat::HW, "ERRO_SENTINELA_DO_BOOT");

    // Enche mais de 550 KiB de eventos INFO para forcar wraparound do anel de 512 KiB
    char big[220];
    std::memset(big, 'X', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    for (int i = 0; i < 2600; ++i) {
        flightlog::log_raw(flightlog::Level::INFO, flightlog::Cat::UI, big, sizeof(big) - 1);
    }
    flightlog::log(flightlog::Level::INFO, flightlog::Cat::UI, "TAIL_SENTINEL_ULTIMA_LINHA");

    auto full = dump_full_str();
    auto prob = dump_prob_str();
    auto st = flightlog::snapshot_stats();

    check(st.dropped_bytes > 0, "anel rotacionou apos > 512 KiB");
    check(full.find("BOOT_SENTINEL_PRIMEIRA_LINHA_DO_BOOT") != std::string::npos, "cabeca de 64 KiB do boot foi preservada");
    check(full.find("TAIL_SENTINEL_ULTIMA_LINHA") != std::string::npos, "cauda recente preservada apos wraparound");
    check(prob.find("ERRO_SENTINELA_DO_BOOT") != std::string::npos, "erro do boot preservado na caixa-preta de problemas");
}

void test_auto_persistence_rotation_debounce_and_panic() {
    setup_clean();
    MockDisks disks{};
    disks.data_files["GiraOS-Logs/voo-atual.log"] = "CONTEUDO_DO_BOOT_ANTERIOR_QUE_TRAVOU\n";

    flightlog::PersistBackend pb{};
    pb.ctx = &disks;
    pb.mkdir_data = mock_mk;
    pb.exists_data = mock_ex_data;
    pb.read_data = mock_rd_data;
    pb.write_data = mock_wr_data;
    pb.mkdir_boot = mock_mk;
    pb.write_boot = mock_wr_boot;
    pb.is_shared_esp = mock_is_esp;
    pb.flush_block = mock_flush;
    flightlog::register_persist_backend(pb);
    flightlog::set_shutdown_flush_cb([](const char* r) { (void)flightlog::flush_now(r, false); });

    flightlog::log(flightlog::Level::INFO, flightlog::Cat::BOOT, "Novo boot iniciado");
    auto r0 = flightlog::persist_boot_ready();
    check(r0.data_ok && r0.boot_ok && r0.rotated, "persist_boot_ready rotacionou voo-atual -> voo-anterior e gravou em Data + ESP");
    check(disks.data_files["GiraOS-Logs/voo-anterior.log"] == "CONTEUDO_DO_BOOT_ANTERIOR_QUE_TRAVOU\n",
          "voo-anterior.log preservou exatamente o boot anterior");
    check(disks.boot_files.count("EFI/GiraOS/logs/voo-atual.log") == 1, "espelho gravado na ESP compartilhada");
    check(disks.boot_files.count("EFI/GiraOS/logs/erros-anomalias.log") == 1, "erros-anomalias gravado na ESP compartilhada");

    // Evento INFO normal: nao grava antes de 5 s
    g_fake_ms = 2000;
    flightlog::log(flightlog::Level::INFO, flightlog::Cat::UI, "clique normal");
    auto r1 = flightlog::persist_tick(2000);
    check(!r1.attempted, "persist_tick respeita intervalo de 5 s para evento INFO");

    // Passaram 5 s -> grava automaticamente
    g_fake_ms = 6000;
    auto r2 = flightlog::persist_tick(6000);
    check(r2.attempted && r2.data_ok, "persist_tick gravou automaticamente apos 5 s");

    // Evento ERROR -> grava em 1 s (urgente)
    g_fake_ms = 6500;
    flightlog::log(flightlog::Level::ERROR, flightlog::Cat::WIFI, "FALHA_URGENTE_WIFI");
    g_fake_ms = 7500;
    auto r3 = flightlog::persist_tick(7500);
    check(r3.attempted && r3.data_ok, "persist_tick gravou em 1 s apos erro urgente");
    check(disks.data_files["GiraOS-Logs/erros-anomalias.log"].find("FALHA_URGENTE_WIFI") != std::string::npos,
          "erros-anomalias.log em disco contem FALHA_URGENTE_WIFI");

    // Shutdown flush
    flightlog::notify_shutdown("teste_shutdown");
    check(disks.data_files["GiraOS-Logs/voo-atual.log"].find("teste_shutdown") != std::string::npos,
          "notify_shutdown gravou motivo antes de desligar");

    // Panico lock-free + flush de emergencia
    diaglog::enter_panic();
    flightlog::record_panic_text("PANICO_SIMULADO_RIP_0xDEAD");
    auto rp = flightlog::persist_emergency_panic();
    check(rp.data_ok && rp.boot_ok, "persist_emergency_panic gravou sem deadlock");
    check(disks.data_files["GiraOS-Logs/voo-atual.log"].find("PANICO_SIMULADO_RIP_0xDEAD") != std::string::npos,
          "texto do panico salvo em voo-atual.log");
    check(disks.data_files["GiraOS-Logs/erros-anomalias.log"].find("PANICO_SIMULADO_RIP_0xDEAD") != std::string::npos,
          "texto do panico salvo em erros-anomalias.log");
}

} // namespace

int main() {
    test_serial_mirror_and_classification();
    test_ui_clicks_and_anomaly_detectors();
    test_password_redaction();
    test_scoped_op_stalls_focus_actions_and_macros();
    test_ring_wraparound_preserves_boot_and_problems();
    test_auto_persistence_rotation_debounce_and_panic();

    std::printf("flight_log_test: %d PASS, %d FAIL\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
