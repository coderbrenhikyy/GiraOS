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
// Por consulta (polling): sem MSI/MSI-X nem IRQ; o anel de eventos e lido a
// cada quadro. Limites (documentados em docs/ESTADO-v1.3.md): sem hubs USB
// (so portas raiz), sem isocrono (audio e camera UVC nao). [v2.5] Bulk para
// pendrives/HDs USB (classe 08h, SCSI transparente, Bulk-Only): os endpoints
// bulk sao configurados aqui e o protocolo BBB/SCSI fica em usb_msc.hpp,
// sem recuperacao de endpoint travado (STALL desliga aquela interface), e
// memoria DMA estatica com endereco fisico = virtual (mapa identidade) e
// coerente (QEMU; PCIe nao coerente, como no Raspberry Pi 4, exigiria
// manutencao de cache).
#include "pci.hpp"
#include "hal.hpp"
#include "hid.hpp"
#include "input_map.hpp"
#include "ps2_keyboard.hpp"
#include "usb_msc.hpp"
#include "../net/usb_tethering.hpp"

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
    TRB_ENABLE_SLOT = 9, TRB_DISABLE_SLOT = 10, TRB_ADDRESS = 11, TRB_CONFIG_EP = 12, TRB_EVAL_CTX = 13, TRB_RESET_EP = 14, TRB_STOP_EP = 15, TRB_SET_DEQ = 16, TRB_NOOP_CMD = 23,
    EV_TRANSFER = 32, EV_COMMAND = 33, EV_PORT = 34,
    CC_SUCCESS = 1, CC_SHORT = 13, CC_STOPPED = 26,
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
    // v4.8: o arenal de DMA e de bump (sem liberar); reaproveitar o anel evita esgotar a memoria a cada replug do aparelho.
    void reset() {
        for (uint32_t i = 0; i < n; ++i) t[i] = Trb{};
        uint64_t a = phys(t);
        t[n - 1].p0 = static_cast<uint32_t>(a); t[n - 1].p1 = static_cast<uint32_t>(a >> 32);
        t[n - 1].ctrl = (TRB_LINK << 10) | 2u;
        idx = 0; cycle = 1;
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

// ------------------------------------------------------------------ controlador
class Controller {
public:
    static constexpr int MAX_DEVS = 8, MAX_HID = 8, NBUF = 4, BUFSZ = 64, MAX_MSC = 2;
    static constexpr uint32_t MSC_BOUNCE = 32 * 1024;   // potencia de 2 alinhada: nunca cruza 64 KiB

    // [v2.5] Armazenamento em massa USB (Bulk-Only Transport).
    struct Msc {
        Controller* hc = nullptr;
        uint8_t  slot = 0, dci_in = 0, dci_out = 0, iface = 0;
        uint16_t mps_in = 0, mps_out = 0;
        Ring     rin{}, rout{};
        uint8_t* bounce = nullptr;
        bool     dead = false;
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

    int keyboards = 0, mice = 0, tablets = 0, pads = 0, touches = 0, devices = 0, disks = 0;
    // v1.9: inventario USB (descritor de dispositivo + classes das interfaces), usado pela
    // deteccao de Bluetooth, Wi-Fi USB e sintonizadores de TV/radio (arch/wireless_db.hpp).
    struct UsbInfo {
        uint16_t vid = 0, pid = 0, bcd = 0;
        uint8_t  cls = 0, sub = 0, proto = 0, speed = 0, port = 0, nif = 0, slot = 0;
        uint8_t  ifc[6][3]{};
    };
    static constexpr int MAX_USB_INFO = 16;
    UsbInfo usb_info[MAX_USB_INFO]{};
    int     n_usb_info = 0;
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
        // [v2.5] O anel de eventos e compartilhado com as transferencias bulk
        // (disco USB) feitas por outra thread: quem le o anel segura a trava.
        // Se um disco esta no meio de uma transferencia, este quadro pula e os
        // relatorios HID que chegarem ficam em deferred_ ate a proxima chamada.
        if (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) return;
        Trb e{};
        for (int budget = 0; budget < 64 && (pop_deferred(e) || next_event(e)); ++budget) {
            if (trb_type(e) != EV_TRANSFER) continue;
            if (e.ctrl & 4u) continue;                       // Event Data: p0/p1 nao e ponteiro de TRB
            if (handle_gen_int_event(e)) continue;
            if (tether_rx_event(e)) continue;                // v4.8: bulk IN da NIC USB
            uint32_t slot = e.ctrl >> 24, dci = (e.ctrl >> 16) & 31, cc = e.status >> 24;
            Hid* h = find_hid(slot, dci);
            if (!h || h->dead) continue;
            uint64_t tp = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
            if (cc != CC_SUCCESS && cc != CC_SHORT) { count_hid(*h, -1); h->dead = true; ++errors; continue; }   // STALL/erro: interface sai de cena (e deixa de contar; drop_slot nao desconta duas vezes)
            hal::dma_invalidate(h->buf, h->mps);
            uint64_t rlo = reinterpret_cast<uintptr_t>(h->ring.t);
            if (!h->ring.t || h->ring.n < 2 || (tp & 15u) || tp < rlo || tp >= rlo + static_cast<uint64_t>(h->ring.n - 1) * sizeof(Trb)) { ++errors; continue; }
            const Trb* t = reinterpret_cast<const Trb*>(static_cast<uintptr_t>(tp));
            uint64_t dp = static_cast<uint64_t>(t->p0) | (static_cast<uint64_t>(t->p1) << 32);
            uint64_t blo = reinterpret_cast<uintptr_t>(h->buf);
            if (!h->buf || dp < blo || dp >= blo + static_cast<uint64_t>(NBUF) * BUFSZ) { ++errors; continue; }
            uint8_t* data = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(dp));
            uint32_t req = t->status & 0x1FFFF, resid = e.status & 0xFFFFFF;
            size_t len = resid <= req ? req - resid : 0;
            deliver(*h, data, len, now_ms, kbd, q);
            queue_in(*h, data);                              // devolve o buffer ao endpoint
        }
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        scan_ports(now_ms);   // hot-plug (v4.8)
        for (int i = 0; i < nhid_; ++i) {
            Hid& h = hid_[i];
            if (h.dead) continue;
            if (h.keyboard) h.kb.tick(now_ms, kbd, q);
            else if (h.desc.kind == hid::Kind::GAMEPAD) h.map.idle(h.pad, now_ms, q);
            else if (h.desc.kind == hid::Kind::TOUCH) h.gest.idle(now_ms, q);
        }
    }

    int msc_count() const { return nmsc_; }
    usb_msc::BulkTransport msc_transport(int i) {
        usb_msc::BulkTransport t{};
        if (i < 0 || i >= nmsc_) return t;
        t.ctx = &msc_[i];
        t.bulk_out = [](void* c, const void* d, uint32_t n, uint32_t* x) {
            auto* m = static_cast<Msc*>(c);
            return m->hc->bulk(*m, false, const_cast<void*>(d), n, x);
        };
        t.bulk_in = [](void* c, void* d, uint32_t n, uint32_t* x) {
            auto* m = static_cast<Msc*>(c);
            return m->hc->bulk(*m, true, d, n, x);
        };
        return t;   // sem reset_recovery: um STALL desliga o disco (documentado)
    }

    // Transferencia bulk sincrona via buffer de rebate DMA (32 KiB por vez).
    // Marca o Msc como morto; se for um disco (nao a NIC USB), ele deixa de contar em `disks` (drop_slot pula entradas mortas).
    void kill_msc(Msc& m) {
        if (!m.dead && &m >= msc_ && &m < msc_ + MAX_MSC && disks > 0) --disks;
        m.dead = true;
    }
    bool bulk(Msc& m, bool in, void* data, uint32_t len, uint32_t* xferred) {
        if (xferred) *xferred = 0;
        if (m.dead || !m.bounce || (len && !data)) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        bool ok = true;
        uint32_t done = 0;
        auto* p = static_cast<uint8_t*>(data);
        do {
            uint32_t piece = len - done > MSC_BOUNCE ? MSC_BOUNCE : len - done;
            if (!in && piece) memcpy(m.bounce, p + done, piece);
            hal::dma_clean(m.bounce, piece ? piece : 1);
            Ring& r = in ? m.rin : m.rout;
            uint64_t a = phys(m.bounce);
            hal::dma_clean(r.t, r.n * sizeof(Trb));
            Trb* t = r.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), piece, (TRB_NORMAL << 10) | C_IOC | C_ISP);
            hal::dma_clean(r.t, r.n * sizeof(Trb));
            mb();
            w32(db_ + 4u * m.slot, in ? m.dci_in : m.dci_out);
            Trb e{};
            if (!wait_transfer(phys(t), e, 5000)) { ok = false; kill_msc(m); ++errors; break; }
            uint32_t cc = e.status >> 24, resid = e.status & 0xFFFFFF;
            if (cc != CC_SUCCESS && cc != CC_SHORT) { ok = false; kill_msc(m); ++errors; break; }
            uint32_t got = resid <= piece ? piece - resid : 0;
            if (in && got) { hal::dma_invalidate(m.bounce, got); memcpy(p + done, m.bounce, got); }
            done += got;
            if (got < piece) break;                          // pacote curto: fim dos dados
        } while (done < len);
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        if (xferred) *xferred = done;
        return ok;
    }

    // [v4.7] API generica de classe/fabricante (Bluetooth AR3012/btusb, DFU, bulk/interrupt).
    static constexpr int      MAX_GEN_EP    = 16;
    static constexpr uint32_t GEN_BOUNCE    = 4096;
    static constexpr int      GEN_INT_NBUF  = 4;
    static constexpr int      GEN_INT_QUEUE = 8;
    static constexpr uint16_t GEN_INT_MAX   = 264;

    struct GenEp {
        uint8_t  slot = 0, dci = 0, ep_addr = 0, ep_type = 0, interval = 0;
        uint16_t mps = 0;
        bool     active = false, dead = false;
        Ring     ring{};
        uint8_t* bounce = nullptr;
        // Fila de pacotes recebidos em endpoints de interrupcao IN pre-armados.
        uint8_t  qbuf[GEN_INT_QUEUE][GEN_INT_MAX]{};
        uint16_t qlen[GEN_INT_QUEUE]{};
        uint8_t  qhead = 0, qtail = 0, qcount = 0;
    };

    const UsbInfo* find_usb_by_slot(uint8_t slot) const {
        for (int i = 0; i < n_usb_info; ++i)
            if (usb_info[i].slot == slot) return &usb_info[i];
        return nullptr;
    }

    const UsbInfo* find_usb_by_port(uint8_t port) const {
        for (int i = 0; i < n_usb_info; ++i)
            if (usb_info[i].port == port) return &usb_info[i];
        return nullptr;
    }

    // Transferencia de controle generica no EP0 de `slot` (com buffer DMA interno).
    bool control_transfer(uint8_t slot, uint8_t rt, uint8_t req, uint16_t val,
                          uint16_t idx, uint16_t len, void* buf) {
        if (len > GEN_BOUNCE || (len && !buf)) return false;
        Dev* d = find_dev_by_slot(slot);
        if (!d) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        if (!ctrl_bounce_) ctrl_bounce_ = static_cast<uint8_t*>(dma_alloc(GEN_BOUNCE, 64));
        if (!ctrl_bounce_) { __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE); return false; }
        bool in = (rt & 0x80u) != 0;
        if (!in && len) {
            memcpy(ctrl_bounce_, buf, len);
            hal::dma_clean(ctrl_bounce_, len);
        }
        bool ok = control(*d, rt, req, val, idx, len, len ? ctrl_bounce_ : nullptr);
        if (ok && in && len) {
            hal::dma_invalidate(ctrl_bounce_, len);
            memcpy(buf, ctrl_bounce_, len);
        }
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        return ok;
    }

    // Le o descritor de configuracao completo (ate `cap` bytes) do dispositivo em `slot`.
    bool read_config_descriptor(uint8_t slot, uint8_t* out, uint16_t cap, uint16_t* got) {
        if (got) *got = 0;
        if (!out || cap < 9) return false;
        uint8_t hdr[9]{};
        if (!control_transfer(slot, 0x80, 6, 0x0200, 0, 9, hdr)) return false;
        uint16_t total = static_cast<uint16_t>(hdr[2] | (static_cast<uint16_t>(hdr[3]) << 8));
        if (total < 9) return false;
        if (total > cap) total = cap;
        if (!control_transfer(slot, 0x80, 6, 0x0200, 0, total, out)) return false;
        if (got) *got = total;
        return true;
    }

    // Configura um endpoint generico (type: 1=isoc, 2=bulk, 3=interrupt) via TRB_CONFIG_EP.
    bool config_endpoint(uint8_t slot, uint8_t dci, uint8_t ep_addr,
                         uint16_t mps, uint8_t type, uint8_t interval) {
        if (dci < 2 || dci > 31 || mps == 0 || type < 1 || type > 3) return false;
        Dev* d = find_dev_by_slot(slot);
        if (!d) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        GenEp* ep = find_gen_ep(slot, dci);
        if (!ep) {
            for (int i = 0; i < MAX_GEN_EP; ++i) {
                if (!gen_ep_[i].active) { ep = &gen_ep_[i]; break; }
            }
        }
        if (!ep) { __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE); return false; }
        *ep = GenEp{};
        ep->slot = slot; ep->dci = dci; ep->ep_addr = ep_addr;
        ep->ep_type = type; ep->mps = mps; ep->interval = interval;
        const bool is_in = (ep_addr & 0x80u) != 0;
        const bool is_int_in = (type == 3 && is_in);
        if (!ep->ring.alloc(16)) { __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE); return false; }
        const size_t bsz = is_int_in ? static_cast<size_t>(GEN_INT_NBUF) * GEN_INT_MAX : GEN_BOUNCE;
        ep->bounce = static_cast<uint8_t*>(dma_alloc(bsz, 64));
        if (!ep->bounce) { __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE); return false; }

        if (dci > d->max_dci) d->max_dci = dci;
        clear_in(*d);
        ictx(*d, 0)[1] = 1u | (1u << dci);
        const uint32_t* out_slot = reinterpret_cast<const uint32_t*>(d->out);
        uint32_t* sl = ictx(*d, 1);
        for (int k = 0; k < 4; ++k) sl[k] = out_slot[k];
        sl[0] = (sl[0] & ~(31u << 27)) | (d->max_dci << 27);
        sl[3] = 0;

        // xHCI EP Type: 1=IsocOut, 2=BulkOut, 3=IntOut, 5=IsocIn, 6=BulkIn, 7=IntIn
        const uint32_t xhci_type = static_cast<uint32_t>(type) + (is_in ? 4u : 0u);
        uint32_t xhci_interval = 0;
        if (type == 3 || type == 1) {
            if (d->speed <= 2) {
                uint32_t us8 = static_cast<uint32_t>(interval ? interval : 1) * 8u, x = 0;
                while ((2u << x) <= us8 && x < 10) ++x;
                xhci_interval = x < 3 ? 3 : x;
            } else {
                xhci_interval = interval ? static_cast<uint32_t>(interval - 1) : 0;
                if (xhci_interval > 15) xhci_interval = 15;
            }
        }
        uint32_t* epc = ictx(*d, 1 + dci);
        epc[0] = xhci_interval << 16;
        epc[1] = (3u << 1) | (xhci_type << 3) | (static_cast<uint32_t>(mps) << 16);
        uint64_t rp = phys(ep->ring.t) | 1u;
        epc[2] = static_cast<uint32_t>(rp); epc[3] = static_cast<uint32_t>(rp >> 32);
        epc[4] = (type == 2) ? 3072u : (static_cast<uint32_t>(mps) | (static_cast<uint32_t>(mps) << 16));

        uint64_t ia = phys(d->in);
        uint32_t cc = 0, out_sl = 0;
        bool ok = command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0,
                          (TRB_CONFIG_EP << 10) | (static_cast<uint32_t>(slot) << 24), cc, out_sl) &&
                  cc == CC_SUCCESS;
        if (ok) {
            ep->active = true;
            if (is_int_in) {
                for (int b = 0; b < GEN_INT_NBUF; ++b) queue_gen_int_in(*ep, ep->bounce + b * GEN_INT_MAX);
            }
        }
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        return ok;
    }

    // Envia dados (Bulk OUT / Int OUT) no endpoint generico (slot, dci).
    bool transfer_out(uint8_t slot, uint8_t dci, const uint8_t* buf, uint16_t len) {
        if (len && !buf) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        GenEp* ep = find_gen_ep(slot, dci);
        if (!ep || !ep->active || ep->dead || !ep->bounce) {
            __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
            return false;
        }
        bool ok = true;
        uint16_t done = 0;
        do {
            uint32_t rem = static_cast<uint32_t>(len - done);
            uint16_t piece = static_cast<uint16_t>(rem > GEN_BOUNCE ? GEN_BOUNCE : rem);
            if (piece) memcpy(ep->bounce, buf + done, piece);
            hal::dma_clean(ep->bounce, piece ? piece : 1);
            uint64_t a = phys(ep->bounce);
            hal::dma_clean(ep->ring.t, ep->ring.n * sizeof(Trb));
            Trb* t = ep->ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), piece,
                                   (TRB_NORMAL << 10) | C_IOC | C_ISP);
            hal::dma_clean(ep->ring.t, ep->ring.n * sizeof(Trb));
            mb();
            w32(db_ + 4u * slot, dci);
            Trb e{};
            if (!wait_transfer(phys(t), e, 2000)) { ok = false; ep->dead = true; ++errors; break; }
            uint32_t cc = e.status >> 24;
            if (cc != CC_SUCCESS && cc != CC_SHORT) { ok = false; ep->dead = true; ++errors; break; }
            done = static_cast<uint16_t>(done + piece);
        } while (done < len);
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        return ok;
    }

    // Le dados de um endpoint generico IN:
    //  * Interrupt IN (pre-armado): drena eventos pendentes e devolve imediatamente da fila;
    //  * Bulk IN: executa transferencia sincrona com timeout curto (padrao 50 ms).
    bool transfer_in(uint8_t slot, uint8_t dci, uint8_t* buf, uint16_t len, uint16_t* got, uint32_t timeout_ms = 50) {
        if (got) *got = 0;
        if (!buf || len == 0) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        GenEp* ep = find_gen_ep(slot, dci);
        if (!ep || !ep->active || ep->dead || !ep->bounce) {
            __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
            return false;
        }
        if (ep->ep_type == 3 && (ep->ep_addr & 0x80u)) {
            drain_gen_int_events();
            if (ep->qcount == 0) {
                __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
                return false;
            }
            uint16_t n = ep->qlen[ep->qhead];
            if (n > len) n = len;
            memcpy(buf, ep->qbuf[ep->qhead], n);
            ep->qhead = static_cast<uint8_t>((ep->qhead + 1) % GEN_INT_QUEUE);
            --ep->qcount;
            if (got) *got = n;
            __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
            return true;
        }
        uint16_t piece = len > GEN_BOUNCE ? static_cast<uint16_t>(GEN_BOUNCE) : len;
        uint64_t a = phys(ep->bounce);
        hal::dma_clean(ep->ring.t, ep->ring.n * sizeof(Trb));
        Trb* t = ep->ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), piece,
                               (TRB_NORMAL << 10) | C_IOC | C_ISP);
        hal::dma_clean(ep->ring.t, ep->ring.n * sizeof(Trb));
        mb();
        w32(db_ + 4u * slot, dci);
        Trb e{};
        bool ok = wait_transfer(phys(t), e, timeout_ms);
        if (ok) {
            uint32_t cc = e.status >> 24, resid = e.status & 0xFFFFFFu;
            if (cc == CC_SUCCESS || cc == CC_SHORT) {
                uint32_t rx = resid <= piece ? piece - resid : 0;
                if (rx) {
                    hal::dma_invalidate(ep->bounce, rx);
                    memcpy(buf, ep->bounce, rx);
                }
                if (got) *got = static_cast<uint16_t>(rx);
            } else {
                ok = false;
                ++errors;
            }
        }
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        return ok;
    }

    // Reenumera uma porta raiz apos troca de PID (ex.: AR3012 DFU -> HCI).
    // Desabilita o slot antigo, aguarda reconexao na porta e chama attach(port).
    bool reenumerate_port(uint8_t port, uint8_t old_slot, uint32_t wait_ms, uint8_t* new_slot_out) {
        if (new_slot_out) *new_slot_out = 0;
        if (port == 0 || port > max_ports_) return false;
        while (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) hal::cpu_relax();
        drop_slot(old_slot);   // libera endpoints genericos, HID, dev_ e usb_info do slot antigo
        // Aguarda a desconexao/reconexao (CCS=1) na porta raiz.
        uint64_t tps = hal::ticks_per_second();
        uint64_t end = hal::read_ticks() + (tps / 1000) * wait_ms;
        delay_ms(120);
        while (hal::read_ticks() < end) {
            if (portsc(port) & 1u) break;
            delay_ms(20);
        }
        if (!(portsc(port) & 1u) || devices >= MAX_DEVS) {
            __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
            return false;
        }
        int prev_devs = devices;
        attach(port);
        bool ok = (devices > prev_devs);
        if (ok && new_slot_out) *new_slot_out = static_cast<uint8_t>(dev_[devices - 1].slot);
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        return ok;
    }

private:
    static constexpr uint32_t EVN = 128;
    static constexpr int NDEFER = 64;   // v4.8: era 32; relatorios HID durante um bulk OUT lento podiam encher a fila e perder buffers RX da NIC (shortcut: sem contagem de estouro)
    struct Dev;                                   // definido mais abaixo
    int      lock_ = 0;
    uint64_t last_scan_ms_ = 0;     // v4.8: hot-plug por varredura do PORTSC
    Trb      deferred_[NDEFER]{};
    int      ndefer_ = 0;
    Msc      msc_[MAX_MSC]{};
    int      nmsc_ = 0;
    GenEp    gen_ep_[MAX_GEN_EP]{};
    uint8_t* ctrl_bounce_ = nullptr;

    Dev* find_dev_by_slot(uint8_t slot) {
        for (int i = 0; i < devices; ++i)
            if (dev_[i].slot == slot) return &dev_[i];
        return nullptr;
    }

    GenEp* find_gen_ep(uint8_t slot, uint8_t dci) {
        for (int i = 0; i < MAX_GEN_EP; ++i)
            if (gen_ep_[i].active && gen_ep_[i].slot == slot && gen_ep_[i].dci == dci) return &gen_ep_[i];
        return nullptr;
    }

    void queue_gen_int_in(GenEp& ep, uint8_t* buf) {
        uint64_t a = phys(buf);
        uint16_t sz = ep.mps < GEN_INT_MAX ? ep.mps : GEN_INT_MAX;
        hal::dma_clean(ep.ring.t, ep.ring.n * sizeof(Trb));
        ep.ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), sz, (TRB_NORMAL << 10) | C_IOC | C_ISP);
        hal::dma_clean(ep.ring.t, ep.ring.n * sizeof(Trb));
        mb();
        w32(db_ + 4u * ep.slot, ep.dci);
    }

    bool handle_gen_int_event(const Trb& e) {
        if (trb_type(e) != EV_TRANSFER || (e.ctrl & 4u)) return false;
        uint8_t slot = static_cast<uint8_t>(e.ctrl >> 24);
        uint8_t dci  = static_cast<uint8_t>((e.ctrl >> 16) & 31u);
        GenEp* ep = find_gen_ep(slot, dci);
        if (!ep || ep->dead || ep->ep_type != 3 || !(ep->ep_addr & 0x80u)) return false;
        uint32_t cc = e.status >> 24;
        if (cc != CC_SUCCESS && cc != CC_SHORT) { ep->dead = true; ++errors; return true; }
        uint64_t tp = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
        uint64_t rlo = reinterpret_cast<uintptr_t>(ep->ring.t);
        if (!ep->ring.t || ep->ring.n < 2 || (tp & 15u) || tp < rlo ||
            tp >= rlo + static_cast<uint64_t>(ep->ring.n - 1) * sizeof(Trb)) { ++errors; return true; }
        const Trb* t = reinterpret_cast<const Trb*>(static_cast<uintptr_t>(tp));
        uint64_t dp = static_cast<uint64_t>(t->p0) | (static_cast<uint64_t>(t->p1) << 32);
        uint64_t blo = reinterpret_cast<uintptr_t>(ep->bounce);
        if (!ep->bounce || dp < blo || dp >= blo + static_cast<uint64_t>(GEN_INT_NBUF) * GEN_INT_MAX) { ++errors; return true; }
        uint8_t* data = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(dp));
        uint32_t req = t->status & 0x1FFFFu, resid = e.status & 0xFFFFFFu;
        uint16_t len = static_cast<uint16_t>(resid <= req ? req - resid : 0);
        if (len > GEN_INT_MAX) len = GEN_INT_MAX;
        if (len > 0) {
            hal::dma_invalidate(data, len);
            if (ep->qcount < GEN_INT_QUEUE) {
                memcpy(ep->qbuf[ep->qtail], data, len);
                ep->qlen[ep->qtail] = len;
                ep->qtail = static_cast<uint8_t>((ep->qtail + 1) % GEN_INT_QUEUE);
                ++ep->qcount;
            }
        }
        queue_gen_int_in(*ep, data);
        return true;
    }

    void drain_gen_int_events() {
        Trb e{};
        for (int budget = 0; budget < 32 && next_event(e); ++budget) {
            if (handle_gen_int_event(e)) continue;
            if (trb_type(e) == EV_TRANSFER && ndefer_ < NDEFER) deferred_[ndefer_++] = e;
        }
    }

    bool pop_deferred(Trb& out) {
        if (!ndefer_) return false;
        out = deferred_[0];
        for (int i = 1; i < ndefer_; ++i) deferred_[i - 1] = deferred_[i];
        --ndefer_;
        return true;
    }
    // Espera o evento de transferencia de `trb`; outros eventos de transferencia
    // (HID) sao guardados para poll() em vez de descartados.
    bool wait_transfer(uint64_t trb, Trb& out, uint32_t ms) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * ms;
        while (hal::read_ticks() < end) {
            Trb e{};
            if (!next_event(e)) { hal::cpu_relax(); continue; }
            uint64_t p = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
            if (trb_type(e) == EV_TRANSFER && p == trb) { out = e; return true; }
            if (trb_type(e) == EV_TRANSFER && ndefer_ < NDEFER) deferred_[ndefer_++] = e;
        }
        return false;
    }

    // Configura o par bulk IN/OUT (aneis + bounce) num Msc. Usado por discos (add_msc) e pela NIC USB (add_tether).
    bool config_bulk(Dev& d, Msc& m, uint8_t iface, uint8_t ep_in, uint16_t mps_in, uint8_t ep_out, uint16_t mps_out) {
        if (!mps_in || !mps_out) return false;
        const Ring old_in = m.rin, old_out = m.rout; uint8_t* const old_bounce = m.bounce;   // reaproveita memoria DMA (arenal sem free)
        m = Msc{};
        if (old_in.t && old_out.t && old_bounce) { m.rin = old_in; m.rout = old_out; m.bounce = old_bounce; m.rin.reset(); m.rout.reset(); }
        m.hc = this; m.slot = static_cast<uint8_t>(d.slot); m.iface = iface;
        m.dci_in = static_cast<uint8_t>(ep_in * 2 + 1);
        m.dci_out = static_cast<uint8_t>(ep_out * 2);
        m.mps_in = mps_in; m.mps_out = mps_out;
        if (!m.rin.t && (!m.rin.alloc(16) || !m.rout.alloc(16))) return false;
        if (!m.bounce) m.bounce = static_cast<uint8_t*>(dma_alloc(MSC_BOUNCE, MSC_BOUNCE));
        if (!m.bounce) return false;
        uint8_t hi = m.dci_in > m.dci_out ? m.dci_in : m.dci_out;
        if (hi > d.max_dci) d.max_dci = hi;
        clear_in(d);
        ictx(d, 0)[1] = 1u | (1u << m.dci_in) | (1u << m.dci_out);
        const uint32_t* out_slot = reinterpret_cast<const uint32_t*>(d.out);
        uint32_t* sl = ictx(d, 1);
        for (int k = 0; k < 4; ++k) sl[k] = out_slot[k];
        sl[0] = (sl[0] & ~(31u << 27)) | (d.max_dci << 27);
        sl[3] = 0;
        auto setup = [&](uint8_t dci, uint32_t type, uint16_t mps, Ring& r) {
            uint32_t* epc = ictx(d, 1 + dci);
            epc[0] = 0;
            epc[1] = (3u << 1) | (type << 3) | (static_cast<uint32_t>(mps) << 16);   // CErr 3
            uint64_t rp = phys(r.t) | 1u;
            epc[2] = static_cast<uint32_t>(rp); epc[3] = static_cast<uint32_t>(rp >> 32);
            epc[4] = 3072;                                                           // TRB medio (bulk)
        };
        setup(m.dci_out, 2, mps_out, m.rout);                                        // Bulk OUT
        setup(m.dci_in, 6, mps_in, m.rin);                                           // Bulk IN
        uint64_t ia = phys(d.in);
        uint32_t cc = 0, slot = 0;
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_CONFIG_EP << 10) | (d.slot << 24), cc, slot) || cc != CC_SUCCESS) return false;
        return true;
    }
    void add_msc(Dev& d, uint8_t iface, uint8_t ep_in, uint16_t mps_in, uint8_t ep_out, uint16_t mps_out) {
        // v4.8.2 (revisao USB-001): recicla o registro de um disco que saiu; a lista nao cresce a cada replug
        int at = 0;
        while (at < nmsc_ && !msc_[at].dead) ++at;
        if (at >= MAX_MSC) return;
        if (!config_bulk(d, msc_[at], iface, ep_in, mps_in, ep_out, mps_out)) { msc_[at].dead = true; return; }   // config_bulk zera o registro (dead=false): nao ressuscitar entrada reciclada meio configurada
        if (at == nmsc_) ++nmsc_;
        ++disks;
    }

    // ---- v4.8: cliente de ancoragem USB (RNDIS). O celular com "tethering USB" ligado se apresenta como RNDIS: o
    // handshake e por requisicoes de classe (SEND/GET_ENCAPSULATED_*) na interface de comunicacao e os quadros vao
    // por bulk IN/OUT na interface de dados. shortcut: 1 pacote Ethernet por transferencia; TX sincrono (bulk());
    // CDC-ECM/NCM ainda nao; trocar o RX por evento quando houver tratamento de interrupcao do xHCI.
    static constexpr int TETHER_RXN = 4;
    static constexpr uint32_t TETHER_RXSZ = 2048;
    struct Tether { bool active = false; Msc m{}; uint8_t* rx = nullptr; };
    Tether tether_{};

    static void put32(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v); p[1] = static_cast<uint8_t>(v >> 8); p[2] = static_cast<uint8_t>(v >> 16); p[3] = static_cast<uint8_t>(v >> 24); }
    static uint32_t get32(const uint8_t* p) { return p[0] | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }

    uint32_t rndis_why_ = 0;    // 0x1CC = SEND falhou com codigo CC; 0x2CC = GET falhou; 0 = resposta nao veio / nao conferiu
    // Manda uma mensagem RNDIS e espera a resposta do tipo e do request id certos (~300 ms).
    bool rndis_cmd(Dev& d, uint8_t comm, uint8_t* msg, uint16_t len, uint32_t reply_type, uint8_t* resp, uint16_t rcap) {
        rndis_why_ = 0;
        if (hal::read_ticks() > rndis_deadline_) { rndis_why_ = 0x300u; return false; }   // orcamento de tempo do handshake esgotado
        if (!control(d, 0x21, 0x00, 0, comm, len, msg)) { rndis_why_ = 0x100u | last_cc_; return false; }   // SEND_ENCAPSULATED_COMMAND
        int fails = 0;
        for (int t = 0; t < 30; ++t) {                                          // ~300 ms de espera; 3 falhas de controle seguidas desistem (cada uma pode levar 500 ms)
            if (hal::read_ticks() > rndis_deadline_) { rndis_why_ = 0x400u; return false; }
            delay_ms(10);
            for (int k = 0; k < 32; ++k) resp[k] = 0;                           // sem lixo da resposta anterior
            if (!control(d, 0xA1, 0x01, 0, comm, rcap, resp)) { rndis_why_ = 0x200u | last_cc_; if (++fails >= 3) return false; continue; }   // GET_ENCAPSULATED_RESPONSE
            fails = 0;
            if (get32(resp) == reply_type && get32(resp + 4) >= 16 && get32(resp + 8) == get32(msg + 8)) return true;
        }
        return false;
    }
    uint64_t rndis_deadline_ = 0;   // limite de tempo do handshake (o enumerador roda na thread principal: nao pode prender o sistema)
    bool rndis_handshake(Dev& d, uint8_t comm, uint8_t mac[6]) {
        rndis_deadline_ = hal::read_ticks() + hal::ticks_per_second() * 3 / 2;
        alignas(64) static uint8_t msg[40];
        alignas(64) static uint8_t rsp[256];
        auto clr = [&]() { for (size_t i = 0; i < sizeof msg; ++i) msg[i] = 0; };
        clr();                                                                  // REMOTE_NDIS_INITIALIZE_MSG
        put32(msg, 2); put32(msg + 4, 24); put32(msg + 8, 1); put32(msg + 12, 1); put32(msg + 16, 0); put32(msg + 20, TETHER_RXSZ);
        if (!rndis_cmd(d, comm, msg, 24, 0x80000002u, rsp, sizeof rsp) || get32(rsp + 12) != 0) { ulog(d.port, "RNDIS: INITIALIZE sem resposta valida"); return false; }
        clr();                                                                  // QUERY OID_802_3_PERMANENT_ADDRESS
        put32(msg, 4); put32(msg + 4, 28); put32(msg + 8, 2); put32(msg + 12, 0x01010101u); put32(msg + 16, 0); put32(msg + 20, 20);
        bool got_mac = false;
        static constexpr uint32_t MAC_OIDS[2] = {0x01010101u, 0x01010102u};     // PERMANENT_ADDRESS, depois CURRENT_ADDRESS
        for (int oi = 0; oi < 2; ++oi) {
            put32(msg + 12, MAC_OIDS[oi]);
            const bool ok = rndis_cmd(d, comm, msg, 28, 0x80000004u, rsp, sizeof rsp) && get32(rsp + 12) == 0;
            const uint32_t ilen = get32(rsp + 16), ioff = get32(rsp + 20);
            if (ok && ilen >= 6 && ioff <= 200) { for (int i = 0; i < 6; ++i) mac[i] = rsp[8 + ioff + i]; got_mac = true; break; }
            char l[140]; kstd::strcpy_safe(l, "[USB] xHCI porta ", sizeof l); kstd::cat_u64(l, d.port, sizeof l);
            kstd::strcat_safe(l, ok ? ": RNDIS: resposta do MAC curta demais; tipo 0x" : ": RNDIS: QUERY do MAC falhou; motivo 0x", sizeof l);
            if (ok) { hex_cat(l, sizeof l, get32(rsp), 8); kstd::strcat_safe(l, " status 0x", sizeof l); hex_cat(l, sizeof l, get32(rsp + 12), 8); }
            else hex_cat(l, sizeof l, rndis_why_, 3);          // 1CC = o SEND falhou (CC = codigo do xHCI; 6 = STALL); 2CC = o GET falhou; 000 = resposta que nao conferiu
            kstd::strcat_safe(l, "\n", sizeof l);
            hal::serial_write(l);
        }
        if (!got_mac) {   // shortcut: MAC local sintetizado; o aparelho nao precisa dele para entregar pacotes. Trocar por erro se algum aparelho filtrar por MAC de origem
            static const uint8_t SYN[6] = {0x02, 0x47, 0x49, 0x52, 0x41, 0x01};
            for (int i = 0; i < 6; ++i) mac[i] = SYN[i];
            ulog(d.port, "RNDIS: MAC nao informado pelo aparelho; usando um endereco local sintetizado");
        }
        clr();                                                                  // SET OID_GEN_CURRENT_PACKET_FILTER = dirigido|broadcast|todo multicast
        put32(msg, 5); put32(msg + 4, 32); put32(msg + 8, 3); put32(msg + 12, 0x0001010Eu); put32(msg + 16, 4); put32(msg + 20, 20); put32(msg + 28, 0x0Du);
        if (!rndis_cmd(d, comm, msg, 32, 0x80000005u, rsp, sizeof rsp) || get32(rsp + 12) != 0) { ulog(d.port, "RNDIS: SET do filtro de pacotes falhou"); return false; }
        return true;
    }
    void tether_queue_rx(int i) {
        Msc& m = tether_.m;
        uint64_t a = phys(tether_.rx + static_cast<uint32_t>(i) * TETHER_RXSZ);
        hal::dma_clean(m.rin.t, m.rin.n * sizeof(Trb));
        m.rin.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), TETHER_RXSZ, (TRB_NORMAL << 10) | C_IOC | C_ISP);
        hal::dma_clean(m.rin.t, m.rin.n * sizeof(Trb));
        mb();
        w32(db_ + 4u * m.slot, m.dci_in);
    }
    // Transmissao (chamada pela pilha de rede via UsbTetheringDriver::send): bulk OUT sincrono.
    static bool tether_tx(void* ctx, const uint8_t* pkt, size_t len) {
        Controller* c = static_cast<Controller*>(ctx);
        if (!c || !c->tether_.active || !len) return false;
        uint32_t x = 0;
        if (c->bulk(c->tether_.m, false, const_cast<uint8_t*>(pkt), static_cast<uint32_t>(len), &x) && x == len) return true;
        c->tether_.active = false;                           // bulk() ja marcou o endpoint como morto: a NIC cai e a pilha volta para a placa do boot
        usb_tether::driver().detach();
        hal::serial_write("[USB] xHCI: ancoragem USB parou: falha na transmissao (bulk OUT)\n");
        return false;
    }
    // Recepcao: completou um bulk IN da NIC? (chamado por poll(), com o anel travado). true = o evento era dela.
    bool tether_rx_event(const Trb& e) {
        Tether& t = tether_;
        const uint32_t slot = e.ctrl >> 24, dci = (e.ctrl >> 16) & 31, cc = e.status >> 24;
        if (!t.active || slot != t.m.slot || dci != t.m.dci_in) return false;
        const uint64_t tp = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
        const uint64_t rlo = reinterpret_cast<uintptr_t>(t.m.rin.t);
        if ((tp & 15u) || tp < rlo || tp >= rlo + static_cast<uint64_t>(t.m.rin.n - 1) * sizeof(Trb)) return true;
        const Trb* trb = reinterpret_cast<const Trb*>(static_cast<uintptr_t>(tp));
        const uint64_t dp = static_cast<uint64_t>(trb->p0) | (static_cast<uint64_t>(trb->p1) << 32);
        const uint64_t blo = reinterpret_cast<uintptr_t>(t.rx);
        if (dp < blo || dp >= blo + static_cast<uint64_t>(TETHER_RXN) * TETHER_RXSZ) return true;
        const int idx = static_cast<int>((dp - blo) / TETHER_RXSZ);
        if (cc != CC_SUCCESS && cc != CC_SHORT) {                // erro no endpoint: a NIC sai de cena (e e dita no log)
            ++errors; t.active = false; usb_tether::driver().detach();
            char l[96]; kstd::strcpy_safe(l, "[USB] xHCI: ancoragem USB parou: erro no bulk IN, codigo ", sizeof l); kstd::cat_u64(l, cc, sizeof l); kstd::strcat_safe(l, "\n", sizeof l); hal::serial_write(l);
            return true;
        }
        const uint32_t req = trb->status & 0x1FFFF, resid = e.status & 0xFFFFFF;
        const size_t got = resid <= req ? req - resid : 0;
        uint8_t* buf = t.rx + static_cast<uint32_t>(idx) * TETHER_RXSZ;
        if (got) { hal::dma_invalidate(buf, got); usb_tether::driver().ingest_usb_packet(buf, got); }
        tether_queue_rx(idx);
        return true;
    }
    void add_tether(Dev& d, uint8_t comm, uint8_t cls, uint8_t sub, uint8_t proto, uint8_t ep_in, uint16_t mps_in, uint8_t ep_out, uint16_t mps_out) {
        if (tether_.active) { ulog(d.port, "ancoragem: ja ha uma NIC USB ativa; este aparelho foi ignorado"); return; }
        if (!config_bulk(d, tether_.m, comm, ep_in, mps_in, ep_out, mps_out)) { ulog(d.port, "ancoragem: configurar os endpoints bulk falhou"); return; }
        uint8_t mac[6];
        if (!rndis_handshake(d, comm, mac)) return;
        if (!tether_.rx) tether_.rx = static_cast<uint8_t*>(dma_alloc(static_cast<size_t>(TETHER_RXN) * TETHER_RXSZ, TETHER_RXSZ));   // 2 KiB alinhado: nunca cruza 64 KiB
        if (!tether_.rx) { ulog(d.port, "ancoragem: sem memoria DMA para a recepcao"); return; }
        usb_tether::UsbTetheringDriver& nic = usb_tether::driver();
        if (!nic.attach(cls, sub, proto, mac)) { ulog(d.port, "ancoragem: protocolo nao reconhecido"); return; }
        nic.bind_transport(this, &Controller::tether_tx);
        tether_.active = true;
        for (int i = 0; i < TETHER_RXN; ++i) tether_queue_rx(i);
        nic.set_ready(true);
        char l[120]; kstd::strcpy_safe(l, "[USB] xHCI porta ", sizeof l); kstd::cat_u64(l, d.port, sizeof l);
        kstd::strcat_safe(l, ": ancoragem USB (RNDIS) pronta, MAC ", sizeof l);
        for (int i = 0; i < 6; ++i) { hex_cat(l, sizeof l, mac[i], 2); if (i < 5) kstd::strcat_safe(l, ":", sizeof l); }
        kstd::strcat_safe(l, "\n", sizeof l);
        hal::serial_write(l);
    }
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
    struct Spare { uint8_t* in = nullptr; uint8_t* out = nullptr; Ring ep0{}; };
    Spare spare_[MAX_DEVS]{};
    int nspare_ = 0;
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
            if (trb_type(e) == EV_TRANSFER && ndefer_ < NDEFER) deferred_[ndefer_++] = e;   // v4.8.2: nao perder relatorios HID enquanto espera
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
        // v4.8: espera o evento do TRB de status OU o erro de qualquer TRB deste TD (um STALL no estagio de dados gera o
        // evento no TRB de dados, que o wait_event descartava: a transferencia "sumia" por 500 ms e o EP0 ficava parado).
        const uint64_t want = phys(st);
        const uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000 * 500;
        uint32_t cc = 0xFF;
        while (hal::read_ticks() < end) {
            Trb e{};
            if (!next_event(e)) { hal::cpu_relax(); continue; }
            if (trb_type(e) != EV_TRANSFER) continue;
            const uint64_t p = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
            const uint32_t c = e.status >> 24;
            if ((e.ctrl >> 24) == d.slot && ((e.ctrl >> 16) & 31) == 1 && (p == want || (c != CC_SUCCESS && c != CC_SHORT && c != CC_STOPPED))) { cc = c; break; }
            if (ndefer_ < NDEFER) deferred_[ndefer_++] = e;       // evento de outro endpoint: guarda para o poll() (antes era descartado)
        }
        last_cc_ = cc;
        if (cc != CC_SUCCESS && cc != CC_SHORT) recover_ep0(d, cc == 0xFF);   // STALL/erro: o endpoint de controle parou; 0xFF = sem evento no prazo (o TD ainda pode estar correndo)
        return cc == CC_SUCCESS || cc == CC_SHORT;
    }
    // Reset Endpoint (ou Stop Endpoint, se o TD ainda corre: sem parar, ele completa depois e o resultado cai no proximo
    // controle) + Set TR Dequeue Pointer no EP0 (DCI 1): o proximo SETUP funciona de novo (xHCI 4.6.8/4.6.9/4.6.10).
    void recover_ep0(Dev& d, bool running = false) {
        uint32_t cc = 0, sl = 0;
        command(0, 0, 0, ((running ? TRB_STOP_EP : TRB_RESET_EP) << 10) | (1u << 16) | (d.slot << 24), cc, sl);
        const uint64_t deq = phys(&d.ep0.t[d.ep0.idx]) | d.ep0.cycle;
        command(static_cast<uint32_t>(deq), static_cast<uint32_t>(deq >> 32), 0, (TRB_SET_DEQ << 10) | (1u << 16) | (d.slot << 24), cc, sl);
    }
    uint32_t last_cc_ = 0;      // v4.8: codigo de conclusao da ultima transferencia de controle (0xFF = sem evento); entra no log de falhas

    // v4.8: linhas "[USB] xHCI ..." entram no log de voo (categoria USB). Antes cada falha do attach() era um
    // `return` mudo e nada de USB aparecia no log: um celular que nao enumera ficava sem explicacao.
    static void hex_cat(char* l, size_t cap, uint32_t v, int digits) {
        static const char H[] = "0123456789abcdef";
        char t[9]; int n = digits > 8 ? 8 : digits;
        for (int i = 0; i < n; ++i) t[i] = H[(v >> ((n - 1 - i) * 4)) & 15];
        t[n] = 0;
        kstd::strcat_safe(l, t, cap);
    }
    static void ulog(uint32_t port, const char* what, int64_t code = -1) {
        char l[200];
        kstd::strcpy_safe(l, "[USB] xHCI porta ", sizeof l);
        kstd::cat_u64(l, port, sizeof l);
        kstd::strcat_safe(l, ": ", sizeof l);
        kstd::strcat_safe(l, what, sizeof l);
        if (code >= 0) { kstd::strcat_safe(l, " 0x", sizeof l); hex_cat(l, sizeof l, static_cast<uint32_t>(code), 4); }
        kstd::strcat_safe(l, "\n", sizeof l);
        hal::serial_write(l);
    }
    static void ulog_dev(const UsbInfo& u) {
        char l[200];
        kstd::strcpy_safe(l, "[USB] xHCI porta ", sizeof l);
        kstd::cat_u64(l, u.port, sizeof l);
        kstd::strcat_safe(l, ": dispositivo ", sizeof l);
        hex_cat(l, sizeof l, u.vid, 4); kstd::strcat_safe(l, ":", sizeof l); hex_cat(l, sizeof l, u.pid, 4);
        kstd::strcat_safe(l, " classe ", sizeof l);
        hex_cat(l, sizeof l, u.cls, 2); kstd::strcat_safe(l, "/", sizeof l); hex_cat(l, sizeof l, u.sub, 2); kstd::strcat_safe(l, "/", sizeof l); hex_cat(l, sizeof l, u.proto, 2);
        kstd::strcat_safe(l, ", velocidade ", sizeof l); kstd::cat_u64(l, u.speed, sizeof l);
        kstd::strcat_safe(l, "\n", sizeof l);
        hal::serial_write(l);
    }
    static void ulog_ifaces(const UsbInfo& u) {
        char l[200];
        kstd::strcpy_safe(l, "[USB] xHCI porta ", sizeof l);
        kstd::cat_u64(l, u.port, sizeof l);
        kstd::strcat_safe(l, ": ", sizeof l); kstd::cat_u64(l, u.nif, sizeof l); kstd::strcat_safe(l, " interface(s) classe/sub/proto:", sizeof l);
        for (int i = 0; i < u.nif && i < 6; ++i) {
            kstd::strcat_safe(l, " ", sizeof l);
            hex_cat(l, sizeof l, u.ifc[i][0], 2); kstd::strcat_safe(l, "/", sizeof l); hex_cat(l, sizeof l, u.ifc[i][1], 2); kstd::strcat_safe(l, "/", sizeof l); hex_cat(l, sizeof l, u.ifc[i][2], 2);
        }
        kstd::strcat_safe(l, "\n", sizeof l);
        hal::serial_write(l);
    }

    // Tira o slot da lista (endpoints genericos, HID, dev_, usb_info). Usado na reenumeracao e na remocao.
    void drop_slot(uint8_t old_slot) {
        for (int i = 0; i < nmsc_; ++i)                 // v4.8.2 (USB-001): disco que saiu nao recebe mais transferencias
            if (!msc_[i].dead && msc_[i].slot == old_slot) { msc_[i].dead = true; if (disks > 0) --disks; }
        if (tether_.m.slot == old_slot && old_slot != 0 && usb_tether::driver().connected()) {    // celular desconectado: a NIC USB cai
            tether_.active = false;
            usb_tether::driver().detach();
            hal::serial_write("[USB] xHCI: ancoragem USB removida\n");
        }
        for (int i = 0; i < MAX_GEN_EP; ++i)
            if (gen_ep_[i].active && gen_ep_[i].slot == old_slot) gen_ep_[i] = GenEp{};
        for (int i = 0; i < nhid_; ++i) if (hid_[i].slot == old_slot && !hid_[i].dead) { count_hid(hid_[i], -1); hid_[i].dead = true; }   // poll() ja ignora interfaces mortas; add_hid() recicla o registro
        if (old_slot > 0 && old_slot <= max_slots_) {
            uint32_t cc = 0, sl = 0;
            // So devolve a memoria do slot se o xHC confirmou o Disable Slot; senao ele ainda pode escrever nos aneis.
            const bool ok = command(0, 0, 0, (TRB_DISABLE_SLOT << 10) | (static_cast<uint32_t>(old_slot) << 24), cc, sl) && cc == CC_SUCCESS;
            if (ok) dcbaa_[old_slot] = 0;
            for (int i = 0; i < devices; ++i) {
                if (dev_[i].slot == old_slot) {
                    if (ok && nspare_ < MAX_DEVS && dev_[i].in && dev_[i].out) { spare_[nspare_].in = dev_[i].in; spare_[nspare_].out = dev_[i].out; spare_[nspare_].ep0 = dev_[i].ep0; ++nspare_; }
                    dev_[i] = dev_[devices - 1];
                    dev_[devices - 1] = Dev{};
                    --devices;
                    break;
                }
            }
            for (int i = 0; i < n_usb_info; ++i) {
                if (usb_info[i].slot == old_slot) {
                    usb_info[i] = usb_info[n_usb_info - 1];
                    usb_info[n_usb_info - 1] = UsbInfo{};
                    --n_usb_info;
                    break;
                }
            }
        }
    }

    // v4.8: hot-plug por varredura. poll() so le eventos de transferencia e o aviso de mudanca de porta era
    // descartado, entao so o que ja estava ligado no boot era enumerado (celular conectado depois nunca aparecia,
    // nem ao ligar "tethering USB", que reenumera o aparelho). shortcut: confere o PORTSC a cada 200 ms em vez de
    // tratar o evento; trocar por evento quando houver tratamento de interrupcao do xHCI. So portas raiz (sem hub).
    void scan_ports(uint64_t now_ms) {
        if (!max_ports_ || now_ms - last_scan_ms_ < 200) return;
        last_scan_ms_ = now_ms;
        for (uint32_t p = 1; p <= max_ports_; ++p) {
            if (!(portsc(p) & (1u << 17))) continue;               // CSC: a conexao mudou
            if (__atomic_exchange_n(&lock_, 1, __ATOMIC_ACQUIRE)) return;   // anel ocupado (ex.: disco em transferencia): o CSC persiste, a proxima varredura tenta de novo
            const uint32_t v = portsc(p);
            set_portsc(p, (v & PORT_KEEP) | (1u << 17));           // limpa so o CSC
            for (int i = 0; i < devices; ++i)
                if (dev_[i].port == p) { ulog(p, "dispositivo removido ou reenumerando"); drop_slot(static_cast<uint8_t>(dev_[i].slot)); break; }
            if (v & 1u) {
                if (devices < MAX_DEVS) { ulog(p, "novo dispositivo detectado (hot-plug)"); delay_ms(100); attach(p); }
                else ulog(p, "dispositivo ignorado: limite de dispositivos atingido");
            }
            __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        }
    }

    // Desfaz um attach que falhou antes de virar dispositivo: desabilita o slot no xHC e, so se ele confirmou, devolve a memoria.
    void release_unused(uint32_t slot, Dev& d) {
        uint32_t cc = 0, sl = 0;
        const bool ok = command(0, 0, 0, (TRB_DISABLE_SLOT << 10) | (slot << 24), cc, sl) && cc == CC_SUCCESS;
        dcbaa_[slot] = 0;
        if (ok && d.in && d.out && d.ep0.t && nspare_ < MAX_DEVS) { spare_[nspare_] = Spare{d.in, d.out, d.ep0}; ++nspare_; }
        d = Dev{};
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
        if (!(v & 1u) || !(v & 2u)) { ulog(port, "sem conexao ou a porta nao habilitou apos o reset; PORTSC", v); return; }
        uint32_t speed = (v >> 10) & 0xF;
        uint32_t cc = 0, slot = 0;
        if (!command(0, 0, 0, TRB_ENABLE_SLOT << 10, cc, slot) || cc != CC_SUCCESS || !slot || slot > max_slots_) { ulog(port, "ENABLE_SLOT falhou; codigo", cc); return; }
        // Qualquer falha ate `++devices` deixaria o slot habilitado no xHC sem dono: 8 falhas esgotam os slots ate reiniciar.
        struct Undo { Controller* c; uint32_t slot; Dev* d; bool keep; ~Undo() { if (!keep) c->release_unused(slot, *d); } } undo{this, slot, &dev_[devices], false};
        Dev& d = dev_[devices];
        d.slot = slot; d.port = port; d.speed = speed;
        if (nspare_ > 0) {                                   // contextos e anel EP0 de um dispositivo que saiu: zera e reaproveita
            Spare& sp = spare_[--nspare_];
            d.in = sp.in; d.out = sp.out; d.ep0 = sp.ep0; d.ep0.reset();
            for (uint32_t k = 0; k < 32 * ctx_; ++k) d.out[k] = 0;
            for (uint32_t k = 0; k < 33 * ctx_; ++k) d.in[k] = 0;
        } else {
            d.out = static_cast<uint8_t*>(dma_alloc(32 * ctx_, 4096));
            d.in = static_cast<uint8_t*>(dma_alloc(33 * ctx_, 4096));
            if (!d.out || !d.in || !d.ep0.alloc(32)) { ulog(port, "sem memoria DMA para o dispositivo"); return; }
        }
        dcbaa_[slot] = phys(d.out);
        uint32_t mps0 = speed >= 4 ? 512 : (speed == 3 ? 64 : 8);
        clear_in(d);
        ictx(d, 0)[1] = 3;                                   // adiciona slot (A0) e EP0 (A1)
        ictx(d, 1)[0] = (speed << 20) | (1u << 27);
        ictx(d, 1)[1] = port << 16;
        uint32_t* ep0 = ictx(d, 2);
        ep0[1] = (3u << 1) | (4u << 3) | (mps0 << 16);       // CErr 3, controle
        uint64_t r = phys(d.ep0.t) | 1u;
        ep0[2] = static_cast<uint32_t>(r); ep0[3] = static_cast<uint32_t>(r >> 32);
        ep0[4] = 8;
        uint64_t ia = phys(d.in);
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_ADDRESS << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) { ulog(port, "ADDRESS_DEVICE falhou; codigo", cc); return; }
        alignas(64) static uint8_t desc[512];
        if (!control(d, 0x80, 6, 0x0100, 0, 8, desc)) { ulog(port, "GET_DESCRIPTOR(dispositivo) nao respondeu"); return; }
        if (desc[7] && desc[7] != mps0 && speed <= 2) {      // full speed: tamanho real do EP0
            clear_in(d);
            ictx(d, 0)[1] = 2;
            ep0[1] = (3u << 1) | (4u << 3) | (static_cast<uint32_t>(desc[7]) << 16);
            ep0[2] = static_cast<uint32_t>(r); ep0[3] = static_cast<uint32_t>(r >> 32); ep0[4] = 8;
            if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_EVAL_CTX << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        }
        ++devices;
        undo.keep = true;
        UsbInfo* ui = nullptr;
        {
            alignas(64) static uint8_t dd[18];
            if (control(d, 0x80, 6, 0x0100, 0, 18, dd) && dd[0] >= 18 && dd[1] == 1 && n_usb_info < MAX_USB_INFO) {
                ui = &usb_info[n_usb_info++];
                *ui = UsbInfo{};
                ui->bcd = static_cast<uint16_t>(dd[2] | (dd[3] << 8));
                ui->cls = dd[4]; ui->sub = dd[5]; ui->proto = dd[6];
                ui->vid = static_cast<uint16_t>(dd[8] | (dd[9] << 8));
                ui->pid = static_cast<uint16_t>(dd[10] | (dd[11] << 8));
                ui->speed = static_cast<uint8_t>(speed); ui->port = static_cast<uint8_t>(port); ui->slot = static_cast<uint8_t>(slot);
            }
        }
        if (ui) ulog_dev(*ui);
        if (!control(d, 0x80, 6, 0x0200, 0, 9, desc)) { ulog(port, "GET_DESCRIPTOR(configuracao) nao respondeu"); return; }
        uint32_t total = desc[2] | (static_cast<uint32_t>(desc[3]) << 8);
        if (total > sizeof(desc)) total = sizeof(desc);
        if (total < 9 || !control(d, 0x80, 6, 0x0200, 0, static_cast<uint16_t>(total), desc)) { ulog(port, "descritor de configuracao invalido; tamanho", total); return; }
        uint8_t cfg_value = desc[5];
        if (!control(d, 0x00, 9, cfg_value, 0, 0, nullptr)) { ulog(port, "SET_CONFIGURATION falhou"); return; }
        // interfaces HID (alternativa 0) com endpoint de interrupcao IN
        struct If { uint8_t num, sub, proto, ep, interval; uint16_t mps, rlen; bool ok; };
        If cur{};
        bool in_alt0 = false;
        // [v2.5] interface de armazenamento em massa: classe 08h, SCSI (06h), Bulk-Only (50h)
        struct MscIf { uint8_t num = 0, ep_in = 0, ep_out = 0; uint16_t mps_in = 0, mps_out = 0; bool active = false; };
        MscIf ms{};
        bool msc_done = false;
        // v4.8 ancoragem USB: interface de comunicacao (RNDIS/ECM/NCM) + interface de dados CDC (0A) com o par bulk
        struct TzIf { bool found = false; uint8_t comm = 0, cls = 0, sub = 0, proto = 0, ep_in = 0, ep_out = 0; uint16_t mps_in = 0, mps_out = 0; } tz;
        bool tz_data = false;
        auto flush_msc = [&]() {
            if (ms.active && !msc_done && ms.ep_in && ms.ep_out) { add_msc(d, ms.num, ms.ep_in, ms.mps_in, ms.ep_out, ms.mps_out); msc_done = true; }
            ms = MscIf{};
        };
        for (uint32_t i = 0; i + 2 <= total && desc[i] >= 2; i += desc[i]) {
            uint8_t len = desc[i], type = desc[i + 1];
            if (i + len > total) break;
            if (type == 4 && len >= 9) {
                tz_data = desc[i + 5] == 0x0A && desc[i + 3] == 0;
                if (desc[i + 3] == 0 && usb_tether::UsbTetheringDriver::classify_usb_interface(desc[i + 5], desc[i + 6], desc[i + 7]) != usb_tether::TetherProto::NONE) {
                    tz.found = true; tz.comm = desc[i + 2]; tz.cls = desc[i + 5]; tz.sub = desc[i + 6]; tz.proto = desc[i + 7];
                }
            } else if (type == 5 && len >= 7 && tz_data && (desc[i + 3] & 3) == 2) {
                const uint16_t tmps = static_cast<uint16_t>((desc[i + 4] | (desc[i + 5] << 8)) & 0x7FF);
                if (desc[i + 2] & 0x80) { if (!tz.ep_in) { tz.ep_in = desc[i + 2] & 0x0F; tz.mps_in = tmps; } }
                else if (!tz.ep_out) { tz.ep_out = desc[i + 2] & 0x0F; tz.mps_out = tmps; }
            }
            if (type == 4 && len >= 9) {
                if (ui && desc[i + 3] == 0 && ui->nif < 6) {
                    ui->ifc[ui->nif][0] = desc[i + 5]; ui->ifc[ui->nif][1] = desc[i + 6]; ui->ifc[ui->nif][2] = desc[i + 7];
                    ++ui->nif;
                }
                if (cur.ok) add_hid(d, cur.num, cur.sub, cur.proto, cur.ep, cur.mps, cur.interval, cur.rlen);
                cur = If{};
                flush_msc();
                ms.active = desc[i + 3] == 0 && desc[i + 5] == 8 && desc[i + 6] == 6 && desc[i + 7] == 0x50;
                ms.num = desc[i + 2];
                in_alt0 = desc[i + 3] == 0 && desc[i + 5] == 3;
                if (in_alt0) { cur.num = desc[i + 2]; cur.sub = desc[i + 6]; cur.proto = desc[i + 7]; }
            } else if (type == 5 && len >= 7 && ms.active && (desc[i + 3] & 3) == 2) {
                uint16_t mps = static_cast<uint16_t>((desc[i + 4] | (desc[i + 5] << 8)) & 0x7FF);
                if (desc[i + 2] & 0x80) { if (!ms.ep_in) { ms.ep_in = desc[i + 2] & 0x0F; ms.mps_in = mps; } }
                else if (!ms.ep_out) { ms.ep_out = desc[i + 2] & 0x0F; ms.mps_out = mps; }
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
        flush_msc();
        if (ui) ulog_ifaces(*ui);
        if (tz.found) {
            using usb_tether::TetherProto;
            if (!tz.ep_in || !tz.ep_out) ulog(port, "ancoragem: interface de dados sem par bulk IN/OUT (ECM/NCM usam a alternativa 1; ainda nao suportado)");
            else if (usb_tether::UsbTetheringDriver::classify_usb_interface(tz.cls, tz.sub, tz.proto) != TetherProto::RNDIS) ulog(port, "ancoragem: so RNDIS e suportado por enquanto (CDC-ECM/NCM pendentes)");
            else add_tether(d, tz.comm, tz.cls, tz.sub, tz.proto, tz.ep_in, tz.mps_in, tz.ep_out, tz.mps_out);
        }
    }

    // Contadores por tipo (has_keyboard()/has_mouse() os leem): +1 ao registrar uma interface, -1 ao sair.
    void count_hid(const Hid& h, int delta) {
        if (h.keyboard) { keyboards += delta; return; }
        switch (h.desc.kind) {
            case hid::Kind::MOUSE: mice += delta; break;
            case hid::Kind::TABLET: tablets += delta; break;
            case hid::Kind::GAMEPAD: pads += delta; break;
            case hid::Kind::TOUCH: touches += delta; break;
            default: break;
        }
    }
    void add_hid(Dev& d, uint8_t iface, uint8_t sub, uint8_t proto, uint8_t ep, uint16_t mps, uint8_t binterval, uint16_t rlen) {
        if (!mps) return;
        // Recicla o registro morto de um dispositivo que saiu (a lista nao cresce a cada replug) e o buffer DMA. O anel nao e
        // reaproveitado: um evento atrasado do anel antigo nao pode cair no novo (o xHC nao garante que nao gera eventos).
        int at = 0;
        while (at < nhid_ && !hid_[at].dead) ++at;
        if (at >= MAX_HID) return;
        Hid& h = hid_[at];
        uint8_t* const old_buf = h.buf;
        h = Hid{};
        h.buf = old_buf; h.dead = true;   // morto ate a configuracao completar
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
        if (!h.buf) h.buf = static_cast<uint8_t*>(dma_alloc(NBUF * BUFSZ, 64));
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
        epc[1] = (3u << 1) | (7u << 3) | (static_cast<uint32_t>(h.mps) << 16);
        uint64_t r = phys(h.ring.t) | 1u;
        epc[2] = static_cast<uint32_t>(r); epc[3] = static_cast<uint32_t>(r >> 32);
        epc[4] = static_cast<uint32_t>(h.mps) | (static_cast<uint32_t>(h.mps) << 16);
        uint64_t ia = phys(d.in);
        uint32_t cc = 0, slot = 0;
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_CONFIG_EP << 10) | (d.slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        h.dead = false;
        for (int b = 0; b < NBUF; ++b) queue_in(h, h.buf + b * BUFSZ);
        if (at == nhid_) ++nhid_;
        count_hid(h, +1);
    }

    void queue_in(Hid& h, uint8_t* buf) {
        uint64_t a = phys(buf);
        hal::dma_clean(h.ring.t, h.ring.n * sizeof(Trb));
        h.ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), h.mps, (TRB_NORMAL << 10) | C_IOC | C_ISP);
        hal::dma_clean(h.ring.t, h.ring.n * sizeof(Trb));
        mb();
        w32(db_ + 4u * h.slot, h.dci);
    }

    Hid* find_hid(uint32_t slot, uint32_t dci) {
        for (int i = 0; i < nhid_; ++i) if (hid_[i].slot == slot && hid_[i].dci == dci && !hid_[i].dead) return &hid_[i];   // registro morto de um replug nao sombreia o novo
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
        part(keyboards, "teclado", "teclados");
        part(mice, "mouse", "mouses");
        part(tablets, "tablet", "tablets");
        part(touches, "tela de toque", "telas de toque");
        part(pads, "controle", "controles");
        part(disks, "disco USB", "discos USB");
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
    // [v2.5] Pendrives/HDs USB: INQUIRY + READ CAPACITY e registro como usbN
    // na camada unificada de blocos (aparecem em "discos" e no Instalador).
    usb_msc::Drive drv[MAX * Controller::MAX_MSC]{};
    int ndrv = 0;
    int register_disks() {
        for (int i = 0; i < n; ++i)
            for (int k = 0; k < c[i].msc_count() && ndrv < MAX * Controller::MAX_MSC; ++k) {
                if (!drv[ndrv].init(c[i].msc_transport(k))) continue;
                char nm[8] = "usb0";
                nm[3] = static_cast<char>('0' + ndrv);
                if (drv[ndrv].register_in_block_manager(nm) >= 0) ++ndrv;
            }
        return ndrv;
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

