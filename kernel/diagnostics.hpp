#pragma once
// GiraOS Elite v2.4 (T-25) — Diagnostico visivel centralizado para kernel_status e comando audit.
// Expoe: slots livres/esgotados, BARs PCI nao mapeadas (g_extra_skipped), truncamentos HID,
// tabelas ACPI rejeitadas, forca/recusas de entropia, erros DMA e violacoes de heap em ISR.
#include "../include/types.hpp"
#include "../arch/hal.hpp"
#include "../arch/acpi.hpp"
#include "../arch/hid.hpp"
#include "heap.hpp"
#include "crypto/random.hpp"

namespace diagnostics {

struct AuditSnapshot {
    uint32_t thread_slots_free = 0;
    uint32_t thread_slots_total = 48;
    uint64_t thread_slots_exhausted = 0;
    uint32_t pci_bars_skipped = 0;
    uint64_t hid_truncated_reports = 0;
    uint64_t hid_rejected_fields = 0;
    uint64_t acpi_rejected_tables = 0;
    uint64_t acpi_rejected_rsdp = 0;
    uint64_t dma_errors = 0;
    uint64_t heap_isr_violations = 0;
    uint64_t rng_health_failures = 0;
    uint64_t rng_weak_refusals = 0;
    const char* rng_status = "desconhecido";
    bool     has_critical_warning = false;
};

inline AuditSnapshot collect(uint32_t slots_free = 48, uint32_t slots_total = 48,
                             uint64_t slots_exhausted = 0, uint32_t pci_bars_skipped = 0) {
    AuditSnapshot s{};
    s.thread_slots_free      = slots_free;
    s.thread_slots_total     = slots_total;
    s.thread_slots_exhausted = slots_exhausted;
    s.pci_bars_skipped       = pci_bars_skipped;
    s.hid_truncated_reports  = hid::diag().truncated_reports;
    s.hid_rejected_fields    = hid::diag().rejected_fields;
    s.acpi_rejected_tables   = acpi::diag().rejected_tables;
    s.acpi_rejected_rsdp     = acpi::diag().rejected_rsdp;
    s.dma_errors             = hal::dma_stats().errors;
    s.heap_isr_violations    = kheap().isr_violations();
    s.rng_health_failures    = crypto::rng().health_failures();
    s.rng_weak_refusals      = crypto::rng().weak_refusals();
    s.rng_status             = crypto::rng().status();
    s.has_critical_warning   = (s.pci_bars_skipped > 0) || (s.dma_errors > 0) ||
                               (s.heap_isr_violations > 0) || (s.rng_health_failures > 0);
    return s;
}

inline void format_summary(const AuditSnapshot& s, char* out, size_t cap) {
    if (!out || cap < 64) return;
    out[0] = '\0';
    kstd::strcat_safe(out, "slots=", cap); kstd::cat_u64(out, s.thread_slots_free, cap);
    kstd::strcat_safe(out, "/", cap);      kstd::cat_u64(out, s.thread_slots_total, cap);
    kstd::strcat_safe(out, " exh=", cap);  kstd::cat_u64(out, s.thread_slots_exhausted, cap);
    kstd::strcat_safe(out, " | pci_bar_skip=", cap); kstd::cat_u64(out, s.pci_bars_skipped, cap);
    kstd::strcat_safe(out, " | hid_trunc=", cap);    kstd::cat_u64(out, s.hid_truncated_reports, cap);
    kstd::strcat_safe(out, " | acpi_rej=", cap);     kstd::cat_u64(out, s.acpi_rejected_tables, cap);
    kstd::strcat_safe(out, " | dma_err=", cap);      kstd::cat_u64(out, s.dma_errors, cap);
    kstd::strcat_safe(out, " | heap_isr=", cap);     kstd::cat_u64(out, s.heap_isr_violations, cap);
    kstd::strcat_safe(out, " | rng=", cap);          kstd::strcat_safe(out, s.rng_status, cap);
    if (s.pci_bars_skipped > 0) {
        kstd::strcat_safe(out, " [ALERTA CRITICO: BARs PCI sem mapa MMIO]", cap);
    }
}

} // namespace diagnostics
