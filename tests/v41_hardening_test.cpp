// GiraOS Elite v4.1 — Suite deterministica de hardening e regressao (ASan + UBSan)
// Cobre: PBKDF2 310k + LocalKeyVault + secure_zero, QOI overflow, WAV NaN/Inf silencio,
// GPT power-loss + protecao de particao Windows, e smoke tests dos modulos v4.1.

#include "../include/versao.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/crypto/pbkdf2.hpp"
#include "../kernel/data_at_rest.hpp"
#include "../kernel/audio/decoder.hpp"
#include "../kernel/image.hpp"
#include "../kernel/block.hpp"
#include "../kernel/fat32_rw.hpp"
#include "../kernel/installer.hpp"
#include "../ui/oobe_v41.hpp"
#include "../ui/boot_splash_v41.hpp"
#include "../ui/system_sounds_v41.hpp"
#include "../ui/notifications_v41.hpp"
#include "../net/wifi_qca95xx_pcie.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace hal {
static uint64_t g_test_ticks = 0x123456789ABCDEF0ULL;
uint64_t read_ticks() { return (g_test_ticks += 0x9E3779B97F4A7C15ULL); }
} // namespace hal

static_assert(pbkdf2::DEFAULT_ITER == 310000u,
              "PBKDF2 DEFAULT_ITER deve obedecer OWASP 2023/2026 (310000 iteracoes)");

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
// 1. PBKDF2 310k + LocalKeyVault (store, with_decrypted, anti-reuso, secure_zero)
// =========================================================================
static void test_pbkdf2_and_local_key_vault() {
    check(pbkdf2::DEFAULT_ITER == 310000u, "pbkdf2: DEFAULT_ITER == 310000");

    // Derivacao com iter reduzido para teste rapido deterministico
    const char* pass = "GiraOS#v41-Vault-Pass!";
    const uint8_t salt[16] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    uint8_t master_key[32]{};
    check(data_at_rest::derive_local_vault_key(pass, std::strlen(pass), salt, master_key, 1000u),
          "vault: derive_local_vault_key ok");

    data_at_rest::LocalKeyVault vault{};
    const uint8_t nonce1[12] = {0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B};
    const uint8_t nonce2[12] = {0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2A,0x2B};
    const char secret_str[] = "sk-giraos-segredo-api-v41-99887766";
    const size_t secret_len = sizeof(secret_str) - 1;

    check(vault.store(master_key, "openai", nonce1,
                      reinterpret_cast<const uint8_t*>(secret_str), secret_len),
          "vault: store grava segredo criptografado");
    check(vault.has("openai") && vault.count() == 1u, "vault: entrada registrada");

    // Garante que ciphertext nao esta em claro
    int slot = vault.find_slot("openai");
    check(slot >= 0 && std::memcmp(vault.entries[slot].ciphertext, secret_str, secret_len) != 0,
          "vault: ciphertext difere do texto plano");

    // Descriptografia em escopo
    bool matched = false;
    bool opened = vault.with_decrypted(master_key, "openai", [&](const uint8_t* plain, size_t len) {
        matched = (len == secret_len && std::memcmp(plain, secret_str, secret_len) == 0);
    });
    check(opened && matched, "vault: with_decrypted recupera segredo exato");

    // Chave errada deve falhar na autenticacao GCM
    uint8_t wrong_key[32]{};
    std::memcpy(wrong_key, master_key, 32);
    wrong_key[0] ^= 0xFFu;
    bool called_wrong = false;
    check(!vault.with_decrypted(wrong_key, "openai", [&](const uint8_t*, size_t) { called_wrong = true; }) && !called_wrong,
          "vault: chave incorreta recusada pelo AES-256-GCM");

    // Anti-reuso de nonce: reutilizar nonce1 deve ser rejeitado
    check(!vault.store(master_key, "anthropic", nonce1,
                       reinterpret_cast<const uint8_t*>(secret_str), secret_len),
          "vault: anti-reuso bloqueia nonce duplicado");

    // Novo nonce diferente e aceito e contador monotonico avanca
    uint64_t ctr_before = vault.nonce_counter();
    check(vault.store(master_key, "anthropic", nonce2,
                      reinterpret_cast<const uint8_t*>(secret_str), secret_len),
          "vault: segundo segredo com nonce distinto aceito");
    check(vault.nonce_counter() == ctr_before + 1u, "vault: contador de nonce monotonico");

    // remove() zera slot e preserva contador monotonico
    check(vault.remove("openai") && !vault.has("openai") && vault.count() == 1u,
          "vault: remove apaga entrada");
    check(vault.nonce_counter() == ctr_before + 1u,
          "vault: remove preserva contador de nonce");

    // secure_zero limpa buffer sensivel
    uint8_t sensitive[32];
    std::memset(sensitive, 0xA5, sizeof(sensitive));
    secure_zero(sensitive, sizeof(sensitive));
    bool all_zero = true;
    for (size_t i = 0; i < sizeof(sensitive); ++i) {
        if (sensitive[i] != 0u) all_zero = false;
    }
    check(all_zero, "crypto: secure_zero zera todos os bytes");

    vault.wipe_all();
    check(vault.count() == 0u, "vault: wipe_all limpa todas as entradas");
    secure_zero(master_key, sizeof(master_key));
    secure_zero(wrong_key, sizeof(wrong_key));
}

// =========================================================================
// 2. QOI overflow (w=65536, h=65536 e w=0xFFFFFFFF, h=2 rejeitados limpos)
// =========================================================================
static void make_qoi_header(uint8_t out[22], uint32_t w, uint32_t h) {
    std::memset(out, 0, 22);
    out[0] = 'q'; out[1] = 'o'; out[2] = 'i'; out[3] = 'f';
    out[4] = static_cast<uint8_t>((w >> 24) & 0xFFu);
    out[5] = static_cast<uint8_t>((w >> 16) & 0xFFu);
    out[6] = static_cast<uint8_t>((w >> 8) & 0xFFu);
    out[7] = static_cast<uint8_t>(w & 0xFFu);
    out[8] = static_cast<uint8_t>((h >> 24) & 0xFFu);
    out[9] = static_cast<uint8_t>((h >> 16) & 0xFFu);
    out[10] = static_cast<uint8_t>((h >> 8) & 0xFFu);
    out[11] = static_cast<uint8_t>(h & 0xFFu);
    out[12] = 4; // RGBA
    out[13] = 0; // sRGB
    out[21] = 1; // end marker
}

static void test_qoi_overflow() {
    uint8_t hdr1[22]{};
    make_qoi_header(hdr1, 65536u, 65536u);
    img::Image im1{};
    const char* err1 = nullptr;
    check(!img::decode_qoi(hdr1, sizeof(hdr1), im1, &err1) && im1.px == nullptr && err1 != nullptr,
          "qoi: rejeita overflow 65536x65536 limpo");
    im1.release();

    uint8_t hdr2[22]{};
    make_qoi_header(hdr2, 0xFFFFFFFFu, 2u);
    img::Image im2{};
    const char* err2 = nullptr;
    check(!img::decode_qoi(hdr2, sizeof(hdr2), im2, &err2) && im2.px == nullptr && err2 != nullptr,
          "qoi: rejeita overflow 0xFFFFFFFFx2 limpo");
    im2.release();

    uint8_t hdr3[22]{};
    make_qoi_header(hdr3, 0u, 100u);
    img::Image im3{};
    const char* err3 = nullptr;
    check(!img::decode_qoi(hdr3, sizeof(hdr3), im3, &err3) && im3.px == nullptr,
          "qoi: rejeita dimensao zero limpo");
    im3.release();
}

// =========================================================================
// 3. WAV silencio (NaN / +Inf / -Inf retornam 0 sem UB)
// =========================================================================
static void wr16_le(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}
static void wr32_le(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

static void test_wav_nan_inf_silence() {
    // 3a) WAV IEEE float 32-bit mono: NaN, +Inf, -Inf, +0.5f
    constexpr uint32_t NF32 = 4u;
    uint8_t wav32[44 + NF32 * 4]{};
    std::memcpy(wav32 + 0,  "RIFF", 4);
    wr32_le(wav32 + 4,  36u + NF32 * 4u);
    std::memcpy(wav32 + 8,  "WAVE", 4);
    std::memcpy(wav32 + 12, "fmt ", 4);
    wr32_le(wav32 + 16, 16u);
    wr16_le(wav32 + 20, 3u);      // IEEE float
    wr16_le(wav32 + 22, 1u);      // mono
    wr32_le(wav32 + 24, 48000u);  // sample rate
    wr32_le(wav32 + 28, 48000u * 4u);
    wr16_le(wav32 + 32, 4u);      // block align
    wr16_le(wav32 + 34, 32u);     // 32-bit float
    std::memcpy(wav32 + 36, "data", 4);
    wr32_le(wav32 + 40, NF32 * 4u);

    const uint32_t raw_f32[NF32] = {
        0x7FC00000u, // qNaN
        0x7F800000u, // +Inf
        0xFF800000u, // -Inf
        0x3F000000u, // +0.5f
    };
    for (uint32_t i = 0; i < NF32; ++i) wr32_le(wav32 + 44 + i * 4u, raw_f32[i]);

    audio::WavDecoder dec32{};
    int16_t out32[8]{};
    check(dec32.open(wav32, sizeof(wav32)), "wav32: open IEEE float valido");
    int got32 = dec32.decode(out32, 4);
    check(got32 == 4 && out32[0] == 0 && out32[1] == 0 && out32[2] == 0 && out32[3] > 16000,
          "wav32: NaN/+Inf/-Inf retornam silencio 0 sem UB e +0.5f preservado");
    dec32.release();

    // 3b) WAV IEEE float 64-bit mono: NaN, +Inf, -Inf
    constexpr uint32_t NF64 = 3u;
    uint8_t wav64[44 + NF64 * 8]{};
    std::memcpy(wav64 + 0,  "RIFF", 4);
    wr32_le(wav64 + 4,  36u + NF64 * 8u);
    std::memcpy(wav64 + 8,  "WAVE", 4);
    std::memcpy(wav64 + 12, "fmt ", 4);
    wr32_le(wav64 + 16, 16u);
    wr16_le(wav64 + 20, 3u);      // IEEE float
    wr16_le(wav64 + 22, 1u);      // mono
    wr32_le(wav64 + 24, 48000u);
    wr32_le(wav64 + 28, 48000u * 8u);
    wr16_le(wav64 + 32, 8u);      // block align
    wr16_le(wav64 + 34, 64u);     // 64-bit double
    std::memcpy(wav64 + 36, "data", 4);
    wr32_le(wav64 + 40, NF64 * 8u);

    const uint64_t raw_f64[NF64] = {
        0x7FF8000000000000ULL, // qNaN
        0x7FF0000000000000ULL, // +Inf
        0xFFF0000000000000ULL, // -Inf
    };
    for (uint32_t i = 0; i < NF64; ++i) {
        std::memcpy(wav64 + 44 + i * 8u, &raw_f64[i], 8);
    }

    audio::WavDecoder dec64{};
    int16_t out64[8]{};
    check(dec64.open(wav64, sizeof(wav64)), "wav64: open IEEE double valido");
    int got64 = dec64.decode(out64, 3);
    check(got64 == 3 && out64[0] == 0 && out64[1] == 0 && out64[2] == 0,
          "wav64: NaN/+Inf/-Inf retornam silencio 0 sem UB");
    dec64.release();
}

// =========================================================================
// 4. GPT power-loss e protecao de particao Windows
// =========================================================================
static void test_gpt_power_loss_and_windows_protection() {
    constexpr uint64_t DISK_SECS = 131072ULL;  // 64 MiB
    constexpr uint64_t ESP_START = 2048ULL;
    constexpr uint64_t ESP_SECS  = 81920ULL;   // 40 MiB FAT32
    constexpr uint64_t WIN_START = 83968ULL;
    constexpr uint64_t WIN_SECS  = 40960ULL;   // 20 MiB NTFS simulado

    block::RamDisk rd{};
    bool ok = rd.init(DISK_SECS, 512u);
    block::manager().reset();
    int idx = block::manager().register_device(
        "nvme0", "Inspiron SSD Test", "SN-V41", block::BusType::NVME,
        512u, rd.sectors, false, false, true,
        &rd, block::RamDisk::rd_cb, block::RamDisk::wr_cb, block::RamDisk::fl_cb);
    block::Device* dev = block::manager().get(idx);
    ok = ok && (dev != nullptr);
    ok = ok && fat32::write_gpt_layout(*dev, ESP_START, ESP_SECS, WIN_START, WIN_SECS);
    ok = ok && fat32::format_fat32(*dev, ESP_START, ESP_SECS, "SYSTEM");

    // Cria bootmgfw.efi na ESP e assinatura NTFS na segunda particao
    fat32::Volume vol{};
    static const char WIN_BOOT[] = "MZ-Windows-Boot-Manager-v41-test";
    ok = ok && vol.open(dev, ESP_START) &&
         vol.mkdir("EFI") && vol.mkdir("EFI/Microsoft") && vol.mkdir("EFI/Microsoft/Boot") &&
         vol.write_file("EFI/Microsoft/Boot/bootmgfw.efi", WIN_BOOT, sizeof(WIN_BOOT));

    uint8_t ntfs_sec[512]{};
    std::memcpy(ntfs_sec + 3, "NTFS    ", 8);
    ntfs_sec[510] = 0x55;
    ntfs_sec[511] = 0xAA;
    ok = ok && dev->write(WIN_START, 1, ntfs_sec) && dev->flush();
    check(ok, "gpt: disco Windows simulado (ESP + NTFS) criado");

    // Deteccao de particao Windows
    fat32::PartitionInfo parts[8]{};
    int np = fat32::read_partitions(*dev, parts, 8);
    check(np == 2 && !parts[0].from_backup_gpt, "gpt: leitura primaria encontra 2 particoes");
    check(fat32::is_windows_partition(*dev, parts[0]) && fat32::is_windows_partition(*dev, parts[1]),
          "gpt: is_windows_partition detecta ESP Windows e NTFS");
    check(fat32::disk_has_windows(*dev), "gpt: disk_has_windows retorna true");

    // Simula power-loss corrompendo o cabecalho GPT primario (LBA 1)
    uint8_t corrupt[512]{};
    std::memset(corrupt, 0xDE, sizeof(corrupt));
    check(dev->write(1, 1, corrupt) && dev->flush(), "gpt: corrompe LBA 1 (simula queda de energia)");

    fat32::PartitionInfo rec_parts[8]{};
    int np_rec = fat32::read_partitions(*dev, rec_parts, 8);
    check(np_rec == 2 && rec_parts[0].from_backup_gpt &&
          rec_parts[0].start_lba == ESP_START && rec_parts[1].start_lba == WIN_START,
          "gpt: power-loss recuperado pela GPT de backup preservando particoes");

    // installer::install_to_disk deve recusar sobrescrever Windows por padrao
    installer::InstallOptions opt{};
    opt.target_block_idx = idx;
    // opt.allow_overwrite_windows permanece false por padrao
    installer::InstallResult res = installer::install_to_disk(opt, nullptr);
    check(!res.ok && kstd::contains(res.error, "Windows"),
          "installer: install_to_disk recusa sobrescrever disco Windows por padrao");

    // Verifica que o setor NTFS do Windows continua intacto
    uint8_t verify_ntfs[512]{};
    check(dev->read(WIN_START, 1, verify_ntfs) && std::memcmp(verify_ntfs + 3, "NTFS    ", 8) == 0,
          "installer: particao Windows intacta apos recusa");

    block::manager().reset();
    rd.release();
}

// =========================================================================
// 5. Smoke tests dos 4 modulos UI v4.1 + Wi-Fi QCA95xx PCIe
// =========================================================================
struct MockQcaMmio {
    uint32_t writes = 0;
    uint32_t last_reg = 0;
    uint32_t last_val = 0;
};
static uint32_t mock_qca_rd(void*, uint32_t) { return 0u; }
static void mock_qca_wr(void* ctx, uint32_t reg, uint32_t val) {
    auto* m = static_cast<MockQcaMmio*>(ctx);
    ++m->writes;
    m->last_reg = reg;
    m->last_val = val;
}

static void test_v41_modules_smoke() {
    // Framebuffer reduzido para smoke test rapido sob ASan
    constexpr int32_t FB_W = 640;
    constexpr int32_t FB_H = 480;
    uint32_t* fb = static_cast<uint32_t*>(std::calloc(static_cast<size_t>(FB_W * FB_H), sizeof(uint32_t)));
    check(fb != nullptr, "smoke: framebuffer alocado");

    // 5a) OOBE v4.1
    oobe_v41::OobeWizard oobe{};
    check(oobe.current_step() == oobe_v41::Step::WelcomeLanguage, "oobe_v41: inicia em WelcomeLanguage");
    check(oobe.next_step() && oobe.current_step() == oobe_v41::Step::KeyboardLayout, "oobe_v41: avanca para KeyboardLayout");
    check(oobe.next_step() && oobe.current_step() == oobe_v41::Step::UserAccount, "oobe_v41: avanca para UserAccount");
    oobe.set_full_name("Maria Silva");
    check(kstd::streq(oobe.config().username, "maria.silva"), "oobe_v41: deriva username");
    check(oobe.next_step() && oobe.current_step() == oobe_v41::Step::Security, "oobe_v41: avanca para Security");
    oobe.set_auth_mode(oobe_v41::AuthMode::Pin);
    oobe.set_secret("482910", "482910");
    check(oobe.password_strength() >= 2u && oobe.next_step(), "oobe_v41: valida PIN e avanca para Timezone");
    check(oobe.next_step() && oobe.current_step() == oobe_v41::Step::Appearance, "oobe_v41: avanca para Appearance");
    oobe.render(fb, FB_W, FB_H);
    check(oobe.next_step() && oobe.is_completed(), "oobe_v41: conclui fluxo completo");
    oobe.wipe_secrets();
    check(oobe.config().secret[0] == '\0', "oobe_v41: wipe_secrets limpa PIN");

    // 5b) Boot Splash v4.1
    boot_splash_v41::BootSplash splash{};
    for (int s = 0; s < 6; ++s) {
        for (int t = 0; t < 15; ++t) splash.tick(16u);
        splash.render(fb, FB_W, FB_H);
        splash.advance_stage();
    }
    for (int t = 0; t < 20; ++t) splash.tick(16u);
    check(splash.is_complete() && splash.progress_percent() == 100u, "boot_splash_v41: completa 6 etapas e renderiza");

    // 5c) System Sounds v4.1
    system_sounds_v41::SystemSoundEngine snd(48000u);
    check(snd.trigger(system_sounds_v41::SoundId::Boot) && snd.active_voices() == 1u,
          "system_sounds_v41: dispara Boot");
    int16_t pcm[1024]{};
    snd.render(pcm, 512u, 2u);
    bool nonzero = false;
    for (size_t i = 0; i < 1024u; ++i) {
        if (pcm[i] != 0) { nonzero = true; break; }
    }
    check(nonzero, "system_sounds_v41: sintetiza PCM int16 nao-nulo");
    snd.set_muted(true);
    snd.render(pcm, 128u, 1u);
    bool all_muted = true;
    for (size_t i = 0; i < 128u; ++i) {
        if (pcm[i] != 0) { all_muted = false; break; }
    }
    check(all_muted, "system_sounds_v41: mute produz silencio");

    // 5d) Notifications v4.1
    notifications_v41::NotificationCenter nc{};
    uint32_t id1 = nc.push("Sistema", "Atualizacao", "GiraOS Elite v4.1 pronto.", 100u,
                           notifications_v41::Priority::Normal);
    check(id1 > 0u && nc.count() == 1u && nc.unread_count() == 1u, "notifications_v41: push e contagem ok");
    nc.set_do_not_disturb(true);
    nc.push("Rede", "Cabo conectado", "Ethernet 1 Gbps.", 200u, notifications_v41::Priority::Normal);
    check(nc.count() == 2u && nc.active_toast_count() == 0u, "notifications_v41: DND suprime toasts normais");
    nc.open_panel(300u);
    check(nc.is_panel_open() && nc.unread_count() == 0u, "notifications_v41: abrir painel marca lidas");
    check(nc.dismiss_by_id(id1, 350u, true) && nc.count() == 1u, "notifications_v41: dismiss_by_id remove item");

    // 5e) Wi-Fi QCA95xx PCIe
    wifi_qca95xx::Qca95xxPcieDriver wifi{};
    MockQcaMmio mmio_ctx{};
    wifi_qca95xx::MmioOps ops{&mmio_ctx, mock_qca_rd, mock_qca_wr};
    const uint8_t mac[6] = {0x48, 0x5D, 0x60, 0x11, 0x22, 0x33};
    check(wifi_qca95xx::Qca95xxPcieDriver::is_supported_pci(
              wifi_qca95xx::PCI_VENDOR_QUALCOMM, wifi_qca95xx::PCI_DEV_QCA9565),
          "wifi_qca95xx: reconhece PCI 168C:0036");
    check(wifi.init_pci(wifi_qca95xx::PCI_VENDOR_QUALCOMM, wifi_qca95xx::PCI_DEV_QCA9565,
                        wifi_qca95xx::SUBSYS_DELL_5558_VID, wifi_qca95xx::SUBSYS_DELL_5558_DID,
                        wifi_qca95xx::REV_DELL_5558_QCA9565, ops, mac),
          "wifi_qca95xx: init_pci Inspiron 5558 ok");
    check(mmio_ctx.writes >= 4u, "wifi_qca95xx: gravou reset/IRQ/MAC via MMIO");
    wifi.set_radio_enabled(true);

    std::free(fb);
}

int main() {
    // Inicializa KHeap para modulos do kernel (image, audio, block/RamDisk, fat32)
    constexpr size_t HEAP_BYTES = 96u * 1024u * 1024u;
    void* arena = std::malloc(HEAP_BYTES);
    if (!arena) {
        std::printf("[FAIL] sem memoria para KHeap\n");
        return 1;
    }
    kheap().init(arena, HEAP_BYTES);

    test_pbkdf2_and_local_key_vault();
    test_qoi_overflow();
    test_wav_nan_inf_silence();
    test_gpt_power_loss_and_windows_protection();
    test_v41_modules_smoke();

    std::free(arena);
    std::printf("=== v41_hardening_test: PASS=%d FAIL=%d ===\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
