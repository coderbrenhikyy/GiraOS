#include "../arch/iommu.hpp"
#include <stdio.h>

struct MockPci : pci::ConfigAccess {
    // 2 dispositivos no bus 0: dev 1 (NVMe vinculado, BM=1), dev 2 (desconhecido sem driver, BM=1)
    uint32_t regs[4][16]{};
    MockPci() {
        for (int d = 0; d < 4; ++d) regs[d][0] = 0xFFFFFFFFu;
        // dev 1: NVMe (01/08/02) com Bus Master ligado (0x0006)
        regs[1][0] = 0x12348086u; regs[1][1] = 0x00000006u; regs[1][2] = 0x01080200u;
        // dev 2: dispositivo desconhecido (FF/00/00) com Bus Master ligado (0x0006)
        regs[2][0] = 0x999910DEu; regs[2][1] = 0x00000006u; regs[2][2] = 0xFF000000u;
    }
    uint32_t read32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off) override {
        if (bus == 0 && dev < 4 && fn == 0 && (off / 4) < 16) return regs[dev][off / 4];
        return 0xFFFFFFFFu;
    }
    void write32(uint8_t bus, uint8_t dev, uint8_t fn, uint16_t off, uint32_t val) override {
        if (bus == 0 && dev < 4 && fn == 0 && (off / 4) < 16) regs[dev][off / 4] = val;
    }
};

int main() {
    MockPci pci_bus{};
    pci::cached_bus().scan_once(pci_bus, true);
    uint32_t disabled = iommu::disable_unbound_bus_master(pci_bus, [](const pci::Device& d) {
        return d.cls == 0x01 && d.subcls == 0x08; // apenas NVMe vinculado
    });
    if (disabled != 1) { printf("FAIL: esperado 1 bus-master desligado, obtido %u\n", disabled); return 1; }
    if ((pci_bus.regs[1][1] & 0x0004u) == 0) { printf("FAIL: bus-master do NVMe vinculado foi desligado!\n"); return 1; }
    if ((pci_bus.regs[2][1] & 0x0004u) != 0) { printf("FAIL: bus-master de dispositivo nao vinculado continuou ativo!\n"); return 1; }
    printf("PASS: T-32 IOMMU surface reduction ok (unbound_bm_disabled=%u, bound=%u)\n",
           iommu::state().unbound_busmaster_disabled, iommu::state().bound_devices);
    return 0;
}
