#pragma once
#include "../include/boot_info.hpp"
#include "../include/efi.hpp"

// Servicos de runtime UEFI chamados em modo fisico apos ExitBootServices
// (o GiraOS Elite nunca chama SetVirtualAddressMap, entao os ponteiros seguem validos).
namespace efi_rt {
inline EFI_RUNTIME_SERVICES* get(const BootInfo& info) {
    return reinterpret_cast<EFI_RUNTIME_SERVICES*>(info.runtime_services);
}

inline bool reset(const BootInfo& info, EFI_RESET_TYPE type) {
    EFI_RUNTIME_SERVICES* rt = get(info);
    if (!rt || !rt->ResetSystem) return false;
    rt->ResetSystem(type, EFI_SUCCESS, 0, nullptr);
    return false; // so retorna se o firmware falhar
}

inline bool save_settings(const BootInfo& info, const PersistedSettings& s) {
    EFI_RUNTIME_SERVICES* rt = get(info);
    if (!rt || !rt->SetVariable) return false;
    constexpr uint32_t attrs = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
    return rt->SetVariable(giraos_settings_var_name(), &GIRAOS_VENDOR_GUID, attrs, sizeof(s), &s) == EFI_SUCCESS;
}

// [v2.6] Cria/atualiza a entrada Boot#### "GiraOS" (EFI_LOAD_OPTION pronta) e a coloca
// no BootOrder. Reinstalacoes reutilizam a entrada cuja descricao comeca com "GiraOS".
// Retorna o numero usado ou -1 (NVRAM indisponivel/recusada).
inline int add_boot_entry(const BootInfo& info, const uint8_t* opt, size_t len, bool first) {
    EFI_RUNTIME_SERVICES* rt = get(info);
    if (!rt || !rt->SetVariable || !rt->GetVariable || !opt || len < 8) return -1;
    static constexpr EFI_GUID GLOBAL = {0x8BE4DF61, 0x93CA, 0x11D2, {0xAA, 0x0D, 0x00, 0xE0, 0x98, 0x03, 0x2B, 0x8C}};
    constexpr uint32_t attrs = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
    auto name_for = [](uint16_t n, uint16_t out[9]) {
        static const char hx[] = "0123456789ABCDEF";
        out[0] = 'B'; out[1] = 'o'; out[2] = 'o'; out[3] = 't';
        for (int i = 0; i < 4; ++i) out[4 + i] = static_cast<uint16_t>(hx[(n >> ((3 - i) * 4)) & 0xF]);
        out[8] = 0;
    };
    static uint16_t order[256];
    uintptr_t osz = sizeof(order);
    uint32_t at = 0;
    size_t cnt = 0;
    if (rt->GetVariable(reinterpret_cast<const uint16_t*>(u"BootOrder"), &GLOBAL, &at, &osz, order) == EFI_SUCCESS)
        cnt = osz / 2;
    int num = -1;
    static uint8_t buf[1024];
    uint16_t nm[9];
    for (size_t i = 0; i < cnt && num < 0; ++i) {
        name_for(order[i], nm);
        uintptr_t sz = sizeof(buf);
        if (rt->GetVariable(nm, &GLOBAL, &at, &sz, buf) != EFI_SUCCESS || sz < 6 + 12) continue;
        static const char want[] = "GiraOS";
        bool m = true;
        for (int k = 0; k < 6; ++k) if (buf[6 + k * 2] != static_cast<uint8_t>(want[k]) || buf[7 + k * 2] != 0) { m = false; break; }
        if (m) num = order[i];
    }
    for (uint16_t n = 0; num < 0 && n < 0x1000; ++n) {
        name_for(n, nm);
        uintptr_t sz = sizeof(buf);
        EFI_STATUS st = rt->GetVariable(nm, &GLOBAL, &at, &sz, buf);
        if (st == EFI_NOT_FOUND) num = n;
    }
    if (num < 0) return -1;
    name_for(static_cast<uint16_t>(num), nm);
    if (rt->SetVariable(nm, &GLOBAL, attrs, len, opt) != EFI_SUCCESS) return -1;
    static uint16_t nord[257];
    size_t k = 0;
    if (first) nord[k++] = static_cast<uint16_t>(num);
    for (size_t i = 0; i < cnt; ++i) if (order[i] != num) nord[k++] = order[i];
    if (!first) nord[k++] = static_cast<uint16_t>(num);
    if (rt->SetVariable(reinterpret_cast<const uint16_t*>(u"BootOrder"), &GLOBAL, attrs, k * 2, nord) != EFI_SUCCESS) return -1;
    return num;
}
} // namespace efi_rt

