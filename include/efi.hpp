#pragma once
#include "types.hpp"

// Definicoes da especificacao UEFI 2.10 usadas pelo GiraOS Elite (bootloader,
// servicos de runtime e o "modo firmware", em que os Boot Services continuam
// ativos e o kernel usa os drivers USB/serial/rede do proprio firmware).
// O alvo *-windows garante a convencao EFIAPI (MS x64 / AAPCS64 / AAPCS).

using EFI_STATUS = uintptr_t;
using EFI_HANDLE = void*;
constexpr EFI_STATUS EFI_ERR_BIT          = static_cast<EFI_STATUS>(1) << (sizeof(EFI_STATUS) * 8 - 1);
constexpr EFI_STATUS EFI_SUCCESS          = 0;
constexpr EFI_STATUS EFI_LOAD_ERROR       = EFI_ERR_BIT | 1;
constexpr EFI_STATUS EFI_INVALID_PARAMETER = EFI_ERR_BIT | 2;
constexpr EFI_STATUS EFI_BUFFER_TOO_SMALL = EFI_ERR_BIT | 5;
constexpr EFI_STATUS EFI_NOT_READY        = EFI_ERR_BIT | 6;
constexpr EFI_STATUS EFI_NOT_FOUND        = EFI_ERR_BIT | 14;

struct EFI_GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
};

inline bool efi_guid_eq(const EFI_GUID& a, const EFI_GUID& b) {
    return a.Data1 == b.Data1 && a.Data2 == b.Data2 && a.Data3 == b.Data3 && memcmp(a.Data4, b.Data4, 8) == 0;
}

struct EFI_TABLE_HEADER {
    uint64_t Signature;
    uint32_t Revision;
    uint32_t HeaderSize;
    uint32_t CRC32;
    uint32_t Reserved;
};

struct EFI_TIME {
    uint16_t Year;
    uint8_t  Month;
    uint8_t  Day;
    uint8_t  Hour;
    uint8_t  Minute;
    uint8_t  Second;
    uint8_t  Pad1;
    uint32_t Nanosecond;
    int16_t  TimeZone;
    uint8_t  Daylight;
    uint8_t  Pad2;
};
static_assert(sizeof(EFI_TIME) == 16, "EFI_TIME");

struct EFI_MEMORY_DESCRIPTOR {
    uint32_t Type;
    uint32_t Pad;
    uint64_t PhysicalStart;
    uint64_t VirtualStart;
    uint64_t NumberOfPages;
    uint64_t Attribute;
};
static_assert(sizeof(EFI_MEMORY_DESCRIPTOR) == 40, "EFI_MEMORY_DESCRIPTOR");

enum EFI_RESET_TYPE : uint32_t {
    EfiResetCold     = 0,
    EfiResetWarm     = 1,
    EfiResetShutdown = 2
};

constexpr uint32_t EFI_VARIABLE_NON_VOLATILE       = 0x1;
constexpr uint32_t EFI_VARIABLE_BOOTSERVICE_ACCESS = 0x2;
constexpr uint32_t EFI_VARIABLE_RUNTIME_ACCESS     = 0x4;

struct EFI_RUNTIME_SERVICES {
    EFI_TABLE_HEADER Hdr;
    EFI_STATUS (*GetTime)(EFI_TIME* Time, void* Capabilities);
    void* SetTime;
    void* GetWakeupTime;
    void* SetWakeupTime;
    void* SetVirtualAddressMap;
    void* ConvertPointer;
    EFI_STATUS (*GetVariable)(const uint16_t* Name, const EFI_GUID* Vendor, uint32_t* Attributes,
                              uintptr_t* DataSize, void* Data);
    void* GetNextVariableName;
    EFI_STATUS (*SetVariable)(const uint16_t* Name, const EFI_GUID* Vendor, uint32_t Attributes,
                              uintptr_t DataSize, const void* Data);
    void* GetNextHighMonotonicCount;
    void (*ResetSystem)(EFI_RESET_TYPE Type, EFI_STATUS Status, uintptr_t DataSize, const void* Data);
};

// ---------------------------------------------------------------- console
struct EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL {
    void* Reset;
    EFI_STATUS (*OutputString)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* This, const uint16_t* String);
    void* TestString;
    void* QueryMode;
    void* SetMode;
    void* SetAttribute;
    EFI_STATUS (*ClearScreen)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* This);
    void* SetCursorPosition;
    EFI_STATUS (*EnableCursor)(EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL* This, bool Visible);
};

struct EFI_INPUT_KEY {
    uint16_t ScanCode;
    uint16_t UnicodeChar;
};

struct EFI_SIMPLE_TEXT_INPUT_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL* This, bool Extended);
    EFI_STATUS (*ReadKeyStroke)(EFI_SIMPLE_TEXT_INPUT_PROTOCOL* This, EFI_INPUT_KEY* Key);
    void* WaitForKey;
};

struct EFI_KEY_STATE {
    uint32_t KeyShiftState;
    uint8_t  KeyToggleState;
};
struct EFI_KEY_DATA {
    EFI_INPUT_KEY Key;
    EFI_KEY_STATE KeyState;
};
namespace EfiShift {
constexpr uint32_t VALID = 0x80000000u;
constexpr uint32_t R_SHIFT = 0x1, L_SHIFT = 0x2, R_CTRL = 0x4, L_CTRL = 0x8;
constexpr uint32_t R_ALT = 0x10, L_ALT = 0x20, R_LOGO = 0x40, L_LOGO = 0x80;
}

struct EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL* This, bool Extended);
    EFI_STATUS (*ReadKeyStrokeEx)(EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL* This, EFI_KEY_DATA* KeyData);
    void* WaitForKeyEx;
    void* SetState;
    void* RegisterKeyNotify;
    void* UnregisterKeyNotify;
};

struct EFI_SIMPLE_POINTER_STATE {
    int32_t RelativeMovementX;
    int32_t RelativeMovementY;
    int32_t RelativeMovementZ;
    bool    LeftButton;
    bool    RightButton;
};
struct EFI_SIMPLE_POINTER_MODE {
    uint64_t ResolutionX, ResolutionY, ResolutionZ;
    bool     LeftButton, RightButton;
};
struct EFI_SIMPLE_POINTER_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_SIMPLE_POINTER_PROTOCOL* This, bool Extended);
    EFI_STATUS (*GetState)(EFI_SIMPLE_POINTER_PROTOCOL* This, EFI_SIMPLE_POINTER_STATE* State);
    void* WaitForInput;
    EFI_SIMPLE_POINTER_MODE* Mode;
};

struct EFI_ABSOLUTE_POINTER_STATE {
    uint64_t CurrentX, CurrentY, CurrentZ;
    uint32_t ActiveButtons; // bit0 toque/esquerdo, bit1 alternativo/direito
};
struct EFI_ABSOLUTE_POINTER_MODE {
    uint64_t AbsoluteMinX, AbsoluteMinY, AbsoluteMinZ;
    uint64_t AbsoluteMaxX, AbsoluteMaxY, AbsoluteMaxZ;
    uint32_t Attributes;
};
struct EFI_ABSOLUTE_POINTER_PROTOCOL {
    EFI_STATUS (*Reset)(EFI_ABSOLUTE_POINTER_PROTOCOL* This, bool Extended);
    EFI_STATUS (*GetState)(EFI_ABSOLUTE_POINTER_PROTOCOL* This, EFI_ABSOLUTE_POINTER_STATE* State);
    void* WaitForInput;
    EFI_ABSOLUTE_POINTER_MODE* Mode;
};

// ---------------------------------------------------------------- video
struct EFI_GRAPHICS_OUTPUT_MODE_INFORMATION {
    uint32_t Version;
    uint32_t HorizontalResolution;
    uint32_t VerticalResolution;
    uint32_t PixelFormat; // 0 RGBX, 1 BGRX, 2 Bitmask, 3 BltOnly
    uint32_t PixelInformation[4];
    uint32_t PixelsPerScanLine;
};

struct EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE {
    uint32_t MaxMode;
    uint32_t Mode;
    EFI_GRAPHICS_OUTPUT_MODE_INFORMATION* Info;
    uintptr_t SizeOfInfo;
    uint64_t FrameBufferBase;
    uintptr_t FrameBufferSize;
};

struct EFI_GRAPHICS_OUTPUT_PROTOCOL {
    EFI_STATUS (*QueryMode)(EFI_GRAPHICS_OUTPUT_PROTOCOL*, uint32_t, uintptr_t*, EFI_GRAPHICS_OUTPUT_MODE_INFORMATION**);
    EFI_STATUS (*SetMode)(EFI_GRAPHICS_OUTPUT_PROTOCOL*, uint32_t);
    // BltOperation: 0 VideoFill, 1 VideoToBltBuffer, 2 BufferToVideo, 3 VideoToVideo. O pixel
    // da BltBuffer e Blue, Green, Red, Reserved: o mesmo 0xXXRRGGBB do compositor.
    EFI_STATUS (*Blt)(EFI_GRAPHICS_OUTPUT_PROTOCOL*, void* BltBuffer, uint32_t BltOperation, uintptr_t SourceX, uintptr_t SourceY,
                      uintptr_t DestinationX, uintptr_t DestinationY, uintptr_t Width, uintptr_t Height, uintptr_t Delta);
    EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE* Mode;
};

// ---------------------------------------------------------------- imagem / arquivos
struct EFI_LOADED_IMAGE_PROTOCOL {
    uint32_t   Revision;
    EFI_HANDLE ParentHandle;
    void*      SystemTable;
    EFI_HANDLE DeviceHandle;
    void*      FilePath;
    void*      Reserved;
    uint32_t   LoadOptionsSize;
    void*      LoadOptions;
    void*      ImageBase;
    uint64_t   ImageSize;
};

struct EFI_FILE_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*Open)(EFI_FILE_PROTOCOL* This, EFI_FILE_PROTOCOL** NewHandle, const uint16_t* FileName,
                       uint64_t OpenMode, uint64_t Attributes);
    EFI_STATUS (*Close)(EFI_FILE_PROTOCOL* This);
    EFI_STATUS (*Delete)(EFI_FILE_PROTOCOL* This);
    EFI_STATUS (*Read)(EFI_FILE_PROTOCOL* This, uintptr_t* BufferSize, void* Buffer);
    EFI_STATUS (*Write)(EFI_FILE_PROTOCOL* This, uintptr_t* BufferSize, const void* Buffer);
    EFI_STATUS (*GetPosition)(EFI_FILE_PROTOCOL* This, uint64_t* Position);
    EFI_STATUS (*SetPosition)(EFI_FILE_PROTOCOL* This, uint64_t Position);
    EFI_STATUS (*GetInfo)(EFI_FILE_PROTOCOL* This, const EFI_GUID* InformationType, uintptr_t* BufferSize, void* Buffer);
    EFI_STATUS (*SetInfo)(EFI_FILE_PROTOCOL* This, const EFI_GUID* InformationType, uintptr_t BufferSize, const void* Buffer);
    EFI_STATUS (*Flush)(EFI_FILE_PROTOCOL* This);
};
constexpr uint64_t EFI_FILE_MODE_READ   = 0x1;
constexpr uint64_t EFI_FILE_MODE_WRITE  = 0x2;
constexpr uint64_t EFI_FILE_MODE_CREATE = 0x8000000000000000ULL;
constexpr uint64_t EFI_FILE_DIRECTORY   = 0x10;

struct EFI_FILE_INFO {
    uint64_t Size;
    uint64_t FileSize;
    uint64_t PhysicalSize;
    EFI_TIME CreateTime;
    EFI_TIME LastAccessTime;
    EFI_TIME ModificationTime;
    uint64_t Attribute;
    uint16_t FileName[1];
};

struct EFI_SIMPLE_FILE_SYSTEM_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*OpenVolume)(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* This, EFI_FILE_PROTOCOL** Root);
};

// EFI_PCI_IO_PROTOCOL: so o necessario para ler o espaco de configuracao.
struct EFI_PCI_IO_ACCESS { void* Read; void* Write; };
struct EFI_PCI_IO_CONFIG_ACCESS {
    EFI_STATUS (*Read)(void* This, uint32_t Width, uint32_t Offset, uintptr_t Count, void* Buffer);
    void* Write;
};
struct EFI_PCI_IO_PROTOCOL {
    void* PollMem;
    void* PollIo;
    EFI_PCI_IO_ACCESS Mem;
    EFI_PCI_IO_ACCESS Io;
    EFI_PCI_IO_CONFIG_ACCESS Pci;
};

// EFI_USB_IO_PROTOCOL (UEFI 2.10 §17.2.4): usado no modo firmware para ler
// mouses HID diretamente quando o firmware nao tem driver de mouse proprio.
struct [[gnu::packed]] EFI_USB_DEVICE_REQUEST {
    uint8_t  RequestType;
    uint8_t  Request;
    uint16_t Value;
    uint16_t Index;
    uint16_t Length;
};
struct [[gnu::packed]] EFI_USB_INTERFACE_DESCRIPTOR {
    uint8_t Length, DescriptorType, InterfaceNumber, AlternateSetting, NumEndpoints;
    uint8_t InterfaceClass, InterfaceSubClass, InterfaceProtocol, Interface;
};
struct [[gnu::packed]] EFI_USB_ENDPOINT_DESCRIPTOR {
    uint8_t  Length, DescriptorType, EndpointAddress, Attributes;
    uint16_t MaxPacketSize;
    uint8_t  Interval;
};
struct [[gnu::packed]] EFI_USB_DEVICE_DESCRIPTOR {
    uint8_t  Length, DescriptorType;
    uint16_t BcdUSB;
    uint8_t  DeviceClass, DeviceSubClass, DeviceProtocol, MaxPacketSize0;
    uint16_t IdVendor, IdProduct, BcdDevice;
    uint8_t  StrManufacturer, StrProduct, StrSerialNumber, NumConfigurations;
};
using EFI_ASYNC_USB_TRANSFER_CALLBACK = EFI_STATUS (*)(void* Data, uintptr_t DataLength, void* Context, uint32_t Status);
struct EFI_USB_IO_PROTOCOL {
    EFI_STATUS (*UsbControlTransfer)(EFI_USB_IO_PROTOCOL* This, EFI_USB_DEVICE_REQUEST* Request, uint32_t Direction,
                                     uint32_t Timeout, void* Data, uintptr_t DataLength, uint32_t* Status);
    void* UsbBulkTransfer;
    EFI_STATUS (*UsbAsyncInterruptTransfer)(EFI_USB_IO_PROTOCOL* This, uint8_t DeviceEndpoint, bool IsNewTransfer,
                                            uintptr_t PollingInterval, uintptr_t DataLength,
                                            EFI_ASYNC_USB_TRANSFER_CALLBACK InterruptCallBack, void* Context);
    void* UsbSyncInterruptTransfer;
    void* UsbIsochronousTransfer;
    void* UsbAsyncIsochronousTransfer;
    EFI_STATUS (*UsbGetDeviceDescriptor)(EFI_USB_IO_PROTOCOL* This, EFI_USB_DEVICE_DESCRIPTOR* Desc);
    void* UsbGetConfigDescriptor;
    EFI_STATUS (*UsbGetInterfaceDescriptor)(EFI_USB_IO_PROTOCOL* This, EFI_USB_INTERFACE_DESCRIPTOR* Desc);
    EFI_STATUS (*UsbGetEndpointDescriptor)(EFI_USB_IO_PROTOCOL* This, uint8_t EndpointIndex, EFI_USB_ENDPOINT_DESCRIPTOR* Desc);
};

struct EFI_CONFIGURATION_TABLE {
    EFI_GUID VendorGuid;
    void*    VendorTable;
};

constexpr uint32_t EFI_LOCATE_BY_PROTOCOL = 2;
constexpr uint32_t EFI_ALLOCATE_ANY_PAGES = 0;

struct EFI_BOOT_SERVICES {
    EFI_TABLE_HEADER Hdr;
    uintptr_t (*RaiseTPL)(uintptr_t NewTpl);
    void (*RestoreTPL)(uintptr_t OldTpl);
    EFI_STATUS (*AllocatePages)(uint32_t Type, uint32_t MemoryType, uintptr_t Pages, uint64_t* Memory);
    EFI_STATUS (*FreePages)(uint64_t Memory, uintptr_t Pages);
    EFI_STATUS (*GetMemoryMap)(uintptr_t* MemoryMapSize, EFI_MEMORY_DESCRIPTOR* MemoryMap,
                               uintptr_t* MapKey, uintptr_t* DescriptorSize, uint32_t* DescriptorVersion);
    EFI_STATUS (*AllocatePool)(uint32_t PoolType, uintptr_t Size, void** Buffer);
    EFI_STATUS (*FreePool)(void* Buffer);
    void* CreateEvent;
    void* SetTimer;
    void* WaitForEvent;
    void* SignalEvent;
    void* CloseEvent;
    void* CheckEvent;
    void* InstallProtocolInterface;
    void* ReinstallProtocolInterface;
    void* UninstallProtocolInterface;
    EFI_STATUS (*HandleProtocol)(EFI_HANDLE Handle, const EFI_GUID* Protocol, void** Interface);
    void* Reserved;
    void* RegisterProtocolNotify;
    void* LocateHandle;
    void* LocateDevicePath;
    void* InstallConfigurationTable;
    void* LoadImage;
    void* StartImage;
    void* Exit;
    void* UnloadImage;
    EFI_STATUS (*ExitBootServices)(EFI_HANDLE ImageHandle, uintptr_t MapKey);
    void* GetNextMonotonicCount;
    EFI_STATUS (*Stall)(uintptr_t Microseconds);
    EFI_STATUS (*SetWatchdogTimer)(uintptr_t Timeout, uint64_t WatchdogCode, uintptr_t DataSize, uint16_t* WatchdogData);
    EFI_STATUS (*ConnectController)(EFI_HANDLE Controller, EFI_HANDLE* DriverImageHandle, void* RemainingDevicePath, bool Recursive);
    void* DisconnectController;
    EFI_STATUS (*OpenProtocol)(EFI_HANDLE Handle, const EFI_GUID* Protocol, void** Interface, EFI_HANDLE AgentHandle,
                               EFI_HANDLE ControllerHandle, uint32_t Attributes);
    EFI_STATUS (*CloseProtocol)(EFI_HANDLE Handle, const EFI_GUID* Protocol, EFI_HANDLE AgentHandle, EFI_HANDLE ControllerHandle);
    void* OpenProtocolInformation;
    void* ProtocolsPerHandle;
    EFI_STATUS (*LocateHandleBuffer)(uint32_t SearchType, const EFI_GUID* Protocol, void* SearchKey,
                                     uintptr_t* NoHandles, EFI_HANDLE** Buffer);
    EFI_STATUS (*LocateProtocol)(const EFI_GUID* Protocol, void* Registration, void** Interface);
};

struct EFI_SYSTEM_TABLE {
    EFI_TABLE_HEADER                   Hdr;
    uint16_t*                          FirmwareVendor;
    uint32_t                           FirmwareRevision;
    EFI_HANDLE                         ConsoleInHandle;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL*    ConIn;
    EFI_HANDLE                         ConsoleOutHandle;
    EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL*   ConOut;
    EFI_HANDLE                         StandardErrorHandle;
    void*                              StdErr;
    EFI_RUNTIME_SERVICES*              RuntimeServices;
    EFI_BOOT_SERVICES*                 BootServices;
    uintptr_t                          NumberOfTableEntries;
    EFI_CONFIGURATION_TABLE*           ConfigurationTable;
};

struct EFI_RNG_PROTOCOL {
    EFI_STATUS (*GetInfo)(EFI_RNG_PROTOCOL* This, uintptr_t* ListSize, EFI_GUID* List);
    EFI_STATUS (*GetRNG)(EFI_RNG_PROTOCOL* This, const EFI_GUID* Algorithm, uintptr_t Length, uint8_t* Value);
};

// EFI_SIMPLE_NETWORK_PROTOCOL (UEFI 2.10 §24.1): placa de rede do proprio
// firmware, usada no modo firmware (o driver do UEFI continua dono dela).
constexpr uint32_t EFI_OPEN_PROTOCOL_GET_PROTOCOL = 0x02;
constexpr uint32_t EFI_OPEN_PROTOCOL_EXCLUSIVE    = 0x20;
struct EFI_MAC_ADDRESS { uint8_t Addr[32]; };
struct EFI_SIMPLE_NETWORK_MODE {
    uint32_t State;                  // 0 parado, 1 iniciado, 2 inicializado
    uint32_t HwAddressSize, MediaHeaderSize, MaxPacketSize, NvRamSize, NvRamAccessSize;
    uint32_t ReceiveFilterMask, ReceiveFilterSetting, MaxMCastFilterCount, MCastFilterCount;
    EFI_MAC_ADDRESS MCastFilter[16];
    EFI_MAC_ADDRESS CurrentAddress, BroadcastAddress, PermanentAddress;
    uint8_t IfType;
    bool    MacAddressChangeable, MultipleTxSupported, MediaPresentSupported, MediaPresent;
};
struct EFI_SIMPLE_NETWORK_PROTOCOL {
    uint64_t Revision;
    EFI_STATUS (*Start)(EFI_SIMPLE_NETWORK_PROTOCOL*);
    EFI_STATUS (*Stop)(EFI_SIMPLE_NETWORK_PROTOCOL*);
    EFI_STATUS (*Initialize)(EFI_SIMPLE_NETWORK_PROTOCOL*, uintptr_t ExtraRxBufferSize, uintptr_t ExtraTxBufferSize);
    void* Reset;
    void* Shutdown;
    EFI_STATUS (*ReceiveFilters)(EFI_SIMPLE_NETWORK_PROTOCOL*, uint32_t Enable, uint32_t Disable, bool ResetMCastFilter,
                                 uintptr_t MCastFilterCnt, EFI_MAC_ADDRESS* MCastFilter);
    void* StationAddress;
    void* Statistics;
    void* MCastIpToMac;
    void* NvData;
    EFI_STATUS (*GetStatus)(EFI_SIMPLE_NETWORK_PROTOCOL*, uint32_t* InterruptStatus, void** TxBuf);
    EFI_STATUS (*Transmit)(EFI_SIMPLE_NETWORK_PROTOCOL*, uintptr_t HeaderSize, uintptr_t BufferSize, void* Buffer,
                           EFI_MAC_ADDRESS* SrcAddr, EFI_MAC_ADDRESS* DestAddr, uint16_t* Protocol);
    EFI_STATUS (*Receive)(EFI_SIMPLE_NETWORK_PROTOCOL*, uintptr_t* HeaderSize, uintptr_t* BufferSize, void* Buffer,
                          EFI_MAC_ADDRESS* SrcAddr, EFI_MAC_ADDRESS* DestAddr, uint16_t* Protocol);
    void* WaitForPacket;
    EFI_SIMPLE_NETWORK_MODE* Mode;
};
constexpr uint32_t SNP_RX_UNICAST = 0x01, SNP_RX_MULTICAST = 0x02, SNP_RX_BROADCAST = 0x04;

struct EFI_BATTERY_CHARGING_PROTOCOL {
    EFI_STATUS (*GetBatteryStatus)(EFI_BATTERY_CHARGING_PROTOCOL* This, uint32_t* StateOfCharge,
                                   uint32_t* RatedCapacity, int32_t* ChargeCurrent);
    EFI_STATUS (*ChargeBattery)(EFI_BATTERY_CHARGING_PROTOCOL* This, uint32_t MaximumCurrent,
                                uint32_t TargetStateOfCharge, void* CompletionToken);
    EFI_STATUS (*GetBatteryInformation)(EFI_BATTERY_CHARGING_PROTOCOL* This, uint32_t* StateOfCharge,
                                        int32_t* CurrentIntoBattery, uint32_t* BatteryTerminalVoltage,
                                        int32_t* BatteryTemperature, uint32_t* USBCableVoltage,
                                        uint32_t* USBCableCurrent);
};

namespace EfiGuid {
constexpr EFI_GUID RNG            = {0x3152bca5, 0xeade, 0x433d, {0x86, 0x2e, 0xc0, 0x1c, 0xdc, 0x29, 0x1f, 0x44}};
constexpr EFI_GUID GOP            = {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
constexpr EFI_GUID LOADED_IMAGE   = {0x5B1B31A1, 0x9562, 0x11d2, {0x8E, 0x3F, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
constexpr EFI_GUID SIMPLE_FS      = {0x964E5B22, 0x6459, 0x11d2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
inline constexpr EFI_GUID FILE_INFO = {0x09576e92, 0x6d3f, 0x11d2, {0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
constexpr EFI_GUID TEXT_INPUT_EX  = {0xdd9e7534, 0x7762, 0x4698, {0x8c, 0x14, 0xf5, 0x85, 0x17, 0xa6, 0x25, 0xaa}};
constexpr EFI_GUID SIMPLE_POINTER = {0x31878c87, 0x0b75, 0x11d5, {0x9a, 0x4f, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
constexpr EFI_GUID ABS_POINTER    = {0x8D59D32B, 0xC655, 0x4AE9, {0x9B, 0x15, 0xF2, 0x59, 0x04, 0x99, 0x2A, 0x43}};
constexpr EFI_GUID USB_IO         = {0x2B2F68D6, 0x0CD2, 0x44cf, {0x8E, 0x8B, 0xBB, 0xA2, 0x0B, 0x1B, 0x5B, 0x75}};
constexpr EFI_GUID SIMPLE_NETWORK = {0xA19832B9, 0xAC25, 0x11D3, {0x9A, 0x2D, 0x00, 0x90, 0x27, 0x3F, 0xC1, 0x4D}};
constexpr EFI_GUID PCI_IO         = {0x4cf5b200, 0x68b8, 0x4ca5, {0x9e, 0xec, 0xb2, 0x3e, 0x3f, 0x50, 0x02, 0x9a}};
constexpr EFI_GUID ACPI2          = {0x8868e871, 0xe4f1, 0x11d3, {0xbc, 0x22, 0x00, 0x80, 0xc7, 0x3c, 0x88, 0x81}};
constexpr EFI_GUID ACPI1          = {0xeb9d2d30, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
constexpr EFI_GUID DTB            = {0xb1b621d5, 0xf19c, 0x41a5, {0x83, 0x0b, 0xd9, 0x15, 0x2c, 0x69, 0xaa, 0xe0}};
constexpr EFI_GUID SMBIOS3        = {0xf2fd1544, 0x9794, 0x4a2c, {0x99, 0x2e, 0xe5, 0xbb, 0xcf, 0x20, 0xe3, 0x94}};
constexpr EFI_GUID SMBIOS         = {0xeb9d2d31, 0x2d88, 0x11d3, {0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d}};
constexpr EFI_GUID DEVICE_PATH    = {0x09576E91, 0x6D3F, 0x11D2, {0x8E, 0x39, 0x00, 0xA0, 0xC9, 0x69, 0x72, 0x3B}};
constexpr EFI_GUID BATTERY_CHARGING = {0x840cb643, 0x8198, 0x428a, {0xa8, 0xb3, 0xa0, 0x72, 0xce, 0x57, 0xcd, 0xb9}};
} // namespace EfiGuid

// GUID proprio do GiraOS Elite para variaveis NVRAM.
constexpr EFI_GUID GIRAOS_VENDOR_GUID = {0x7a3c1e09, 0x4b2d, 0x4f61, {0x9c, 0x11, 0x5e, 0x0c, 0x0a, 0x04, 0x20, 0x26}};
inline const uint16_t* giraos_settings_var_name() {
    return reinterpret_cast<const uint16_t*>(u"GiraOSEliteCfg");
}



