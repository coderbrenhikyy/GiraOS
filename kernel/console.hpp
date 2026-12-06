#pragma once
#include "../include/types.hpp"
#include "../arch/hal.hpp"
#include "heap.hpp"

// Console de texto com rolagem (anel de linhas), espelhado na serial.
enum class Tone : uint8_t { NORMAL = 0, ACCENT, OK, WARN, ERR, DIM };

class Console {
public:
    static constexpr int32_t MAX_LINES = 400;
    static constexpr int32_t LINE_BYTES = 192;

    void set_columns(int32_t cols) { cols_ = kstd::clamp_i32(cols, 20, 160); }
    int32_t columns() const { return cols_; }

    void clear() { count_ = 0; head_ = 0; cur_len_ = 0; cur_cps_ = 0; pending_ = false; ++version_; }

    // Captura bruta sem quebra de coluna nem truncamento de scrollback (redirecionamento > / >> e pipes |).
    void set_capture(kbuf* cap, bool echo_to_screen = false) {
        capture_ = cap;
        capture_echo_ = echo_to_screen;
    }
    kbuf* capture() const { return capture_; }

    void write(const char* s, Tone tone = Tone::NORMAL) {
        if (!s || !*s) return;
        if (capture_) {
            capture_->append(s);
            if (!capture_echo_) return;
        }
        if (mirror_serial_) hal::serial_write(s);
        const char* p = s;
        while (p && *p) {
            const char* start = p;
            uint32_t cp = kstd::utf8_next(p);
            if (cp == '\n') { newline(); continue; }
            if (cp == '\t') { for (int i = 0; i < 4; ++i) put_bytes(" ", 1, tone); continue; }
            put_bytes(start, static_cast<int32_t>(p - start), tone);
        }
        ++version_;
    }

    void line(const char* s, Tone tone = Tone::NORMAL) { write(s, tone); write("\n", tone); }

    int32_t line_count() const { return count_ + (pending_ ? 1 : 0); }

    // Linha i (0 = mais antiga). Inclui a linha em construcao ao final.
    const char* text_at(int32_t i, Tone& tone) const {
        if (i < count_) {
            const Line& l = lines_[(head_ + i) % MAX_LINES];
            tone = l.tone;
            return l.text;
        }
        tone = cur_tone_;
        return cur_;
    }

    uint32_t version() const { return version_; }
    void set_mirror_serial(bool on) { mirror_serial_ = on; }

private:
    struct Line { char text[LINE_BYTES]; Tone tone; };

    void put_bytes(const char* b, int32_t n, Tone tone) {
        if (cur_cps_ >= cols_ || cur_len_ + n >= LINE_BYTES) newline();
        if (cur_len_ == 0) cur_tone_ = tone;
        memcpy(cur_ + cur_len_, b, static_cast<size_t>(n));
        cur_len_ += n;
        cur_[cur_len_] = '\0';
        ++cur_cps_;
        pending_ = true;
    }

    void newline() {
        cur_[cur_len_] = '\0';
        int32_t slot;
        if (count_ < MAX_LINES) { slot = (head_ + count_) % MAX_LINES; ++count_; }
        else { slot = head_; head_ = (head_ + 1) % MAX_LINES; }
        memcpy(lines_[slot].text, cur_, static_cast<size_t>(cur_len_) + 1);
        lines_[slot].tone = cur_tone_;
        cur_len_ = 0;
        cur_cps_ = 0;
        cur_[0] = '\0';
        cur_tone_ = Tone::NORMAL;
        pending_ = false;
    }

    Line     lines_[MAX_LINES]{};
    int32_t  head_ = 0, count_ = 0;
    char     cur_[LINE_BYTES]{};
    int32_t  cur_len_ = 0, cur_cps_ = 0;
    Tone     cur_tone_ = Tone::NORMAL;
    bool     pending_ = false;
    int32_t  cols_ = 80;
    uint32_t version_ = 0;
    bool     mirror_serial_ = false;
    kbuf*    capture_ = nullptr;
    bool     capture_echo_ = false;
};

