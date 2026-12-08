#if defined(__x86_64__)
// GiraOS Elite 1.0 — audio x86_64: PCI por portas 0xCF8/0xCFC, AC'97 (I/O) e Intel HDA (MMIO).
#include "../hal.hpp"
#include "../hda.hpp"
#include "../pci_access.hpp"

namespace {
inline void outl(uint16_t p, uint32_t v) { asm volatile("outl %0, %1" :: "a"(v), "Nd"(p)); }
inline uint32_t inl(uint16_t p) { uint32_t v; asm volatile("inl %1, %0" : "=a"(v) : "Nd"(p)); return v; }
inline void outw(uint16_t p, uint16_t v) { asm volatile("outw %0, %1" :: "a"(v), "Nd"(p)); }
inline uint16_t inw(uint16_t p) { uint16_t v; asm volatile("inw %1, %0" : "=a"(v) : "Nd"(p)); return v; }
inline void outb(uint16_t p, uint8_t v) { asm volatile("outb %0, %1" :: "a"(v), "Nd"(p)); }
inline uint8_t inb(uint16_t p) { uint8_t v; asm volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }

struct PortConfig : pci::ConfigAccess {
    uint32_t read32(uint8_t b, uint8_t d, uint8_t f, uint16_t o) override {
        outl(0xCF8, 0x80000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(d) << 11) | (static_cast<uint32_t>(f) << 8) | (o & 0xFC));
        return inl(0xCFC);
    }
    void write32(uint8_t b, uint8_t d, uint8_t f, uint16_t o, uint32_t v) override {
        outl(0xCF8, 0x80000000u | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(d) << 11) | (static_cast<uint32_t>(f) << 8) | (o & 0xFC));
        outl(0xCFC, v);
    }
};

// AC'97: mixer (NAMBAR, BAR0) + bus master (NABMBAR, BAR1), BDL de 32 entradas.
class Ac97 : public audio::Sink {
public:
    const char* name() const override { return "AC'97 (ICH)"; }
    bool running() const override { return running_; }
    uint64_t frames_played() const override { return played_ / 4; }

    bool init(uint16_t nam, uint16_t nabm) {
        nam_ = nam; nabm_ = nabm;
        outl(nabm_ + 0x2C, 0x2);                          // sai do cold reset
        wait_us(2000);
        outw(nam_ + 0x00, 0);                              // reset do codec
        wait_us(1000);
        outw(nam_ + 0x02, 0x0000);                         // master sem mudo, 0 dB
        outw(nam_ + 0x18, 0x0808);                         // PCM out
        if (inw(nam_ + 0x28) & 1) { outw(nam_ + 0x2A, inw(nam_ + 0x2A) | 1); outw(nam_ + 0x2C, 48000); } // VRA
        ring_ = static_cast<uint8_t*>(kmalloc(RING + 64));
        bdl_ = static_cast<uint32_t*>(kmalloc(32 * 8 + 64));
        if (!ring_ || !bdl_) return false;
        if (reinterpret_cast<uint64_t>(ring_) >> 32 || reinterpret_cast<uint64_t>(bdl_) >> 32) return false; // DMA de 32 bits
        memset(ring_, 0, RING);
        for (int i = 0; i < 32; ++i) {
            bdl_[i * 2] = static_cast<uint32_t>(reinterpret_cast<uint64_t>(ring_ + i * ENTRY));
            bdl_[i * 2 + 1] = (ENTRY / 2) & 0xFFFF;         // numero de amostras de 16 bits
        }
        outb(nabm_ + 0x1B, 0x02);                          // reset do canal PCM out
        for (int i = 0; i < 1000 && (inb(nabm_ + 0x1B) & 2); ++i) wait_us(10);
        outl(nabm_ + 0x10, static_cast<uint32_t>(reinterpret_cast<uint64_t>(bdl_)));
        outb(nabm_ + 0x15, 31);
        outb(nabm_ + 0x1B, 0x01);                          // RUN
        last_pos_ = position();
        running_ = true;
        return true;
    }

    uint32_t writable() override {
        if (!running_) return 0;
        uint8_t civ = inb(nabm_ + 0x14);
        outb(nabm_ + 0x15, static_cast<uint8_t>((civ + 31) & 31)); // LVI sempre atras: anel infinito
        uint32_t pos = position();
        played_ += (pos + RING - last_pos_) % RING;
        last_pos_ = pos;
        if (written_ < played_) written_ = played_;
        uint64_t fill = written_ - played_;
        uint64_t room = RING - kstd::min_u64(fill, RING);
        return room > 4096 ? static_cast<uint32_t>((room - 4096) / 4) : 0;
    }

    void write(const int16_t* pcm, uint32_t frames) override {
        const uint8_t* s = reinterpret_cast<const uint8_t*>(pcm);
        uint32_t bytes = frames * 4;
        while (bytes) {
            uint32_t off = static_cast<uint32_t>(written_ % RING);
            uint32_t n = bytes < RING - off ? bytes : RING - off;
            memcpy(ring_ + off, s, n);
            written_ += n; s += n; bytes -= n;
        }
    }
    void stop() override { outb(nabm_ + 0x1B, 0); running_ = false; }

private:
    static constexpr uint32_t ENTRY = 2048, RING = 32 * ENTRY;
    uint32_t position() {
        uint8_t civ = inb(nabm_ + 0x14) & 31;
        uint16_t picb = inw(nabm_ + 0x18);
        return (civ * ENTRY + ENTRY - picb * 2u) % RING;
    }
    static void wait_us(uint64_t us) {
        uint64_t end = hal::read_ticks() + hal::ticks_per_second() / 1000000 * us + 1;
        while (hal::read_ticks() < end) hal::cpu_relax();
    }
    uint16_t nam_ = 0, nabm_ = 0;
    uint8_t* ring_ = nullptr;
    uint32_t* bdl_ = nullptr;
    uint32_t last_pos_ = 0;
    uint64_t played_ = 0, written_ = 0;
    bool running_ = false;
};

constinit PortConfig      g_cfg{};
constinit hda::Controller g_hda{};
constinit Ac97            g_ac97{};
constinit audio::Sink*    g_sink = nullptr;
constinit char            g_status[96] = "audio nao inicializado";
} // namespace

namespace hal {
void audio_init(const BootInfo&) {
    pci::Device d{};
    pci::Device pch_hda{}, fallback_hda{};
    bool has_pch = false, has_fallback = false;
    pci::for_each(g_cfg, [&](const pci::Device& cand) {
        if (cand.cls != 0x04 || cand.subcls != 0x03) return;
        // Intel Broadwell/Haswell HDMI HDA fica em 00:03.0 (8086:160C / 0A0C / 0C0C);
        // o codec analogico/alto-falantes internos (ALC3234 no Inspiron 5558) fica no PCH HDA (00:1B.0).
        const bool is_igpu_hdmi = (cand.vendor == 0x8086u) &&
            (cand.device == 0x160Cu || cand.device == 0x0A0Cu || cand.device == 0x0C0Cu || (cand.bus == 0 && cand.dev == 3));
        if (!is_igpu_hdmi && !has_pch) { pch_hda = cand; has_pch = true; }
        else if (!has_fallback) { fallback_hda = cand; has_fallback = true; }
    });
    if (has_pch || has_fallback) {
        d = has_pch ? pch_hda : fallback_hda;
        pci::enable(g_cfg, d);
        if (g_hda.init(static_cast<uintptr_t>(d.bar[0]))) { g_sink = &g_hda; kstd::strcpy_safe(g_status, g_hda.name(), sizeof(g_status)); return; }
        kstd::strcpy_safe(g_status, "HDA: ", sizeof(g_status));
        kstd::strcat_safe(g_status, g_hda.status(), sizeof(g_status));
    }
    if (pci::find(g_cfg, 0x04, 0x01, d) && d.bar_io[0] && d.bar_io[1]) { // AC'97
        pci::enable(g_cfg, d);
        if (g_ac97.init(static_cast<uint16_t>(d.bar[0]), static_cast<uint16_t>(d.bar[1]))) { g_sink = &g_ac97; kstd::strcpy_safe(g_status, g_ac97.name(), sizeof(g_status)); return; }
        kstd::strcpy_safe(g_status, "AC'97 encontrado, falha ao iniciar", sizeof(g_status));
        return;
    }
    if (!g_sink && g_status[0] == 'a') kstd::strcpy_safe(g_status, "sem dispositivo de audio PCI (use -device intel-hda -device hda-output ou -device AC97)", sizeof(g_status));
}
audio::Sink* audio_sink() { return g_sink; }
const char* audio_status() { return g_status; }
} // namespace hal
#endif

