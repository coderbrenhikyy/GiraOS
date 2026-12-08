#pragma once
#include "pci.hpp"
#include "hal.hpp"
#include "../kernel/heap.hpp"
#include "../kernel/audio/sink.hpp"

// Driver Intel High Definition Audio (MMIO, compartilhado x86_64/ARM64):
// reset do controlador, CORB/RIRB (com interface imediata como reserva),
// descoberta do codec (AFG, pinos, conversores DAC), configuracao do caminho
// de saida e stream de reproducao com BDL em anel (DMA, 48 kHz 16 bits estereo).
// Validado estruturalmente contra a especificacao HDA 1.0a; sem hardware de teste
// neste ambiente (QEMU: -device intel-hda -device hda-output).
namespace hda {

class Controller : public audio::Sink {
public:
    const char* name() const override { return name_; }
    uint32_t rate() const override { return 48000; }
    bool running() const override { return running_; }
    uint64_t frames_played() const override { return played_ / 4; }
    const char* status() const { return status_; }

    bool init(uintptr_t mmio) {
        base_ = mmio;
        if (!base_) return fail("BAR0 ausente");
        // 1) reset do controlador
        w32(0x08, r32(0x08) & ~1u);
        if (!wait([&] { return (r32(0x08) & 1) == 0; })) return fail("reset nao entrou");
        delay_us(100);
        w32(0x08, r32(0x08) | 1u);
        if (!wait([&] { return (r32(0x08) & 1) == 1; })) return fail("reset nao saiu");
        delay_us(1000); // codecs anunciam presenca em STATESTS
        uint16_t codecs = r16(0x0E);
        if (!codecs) return fail("nenhum codec HDA");
        gcap_ = r16(0x00);
        setup_corb_rirb();
        for (int c = 0; c < 15; ++c) {
            if (!(codecs & (1 << c))) continue;
            codec_ = static_cast<uint8_t>(c);
            if (configure_codec()) break;
        }
        if (!dac_) return fail("caminho de saida (pino -> DAC) nao encontrado");
        if (!setup_stream()) return false;
        kstd::strcpy_safe(name_, "Intel HDA (codec ", sizeof(name_));
        char num[8];
        kstd::u64_to_str(codec_, num);
        kstd::strcat_safe(name_, num, sizeof(name_));
        kstd::strcat_safe(name_, use_imm_ ? ", imediato)" : ", CORB/RIRB)", sizeof(name_));
        status_ = "ok";
        running_ = true;
        return true;
    }

    uint32_t writable() override {
        if (!running_) return 0;
        uint32_t lp = r32(sd_ + 0x04);
        uint32_t delta = (lp + RING - last_lpib_) % RING;
        last_lpib_ = lp;
        played_ += delta;
        if (written_ < played_) written_ = played_; // underrun: avanca
        uint64_t fill = written_ - played_;
        uint64_t room = RING - kstd::min_u64(fill, RING) ;
        return room > GUARD ? static_cast<uint32_t>((room - GUARD) / 4) : 0;
    }

    void write(const int16_t* pcm, uint32_t frames) override {
        if (!running_) return;
        const uint8_t* src = reinterpret_cast<const uint8_t*>(pcm);
        uint32_t bytes = frames * 4;
        while (bytes) {
            uint32_t off = static_cast<uint32_t>(written_ % RING);
            uint32_t n = kstd::min_i32(static_cast<int32_t>(bytes), static_cast<int32_t>(RING - off));
            memcpy(ring_ + off, src, n);
            hal::dma_clean(ring_ + off, n); audio::dma_flush(ring_ + off, n);
            written_ += n;
            src += n;
            bytes -= n;
        }
    }

    void stop() override {
        if (sd_) w32(sd_, r32(sd_) & ~2u);
        running_ = false;
    }

private:
    static constexpr uint32_t BDL_ENTRIES = 12, RING = BDL_ENTRIES * 4096, GUARD = 1024;

    volatile uint8_t* reg(uint32_t o) const { return reinterpret_cast<volatile uint8_t*>(base_ + o); }
    uint32_t r32(uint32_t o) const { return *reinterpret_cast<volatile uint32_t*>(reg(o)); }
    uint16_t r16(uint32_t o) const { return *reinterpret_cast<volatile uint16_t*>(reg(o)); }
    uint8_t r8(uint32_t o) const { return *reg(o); }
    void w32(uint32_t o, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(reg(o)) = v; }
    void w16(uint32_t o, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(reg(o)) = v; }
    void w8(uint32_t o, uint8_t v) { *reg(o) = v; }

    bool fail(const char* m) { status_ = m; return false; }

    static uint64_t us_to_ticks(uint64_t us) {
        const uint64_t f = hal::ticks_per_second();
        const uint64_t q = f / 1000000ULL;
        const uint64_t r = f % 1000000ULL;
        return q * us + (r * us) / 1000000ULL + 1ULL;
    }
    static void delay_us(uint64_t us) {
        uint64_t end = hal::read_ticks() + us_to_ticks(us);
        while (hal::read_ticks() < end) hal::cpu_relax();
    }
    template <typename F> static bool wait(F cond, uint64_t us = 100000) {
        uint64_t end = hal::read_ticks() + us_to_ticks(us);
        while (hal::read_ticks() < end) { if (cond()) return true; hal::cpu_relax(); }
        return cond();
    }

    void setup_corb_rirb() {
        corb_ = static_cast<uint32_t*>(aligned(1024));
        rirb_ = static_cast<uint64_t*>(aligned(2048));
        if (!corb_ || !rirb_) { use_imm_ = true; return; }
        w8(0x4C, 0); w8(0x5C, 0);                           // para DMAs
        wait([&] { return (r8(0x4C) & 2) == 0 && (r8(0x5C) & 2) == 0; });
        uint64_t ca = reinterpret_cast<uint64_t>(corb_), ra = reinterpret_cast<uint64_t>(rirb_);
        w32(0x40, static_cast<uint32_t>(ca)); w32(0x44, static_cast<uint32_t>(ca >> 32));
        w32(0x50, static_cast<uint32_t>(ra)); w32(0x54, static_cast<uint32_t>(ra >> 32));
        w8(0x4E, 0x02); w8(0x5E, 0x02);                      // 256 entradas
        w16(0x4A, 0x8000);                                   // reset do ponteiro de leitura CORB
        wait([&] { return (r16(0x4A) & 0x8000) != 0; }, 1000);
        w16(0x4A, 0);
        wait([&] { return (r16(0x4A) & 0x8000) == 0; }, 1000);
        w16(0x48, 0);
        w16(0x58, 0x8000);                                   // reset do ponteiro de escrita RIRB
        w16(0x5A, 1);
        rirb_rp_ = 0;
        w8(0x4C, 0x02); w8(0x5C, 0x02);                      // liga DMAs
        if (!wait([&] { return (r8(0x4C) & 2) && (r8(0x5C) & 2); }, 10000)) use_imm_ = true;
    }

    void* aligned(size_t n) {
        uint8_t* p = static_cast<uint8_t*>(kmalloc(n + 128));
        if (!p) return nullptr;
        return reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(p) + 127) & ~static_cast<uintptr_t>(127));
    }

    uint32_t send(uint32_t cmd) {
        if (!use_imm_) {
            uint16_t wp = static_cast<uint16_t>((r16(0x48) + 1) & 0xFF);
            corb_[wp] = cmd;
            hal::dma_clean(&corb_[wp], 4); audio::dma_flush(&corb_[wp], 4);
            w16(0x48, wp);
            uint16_t want = static_cast<uint16_t>((rirb_rp_ + 1) & 0xFF);
            if (wait([&] { return (r16(0x58) & 0xFF) == want; }, 20000)) {
                rirb_rp_ = want;
                hal::dma_invalidate(&rirb_[want], 8); audio::dma_flush(&rirb_[want], 8);
                return static_cast<uint32_t>(rirb_[want]);
            }
            use_imm_ = true; // controlador sem CORB/RIRB funcional: usa a interface imediata
        }
        wait([&] { return (r16(0x68) & 1) == 0; }, 10000);
        w16(0x68, 2);          // limpa IRV
        w32(0x60, cmd);
        w16(0x68, 1);          // ICB
        if (!wait([&] { return (r16(0x68) & 3) == 2; }, 20000)) return 0xFFFFFFFF;
        return r32(0x64);
    }

    uint32_t verb12(uint8_t nid, uint16_t verb, uint8_t payload) {
        return send((static_cast<uint32_t>(codec_) << 28) | (static_cast<uint32_t>(nid) << 20) | (static_cast<uint32_t>(verb) << 8) | payload);
    }
    uint32_t verb4(uint8_t nid, uint8_t verb, uint16_t payload) {
        return send((static_cast<uint32_t>(codec_) << 28) | (static_cast<uint32_t>(nid) << 20) | (static_cast<uint32_t>(verb) << 16) | payload);
    }
    uint32_t param(uint8_t nid, uint8_t p) { return verb12(nid, 0xF00, p); }

    int connections(uint8_t nid, uint8_t* out, int max) {
        uint32_t len = param(nid, 0x0E);
        if (len == 0xFFFFFFFF) return 0;
        int n = static_cast<int>(len & 0x7F);
        bool lng = len & 0x80;
        int got = 0;
        for (int i = 0; i < n && got < max; i += lng ? 2 : 4) {
            uint32_t r = verb12(nid, 0xF02, static_cast<uint8_t>(i));
            for (int k = 0; k < (lng ? 2 : 4) && i + k < n && got < max; ++k)
                out[got++] = static_cast<uint8_t>(lng ? (r >> (16 * k)) & 0xFFFF : (r >> (8 * k)) & 0xFF);
        }
        return got;
    }

    uint8_t widget_type(uint8_t nid) { return static_cast<uint8_t>((param(nid, 0x09) >> 20) & 0xF); }

    // Busca em profundidade (ate 4 niveis) de um pino ate um DAC.
    bool find_path(uint8_t nid, int depth) {
        if (depth > 4) return false;
        path_[depth] = nid;
        if (widget_type(nid) == 0) { path_len_ = depth + 1; dac_ = nid; return true; }
        uint8_t conn[16];
        int n = connections(nid, conn, 16);
        for (int i = 0; i < n; ++i) {
            sel_[depth] = static_cast<uint8_t>(i);
            if (find_path(conn[i], depth + 1)) return true;
        }
        return false;
    }

    bool configure_codec() {
        uint32_t sub = param(0, 0x04);
        if (sub == 0xFFFFFFFF) return false;
        uint16_t fg_start = static_cast<uint16_t>((sub >> 16) & 0xFFu), fg_n = static_cast<uint16_t>(sub & 0xFFu);
        for (uint16_t fgi = fg_start; fgi < fg_start + fg_n && fgi <= 0xFFu; ++fgi) {
            uint8_t fg = static_cast<uint8_t>(fgi);
            if ((param(fg, 0x05) & 0xFF) != 1) continue; // grupo de funcao de audio
            afg_ = fg;
            verb12(fg, 0x705, 0); // D0
            uint32_t ws = param(fg, 0x04);
            uint8_t w0 = static_cast<uint8_t>(ws >> 16), wn = static_cast<uint8_t>(ws & 0xFF);
            // Preferencia: fone > linha > alto-falante, pinos conectados.
            static constexpr uint8_t PREF[3] = {2, 0, 1};
            for (uint8_t want : PREF) {
                for (uint16_t nidi = w0; nidi < static_cast<uint16_t>(w0) + wn && nidi <= 0xFFu; ++nidi) {
                    uint8_t nid = static_cast<uint8_t>(nidi);
                    if (widget_type(nid) != 4) continue;
                    uint32_t cfg = verb12(nid, 0xF1C, 0);
                    if ((cfg >> 30) == 1) continue;              // sem conexao fisica
                    if (((cfg >> 20) & 0xF) != want) continue;
                    if (!(param(nid, 0x0C) & 0x10)) continue;     // nao suporta saida
                    path_len_ = 0;
                    if (!find_path(nid, 0)) continue;
                    pin_ = nid;
                    pin_is_hp_ = want == 2;
                    return apply_path();
                }
            }
        }
        return false;
    }

    bool apply_path() {
        for (int i = 0; i < path_len_; ++i) {
            uint8_t nid = path_[i];
            verb12(nid, 0x705, 0);
            uint32_t ocaps = param(nid, 0x12);
            uint16_t gain = static_cast<uint16_t>(ocaps & 0x7F);  // offset = 0 dB
            verb4(nid, 0x3, static_cast<uint16_t>(0xB000 | gain));  // amp de saida E+D sem mudo
            if (i + 1 < path_len_) {
                verb12(nid, 0x701, sel_[i]);                        // seleciona a conexao
                verb4(nid, 0x3, static_cast<uint16_t>(0x7000 | (sel_[i] << 8) | gain)); // amp de entrada
            }
        }
        uint32_t pcaps = param(pin_, 0x0C);
        verb12(pin_, 0x707, static_cast<uint8_t>(0x40 | (pin_is_hp_ ? 0x80 : 0)));
        if (pcaps & (1u << 16)) verb12(pin_, 0x70C, 0x02); // EAPD
        verb12(dac_, 0x706, 0x10);   // stream 1, canal 0
        verb4(dac_, 0x2, 0x0011);    // 48 kHz, 16 bits, 2 canais
        return true;
    }

    bool setup_stream() {
        uint32_t iss = (gcap_ >> 8) & 0xF, oss = (gcap_ >> 12) & 0xF;
        if (!oss) return fail("controlador sem streams de saida");
        sd_ = 0x80 + iss * 0x20;
        w32(sd_, r32(sd_) | 1u);
        wait([&] { return (r32(sd_) & 1) != 0; }, 1000);
        w32(sd_, r32(sd_) & ~1u);
        wait([&] { return (r32(sd_) & 1) == 0; }, 1000);
        ring_ = static_cast<uint8_t*>(aligned(RING));
        bdl_ = static_cast<uint32_t*>(aligned(16 * BDL_ENTRIES));
        if (!ring_ || !bdl_) return fail("sem memoria DMA");
        memset(ring_, 0, RING);
        for (uint32_t i = 0; i < BDL_ENTRIES; ++i) {
            uint64_t a = reinterpret_cast<uint64_t>(ring_ + i * 4096);
            bdl_[i * 4 + 0] = static_cast<uint32_t>(a);
            bdl_[i * 4 + 1] = static_cast<uint32_t>(a >> 32);
            bdl_[i * 4 + 2] = 4096;
            bdl_[i * 4 + 3] = 0;
        }
        audio::dma_flush(ring_, RING);
        hal::dma_clean(bdl_, 16 * BDL_ENTRIES); audio::dma_flush(bdl_, 16 * BDL_ENTRIES);
        uint64_t b = reinterpret_cast<uint64_t>(bdl_);
        w32(sd_ + 0x18, static_cast<uint32_t>(b));
        w32(sd_ + 0x1C, static_cast<uint32_t>(b >> 32));
        w32(sd_ + 0x08, RING);
        w16(sd_ + 0x0C, static_cast<uint16_t>(BDL_ENTRIES - 1));
        w16(sd_ + 0x12, 0x0011);
        w32(sd_, (r32(sd_) & 0xFF0FFFFFu) | (1u << 20)); // tag de stream 1
        w32(sd_, r32(sd_) | 2u);                        // RUN
        last_lpib_ = r32(sd_ + 0x04);
        return true;
    }

    uintptr_t base_ = 0;
    uint16_t gcap_ = 0;
    uint32_t* corb_ = nullptr;
    uint64_t* rirb_ = nullptr;
    uint16_t rirb_rp_ = 0;
    bool use_imm_ = false;
    uint8_t codec_ = 0, afg_ = 0, pin_ = 0, dac_ = 0;
    bool pin_is_hp_ = false;
    uint8_t path_[8] = {}, sel_[8] = {};
    int path_len_ = 0;
    uint32_t sd_ = 0;
    uint8_t* ring_ = nullptr;
    uint32_t* bdl_ = nullptr;
    uint32_t last_lpib_ = 0;
    uint64_t played_ = 0, written_ = 0;
    bool running_ = false;
    char name_[48] = "Intel HDA";
    const char* status_ = "nao inicializado";
};
} // namespace hda

