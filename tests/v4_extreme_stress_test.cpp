// GiraOS Elite v4.0 — Suite de Stress & Fuzzing Extremo (ASan + UBSan)
// Testa condicoes de contorno, overflows, wrap-around, queda de energia apos compactacao WAL,
// falhas de sensor termico, saturacao de buffers e exclusividade mutua de UI/UX.

#include <cstdio>
#include <cstring>
#include <cstdint>

#include "../include/versao.hpp"
#include "../ui/shell_v4.hpp"
#include "../kernel/crypto/sha2.hpp"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; std::fprintf(stderr, "[FAIL] %s (linha %d)\n", msg, __LINE__); } \
} while (0)

// [WIFI-BT 2026-12-08] C1 P1-6: init_with_firmware (sem verificacao) foi removido; so o caminho verificado.
static void bt_sha256_fn(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}

namespace sim_ext {
    uint64_t msr_ctl = 1ULL;
    bool ac_ok = true;
    int cpu_c = 45;
    uint16_t bq[256]{};
    uint16_t sbs[256]{};
    constexpr uint16_t BASE = 0xF040u;
    uint8_t sts = 0, cmd = 0, slva = 0, d0 = 0, d1 = 0;

    bool rd_msr(uint32_t m, uint64_t& v) { if (m == intelpm::MSR_POWER_CTL) { v = msr_ctl; return true; } return false; }
    bool wr_msr(uint32_t m, uint64_t v) { if (m == intelpm::MSR_POWER_CTL) { msr_ctl = v; return true; } return false; }
    uint32_t pci_r(uint8_t b, uint8_t d, uint8_t f, uint16_t o) {
        if (b == 0 && d == 0x1F && f == 3) {
            if (o == 0x00) return 0x9CA28086u;
            if (o == 0x20) return BASE | 1u;
            if (o == 0x40) return 1u;
        }
        return 0xFFFFFFFFu;
    }
    uint8_t inb(uint16_t p) {
        if (p == BASE + 0) return sts;
        if (p == BASE + 5) return d0;
        if (p == BASE + 6) return d1;
        return 0;
    }
    void outb(uint16_t p, uint8_t v) {
        if (p == BASE + 0) { sts &= static_cast<uint8_t>(~v); return; }
        if (p == BASE + 3) { cmd = v; return; }
        if (p == BASE + 4) { slva = v; return; }
        if (p == BASE + 5) { d0 = v; return; }
        if (p == BASE + 6) { d1 = v; return; }
        if (p == BASE + 2 && (v & 0x40u)) {
            uint16_t* tbl = ((slva >> 1) == 0x09) ? bq : (((slva >> 1) == 0x0B) ? sbs : nullptr);
            if (!tbl) { sts = 0x04u; return; }
            if (slva & 1u) { d0 = static_cast<uint8_t>(tbl[cmd] & 0xFFu); d1 = static_cast<uint8_t>(tbl[cmd] >> 8); }
            else { tbl[cmd] = static_cast<uint16_t>(d0 | (static_cast<uint16_t>(d1) << 8)); }
            sts = 0x02u;
        }
    }
    bool ac_fn() { return ac_ok; }
    int  cpu_fn() { return cpu_c; }
} // namespace sim_ext

static void test_wal_compaction_400_writes() {
    persist::SilentPersistStore st;
    st.mount_rw(500u);
    // Grava 50 chaves fixas e depois reescreve 360 vezes (> MAX_WAL_RECS=256) para forcar compact_wal()
    char key[32], val[32];
    for (int i = 0; i < 50; ++i) {
        std::snprintf(key, sizeof(key), "k_%02d", i);
        std::snprintf(val, sizeof(val), "v_init_%02d", i);
        CHECK(st.put_string_silent(key, val, static_cast<uint32_t>(i * 10)), "WAL: insert inicial");
    }
    for (int r = 0; r < 360; ++r) {
        std::snprintf(val, sizeof(val), "v_upd_%03d", r);
        CHECK(st.put_string_silent("hot_key", val, static_cast<uint32_t>(1000 + r * 10)), "WAL: stress 360 writes");
    }
    // Simula queda de energia apos 410 gravacoes (multiplas compactacoes)
    st.inject_torn_wal_record_for_test("torn_after_compact");
    const uint32_t replayed = st.recover_from_journal();
    CHECK(replayed >= 51u, "WAL: todas as 51 chaves vivas sobreviveram apos compactacao e queda de energia");
    char out[64]{};
    CHECK(st.get_string("k_00", out, sizeof(out)) && std::strcmp(out, "v_init_00") == 0,
          "WAL: chave antiga k_00 preservada apos compactacao");
    CHECK(st.get_string("hot_key", out, sizeof(out)) && std::strcmp(out, "v_upd_359") == 0,
          "WAL: ultima atualizacao de hot_key preservada");
}

static void test_dell_charge_extreme_faults() {
    using namespace dell_power;
    sim_ext::bq[CHG_REG_MFG_ID] = 0x0040u;
    sim_ext::bq[CHG_REG_DEV_ID] = 0x000Bu;
    sim_ext::bq[CHG_REG_OPTION] = 0x0001u;
    sim_ext::sbs[SBS_VOLTAGE] = 14800u;
    sim_ext::sbs[SBS_CURRENT] = 500u;
    sim_ext::sbs[SBS_REL_SOC] = 20u;
    sim_ext::sbs[SBS_FULL_CAPACITY] = 2700u;
    sim_ext::sbs[SBS_CHARGING_VOLTAGE] = 16800u;

    SafeChargeController ctrl;
    ecchg::Ops sops{sim_ext::inb, sim_ext::outb, sim_ext::pci_r, nullptr};
    acpiec::Ports ecp{0, 0};
    intelpm::Ops mops{sim_ext::rd_msr, sim_ext::wr_msr, nullptr};
    ctrl.set_backends(sops, ecp, mops, sim_ext::ac_fn, sim_ext::cpu_fn);

    SafeChargeConfig cfg{};
    CHECK(ctrl.init(cfg), "Dell Extreme: init ok");

    // 1) Termistor desconectado (0 dK = -273.1 C) -> DEVE recusar iniciar!
    sim_ext::sbs[SBS_TEMPERATURE] = 0u;
    CHECK(!ctrl.start(100u), "Dell Extreme: recusa start com termistor desconectado (0 dK)");

    // 2) Subtensao critica (4000 mV) -> DEVE recusar iniciar!
    sim_ext::sbs[SBS_TEMPERATURE] = 3000u; // 26.9 C
    sim_ext::sbs[SBS_VOLTAGE] = 4000u;
    CHECK(!ctrl.start(200u), "Dell Extreme: recusa start com subtensao critica 4000 mV");

    // 3) Inicia normal e injeta queda brusca de tensao (|dV| = 1000 mV > 600 mV) -> corte imediato!
    sim_ext::sbs[SBS_VOLTAGE] = 14800u;
    CHECK(ctrl.start(300u), "Dell Extreme: start normal 14.8V");
    sim_ext::sbs[SBS_VOLTAGE] = 13800u;
    CHECK(!ctrl.tick(2000u) && ctrl.stage() == ChargeStage::FAULT_CUTOFF, "Dell Extreme: corte por |dV| > 600 mV");

    // 4) Subtemperatura durante carga (-1.0 C = 2721 dK) -> corte imediato!
    sim_ext::sbs[SBS_VOLTAGE] = 14800u;
    sim_ext::sbs[SBS_TEMPERATURE] = 3000u;
    CHECK(ctrl.start(3000u), "Dell Extreme: reinicia normal");
    sim_ext::sbs[SBS_TEMPERATURE] = 2721u; // -1.0 C
    CHECK(!ctrl.tick(4500u) && ctrl.stage() == ChargeStage::FAULT_CUTOFF, "Dell Extreme: corte por subtemperatura (< 0 C)");

    // 5) CPU >= 85 C -> corte imediato!
    sim_ext::sbs[SBS_TEMPERATURE] = 3000u;
    sim_ext::cpu_c = 50;
    CHECK(ctrl.start(5000u), "Dell Extreme: reinicia normal 2");
    sim_ext::cpu_c = 88;
    CHECK(!ctrl.tick(6500u) && ctrl.stage() == ChargeStage::FAULT_CUTOFF, "Dell Extreme: corte por CPU >= 85 C");
}

static uint32_t g_gpu_regs[1024]{};
static uint32_t gpu_rd(void*, uint32_t r) { return g_gpu_regs[(r >> 2) & 1023u]; }
static void     gpu_wr(void*, uint32_t r, uint32_t v) { g_gpu_regs[(r >> 2) & 1023u] = v; }

static void test_gpu_overflow_and_installer_edges() {
    // 1) GPU BLT integer overflow 32-bit (sob ASan, qualquer escrita fora do buffer aborta)
    static uint32_t fb[64 * 32]{};
    intel_gpu::BroadwellGpu gpu;
    intel_gpu::MmioOps m{nullptr, gpu_rd, gpu_wr};
    CHECK(gpu.init(0x8086u, 0x1616u, m, fb, 0xE0000000u, sizeof(fb)), "GPU Extreme: init");
    CHECK(gpu.set_mode(64, 32, 60, intel_gpu::OutputConnector::HDMI_EXTERNAL), "GPU Extreme: HDMI mode");
    CHECK(gpu.mode_verified(), "GPU Extreme: modeset verificado por leitura");
    CHECK(!gpu.set_mode(1920, 1080, 60, intel_gpu::OutputConnector::EDP_INTERNAL),
          "GPU Extreme: modo maior que o buffer recusado (R-3)");
    CHECK(!gpu.mode_verified(),
          "P2-2: modo recusado por R-3 zera mode_verified_ (nao fica 'verificado' de um modo antigo)");
    gpu.blt_fill(10, 5, 0xFFFFFFFFu, 0xFFFFFFFFu, 0x00ABCDEFu);
    gpu.blt_copy(10, 5, 20, 10, 0xFFFFFFFFu, 0xFFFFFFFFu);
    gpu.blt_fill(64, 32, 10, 10, 0x00111111u); // fora da tela -> no-op seguro
    CHECK(fb[5 * 64 + 10] == 0x00ABCDEFu, "GPU Extreme: BLT overflow clamp seguro sem corrupcao de memoria");

    // 2) Installer64 edges: 0 bytes, 80 GiB auto-escala (< 2 GiB), 200 GiB recusa limpa (valid=false), overflow LBA48
    CHECK(!installer64::plan_chunks(0ULL).valid, "Installer64 Extreme: recusa imagem 0 bytes");
    auto m80 = installer64::plan_chunks(80ULL * 1024ULL * 1024ULL * 1024ULL);
    CHECK(m80.valid && m80.chunk_count <= installer64::MAX_CHUNKS && m80.chunk_limit_bytes < (2ULL << 30),
          "Installer64 Extreme: imagem 80 GiB auto-escalada em chunks < 2 GiB");
    auto m200 = installer64::plan_chunks(200ULL * 1024ULL * 1024ULL * 1024ULL);
    CHECK(!m200.valid, "Installer64 Extreme: imagem > capacidade maxima sinaliza valid=false (sem truncamento silencioso)");

    auto dummy_wr = [](void*, uint64_t, uint32_t, const uint8_t*) { return true; };
    auto dummy_rd = [](void*, uint64_t, uint8_t* b, size_t n) { std::memset(b, 0, n); return n; };
    installer64::BlockDevice64 dev{nullptr, 100000ULL, 512u, dummy_wr, nullptr, nullptr};
    auto r_ovf = installer64::StreamInstaller64::stream_image(dev, 0xFFFFFFFFFFFFFF00ULL, 1000ULL, 4096ULL, dummy_rd, nullptr);
    CHECK(!r_ovf.ok, "Installer64 Extreme: bloqueia overflow uint64_t em partition_start_lba");
}

static void test_ui_coordinator_and_shell_v4() {
    auto& bar = ui_v4::system_bar();
    bar.close_all();
    bar.open_wifi();
    CHECK(bar.wifi.is_open() && !bar.bluetooth.is_open(), "UI Extreme: abrir Wi-Fi mantem Bluetooth fechado");
    bar.open_bluetooth();
    CHECK(!bar.wifi.is_open() && bar.bluetooth.is_open(), "UI Extreme: abrir Bluetooth fecha Wi-Fi (exclusividade mutua)");
    bar.close_all();
    CHECK(!bar.any_open(), "UI Extreme: close_all fecha todos os flyouts");
    CHECK(ui_v4::WifiFlyout::signal_bars(-45) == 4u && ui_v4::WifiFlyout::signal_bars(-95) == 0u,
          "UI Extreme: signal_bars 0..4 ok");

    char buf[256]{};
    shell_v4::status_summary(buf, sizeof(buf));
    CHECK(std::strstr(buf, "GiraOS v" GIRAOS_VERSAO ":") != nullptr && std::strstr(buf, "Persist=RW") != nullptr,
          "Shell v4: integracao completa de subsistemas operacional");
}


static bool g_hp_sense_plugged = false;
static uint32_t mock_hda_verb(void*, uint8_t, uint8_t nid, uint32_t verb) {
    if (nid == inspiron_audio::NID_PIN_HP && verb == inspiron_audio::VERB_GET_PIN_SENSE) {
        return g_hp_sense_plugged ? 0x80000000u : 0x00000000u;
    }
    return 0u;
}

static void test_inspiron5558_extra_drivers_and_highend_ux() {
    // 1) Audio HDA Realtek ALC3234 + jack-sense P2
    inspiron_audio::RealtekAlc3234Driver audio;
    inspiron_audio::HdaOps hops{nullptr, mock_hda_verb};
    CHECK(audio.init(0x8086u, 0x9CA0u, hops), "Audio ALC3234: init Intel Broadwell PCH HDA");
    CHECK(audio.route() == inspiron_audio::OutputRoute::INTERNAL_SPEAKERS, "Audio ALC3234: rota inicial alto-falantes");
    g_hp_sense_plugged = true;
    CHECK(audio.poll_headphone_jack() && audio.route() == inspiron_audio::OutputRoute::HEADPHONES_JACK,
          "Audio ALC3234: jack-sense P2 comutou automaticamente para fone");
    audio.step_volume(+15);
    CHECK(audio.volume() == 80u, "Audio ALC3234: volume 80%");
    audio.toggle_mute();
    CHECK(audio.muted(), "Audio ALC3234: mute ativo");

    // 2) Precision Touchpad + Gestos Multi-Touch + Palm Rejection
    inspiron_touchpad::PrecisionTouchpad tp;
    tp.notify_key_pressed(1000u);
    auto ev_palm = tp.process(inspiron_touchpad::TouchFrame{1, 15, 10, 0, false, 1150u});
    CHECK(ev_palm.palm_rejected && tp.palm_rejections() == 1u, "Touchpad: Palm Rejection bloqueou toque durante digitacao");
    auto ev_3up = tp.process(inspiron_touchpad::TouchFrame{3, 0, -40, 0, false, 1500u});
    CHECK(ev_3up.type == inspiron_touchpad::GestureType::THREE_FINGER_OVERVIEW, "Touchpad: gesto 3 dedos cima -> Mission Control");
    auto ev_pinch = tp.process(inspiron_touchpad::TouchFrame{2, 0, 0, 25, false, 1600u});
    CHECK(ev_pinch.type == inspiron_touchpad::GestureType::PINCH_ZOOM && ev_pinch.zoom_delta == 25, "Touchpad: pinca de zoom");

    // 3) Brilho PWM Intel Broadwell + Teclas Fn + Curva Termica de Ventoinha
    gpu_wr(nullptr, inspiron_panel::REG_BLC_PWM_PCH_CTL1, inspiron_panel::BLC_PWM_ENABLE_BIT);
    gpu_wr(nullptr, inspiron_panel::REG_BLC_PWM_PCH_CTL2, (0x0400u << 16) | 0x0200u);
    inspiron_panel::BroadwellBacklightAndThermal pnl;
    inspiron_panel::PwmOps pops{nullptr, gpu_rd, gpu_wr};
    CHECK(pnl.init(0x8086u, 0x1616u, pops), "Backlight PWM: init Intel Broadwell eDP");
    CHECK(pnl.set_brightness_pct(0u) && pnl.brightness_pct() == 5u, "Backlight PWM: piso de 5% impede tela totalmente apagada");
    bool airplane_test = false;
    CHECK(pnl.handle_fn_key(inspiron_panel::DellFnKey::BRIGHT_UP, &audio, &airplane_test) && pnl.brightness_pct() == 15u,
          "Hotkeys Dell: Fn+F12 aumentou brilho");
    CHECK(pnl.handle_fn_key(inspiron_panel::DellFnKey::AIRPLANE_TOGGLE, &audio, &airplane_test) && airplane_test,
          "Hotkeys Dell: Fn+PrtSc alternou modo aviao");
    CHECK(pnl.compute_fan_rpm(42, inspiron_panel::FanProfile::QUIET) == 0u &&
          pnl.compute_fan_rpm(82, inspiron_panel::FanProfile::QUIET) == 4800u,
          "Ventoinha Dell: silenciosa em 42 C e protecao maxima 4800 RPM em 82 C");

    // 4) Leitor SD Realtek RTS5129 + Webcam UVC (YUY2 -> XRGB8888)
    inspiron_peripherals::RealtekSdReader sd;
    CHECK(sd.init(0x0BDAu, 0x0129u) && sd.insert_card(64ULL << 30, "SDXC_64G") && sd.card().sdxc,
          "SD RTS5129: cartao SDXC 64 GiB detectado e montado");
    inspiron_peripherals::UvcWebcamDriver cam;
    CHECK(cam.init(0x0C45u, 0x670Cu, 1280u, 720u), "Webcam UVC: Sonix/Dell 720p inicializada");
    const uint8_t yuy2_white[4] = {235, 128, 235, 128}; // 2 pixels brancos em YUY2
    uint32_t xrgb[2]{};
    CHECK(inspiron_peripherals::UvcWebcamDriver::yuy2_to_xrgb8888(yuy2_white, sizeof(yuy2_white), xrgb, 2u) &&
          ((xrgb[0] >> 16) & 0xFFu) >= 245u && ((xrgb[1] >> 8) & 0xFFu) >= 245u,
          "Webcam UVC: conversao YUY2 -> XRGB8888 precisa");

    // 5) Central de Controle High-End + Spotlight + Snap Layouts
    persist::SilentPersistStore st;
    st.mount_rw(1000u);
    wifi_ath9k::Ath9kPcieDriver wifi;
    // [WIFI-BT 2026-12-08] MAC unicast administrado localmente: {1,2,3,4,5,6} tem o bit
    // multicast ligado (0x01) e o init do driver recusa MAC multicast (C1 P1-8).
    const uint8_t wmac[6] = {0x02,2,3,4,5,6};
    wifi_ath9k::MmioOps wmmio{nullptr, gpu_rd, gpu_wr};
    wifi.init(0x168Cu, 0x0036u, wmmio, wmac);
    wifi.set_radio_enabled(true);
    bt_stack::Ar3012BluetoothStack bt;
    const uint8_t fw[16] = {1};
    uint8_t fw_sha[32];
    bt_sha256_fn(fw, sizeof(fw), fw_sha);
    bt.init_with_firmware_verified_blob(0x0CF3u, 0xE005u, fw, sizeof(fw), fw_sha, bt_sha256_fn);

    high_end_ux::ControlCenter cc;
    cc.bind(&ui_v4::system_bar(), &wifi, &bt, &audio, &pnl, &st);
    cc.set_airplane_mode(true, 100u);
    CHECK(!wifi.radio_enabled() && !bt.powered(), "ControlCenter: Modo Aviao desligou Wi-Fi e Bluetooth");
    cc.set_airplane_mode(false, 200u);
    CHECK(wifi.radio_enabled() && bt.powered(), "ControlCenter: desativar Modo Aviao restaurou Wi-Fi e Bluetooth");
    CHECK(cc.set_brightness(80u, 300u) && pnl.brightness_pct() == 80u, "ControlCenter: slider de brilho persistido");
    CHECK(cc.set_volume(55u, 400u) && audio.volume() == 55u, "ControlCenter: slider de volume persistido");

    high_end_ux::GlobalSearch sp;
    sp.index_item(high_end_ux::SearchKind::APP, "Gerenciador de Arquivos", "app:files");
    sp.index_item(high_end_ux::SearchKind::SETTING, "Carga Segura Dell 5558", "cfg:charge");
    const high_end_ux::SearchItem* hits[4]{};
    CHECK(sp.query("carga", hits, 4u) == 1u && std::strcmp(hits[0]->target, "cfg:charge") == 0,
          "Spotlight: busca global case-insensitive instantanea");

    auto left = high_end_ux::SnapLayoutEngine::compute_zone(high_end_ux::SnapZone::LEFT_HALF, 0, 32, 1366, 736);
    auto right = high_end_ux::SnapLayoutEngine::compute_zone(high_end_ux::SnapZone::RIGHT_HALF, 0, 32, 1366, 736);
    CHECK(left.x == 8 && right.x > left.x + left.w && left.w == right.w, "SnapLayout: encaixe magnetico simetrico com GAP=8px");
    auto mid = high_end_ux::SnapLayoutEngine::lerp_rect(left, right, 500);
    CHECK(mid.x > left.x && mid.x < right.x, "SnapLayout: interpolacao ease-out cubic 60 FPS");
}

int main() {
    test_wal_compaction_400_writes();
    test_dell_charge_extreme_faults();
    test_gpu_overflow_and_installer_edges();
    test_ui_coordinator_and_shell_v4();
    test_inspiron5558_extra_drivers_and_highend_ux();
    std::printf("[GiraOS v4.0 EXTREME Stress Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
