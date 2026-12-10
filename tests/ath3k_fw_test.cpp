// Teste de host do carregador ath3k (net/ath3k_fw.hpp) contra um AR3012 simulado.
// O simulado aplica o estado como o aparelho faria: patch completo -> bit 0x80; sysconfig -> 0x40;
// modo normal -> 0x0E; troca de PID registrada. Nao substitui o hardware.
#include <cstdio>
#include <cstring>
#include <vector>
#include <string>
#include "../net/ath3k_fw.hpp"

static int g_pass = 0, g_fail = 0;
#define CHECK(c, m) do { if (c) ++g_pass; else { ++g_fail; std::printf("[FAIL] %s (linha %d)\n", m, __LINE__); } } while (0)

struct FakeAr3012 {
    uint8_t state = 0x01;                 // modo inicial (nao normal), nada carregado
    uint32_t rom = 0x01020201, build = 0x10; uint8_t ref = 0;
    std::vector<uint8_t> cur;             // arquivo em recepcao
    size_t expect = 0;                    // tamanho do arquivo em curso (o teste informa)
    int files_done = 0, dnload = 0, bulks = 0, normal = 0, switched = 0;
    size_t max_bulk = 0;
    bool fail_bulk = false;
    std::vector<std::vector<uint8_t>> got;
    void finish() { got.push_back(cur); state |= files_done == 0 ? 0x80 : 0x40; ++files_done; cur.clear(); }
    static bool cin(void* c, uint8_t req, uint16_t, uint16_t, uint8_t* b, uint16_t len) {
        auto* f = static_cast<FakeAr3012*>(c);
        if (req == ath3k::REQ_GETSTATE && len == 1) { b[0] = f->state; return true; }
        if (req == ath3k::REQ_GETVERSION && len == 20) {
            std::memset(b, 0, 20);
            for (int i = 0; i < 4; ++i) { b[i] = uint8_t(f->rom >> (8 * i)); b[4 + i] = uint8_t(f->build >> (8 * i)); }
            b[12] = f->ref; return true;
        }
        return false;
    }
    static bool cout(void* c, uint8_t req, uint16_t, uint16_t, const uint8_t* b, uint16_t len) {
        auto* f = static_cast<FakeAr3012*>(c);
        if (req == ath3k::REQ_DNLOAD && len == 20) { f->cur.assign(b, b + 20); ++f->dnload; if (f->cur.size() == f->expect) f->finish(); return true; }
        if (req == ath3k::REQ_SET_NORMAL) { f->state = uint8_t((f->state & ~ath3k::MODE_MASK) | ath3k::NORMAL_MODE); ++f->normal; return true; }
        if (req == ath3k::REQ_SWITCH_PID) { ++f->switched; return true; }
        return false;
    }
    static bool bout(void* c, const uint8_t* b, uint16_t len) {
        auto* f = static_cast<FakeAr3012*>(c);
        if (f->fail_bulk) return false;
        f->cur.insert(f->cur.end(), b, b + len); ++f->bulks; if (len > f->max_bulk) f->max_bulk = len;
        if (f->cur.size() == f->expect) f->finish();
        return true;
    }
};

struct Files {
    std::string want_patch, want_cfg; std::vector<uint8_t> patch, cfg; FakeAr3012* dev = nullptr;
    std::vector<std::string> asked;
    static const uint8_t* get(void* c, const char* name, size_t* len) {
        auto* f = static_cast<Files*>(c);
        f->asked.push_back(name);
        if (f->want_patch == name && !f->patch.empty()) { f->dev->expect = f->patch.size(); *len = f->patch.size(); return f->patch.data(); }
        if (f->want_cfg == name && !f->cfg.empty()) { f->dev->expect = f->cfg.size(); *len = f->cfg.size(); return f->cfg.data(); }
        return nullptr;
    }
};

static std::vector<uint8_t> make_patch(size_t n, uint32_t rom, uint32_t build) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = uint8_t(i * 7 + 3);
    for (int i = 0; i < 4; ++i) { v[n - 8 + i] = uint8_t(rom >> (8 * i)); v[n - 4 + i] = uint8_t(build >> (8 * i)); }
    return v;
}

int main() {
    char nm[ath3k::NAME_LEN];
    ath3k::patch_name(0x01020201, nm);
    CHECK(std::strcmp(nm, "ar3k/AthrBT_0x01020201.dfu") == 0, "nome do patch");
    ath3k::syscfg_name(0x01020201, 1, nm);
    CHECK(std::strcmp(nm, "ar3k/ramps_0x01020201_40.dfu") == 0, "nome do sysconfig 40 MHz");
    ath3k::syscfg_name(0x01020201, 0, nm);
    CHECK(std::strcmp(nm, "ar3k/ramps_0x01020201_26.dfu") == 0, "nome do sysconfig 26 MHz");

    // Caminho completo: patch de 10000 bytes (3 blocos bulk) + sysconfig de 1500
    {
        FakeAr3012 d; Files f; f.dev = &d;
        f.want_patch = "ar3k/AthrBT_0x01020201.dfu"; f.want_cfg = "ar3k/ramps_0x01020201_26.dfu";
        f.patch = make_patch(10000, d.rom, d.build + 1);
        f.cfg.assign(1500, 0x5A);
        ath3k::UsbOps u{&d, FakeAr3012::cin, FakeAr3012::cout, FakeAr3012::bout};
        ath3k::FwSource src{&f, Files::get};
        ath3k::Version v;
        const ath3k::Err e = ath3k::bring_up(u, src, &v);
        CHECK(e == ath3k::Err::OK, "bring_up completo");
        CHECK(d.files_done == 2 && d.got.size() == 2 && d.got[0] == f.patch && d.got[1] == f.cfg, "patch e sysconfig chegam inteiros e na ordem");
        CHECK(d.dnload == 2 && d.max_bulk <= 4096 && d.bulks == 4, "cabecalho por controle e bulk em blocos de ate 4096");
        CHECK(d.normal == 1 && d.switched == 1, "modo normal e troca de PID");
        CHECK(v.rom == 0x01020201, "versao da ROM lida");
    }
    // Ja carregado (estado 0x80|0x40|0x0E): nao pede arquivo nem modo normal, so troca o PID
    {
        FakeAr3012 d; d.state = 0x80 | 0x40 | ath3k::NORMAL_MODE; Files f; f.dev = &d;
        ath3k::UsbOps u{&d, FakeAr3012::cin, FakeAr3012::cout, FakeAr3012::bout};
        ath3k::FwSource src{&f, Files::get};
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::OK && f.asked.empty() && d.normal == 0 && d.switched == 1,
              "aparelho ja carregado: so troca de PID");
    }
    // Patch de outra ROM e patch nao mais novo que a ROM: recusados sem enviar nada
    {
        FakeAr3012 d; Files f; f.dev = &d; f.want_patch = "ar3k/AthrBT_0x01020201.dfu";
        f.patch = make_patch(4000, 0x01020200, d.build + 1);
        ath3k::UsbOps u{&d, FakeAr3012::cin, FakeAr3012::cout, FakeAr3012::bout};
        ath3k::FwSource src{&f, Files::get};
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::PATCH_VERSION && d.dnload == 0, "patch de outra ROM recusado");
        f.patch = make_patch(4000, d.rom, d.build);
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::PATCH_VERSION && d.dnload == 0, "patch com build <= ROM recusado");
    }
    // Sem firmware, arquivo curto, falha de bulk, sem sysconfig
    {
        FakeAr3012 d; Files f; f.dev = &d;
        ath3k::UsbOps u{&d, FakeAr3012::cin, FakeAr3012::cout, FakeAr3012::bout};
        ath3k::FwSource src{&f, Files::get};
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::NO_PATCH, "sem patch: erro claro");
        f.want_patch = "ar3k/AthrBT_0x01020201.dfu"; f.patch.assign(10, 0);
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::BAD_FILE, "patch curto demais: invalido");
        f.patch = make_patch(9000, d.rom, d.build + 1); d.fail_bulk = true;
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::USB && d.switched == 0, "falha de bulk interrompe sem trocar o PID");
        d.fail_bulk = false; d.state = 0x80 | 0x01; d.cur.clear();
        CHECK(ath3k::bring_up(u, src) == ath3k::Err::NO_SYSCFG && d.switched == 0, "patch ok mas sem sysconfig: erro claro");
    }
    // Sem lado USB
    {
        ath3k::UsbOps u{}; ath3k::FwSource s{};
        CHECK(ath3k::bring_up(u, s) == ath3k::Err::USB, "sem operacoes USB: falha fechada");
    }
    std::printf("[ath3k] PASS=%d FAIL=%d\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
