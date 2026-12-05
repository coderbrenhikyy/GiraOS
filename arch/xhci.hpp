#pragma once
// xHCI (USB 3.x) nativo — v1.3. Teclado, mouse, tablet, tela de toque e
// controle de jogo USB no modo nativo (sem os Boot Services do UEFI).
//
// O que faz: tira o controlador do firmware (handoff USBLEGSUP), reinicia,
// monta DCBAA, buffers de rascunho, anel de comandos, anel de eventos e
// interruptor 0; liga cada porta raiz com dispositivo (reset USB 2), habilita
// o slot, endereca, le descritores (dispositivo, configuracao, relatorio HID),
// escolhe a configuracao, e configura o endpoint de interrupcao IN de cada
// interface HID. Teclados vao no protocolo boot (relatorio de 8 bytes, uso HID
// traduzido para o scancode set 1 e entregue ao mesmo decodificador ABNT2/US
// do PS/2); os demais usam o descritor de relatorio (hid::parse), como o modo
// firmware: mouse relativo, tablet absoluto, toque e controle.
//
// Hubs USB 2.0 (ate 5 niveis, portas 1..15 por hub): o hub e configurado (contexto
// de slot com o bit Hub e o numero de portas), suas portas recebem energia, reset
// e leitura de estado, e cada dispositivo conectado e enumerado com a route string
// do USB e, para LS/FS atras de hub de alta velocidade, com os campos de TT.
// Hubs de alta velocidade sao sondados uma vez na enumeracao (sem reconexao a
// quente, como as portas raiz). Hubs SuperSpeed ficam de fora.
//
// Por consulta (polling): sem MSI/MSI-X nem IRQ; o anel de eventos e lido a
// cada quadro. Limites (documentados em docs/ESTADO-v1.3.md): sem reconexao a
// quente em hubs, sem hubs SuperSpeed, sem isocrono/bulk (audio, camera UVC e disco USB nao),
// sem recuperacao de endpoint travado (STALL desliga aquela interface), e
// memoria DMA estatica com endereco fisico = virtual (mapa identidade) e
// coerente (QEMU; PCIe nao coerente, como no Raspberry Pi 4, exigiria
// manutencao de cache).
#include "pci.hpp"
#include "hal.hpp"
#include "hid.hpp"
#include "input_map.hpp"
#include "ps2_keyboard.hpp"

namespace xhci {

inline void mb() {
#if defined(__aarch64__)
    asm volatile("dsb sy" ::: "memory");
#elif defined(__x86_64__)
    asm volatile("mfence" ::: "memory");
#else
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

// ------------------------------------------------------------------ memoria DMA
struct Arena {
    static constexpr size_t SIZE = 512 * 1024;
    alignas(4096) uint8_t mem[SIZE];
    size_t used;
};
inline Arena& arena() {
    static constinit Arena a{};
    return a;
}
inline void* dma_alloc(size_t n, size_t align) {
    Arena& a = arena();
    size_t off = (a.used + align - 1) & ~(align - 1);
    if (off + n > Arena::SIZE) return nullptr;
    a.used = off + n;
    uint8_t* p = a.mem + off;
    for (size_t i = 0; i < n; ++i) p[i] = 0;
    return p;
}
inline uint64_t phys(const void* p) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)); }

// ------------------------------------------------------------------ TRBs e aneis
struct alignas(16) Trb { uint32_t p0, p1, status, ctrl; };

enum : uint32_t {
    TRB_NORMAL = 1, TRB_SETUP = 2, TRB_DATA = 3, TRB_STATUS = 4, TRB_LINK = 6,
    TRB_ENABLE_SLOT = 9, TRB_ADDRESS = 11, TRB_CONFIG_EP = 12, TRB_EVAL_CTX = 13, TRB_NOOP_CMD = 23,
    EV_TRANSFER = 32, EV_COMMAND = 33, EV_PORT = 34,
    CC_SUCCESS = 1, CC_SHORT = 13,
    C_IOC = 1u << 5, C_IDT = 1u << 6, C_ISP = 1u << 2,
};
inline uint32_t trb_type(const Trb& t) { return (t.ctrl >> 10) & 63; }

struct Ring {
    Trb*     t = nullptr;
    uint32_t n = 0, idx = 0, cycle = 1;
    bool alloc(uint32_t count) {
        t = static_cast<Trb*>(dma_alloc(count * sizeof(Trb), count * sizeof(Trb)));   // alinhado ao tamanho: nao cruza 64 KiB
        if (!t) return false;
        n = count; idx = 0; cycle = 1;
        Trb& l = t[n - 1];
        uint64_t a = phys(t);
        l.p0 = static_cast<uint32_t>(a); l.p1 = static_cast<uint32_t>(a >> 32);
        l.ctrl = (TRB_LINK << 10) | 2u;                  // Toggle Cycle; ciclo entregue ao dar a volta
        return true;
    }
    Trb* push(uint32_t p0, uint32_t p1, uint32_t status, uint32_t ctrl) {
        Trb* e = &t[idx];
        e->p0 = p0; e->p1 = p1; e->status = status;
        mb();
        e->ctrl = (ctrl & ~1u) | cycle;                  // o bit de ciclo entrega o TRB ao controlador
        if (++idx == n - 1) {
            mb();
            t[n - 1].ctrl = (TRB_LINK << 10) | 2u | cycle;
            idx = 0;
            cycle ^= 1;
        }
        return e;
    }
};

struct alignas(64) ErstEntry { uint64_t base; uint32_t size, rsvd; };

// ------------------------------------------------------------------ teclado: uso HID -> scancode set 1
// 0 = sem tecla; bit 8 = prefixo E0.
inline uint16_t usage_to_set1(uint8_t u) {
    static constexpr uint8_t LETTERS[26] = {0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
                                            0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C};
    if (u >= 0x04 && u <= 0x1D) return LETTERS[u - 0x04];
    if (u >= 0x1E && u <= 0x26) return static_cast<uint16_t>(0x02 + (u - 0x1E));    // 1..9
    if (u >= 0x3A && u <= 0x43) return static_cast<uint16_t>(0x3B + (u - 0x3A));    // F1..F10
    switch (u) {
        case 0x27: return 0x0B;  case 0x28: return 0x1C;  case 0x29: return 0x01;  case 0x2A: return 0x0E;
        case 0x2B: return 0x0F;  case 0x2C: return 0x39;  case 0x2D: return 0x0C;  case 0x2E: return 0x0D;
        case 0x2F: return 0x1A;  case 0x30: return 0x1B;  case 0x31: return 0x2B;  case 0x32: return 0x2B;
        case 0x33: return 0x27;  case 0x34: return 0x28;  case 0x35: return 0x29;  case 0x36: return 0x33;
        case 0x37: return 0x34;  case 0x38: return 0x35;  case 0x39: return 0x3A;
        case 0x44: return 0x57;  case 0x45: return 0x58;                          // F11, F12
        case 0x46: return 0x137; case 0x47: return 0x46;                          // PrintScreen, ScrollLock
        case 0x49: return 0x152; case 0x4A: return 0x147; case 0x4B: return 0x149; // Insert, Home, PgUp
        case 0x4C: return 0x153; case 0x4D: return 0x14F; case 0x4E: return 0x151; // Delete, End, PgDn
        case 0x4F: return 0x14D; case 0x50: return 0x14B; case 0x51: return 0x150; case 0x52: return 0x148; // setas
        case 0x53: return 0x45;  case 0x54: return 0x135; case 0x55: return 0x37;  case 0x56: return 0x4A;
        case 0x57: return 0x4E;  case 0x58: return 0x11C;
        case 0x59: return 0x4F;  case 0x5A: return 0x50;  case 0x5B: return 0x51;  case 0x5C: return 0x4B;
        case 0x5D: return 0x4C;  case 0x5E: return 0x4D;  case 0x5F: return 0x47;  case 0x60: return 0x48;
        case 0x61: return 0x49;  case 0x62: return 0x52;  case 0x63: return 0x53;
        case 0x64: return 0x56;                          // tecla \| ao lado do Shift esquerdo (ISO/ABNT2)
        case 0x65: return 0x15D;                         // Menu
        case 0x87: return 0x73;                          // /? do ABNT2 (International1)
        case 0x85: return 0x7E;                          // . do teclado numerico ABNT2
        default: return 0;
    }
}
// Modificadores do byte 0 do relatorio boot: LCtrl LShift LAlt LGUI RCtrl RShift RAlt(AltGr) RGUI.
constexpr uint16_t MOD_SET1[8] = {0x1D, 0x2A, 0x38, 0x15B, 0x11D, 0x36, 0x138, 0x15C};

// Diferenca entre dois relatorios boot -> sequencia de scancodes (press/solta).
// Chamado por Controller e testado no simulador.
struct BootKeyboard {
    uint8_t  prev[8] = {};
    uint8_t  rep_key = 0;
    uint64_t rep_next = 0;
    static bool has(const uint8_t* keys, uint8_t u) { for (int i = 0; i < 6; ++i) if (keys[i] == u) return true; return false; }
    static void emit(uint16_t sc, bool press, Ps2KeyboardDecoder& kbd, EventQueue& q) {
        if (!sc) return;
        if (sc & 0x100) kbd.feed(0xE0, q);
        kbd.feed(static_cast<uint8_t>((sc & 0x7F) | (press ? 0 : 0x80)), q);
    }
    void report(const uint8_t* r, size_t n, uint64_t now_ms, Ps2KeyboardDecoder& kbd, EventQueue& q) {
        if (n < 8 || r[2] == 0x01) return;               // curto ou ErrorRollOver (teclas demais)
        uint8_t ch = static_cast<uint8_t>(r[0] ^ prev[0]);
        for (int b = 0; b < 8; ++b) if (ch & (1u << b)) emit(MOD_SET1[b], (r[0] >> b) & 1u, kbd, q);
        for (int i = 2; i < 8; ++i) if (prev[i] > 3 && !has(r + 2, prev[i])) emit(usage_to_set1(prev[i]), false, kbd, q);
        for (int i = 2; i < 8; ++i)
            if (r[i] > 3 && !has(prev + 2, r[i])) {
                emit(usage_to_set1(r[i]), true, kbd, q);
                rep_key = r[i];
                rep_next = now_ms + 500;                 // repeticao: 500 ms de espera, depois 30/s
            }
        if (rep_key && !has(r + 2, rep_key)) rep_key = 0;
        for (int i = 0; i < 8; ++i) prev[i] = r[i];
    }
    // O USB nao repete teclas (o PS/2 repete no hardware): repeticao por software.
    void tick(uint64_t now_ms, Ps2KeyboardDecoder& kbd, EventQueue& q) {
        if (!rep_key || now_ms < rep_next) return;
        emit(usage_to_set1(rep_key), true, kbd, q);
        rep_next = now_ms + 33;
    }
};

// ------------------------------------------------------------------ hubs: roteamento
// Route string do USB: um nibble por nivel de hub (bits 0..19). O hub de nivel L (o
// que esta ligado a porta raiz tem L = 0) usa o nibble L para numerar as suas portas.
constexpr uint32_t MAX_HUB_LEVEL = 4;      // cinco niveis de hub: hubs de nivel 0..4
constexpr uint32_t ROUTE_MASK = 0xFFFFF;
// Route string do filho na porta p de um hub com route string hub_route e nivel hub_level.
inline uint32_t child_route(uint32_t hub_route, uint32_t hub_level, uint32_t p) {
    return (hub_route | (p << (4 * hub_level))) & ROUTE_MASK;
}
// Velocidade (campo do xHCI: 1 = plena, 2 = baixa, 3 = alta) a partir do wPortStatus
// de um hub USB 2.0 (bit 9 = baixa, bit 10 = alta).
inline uint32_t hub_port_speed(uint32_t st) {
    if (st & (1u << 10)) return 3;
    if (st & (1u << 9)) return 2;
    return 1;
}

// ------------------------------------------------------------------ controlador
class Controller {
public:
    static constexpr int MAX_DEVS = 16, MAX_HID = 8, NBUF = 4, BUFSZ = 64;
    // Dispositivo na arvore: a porta raiz por onde se chega, a route string, o nivel
    // (hubs acima), e o hub pai (slot e porta dele, e a velocidade dele).
    struct Route {
        uint32_t root_port = 0, route = 0, level = 0;
        uint32_t hub_slot = 0, hub_port = 0, hub_speed = 0;
    };

    struct Hid {
        uint8_t  slot = 0, dci = 0, iface = 0, speed = 0;
        uint16_t mps = 0;
        bool     keyboard = false, dead = false;
        Ring     ring{};
        uint8_t* buf = nullptr;
        hid::Device desc{};
        hid::PadState pad{};
        hid::TouchState touch{};
        hid::PointerState ptr{};
        inmap::PadMapper map{};
        inmap::TouchGestures gest{};
        BootKeyboard kb{};
    };

    int keyboards = 0, mice = 0, tablets = 0, pads = 0, touches = 0, devices = 0, hubs = 0;
    uint32_t rep_kbd = 0, rep_ptr = 0, rep_other = 0, errors = 0;    // relatorios recebidos (diagnostico)
    int32_t  last_x = -1, last_y = -1;                               // ultima posicao absoluta (0..65535)
    uint16_t vendor = 0, device_id = 0;
    char log[192] = "";

    bool init(pci::ConfigAccess& a, const pci::Device& d) {
        vendor = d.vendor; device_id = d.device;
        if (d.bar_io[0] || !d.bar[0]) return fail("BAR0 invalida");
        pci::enable(a, d);
        cap_ = static_cast<uintptr_t>(d.bar[0]);
        uint32_t caplen = r32(cap_) & 0xFF;
        op_ = cap_ + caplen;
        rt_ = cap_ + (r32(cap_ + 0x18) & ~0x1Fu);
        db_ = cap_ + (r32(cap_ + 0x14) & ~0x3u);
        uint32_t hcs1 = r32(cap_ + 0x04), hcs2 = r32(cap_ + 0x08), hcc1 = r32(cap_ + 0x10);
        max_slots_ = hcs1 & 0xFF;
        max_ports_ = (hcs1 >> 24) & 0xFF;
        ctx_ = (hcc1 & 4) ? 64 : 32;
        if (max_slots_ > MAX_DEVS) max_slots_ = MAX_DEVS;
        handoff(hcc1);
        // para e reinicia
        w32(op_ + 0x00, r32(op_ + 0x00) & ~1u);
        if (!wait_bits(op_ + 0x04, 1, 1, 50)) return fail("nao parou (HCH)");
        w32(op_ + 0x00, 2u);
        if (!wait_bits(op_ + 0x00, 2, 0, 1000) || !wait_bits(op_ + 0x04, 1u << 11, 0, 1000)) return fail("reset nao terminou");
        w32(op_ + 0x38, (r32(op_ + 0x38) & ~0xFFu) | max_slots_);
        // DCBAA + buffers de rascunho do controlador
        dcbaa_ = static_cast<uint64_t*>(dma_alloc(2048, 4096));
        if (!dcbaa_) return fail("sem memoria DMA");
        uint32_t nscratch = (((hcs2 >> 21) & 0x1F) << 5) | ((hcs2 >> 27) & 0x1F);
        if (nscratch) {
            uint32_t ps = r32(op_ + 0x08) & 0xFFFF;
            size_t page = 4096;
            while (ps && !(ps & 1)) { ps >>= 1; page <<= 1; }
            uint64_t* arr = static_cast<uint64_t*>(dma_alloc(8 * nscratch, 64));
            if (!arr) return fail("sem memoria DMA (rascunho)");
            for (uint32_t i = 0; i < nscratch; ++i) {
                void* pg = dma_alloc(page, page);
                if (!pg) return fail("sem memoria DMA (paginas de rascunho)");
                arr[i] = phys(pg);
            }
            dcbaa_[0] = phys(arr);
        }
        w64(op_ + 0x30, phys(dcbaa_));
        // anel de comandos
        if (!cmd_.alloc(64)) return fail("sem memoria DMA (comandos)");
        w64(op_ + 0x18, phys(cmd_.t) | 1u);
        // anel de eventos (um segmento) no interruptor 0
        ev_ = static_cast<Trb*>(dma_alloc(EVN * sizeof(Trb), EVN * sizeof(Trb)));
        ErstEntry* erst = static_cast<ErstEntry*>(dma_alloc(sizeof(ErstEntry), 64));
        if (!ev_ || !erst) return fail("sem memoria DMA (eventos)");
        erst->base = phys(ev_);
        erst->size = EVN;
        uintptr_t ir = rt_ + 0x20;
        w32(ir + 0x08, 1);
        w64(ir + 0x18, phys(ev_));
        w64(ir + 0x10, phys(erst));
        w32(ir + 0x00, r32(ir + 0x00) | 1u);               // limpa IP (sem IRQ: IE fica 0)
        // liga
        w32(op_ + 0x00, 1u);
        if (!wait_bits(op_ + 0x04, 1, 0, 100)) return fail("nao ligou");
        uint32_t cc = 0, sl = 0;
        if (!command(0, 0, 0, TRB_NOOP_CMD << 10, cc, sl) || cc != CC_SUCCESS) return fail("anel de comandos nao responde");
        // portas raiz: energia e tempo para detectar conexoes
        bool powered = false;
        for (uint32_t p = 1; p <= max_ports_; ++p) {
            uint32_t v = portsc(p);
            if (!(v & (1u << 9))) { set_portsc(p, (v & PORT_KEEP) | (1u << 9)); powered = true; }
        }
        delay_ms(powered ? 120 : 60);
        for (uint32_t p = 1; p <= max_ports_ && devices < MAX_DEVS; ++p) {
            if (!(portsc(p) & 1u)) continue;
            attach(p);
        }
        summarize();
        return true;
    }

    // Le os eventos pendentes e transforma relatorios HID em eventos de entrada.
    void poll(EventQueue& q, Ps2KeyboardDecoder& kbd, uint64_t now_ms) {
        Trb e{};
        while (next_event(e)) {
            if (trb_type(e) != EV_TRANSFER) continue;
            uint32_t slot = e.ctrl >> 24, dci = (e.ctrl >> 16) & 31, cc = e.status >> 24;
            Hid* h = find_hid(slot, dci);
            if (!h || h->dead) continue;
            const Trb* t = reinterpret_cast<const Trb*>(static_cast<uintptr_t>(static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32)));
            if (cc != CC_SUCCESS && cc != CC_SHORT) { h->dead = true; ++errors; continue; }   // STALL/erro: interface sai de cena
            uint8_t* data = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(static_cast<uint64_t>(t->p0) | (static_cast<uint64_t>(t->p1) << 32)));
            uint32_t req = t->status & 0x1FFFF, resid = e.status & 0xFFFFFF;
            size_t len = resid <= req ? req - resid : 0;
            deliver(*h, data, len, now_ms, kbd, q);
            queue_in(*h, data);                              // devolve o buffer ao endpoint
        }
        for (int i = 0; i < nhid_; ++i) {
            Hid& h = hid_[i];
            if (h.dead) continue;
            if (h.keyboard) h.kb.tick(now_ms, kbd, q);
            else if (h.desc.kind == hid::Kind::GAMEPAD) h.map.idle(h.pad, now_ms, q);
            else if (h.desc.kind == hid::Kind::TOUCH) h.gest.idle(now_ms, q);
        }
    }

private:
    static constexpr uint32_t EVN = 128;
    // PORTSC: bits que se preservam ao escrever (PP, PIC, WCE/WDE/WOE); os de
    // "escreva 1 para limpar" (PED e CSC..CEC) e PR/LWS vao como 0.
    static constexpr uint32_t PORT_KEEP = (1u << 9) | (3u << 14) | (7u << 25);

    uintptr_t cap_ = 0, op_ = 0, rt_ = 0, db_ = 0;
    uint32_t  max_slots_ = 0, max_ports_ = 0, ctx_ = 32;
    uint64_t* dcbaa_ = nullptr;
    Ring      cmd_{};
    Trb*      ev_ = nullptr;
    uint32_t  ev_idx_ = 0, ev_cycle_ = 1;
    struct Dev { uint32_t slot = 0, port = 0, speed = 0, max_dci = 1; Ring ep0{}; uint8_t* in = nullptr; uint8_t* out = nullptr; };
    Dev dev_[MAX_DEVS]{};
    Hid hid_[MAX_HID]{};
    int nhid_ = 0;

    static uint32_t r32(uintptr_t a) { return *reinterpret_cast<volatile uint32_t*>(a); }
    static void w32(uintptr_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(a) = v; }
    static void w64(uintptr_t a, uint64_t v) { w32(a, static_cast<uint32_t>(v)); w32(a + 4, static_cast<uint32_t>(v >> 32)); }
    uint32_t portsc(uint32_t p) const { return r32(op_ + 0x400 + 0x10 * (p - 1)); }
    void set_portsc(uint32_t p, uint32_t v) { w32(op_ + 0x400 + 0x10 * (p - 1), v); }

    static void delay_ms(uint32_t ms) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * ms;
        while (hal::read_ticks() < end) hal::cpu_relax();
    }
    static bool wait_bits(uintptr_t reg, uint32_t mask, uint32_t want, uint32_t ms) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * ms;
        while ((r32(reg) & mask) != (want ? mask : 0)) {
            if (hal::read_ticks() > end) return false;
            hal::cpu_relax();
        }
        return true;
    }
    bool fail(const char* why) {
        kstd::strcpy_safe(log, "falhou: ", sizeof(log));
        kstd::strcat_safe(log, why, sizeof(log));
        return false;
    }

    // Tira o controlador do BIOS/UEFI (capacidade estendida 1, USB Legacy Support).
    void handoff(uint32_t hcc1) {
        uint32_t off = (hcc1 >> 16) << 2;
        for (int guard = 0; off && guard < 64; ++guard) {
            uintptr_t p = cap_ + off;
            uint32_t v = r32(p);
            if ((v & 0xFF) == 1) {
                w32(p, v | (1u << 24));                                   // pedido do SO
                uint64_t end = hal::read_ticks() + hal::ticks_per_second();
                while ((r32(p) & (1u << 16)) && hal::read_ticks() < end) hal::cpu_relax();
                w32(p, (r32(p) & ~(1u << 16)) | (1u << 24));
                uint32_t ctl = r32(p + 4);
                w32(p + 4, (ctl & 0xFFFF1FEEu) | 0xE0000000u);           // sem SMI do firmware
                return;
            }
            uint32_t next = (v >> 8) & 0xFF;
            off = next ? off + (next << 2) : 0;
        }
    }

    bool next_event(Trb& out) {
        Trb& e = ev_[ev_idx_];
        mb();
        if ((e.ctrl & 1u) != ev_cycle_) return false;
        out = e;
        if (++ev_idx_ == EVN) { ev_idx_ = 0; ev_cycle_ ^= 1; }
        w64(rt_ + 0x20 + 0x18, phys(&ev_[ev_idx_]) | 8u);              // ERDP + EHB
        return true;
    }
    bool wait_event(uint32_t type, uint64_t trb, Trb& out, uint32_t ms) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * ms;
        while (hal::read_ticks() < end) {
            Trb e{};
            if (!next_event(e)) { hal::cpu_relax(); continue; }
            uint64_t p = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
            if (trb_type(e) == type && p == trb) { out = e; return true; }
        }
        return false;
    }
    bool command(uint32_t p0, uint32_t p1, uint32_t st, uint32_t ctrl, uint32_t& cc, uint32_t& slot) {
        Trb* t = cmd_.push(p0, p1, st, ctrl);
        mb();
        w32(db_, 0);
        Trb e{};
        if (!wait_event(EV_COMMAND, phys(t), e, 500)) return false;
        cc = e.status >> 24;
        slot = e.ctrl >> 24;
        return true;
    }

    uint32_t* ictx(Dev& d, int idx) { return reinterpret_cast<uint32_t*>(d.in + static_cast<size_t>(idx) * ctx_); }
    void clear_in(Dev& d) { for (size_t i = 0; i < 33 * ctx_; ++i) d.in[i] = 0; }

    // Transferencia de controle no EP0 (com estagio de dados IN opcional).
    bool control(Dev& d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void* buf) {
        bool in = (rt & 0x80) != 0;
        uint32_t trt = len ? (in ? 3u : 2u) : 0u;
        d.ep0.push(static_cast<uint32_t>(rt) | (static_cast<uint32_t>(req) << 8) | (static_cast<uint32_t>(val) << 16),
                   static_cast<uint32_t>(idx) | (static_cast<uint32_t>(len) << 16), 8,
                   (TRB_SETUP << 10) | C_IDT | (trt << 16));
        if (len) {
            uint64_t a = phys(buf);
            d.ep0.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), len, (TRB_DATA << 10) | (in ? 1u << 16 : 0u));
        }
        Trb* st = d.ep0.push(0, 0, 0, (TRB_STATUS << 10) | C_IOC | ((len && in) ? 0u : 1u << 16));
        mb();
        w32(db_ + 4 * d.slot, 1);
        Trb e{};
        if (!wait_event(EV_TRANSFER, phys(st), e, 500)) return false;
        uint32_t cc = e.status >> 24;
        return cc == CC_SUCCESS || cc == CC_SHORT;
    }

    void attach(uint32_t port) {
        uint32_t v = portsc(port);
        if (!(v & 2u)) {                                     // USB 2: reset da porta para habilitar
            set_portsc(port, (v & PORT_KEEP) | (1u << 4));
            uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 4;
            while (!(portsc(port) & (1u << 21)) && hal::read_ticks() < end) hal::cpu_relax();
            delay_ms(10);
        }
        v = portsc(port);
        set_portsc(port, (v & PORT_KEEP) | (0x7Fu << 17));  // limpa os bits de mudanca
        v = portsc(port);
        if (!(v & 1u) || !(v & 2u)) return;
        Route r;
        r.root_port = port;
        enumerate(r, (v >> 10) & 0xF);
    }

    // Enumera um dispositivo (ligado a porta raiz ou a um hub): slot, endereco, descritores,
    // configuracao, interfaces HID e, se for hub, as portas dele. False se algo falhar.
    bool enumerate(const Route& r, uint32_t speed) {
        if (devices >= MAX_DEVS) return false;
        uint32_t cc = 0, slot = 0;
        if (!command(0, 0, 0, TRB_ENABLE_SLOT << 10, cc, slot) || cc != CC_SUCCESS || !slot || slot > max_slots_) return false;
        Dev& d = dev_[devices];
        d.slot = slot; d.port = r.root_port; d.speed = speed;
        d.out = static_cast<uint8_t*>(dma_alloc(32 * ctx_, 4096));
        d.in = static_cast<uint8_t*>(dma_alloc(33 * ctx_, 4096));
        if (!d.out || !d.in || !d.ep0.alloc(32)) return false;
        dcbaa_[slot] = phys(d.out);
        uint32_t mps0 = speed >= 4 ? 512 : (speed == 3 ? 64 : 8);
        clear_in(d);
        ictx(d, 0)[1] = 3;                                   // adiciona slot (A0) e EP0 (A1)
        ictx(d, 1)[0] = (speed << 20) | (1u << 27) | (r.route & ROUTE_MASK);
        ictx(d, 1)[1] = r.root_port << 16;
        // LS/FS atras de um hub de alta velocidade: o hub pai faz a traducao (TT)
        if (r.hub_slot && speed <= 2 && r.hub_speed == 3) ictx(d, 1)[2] = r.hub_slot | (r.hub_port << 8);
        uint32_t* ep0 = ictx(d, 2);
        ep0[1] = (3u << 1) | (4u << 3) | (mps0 << 16);       // CErr 3, controle
        uint64_t rg = phys(d.ep0.t) | 1u;
        ep0[2] = static_cast<uint32_t>(rg); ep0[3] = static_cast<uint32_t>(rg >> 32);
        ep0[4] = 8;
        uint64_t ia = phys(d.in);
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_ADDRESS << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) return false;
        alignas(64) static uint8_t desc[512];
        if (!control(d, 0x80, 6, 0x0100, 0, 8, desc)) return false;
        uint8_t dev_class = desc[4];                         // bDeviceClass (9 = hub)
        if (desc[7] && desc[7] != mps0 && speed <= 2) {      // full speed: tamanho real do EP0
            clear_in(d);
            ictx(d, 0)[1] = 2;
            ep0[1] = (3u << 1) | (4u << 3) | (static_cast<uint32_t>(desc[7]) << 16);
            ep0[2] = static_cast<uint32_t>(rg); ep0[3] = static_cast<uint32_t>(rg >> 32); ep0[4] = 8;
            if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_EVAL_CTX << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) return false;
        }
        ++devices;
        if (!control(d, 0x80, 6, 0x0200, 0, 9, desc)) return false;
        uint32_t total = desc[2] | (static_cast<uint32_t>(desc[3]) << 8);
        if (total > sizeof(desc)) total = sizeof(desc);
        if (total < 9 || !control(d, 0x80, 6, 0x0200, 0, static_cast<uint16_t>(total), desc)) return false;
        uint8_t cfg_value = desc[5];
        if (!control(d, 0x00, 9, cfg_value, 0, 0, nullptr)) return false;
        // interfaces HID (alternativa 0) com endpoint de interrupcao IN; interface de hub (classe 9)
        struct If { uint8_t num, sub, proto, ep, interval; uint16_t mps, rlen; bool ok; };
        If cur{};
        bool in_alt0 = false, is_hub = dev_class == 9;
        for (uint32_t i = 0; i + 2 <= total && desc[i] >= 2; i += desc[i]) {
            uint8_t len = desc[i], type = desc[i + 1];
            if (i + len > total) break;
            if (type == 4 && len >= 9) {
                if (cur.ok) add_hid(d, cur.num, cur.sub, cur.proto, cur.ep, cur.mps, cur.interval, cur.rlen);
                cur = If{};
                if (desc[i + 5] == 9) is_hub = true;
                in_alt0 = desc[i + 3] == 0 && desc[i + 5] == 3;
                if (in_alt0) { cur.num = desc[i + 2]; cur.sub = desc[i + 6]; cur.proto = desc[i + 7]; }
            } else if (type == 0x21 && len >= 9 && in_alt0) {
                cur.rlen = static_cast<uint16_t>(desc[i + 7] | (desc[i + 8] << 8));
            } else if (type == 5 && len >= 7 && in_alt0 && !cur.ok && (desc[i + 2] & 0x80) && (desc[i + 3] & 3) == 3) {
                cur.ep = desc[i + 2] & 0x0F;
                cur.mps = static_cast<uint16_t>((desc[i + 4] | (desc[i + 5] << 8)) & 0x7FF);
                cur.interval = desc[i + 6];
                cur.ok = cur.ep != 0;
            }
        }
        if (cur.ok) add_hid(d, cur.num, cur.sub, cur.proto, cur.ep, cur.mps, cur.interval, cur.rlen);
        // o buffer `desc` e estatico: so e lido ate aqui, porque a recursao para os filhos o reescreve
        if (is_hub) hub_setup(d, r);
        return true;
    }

    // ------------------------------------------------------------ hubs
    // Le as portas do hub: energia, reset de cada porta com dispositivo, e enumera o que
    // respondeu. O buffer de DMA vem do arena (o hub recursivo nao reusa buffers).
    void hub_setup(Dev& d, const Route& r) {
        if (d.speed >= 4 || r.level > MAX_HUB_LEVEL) return;   // SuperSpeed e nivel 6 ou mais: fora do escopo
        uint8_t* buf = static_cast<uint8_t*>(dma_alloc(64, 64));
        if (!buf) return;
        if (!control(d, 0xA0, 6, 0x2900, 0, 16, buf) || buf[1] != 0x29) return;   // GET_DESCRIPTOR(hub)
        uint32_t nports = buf[2] > 15 ? 15 : buf[2];          // a route string guarda a porta em um nibble
        uint32_t pwr_ms = 2u * buf[5];                        // bPwrOn2PwrGood, em unidades de 2 ms
        if (!nports || !hub_configure(d, nports)) return;
        ++hubs;
        for (uint32_t p = 1; p <= nports; ++p) control(d, 0x23, 3, 8, static_cast<uint16_t>(p), 0, nullptr);   // SET_FEATURE PORT_POWER
        delay_ms(pwr_ms + 20);
        for (uint32_t p = 1; p <= nports && devices < MAX_DEVS; ++p) {
            uint32_t st = hub_status(d, p, buf);
            if (!(st & 1u)) continue;                         // sem dispositivo na porta
            control(d, 0x23, 3, 4, static_cast<uint16_t>(p), 0, nullptr);                          // SET_FEATURE PORT_RESET
            uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 10;                       // ate 100 ms
            do { st = hub_status(d, p, buf); } while (!((st >> 16) & 0x10) && hal::read_ticks() < end);
            control(d, 0x23, 1, 20, static_cast<uint16_t>(p), 0, nullptr);                         // CLEAR_FEATURE C_PORT_RESET
            control(d, 0x23, 1, 16, static_cast<uint16_t>(p), 0, nullptr);                         // CLEAR_FEATURE C_PORT_CONNECTION
            st = hub_status(d, p, buf);
            if (!(st & 2u)) continue;                         // reset nao habilitou a porta
            Route c;
            c.root_port = r.root_port;
            c.route = child_route(r.route, r.level, p);
            c.level = r.level + 1;
            c.hub_slot = d.slot; c.hub_port = p; c.hub_speed = d.speed;
            enumerate(c, hub_port_speed(st));
        }
    }

    // Evaluate Context com o bit Hub e o numero de portas no contexto de slot.
    bool hub_configure(Dev& d, uint32_t nports) {
        clear_in(d);
        ictx(d, 0)[1] = 1;                                    // so o slot (A0)
        const uint32_t* out_slot = reinterpret_cast<const uint32_t*>(d.out);
        uint32_t* sl = ictx(d, 1);
        for (int k = 0; k < 4; ++k) sl[k] = out_slot[k];
        sl[0] |= 1u << 26;                                    // Hub
        sl[1] = (sl[1] & 0x00FFFFFFu) | (nports << 24);       // Number of Ports
        uint64_t ia = phys(d.in);
        uint32_t cc = 0, slot = 0;
        return command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_EVAL_CTX << 10) | (d.slot << 24), cc, slot) && cc == CC_SUCCESS;
    }

    // GET_STATUS da porta p: wPortStatus na metade baixa e wPortChange na alta. 0 se falhar.
    uint32_t hub_status(Dev& d, uint32_t p, uint8_t* buf) {
        if (!control(d, 0xA3, 0, 0, static_cast<uint16_t>(p), 4, buf)) return 0;
        return buf[0] | (static_cast<uint32_t>(buf[1]) << 8) | (static_cast<uint32_t>(buf[2]) << 16) | (static_cast<uint32_t>(buf[3]) << 24);
    }

    void add_hid(Dev& d, uint8_t iface, uint8_t sub, uint8_t proto, uint8_t ep, uint16_t mps, uint8_t binterval, uint16_t rlen) {
        if (nhid_ >= MAX_HID || !mps) return;
        Hid& h = hid_[nhid_];
        h = Hid{};
        h.slot = static_cast<uint8_t>(d.slot); h.iface = iface; h.speed = static_cast<uint8_t>(d.speed);
        h.dci = static_cast<uint8_t>(ep * 2 + 1);
        h.mps = mps > BUFSZ ? BUFSZ : mps;
        if (sub == 1 && proto == 1) {
            h.keyboard = true;
            if (!control(d, 0x21, 0x0B, 0, iface, 0, nullptr)) return;   // SET_PROTOCOL(boot)
            control(d, 0x21, 0x0A, 0, iface, 0, nullptr);                // SET_IDLE(0): so mudancas
        } else {
            alignas(64) static uint8_t rd[1024];
            if (!rlen || rlen > sizeof(rd) || !control(d, 0x81, 6, 0x2200, iface, rlen, rd)) return;
            if (!hid::parse(rd, rlen, h.desc) || h.desc.kind == hid::Kind::UNKNOWN || h.desc.kind == hid::Kind::KEYBOARD) return;
        }
        // Configure Endpoint: interrupcao IN
        uint32_t interval;
        if (d.speed <= 2) {                                      // FS/LS: bInterval em ms -> 2^x * 125 us
            uint32_t us8 = static_cast<uint32_t>(binterval ? binterval : 1) * 8, x = 0;
            while ((2u << x) <= us8 && x < 10) ++x;
            interval = x < 3 ? 3 : x;
        } else {
            interval = binterval ? static_cast<uint32_t>(binterval - 1) : 0;
            if (interval > 15) interval = 15;
        }
        if (!h.ring.alloc(16)) return;
        h.buf = static_cast<uint8_t*>(dma_alloc(NBUF * BUFSZ, 64));
        if (!h.buf) return;
        if (h.dci > d.max_dci) d.max_dci = h.dci;
        clear_in(d);
        ictx(d, 0)[1] = 1u | (1u << h.dci);
        const uint32_t* out_slot = reinterpret_cast<const uint32_t*>(d.out);
        uint32_t* sl = ictx(d, 1);
        for (int k = 0; k < 4; ++k) sl[k] = out_slot[k];
        sl[0] = (sl[0] & ~(31u << 27)) | (d.max_dci << 27);
        sl[3] = 0;
        uint32_t* epc = ictx(d, 1 + h.dci);
        epc[0] = interval << 16;
        epc[1] = (3u << 1) | (7u << 3) | (static_cast<uint32_t>(mps) << 16);
        uint64_t r = phys(h.ring.t) | 1u;
        epc[2] = static_cast<uint32_t>(r); epc[3] = static_cast<uint32_t>(r >> 32);
        epc[4] = static_cast<uint32_t>(mps) | (static_cast<uint32_t>(mps) << 16);
        uint64_t ia = phys(d.in);
        uint32_t cc = 0, slot = 0;
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_CONFIG_EP << 10) | (d.slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        for (int b = 0; b < NBUF; ++b) queue_in(h, h.buf + b * BUFSZ);
        ++nhid_;
        if (h.keyboard) ++keyboards;
        else switch (h.desc.kind) {
            case hid::Kind::MOUSE: ++mice; break;
            case hid::Kind::TABLET: ++tablets; break;
            case hid::Kind::GAMEPAD: ++pads; break;
            case hid::Kind::TOUCH: ++touches; break;
            default: break;
        }
    }

    void queue_in(Hid& h, uint8_t* buf) {
        uint64_t a = phys(buf);
        h.ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), h.mps, (TRB_NORMAL << 10) | C_IOC | C_ISP);
        mb();
        w32(db_ + 4u * h.slot, h.dci);
    }

    Hid* find_hid(uint32_t slot, uint32_t dci) {
        for (int i = 0; i < nhid_; ++i) if (hid_[i].slot == slot && hid_[i].dci == dci) return &hid_[i];
        return nullptr;
    }

    void deliver(Hid& h, const uint8_t* r, size_t n, uint64_t now_ms, Ps2KeyboardDecoder& kbd, EventQueue& q) {
        if (h.keyboard) { ++rep_kbd; h.kb.report(r, n, now_ms, kbd, q); return; }
        switch (h.desc.kind) {
            case hid::Kind::GAMEPAD: ++rep_other; if (hid::decode_pad(h.desc, r, n, h.pad)) h.map.update(h.pad, now_ms, q); break;
            case hid::Kind::TOUCH: ++rep_other; if (hid::decode_touch(h.desc, r, n, h.touch)) h.gest.update(h.touch, now_ms, q); break;
            default:
                ++rep_ptr;
                if (hid::decode_pointer(h.desc, r, n, h.ptr)) {
                    if (h.ptr.absolute) { last_x = h.ptr.x; last_y = h.ptr.y; }
                    InputEvent e;
                    e.type = InputEvent::Type::MOUSE;
                    e.buttons = h.ptr.buttons;
                    e.wheel = static_cast<int8_t>(h.ptr.wheel > 0 ? 1 : (h.ptr.wheel < 0 ? -1 : 0));
                    if (h.ptr.absolute) { e.absolute = 1; e.dx = h.ptr.x; e.dy = h.ptr.y; } else { e.dx = h.ptr.dx; e.dy = h.ptr.dy; }
                    q.push(e);
                }
                break;
        }
    }

    void summarize() {
        log[0] = '\0';
        kstd::cat_u64(log, max_ports_, sizeof(log));
        kstd::strcat_safe(log, " portas, ", sizeof(log));
        kstd::cat_u64(log, static_cast<uint64_t>(devices), sizeof(log));
        kstd::strcat_safe(log, devices == 1 ? " dispositivo" : " dispositivos", sizeof(log));
        auto part = [&](int n, const char* one, const char* many) {
            if (!n) return;
            kstd::strcat_safe(log, ", ", sizeof(log));
            kstd::cat_u64(log, static_cast<uint64_t>(n), sizeof(log));
            kstd::strcat_safe(log, " ", sizeof(log));
            kstd::strcat_safe(log, n == 1 ? one : many, sizeof(log));
        };
        part(hubs, "hub", "hubs");
        part(keyboards, "teclado", "teclados");
        part(mice, "mouse", "mouses");
        part(tablets, "tablet", "tablets");
        part(touches, "tela de toque", "telas de toque");
        part(pads, "controle", "controles");
    }
};

// Todos os controladores xHCI do PCI (classe 0C/03, interface 30).
struct Bus {
    static constexpr int MAX = 2;
    Controller c[MAX]{};
    int n = 0;
    char desc[200] = "";
    int count(int Controller::* f) const { int s = 0; for (int i = 0; i < n; ++i) s += c[i].*f; return s; }
    void init(pci::ConfigAccess& a) {
        int seen = 0;
        pci::for_each(a, [&](const pci::Device& d) {
            if (d.cls != 0x0C || d.subcls != 0x03 || d.progif != 0x30 || n >= MAX) return;
            ++seen;
            if (c[n].init(a, d)) ++n;
            else { kstd::strcpy_safe(desc, c[n].log, sizeof(desc)); c[n] = Controller{}; }
        });
        if (n) {
            desc[0] = '\0';
            for (int i = 0; i < n; ++i) {
                if (i) kstd::strcat_safe(desc, "; ", sizeof(desc));
                kstd::strcat_safe(desc, c[i].log, sizeof(desc));
            }
        } else if (!seen) {
            kstd::strcpy_safe(desc, "sem controlador xHCI", sizeof(desc));
        }
    }
    void poll(EventQueue& q, Ps2KeyboardDecoder& kbd, uint64_t now_ms) { for (int i = 0; i < n; ++i) c[i].poll(q, kbd, now_ms); }
    // Estado para o comando "usb": controladores, dispositivos e relatorios recebidos.
    void status(char* out, size_t cap) const {
        kstd::strcpy_safe(out, desc, cap);
        for (int i = 0; i < n; ++i) {
            const Controller& k = c[i];
            kstd::strcat_safe(out, i ? " | " : "; relatorios: teclado ", cap);
            if (i) kstd::strcat_safe(out, "teclado ", cap);
            kstd::cat_u64(out, k.rep_kbd, cap);
            kstd::strcat_safe(out, ", ponteiro ", cap);
            kstd::cat_u64(out, k.rep_ptr, cap);
            kstd::strcat_safe(out, ", outros ", cap);
            kstd::cat_u64(out, k.rep_other, cap);
            if (k.last_x >= 0) {
                kstd::strcat_safe(out, ", ultima posicao absoluta ", cap);
                kstd::cat_u64(out, static_cast<uint64_t>(k.last_x), cap);
                kstd::strcat_safe(out, ",", cap);
                kstd::cat_u64(out, static_cast<uint64_t>(k.last_y), cap);
            }
            if (k.errors) { kstd::strcat_safe(out, ", erros ", cap); kstd::cat_u64(out, k.errors, cap); }
        }
    }
};

} // namespace xhci
