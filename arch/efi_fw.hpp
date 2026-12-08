#pragma once
// GiraOS Elite v1.0 — "modo firmware": os Boot Services do UEFI continuam
// ativos e o kernel usa os drivers do proprio firmware para teclado/mouse USB,
// toque (Absolute Pointer) e gravacao no volume de boot. E o que torna o
// sistema utilizavel em Raspberry Pi 4/5 (firmware UEFI da comunidade),
// placas ARM com U-Boot/EFI e notebooks sem controlador PS/2.
//
// O teclado do firmware entrega caracteres ja traduzidos (layout US do EDK2).
// Para manter ABNT2 e teclas mortas, cada caractere US e convertido de volta
// na posicao fisica (scancode set 1) e passa pelo mesmo Ps2KeyboardDecoder
// usado pelo driver PS/2 nativo.
#include "hal.hpp"
#include "ps2_keyboard.hpp"
#include "../include/efi.hpp"
#include "input_map.hpp"

namespace fw {

struct State {
    EFI_SYSTEM_TABLE*                  st = nullptr;
    EFI_BOOT_SERVICES*                 bs = nullptr;
    EFI_SIMPLE_TEXT_INPUT_EX_PROTOCOL* kex = nullptr;
    EFI_SIMPLE_TEXT_INPUT_PROTOCOL*    kin = nullptr;
    static constexpr int MAXP = 6;
    EFI_SIMPLE_POINTER_PROTOCOL*       ptr[MAXP] = {};
    EFI_ABSOLUTE_POINTER_PROTOCOL*     abs[MAXP] = {};
    int                                nptr = 0, nabs = 0, nhid = 0;
    EFI_HANDLE                         boot_dev = nullptr;
    uint8_t                            abs_buttons = 0;
    uint64_t                           last_poll = 0;
    char                               desc[112] = "";
    char                               diag[160] = "";   // um codigo por interface USB HID (serial)
    EFI_GRAPHICS_OUTPUT_PROTOCOL*      blt_gop = nullptr; // video so por Blt (virtio-gpu)
};

// Relatorios de mouse HID (boot protocol) entregues pela transferencia de
// interrupcao assincrona do firmware. O callback roda em TPL_CALLBACK (timer
// do firmware) e so escreve no anel; o kernel consome em poll().
// Anel SPSC com semantica acquire/release (v1.8: corrige reordenacao em ARM64/RISC-V).
struct HidRing {
    static constexpr uint32_t CAP = 64;
    struct Rep { int16_t dx, dy; int8_t wheel; uint8_t buttons; };
    Rep r[CAP];
    uint32_t head = 0, tail = 0;
};
inline HidRing& hid_ring() {
    static constinit HidRing h{};
    return h;
}
inline EFI_STATUS hid_mouse_cb(void* data, uintptr_t len, void*, uint32_t status) {
    if (status != 0 || !data || len < 3) return EFI_SUCCESS;
    const auto* b = static_cast<const uint8_t*>(data);
    HidRing& h = hid_ring();
    uint32_t t = __atomic_load_n(&h.tail, __ATOMIC_RELAXED);
    uint32_t n = (t + 1) % HidRing::CAP;
    if (n == __atomic_load_n(&h.head, __ATOMIC_ACQUIRE)) return EFI_SUCCESS; // cheio: descarta
    h.r[t] = {static_cast<int8_t>(b[1]), static_cast<int8_t>(b[2]), len >= 4 ? static_cast<int8_t>(b[3]) : static_cast<int8_t>(0), static_cast<uint8_t>(b[0] & 7)};
    __atomic_store_n(&h.tail, n, __ATOMIC_RELEASE);
    return EFI_SUCCESS;
}

inline State& state() {
    static constinit State s{};
    return s;
}

// Dispositivos HID genericos (controles, telas de toque, tablets/mouses fora
// do protocolo boot): descritor de relatorio interpretado por hid::parse.
struct HidDev {
    static constexpr int RN = 16, RL = 512; // [T-15] ate 512 B
    EFI_USB_IO_PROTOCOL* io = nullptr;
    hid::Device desc{};
    uint8_t rep[RN][RL]{};
    uint16_t rlen[RN]{};
    uint32_t head = 0, tail = 0;
    hid::PadState pad{};
    hid::TouchState touch{};
    hid::PointerState ptr{};
    inmap::PadMapper map{};
    inmap::TouchGestures gest{};
};
struct HidDevs { static constexpr int MAX = 4; HidDev d[MAX]{}; int n = 0; };
inline HidDevs& hid_devs() { static constinit HidDevs h{}; return h; }
inline EFI_STATUS hid_generic_cb(void* data, uintptr_t len, void* ctx, uint32_t status) {
    auto* dv = static_cast<HidDev*>(ctx);
    if (status != 0 || !data || !len || !dv) return EFI_SUCCESS;
    uint32_t t = __atomic_load_n(&dv->tail, __ATOMIC_RELAXED);
    uint32_t n = (t + 1) % HidDev::RN;
    if (n == __atomic_load_n(&dv->head, __ATOMIC_ACQUIRE)) return EFI_SUCCESS;
    uintptr_t l = len;
    if (l > static_cast<uintptr_t>(HidDev::RL)) {
        l = static_cast<uintptr_t>(HidDev::RL);
        __atomic_fetch_add(&hid::diag().truncated_reports, 1ULL, __ATOMIC_RELAXED);
    }
    const auto* b = static_cast<const uint8_t*>(data);
    for (uintptr_t i = 0; i < l; ++i) dv->rep[t][i] = b[i];
    dv->rlen[t] = static_cast<uint16_t>(l);
    __atomic_store_n(&dv->tail, n, __ATOMIC_RELEASE);
    return EFI_SUCCESS;
}

inline bool active() { return state().bs != nullptr; }

inline void init(const BootInfo& info) {
    State& s = state();
    if (info.boot_mode != BootMode::FIRMWARE || !info.efi_system_table) return;
    s.st = reinterpret_cast<EFI_SYSTEM_TABLE*>(static_cast<uintptr_t>(info.efi_system_table));
    s.bs = s.st->BootServices;
    // v1.9: /disco vive na particao de dados quando ela existe (dados=<GUID> no giraos.cfg).
    s.boot_dev = reinterpret_cast<EFI_HANDLE>(static_cast<uintptr_t>(info.efi_data_device ? info.efi_data_device : info.efi_boot_device));
    s.blt_gop = reinterpret_cast<EFI_GRAPHICS_OUTPUT_PROTOCOL*>(static_cast<uintptr_t>(info.fb.blt_gop));
    EFI_HANDLE in = s.st->ConsoleInHandle;
    s.kin = s.st->ConIn;
    if (in) s.bs->HandleProtocol(in, &EfiGuid::TEXT_INPUT_EX, reinterpret_cast<void**>(&s.kex));

    // O ConSplitter do EDK2 so agrega mouses listados na variavel ConIn; um
    // mouse USB comum fica de fora. Conecta os controladores (USB) e consulta
    // TODOS os dispositivos apontadores diretamente.
    uintptr_t n = 0;
    EFI_HANDLE* hs = nullptr;
    if (s.bs->ConnectController) {
        if (s.bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::USB_IO, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
            for (uintptr_t i = 0; i < n; ++i) s.bs->ConnectController(hs[i], nullptr, nullptr, true);
            s.bs->FreePool(hs);
        }
    }
    n = 0; hs = nullptr;
    if (s.bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::SIMPLE_POINTER, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
        for (uintptr_t i = 0; i < n && s.nptr < State::MAXP; ++i) {
            EFI_SIMPLE_POINTER_PROTOCOL* p = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::SIMPLE_POINTER, reinterpret_cast<void**>(&p)) == EFI_SUCCESS && p) {
                if (p->Reset) p->Reset(p, false);
                s.ptr[s.nptr++] = p;
            }
        }
        s.bs->FreePool(hs);
    }
    n = 0; hs = nullptr;
    if (s.bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::ABS_POINTER, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
        for (uintptr_t i = 0; i < n && s.nabs < State::MAXP; ++i) {
            EFI_ABSOLUTE_POINTER_PROTOCOL* p = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::ABS_POINTER, reinterpret_cast<void**>(&p)) == EFI_SUCCESS && p) {
                if (p->Reset) p->Reset(p, false);
                s.abs[s.nabs++] = p;
            }
        }
        s.bs->FreePool(hs);
    }
    // Mouses USB HID sem driver do firmware: SET_PROTOCOL(boot) + interrupcao assincrona.
    n = 0; hs = nullptr;
    if (s.bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::USB_IO, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
        for (uintptr_t i = 0; i < n && s.nhid < 4; ++i) {
            void* already = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::SIMPLE_POINTER, &already) == EFI_SUCCESS && already) continue; // firmware ja cuida
            EFI_USB_IO_PROTOCOL* io = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::USB_IO, reinterpret_cast<void**>(&io)) != EFI_SUCCESS || !io) continue;
            EFI_USB_INTERFACE_DESCRIPTOR ifd{};
            if (io->UsbGetInterfaceDescriptor(io, &ifd) != EFI_SUCCESS) continue;
            if (ifd.InterfaceClass != 3 || ifd.InterfaceSubClass != 1 || ifd.InterfaceProtocol != 2) continue; // HID boot mouse
            uint8_t ep = 0; uint8_t interval = 10; uint16_t mps = 8;
            for (uint8_t e = 0; e < ifd.NumEndpoints; ++e) {
                EFI_USB_ENDPOINT_DESCRIPTOR epd{};
                if (io->UsbGetEndpointDescriptor(io, e, &epd) != EFI_SUCCESS) continue;
                if ((epd.EndpointAddress & 0x80) && (epd.Attributes & 3) == 3) { ep = epd.EndpointAddress; interval = epd.Interval ? epd.Interval : 10; mps = epd.MaxPacketSize; break; }
            }
            if (!ep) continue;
            uint32_t ust = 0;
            EFI_USB_DEVICE_REQUEST rq{0x21, 0x0B, 0, ifd.InterfaceNumber, 0}; // SET_PROTOCOL boot
            io->UsbControlTransfer(io, &rq, 2 /* sem dados */, 100, nullptr, 0, &ust);
            EFI_USB_DEVICE_REQUEST idle{0x21, 0x0A, 0, ifd.InterfaceNumber, 0}; // SET_IDLE 0
            io->UsbControlTransfer(io, &idle, 2, 100, nullptr, 0, &ust);
            uintptr_t len = mps < 3 ? 3 : (mps > 8 ? 8 : mps);
            if (io->UsbAsyncInterruptTransfer(io, ep, true, interval, len, hid_mouse_cb, nullptr) == EFI_SUCCESS) ++s.nhid;
        }
        s.bs->FreePool(hs);
    }
    // HID genericos: controles (com fio ou receptor sem fio), toque, tablets
    n = 0; hs = nullptr;
    HidDevs& hd = hid_devs();
    int pads = 0, touches = 0, tablets = 0, mice = 0;
    if (s.bs->LocateHandleBuffer(EFI_LOCATE_BY_PROTOCOL, &EfiGuid::USB_IO, nullptr, &n, &hs) == EFI_SUCCESS && hs) {
        for (uintptr_t i = 0; i < n && hd.n < HidDevs::MAX; ++i) {
            EFI_USB_IO_PROTOCOL* io = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::USB_IO, reinterpret_cast<void**>(&io)) != EFI_SUCCESS || !io) continue;
            EFI_USB_INTERFACE_DESCRIPTOR ifd{};
            if (io->UsbGetInterfaceDescriptor(io, &ifd) != EFI_SUCCESS || ifd.InterfaceClass != 3) continue;
            // Diagnostico: "s<sub>p<proto>:<resultado>" por interface HID.
            char tag[24];
            {
                char* t = tag;
                *t++ = 's'; *t++ = static_cast<char>('0' + (ifd.InterfaceSubClass % 10));
                *t++ = 'p'; *t++ = static_cast<char>('0' + (ifd.InterfaceProtocol % 10));
                *t++ = ':'; *t = 0;
            }
            auto note = [&](const char* r) {
                if (s.diag[0]) kstd::strcat_safe(s.diag, " ", sizeof(s.diag));
                kstd::strcat_safe(s.diag, tag, sizeof(s.diag));
                kstd::strcat_safe(s.diag, r, sizeof(s.diag));
            };
            void* already = nullptr;
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::SIMPLE_POINTER, &already) == EFI_SUCCESS && already) { note("fw-rel"); continue; }
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::ABS_POINTER, &already) == EFI_SUCCESS && already) { note("fw-abs"); continue; }
            if (s.bs->HandleProtocol(hs[i], &EfiGuid::TEXT_INPUT_EX, &already) == EFI_SUCCESS && already) { note("fw-tecl"); continue; }
            if (ifd.InterfaceSubClass == 1 && (ifd.InterfaceProtocol == 1 || ifd.InterfaceProtocol == 2)) { note("boot"); continue; }   // boot: ja tratados
            static uint8_t rd[1024];
            for (auto& b : rd) b = 0;
            uint32_t ust = 0;
            // GET_DESCRIPTOR(Report). O UsbBus do EDK2 devolve EFI_DEVICE_ERROR
            // quando o dispositivo entrega menos bytes que o pedido (pacote
            // curto), entao todo pedido usa o tamanho exato: primeiro os 9
            // bytes da configuracao (wTotalLength), depois a configuracao
            // inteira, onde o descritor HID (0x21) da interface informa o
            // tamanho do descritor de relatorio.
            uint16_t want = 0;
            {
                static uint8_t cfg[1024];
                EFI_USB_DEVICE_REQUEST gh{0x80, 0x06, 0x0200, 0, 9};
                uint16_t tot = 0;
                if (io->UsbControlTransfer(io, &gh, 0, 200, cfg, 9, &ust) == EFI_SUCCESS && cfg[1] == 2)
                    tot = static_cast<uint16_t>(cfg[2] | (cfg[3] << 8));
                if (tot > sizeof(cfg)) tot = 0;   // configuracao grande demais: desiste do tamanho exato
                EFI_USB_DEVICE_REQUEST gc{0x80, 0x06, 0x0200, 0, tot};
                if (tot >= 9 && io->UsbControlTransfer(io, &gc, 0, 200, cfg, tot, &ust) == EFI_SUCCESS) {
                    bool in_if = false;
                    for (uint16_t o = 0; o + 2 <= tot && cfg[o] >= 2; o = static_cast<uint16_t>(o + cfg[o])) {
                        if (cfg[o + 1] == 4 && o + 3 < tot) in_if = cfg[o + 2] == ifd.InterfaceNumber;
                        if (in_if && cfg[o + 1] == 0x21 && cfg[o] >= 9 && o + 8 < tot && cfg[o + 6] == 0x22) {
                            uint16_t l = static_cast<uint16_t>(cfg[o + 7] | (cfg[o + 8] << 8));
                            if (l > 0 && l <= sizeof(rd)) want = l;
                            break;
                        }
                    }
                }
            }
            if (!want) want = sizeof(rd);   // ultimo recurso: firmwares que aceitam pacote curto
            EFI_USB_DEVICE_REQUEST gd{0x81, 0x06, 0x2200, ifd.InterfaceNumber, want};
            EFI_STATUS gst = io->UsbControlTransfer(io, &gd, 0 /* entrada */, 200, rd, want, &ust);
            if (gst != EFI_SUCCESS) {
                char e[40] = "desc!";
                char h[20];
                kstd::u64_to_hex(static_cast<uint64_t>(gst) & 0xFF, h); kstd::strcat_safe(e, h, sizeof(e));
                kstd::strcat_safe(e, "/", sizeof(e));
                kstd::u64_to_hex(ust, h); kstd::strcat_safe(e, h, sizeof(e));
                kstd::strcat_safe(e, "/", sizeof(e));
                kstd::u64_to_hex(want, h); kstd::strcat_safe(e, h, sizeof(e));
                note(e);
                continue;
            }
            size_t rl = want;
            if (want == sizeof(rd)) while (rl > 0 && rd[rl - 1] == 0) --rl;   // pedido sem tamanho exato: o firmware nao informa o lido
            HidDev& dv = hd.d[hd.n];
            if (!hid::parse(rd, rl, dv.desc)) { note("parse!"); dv = HidDev{}; continue; }
            if (dv.desc.kind == hid::Kind::KEYBOARD) { note("tecl"); dv = HidDev{}; continue; }
            uint8_t ep = 0, interval = 8; uint16_t mps = 8;
            for (uint8_t e = 0; e < ifd.NumEndpoints; ++e) {
                EFI_USB_ENDPOINT_DESCRIPTOR epd{};
                if (io->UsbGetEndpointDescriptor(io, e, &epd) != EFI_SUCCESS) continue;
                if ((epd.EndpointAddress & 0x80) && (epd.Attributes & 3) == 3) { ep = epd.EndpointAddress; interval = epd.Interval ? epd.Interval : 8; mps = epd.MaxPacketSize; break; }
            }
            if (!ep) { note("ep!"); dv = HidDev{}; continue; }
            EFI_USB_DEVICE_DESCRIPTOR dd{};
            if (io->UsbGetDeviceDescriptor && io->UsbGetDeviceDescriptor(io, &dd) == EFI_SUCCESS && dd.IdVendor == 0x054C) dv.map.set_layout(inmap::PadMapper::SONY);
            EFI_USB_DEVICE_REQUEST idle{0x21, 0x0A, 0, ifd.InterfaceNumber, 0};
            io->UsbControlTransfer(io, &idle, 2, 100, nullptr, 0, &ust);
            dv.io = io;
            uintptr_t len = mps < 1 ? 8 : (mps > HidDev::RL ? HidDev::RL : mps);
            if (io->UsbAsyncInterruptTransfer(io, ep, true, interval, len, hid_generic_cb, &dv) != EFI_SUCCESS) { note("int!"); dv = HidDev{}; continue; }
            switch (dv.desc.kind) {
                case hid::Kind::GAMEPAD: ++pads; note("controle"); break;
                case hid::Kind::TOUCH: ++touches; note("toque"); break;
                case hid::Kind::TABLET: ++tablets; note("tablet"); break;
                default: ++mice; note("mouse"); break;
            }
            ++hd.n;
        }
        s.bs->FreePool(hs);
    }
    kstd::strcpy_safe(s.desc, "UEFI: teclado", sizeof(s.desc));
    if (pads) kstd::strcat_safe(s.desc, " + controle", sizeof(s.desc));
    if (touches) kstd::strcat_safe(s.desc, " + tela de toque", sizeof(s.desc));
    if (tablets) kstd::strcat_safe(s.desc, " + tablet USB", sizeof(s.desc));
    if (mice) kstd::strcat_safe(s.desc, " + mouse USB", sizeof(s.desc));
    // O ConSplitter sempre expoe 1 ponteiro virtual de cada tipo; so conta os reais.
    if (s.nhid) kstd::strcat_safe(s.desc, " + mouse USB HID", sizeof(s.desc));
    if (s.nptr > 1) kstd::strcat_safe(s.desc, " + mouse", sizeof(s.desc));
    if (s.nabs > 1) kstd::strcat_safe(s.desc, " + toque/tablet", sizeof(s.desc));
    kstd::strcat_safe(s.desc, " (USB do firmware)", sizeof(s.desc));
}

// Copia um retangulo para a tela por GOP.Blt (EfiBltBufferToVideo = 2).
// O pixel do Blt e {B, G, R, reservado}: o mesmo 0xFFRRGGBB do compositor.
inline bool blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    State& s = state();
    if (!s.bs || !s.blt_gop || !s.blt_gop->Blt || !buf || !w || !h) return false;
    return s.blt_gop->Blt(s.blt_gop, const_cast<uint32_t*>(buf), 2, x, y, x, y, w, h,
                          static_cast<uintptr_t>(stride_px) * 4) == EFI_SUCCESS;
}

inline const char* describe() { return state().desc; }
inline const char* diagnostic() { return state().diag; }
inline bool has_pointer() { return state().nptr > 0 || state().nabs > 0 || state().nhid > 0; }

// Caractere ASCII do layout US -> (scancode set 1, exige Shift).
inline bool us_to_scancode(uint32_t ch, uint8_t& code, bool& shift) {
    static constexpr char ROW_Q[] = "qwertyuiop";
    static constexpr char ROW_A[] = "asdfghjkl";
    static constexpr char ROW_Z[] = "zxcvbnm";
    shift = false;
    if (ch >= 'A' && ch <= 'Z') { shift = true; ch += 32; }
    for (int i = 0; ROW_Q[i]; ++i) if (static_cast<uint32_t>(ROW_Q[i]) == ch) { code = static_cast<uint8_t>(0x10 + i); return true; }
    for (int i = 0; ROW_A[i]; ++i) if (static_cast<uint32_t>(ROW_A[i]) == ch) { code = static_cast<uint8_t>(0x1E + i); return true; }
    for (int i = 0; ROW_Z[i]; ++i) if (static_cast<uint32_t>(ROW_Z[i]) == ch) { code = static_cast<uint8_t>(0x2C + i); return true; }
    static constexpr char DIG[] = "1234567890";
    static constexpr char SDIG[] = "!@#$%^&*()";
    for (int i = 0; i < 10; ++i) {
        if (static_cast<uint32_t>(DIG[i]) == ch) { code = static_cast<uint8_t>(0x02 + i); return true; }
        if (static_cast<uint32_t>(SDIG[i]) == ch) { code = static_cast<uint8_t>(0x02 + i); shift = true; return true; }
    }
    struct P { char n, s; uint8_t c; };
    static constexpr P PUNCT[] = {
        {'-', '_', 0x0C}, {'=', '+', 0x0D}, {'[', '{', 0x1A}, {']', '}', 0x1B}, {';', ':', 0x27},
        {'\'', '"', 0x28}, {'`', '~', 0x29}, {'\\', '|', 0x2B}, {',', '<', 0x33}, {'.', '>', 0x34}, {'/', '?', 0x35},
    };
    for (const P& p : PUNCT) {
        if (static_cast<uint32_t>(p.n) == ch) { code = p.c; return true; }
        if (static_cast<uint32_t>(p.s) == ch) { code = p.c; shift = true; return true; }
    }
    if (ch == ' ') { code = 0x39; return true; }
    return false;
}

inline void tap(Ps2KeyboardDecoder& kbd, EventQueue& q, uint8_t code, bool ext, bool shift, bool ctrl, bool alt) {
    if (ctrl) kbd.feed(0x1D, q);
    if (alt) kbd.feed(0x38, q);
    if (shift) kbd.feed(0x2A, q);
    if (ext) kbd.feed(0xE0, q);
    kbd.feed(code, q);
    if (ext) kbd.feed(0xE0, q);
    kbd.feed(static_cast<uint8_t>(code | 0x80), q);
    if (shift) kbd.feed(0xAA, q);
    if (alt) kbd.feed(0xB8, q);
    if (ctrl) kbd.feed(0x9D, q);
}

inline void key_to_events(const EFI_KEY_DATA& k, Ps2KeyboardDecoder& kbd, EventQueue& q) {
    uint32_t ss = k.KeyState.KeyShiftState;
    bool valid = (ss & EfiShift::VALID) != 0;
    bool ctrl = valid && (ss & (EfiShift::L_CTRL | EfiShift::R_CTRL));
    bool alt  = valid && (ss & (EfiShift::L_ALT | EfiShift::R_ALT));
    bool sup  = valid && (ss & (EfiShift::L_LOGO | EfiShift::R_LOGO));
    bool vshift = valid && (ss & (EfiShift::L_SHIFT | EfiShift::R_SHIFT));
    uint32_t ch = k.Key.UnicodeChar;
    uint16_t sc = k.Key.ScanCode;

    if (sc != 0) {
        struct M { uint16_t efi; uint8_t code; bool ext; };
        static constexpr M MAP[] = {
            {0x01, 0x48, true}, {0x02, 0x50, true}, {0x03, 0x4D, true}, {0x04, 0x4B, true},
            {0x05, 0x47, true}, {0x06, 0x4F, true}, {0x08, 0x53, true}, {0x09, 0x49, true}, {0x0A, 0x51, true},
            {0x0B, 0x3B, false}, {0x0C, 0x3C, false}, {0x0D, 0x3D, false}, {0x0E, 0x3E, false},
            {0x0F, 0x3F, false}, {0x10, 0x40, false}, {0x11, 0x41, false}, {0x12, 0x42, false},
            {0x13, 0x43, false}, {0x14, 0x44, false}, {0x15, 0x57, false}, {0x16, 0x58, false}, {0x17, 0x01, false},
        };
        for (const M& m : MAP) {
            if (m.efi == sc) {
                tap(kbd, q, m.code, m.ext, vshift, ctrl, alt);
                return;
            }
        }
        return;
    }
    if (ch == 0) return;
    if (ch == 13 || ch == 10) { tap(kbd, q, 0x1C, false, vshift, ctrl, alt); return; }
    if (ch == 8)  { tap(kbd, q, 0x0E, false, vshift, ctrl, alt); return; }
    if (ch == 9)  { tap(kbd, q, 0x0F, false, vshift, ctrl, alt); return; }
    if (ch == 27) { tap(kbd, q, 0x01, false, false, false, false); return; }
    if (ch < 32) {
        // Ctrl+letra entregue como caractere de controle (ReadKeyStroke classico).
        ch = ch + 0x60;
        ctrl = true;
    }
    if (sup && ch == ' ') { // Win/Command + Espaco: busca universal
        InputEvent e = make_key(Key::CHAR, Mod::SUPER, ' ');
        q.push(e);
        return;
    }
    uint8_t code = 0;
    bool shift = false;
    if (ch < 0x80 && us_to_scancode(ch, code, shift)) {
        tap(kbd, q, code, false, shift || (ctrl && vshift), ctrl, alt);
        return;
    }
    // Caractere ja composto pelo firmware (layout nao-US): entrega direto.
    uint8_t mods = static_cast<uint8_t>((ctrl ? Mod::CTRL : 0) | (alt ? Mod::ALT : 0));
    q.push(make_key(Key::CHAR, mods, ch));
}

// Coleta entrada do firmware (limitado a ~500 Hz para nao monopolizar a CPU).
inline void poll(EventQueue& q, Ps2KeyboardDecoder& kbd, uint64_t now, uint64_t freq) {
    State& s = state();
    if (!s.bs) return;
    if (now - s.last_poll < freq / 500) return;
    s.last_poll = now;

    for (int i = 0; i < 16; ++i) {
        EFI_KEY_DATA kd{};
        EFI_STATUS st;
        if (s.kex) st = s.kex->ReadKeyStrokeEx(s.kex, &kd);
        else if (s.kin) st = s.kin->ReadKeyStroke(s.kin, &kd.Key);
        else break;
        if (st != EFI_SUCCESS) break;
        key_to_events(kd, kbd, q);
    }
    {
        HidRing& h = hid_ring();
        int32_t dx = 0, dy = 0, wh = 0;
        int got = 0;
        uint8_t btn = 0;
        uint32_t hd_idx = __atomic_load_n(&h.head, __ATOMIC_RELAXED);
        while (hd_idx != __atomic_load_n(&h.tail, __ATOMIC_ACQUIRE)) {
            const HidRing::Rep& r = h.r[hd_idx];
            if (got && r.buttons != btn) break; // mudanca de botao vira evento proprio
            dx += r.dx; dy += r.dy; wh += r.wheel; btn = r.buttons;
            hd_idx = (hd_idx + 1) % HidRing::CAP;
            __atomic_store_n(&h.head, hd_idx, __ATOMIC_RELEASE);
            ++got;
        }
        if (got) {
            InputEvent e;
            e.type = InputEvent::Type::MOUSE;
            e.dx = dx; e.dy = dy; e.buttons = btn;
            e.wheel = static_cast<int8_t>(wh > 0 ? 1 : (wh < 0 ? -1 : 0));
            q.push(e);
        }
    }
    // HID genericos
    {
        HidDevs& hd = hid_devs();
        uint64_t now_ms = freq ? now / (freq / 1000 ? freq / 1000 : 1) : 0;
        for (int di = 0; di < hd.n; ++di) {
            HidDev& dv = hd.d[di];
            bool got = false;
            uint32_t dhd = __atomic_load_n(&dv.head, __ATOMIC_RELAXED);
            while (dhd != __atomic_load_n(&dv.tail, __ATOMIC_ACQUIRE)) {
                const uint8_t* r = dv.rep[dhd];
                size_t rl = dv.rlen[dhd];
                switch (dv.desc.kind) {
                    case hid::Kind::GAMEPAD: if (hid::decode_pad(dv.desc, r, rl, dv.pad)) { dv.map.update(dv.pad, now_ms, q); got = true; } break;
                    case hid::Kind::TOUCH: if (hid::decode_touch(dv.desc, r, rl, dv.touch)) { dv.gest.update(dv.touch, now_ms, q); got = true; } break;
                    default:
                        if (hid::decode_pointer(dv.desc, r, rl, dv.ptr)) {
                            InputEvent e; e.type = InputEvent::Type::MOUSE; e.buttons = dv.ptr.buttons;
                            e.wheel = static_cast<int8_t>(dv.ptr.wheel > 0 ? 1 : (dv.ptr.wheel < 0 ? -1 : 0));
                            if (dv.ptr.absolute) { e.absolute = 1; e.dx = dv.ptr.x; e.dy = dv.ptr.y; } else { e.dx = dv.ptr.dx; e.dy = dv.ptr.dy; }
                            q.push(e);
                        }
                        break;
                }
                dhd = (dhd + 1) % HidDev::RN;
                __atomic_store_n(&dv.head, dhd, __ATOMIC_RELEASE);
            }
            if (!got) {
                if (dv.desc.kind == hid::Kind::GAMEPAD) dv.map.idle(dv.pad, now_ms, q);
                else if (dv.desc.kind == hid::Kind::TOUCH) dv.gest.idle(now_ms, q);
            }
        }
    }
    for (int pi = 0; pi < s.nabs; ++pi) {
        EFI_ABSOLUTE_POINTER_PROTOCOL* ap = s.abs[pi];
        EFI_ABSOLUTE_POINTER_STATE as{};
        if (ap->GetState(ap, &as) == EFI_SUCCESS && ap->Mode) {
            const EFI_ABSOLUTE_POINTER_MODE* m = ap->Mode;
            uint64_t rx = m->AbsoluteMaxX > m->AbsoluteMinX ? m->AbsoluteMaxX - m->AbsoluteMinX : 1;
            uint64_t ry = m->AbsoluteMaxY > m->AbsoluteMinY ? m->AbsoluteMaxY - m->AbsoluteMinY : 1;
            uint64_t cx = as.CurrentX > m->AbsoluteMinX ? as.CurrentX - m->AbsoluteMinX : 0;
            uint64_t cy = as.CurrentY > m->AbsoluteMinY ? as.CurrentY - m->AbsoluteMinY : 0;
            InputEvent e;
            e.type = InputEvent::Type::MOUSE;
            e.absolute = 1;
            e.dx = static_cast<int32_t>(kstd::min_u64(65535, cx * 65535 / rx));
            e.dy = static_cast<int32_t>(kstd::min_u64(65535, cy * 65535 / ry));
            e.buttons = static_cast<uint8_t>(as.ActiveButtons & 3);
            q.push(e);
        }
    }
    for (int pi = 0; pi < s.nptr; ++pi) {
        EFI_SIMPLE_POINTER_PROTOCOL* sp = s.ptr[pi];
        EFI_SIMPLE_POINTER_STATE ps{};
        if (sp->GetState(sp, &ps) == EFI_SUCCESS) {
            InputEvent e;
            e.type = InputEvent::Type::MOUSE;
            int64_t res = (sp->Mode && sp->Mode->ResolutionX) ? static_cast<int64_t>(sp->Mode->ResolutionX) : 1;
            // Resolucoes altas (contagens/mm) sao reduzidas a ~1 contagem por pixel.
            int64_t div = res > 16 ? res / 8 : 1;
            e.dx = static_cast<int32_t>(ps.RelativeMovementX / div);
            e.dy = static_cast<int32_t>(ps.RelativeMovementY / div);
            if (ps.RelativeMovementZ > 0) e.wheel = -1; else if (ps.RelativeMovementZ < 0) e.wheel = 1;
            e.buttons = static_cast<uint8_t>((ps.LeftButton ? 1 : 0) | (ps.RightButton ? 2 : 0));
            q.push(e);
        }
    }
}

// ---------------------------------------------------------------- gravacao
// [T-07] Validacao estrita de caminhos, deny-list de boot, UTF-16 com pares substitutos e gravacao atomica.
inline char ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool eq_ci_n(const char* a, size_t n, const char* b) {
    size_t i = 0;
    for (; i < n && b[i]; ++i) {
        if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
    }
    return i == n && b[i] == 0;
}

inline bool is_reserved_dos_name(const char* seg, size_t slen) {
    // Nome base antes do primeiro '.' (FAT trata "CON.txt" como reservado)
    size_t base_len = 0;
    while (base_len < slen && seg[base_len] != '.') ++base_len;
    if (base_len == 3) {
        if (eq_ci_n(seg, 3, "con") || eq_ci_n(seg, 3, "prn") ||
            eq_ci_n(seg, 3, "aux") || eq_ci_n(seg, 3, "nul")) return true;
    }
    if (base_len == 4) {
        if ((eq_ci_n(seg, 3, "com") || eq_ci_n(seg, 3, "lpt")) &&
            seg[3] >= '1' && seg[3] <= '9') return true;
    }
    return false;
}

inline bool is_safe_boot_relpath(const char* path) {
    if (!path || !*path || path[0] == '/' || path[0] == '\\') return false;
    const char* p = path;
    while (*p) {
        const char* seg = p;
        while (*p && *p != '/' && *p != '\\') {
            uint8_t ch = static_cast<uint8_t>(*p);
            if (ch < 0x20 || ch == ':' || ch == '*' || ch == '?' ||
                ch == '"' || ch == '<' || ch == '>' || ch == '|') return false;
            ++p;
        }
        size_t slen = static_cast<size_t>(p - seg);
        if (slen == 0 || (slen == 1 && seg[0] == '.') || (slen == 2 && seg[0] == '.' && seg[1] == '.')) return false;
        if (seg[slen - 1] == ' ' || seg[slen - 1] == '.') return false;
        if (is_reserved_dos_name(seg, slen)) return false;
        if (*p) ++p;
    }
    return true;
}

// [T-07] Deny-list case-insensitive de caminhos criticos de boot (FAT e CI):
// EFI/**, giraos.cfg e qualquer *.efi. Somente API privilegiada (instalador/OTA) pode gravar la.
inline bool is_reserved_boot_path(const char* path) {
    if (!path || !*path) return true;
    const char* p = path;
    while (*p == '/' || *p == '\\') ++p;
    // Primeiro segmento == "EFI" (case-insensitive)
    const char* seg0 = p;
    while (*p && *p != '/' && *p != '\\') ++p;
    size_t seg0_len = static_cast<size_t>(p - seg0);
    if (eq_ci_n(seg0, seg0_len, "efi")) return true;

    // Ultimo segmento == "giraos.cfg" ou termina com ".efi"
    const char* last = path;
    for (const char* q = path; *q; ++q) {
        if (*q == '/' || *q == '\\') last = q + 1;
    }
    size_t llen = kstd::strlen(last);
    if (eq_ci_n(last, llen, "giraos.cfg")) return true;
    if (llen >= 4 && eq_ci_n(last + llen - 4, 4, ".efi")) return true;
    return false;
}

// [T-07] Conversao UTF-8 -> UTF-16LE com pares substitutos para cp >= 0x10000.
// Nunca substitui por '?' (evita colisao silenciosa de nomes e sobrescrita).
inline bool utf8_to_utf16_path(const char* in, uint16_t* out, size_t cap) {
    if (!in || !out || cap < 2) return false;
    size_t o = 0;
    const char* p = in;
    while (*p == '/') ++p;
    while (*p) {
        uint32_t cp = kstd::utf8_next(p);
        if (cp == 0xFFFD || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) return false;
        if (cp == '/') cp = '\\';
        if (cp >= 0x10000) {
            if (o + 3 >= cap) return false;
            uint32_t u = cp - 0x10000;
            out[o++] = static_cast<uint16_t>(0xD800 + (u >> 10));
            out[o++] = static_cast<uint16_t>(0xDC00 + (u & 0x3FF));
        } else {
            if (o + 2 >= cap) return false;
            out[o++] = static_cast<uint16_t>(cp);
        }
    }
    out[o] = 0;
    return o > 0;
}

// Protocolo de gravacao atomica (.tmp -> Flush -> .bak -> rename -> limpa .bak) + recuperacao no boot.
namespace atomic_io {
template <typename Backend>
inline bool write_atomic(Backend& fs, const char* path, const void* data, size_t size) {
    char tmp_path[280], bak_path[280];
    kstd::strcpy_safe(tmp_path, path, sizeof(tmp_path));
    kstd::strcat_safe(tmp_path, ".tmp", sizeof(tmp_path));
    kstd::strcpy_safe(bak_path, path, sizeof(bak_path));
    kstd::strcat_safe(bak_path, ".bak", sizeof(bak_path));

    // 1. Grava novo conteudo integral em <path>.tmp e faz Flush.
    fs.remove_file(tmp_path);
    if (!fs.write_new_and_flush(tmp_path, data, size)) {
        fs.remove_file(tmp_path);
        return false;
    }
    // 2. Se o alvo ja existe, move para <path>.bak (mantem copia integra em caso de queda).
    bool had_orig = fs.exists(path);
    if (had_orig) {
        fs.remove_file(bak_path);
        if (!fs.rename_file(path, bak_path)) {
            fs.remove_file(tmp_path);
            return false;
        }
    }
    // 3. Promove <path>.tmp -> <path>. Se falhar, restaura <path>.bak.
    if (!fs.rename_file(tmp_path, path)) {
        if (had_orig) fs.rename_file(bak_path, path);
        fs.remove_file(tmp_path);
        return false;
    }
    // 4. Commit concluido: remove <path>.bak.
    if (had_orig) fs.remove_file(bak_path);
    return true;
}

template <typename Backend>
inline void recover_orphans(Backend& fs, const char* path) {
    char tmp_path[280], bak_path[280];
    kstd::strcpy_safe(tmp_path, path, sizeof(tmp_path));
    kstd::strcat_safe(tmp_path, ".tmp", sizeof(tmp_path));
    kstd::strcpy_safe(bak_path, path, sizeof(bak_path));
    kstd::strcat_safe(bak_path, ".bak", sizeof(bak_path));

    // Se o arquivo principal sumiu entre o passo 2 e o passo 3, restaura do .bak.
    if (!fs.exists(path) && fs.exists(bak_path)) {
        fs.rename_file(bak_path, path);
    }
    // Remove quaisquer .tmp ou .bak orfaos residuais.
    if (fs.exists(tmp_path)) fs.remove_file(tmp_path);
    if (fs.exists(path) && fs.exists(bak_path)) fs.remove_file(bak_path);
}
} // namespace atomic_io

inline EFI_FILE_PROTOCOL* open_root() {
    State& s = state();
    if (!s.bs || !s.boot_dev) return nullptr;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL* sfs = nullptr;
    if (s.bs->HandleProtocol(s.boot_dev, &EfiGuid::SIMPLE_FS, reinterpret_cast<void**>(&sfs)) != EFI_SUCCESS || !sfs) return nullptr;
    EFI_FILE_PROTOCOL* root = nullptr;
    if (sfs->OpenVolume(sfs, &root) != EFI_SUCCESS) return nullptr;
    return root;
}

inline bool can_write() { return active() && state().boot_dev != nullptr; }

struct EfiAtomicBackend {
    EFI_FILE_PROTOCOL* root;

    static void ensure_parent_dirs(EFI_FILE_PROTOCOL* r, uint16_t* p16) {
        for (size_t i = 0; p16[i]; ++i) {
            if (p16[i] != '\\') continue;
            p16[i] = 0;
            EFI_FILE_PROTOCOL* d = nullptr;
            if (r->Open(r, &d, p16, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY) == EFI_SUCCESS && d) d->Close(d);
            p16[i] = '\\';
        }
    }
    bool exists(const char* path) {
        uint16_t p16[260];
        if (!utf8_to_utf16_path(path, p16, 260)) return false;
        EFI_FILE_PROTOCOL* f = nullptr;
        if (root->Open(root, &f, p16, EFI_FILE_MODE_READ, 0) == EFI_SUCCESS && f) {
            f->Close(f);
            return true;
        }
        return false;
    }
    bool remove_file(const char* path) {
        uint16_t p16[260];
        if (!utf8_to_utf16_path(path, p16, 260)) return false;
        EFI_FILE_PROTOCOL* f = nullptr;
        if (root->Open(root, &f, p16, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0) == EFI_SUCCESS && f) {
            return f->Delete(f) == EFI_SUCCESS;
        }
        return false;
    }
    bool write_new_and_flush(const char* path, const void* data, size_t size) {
        uint16_t p16[260];
        if (!utf8_to_utf16_path(path, p16, 260)) return false;
        ensure_parent_dirs(root, p16);
        EFI_FILE_PROTOCOL* f = nullptr;
        if (root->Open(root, &f, p16, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0) != EFI_SUCCESS || !f) return false;
        const auto* b = static_cast<const uint8_t*>(data);
        size_t done = 0;
        bool ok = true;
        while (done < size) {
            uintptr_t chunk = static_cast<uintptr_t>(kstd::min_u64(size - done, 1u << 20));
            if (f->Write(f, &chunk, b + done) != EFI_SUCCESS || chunk == 0) { ok = false; break; }
            done += chunk;
        }
        if (ok && f->Flush) {
            if (f->Flush(f) != EFI_SUCCESS) ok = false;
        }
        f->Close(f);
        return ok;
    }
    bool rename_file(const char* old_path, const char* new_path) {
        uint16_t old16[260], new16[260];
        if (!utf8_to_utf16_path(old_path, old16, 260) || !utf8_to_utf16_path(new_path, new16, 260)) return false;
        EFI_FILE_PROTOCOL* f = nullptr;
        if (root->Open(root, &f, old16, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0) != EFI_SUCCESS || !f) return false;
        // Extrai apenas o basename para EFI_FILE_INFO::FileName
        const uint16_t* base16 = new16;
        for (const uint16_t* q = new16; *q; ++q) if (*q == '\\') base16 = q + 1;
        size_t blen = 0;
        while (base16[blen]) ++blen;
        uint8_t info_buf[sizeof(EFI_FILE_INFO) + 520]{};
        uintptr_t sz = sizeof(info_buf);
        bool ok = false;
        if (f->GetInfo && f->SetInfo &&
            f->GetInfo(f, &EfiGuid::FILE_INFO, &sz, info_buf) == EFI_SUCCESS) {
            auto* fi = reinterpret_cast<EFI_FILE_INFO*>(info_buf);
            for (size_t i = 0; i <= blen; ++i) fi->FileName[i] = base16[i];
            fi->Size = sizeof(EFI_FILE_INFO) + blen * sizeof(uint16_t);
            ok = (f->SetInfo(f, &EfiGuid::FILE_INFO, static_cast<uintptr_t>(fi->Size), fi) == EFI_SUCCESS);
            if (ok && f->Flush) f->Flush(f);
        }
        f->Close(f);
        return ok;
    }
};

// API privilegiada (apenas instalador/atualizacao): ainda exige is_safe_boot_relpath.
inline bool write_file_privileged(const char* path, const void* data, size_t size) {
    if (!is_safe_boot_relpath(path)) return false;
    EFI_FILE_PROTOCOL* root = open_root();
    if (!root) return false;
    EfiAtomicBackend backend{root};
    bool ok = atomic_io::write_atomic(backend, path, data, size);
    root->Close(root);
    return ok;
}

// Grava (atomicamente) um arquivo no volume de boot, rejeitando caminhos invalidos e reservados (EFI/**, giraos.cfg, *.efi).
inline bool write_file(const char* path, const void* data, size_t size) {
    if (!is_safe_boot_relpath(path) || is_reserved_boot_path(path)) return false;
    return write_file_privileged(path, data, size);
}

// Remove um arquivo existente no volume de boot (sem permitir traversal nem caminhos reservados).
inline bool delete_file(const char* path) {
    if (!is_safe_boot_relpath(path) || is_reserved_boot_path(path)) return false;
    EFI_FILE_PROTOCOL* root = open_root();
    if (!root) return false;
    uint16_t p16[260];
    if (!utf8_to_utf16_path(path, p16, 260)) { root->Close(root); return false; }
    EFI_FILE_PROTOCOL* f = nullptr;
    bool ok = false;
    if (root->Open(root, &f, p16, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0) == EFI_SUCCESS && f) {
        ok = (f->Delete(f) == EFI_SUCCESS);
    }
    root->Close(root);
    return ok;
}
} // namespace fw

