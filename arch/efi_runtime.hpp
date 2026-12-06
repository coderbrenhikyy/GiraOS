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
} // namespace efi_rt

