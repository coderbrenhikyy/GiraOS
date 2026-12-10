#pragma once
#include "../include/boot_info.hpp"
#include "cache.hpp"  // [cache-l1l2l3] dma_cache_line_bytes() usa a linha detectada

// Interface unificada de abstracao de hardware (HAL) — v0.4.

enum class Key : uint8_t {
    NONE = 0, CHAR, ENTER, TAB, ESC, BACKSPACE, DEL,
    UP, DOWN, LEFT, RIGHT, HOME, END, PGUP, PGDN,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    SUPER,   // tecla Windows/Command pressionada e solta sozinha (abre o Iniciar)
    INSERT
};

namespace Mod {
constexpr uint8_t SHIFT = 1;
constexpr uint8_t CTRL  = 2;
constexpr uint8_t ALT   = 4;
constexpr uint8_t SUPER = 8;   // tecla Windows/Command
}

struct InputEvent {
    enum class Type : uint8_t { NONE, KEY, MOUSE };
    Type     type    = Type::NONE;
    Key      key     = Key::NONE;
    uint8_t  mods    = 0;
    uint8_t  buttons = 0;   // MOUSE: bit0 esquerdo, bit1 direito, bit2 meio
    uint8_t  absolute = 0;  // MOUSE: 1 = dx/dy sao posicao absoluta 0..65535 (tablet/touch)
    uint8_t  source  = 0;   // 0 teclado/mouse, 1 tela de toque, 2 controle (gamepad)
    uint8_t  released = 0;  // KEY: 1 = tecla solta (so teclas de jogo; quem nao pede nao recebe)
    int8_t   wheel   = 0;   // MOUSE: roda (+ para cima)
    uint32_t cp      = 0;   // KEY/CHAR: ponto de codigo Unicode
    int32_t  dx      = 0;
    int32_t  dy      = 0;
};

enum class KbLayout : uint8_t { ABNT2 = 0, US = 1 };

namespace hal {
void        init(const BootInfo& info);
const char* arch_name();
const char* hw_bus_info();
const char* timer_source();   // origem da calibracao do contador
uint64_t    read_ticks();
uint64_t    ticks_per_second();
void        cpu_relax();
void        serial_write(const char* str);
// v2.6: segunda UART dedicada ao modem celular (AT/PPP). x86: COM2 (0x2F8);
// demais placas: false (modem USB CDC-ACM ainda nao tem driver).
bool        modem_port_open();
size_t      modem_port_read(uint8_t* out, size_t cap);
bool        modem_port_write(const uint8_t* data, size_t n);
bool        kbd_leds(uint8_t mask);   // v2.6: LEDs Scroll/Num/Caps (x86 PS/2); false sem suporte
#if defined(__aarch64__)
const char* arm64_cache_report();
#else
inline const char* arm64_cache_report() { return ""; }
#endif
InputEvent  poll_input();
bool        has_mouse();
bool        has_keyboard();
void        set_keyboard_layout(KbLayout layout);
KbLayout    keyboard_layout();
uint32_t    cpu_count();        // via ACPI MADT (0 = desconhecido)
void        reboot(const BootInfo& info);
void        shutdown(const BootInfo& info);
bool        save_settings(const BootInfo& info, const PersistedSettings& s);
// [v2.6] Entrada de boot UEFI (dual boot). Retorna Boot#### ou -1.
int         efi_add_boot_entry(const BootInfo& info, const uint8_t* opt, size_t len, bool first);
// v1.0
const char* boot_mode_name();                    // "nativo" / "firmware UEFI"
bool        can_write_boot_volume();             // gravacao persistente disponivel?
bool        write_boot_file(const char* path, const void* data, size_t size); // caminho relativo a raiz do volume
bool        delete_boot_file(const char* path);  // remove arquivo relativo a raiz do volume de boot
const char* cpu_features();                      // extensoes detectadas (SSE4.2/AVX2/NEON/SVE2/...)
// v1.9: dispositivos USB enumerados pelo xHCI nativo (um registro por interface).
// No modo firmware, o inventario vem do carregador (BootInfo::usb_fw).
int         usb_devices(UsbDevRecord* out, int cap);
void*       usb_bus();   // v4.7: xhci::Bus* do boot nativo (Bluetooth AR3012), ou nullptr sem xHCI
} // namespace hal

// v1.2: rede. A placa e descoberta no init da HAL (somente no modo nativo:
// no modo firmware o driver do proprio UEFI e dono do dispositivo).
namespace net { class Nic; }
namespace hal {
void        net_init(const BootInfo& info);
net::Nic*   net_nic();                           // nullptr se nao ha placa suportada
net::Nic*   net_lan_nic();   // v2.6: segunda placa (LAN do roteador) ou nullptr
// Bytes de entropia de hardware (RDSEED/RDRAND, RNDR, getentropy no simulador).
// Retorna quantos bytes foram obtidos (0 = sem fonte de hardware).
size_t      entropy(uint8_t* out, size_t n);
const char* net_status();                        // descricao para diagnostico
} // namespace hal

namespace audio { class Sink; }
namespace hal {
void         audio_init(const BootInfo& info);  // chamado apos o KHeap (precisa de memoria DMA)
audio::Sink* audio_sink();                       // nullptr se nao ha hardware de audio
const char*  audio_status();
} // namespace hal

// v1.3: interrupcoes reais, multitarefa preemptiva e SMP (kernel/kthread.hpp).
// No modo nativo do x86_64 (kernel_x86.cpp) e do ARM64 em EL1 (kernel_arm64.cpp);
// no modo firmware, no ARMv7 e no simulador threads_start() devolve false e o
// laco cooperativo continua como antes.
namespace hal {
bool        threads_start(const BootInfo& info); // fim do kernel_init: IDT, timer, paginacao, CPUs
// Cria uma thread de kernel em prioridade normal (qualquer CPU). 0 = indisponivel/cheio.
uint32_t    thread_create(const char* name, void (*entry)(void*), void* arg, bool start_paused);
// Thread de sistema: prioridade alta (como a interface), fixa na CPU 0 (a da interface,
// revezando com ela), nao pode ser pausada nem encerrada pelo usuario; falha nela = panico.
// 0 = indisponivel.
uint32_t    thread_create_system(const char* name, void (*entry)(void*), void* arg);
// Leitura da entrada (8042, serial, virtio-input, xHCI) numa thread propria a
// cada 2 ms, para nao perder teclas quando um quadro da interface demora.
// So no modo nativo com o nucleo preemptivo; false = segue lida pelo laco.
bool        input_thread_start();
void        thread_reap();                        // devolve pilhas de threads encerradas (so a thread 0)
void        idle();                               // fim do kernel_step: dorme ate o proximo tick (ou "pause")
const char* kernel_status();                      // descricao (APIC, timer, paginacao) para cpus/sys
} // namespace hal

// v1.3: USB nativo (xHCI). Descricao dos controladores e dispositivos HID e
// contadores de relatorios recebidos; no modo firmware o USB e do UEFI.
namespace hal {
const char* usb_status();
} // namespace hal

// v1.3: NVMe nativo (arch/nvme.hpp). nullptr no modo firmware (o disco e do
// driver do UEFI) e no simulador.
namespace nvme { struct Bus; }
namespace hal {
nvme::Bus*  nvme_bus();
const char* nvme_status();
} // namespace hal

// Fila circular de eventos usada pelos decodificadores de entrada.
// v1.3: com o nucleo preemptivo uma thread produz (a de entrada, que le os
// dispositivos a cada 2 ms) e outra consome (a interface). Um produtor e um
// consumidor: os indices usam acquire/release e o evento e copiado antes de o
// indice ser publicado. 512 eventos = ~5 s de mouse a 100 Hz com a interface parada.
struct EventQueue {
    static constexpr uint32_t CAP = 512;
    InputEvent q[CAP]{};
    // [cache-l1l2l3, Passo 4 / GAP-11, S-09] alignas(128): isola linhas de ate 128 B; em
    // CPU com linha de 128 B, alignas(64) deixaria head/tail/dropped na
    // mesma linha (false sharing produtor/consumidor a cada evento).
    alignas(128) uint32_t head = 0;
    alignas(128) uint32_t tail = 0;
    alignas(128) uint64_t dropped = 0;
    bool push(const InputEvent& e) {
        uint32_t t = __atomic_load_n(&tail, __ATOMIC_RELAXED);
        uint32_t n = (t + 1) % CAP;
        if (n == __atomic_load_n(&head, __ATOMIC_ACQUIRE)) {
            __atomic_fetch_add(&dropped, 1ULL, __ATOMIC_RELAXED);
            return false;
        }
        q[t] = e;
        __atomic_store_n(&tail, n, __ATOMIC_RELEASE);
        return true;
    }
    bool pop(InputEvent& e) {
        uint32_t h = __atomic_load_n(&head, __ATOMIC_RELAXED);
        if (h == __atomic_load_n(&tail, __ATOMIC_ACQUIRE)) return false;
        e = q[h];
        __atomic_store_n(&head, (h + 1) % CAP, __ATOMIC_RELEASE);
        return true;
    }
    bool empty() const { return __atomic_load_n(&head, __ATOMIC_ACQUIRE) == __atomic_load_n(&tail, __ATOMIC_ACQUIRE); }
};

inline InputEvent make_key(Key k, uint8_t mods = 0, uint32_t cp = 0) {
    InputEvent e;
    e.type = InputEvent::Type::KEY;
    e.key = k;
    e.mods = mods;
    e.cp = cp;
    return e;
}

// v1.2: video sem framebuffer linear (ex.: virtio-gpu, cujo GOP so oferece
// Blt). Copia um retangulo de buf (stride em pixels, 0xFFRRGGBB) para a tela
// pelo EFI_GRAPHICS_OUTPUT_PROTOCOL.Blt. So funciona no modo firmware (Boot
// Services ativos); retorna false se nao ha GOP de Blt.
namespace hal {
bool fb_blt(const uint32_t* buf, uint32_t stride_px, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
} // namespace hal

// Frente GPU-HD5500 (x86_64): tenta ligar o driver nativo Intel HD Graphics
// 5500 (modeset eDP + backlight) reutilizando o framebuffer GOP. Em sucesso,
// reescreve bi->fb com os valores do modo nativo e devolve true; em qualquer
// falha, bi->fb fica INTACTO (GOP) e devolve false — nunca tela preta.
// Chamar em kernel_init() depois de hal::init() e antes de g_gfx.init().
// So existe em x86_64 (o HAL de host tambem o implementa como stub).
#if defined(__x86_64__)
namespace hal {
bool gpu_try_native(BootInfo* bi);
} // namespace hal
#endif


// [T-09] Coerencia de cache DMA unificada (ARM64: dc cvac / dc civac + dsb sy com linha de CTR_EL0; x86_64: coerente).
namespace hal {
struct DmaStats {
    uint64_t cleans = 0;
    uint64_t invalidates = 0;
    uint64_t errors = 0;
};
inline DmaStats& dma_stats() noexcept {
    static DmaStats s{};
    return s;
}
inline size_t dma_cache_line_bytes() noexcept {
#if defined(__aarch64__)
    uint64_t ctr = 0;
    asm volatile("mrs %0, ctr_el0" : "=r"(ctr));
    uint32_t dmin = static_cast<uint32_t>((ctr >> 16) & 0xFu);
    size_t line = static_cast<size_t>(4u) << dmin;
    return line >= 16 ? line : 64;
#else
    // [cache-l1l2l3, GAP-11] Linha DETECTADA, nao 64 fixo: em CPU com
    // linha de 128 B o passo de 64 ainda limpa tudo (so mais devagar),
    // mas o valor passa a ser o mesmo que o resto do kernel usa.
    return cache::cache_line_size();
#endif
}
// Limpa cache D para PoC antes do dispositivo LER memoria escrita pela CPU.
inline void dma_clean(const void* p, size_t n) noexcept {
    if (!p || !n) return;
    __atomic_fetch_add(&dma_stats().cleans, 1ULL, __ATOMIC_RELAXED);
#if defined(__aarch64__)
    size_t line = dma_cache_line_bytes();
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    uintptr_t e = reinterpret_cast<uintptr_t>(p) + n;
    for (; a < e; a += line) asm volatile("dc cvac, %0" :: "r"(a) : "memory");
    asm volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_RELEASE);
#endif
}
// Limpa+invalida cache D antes da CPU LER memoria escrita pelo dispositivo (evita perda de linhas vizinhas nao alinhadas).
inline void dma_invalidate(const void* p, size_t n) noexcept {
    if (!p || !n) return;
    __atomic_fetch_add(&dma_stats().invalidates, 1ULL, __ATOMIC_RELAXED);
#if defined(__aarch64__)
    size_t line = dma_cache_line_bytes();
    uintptr_t a = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    uintptr_t e = reinterpret_cast<uintptr_t>(p) + n;
    for (; a < e; a += line) asm volatile("dc civac, %0" :: "r"(a) : "memory");
    asm volatile("dsb sy" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
#endif
}
inline void dma_record_error() noexcept {
    __atomic_fetch_add(&dma_stats().errors, 1ULL, __ATOMIC_RELAXED);
}
} // namespace hal
