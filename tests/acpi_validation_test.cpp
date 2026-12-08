#include "../arch/acpi.hpp"
extern "C" int printf(const char*, ...);

static void wr32(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }
static void wr64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); }
static void fix_checksum(uint8_t* p, uint32_t len, uint32_t csum_off) {
    p[csum_off] = 0;
    uint8_t s = 0;
    for (uint32_t i = 0; i < len; ++i) s = static_cast<uint8_t>(s + p[i]);
    p[csum_off] = static_cast<uint8_t>(0 - s);
}

int main() {
    alignas(16) uint8_t mem[4096]{};
    uint64_t base = reinterpret_cast<uint64_t>(mem);
    acpi::set_mapped_bounds(base, base + sizeof(mem));
    acpi::diag().rejected_tables = acpi::diag().rejected_rsdp = acpi::diag().rejected_sdt = 0;

    // Monta RSDP v2 em mem+0, XSDT em mem+64, 4 tabelas em mem+256..mem+640
    uint8_t* rsdp = mem + 0;
    uint8_t* xsdt = mem + 64;
    uint8_t* t_ok = mem + 256;
    uint8_t* t_badcsum = mem + 384;
    uint8_t* t_len0 = mem + 512;
    uint8_t* t_huge = mem + 640;

    // Tabela valida "APIC"
    memcpy(t_ok, "APIC", 4);
    wr32(t_ok + 4, 44);
    fix_checksum(t_ok, 44, 9);

    // Tabela com checksum errado "FACP"
    memcpy(t_badcsum, "FACP", 4);
    wr32(t_badcsum + 4, 44);
    t_badcsum[9] = 0x55; // checksum invalido

    // Tabela com length=0
    memcpy(t_len0, "MCFG", 4);
    wr32(t_len0 + 4, 0);

    // Tabela com length enorme (0x7FFFFFFF)
    memcpy(t_huge, "HPET", 4);
    wr32(t_huge + 4, 0x7FFFFFFFu);

    // XSDT com 5 entradas: t_badcsum, t_len0, t_huge, ponteiro fora da faixa, t_ok
    memcpy(xsdt, "XSDT", 4);
    uint32_t xlen = 36 + 5 * 8;
    wr32(xsdt + 4, xlen);
    wr64(xsdt + 36 + 0, reinterpret_cast<uint64_t>(t_badcsum));
    wr64(xsdt + 36 + 8, reinterpret_cast<uint64_t>(t_len0));
    wr64(xsdt + 36 + 16, reinterpret_cast<uint64_t>(t_huge));
    wr64(xsdt + 36 + 24, base + sizeof(mem) + 0x10000ULL); // fora da faixa mapeada!
    wr64(xsdt + 36 + 32, reinterpret_cast<uint64_t>(t_ok));
    fix_checksum(xsdt, xlen, 9);

    // RSDP v2 valido
    memcpy(rsdp, "RSD PTR ", 8);
    rsdp[15] = 2;
    wr32(rsdp + 20, 36);
    wr64(rsdp + 24, reinterpret_cast<uint64_t>(xsdt));
    fix_checksum(rsdp, 20, 8);
    fix_checksum(rsdp, 36, 32);

    // 1. find_table("APIC") deve ignorar as 4 invalidas e achar t_ok
    const uint8_t* found = acpi::find_table(base, "APIC");
    if (found != t_ok) { printf("FAIL: APIC valida nao encontrada\n"); return 1; }
    if (acpi::diag().rejected_tables != 4) {
        printf("FAIL: esperado 4 tabelas rejeitadas, obtido %llu\n", (unsigned long long)acpi::diag().rejected_tables);
        return 1;
    }
    if (acpi::find_table(base, "FACP") != nullptr) { printf("FAIL: FACP com checksum ruim aceita!\n"); return 1; }
    if (acpi::find_table(base, "MCFG") != nullptr) { printf("FAIL: MCFG com length=0 aceita!\n"); return 1; }
    if (acpi::find_table(base, "HPET") != nullptr) { printf("FAIL: HPET com length enorme aceita!\n"); return 1; }

    // 2. RSDP v2 com checksum estendido corrompido deve falhar
    rsdp[32] ^= 1;
    if (acpi::find_table(base, "APIC") != nullptr) { printf("FAIL: RSDP v2 corrompido aceito!\n"); return 1; }
    rsdp[32] ^= 1;

    // 3. XSDT com checksum corrompido deve falhar
    xsdt[9] ^= 1;
    if (acpi::find_table(base, "APIC") != nullptr) { printf("FAIL: XSDT corrompida aceita!\n"); return 1; }

    acpi::set_mapped_bounds(0, ~0ULL);
    printf("PASS: T-12 ACPI checksum/bounds validation ok (rejected_tables=%llu, rejected_rsdp=%llu, rejected_sdt=%llu)\n",
           (unsigned long long)acpi::diag().rejected_tables,
           (unsigned long long)acpi::diag().rejected_rsdp,
           (unsigned long long)acpi::diag().rejected_sdt);
    return 0;
}
