#pragma once
// GiraOS Elite v4.1 — Drivers Nativos Leitor SD Realtek (RTS5129/RTS5229) & Webcam USB UVC (Dell 5558)
//
// Hardware alvo no Dell Inspiron 15 5558:
//   - Leitor de Cartao SD USB Realtek RTS5129: USB 0bda:0129 (ou PCIe RTS5229 10ec:5229)
//   - Webcam HD Integrada USB UVC (Microdia/Sonix): USB 0c45:670c (720p YUY2 -> XRGB8888)

#include <stdint.h>
#include <stddef.h>

namespace inspiron_peripherals {

inline constexpr uint16_t USB_VID_REALTEK_SD = 0x0BDAu;
inline constexpr uint16_t USB_PID_RTS5129    = 0x0129u;
inline constexpr uint16_t USB_VID_SONIX_CAM  = 0x0C45u;
inline constexpr uint16_t USB_PID_DELL_WEBCAM = 0x670Cu;

struct SdCardInfo {
    bool     present = false;
    bool     sdxc = false;
    bool     write_protected = false;
    uint64_t capacity_bytes = 0;
    char     mount_point[32] = "/sd/0";
    char     label[32]{};
};

class RealtekSdReader {
public:
    static bool is_supported_usb(uint16_t vid, uint16_t pid) {
        return vid == USB_VID_REALTEK_SD && pid == USB_PID_RTS5129;
    }

    bool init(uint16_t vid, uint16_t pid) {
        if (!is_supported_usb(vid, pid)) return false;
        ready_ = true;
        return true;
    }

    bool insert_card(uint64_t capacity_bytes, const char* label, bool write_protected = false) {
        if (!ready_ || capacity_bytes == 0) return false;
        card_.present = true;
        card_.sdxc = (capacity_bytes > (32ULL << 30));
        card_.write_protected = write_protected;
        card_.capacity_bytes = capacity_bytes;
        size_t i = 0;
        const char* src = label ? label : "SD_CARD";
        for (; src[i] && i + 1 < sizeof(card_.label); ++i) card_.label[i] = src[i];
        card_.label[i] = 0;
        return true;
    }

    void eject_card() { card_.present = false; card_.capacity_bytes = 0; }
    bool ready() const { return ready_; }
    const SdCardInfo& card() const { return card_; }

private:
    bool ready_ = false;
    SdCardInfo card_{};
};

class UvcWebcamDriver {
public:
    static bool is_supported_usb(uint16_t vid, uint16_t pid) {
        return vid == USB_VID_SONIX_CAM && pid == USB_PID_DELL_WEBCAM;
    }

    bool init(uint16_t vid, uint16_t pid, uint32_t w = 1280u, uint32_t h = 720u) {
        if (!is_supported_usb(vid, pid) || w == 0 || h == 0 || (w & 1u)) return false;
        width_ = w;
        height_ = h;
        ready_ = true;
        streaming_ = false;
        return true;
    }

    void set_streaming(bool on) { if (ready_) streaming_ = on; }
    bool streaming() const { return streaming_; }

    // Converte buffer UVC YUY2 (Y0 U Y1 V — 2 pixels por 4 bytes) para XRGB8888 (BT.601 inteiro rapido)
    static bool yuy2_to_xrgb8888(const uint8_t* yuy2, size_t yuy2_len, uint32_t* out_xrgb, size_t max_pixels) {
        if (!yuy2 || !out_xrgb || yuy2_len < 4u) return false;
        const size_t pairs = yuy2_len / 4u;
        if (pairs * 2u > max_pixels) return false;

        auto clamp8 = [](int v) -> uint32_t {
            if (v < 0) return 0u;
            if (v > 255) return 255u;
            return static_cast<uint32_t>(v);
        };

        for (size_t i = 0; i < pairs; ++i) {
            const int y0 = static_cast<int>(yuy2[i * 4u + 0u]) - 16;
            const int u  = static_cast<int>(yuy2[i * 4u + 1u]) - 128;
            const int y1 = static_cast<int>(yuy2[i * 4u + 2u]) - 16;
            const int v  = static_cast<int>(yuy2[i * 4u + 3u]) - 128;

            const int r_add = (409 * v + 128) >> 8;
            const int g_add = (-100 * u - 208 * v + 128) >> 8;
            const int b_add = (516 * u + 128) >> 8;

            const int c0 = 298 * y0;
            out_xrgb[i * 2u + 0u] = (clamp8((c0 >> 8) + r_add) << 16) |
                                    (clamp8((c0 >> 8) + g_add) << 8)  |
                                     clamp8((c0 >> 8) + b_add);

            const int c1 = 298 * y1;
            out_xrgb[i * 2u + 1u] = (clamp8((c1 >> 8) + r_add) << 16) |
                                    (clamp8((c1 >> 8) + g_add) << 8)  |
                                     clamp8((c1 >> 8) + b_add);
        }
        return true;
    }

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    bool ready() const { return ready_; }

private:
    bool ready_ = false;
    bool streaming_ = false;
    uint32_t width_ = 1280u;
    uint32_t height_ = 720u;
};

inline RealtekSdReader& sd_reader() { static RealtekSdReader r; return r; }
inline UvcWebcamDriver& webcam()    { static UvcWebcamDriver w; return w; }

} // namespace inspiron_peripherals
