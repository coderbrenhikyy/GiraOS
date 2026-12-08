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
        uint8_t  cls = 0, sub = 0, proto = 0, speed = 0, port = 0, nif = 0;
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
            uint32_t slot = e.ctrl >> 24, dci = (e.ctrl >> 16) & 31, cc = e.status >> 24;
            Hid* h = find_hid(slot, dci);
            if (!h || h->dead) continue;
            uint64_t tp = static_cast<uint64_t>(e.p0) | (static_cast<uint64_t>(e.p1) << 32);
            if (cc != CC_SUCCESS && cc != CC_SHORT) { h->dead = true; ++errors; continue; }   // STALL/erro: interface sai de cena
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
            if (!wait_transfer(phys(t), e, 5000)) { ok = false; m.dead = true; ++errors; break; }
            uint32_t cc = e.status >> 24, resid = e.status & 0xFFFFFF;
            if (cc != CC_SUCCESS && cc != CC_SHORT) { ok = false; m.dead = true; ++errors; break; }
            uint32_t got = resid <= piece ? piece - resid : 0;
            if (in && got) { hal::dma_invalidate(m.bounce, got); memcpy(p + done, m.bounce, got); }
            done += got;
            if (got < piece) break;                          // pacote curto: fim dos dados
        } while (done < len);
        __atomic_store_n(&lock_, 0, __ATOMIC_RELEASE);
        if (xferred) *xferred = done;
        return ok;
    }

private:
    static constexpr uint32_t EVN = 128;
    static constexpr int NDEFER = 32;
    struct Dev;                                   // definido mais abaixo
    int      lock_ = 0;
    Trb      deferred_[NDEFER]{};
    int      ndefer_ = 0;
    Msc      msc_[MAX_MSC]{};
    int      nmsc_ = 0;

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

    void add_msc(Dev& d, uint8_t iface, uint8_t ep_in, uint16_t mps_in, uint8_t ep_out, uint16_t mps_out) {
        if (nmsc_ >= MAX_MSC || !mps_in || !mps_out) return;
        Msc& m = msc_[nmsc_];
        m = Msc{};
        m.hc = this; m.slot = static_cast<uint8_t>(d.slot); m.iface = iface;
        m.dci_in = static_cast<uint8_t>(ep_in * 2 + 1);
        m.dci_out = static_cast<uint8_t>(ep_out * 2);
        m.mps_in = mps_in; m.mps_out = mps_out;
        if (!m.rin.alloc(16) || !m.rout.alloc(16)) return;
        m.bounce = static_cast<uint8_t*>(dma_alloc(MSC_BOUNCE, MSC_BOUNCE));
        if (!m.bounce) return;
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
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_CONFIG_EP << 10) | (d.slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        ++nmsc_;
        ++disks;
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
        uint32_t speed = (v >> 10) & 0xF;
        uint32_t cc = 0, slot = 0;
        if (!command(0, 0, 0, TRB_ENABLE_SLOT << 10, cc, slot) || cc != CC_SUCCESS || !slot || slot > max_slots_) return;
        Dev& d = dev_[devices];
        d.slot = slot; d.port = port; d.speed = speed;
        d.out = static_cast<uint8_t*>(dma_alloc(32 * ctx_, 4096));
        d.in = static_cast<uint8_t*>(dma_alloc(33 * ctx_, 4096));
        if (!d.out || !d.in || !d.ep0.alloc(32)) return;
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
        if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_ADDRESS << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        alignas(64) static uint8_t desc[512];
        if (!control(d, 0x80, 6, 0x0100, 0, 8, desc)) return;
        if (desc[7] && desc[7] != mps0 && speed <= 2) {      // full speed: tamanho real do EP0
            clear_in(d);
            ictx(d, 0)[1] = 2;
            ep0[1] = (3u << 1) | (4u << 3) | (static_cast<uint32_t>(desc[7]) << 16);
            ep0[2] = static_cast<uint32_t>(r); ep0[3] = static_cast<uint32_t>(r >> 32); ep0[4] = 8;
            if (!command(static_cast<uint32_t>(ia), static_cast<uint32_t>(ia >> 32), 0, (TRB_EVAL_CTX << 10) | (slot << 24), cc, slot) || cc != CC_SUCCESS) return;
        }
        ++devices;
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
                ui->speed = static_cast<uint8_t>(speed); ui->port = static_cast<uint8_t>(port);
            }
        }
        if (!control(d, 0x80, 6, 0x0200, 0, 9, desc)) return;
        uint32_t total = desc[2] | (static_cast<uint32_t>(desc[3]) << 8);
        if (total > sizeof(desc)) total = sizeof(desc);
        if (total < 9 || !control(d, 0x80, 6, 0x0200, 0, static_cast<uint16_t>(total), desc)) return;
        uint8_t cfg_value = desc[5];
        if (!control(d, 0x00, 9, cfg_value, 0, 0, nullptr)) return;
        // interfaces HID (alternativa 0) com endpoint de interrupcao IN
        struct If { uint8_t num, sub, proto, ep, interval; uint16_t mps, rlen; bool ok; };
        If cur{};
        bool in_alt0 = false;
        // [v2.5] interface de armazenamento em massa: classe 08h, SCSI (06h), Bulk-Only (50h)
        struct MscIf { uint8_t num = 0, ep_in = 0, ep_out = 0; uint16_t mps_in = 0, mps_out = 0; bool active = false; };
        MscIf ms{};
        bool msc_done = false;
        auto flush_msc = [&]() {
            if (ms.active && !msc_done && ms.ep_in && ms.ep_out) { add_msc(d, ms.num, ms.ep_in, ms.mps_in, ms.ep_out, ms.mps_out); msc_done = true; }
            ms = MscIf{};
        };
        for (uint32_t i = 0; i + 2 <= total && desc[i] >= 2; i += desc[i]) {
            uint8_t len = desc[i], type = desc[i + 1];
            if (i + len > total) break;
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
        epc[1] = (3u << 1) | (7u << 3) | (static_cast<uint32_t>(h.mps) << 16);
        uint64_t r = phys(h.ring.t) | 1u;
        epc[2] = static_cast<uint32_t>(r); epc[3] = static_cast<uint32_t>(r >> 32);
        epc[4] = static_cast<uint32_t>(h.mps) | (static_cast<uint32_t>(h.mps) << 16);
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
        hal::dma_clean(h.ring.t, h.ring.n * sizeof(Trb));
        h.ring.push(static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), h.mps, (TRB_NORMAL << 10) | C_IOC | C_ISP);
        hal::dma_clean(h.ring.t, h.ring.n * sizeof(Trb));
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

