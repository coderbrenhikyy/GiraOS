// Teste de host completo da ligacao AR3012 <-> xHCI <-> linux-firmware (ar3k/) <-> btusb <-> HCI.
// Simula o ciclo real do Dell Inspiron 15 5558 (0CF3:3004 / 0CF3:E005):
//   1. Descoberta VID/PID + deteccao de modo DFU vs HCI.
//   2. Verificacao de manifesto SHA-256 (net/fw_verify.hpp): recusa ausente, nao fixado, corrompido, tamanho errado.
//   3. Upload DFU via XhciBtOps (controle 0xC0/0x40 + bulk OUT EP 0x02 DCI 4) para AthrBT e ramps.
//   4. REQ_SWITCH_PID + reenumeracao da porta USB para modo HCI (classe E0/01/01).
//   5. Configuracao dos endpoints HCI no xHCI (Interrupt IN 0x81, Bulk IN 0x82, Bulk OUT 0x02).
//   6. Sequencia HCI completa via BtUsb + bthci::Transport: Reset -> Read Local Version -> Read BD_ADDR -> READY.
//   7. Troca de pacotes ACL (envio + recebimento + remontagem fragmentada) sobre XhciBtUsbAdapter.
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "../kernel/crypto/sha2.hpp"
#include "../arch/xhci_ar3012.hpp"

namespace {

int g_pass = 0, g_fail = 0;
#define CHECK(c, m) do { if (c) { ++g_pass; } else { ++g_fail; std::printf("FAIL: %s (L%d)\n", m, __LINE__); } } while (0)

void sha256_adapter(const uint8_t* data, size_t len, uint8_t out[32]) {
    crypto::Sha256::hash(data, len, out);
}

std::string to_hex(const uint8_t h[32]) {
    static const char* H = "0123456789abcdef";
    std::string s(64, '0');
    for (int i = 0; i < 32; ++i) {
        s[2 * i]     = H[(h[i] >> 4) & 0xF];
        s[2 * i + 1] = H[h[i] & 0xF];
    }
    return s;
}

std::vector<uint8_t> make_dfu_blob(uint32_t rom, uint32_t build, size_t payload_sz, uint8_t fill) {
    std::vector<uint8_t> v(ath3k::HDR + payload_sz + 8, fill);
    auto put32 = [&](size_t o, uint32_t x) {
        v[o] = uint8_t(x); v[o + 1] = uint8_t(x >> 8);
        v[o + 2] = uint8_t(x >> 16); v[o + 3] = uint8_t(x >> 24);
    };
    put32(0, 0x30313233u); // cabecalho DFU
    put32(v.size() - 8, rom);
    put32(v.size() - 4, build);
    return v;
}

// Sistema de arquivos em memoria simulando /disco/firmware/ e /firmware/.
struct MemFs {
    std::unordered_map<std::string, std::vector<uint8_t>> files;

    void put(const std::string& path, const std::vector<uint8_t>& data) { files[path] = data; }
    void put_str(const std::string& path, const std::string& s) {
        files[path] = std::vector<uint8_t>(s.begin(), s.end());
    }

    static bool read_fn(void* ctx, const char* path, uint8_t* buf, size_t cap, size_t* out_len) {
        auto* fs = static_cast<MemFs*>(ctx);
        auto it = fs->files.find(path);
        if (it == fs->files.end()) { if (out_len) *out_len = 0; return false; }
        const auto& v = it->second;
        if (out_len) *out_len = v.size();
        if (v.size() > cap) return false;
        if (!v.empty()) std::memcpy(buf, v.data(), v.size());
        return true;
    }

    fwverify::Reader reader() { return fwverify::Reader{this, &read_fn}; }
};

// Simulador combinado de xHCI + dongle AR3012 (transicao DFU -> PID switch -> HCI).
struct FakeXhciAr3012 {
    // Estado DFU
    uint8_t  slot = 3;
    uint8_t  port = 5;
    bool     hci_mode = false;
    uint8_t  dfu_state = 0x00;
    uint32_t rom = 0x01020201u, build = 0x00000100u, ram = 0x00000200u;
    uint8_t  ref_clock = 1; // 40 MHz
    std::vector<uint8_t> rx_dfu;
    size_t   expected_patch_sz = 0, expected_syscfg_sz = 0;
    int      stage = 0; // 0 = patch, 1 = syscfg
    int      switched = 0;
    int      reenums = 0;
    bool     fail_reenum = false;

    // Endpoints configurados
    struct EpRec { uint8_t slot, dci, addr, type, interval; uint16_t mps; };
    std::vector<EpRec> configured_eps;

    // Estado HCI (pos-reenumeracao)
    std::vector<std::vector<uint8_t>> hci_events;
    size_t hci_ev_idx = 0;
    std::vector<std::vector<uint8_t>> acl_tx_log;
    std::vector<std::vector<uint8_t>> acl_rx_queue;
    size_t acl_rx_idx = 0;

    xhci::Controller::UsbInfo info() const {
        xhci::Controller::UsbInfo u{};
        u.vid = 0x0CF3u;
        u.pid = hci_mode ? 0x311Du : 0x3004u;
        u.bcd = hci_mode ? 0x0002u : 0x0001u;
        u.cls = hci_mode ? 0xE0u : 0xFFu;
        u.sub = hci_mode ? 0x01u : 0x01u;
        u.proto = 0x01u;
        u.speed = 3; // High Speed
        u.port = port;
        u.slot = slot;
        u.nif = 1;
        u.ifc[0][0] = u.cls; u.ifc[0][1] = u.sub; u.ifc[0][2] = u.proto;
        return u;
    }

    static bool control_fn(void* ctx, uint8_t sl, uint8_t rt, uint8_t req, uint16_t /*val*/,
                           uint16_t /*idx*/, uint16_t len, void* buf) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (sl != f->slot) return false;
        auto* b = static_cast<uint8_t*>(buf);

        // Modo DFU: vendor IN (0xC0) / OUT (0x40)
        if (!f->hci_mode && rt == 0xC0u) {
            if (req == ath3k::REQ_GETSTATE && len == 1) { b[0] = f->dfu_state; return true; }
            if (req == ath3k::REQ_GETVERSION && len == 20) {
                std::memset(b, 0, 20);
                auto put32 = [&](int o, uint32_t x) {
                    b[o] = uint8_t(x); b[o+1] = uint8_t(x>>8); b[o+2] = uint8_t(x>>16); b[o+3] = uint8_t(x>>24);
                };
                put32(0, f->rom); put32(4, f->build); put32(8, f->ram); b[12] = f->ref_clock;
                return true;
            }
            return false;
        }
        if (!f->hci_mode && rt == 0x40u) {
            if (req == ath3k::REQ_DNLOAD && len == ath3k::HDR) {
                f->rx_dfu.assign(b, b + len);
                return true;
            }
            if (req == ath3k::REQ_SET_NORMAL) {
                f->dfu_state = uint8_t((f->dfu_state & ~ath3k::MODE_MASK) | ath3k::NORMAL_MODE);
                return true;
            }
            if (req == ath3k::REQ_SWITCH_PID) {
                ++f->switched;
                return true;
            }
            return false;
        }

        // Modo HCI: comando HCI via EP0 Class Request (bmRequestType = 0x20, bRequest = 0)
        if (f->hci_mode && rt == 0x20u && req == 0x00u && len >= 3) {
            uint16_t op = uint16_t(b[0] | (uint16_t(b[1]) << 8));
            std::vector<uint8_t> ev;
            if (op == bt::HCI_OP_READ_LOCAL_VERSION) {
                ev = {0x0E, 12, 1, b[0], b[1], 0x00, 6, 0x00, 0x00, 0x00, 0x1D, 0x00, 0x01, 0x00};
            } else if (op == bt::HCI_OP_READ_BD_ADDR) {
                ev = {0x0E, 10, 1, b[0], b[1], 0x00, 0x65, 0x95, 0xCA, 0x58, 0x55, 0xDE};
            } else {
                ev = {0x0E, 4, 1, b[0], b[1], 0x00};
            }
            f->hci_events.push_back(std::move(ev));
            return true;
        }
        return false;
    }

    static bool config_ep_fn(void* ctx, uint8_t sl, uint8_t dci, uint8_t ep_addr,
                             uint16_t mps, uint8_t type, uint8_t interval) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (sl != f->slot || mps == 0) return false;
        f->configured_eps.push_back({sl, dci, ep_addr, type, interval, mps});
        return true;
    }

    static bool transfer_out_fn(void* ctx, uint8_t sl, uint8_t dci, const uint8_t* buf, uint16_t len) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (sl != f->slot) return false;
        if (!f->hci_mode && dci == xhci_ar3012::XhciAth3kTransport::AR3012_DFU_BULK_OUT_DCI) {
            f->rx_dfu.insert(f->rx_dfu.end(), buf, buf + len);
            if (f->stage == 0 && f->rx_dfu.size() == f->expected_patch_sz) {
                f->dfu_state |= ath3k::PATCH_UPDATE;
                f->stage = 1;
                f->rx_dfu.clear();
            } else if (f->stage == 1 && f->rx_dfu.size() == f->expected_syscfg_sz) {
                f->dfu_state |= ath3k::SYSCFG_UPDATE;
                f->stage = 2;
                f->rx_dfu.clear();
            }
            return true;
        }
        if (f->hci_mode && dci == 4) { // Bulk OUT 0x02 -> ACL
            f->acl_tx_log.emplace_back(buf, buf + len);
            return true;
        }
        return false;
    }

    static bool transfer_in_fn(void* ctx, uint8_t sl, uint8_t dci, uint8_t* buf, uint16_t len, uint16_t* got) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (got) *got = 0;
        if (sl != f->slot || !f->hci_mode) return false;
        if (dci == 3) { // Interrupt IN 0x81 -> eventos HCI
            if (f->hci_ev_idx >= f->hci_events.size()) return false;
            const auto& ev = f->hci_events[f->hci_ev_idx++];
            uint16_t n = ev.size() < len ? uint16_t(ev.size()) : len;
            std::memcpy(buf, ev.data(), n);
            if (got) *got = n;
            return true;
        }
        if (dci == 5) { // Bulk IN 0x82 -> ACL
            if (f->acl_rx_idx >= f->acl_rx_queue.size()) return false;
            const auto& pkt = f->acl_rx_queue[f->acl_rx_idx++];
            uint16_t n = pkt.size() < len ? uint16_t(pkt.size()) : len;
            std::memcpy(buf, pkt.data(), n);
            if (got) *got = n;
            return true;
        }
        return false;
    }

    static bool read_cfg_fn(void* ctx, uint8_t sl, uint8_t* out, uint16_t cap, uint16_t* got) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (sl != f->slot || !f->hci_mode) return false;
        size_t n = btusb::FakeBtUsbIo::config_descriptor(out, cap);
        if (got) *got = uint16_t(n);
        return n >= 9;
    }

    static bool reenum_fn(void* ctx, uint8_t port, uint8_t old_slot, uint32_t /*wait_ms*/, uint8_t* new_slot_out) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (f->fail_reenum || port != f->port || old_slot != f->slot || f->switched == 0) return false;
        f->hci_mode = true;
        f->slot = uint8_t(old_slot + 1);
        ++f->reenums;
        if (new_slot_out) *new_slot_out = f->slot;
        return true;
    }

    static bool get_info_fn(void* ctx, uint8_t sl, xhci::Controller::UsbInfo* out) {
        auto* f = static_cast<FakeXhciAr3012*>(ctx);
        if (sl != f->slot || !out) return false;
        *out = f->info();
        return true;
    }

    btusb::XhciBtOps bt_ops() {
        return btusb::XhciBtOps{this, &control_fn, &config_ep_fn, &transfer_in_fn, &transfer_out_fn};
    }
    xhci_ar3012::PortControlOps port_ops() {
        return xhci_ar3012::PortControlOps{this, &read_cfg_fn, &reenum_fn, &get_info_fn};
    }
};

} // namespace

int main() {
    // 1. Tabela VID/PID e deteccao DFU vs HCI
    CHECK(xhci_ar3012::is_ar3012_id(0x0CF3, 0x3004), "VID/PID Dell AR3012 0CF3:3004");
    CHECK(xhci_ar3012::is_ar3012_id(0x0CF3, 0xE005), "VID/PID Dell Wireless 1707 0CF3:E005");
    CHECK(xhci_ar3012::is_ar3012_id(0x0CF3, 0x311D), "VID/PID QCA9565 BT 0CF3:311D");
    CHECK(!xhci_ar3012::is_ar3012_id(0x8087, 0x0029), "Intel AX200 nao e AR3012");
    CHECK(xhci_ar3012::ep_addr_to_dci(0x81) == 3, "EP 0x81 -> DCI 3");
    CHECK(xhci_ar3012::ep_addr_to_dci(0x82) == 5, "EP 0x82 -> DCI 5");
    CHECK(xhci_ar3012::ep_addr_to_dci(0x02) == 4, "EP 0x02 -> DCI 4");

    // 2. Preparar blobs linux-firmware + manifest.txt com SHA-256 reais
    const auto patch_blob  = make_dfu_blob(0x01020201u, 0x00000250u, 5200, 0x5Au);
    const auto syscfg_blob = make_dfu_blob(0x01020201u, 0x00000250u, 900,  0xA5u);
    uint8_t h_patch[32]{}, h_syscfg[32]{};
    sha256_adapter(patch_blob.data(), patch_blob.size(), h_patch);
    sha256_adapter(syscfg_blob.data(), syscfg_blob.size(), h_syscfg);

    std::string manifest =
        "# GiraOS linux-firmware ar3k manifest\n" +
        to_hex(h_patch)  + "  " + std::to_string(patch_blob.size())  + "  ar3k/AthrBT_0x01020201.dfu\n" +
        to_hex(h_syscfg) + "  " + std::to_string(syscfg_blob.size()) + "  ar3k/ramps_0x01020201_40.dfu\n";

    // 3. Testes de seguranca do LinuxFirmwareSource (politica C1 P1-6)
    {
        MemFs fs;
        auto r = fs.reader();
        xhci_ar3012::LinuxFirmwareSource src;
        src.bind(&r, &sha256_adapter);
        size_t len = 0;
        CHECK(src.fetch_verified("ar3k/AthrBT_0x01020201.dfu", &len) == nullptr &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::MANIFEST_MISSING,
              "recusa sem manifest.txt");
        CHECK(src.fetch_verified("../etc/passwd", &len) == nullptr &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::BAD_NAME,
              "recusa path traversal ..");

        fs.put_str("/disco/firmware/manifest.txt", manifest);
        CHECK(src.fetch_verified("ar3k/AthrBT_0x01020201.dfu", &len) == nullptr &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::BLOB_MISSING,
              "manifesto ok mas blob ausente");
        CHECK(src.fetch_verified("ar3k/AthrBT_0x99999999.dfu", &len) == nullptr &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::ENTRY_UNPINNED,
              "blob fora do manifesto recusado (UNPINNED)");

        // Blob corrompido (1 bit alterado)
        auto corrupt = patch_blob;
        corrupt[42] ^= 0x01u;
        fs.put("/disco/firmware/ar3k/AthrBT_0x01020201.dfu", corrupt);
        CHECK(src.fetch_verified("ar3k/AthrBT_0x01020201.dfu", &len) == nullptr &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::HASH_MISMATCH,
              "blob com 1 bit corrompido recusado (HASH_MISMATCH)");

        // Blob valido no fallback /firmware/
        MemFs fs2;
        fs2.put_str("/firmware/manifest.txt", manifest);
        fs2.put("/firmware/ar3k/AthrBT_0x01020201.dfu", patch_blob);
        auto r2 = fs2.reader();
        src.bind(&r2, &sha256_adapter);
        const uint8_t* p = src.fetch_verified("ar3k/AthrBT_0x01020201.dfu", &len);
        CHECK(p != nullptr && len == patch_blob.size() &&
              src.last_status() == xhci_ar3012::LinuxFirmwareSource::LookupStatus::OK,
              "fallback /firmware/ verifica SHA-256 e entrega blob");
    }

    // 4. Fluxo completo ponta a ponta: DFU -> PID Switch -> Reenumeracao -> HCI Ready -> ACL TX/RX
    {
        MemFs fs;
        fs.put_str("/disco/firmware/manifest.txt", manifest);
        fs.put("/disco/firmware/ar3k/AthrBT_0x01020201.dfu", patch_blob);
        fs.put("/disco/firmware/ar3k/ramps_0x01020201_40.dfu", syscfg_blob);
        auto r = fs.reader();
        xhci_ar3012::LinuxFirmwareSource fw_src;
        fw_src.bind(&r, &sha256_adapter);

        FakeXhciAr3012 hw;
        hw.expected_patch_sz = patch_blob.size();
        hw.expected_syscfg_sz = syscfg_blob.size();

        auto init_info = hw.info();
        CHECK(xhci_ar3012::needs_dfu_load(init_info), "AR3012 inicial em modo DFU");

        btdet::Controller det{};
        btusb::BtUsb bt_usb{};
        bthci::Transport hci_tp{};
        xhci_ar3012::Ar3012Bringup bringup{};

        auto rep = bringup.run(init_info, hw.bt_ops(), hw.port_ops(), fw_src, det, bt_usb, hci_tp);
        CHECK(rep.status == xhci_ar3012::BringupStatus::OK, "bringup AR3012 ponta a ponta OK");
        CHECK(rep.dfu_performed && hw.switched == 1 && hw.reenums == 1, "DFU + PID switch + reenumeracao executados");
        CHECK(fw_src.blobs_verified() == 2, "ambos os blobs (AthrBT + ramps) verificados por SHA-256");
        CHECK(rep.hci_slot == 4 && rep.pid == 0x311Du, "novo slot e PID pos-reenumeracao");
        CHECK(rep.endpoints.evt_in.addr == 0x81 && rep.endpoints.acl_in.addr == 0x82 && rep.endpoints.acl_out.addr == 0x02,
              "endpoints HCI parseados e configurados");
        CHECK(hw.configured_eps.size() == 4, "1 EP DFU + 3 EPs HCI configurados no xHCI");

        // Bombear bthci::Transport: Reset -> Read Local Version -> Read BD_ADDR -> READY
        for (int i = 0; i < 6 && !hci_tp.ready(); ++i) CHECK(hci_tp.pump(), "hci pump ok");
        CHECK(hci_tp.ready(), "bthci::Transport chegou em READY");
        CHECK(det.has_addr && det.bd_addr[5] == 0xDE && det.bd_addr[0] == 0x65, "BD_ADDR lido via xHCI");

        // Envio e recebimento de pacote ACL via BtUsb -> XhciBtUsbAdapter
        const uint8_t l2cap_payload[8] = {0x04, 0x00, 0x40, 0x00, 0xDE, 0xAD, 0xBE, 0xEF};
        CHECK(bt_usb.send_acl(0x000Bu, 2, 0, l2cap_payload, sizeof(l2cap_payload)), "ACL TX via xHCI bulk OUT");
        CHECK(hw.acl_tx_log.size() == 1 && hw.acl_tx_log[0].size() == 12, "ACL TX gravado no bulk OUT (4+8 bytes)");

        // Enfileira pacote ACL fragmentado em 2 partes no bulk IN para testar remontagem
        uint8_t frag1[10]{}, frag2[8]{};
        size_t n1 = bt::build_acl_packet(0x000Bu, 2, 0, l2cap_payload, 6, frag1, sizeof(frag1));
        size_t n2 = bt::build_acl_packet(0x000Bu, 1, 0, l2cap_payload + 6, 2, frag2, sizeof(frag2));
        hw.acl_rx_queue.emplace_back(frag1, frag1 + n1);
        hw.acl_rx_queue.emplace_back(frag2, frag2 + n2);

        uint16_t rx_h = 0, rx_len = 0;
        const uint8_t* rx_ptr = nullptr;
        CHECK(!bt_usb.recv_acl(&rx_h, &rx_ptr, &rx_len) && bt_usb.reasm_active(), "1o fragmento ACL aguardando continuacao");
        CHECK(bt_usb.recv_acl(&rx_h, &rx_ptr, &rx_len) && rx_h == 0x000Bu && rx_len == 8 &&
              std::memcmp(rx_ptr, l2cap_payload, 8) == 0, "2o fragmento ACL completou remontagem via xHCI bulk IN");
    }

    // 5. Falha de reenumeracao retorna erro explicito sem marcar READY
    {
        MemFs fs;
        fs.put_str("/disco/firmware/manifest.txt", manifest);
        fs.put("/disco/firmware/ar3k/AthrBT_0x01020201.dfu", patch_blob);
        fs.put("/disco/firmware/ar3k/ramps_0x01020201_40.dfu", syscfg_blob);
        auto r = fs.reader();
        xhci_ar3012::LinuxFirmwareSource fw_src;
        fw_src.bind(&r, &sha256_adapter);

        FakeXhciAr3012 hw;
        hw.expected_patch_sz = patch_blob.size();
        hw.expected_syscfg_sz = syscfg_blob.size();
        hw.fail_reenum = true;

        btdet::Controller det{};
        btusb::BtUsb bt_usb{};
        bthci::Transport hci_tp{};
        xhci_ar3012::Ar3012Bringup bringup{};

        auto rep = bringup.run(hw.info(), hw.bt_ops(), hw.port_ops(), fw_src, det, bt_usb, hci_tp);
        CHECK(rep.status == xhci_ar3012::BringupStatus::REENUM_FAILED && !hci_tp.ready(),
              "falha na reenumeracao reportada sem falsificar READY");
    }

    // 6. Dispositivo ja em modo HCI pula DFU e sobe direto
    {
        MemFs fs;
        auto r = fs.reader();
        xhci_ar3012::LinuxFirmwareSource fw_src;
        fw_src.bind(&r, &sha256_adapter);

        FakeXhciAr3012 hw;
        hw.hci_mode = true;
        CHECK(!xhci_ar3012::needs_dfu_load(hw.info()), "AR3012 ja em modo HCI pula DFU");

        btdet::Controller det{};
        btusb::BtUsb bt_usb{};
        bthci::Transport hci_tp{};
        xhci_ar3012::Ar3012Bringup bringup{};

        auto rep = bringup.run(hw.info(), hw.bt_ops(), hw.port_ops(), fw_src, det, bt_usb, hci_tp);
        CHECK(rep.status == xhci_ar3012::BringupStatus::OK && !rep.dfu_performed,
              "bringup direto em modo HCI sem reenviar firmware");
    }

    std::printf("[xhci_ar3012] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
