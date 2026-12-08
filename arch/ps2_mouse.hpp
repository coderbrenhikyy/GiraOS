#pragma once
// GiraOS Elite v4.1 — Decodificador PS/2 para Mouse e Touchpad (3/4 bytes, roda, 5 botoes, auto-reset e ressincronizacao)
#include "hal.hpp"

enum class Ps2MouseMode : uint8_t {
    STANDARD_3B         = 0, // ID 0x00: 3 bytes, 3 botoes
    INTELLIMOUSE_WHEEL  = 1, // ID 0x03: 4 bytes, 3 botoes + roda (Z 8-bit)
    INTELLIMOUSE_5BTN   = 2  // ID 0x04: 4 bytes, 5 botoes + roda (Z 4-bit)
};

// Decodificador de pacotes PS/2 freestanding e constinit-compativel:
//  - Detecta auto-reset do touchpad/mouse (sequencia BAT 0xAA 0x00) e aciona reconfiguracao imediata;
//  - Suporta 3 bytes padrao, roda de rolagem (ID 0x03) e 5 botoes + roda (ID 0x04);
//  - Ressincronizacao segura por bit 3 do byte de flags, bits reservados [7:6] no byte 3 (modo 5 botoes),
//    descarte de overflow (0xC0) e timeout opcional entre bytes de um pacote incompleto.
class Ps2MouseDecoder {
public:
    using ReconfigFn = void (*)(void* ctx);

    static constexpr uint8_t  BAT_SELF_TEST_OK = 0xAAu;
    static constexpr uint8_t  BAT_DEVICE_ID    = 0x00u;
    static constexpr uint8_t  PS2_ACK          = 0xFAu;
    static constexpr uint32_t PACKET_TIMEOUT_MS = 100u;

    constexpr Ps2MouseDecoder() = default;

    void set_mode(Ps2MouseMode m) {
        mode_ = m;
        cycle_ = 0;
        bat_pending_ = false;
    }

    Ps2MouseMode mode() const { return mode_; }

    uint8_t packet_size() const {
        return (mode_ == Ps2MouseMode::STANDARD_3B) ? 3u : 4u;
    }

    void set_reconfigure_callback(ReconfigFn fn, void* ctx = nullptr) {
        reconfig_fn_ = fn;
        reconfig_ctx_ = ctx;
    }

    // Sequencia de reconfiguracao PS/2 (padroes + sonda roda ID 0x03 + sonda 5 botoes ID 0x04 + enable 0xF4).
    // Retorna true se o streaming foi reabilitado com sucesso.
    bool reconfigure_device(bool (*send_cmd)(void* ctx, uint8_t byte),
                            bool (*read_byte)(void* ctx, uint8_t& out),
                            void* ctx) {
        if (!send_cmd || !read_byte) return false;
        auto send_expect_ack = [&](uint8_t cmd) -> bool {
            if (!send_cmd(ctx, cmd)) return false;
            uint8_t ack = 0;
            return read_byte(ctx, ack) && ack == PS2_ACK;
        };
        auto set_rate = [&](uint8_t rate) -> bool {
            return send_expect_ack(0xF3u) && send_expect_ack(rate);
        };
        auto read_id = [&](uint8_t& id) -> bool {
            if (!send_expect_ack(0xF2u)) return false;
            return read_byte(ctx, id);
        };

        if (!send_expect_ack(0xF6u)) return false; // Set Defaults

        Ps2MouseMode detected = Ps2MouseMode::STANDARD_3B;
        uint8_t id = 0;
        // Sonda extensao roda de rolagem (200, 100, 80 -> ID 0x03)
        if (set_rate(200u) && set_rate(100u) && set_rate(80u) && read_id(id) && id == 0x03u) {
            detected = Ps2MouseMode::INTELLIMOUSE_WHEEL;
            // Sonda extensao 5 botoes (200, 200, 80 -> ID 0x04)
            if (set_rate(200u) && set_rate(200u) && set_rate(80u) && read_id(id) && id == 0x04u) {
                detected = Ps2MouseMode::INTELLIMOUSE_5BTN;
            }
        }

        if (!send_expect_ack(0xF4u)) return false; // Enable Data Reporting
        mode_ = detected;
        cycle_ = 0;
        bat_pending_ = false;
        needs_reconfig_ = false;
        last_byte_ = 0;
        return true;
    }

    void feed(uint8_t b, EventQueue& out) {
        feed_internal(b, out, 0u, false);
    }

    void feed(uint8_t b, EventQueue& out, uint32_t now_ms) {
        feed_internal(b, out, now_ms, true);
    }

    void reset() {
        cycle_ = 0;
        bat_pending_ = false;
        last_byte_ = 0;
        has_pkt_time_ = false;
    }

    bool consume_reconfigure_request() {
        const bool r = needs_reconfig_;
        needs_reconfig_ = false;
        return r;
    }

    bool     needs_reconfigure() const { return needs_reconfig_; }
    uint32_t auto_reset_count() const { return auto_reset_count_; }
    uint32_t resync_count() const { return resync_count_; }
    uint32_t overflow_count() const { return overflow_count_; }
    uint32_t packets_decoded() const { return packets_decoded_; }

private:
    void trigger_auto_reset() {
        cycle_ = 0;
        bat_pending_ = false;
        has_pkt_time_ = false;
        last_byte_ = 0;
        ++auto_reset_count_;
        needs_reconfig_ = true;
        if (reconfig_fn_) {
            reconfig_fn_(reconfig_ctx_);
            needs_reconfig_ = false;
        }
    }

    void feed_internal(uint8_t b, EventQueue& out, uint32_t now_ms, bool use_time) {
        // 1) Timeout de pacote incompleto: ressincroniza com seguranca
        if (use_time && cycle_ > 0 && has_pkt_time_ && (now_ms - pkt_start_ms_) > PACKET_TIMEOUT_MS) {
            cycle_ = 0;
            bat_pending_ = false;
            has_pkt_time_ = false;
            ++resync_count_;
        }

        // 2) Deteccao imediata de auto-reset BAT (0xAA 0x00) no inicio do pacote ou fora de sincronia
        if (bat_pending_) {
            bat_pending_ = false;
            if (b == BAT_DEVICE_ID) {
                trigger_auto_reset();
                return;
            }
            // Nao era 0xAA 0x00: 0xAA tinha bit 7 (Y-overflow) ativo, descarta e ressincroniza
            cycle_ = 0;
            has_pkt_time_ = false;
            ++resync_count_;
        }

        if (cycle_ == 0) {
            if (b == BAT_SELF_TEST_OK) {
                bat_pending_ = true;
                last_byte_ = b;
                return;
            }
            // Auto-reset ocorrido no ultimo byte do pacote anterior (prev=0xAA, atual=0x00 fora de sincronia)
            if (last_byte_ == BAT_SELF_TEST_OK && b == BAT_DEVICE_ID) {
                trigger_auto_reset();
                return;
            }
            if ((b & 0x08u) == 0u) {
                last_byte_ = b;
                ++resync_count_;
                return; // fora de sincronia: aguarda byte de flags com bit 3 = 1
            }
            if (use_time) {
                pkt_start_ms_ = now_ms;
                has_pkt_time_ = true;
            }
        } else if (cycle_ == 2u && pkt_[1] == BAT_SELF_TEST_OK && b == BAT_DEVICE_ID) {
            // Auto-reset no meio do pacote: exige overflow (0xC0) no cabecalho para nao gerar
            // falso positivo em movimentos rapidos validos (dx == +170, dy == 0).
            if ((pkt_[0] & 0xC0u) != 0u) {
                trigger_auto_reset();
                return;
            }
        } else if (cycle_ == 3u && pkt_[2] == BAT_SELF_TEST_OK && b == BAT_DEVICE_ID) {
            // Auto-reset no byte 2/3 em modo 4 bytes: exige overflow (0xC0) no cabecalho.
            if ((pkt_[0] & 0xC0u) != 0u) {
                trigger_auto_reset();
                return;
            }
        }

        pkt_[cycle_++] = b;
        last_byte_ = b;

        const uint8_t need = packet_size();
        if (cycle_ < need) return;
        cycle_ = 0;
        has_pkt_time_ = false;

        const uint8_t flags = pkt_[0];
        if ((flags & 0xC0u) != 0u) {
            ++overflow_count_;
            return; // descarta pacote com overflow X/Y
        }

        uint8_t buttons = static_cast<uint8_t>(flags & 0x07u);
        int8_t wheel = 0;

        if (mode_ == Ps2MouseMode::INTELLIMOUSE_WHEEL) {
            const int32_t z = static_cast<int32_t>(static_cast<int8_t>(pkt_[3]));
            int32_t w = -z; // PS/2: Z negativo = rolar para cima -> wheel positivo
            if (w > 127) w = 127;
            if (w < -127) w = -127;
            wheel = static_cast<int8_t>(w);
        } else if (mode_ == Ps2MouseMode::INTELLIMOUSE_5BTN) {
            // Em modo 5 botoes (ID 0x04), bits [7:6] do byte 3 devem ser 0; caso contrario houve dessincronia
            if ((pkt_[3] & 0xC0u) != 0u) {
                ++resync_count_;
                return;
            }
            // Bits [3:0]: roda com sinal em complemento de 2 (4 bits: -8..+7)
            const uint8_t z_raw = static_cast<uint8_t>(pkt_[3] & 0x0Fu);
            const int32_t z = (z_raw & 0x08u) ? (static_cast<int32_t>(z_raw) - 16) : static_cast<int32_t>(z_raw);
            wheel = static_cast<int8_t>(-z);
            // Bit 4 = botao 4 (Voltar), Bit 5 = botao 5 (Avancar)
            if (pkt_[3] & 0x10u) buttons |= 0x08u;
            if (pkt_[3] & 0x20u) buttons |= 0x10u;
        }

        const int32_t dx = static_cast<int32_t>(pkt_[1]) - ((flags & 0x10u) ? 256 : 0);
        const int32_t dy = static_cast<int32_t>(pkt_[2]) - ((flags & 0x20u) ? 256 : 0);

        InputEvent e{};
        e.type    = InputEvent::Type::MOUSE;
        e.buttons = buttons;
        e.wheel   = wheel;
        e.dx      = dx;
        e.dy      = -dy; // PS/2: Y positivo para cima
        out.push(e);
        ++packets_decoded_;
    }

    Ps2MouseMode mode_ = Ps2MouseMode::STANDARD_3B;
    uint8_t      cycle_ = 0;
    uint8_t      pkt_[4]{};
    uint8_t      last_byte_ = 0;
    bool         bat_pending_ = false;
    bool         needs_reconfig_ = false;
    bool         has_pkt_time_ = false;
    uint32_t     pkt_start_ms_ = 0;
    uint32_t     auto_reset_count_ = 0;
    uint32_t     resync_count_ = 0;
    uint32_t     overflow_count_ = 0;
    uint32_t     packets_decoded_ = 0;
    ReconfigFn   reconfig_fn_ = nullptr;
    void*        reconfig_ctx_ = nullptr;
};
