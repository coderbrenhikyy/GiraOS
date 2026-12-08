#pragma once
// virtio-input (teclado, mouse e tablet) — entrada nativa em VMs ARM64/x86_64
// sem PS/2. Os codigos de tecla evdev do bloco principal coincidem com o
// scancode set 1, entao o mesmo Ps2KeyboardDecoder (ABNT2/US + teclas mortas)
// interpreta todas as fontes de teclado.
#include "virtio.hpp"
#include "ps2_keyboard.hpp"

namespace virtio_input {

struct Event { uint16_t type, code; uint32_t value; };

struct Dev {
    virtio::Device dev;
    virtio::Queue* q = nullptr;
    Event*  bufs = nullptr;
    uint16_t last_used = 0;
    bool    absolute = false;
    uint32_t abs_max_x = 32767, abs_max_y = 32767;
    char    name[40] = "";
};

constexpr int MAX_DEVS = 4;

struct Driver {
    Dev     devs[MAX_DEVS];
    int     count = 0;
    // estado acumulado do ponteiro
    int32_t rel_x = 0, rel_y = 0, wheel = 0;
    int32_t abs_x = -1, abs_y = -1;
    uint8_t buttons = 0;
    bool    pointer_dirty = false;
    bool    has_kbd = false, has_ptr = false;

    bool init(pci::ConfigAccess& a) {
        alignas(4096) static constinit virtio::Queue queues[MAX_DEVS]{};
        alignas(64) static constinit Event events[MAX_DEVS][virtio::QSIZE]{};
        pci::for_each(a, [&](const pci::Device& d) {
            if (count >= MAX_DEVS || d.vendor != 0x1AF4 || d.device != 0x1052) return;
            Dev& v = devs[count];
            if (!v.dev.probe(a, d) || !v.dev.begin(0)) return;
            v.q = &queues[count];
            v.bufs = events[count];
            if (!v.dev.setup_queue(0, *v.q)) return;
            // Nome (VIRTIO_INPUT_CFG_ID_NAME) e eixos absolutos (EV_BITS/EV_ABS).
            if (v.dev.has_devcfg()) {
                v.dev.cfg_w8(0, 1); v.dev.cfg_w8(1, 0);
                uint8_t n = v.dev.cfg8(2);
                uint8_t k = 0;
                for (; k < n && static_cast<size_t>(k) + 1u < sizeof(v.name); ++k) v.name[k] = static_cast<char>(v.dev.cfg8(8 + k));
                v.name[k] = 0;
                v.dev.cfg_w8(0, 0x11); v.dev.cfg_w8(1, 3); // EV_BITS, EV_ABS
                v.absolute = v.dev.cfg8(2) != 0;
                if (v.absolute) {
                    v.dev.cfg_w8(0, 0x12); v.dev.cfg_w8(1, 0); // ABS_INFO ABS_X
                    if (v.dev.cfg8(2) >= 8) v.abs_max_x = v.dev.cfg32(8 + 4);
                    v.dev.cfg_w8(0, 0x12); v.dev.cfg_w8(1, 1);
                    if (v.dev.cfg8(2) >= 8) v.abs_max_y = v.dev.cfg32(8 + 4);
                    if (!v.abs_max_x) v.abs_max_x = 32767;
                    if (!v.abs_max_y) v.abs_max_y = 32767;
                }
            }
            uint16_t n = v.dev.qsize(0);
            for (uint16_t i = 0; i < n; ++i) {
                v.q->desc[i] = {reinterpret_cast<uintptr_t>(&v.bufs[i]), sizeof(Event), virtio::DESC_WRITE, 0};
                v.q->avail_ring[i] = i;
            }
            virtio::mb();
            v.q->avail_idx = n;
            v.dev.ready();
            v.dev.notify(0);
            ++count;
        });
        return count > 0;
    }

    static bool ext_code(uint16_t code, uint8_t& sc, bool& ext) {
        ext = false;
        if (code >= 1 && code <= 83) { sc = static_cast<uint8_t>(code); return true; }
        switch (code) {
            case 86: sc = 0x56; return true;   // KEY_102ND (\ | do ABNT2)
            case 87: sc = 0x57; return true;   // F11
            case 88: sc = 0x58; return true;   // F12
            case 89: sc = 0x73; return true;   // KEY_RO (/ ? do ABNT2)
            default: break;
        }
        struct M { uint16_t c; uint8_t s; };
        static constexpr M E0[] = {{96, 0x1C}, {97, 0x1D}, {98, 0x35}, {100, 0x38}, {102, 0x47}, {103, 0x48},
                                   {104, 0x49}, {105, 0x4B}, {106, 0x4D}, {107, 0x4F}, {108, 0x50}, {109, 0x51},
                                   {110, 0x52}, {111, 0x53}, {125, 0x5B}, {126, 0x5C}};
        for (const M& m : E0) if (m.c == code) { sc = m.s; ext = true; return true; }
        return false;
    }

    void handle(Dev& v, const Event& e, Ps2KeyboardDecoder& kbd, EventQueue& q) {
        if (e.type == 1) { // EV_KEY
            if (e.code >= 0x110 && e.code <= 0x112) { // BTN_LEFT/RIGHT/MIDDLE
                uint8_t bit = static_cast<uint8_t>(1u << (e.code - 0x110));
                buttons = static_cast<uint8_t>(e.value ? (buttons | bit) : (buttons & ~bit));
                pointer_dirty = true; has_ptr = true;
                return;
            }
            if (e.code == 0x14A) { // BTN_TOUCH
                buttons = static_cast<uint8_t>(e.value ? (buttons | 1) : (buttons & ~1));
                pointer_dirty = true; has_ptr = true;
                return;
            }
            uint8_t sc; bool ext;
            if (!ext_code(e.code, sc, ext)) return;
            has_kbd = true;
            if (e.value == 0) { if (ext) kbd.feed(0xE0, q); kbd.feed(static_cast<uint8_t>(sc | 0x80), q); }
            else { if (ext) kbd.feed(0xE0, q); kbd.feed(sc, q); } // 1 = pressiona, 2 = repeticao
        } else if (e.type == 2) { // EV_REL
            if (e.code == 0) rel_x += static_cast<int32_t>(e.value);
            else if (e.code == 1) rel_y += static_cast<int32_t>(e.value);
            else if (e.code == 8) wheel += static_cast<int32_t>(e.value);
            pointer_dirty = true; has_ptr = true;
        } else if (e.type == 3) { // EV_ABS
            if (e.code == 0) abs_x = static_cast<int32_t>((static_cast<uint64_t>(e.value) * 65535u) / v.abs_max_x);
            else if (e.code == 1) abs_y = static_cast<int32_t>((static_cast<uint64_t>(e.value) * 65535u) / v.abs_max_y);
            pointer_dirty = true; has_ptr = true;
        } else if (e.type == 0 && pointer_dirty) { // EV_SYN: entrega o movimento acumulado
            InputEvent m;
            m.type = InputEvent::Type::MOUSE;
            m.buttons = buttons;
            if (v.absolute && abs_x >= 0 && abs_y >= 0) { m.absolute = 1; m.dx = abs_x; m.dy = abs_y; }
            else { m.dx = rel_x; m.dy = rel_y; }
            m.wheel = static_cast<int8_t>(wheel > 0 ? 1 : (wheel < 0 ? -1 : 0));
            q.push(m);
            rel_x = rel_y = wheel = 0;
            pointer_dirty = false;
        }
    }

    void poll(Ps2KeyboardDecoder& kbd, EventQueue& q) {
        for (int i = 0; i < count; ++i) {
            Dev& v = devs[i];
            // [T-09] coerencia DMA: o dispositivo escreve o anel usado e os eventos.
            hal::dma_invalidate(v.q, sizeof(*v.q));
            hal::dma_invalidate(v.bufs, sizeof(Event) * virtio::QSIZE);
            virtio::mb();
            uint16_t used = *reinterpret_cast<volatile uint16_t*>(&v.q->used_idx);
            uint16_t n = v.dev.qsize(0);
            bool recycled = false;
            while (v.last_used != used) {
                const virtio::Used& u = v.q->used_ring[v.last_used % n];
                uint32_t id = u.id < n ? u.id : 0;
                handle(v, v.bufs[id], kbd, q);
                v.q->avail_ring[v.q->avail_idx % n] = static_cast<uint16_t>(id);
                virtio::mb();
                ++v.q->avail_idx;
                ++v.last_used;
                recycled = true;
            }
            if (recycled) v.dev.notify(0);
        }
    }

    static bool has(const char* s, const char* sub) {
        size_t n = kstd::strlen(sub);
        for (; *s; ++s) if (memcmp(s, sub, n) == 0) return true;
        return false;
    }

    void describe(char* out, size_t cap) const {
        kstd::strcpy_safe(out, "virtio-input:", cap);
        for (int i = 0; i < count; ++i) {
            kstd::strcat_safe(out, i ? ", " : " ", cap);
            const char* kind = devs[i].absolute ? "tablet" : (has(devs[i].name, "eyboard") ? "teclado" : "mouse");
            kstd::strcat_safe(out, kind, cap);
        }
    }
};
} // namespace virtio_input

