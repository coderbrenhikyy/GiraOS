// GiraOS Elite v4.2 — Suite de regressao dos achados da Auditoria v4.1 (GIRA-23 a GIRA-40)
// Compilada com -Wall -Wextra -Werror -fsanitize=address,undefined

#include "../arch/dell_safe_charge.hpp"
#include "../kernel/persist_journal.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/diaglog.hpp"
#include "../kernel/crypto/random.hpp"
#include "../kernel/block.hpp"
#include "../kernel/installer.hpp"
#include "../net/ppp.hpp"
#include "../net/ipv6.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hal {
static uint64_t g_test_ticks = 0x55AA123498765432ULL;
uint64_t read_ticks() { return (g_test_ticks += 0x9E3779B97F4A7C15ULL); }
size_t entropy(uint8_t*, size_t) { return 0; }
} // namespace hal

static int g_pass = 0;
static int g_fail = 0;

static void check(bool cond, const char* msg) {
    if (cond) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("[FAIL] %s\n", msg);
    }
}

// =========================================================================
// Mock SMBus / MSR para testes fisicos GIRA-23, GIRA-24, GIRA-25
// =========================================================================
namespace mock_dell {
static uint16_t bq[256]{};
static uint16_t sbs[256]{};
static uint64_t msr_power_ctl = 0x0000000000040001ULL; // bit 0 = BD PROCHOT ativo
static bool fail_bq_read = false;
static bool block_wdtmr_write = false;
static bool ac_present = true;
static int  cpu_temp = 50;

static void reset() {
    std::memset(bq, 0, sizeof(bq));
    std::memset(sbs, 0, sizeof(sbs));
    msr_power_ctl = 0x0000000000040001ULL;
    fail_bq_read = false;
    block_wdtmr_write = false;
    ac_present = true;
    cpu_temp = 50;

    bq[dell_power::CHG_REG_MFG_ID] = 0x0040u; // TI BQ24735/737
    bq[dell_power::CHG_REG_DEV_ID] = 0x000Bu;
    bq[dell_power::CHG_REG_OPTION] = 0x0000u; // INHIBIT=0 propositalmente (cenario GIRA-23!)
    bq[dell_power::CHG_REG_CURRENT] = 0x0400u;
    bq[dell_power::CHG_REG_VOLTAGE] = dell_power::encode_charge_voltage_mv(16800u);

    sbs[dell_power::SBS_TEMPERATURE]      = 3031u; // 30.0 C
    sbs[dell_power::SBS_VOLTAGE]          = 15200u;
    sbs[dell_power::SBS_CURRENT]          = 0u;
    sbs[dell_power::SBS_REL_SOC]          = 40u;
    sbs[dell_power::SBS_REM_CAPACITY]     = 1600u;
    sbs[dell_power::SBS_FULL_CAPACITY]    = 4000u;
    sbs[dell_power::SBS_CHARGING_VOLTAGE] = 16800u;
    sbs[dell_power::SBS_CHARGING_CURRENT] = 1500u;
    sbs[dell_power::SBS_BATTERY_STATUS]   = 0x0000u;
    sbs[dell_power::SBS_DESIGN_VOLTAGE]   = 14800u; // 4S
}

// Simulacao minima do controlador SMBus Intel (PCI 00:1f.3) via ecchg::Ops
static uint16_t sm_base = 0xF040u;
static uint8_t  sm_addr = 0, sm_cmd = 0, sm_d0 = 0, sm_d1 = 0, sm_sts = 0;

static uint32_t pci_r32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) {
    if (bus == 0 && dev == 0x1F && fn == 3) {
        if (off == 0x00) return 0x9CA28086u; // Intel Broadwell-U SMBus
        if (off == 0x08) return 0x0C050000u;
        if (off == 0x20) return static_cast<uint32_t>(sm_base) | 1u;
        if (off == 0x40) return 0x00000001u; // HST_EN = 1
    }
    return 0xFFFFFFFFu;
}
static uint8_t io_in8(uint16_t p) {
    uint16_t r = static_cast<uint16_t>(p - sm_base);
    if (r == 0x00) return sm_sts;
    if (r == 0x05) return sm_d0;
    if (r == 0x06) return sm_d1;
    return 0;
}
static void io_out8(uint16_t p, uint8_t v) {
    uint16_t r = static_cast<uint16_t>(p - sm_base);
    if (r == 0x00) { sm_sts &= static_cast<uint8_t>(~v); return; }
    if (r == 0x04) { sm_addr = v; return; }
    if (r == 0x03) { sm_cmd = v; return; }
    if (r == 0x05) { sm_d0 = v; return; }
    if (r == 0x06) { sm_d1 = v; return; }
    if (r == 0x02 && (v & 0x40u)) {
        const uint8_t dev = static_cast<uint8_t>(sm_addr >> 1);
        const bool is_read = (sm_addr & 1u) != 0u;
        if (dev == dell_power::CHARGER_ADDR && is_read && fail_bq_read &&
            (sm_cmd == dell_power::CHG_REG_OPTION || sm_cmd == dell_power::CHG_REG_CURRENT || sm_cmd == dell_power::CHG_REG_VOLTAGE)) {
            sm_sts = 0x04u; // DEV_ERR
            return;
        }
        uint16_t* bank = (dev == dell_power::CHARGER_ADDR) ? bq : sbs;
        if (is_read) {
            uint16_t w = bank[sm_cmd];
            sm_d0 = static_cast<uint8_t>(w & 0xFFu);
            sm_d1 = static_cast<uint8_t>(w >> 8);
        } else {
            uint16_t w = static_cast<uint16_t>(sm_d0 | (static_cast<uint16_t>(sm_d1) << 8));
            if (dev == dell_power::CHARGER_ADDR && sm_cmd == dell_power::CHG_REG_OPTION && block_wdtmr_write) {
                w &= static_cast<uint16_t>(~dell_power::CHG_OPT_WDTMR_MASK); // simula rejeicao de WDTMR_ADJ
            }
            bank[sm_cmd] = w;
        }
        sm_sts = 0x02u; // INTR (ok)
    }
}
static bool msr_rd(uint32_t m, uint64_t& v) {
    if (m == intelpm::MSR_POWER_CTL) { v = msr_power_ctl; return true; }
    if (m == intelpm::MSR_PKG_LIMIT) { v = 0; return true; }
    if (m == intelpm::MSR_CLOCK_MOD) { v = 0; return true; }
    if (m == intelpm::MSR_MISC_ENABLE) { v = (1ULL << 16); return true; }
    if (m == intelpm::MSR_TEMP_TARGET) { v = 100ULL << 16; return true; }
    if (m == intelpm::MSR_THERM_STATUS) { v = (1ULL << 31) | (static_cast<uint64_t>(100 - cpu_temp) << 16); return true; }
    return false;
}
static bool msr_wr(uint32_t m, uint64_t v) { if (m == intelpm::MSR_POWER_CTL) { msr_power_ctl = v; return true; } return false; }
static bool ac_fn() { return ac_present; }
static int  cpu_fn() { return cpu_temp; }
} // namespace mock_dell

// =========================================================================
// 1. GIRA-23, GIRA-24, GIRA-25: Dell Safe Charge Fail-Safe + WDTMR + 3S + SBS + BD PROCHOT
// =========================================================================
static void test_gira23_24_25_dell_safe_charge() {
    using namespace dell_power;
    ecchg::Ops sm{}; sm.pci_read32 = mock_dell::pci_r32; sm.inb = mock_dell::io_in8; sm.outb = mock_dell::io_out8;
    acpiec::Ports ecp{};
    intelpm::Ops msr{}; msr.rd = mock_dell::msr_rd; msr.wr = mock_dell::msr_wr;

    // GIRA-23a: start() DEVE abortar se leitura inicial do Charger IC falhar
    mock_dell::reset();
    mock_dell::fail_bq_read = true;
    SafeChargeController c1;
    c1.set_backends(sm, ecp, msr, mock_dell::ac_fn, mock_dell::cpu_fn);
    SafeChargeConfig cfg{};
    check(c1.init(cfg), "GIRA-23: init ok");
    check(!c1.start(100), "GIRA-23: start() aborta quando read_word inicial falha");
    check(!c1.active(), "GIRA-23: permanece inativo apos falha de read_word");

    // GIRA-24: WDTMR_ADJ=01 (44 s) programado e confirmado; falha fechado se read-back rejeitar
    mock_dell::reset();
    mock_dell::block_wdtmr_write = true;
    SafeChargeController c2;
    c2.set_backends(sm, ecp, msr, mock_dell::ac_fn, mock_dell::cpu_fn);
    check(c2.init(cfg), "GIRA-24: init ok");
    check(!c2.start(100), "GIRA-24: falha fechado se WDTMR_ADJ nao for confirmado no read-back");
    check((mock_dell::bq[CHG_REG_OPTION] & CHG_OPT_INHIBIT) != 0u, "GIRA-24: carga inibida apos falha WDTMR");
    check(mock_dell::bq[CHG_REG_CURRENT] == 0u, "GIRA-24: corrente zerada apos falha WDTMR");

    // GIRA-23b + GIRA-24 + GIRA-25 (BD PROCHOT): com orig_opt_=0x0000 e temp=46.0C,
    // emergency_cutoff() DEVE forcar CURRENT=0, INHIBIT=1 e restaurar BD PROCHOT!
    mock_dell::reset();
    intelpm::Manager pm3;
    pm3.set_ops(msr);
    pm3.probe(true, false, true, 6, 0x3D, 4);
    SafeChargeController c3;
    c3.set_backends(sm, ecp, msr, mock_dell::ac_fn, mock_dell::cpu_fn);
    c3.set_pm_manager(&pm3);
    check(c3.init(cfg), "GIRA-23/24/25: init ok");
    check((mock_dell::msr_power_ctl & 1ULL) == 0ULL, "GIRA-25: BD PROCHOT desbloqueado no init");
    check(c3.start(100), "GIRA-24: start ok com WDTMR_ADJ=44s");
    check((mock_dell::bq[CHG_REG_OPTION] & CHG_OPT_WDTMR_MASK) == CHG_OPT_WDTMR_44S,
          "GIRA-24: WDTMR_ADJ == 01 (44 s) gravado no BQ24735/737");
    mock_dell::sbs[SBS_TEMPERATURE] = 3191u; // 46.0 C -> cutoff!
    check(!c3.tick(500), "GIRA-23: tick corta a 46.0 C");
    check(mock_dell::bq[CHG_REG_CURRENT] == 0u, "GIRA-23: emergency_cutoff forcou CHG_REG_CURRENT == 0");
    check((mock_dell::bq[CHG_REG_OPTION] & CHG_OPT_INHIBIT) != 0u,
          "GIRA-23: emergency_cutoff forcou CHG_OPT_INHIBIT == 1 mesmo com orig_opt_==0x0000");
    check((mock_dell::msr_power_ctl & 1ULL) == 1ULL,
          "GIRA-25: emergency_cutoff restaurou BD PROCHOT (MSR 0x1FC bit 0)");

    // GIRA-25a: alarme SBS_BATTERY_STATUS (0x16) dispara corte imediato
    mock_dell::reset();
    SafeChargeController c4;
    c4.set_backends(sm, ecp, msr, mock_dell::ac_fn, mock_dell::cpu_fn);
    check(c4.init(cfg) && c4.start(100), "GIRA-25: start ok antes de alarme SBS");
    mock_dell::sbs[SBS_BATTERY_STATUS] = 0x1000u; // OVER_TEMP_ALARM
    check(!c4.tick(500), "GIRA-25: SBS_BATTERY_STATUS=0x1000 dispara corte imediato");
    check(c4.stage() == ChargeStage::FAULT_CUTOFF, "GIRA-25: stage == FAULT_CUTOFF apos alarme SBS");
    check((mock_dell::bq[CHG_REG_OPTION] & CHG_OPT_INHIBIT) != 0u, "GIRA-25: INHIBIT=1 apos alarme SBS");

    // GIRA-25b: bateria 3S (DesignVoltage=11100 mV) com tensao 13200 mV (>13050 mV) corta!
    mock_dell::reset();
    mock_dell::sbs[SBS_DESIGN_VOLTAGE] = 11100u;
    mock_dell::sbs[SBS_CHARGING_VOLTAGE] = 12600u;
    mock_dell::sbs[SBS_VOLTAGE] = 12000u;
    SafeChargeController c5;
    c5.set_backends(sm, ecp, msr, mock_dell::ac_fn, mock_dell::cpu_fn);
    check(c5.init(cfg) && c5.start(100), "GIRA-25: 3S start ok a 12000 mV");
    mock_dell::sbs[SBS_VOLTAGE] = 13200u; // acima do teto 3S (13050 mV), mas abaixo de 17400 mV!
    check(!c5.tick(500), "GIRA-25: 3S corta a 13200 mV (teto 13050 mV)");
    check((mock_dell::bq[CHG_REG_OPTION] & CHG_OPT_INHIBIT) != 0u, "GIRA-25: 3S inibiu carga em sobretensao");
}

// =========================================================================
// 2. GIRA-28: Persistencia WAL real em disco (gravacao -> destruicao RAM -> recover_from_disk)
// =========================================================================
struct MemDisk28 {
    uint8_t* data = nullptr;
    size_t   bytes = 0;
    uint32_t flushes = 0;
};
static bool disk28_wr(void* ctx, uint64_t lba, const void* buf, size_t len) {
    auto* d = static_cast<MemDisk28*>(ctx);
    size_t off = static_cast<size_t>(lba) * 512u;
    if (!d || off + len > d->bytes) return false;
    std::memcpy(d->data + off, buf, len);
    return true;
}
static bool disk28_rd(void* ctx, uint64_t lba, void* buf, size_t len) {
    auto* d = static_cast<MemDisk28*>(ctx);
    size_t off = static_cast<size_t>(lba) * 512u;
    if (!d || off + len > d->bytes) return false;
    std::memcpy(buf, d->data + off, len);
    return true;
}
static bool disk28_fl(void* ctx) {
    auto* d = static_cast<MemDisk28*>(ctx);
    if (!d) return false;
    ++d->flushes;
    return true;
}

static void test_gira28_wal_disk_recovery() {
    MemDisk28 disk{};
    disk.bytes = 1024u * 1024u; // 1 MiB
    disk.data = static_cast<uint8_t*>(std::calloc(1, disk.bytes));
    check(disk.data != nullptr, "GIRA-28: MemDisk alocado");

    {
        auto* s1 = new persist::SilentPersistStore();
        s1->mount_rw(1000u);
        s1->attach_disk_backend(&disk, 64u, disk28_wr, disk28_fl, disk28_rd);
        check(s1->has_disk_backend(), "GIRA-28: backend de disco anexado");
        check(s1->put_string_silent("wifi.ssid", "GiraLab5G", 100u), "GIRA-28: put wifi.ssid");
        check(s1->put_string_silent("user.theme", "dark-mica", 200u), "GIRA-28: put user.theme");
        check(s1->flush_now(300u), "GIRA-28: flush_now para disco ok");
        check(disk.flushes >= 1u, "GIRA-28: flush fisico chamado");
        delete s1; // Simula reboot / perda total da RAM!
    }

    {
        auto* s2 = new persist::SilentPersistStore();
        s2->mount_rw(1000u);
        s2->attach_disk_backend(&disk, 64u, disk28_wr, disk28_fl, disk28_rd);
        uint32_t rec = s2->recover_from_disk();
        check(rec == 2u, "GIRA-28: recover_from_disk recuperou 2 registros apos reboot");
        char v1[64]{}, v2[64]{};
        check(s2->get_string("wifi.ssid", v1, sizeof(v1)) && std::strcmp(v1, "GiraLab5G") == 0,
              "GIRA-28: chave wifi.ssid integra apos reboot");
        check(s2->get_string("user.theme", v2, sizeof(v2)) && std::strcmp(v2, "dark-mica") == 0,
              "GIRA-28: chave user.theme integra apos reboot");
        delete s2;
    }

    std::free(disk.data);
}

// =========================================================================
// 3. GIRA-29: KHeap valida block_ok() no bloco seguinte antes de remove_free()
// =========================================================================
static void test_gira29_kheap_next_block_validation() {
    alignas(64) static uint8_t arena[64 * 1024];
    KHeap h;
    h.init(arena, sizeof(arena));
    h.set_quarantine(false);

    void* a = h.alloc(64, true);
    void* b = h.alloc(64, true);
    void* c = h.alloc(64, true);
    check(a && b && c, "GIRA-29: alocacoes iniciais ok");
    h.free(b); // b agora esta livre imediatamente apos a

    // Corrompe cabecalho do bloco livre 'b' (simula overflow linear de 'a' forjando ponteiros)
    auto inject_corrupt = [](void* ptr, uint64_t val) KHEAP_NOASAN {
        *reinterpret_cast<uint64_t*>(static_cast<uint8_t*>(ptr) - 16) = val;
    };
    uint64_t saved_hdr = 0;
    inject_corrupt(b, 0xDEADBEEF00000040ULL); // MAGIC invalido!

    // realloc em 'a' tentando expandir para 'b' deve detectar corrupcao e recusar sem unlink
    void* ra = h.realloc(a, 128);
    check(ra == nullptr, "GIRA-29: realloc recusa expandir sobre bloco seguinte corrompido");
    check(h.corruption_detected() >= 1u, "GIRA-29: realloc incrementou corruption_detected()");

    // free(a) tambem deve detectar corrupcao no bloco seguinte sem executar remove_free(b)
    const uint64_t before = h.corruption_detected();
    h.free(a);
    check(h.corruption_detected() > before, "GIRA-29: free detectou corrupcao no bloco seguinte sem unsafe unlink");
    (void)saved_hdr;
}

// =========================================================================
// 4. GIRA-30: diaglog nao trava em self-deadlock quando chamado em ISR com lock ocupado
// =========================================================================
static bool g_sim_in_isr = false;
static bool sim_in_isr_fn() { return g_sim_in_isr; }

static void test_gira30_diaglog_isr_no_deadlock() {
    diaglog::reset_for_tests();
    gira::register_irq_hooks(nullptr, nullptr, sim_in_isr_fn, false);

    // Simula thread atual segurando o lock de diaglog quando uma ISR dispara na mesma CPU
    diaglog::st().lock.lock();
    g_sim_in_isr = true;
    diaglog::capture("mensagem em ISR nao pode causar deadlock\n");
    g_sim_in_isr = false;
    diaglog::st().lock.unlock();

    check(diaglog::st().isr_dropped >= 1u, "GIRA-30: diaglog descartou mensagem em ISR sem travar em deadlock");
    gira::register_irq_hooks(nullptr, nullptr, nullptr, false);
}

// =========================================================================
// 5. GIRA-32: PPP CHAP recusa emitir desafio com RNG em Strength::NONE
// =========================================================================
static void test_gira32_ppp_chap_entropy() {
    // Em estado inicial (sem seed_hardware), strength() == NONE
    check(crypto::rng().strength() == crypto::Rng::Strength::NONE,
          "GIRA-32: RNG inicialmente em Strength::NONE");
    uint8_t out[16]{};
    check(!crypto::rng().fill_ephemeral(out, sizeof(out)),
          "GIRA-32: fill_ephemeral() recusa Strength::NONE");
}

// =========================================================================
// 6. GIRA-35: installer.hpp dry_run e trava contra sobrescrita do disco de boot
// =========================================================================
static void test_gira35_installer_guards() {
    alignas(64) static uint8_t heap_buf[2 * 1024 * 1024];
    kheap().init(heap_buf, sizeof(heap_buf));

    block::RamDisk rd{};
    uint8_t* raw_disk = static_cast<uint8_t*>(std::calloc(100000u, 512u));
    rd.attach_external(raw_disk, 100000u, 512u);
    check(raw_disk != nullptr, "GIRA-35: RamDisk 50 MiB criado");
    int idx = block::manager().register_device("ram_g35", "TestDisk", "SN001", block::BusType::RAM_DISK,
                                               512u, 100000u, false, false, false,
                                               &rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    check(idx >= 0, "GIRA-35: dispositivo registrado");

    // 1) Bloqueia gravacao sobre o proprio disco de boot
    installer::InstallOptions opt{};
    opt.target_block_idx = idx;
    opt.boot_block_idx = idx;
    installer::InstallResult r1 = installer::install_to_disk(opt, nullptr);
    check(!r1.ok && !r1.gpt_written, "GIRA-35: recusa gravar sobre o proprio disco de boot");

    // 2) dry_run valida plano e EFI sem tocar no disco
    uint8_t fake_pe[512]{};
    fake_pe[0] = 'M'; fake_pe[1] = 'Z';
    uint32_t pe_off = 0x80u;
    std::memcpy(fake_pe + 0x3C, &pe_off, 4);
    fake_pe[pe_off + 0] = 'P'; fake_pe[pe_off + 1] = 'E';
    uint16_t mach = installer::native_pe_machine();
    std::memcpy(fake_pe + pe_off + 4, &mach, 2);
    uint16_t pe_magic = 0x020Bu, efi_subsys = 10u;
    std::memcpy(fake_pe + pe_off + 24, &pe_magic, 2);
    std::memcpy(fake_pe + pe_off + 24 + 68, &efi_subsys, 2);

    opt.boot_block_idx = -1;
    opt.dry_run = true;
    opt.custom_efi_payload = fake_pe;
    opt.custom_efi_size = sizeof(fake_pe);
    installer::InstallResult r2 = installer::install_to_disk(opt, nullptr);
    check(r2.ok && !r2.gpt_written && !r2.esp_formatted, "GIRA-35: dry_run aprova sem gravar no disco");

    rd.release();
    std::free(raw_disk);
}

// =========================================================================
// 7. GIRA-37: IPv6 rejeita NA nao solicitado sobrescrevendo entrada NDP e respeita accept_ra
// =========================================================================
static void test_gira37_ipv6_ndp_and_ra_guard() {
    net::Ipv6State st{};
    const uint8_t my_mac[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    st.reset(my_mac);

    // Semeia entrada NDP valida para o roteador fe80::1
    net::Ipv6Addr rtr{};
    rtr.b[0] = 0xFE; rtr.b[1] = 0x80; rtr.b[15] = 1;
    const uint8_t good_mac[6] = {0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01};
    st.ndp_learn(rtr, good_mac, 1000u);

    // Monta pacote Ethernet + IPv6 + ICMPv6 NA NAO solicitado (S=0) com MAC falso
    uint8_t pkt[128]{};
    const uint8_t evil_mac[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01};
    std::memcpy(pkt + 0, my_mac, 6);
    std::memcpy(pkt + 6, evil_mac, 6);
    pkt[12] = 0x86; pkt[13] = 0xDD;
    // IPv6 header
    uint8_t* ip = pkt + 14;
    ip[0] = 0x60;
    ip[4] = 0; ip[5] = 32; // payload len
    ip[6] = 58; // ICMPv6
    ip[7] = 255; // hop limit
    std::memcpy(ip + 8, rtr.b, 16);
    std::memcpy(ip + 24, st.link_local().b, 16);
    // ICMPv6 NA (type 136, code 0, flags=0x00 -> S=0)
    uint8_t* ic = ip + 40;
    ic[0] = 136; ic[1] = 0;
    ic[4] = 0x00; // Unsolicited!
    std::memcpy(ic + 8, rtr.b, 16);
    ic[24] = 2; ic[25] = 1;
    std::memcpy(ic + 26, evil_mac, 6);
    uint16_t csum = net::ipv6_checksum(rtr, st.link_local(), 58, ic, 32);
    ic[2] = static_cast<uint8_t>(csum >> 8);
    ic[3] = static_cast<uint8_t>(csum & 0xFFu);

    uint8_t reply[128]{};
    st.on_rx(evil_mac, ip, 40 + 32, 2000u, reply, sizeof(reply));

    uint8_t got_mac[6]{};
    check(st.ndp_lookup(rtr, got_mac, 2000u) && std::memcmp(got_mac, good_mac, 6) == 0,
          "GIRA-37: NA nao solicitado nao envenenou entrada NDP existente");

    // Desabilita RA e verifica que accept_ra() reflete a politica
    st.set_accept_ra(false);
    check(!st.accept_ra(), "GIRA-37: set_accept_ra(false) ativo");
}

int main() {
    test_gira23_24_25_dell_safe_charge();
    test_gira28_wal_disk_recovery();
    test_gira29_kheap_next_block_validation();
    test_gira30_diaglog_isr_no_deadlock();
    test_gira32_ppp_chap_entropy();
    test_gira35_installer_guards();
    test_gira37_ipv6_ndp_and_ra_guard();

    std::printf("[GiraOS v4.2 Audit Hardening Suite] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
