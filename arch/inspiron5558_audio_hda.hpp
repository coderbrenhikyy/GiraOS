#pragma once
// GiraOS Elite v4.1 — Driver Nativo de Audio Realtek ALC3234 (ALC255) + Intel Broadwell-U HDA
//
// Hardware alvo no Dell Inspiron 15 5558:
//   - Controlador HDA PCH-LP: PCI 8086:9CA0 (Intel Wildcat Point-LP HD Audio)
//   - Controlador HDA HDMI:   PCI 8086:160C (Intel Broadwell-U Audio Controller)
//   - Codec interno:          Realtek ALC3234 / ALC255 (Vendor 0x10EC, Device 0x0255)
// Recursos:
//   - Buffer DMA circular ampliado de 85 ms (4 paginas = 16 KiB) para 256 ms (12 paginas = 48 KiB @ 48 kHz estereo 16-bit)
//     para eliminar estalos e underruns em hardware real.
//   - Deteccao de falha de audio: codec sem resposta (0xFFFFFFFF), erro de FIFO/descritor (FIFOE/DESE),
//     travamento de DMA (LPIB estagnado) e contagem de underruns.
//   - Verbos HD Audio nativos (SET_AMP_GAIN_MUTE, SET_PIN_WIDGET_CONTROL, GET_PIN_SENSE)
//   - Controle continuo de volume 0..100% + mute instantaneo sem estalo
//   - Deteccao automatica de fone P2 (combo headset jack-sense) com auto-switch Speaker <-> Headphone
//   - Roteamento selecionavel para saida HDMI Audio

#include <stdint.h>
#include <stddef.h>

namespace inspiron_audio {

inline constexpr uint16_t PCI_VENDOR_INTEL     = 0x8086u;
inline constexpr uint16_t PCI_DEV_BDW_PCH_HDA  = 0x9CA0u;
inline constexpr uint16_t PCI_DEV_BDW_HDMI_HDA = 0x160Cu;
inline constexpr uint32_t CODEC_ALC255_ID      = 0x10EC0255u;

// Parametros do buffer circular HDA DMA (48 kHz, estereo, 16-bit PCM = 4 bytes/quadro = 192 bytes/ms):
// 12 paginas BDL de 4096 bytes = 49152 bytes = 12288 quadros = 256 ms exatos (anteriormente 4 paginas = ~85 ms).
inline constexpr uint32_t AUDIO_SAMPLE_RATE_HZ  = 48000u;
inline constexpr uint32_t AUDIO_CHANNELS        = 2u;
inline constexpr uint32_t AUDIO_BYTES_PER_FRAME = 4u;
inline constexpr uint32_t AUDIO_BDL_PAGE_BYTES  = 4096u;
inline constexpr uint32_t AUDIO_BDL_ENTRIES     = 12u;
inline constexpr uint32_t AUDIO_BUFFER_BYTES    = AUDIO_BDL_ENTRIES * AUDIO_BDL_PAGE_BYTES; // 49152 bytes
inline constexpr uint32_t AUDIO_BUFFER_FRAMES   = AUDIO_BUFFER_BYTES / AUDIO_BYTES_PER_FRAME; // 12288 quadros
inline constexpr uint32_t AUDIO_BUFFER_MS       = (AUDIO_BUFFER_FRAMES * 1000u) / AUDIO_SAMPLE_RATE_HZ; // 256 ms
inline constexpr uint32_t AUDIO_GUARD_BYTES     = 2048u; // margem de seguranca (~10.6 ms)
inline constexpr uint32_t HDA_VERB_INVALID_RESP = 0xFFFFFFFFu;
inline constexpr uint8_t  HDA_SDSTS_FIFOE       = 0x08u; // Stream Descriptor FIFO Error (bit 3)
inline constexpr uint8_t  HDA_SDSTS_DESE        = 0x10u; // Stream Descriptor Error (bit 4)
inline constexpr uint32_t DMA_STALL_THRESHOLD   = 4u;    // sondagens consecutivas sem avanco de LPIB

// Nos (NIDs) padrao do codec Realtek ALC3234 / ALC255
inline constexpr uint8_t NID_DAC_MAIN   = 0x02u;
inline constexpr uint8_t NID_PIN_SPK    = 0x14u; // Alto-falantes internos
inline constexpr uint8_t NID_PIN_HP     = 0x21u; // Saida P2 Fone de Ouvido
inline constexpr uint8_t NID_PIN_MIC    = 0x12u; // Microfone interno

// Verbos HD Audio (Intel HDA Spec 1.0a)
inline constexpr uint32_t VERB_SET_AMP_GAIN  = 0x30000u;
inline constexpr uint32_t VERB_SET_PIN_CTRL  = 0x70700u;
inline constexpr uint32_t VERB_GET_PIN_SENSE = 0xF0900u;

enum class OutputRoute : uint8_t { INTERNAL_SPEAKERS = 0, HEADPHONES_JACK = 1, HDMI_DIGITAL = 2 };

enum class AudioFault : uint8_t {
    NONE = 0,
    CODEC_UNRESPONSIVE, // codec retornou 0xFFFFFFFF (timeout CORB/RIRB ou barramento preso)
    DMA_STALLED,        // ponteiro LPIB nao avancou ou saiu dos limites do buffer de 256 ms
    BUFFER_UNDERRUN,    // esvaziamento do buffer circular durante reproducao
    FIFO_ERROR          // bits FIFOE ou DESE ativos no registrador SDnSTS do controlador HDA
};

struct AudioHealth {
    AudioFault last_fault = AudioFault::NONE;
    uint32_t   fault_count = 0;
    uint32_t   underrun_count = 0;
    uint32_t   dma_stall_polls = 0;
    uint32_t   last_dma_pos = 0;
    bool       has_dma_sample = false;
    bool       healthy = true;
};

struct HdaOps {
    void* ctx = nullptr;
    uint32_t (*send_verb)(void* ctx, uint8_t codec, uint8_t nid, uint32_t verb) = nullptr;
};

class RealtekAlc3234Driver {
public:
    static bool is_supported_pci(uint16_t vendor, uint16_t device) {
        return vendor == PCI_VENDOR_INTEL &&
               (device == PCI_DEV_BDW_PCH_HDA || device == PCI_DEV_BDW_HDMI_HDA);
    }

    static constexpr uint32_t buffer_ms() { return AUDIO_BUFFER_MS; }
    static constexpr uint32_t buffer_bytes() { return AUDIO_BUFFER_BYTES; }
    static constexpr uint32_t bdl_entries() { return AUDIO_BDL_ENTRIES; }

    bool init(uint16_t vendor, uint16_t device, const HdaOps& ops) {
        ready_ = false;
        if (!is_supported_pci(vendor, device) || !ops.send_verb) return false;
        ops_ = ops;
        health_ = AudioHealth{};
        ready_ = true;
        muted_ = false;
        volume_pct_ = 65u;
        route_ = (device == PCI_DEV_BDW_HDMI_HDA) ? OutputRoute::HDMI_DIGITAL : OutputRoute::INTERNAL_SPEAKERS;
        apply_hardware_state();
        return health_.healthy;
    }

    bool set_volume(uint8_t pct) {
        if (!ready_) return false;
        if (pct > 100u) pct = 100u;
        volume_pct_ = pct;
        if (pct > 0u) muted_ = false;
        apply_hardware_state();
        return health_.healthy;
    }

    void step_volume(int delta) {
        if (!ready_) return;
        int v = static_cast<int>(volume_pct_) + delta;
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        set_volume(static_cast<uint8_t>(v));
    }

    void toggle_mute() {
        if (!ready_) return;
        muted_ = !muted_;
        apply_hardware_state();
    }

    void set_route(OutputRoute r) {
        if (!ready_) return;
        route_ = r;
        apply_hardware_state();
    }

    // Sonda o pino P2 (NID 0x21): bit 31 = Presence Detect -> comuta automaticamente Speaker <-> Fone.
    // Rejeita resposta 0xFFFFFFFF (falha de codec) sem corromper o estado do jack.
    bool poll_headphone_jack() {
        if (!ready_) return false;
        const uint32_t sense = ops_.send_verb(ops_.ctx, 0u, NID_PIN_HP, VERB_GET_PIN_SENSE);
        if (sense == HDA_VERB_INVALID_RESP) {
            record_fault(AudioFault::CODEC_UNRESPONSIVE);
            return hp_plugged_;
        }
        const bool plugged = (sense & 0x80000000u) != 0u;
        if (plugged != hp_plugged_) {
            hp_plugged_ = plugged;
            if (route_ != OutputRoute::HDMI_DIGITAL) {
                route_ = hp_plugged_ ? OutputRoute::HEADPHONES_JACK : OutputRoute::INTERNAL_SPEAKERS;
                apply_hardware_state();
            }
        }
        return hp_plugged_;
    }

    // Monitora saude do fluxo HDA DMA (LPIB dentro dos 49152 bytes / 256 ms, sem FIFO/DESE nem estagnacao).
    bool check_stream_health(uint32_t dma_pos_bytes, uint8_t stream_status_reg, bool stream_running) {
        if (!ready_) return false;
        if ((stream_status_reg & (HDA_SDSTS_FIFOE | HDA_SDSTS_DESE)) != 0u) {
            record_fault(AudioFault::FIFO_ERROR);
            return false;
        }
        if (dma_pos_bytes >= AUDIO_BUFFER_BYTES) {
            record_fault(AudioFault::DMA_STALLED);
            return false;
        }
        if (stream_running) {
            if (health_.has_dma_sample && dma_pos_bytes == health_.last_dma_pos) {
                ++health_.dma_stall_polls;
                if (health_.dma_stall_polls >= DMA_STALL_THRESHOLD) {
                    record_fault(AudioFault::DMA_STALLED);
                    return false;
                }
            } else {
                health_.dma_stall_polls = 0u;
            }
            health_.last_dma_pos = dma_pos_bytes;
            health_.has_dma_sample = true;
        } else {
            health_.dma_stall_polls = 0u;
            health_.has_dma_sample = false;
        }
        return health_.healthy;
    }

    void report_underrun() {
        if (!ready_) return;
        ++health_.underrun_count;
        record_fault(AudioFault::BUFFER_UNDERRUN);
    }

    void clear_fault() {
        health_.last_fault = AudioFault::NONE;
        health_.dma_stall_polls = 0u;
        health_.has_dma_sample = false;
        health_.healthy = true;
    }

    bool ready() const { return ready_; }
    uint8_t volume() const { return volume_pct_; }
    bool muted() const { return muted_; }
    bool headphone_plugged() const { return hp_plugged_; }
    OutputRoute route() const { return route_; }
    uint32_t verbs_sent() const { return verbs_sent_; }
    const AudioHealth& health() const { return health_; }
    bool has_fault() const { return !health_.healthy || health_.last_fault != AudioFault::NONE; }

private:
    bool ready_ = false;
    bool muted_ = false;
    bool hp_plugged_ = false;
    uint8_t volume_pct_ = 65u;
    OutputRoute route_ = OutputRoute::INTERNAL_SPEAKERS;
    HdaOps ops_{};
    uint32_t verbs_sent_ = 0;
    AudioHealth health_{};

    void record_fault(AudioFault f) {
        health_.last_fault = f;
        ++health_.fault_count;
        health_.healthy = false;
    }

    void send_checked_verb(uint8_t nid, uint32_t verb) {
        const uint32_t resp = ops_.send_verb(ops_.ctx, 0u, nid, verb);
        ++verbs_sent_;
        if (resp == HDA_VERB_INVALID_RESP) {
            record_fault(AudioFault::CODEC_UNRESPONSIVE);
        }
    }

    void apply_hardware_state() {
        // Ganho HDA 0..87 (passo de 0.75 dB no ALC255); bit 7 = Mute
        const uint32_t gain = muted_ ? 0x80u : static_cast<uint32_t>((volume_pct_ * 87u) / 100u);
        // Set Output Amp Left+Right no DAC principal
        send_checked_verb(NID_DAC_MAIN, VERB_SET_AMP_GAIN | 0xB000u | gain);
        // Habilita somente o pino da rota ativa (evita vazamento nos alto-falantes com fone plugado)
        const uint32_t spk_en = (route_ == OutputRoute::INTERNAL_SPEAKERS && !muted_) ? 0x40u : 0x00u;
        const uint32_t hp_en  = (route_ == OutputRoute::HEADPHONES_JACK && !muted_)  ? 0xC0u : 0x00u; // OUT + HP_AMP
        send_checked_verb(NID_PIN_SPK, VERB_SET_PIN_CTRL | spk_en);
        send_checked_verb(NID_PIN_HP,  VERB_SET_PIN_CTRL | hp_en);
    }
};

inline RealtekAlc3234Driver& hda() {
    static RealtekAlc3234Driver d;
    return d;
}

} // namespace inspiron_audio
