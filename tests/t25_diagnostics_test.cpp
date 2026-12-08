#include "../kernel/diagnostics.hpp"
#include <stdio.h>
#include <string.h>

namespace hal {
size_t entropy(uint8_t*, size_t) { return 0; }
uint64_t read_ticks() { return 1000; }
}

int main() {
    hid::diag().truncated_reports = 3;
    acpi::diag().rejected_tables = 2;
    hal::dma_record_error();
    auto snap = diagnostics::collect(45, 48, 1, 2);
    if (!snap.has_critical_warning || snap.pci_bars_skipped != 2 || snap.hid_truncated_reports != 3 ||
        snap.acpi_rejected_tables != 2 || snap.dma_errors < 1) {
        printf("FAIL: AuditSnapshot campos incorretos\n"); return 1;
    }
    char buf[512]{};
    diagnostics::format_summary(snap, buf, sizeof(buf));
    if (!strstr(buf, "pci_bar_skip=2") || !strstr(buf, "hid_trunc=3") || !strstr(buf, "ALERTA CRITICO")) {
        printf("FAIL: format_summary incompleto: %s\n", buf); return 1;
    }
    printf("PASS: T-25 diagnostics ok -> %s\n", buf);
    return 0;
}
