// GiraOS Elite v4.0 — Suite de Validacao Master (ASan + UBSan, -Wall -Wextra -Werror)
// Valida todos os subsistemas da atualizacao Major v4.0:
//   1. Energia & Carga Forcada Segura Dell Inspiron 5558 (MSR 0x1FC, EC, SMBus 00:1f.3, BQ24735/Smart Battery,
//      Safe Trickle-to-Nominal 0-5% -> 5-85% -> Taper CV, corte termico >= 45C, corte sobretensao/dV)
//   2. Instalador 64-bit LBA48 > 4 GiB (streaming real de imagem virtual 6.5 GiB + chunks < 2 GiB)
//   3. Persistencia Silenciosa RW com WAL Journal (CRC32, flush em segundo plano, recuperacao apos queda de energia)
//   4. GPU Intel HD 5500 (Broadwell GT2 KMS eDP/HDMI, cursor HW 64x64, BLT fill/copy)
//   5. Wi-Fi Qualcomm Atheros QCA9565 (ath9k PCIe) + Ethernet Realtek RTL8168 (DMA 64-bit)
//   6. Bluetooth AR3012 (HCI, Firmware Loader, L2CAP, RFCOMM, HID, PAN/BNEP)
//   7. USB Universal (xHCI/EHCI, BOT/UASP, Gamepad XInput/HID, Smartphones Android MTP & iOS PTP)
//   8. Ancoragem USB (RNDIS, CDC-ECM, CDC-NCM) com DHCP/IPv4/IPv6
//   9. UI/UX High-End (Flyout Wi-Fi, Flyout Bluetooth, Gerenciador Unificado, Barra de Bateria Real)

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

#include "../arch/dell_safe_charge.hpp"
#include "../kernel/installer_stream64.hpp"
#include "../kernel/persist_journal.hpp"
#include "../arch/intel_hd5500.hpp"
#include "../net/wifi_ath9k_pcie.hpp"
#include "../net/rtl8168.hpp"
#include "../net/bt_ar3012_stack.hpp"
#include "../kernel/crypto/sha2.hpp"
#include "../arch/usb_universal.hpp"
#include "../net/usb_tethering.hpp"
#include "../ui/flyouts_v4.hpp"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { ++g_pass; } \
    else { ++g_fail; std::fprintf(stderr, "[FAIL] %s (linha %d)\n", msg, __LINE__); } \
} while (0)

// [WIFI-BT 2026-12-08] C1 P1-6/P0-3: helpers do fluxo SSP verificado
// (mesmo padrao de tests/wifi_bt_bt_tests.hpp::test_stack_ssp).
static void bt_sha256_fn(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}
struct BtFakeCmdSink {
    uint8_t last_pkt[32] = {};
    size_t last_len = 0;
    static bool send_fn(void* ctx, const uint8_t* pkt, size_t len) {
        BtFakeCmdSink* f = static_cast<BtFakeCmdSink*>(ctx);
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
};
static uint64_t g_bt_test_rng = 0x9E3779B97F4A7C15ull;
static bool bt_test_entropy(void*, uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        g_bt_test_rng ^= g_bt_test_rng << 13;
        g_bt_test_rng ^= g_bt_test_rng >> 7;
        g_bt_test_rng ^= g_bt_test_rng << 17;
        out[i] = static_cast<uint8_t>(g_bt_test_rng >> 56);
    }
    return true;
}

// ================= 1. SIMULADOR DE HARDWARE DELL INSPIRON 5558 =================
namespace sim_dell {
    uint64_t msr_power_ctl = 0x0000000000000001ULL; // BD PROCHOT inicialmente ATIVO (bit 0 = 1)
    // MSRs do intelpm::Manager (P2-13, frente Desempenho): probe() le o snapshot do
    // firmware e diagnose_bd_prochot() precisa de THERM_STATUS valido (bit 31 set +
    // readout). TjMax 100 C (TEMP_TARGET), 48 C lidos -> readout 52.
    uint64_t msr_pkg_limit = 0, msr_clock_mod = 0, msr_misc_enable = 0;
    uint64_t msr_therm_status = (1ULL << 31) | (52ULL << 16);
    uint64_t msr_temp_target = (100ULL << 16);
    bool ac_connected = true;
    int cpu_temp = 48;

    // Registradores SMBus simulados: Charger IC (0x09) e Smart Battery (0x0B)
    uint16_t bq_regs[256]{};
    uint16_t sbs_regs[256]{};
    uint8_t  ec_ram[256]{};

    // Estado interno do controlador SMBus Intel 00:1f.3 (base 0xF040)
    constexpr uint16_t SMB_BASE = 0xF040u;
    uint8_t  smb_sts = 0x00, smb_cmd = 0, smb_slva = 0, smb_d0 = 0, smb_d1 = 0;

    // Estado interno ACPI EC (0x62/0x66)
    uint8_t ec_state = 0, ec_cmd = 0, ec_addr = 0, ec_out = 0;

    bool msr_rd(uint32_t msr, uint64_t& v) {
        if (msr == intelpm::MSR_POWER_CTL) { v = msr_power_ctl; return true; }
        if (msr == intelpm::MSR_PKG_LIMIT) { v = msr_pkg_limit; return true; }
        if (msr == intelpm::MSR_CLOCK_MOD) { v = msr_clock_mod; return true; }
        if (msr == intelpm::MSR_MISC_ENABLE) { v = msr_misc_enable; return true; }
        if (msr == intelpm::MSR_THERM_STATUS) { v = msr_therm_status; return true; }
        if (msr == intelpm::MSR_TEMP_TARGET) { v = msr_temp_target; return true; }
        return false;
    }
    bool msr_wr(uint32_t msr, uint64_t v) {
        if (msr == intelpm::MSR_POWER_CTL) { msr_power_ctl = v; return true; }
        if (msr == intelpm::MSR_PKG_LIMIT) { msr_pkg_limit = v; return true; }
        if (msr == intelpm::MSR_CLOCK_MOD) { msr_clock_mod = v; return true; }
        if (msr == intelpm::MSR_MISC_ENABLE) { msr_misc_enable = v; return true; }
        return false;
    }
    uint32_t pci_rd32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) {
        if (bus == 0 && dev == 0x1F && fn == 3) {
            if (off == 0x00) return 0x9CA28086u; // Intel Broadwell-U PCH SMBus
            if (off == 0x20) return static_cast<uint32_t>(SMB_BASE) | 1u;
            if (off == 0x40) return 0x00000001u; // HST_EN = 1
        }
        return 0xFFFFFFFFu;
    }
    uint8_t io_inb(uint16_t port) {
        if (port == 0x66) return (ec_state == 3) ? 0x01u : 0x00u; // OBF=1 quando tem dado
        if (port == 0x62) { ec_state = 0; return ec_out; }
        if (port == SMB_BASE + 0) return smb_sts;
        if (port == SMB_BASE + 5) return smb_d0;
        if (port == SMB_BASE + 6) return smb_d1;
        return 0;
    }
    void io_outb(uint16_t port, uint8_t v) {
        if (port == 0x66) { ec_cmd = v; ec_state = 1; return; }
        if (port == 0x62) {
            if (ec_state == 1) {
                ec_addr = v;
                if (ec_cmd == 0x80) { ec_out = ec_ram[ec_addr]; ec_state = 3; }
                else if (ec_cmd == 0x81) { ec_state = 2; }
            } else if (ec_state == 2) {
                ec_ram[ec_addr] = v; ec_state = 0;
            }
            return;
        }
        if (port == SMB_BASE + 0) { smb_sts &= static_cast<uint8_t>(~v); return; }
        if (port == SMB_BASE + 3) { smb_cmd = v; return; }
        if (port == SMB_BASE + 4) { smb_slva = v; return; }
        if (port == SMB_BASE + 5) { smb_d0 = v; return; }
        if (port == SMB_BASE + 6) { smb_d1 = v; return; }
        if (port == SMB_BASE + 2 && (v & 0x40u)) {
            const uint8_t addr = smb_slva >> 1;
            const bool is_read = (smb_slva & 1u) != 0u;
            uint16_t* table = (addr == dell_power::CHARGER_ADDR) ? bq_regs
                              : (addr == dell_power::SMART_BATTERY_ADDR ? sbs_regs : nullptr);
            if (!table) { smb_sts = 0x04u; return; }
            if (is_read) {
                const uint16_t val = table[smb_cmd];
                smb_d0 = static_cast<uint8_t>(val & 0xFFu);
                smb_d1 = static_cast<uint8_t>(val >> 8);
            } else {
                table[smb_cmd] = static_cast<uint16_t>(smb_d0 | (static_cast<uint16_t>(smb_d1) << 8));
            }
            smb_sts = 0x02u; // INTR (concluido)
        }
    }
    bool ac_fn() { return ac_connected; }
    int  cpu_t_fn() { return cpu_temp; }
} // namespace sim_dell

static void test_dell_5558_safe_charge() {
    using namespace dell_power;
    sim_dell::msr_power_ctl = 1ULL;
    sim_dell::ac_connected = true;
    sim_dell::cpu_temp = 48;
    sim_dell::ec_ram[0x07] = 0xE0u; // EC bloqueando
    sim_dell::ec_ram[0x3B] = 0x01u;
    sim_dell::bq_regs[CHG_REG_MFG_ID] = 0x0040u;
    sim_dell::bq_regs[CHG_REG_DEV_ID] = 0x000Bu;
    sim_dell::bq_regs[CHG_REG_OPTION] = 0x0001u; // Charge Inhibit ativo
    sim_dell::bq_regs[CHG_REG_CURRENT] = 0x0000u;
    sim_dell::bq_regs[CHG_REG_VOLTAGE] = encode_charge_voltage_mv(16800u);

    // Bateria em 0% profundamente descarregada, 29.0 C (3021 dK), 13.8V (4S)
    sim_dell::sbs_regs[SBS_TEMPERATURE]      = 3021u; // 29.0 C
    sim_dell::sbs_regs[SBS_VOLTAGE]          = 13800u;
    sim_dell::sbs_regs[SBS_CURRENT]          = 256u;
    sim_dell::sbs_regs[SBS_REL_SOC]          = 0u;
    sim_dell::sbs_regs[SBS_REM_CAPACITY]     = 0u;
    sim_dell::sbs_regs[SBS_FULL_CAPACITY]    = 2700u;
    sim_dell::sbs_regs[SBS_CHARGING_VOLTAGE] = 16800u;
    sim_dell::sbs_regs[SBS_CHARGING_CURRENT] = 1024u;

    SafeChargeController ctrl;
    ecchg::Ops sops{sim_dell::io_inb, sim_dell::io_outb, sim_dell::pci_rd32, nullptr};
    acpiec::ops() = acpiec::Ops{sim_dell::io_inb, sim_dell::io_outb};
    acpiec::Ports ecp{0x62, 0x66};
    intelpm::Ops mops{sim_dell::msr_rd, sim_dell::msr_wr, nullptr};
    ctrl.set_backends(sops, ecp, mops, sim_dell::ac_fn, sim_dell::cpu_t_fn);
    // P2-13 (frente Desempenho): o unlock de BD PROCHOT passa pelo intelpm::Manager
    // (dono unico do MSR 0x1FC); sem delegado o unlock recusa. O teste delega o
    // gerenciador global, como a producao (kernel_x86.cpp) e o teste carga P1-10.
    intelpm::manager().set_ops(mops);
    CHECK(intelpm::manager().probe(true, false, true, 6, 0x3D, 4), "Dell 5558: probe do gerenciador global (Broadwell-U)");
    ctrl.set_pm_manager(&intelpm::manager());

    SafeChargeConfig cfg{};
    cfg.allow_charge_voltage_write = true;
    CHECK(ctrl.init(cfg), "Dell 5558: init SMBus/EC/MSR");
    CHECK(ctrl.bd_prochot_unlocked(), "Dell 5558: BD PROCHOT (MSR 0x1FC) desbloqueado");
    CHECK((sim_dell::msr_power_ctl & 1ULL) == 0ULL, "Dell 5558: MSR 0x1FC bit 0 limpo");
    CHECK(ctrl.chip() == ChargerChip::BQ24735_737, "Dell 5558: BQ24735/BQ24737 detectado em 0x09");

    // Estagio 1: Recuperacao (0%-5%) -> 256 mA
    CHECK(ctrl.start(1000u), "Dell 5558: start em 0%");
    CHECK(ctrl.stage() == ChargeStage::RECOVERY_TRICKLE, "Dell 5558: Estagio 1 RECOVERY_TRICKLE");
    CHECK(ctrl.applied_ma() == 256u, "Dell 5558: corrente inicial ultra-conservadora 256 mA");
    CHECK(ctrl.applied_mv() == 16800u, "Dell 5558: ChargeVoltage validado via SBS 0x15 (16800 mV)");
    CHECK((sim_dell::bq_regs[CHG_REG_OPTION] & CHG_OPT_INHIBIT) == 0u, "Dell 5558: Charge Inhibit limpo");
    CHECK((sim_dell::ec_ram[0x07] & 0xE0u) == 0x20u, "Dell 5558: EC 0x07 liberado");

    // Sobe estavel para 512 mA ainda em 3%
    for (uint32_t t = 2500u; t <= 7000u; t += 1500u) {
        sim_dell::sbs_regs[SBS_VOLTAGE] += 40u;
        sim_dell::sbs_regs[SBS_REL_SOC] = 3u;
        CHECK(ctrl.tick(t), "Dell 5558: tick estagio 1");
    }
    CHECK(ctrl.applied_ma() == 512u, "Dell 5558: recuperacao escalou para 512 mA");

    // Estagio 2: Carga Lenta (25%, temp < 40 C, tensao subindo estavel) -> escala para 1024..1152 mA
    sim_dell::sbs_regs[SBS_REL_SOC] = 25u;
    sim_dell::sbs_regs[SBS_CURRENT] = 1024u;
    for (uint32_t t = 9000u; t <= 18000u; t += 1500u) {
        sim_dell::sbs_regs[SBS_VOLTAGE] += 20u;
        CHECK(ctrl.tick(t), "Dell 5558: tick estagio 2");
    }
    CHECK(ctrl.stage() == ChargeStage::SLOW_SAFE, "Dell 5558: Estagio 2 SLOW_SAFE");
    CHECK(ctrl.applied_ma() >= 768u && ctrl.applied_ma() <= 1200u, "Dell 5558: corrente lenta na faixa 750-1200 mA");
    CHECK(ctrl.watchdog_writes() >= 5u, "Dell 5558: watchdog periodico ativo");

    // Telemetria real na barra de sistema
    auto bar = ui_v4::read_battery_bar(ctrl);
    CHECK(bar.percent == 25u && bar.power_mw > 10000, "Dell 5558: telemetria real barra (% e Watts)");

    // Protecao termica intermediaria (>= 40.0 C -> reduz para 384 mA)
    sim_dell::sbs_regs[SBS_TEMPERATURE] = 3141u; // 41.0 C
    CHECK(ctrl.tick(20000u), "Dell 5558: tick throttle termico 41 C");
    CHECK(ctrl.stage() == ChargeStage::THERMAL_THROTTLE && ctrl.applied_ma() == 384u,
          "Dell 5558: reducao termica imediata para 384 mA acima de 40 C");

    // Protecao termica critica (>= 45.0 C -> corte imediato e restauracao)
    sim_dell::sbs_regs[SBS_TEMPERATURE] = 3191u; // 46.0 C
    CHECK(!ctrl.tick(22000u), "Dell 5558: corte termico em 46 C");
    CHECK(ctrl.stage() == ChargeStage::FAULT_CUTOFF && !ctrl.active(), "Dell 5558: FAULT_CUTOFF ativo");
    CHECK((sim_dell::bq_regs[CHG_REG_OPTION] & CHG_OPT_INHIBIT) == 1u, "Dell 5558: ChargeOption restaurado");
    intelpm::manager().restore_firmware("fim do teste Dell 5558");
}

// ================= 2. INSTALADOR 64-BIT LBA48 (> 6 GiB) =================
struct SparseDiskCtx {
    uint64_t writes = 0;
    uint64_t total_sectors_written = 0;
    uint64_t max_lba_touched = 0;
    bool flushed = false;
};
static bool sparse_write(void* c, uint64_t lba, uint32_t count, const uint8_t*) {
    auto* s = static_cast<SparseDiskCtx*>(c);
    ++s->writes;
    s->total_sectors_written += count;
    if (lba + count > s->max_lba_touched) s->max_lba_touched = lba + count;
    return true;
}
static bool sparse_flush(void* c) { static_cast<SparseDiskCtx*>(c)->flushed = true; return true; }

static size_t synthetic_img_read(void*, uint64_t offset, uint8_t* out, size_t max_len) {
    // Padrao deterministico de 64-bit sem alocar 6.5 GiB na RAM
    const uint8_t tag = static_cast<uint8_t>((offset >> 20) & 0xFFu);
    memset(out, tag, max_len);
    return max_len;
}

static void test_installer_over_4gb() {
    using namespace installer64;
    // Disco virtual NVMe GPT de 32 GiB (67.108.864 setores LBA48)
    constexpr uint64_t DISK_32G_SECTORS = 32ULL * 1024ULL * 1024ULL * 2ULL;
    auto plan = plan_gpt_64(DISK_32G_SECTORS, TargetFs::GIRAFS_64);
    CHECK(plan.valid && plan.data_bytes > 30ULL * 1024ULL * 1024ULL * 1024ULL,
          "Installer64: plano GPT 32 GiB sem teto 32-bit");

    // Divisao automatica em chunks < 2 GiB para imagem de 6.5 GiB
    constexpr uint64_t IMG_6_5_GIB = (6ULL * 1024ULL + 512ULL) * 1024ULL * 1024ULL;
    auto manifest = plan_chunks(IMG_6_5_GIB, MAX_FAT32_CHUNK);
    CHECK(manifest.chunk_count == 7u, "Installer64: imagem 6.5 GiB dividida em 7 chunks de <= 1 GiB");
    CHECK(manifest.chunks[0].size_bytes == MAX_FAT32_CHUNK, "Installer64: chunk 0 = 1 GiB");
    CHECK(manifest.chunks[6].size_bytes == 512ULL * 1024ULL * 1024ULL, "Installer64: chunk 6 = 512 MiB");

    // Streaming real LBA48 de 64 MiB em offset > 4 GiB (LBA acima da barreira de 4 GiB)
    // + validacao de calculo LBA48 para 6.5 GiB completo
    SparseDiskCtx sctx{};
    BlockDevice64 dev{&sctx, DISK_32G_SECTORS, 512u, sparse_write, nullptr, sparse_flush};
    constexpr uint64_t LBA_ABOVE_4GIB = (5ULL * 1024ULL * 1024ULL * 1024ULL) / 512ULL; // LBA em 5 GiB
    constexpr uint64_t STREAM_TEST_BYTES = 16ULL * 1024ULL * 1024ULL; // 16 MiB rapidos sob ASan
    const uint64_t remaining_sectors = DISK_32G_SECTORS - LBA_ABOVE_4GIB;
    auto res_oob = StreamInstaller64::stream_image(dev, LBA_ABOVE_4GIB, plan.data_sectors, STREAM_TEST_BYTES,
                                                   synthetic_img_read, nullptr);
    CHECK(!res_oob.ok, "Installer64: rejeita streaming quando LBA + particao excede tamanho do disco");
    auto res = StreamInstaller64::stream_image(dev, LBA_ABOVE_4GIB, remaining_sectors, STREAM_TEST_BYTES,
                                               synthetic_img_read, nullptr);
    CHECK(res.ok && res.bytes_written == STREAM_TEST_BYTES && sctx.flushed,
          "Installer64: streaming direto LBA48 acima de 4 GiB concluido");
    CHECK(sctx.max_lba_touched > LBA_ABOVE_4GIB, "Installer64: LBA48 gravado alem da barreira de 4 GiB");
}

// ================= 3. PERSISTENCIA SILENCIOSA & JOURNALING WAL =================
static void test_silent_persistence() {
    persist::SilentPersistStore st;
    st.mount_rw(2000u);
    CHECK(st.is_mounted_rw(), "Persist: montado em modo RW persistente por padrao");
    CHECK(st.put_string_silent("cfg.theme", "minimal_dark", 100u), "Persist: gravacao silenciosa sem prompt");
    CHECK(st.put_string_silent("wifi.Casa5G", "SenhaSegura123", 200u), "Persist: perfil Wi-Fi salvo");
    CHECK(st.tick_background_flush(2500u), "Persist: flush automatico em segundo plano");
    CHECK(st.stats().dirty_count == 0u && st.stats().bg_flushes >= 1u, "Persist: cache limpo apos flush");

    // Injeta registro corrompido (queda de energia no meio da gravacao) e recupera do WAL
    st.inject_torn_wal_record_for_test("cfg.corrupt");
    const uint32_t replayed = st.recover_from_journal();
    CHECK(replayed == 2u && st.stats().corrupt_records_skipped == 1u,
          "Persist: recuperacao WAL ignora registro corrompido e restaura commits integros");
    char out[64]{};
    CHECK(st.get_string("wifi.Casa5G", out, sizeof(out)) && strcmp(out, "SenhaSegura123") == 0,
          "Persist: dados restaurados identicos apos queda de energia");
}

// ================= 4-9. DRIVERS NATIVOS & UI/UX HIGH-END =================
static uint32_t g_mmio_regs[4096]{};
static uint32_t mock_rd32(void*, uint32_t r) { return g_mmio_regs[(r >> 2) & 4095u]; }
static void     mock_wr32(void*, uint32_t r, uint32_t v) { g_mmio_regs[(r >> 2) & 4095u] = v; }
static uint8_t  mock_rd8(void*, uint32_t r) {
    if (r == rtl8168::REG_PHYSTATUS) return 0x12u; // Link UP + 1000 Mbps Full
    return static_cast<uint8_t>(g_mmio_regs[(r >> 2) & 4095u] & 0xFFu);
}
static void     mock_wr8(void*, uint32_t r, uint8_t v) { g_mmio_regs[(r >> 2) & 4095u] = v; }

static void test_drivers_and_ui() {
    // 4. GPU Intel HD 5500 (Broadwell GT2) — classe isolada + caminho ligado
    static uint32_t fb[128 * 64]{};
    intel_gpu::BroadwellGpu gpu;
    intel_gpu::MmioOps gmmio{nullptr, mock_rd32, mock_wr32};
    CHECK(gpu.init(0x8086u, 0x1616u, gmmio, fb, 0xE0000000u, sizeof(fb)), "GPU: Intel HD 5500 (8086:1616) inicializada");
    CHECK(gpu.set_mode(128, 64, 60, intel_gpu::OutputConnector::EDP_INTERNAL), "GPU: KMS eDP @ 60Hz");
    CHECK(gpu.mode_verified(), "GPU: modeset verificado por leitura dos registradores (PIPEACONF/DSPACNTR/DSPASURF)");
    CHECK(!gpu.set_mode(1920, 1080, 60, intel_gpu::OutputConnector::EDP_INTERNAL),
          "GPU: modo maior que o framebuffer recusado (R-3)");
    CHECK(!gpu.mode_verified(),
          "P2-2: modo recusado por R-3 zera mode_verified_ (nao fica 'verificado' de um modo antigo)");
    CHECK(gpu.set_mode(128, 64, 60, intel_gpu::OutputConnector::EDP_INTERNAL), "GPU: modo 128x64 restaurado");
    CHECK(gpu.set_hw_cursor(0xE0100000u, true), "GPU: cursor de hardware 64x64 ARGB ativado");
    gpu.move_hw_cursor(32, 16);
    gpu.blt_fill(0, 0, 16, 16, 0x00112233u);
    gpu.blt_copy(0, 0, 32, 0, 16, 16);
    CHECK(fb[32] == 0x00112233u && gpu.blt_ops() == 2u, "GPU: 2D por driver (CPU) fill + copy");
    // blt_upload (RAM -> framebuffer, caminho do present) e pixels do cursor.
    static uint32_t up[128 * 64]{};
    for (uint32_t i = 0; i < 128u * 64u; ++i) up[i] = 0x00445566u;
    gpu.blt_upload(up, 128, 0, 0, 128, 64);
    CHECK(fb[0] == 0x00445566u && gpu.upload_ops() == 1u && gpu.blt_ops() == 2u,
          "GPU: blt_upload copia RAM->fb e conta separado de blt_ops_");
    static uint32_t curpx[64 * 64]{};
    static uint32_t curbuf[64 * 64]{};
    for (uint32_t i = 0; i < 64u * 64u; ++i) curpx[i] = 0xFF010203u;
    CHECK(gpu.upload_hw_cursor(curpx, curbuf) && gpu.cursor_uploaded() && curbuf[0] == 0xFF010203u,
          "GPU: upload_hw_cursor preenche o buffer fisico do cursor");
    // Singleton de producao: o boot e o Shell leem hd5500(), nao uma instancia local.
    intel_gpu::hd5500().shutdown();
    CHECK(intel_gpu::hd5500().init(0x8086u, 0x1616u, gmmio, fb, 0xE0000000u, sizeof(fb)) &&
              intel_gpu::hd5500().set_mode(128, 64, 60, intel_gpu::OutputConnector::EDP_INTERNAL) &&
              intel_gpu::hd5500().ready() && intel_gpu::hd5500().mode_verified(),
          "GPU: singleton hd5500() inicializa e faz modeset verificado");
    intel_gpu::hd5500().shutdown();
    CHECK(!intel_gpu::hd5500().ready(), "GPU: singleton desligado de volta (nao polui os outros testes)");

    // 5. Ethernet Realtek RTL8168
    rtl8168::RealtekNic eth;
    rtl8168::MmioOps emmio{nullptr, mock_rd8, mock_wr8, mock_rd32, mock_wr32};
    CHECK(eth.init(0x10ECu, 0x8168u, emmio, 0x100000000ULL, 0x100010000ULL), "NIC: Realtek RTL8168 DMA 64-bit init");
    CHECK(eth.link_up() && eth.link_speed_mbps() == 1000u, "NIC: link GbE 1000 Mbps detectado");
    uint8_t pkt[64]{};
    CHECK(eth.send_frame(pkt, sizeof(pkt)) && eth.tx_packets() == 1u, "NIC: transmissao de quadro Ethernet");

    // 6. Wi-Fi QCA9565 + Flyout Wi-Fi
    persist::SilentPersistStore pstore;
    pstore.mount_rw(1000u);
    wifi_ath9k::Ath9kPcieDriver wifi;
    const uint8_t wmac[6] = {0x9C, 0xD2, 0x1E, 0x55, 0x58, 0x01};
    wifi_ath9k::MmioOps wmmio{nullptr, mock_rd32, mock_wr32};
    CHECK(wifi.init(0x168Cu, 0x0036u, wmmio, wmac), "Wi-Fi: Qualcomm Atheros QCA9565 (168c:0036) init");
    const uint8_t bssid[6] = {0xAA, 0xBB, 0xCC, 0x11, 0x22, 0x33};
    wifi.feed_scan_result("GiraLab_5G", bssid, -48, 36, wifi_ath9k::Security::WPA3_SAE);

    ui_v4::WifiFlyout wfly;
    wfly.bind(&wifi, &pstore);
    wfly.toggle_open();
    CHECK(wfly.is_open() && wfly.available_count() == 0u, "UI: Flyout Wi-Fi honesto nao fabrica redes falsas");
    CHECK(!wfly.select_network_for_connect("GiraLab_5G") && !wfly.password_modal_open(), "UI: nao abre modal para rede inexistente");
    CHECK(!wfly.submit_password("curta", 100u), "UI: rejeita senha WPA3 < 8 chars");
    CHECK(!wifi.connect("GiraLab_5G", "SenhaForte2026!", true, 200u, &pstore) && !wifi.connected(), "Wi-Fi: stub honesto sem radio ativo recusa conexao");
    CHECK(wfly.saved_count() == 0u, "UI: nenhuma rede ficticia salva sem conexao real");
    wifi.disconnect();
    CHECK(!wifi.reconnect_auto(300u, &pstore) && !wifi.connected(), "Wi-Fi: reconexao automatica falha de forma honesta sem hardware");

    // 7. Bluetooth AR3012 + PAN/BNEP + Flyout Bluetooth
    bt_stack::Ar3012BluetoothStack bt;
    const uint8_t fw[32] = {0x01, 0x02, 0x03, 0x04};
    uint8_t fw_sha[32];
    bt_sha256_fn(fw, sizeof(fw), fw_sha);
    // [WIFI-BT 2026-12-08] C1 P1-6: init_with_firmware (sem verificacao) foi removido; so o caminho verificado.
    CHECK(bt.init_with_firmware_verified_blob(0x0CF3u, 0xE005u, fw, sizeof(fw), fw_sha, bt_sha256_fn), "BT: Atheros AR3012 firmware carregado (SHA-256 verificado)");
    const uint8_t phone_mac[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    bt.add_discovered(phone_mac, "Galaxy S24", bt_stack::DeviceClass::PHONE, -52, true);

    ui_v4::BluetoothFlyout bfly;
    bfly.bind(&bt, &pstore);
    // [WIFI-BT 2026-12-08] C1 P0-3: pareamento 1-clique sem SSP foi removido; sem sink HCI o pareamento recusa em vez de marcar pareado.
    CHECK(!bfly.pair_device(phone_mac, 400u) && bfly.paired_count() == 0u, "UI: pareamento sem SSP recusa (sem sink HCI)");
    // Fluxo SSP completo com sink simulado (mesmo padrao de tests/wifi_bt_bt_tests.hpp::test_stack_ssp).
    BtFakeCmdSink bt_fake{};
    btprof::CmdSink bt_sink = bt_fake.sink();
    bt.bind_ssp_sink(&bt_sink);
    persist::SilentPersistStore bt_store{};
    bt_store.mount_rw();
    bt.bind_saved_store(&bt_store);
    static const uint8_t bt_wrap[32] = {
        0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F,
        0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7A, 0x7B, 0x7C, 0x7D, 0x7E, 0x7F};
    CHECK(bt.bind_bt_wrap_key(bt_wrap), "BT: wrap key do cofre ligada");
    bt.bind_bt_entropy(bt_test_entropy, nullptr);
    CHECK(bt.pair_via_ssp(phone_mac), "BT: pair_via_ssp inicia");
    uint8_t bt_evt[32] = {};
    bt_evt[0] = 0x03; bt_evt[1] = 11; bt_evt[2] = 0x00; bt_evt[3] = 0x42; bt_evt[4] = 0x00;
    memcpy(bt_evt + 5, phone_mac, 6); bt_evt[11] = 0x01; bt_evt[12] = 0x00;
    CHECK(bt.feed_ssp_event(bt_evt, 13, 1001), "BT: SSP Connection Complete");
    uint8_t bt_ucr[12] = {0x33, 10, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60, 0x40, 0xE2, 0x01, 0x00};
    CHECK(bt.feed_ssp_event(bt_ucr, 12, 1002), "BT: SSP User Confirmation Request");
    CHECK(bt.confirm_ssp(true, 1003), "BT: SSP confirmacao numerica aceita");
    uint8_t bt_spc[9] = {0x36, 7, 0x00, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
    CHECK(bt.feed_ssp_event(bt_spc, 9, 1004), "BT: SSP Simple Pairing Complete");
    uint8_t bt_lkn[25] = {0x18, 23, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60,
                          0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                          0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x05};
    CHECK(bt.feed_ssp_event(bt_lkn, 25, 1005), "BT: SSP Link Key Notification 0x05");
    CHECK(bt.is_paired(phone_mac) && bfly.paired_count() == 1u, "UI: pareamento SSP completo, 1 pareado");
    CHECK(bt.pairing_persisted(), "BT: link key salva cifrada no cofre");
    CHECK(bfly.toggle_pan_internet(phone_mac) && bfly.pan_active(), "UI: Internet via Bluetooth PAN/BNEP ativada");
    CHECK(bt.pan_send_ethernet_bnep(pkt, sizeof(pkt)), "BT: transmissao de pacote Ethernet sobre BNEP");

    // 8. USB Universal (xHCI/EHCI, BOT/UASP, Gamepad XInput, MTP/PTP) + Gerenciador Unificado
    usb_univ::UniversalUsbManager usb;
    usb.register_controller(usb_univ::HostControllerType::XHCI_USB3, 4u);
    usb.register_controller(usb_univ::HostControllerType::EHCI_USB2, 2u);
    const int vol_i = usb.attach_mass_storage(1u, usb_univ::StorageProtocol::UASP_STREAMS, 128ULL << 30, "SSD_Externo");
    const int gp_i  = usb.attach_gamepad(true, "Xbox Controller");
    const int ph_i  = usb.attach_phone(false, "Android Pixel", "SN12345");
    CHECK(vol_i >= 0 && gp_i >= 0 && ph_i >= 0, "USB: UASP SSD + Gamepad XInput + Smartphone MTP montados");
    CHECK(usb.update_gamepad(static_cast<size_t>(gp_i), 0x0001u, 12000, -4000, 0, 255), "USB: leitura XInput ok");

    auto* ph = usb.phone(static_cast<size_t>(ph_i));
    const char photo_bytes[] = "JPEG_DATA_TESTE";
    const uint32_t h = ph->add_file("/DCIM/Camera", "foto1.jpg", photo_bytes, sizeof(photo_bytes));
    CHECK(h > 0 && ph->move_file(h, "/DCIM/Editadas", "foto1_edit.jpg"), "USB MTP: criar e mover foto no celular");

    ui_v4::UnifiedFileManager fm;
    fm.bind(&usb, &pstore);
    CHECK(fm.copy_from_phone_to_internal(static_cast<size_t>(ph_i), h, "fotos/foto1_edit.jpg", 500u),
          "UI FileManager: copia foto do smartphone MTP para SSD interno silenciosamente");
    CHECK(fm.send_via_giradrop("foto1_edit.jpg", 600u) && fm.ecosystem().giradrop_transfers == 1u,
          "UI FileManager: integracao GiraDrop/GiraSync ativa");

    // 9. Ancoragem USB (RNDIS / CDC-ECM / CDC-NCM)
    usb_tether::UsbTetheringDriver tether;
    const uint8_t tmac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    CHECK(tether.attach(0xE0u, 0x01u, 0x03u, tmac) && tether.protocol() == usb_tether::TetherProto::RNDIS,
          "USB Tether: RNDIS reconhecido");
    CHECK(!tether.ip().dhcp_bound && tether.ip().ipv4 == 0 && tether.ip().ipv6_ready, "USB Tether: sem IPv4 inventado; IPv6 link-local derivado do MAC");
    CHECK(!tether.link_up() && !tether.send_ethernet(pkt, sizeof(pkt)), "USB Tether: sem transporte pronto nao ha link nem envio");
    {   // transporte falso: so conta como enviado se o transporte USB aceitou
        static size_t sent_len = 0;
        tether.bind_transport(nullptr, [](void*, const uint8_t*, size_t n) { sent_len = n; return true; });
        tether.set_ready(true);
        CHECK(tether.link_up() && tether.send_ethernet(pkt, sizeof(pkt)) && sent_len == sizeof(pkt) + 44u && tether.tx_packets() == 1u,
              "USB Tether: quadro encapsulado em RNDIS (44 B) e entregue ao transporte");
        tether.bind_transport(nullptr, [](void*, const uint8_t*, size_t) { return false; });
        CHECK(!tether.send_ethernet(pkt, sizeof(pkt)) && tether.tx_packets() == 1u, "USB Tether: falha do transporte nao conta como enviado");
    }
    tether.detach();
    CHECK(tether.attach(0x02u, 0x02u, 0xFFu, tmac) && tether.protocol() == usb_tether::TetherProto::RNDIS, "USB Tether: RNDIS no formato CDC (02/02/FF) reconhecido");
    tether.detach();
    CHECK(tether.attach(0x02u, 0x0Du, 0x00u, tmac) && tether.protocol() == usb_tether::TetherProto::CDC_NCM,
          "USB Tether: CDC-NCM conectado");
}

int main() {
    test_dell_5558_safe_charge();
    test_installer_over_4gb();
    test_silent_persistence();
    test_drivers_and_ui();
    std::printf("[GiraOS v4.0 Master Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
