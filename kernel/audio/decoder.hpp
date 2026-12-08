#pragma once
#include "../heap.hpp"
#include "../kmath.hpp"

// GiraAudio — infraestrutura comum dos decodificadores (100% C++20 do zero).
// Sem virtuais puros nem destrutor virtual: nenhum suporte de runtime C++ e
// necessario no binario UEFI. Objetos vivem no KHeap (placement new).
// A guarda evita redefinicao com kernel/gif.hpp, que precisa do mesmo
// operador em TUs que nao incluem este header (e nunca <new>: freestanding).
#ifndef GIRA_PLACEMENT_NEW_DEFINED
#define GIRA_PLACEMENT_NEW_DEFINED
inline void* operator new(size_t, void* p) noexcept { return p; }
#endif

namespace audio {

struct Meta {
    char title[96] = {0};
    char artist[96] = {0};
    char album[96] = {0};
};

// Leitor de bits MSB-primeiro (FLAC, MP3).
struct BitReader {
    const uint8_t* d = nullptr;
    size_t len = 0;
    size_t pos = 0; // em bits
    void init(const uint8_t* data, size_t n, size_t byte_pos = 0) { d = data; len = n; pos = byte_pos * 8; }
    bool eof() const { return pos >= len * 8; }
    uint32_t bit() {
        if (pos >= len * 8) { ++pos; return 0; }
        uint32_t b = (d[pos >> 3] >> (7 - (pos & 7))) & 1;
        ++pos;
        return b;
    }
    uint32_t bits(int n) {
        uint32_t v = 0;
        if (n <= 0) return 0;
        // caminho rapido alinhado
        while (n > 0 && (pos & 7) == 0 && n >= 8 && (pos >> 3) < len) { v = (v << 8) | d[pos >> 3]; pos += 8; n -= 8; }
        while (n-- > 0) v = (v << 1) | bit();
        return v;
    }
    int32_t sbits(int n) {
        if (n == 0) return 0;
        uint32_t v = bits(n);
        if (n < 32 && (v & (1u << (n - 1)))) v |= ~((1u << n) - 1);
        return static_cast<int32_t>(v);
    }
    uint32_t unary() { uint32_t n = 0; while (!bit()) { if (++n > 100000 || eof()) break; } return n; }
    void align() { pos = (pos + 7) & ~static_cast<size_t>(7); }
    size_t byte_pos() const { return (pos + 7) >> 3; }
};

class Decoder {
public:
    // Contrato: open() prepara; decode() entrega quadros PCM int16 intercalados
    // (channels() canais) e retorna 0 no fim; rewind() volta ao inicio.
    virtual bool open(const uint8_t*, size_t) { return false; }
    virtual int decode(int16_t* out, int max_frames) {
        int done = 0;
        while (done < max_frames) {
            if (pend_pos_ >= pend_frames_) {
                pend_pos_ = pend_frames_ = 0;
                if (!next_block()) break;
                if (pend_frames_ == 0) continue;
            }
            int take = kstd::min_i32(max_frames - done, pend_frames_ - pend_pos_);
            memcpy(out + static_cast<size_t>(done) * out_ch_, pend_.data + static_cast<size_t>(pend_pos_) * out_ch_, static_cast<size_t>(take) * out_ch_ * 2);
            done += take;
            pend_pos_ += take;
        }
        decoded_frames_ += static_cast<uint64_t>(done);
        return done;
    }
    virtual bool rewind() { return false; }
    virtual void release() { pend_.release(); }
    virtual const char* codec_name() const { return "?"; }

    uint32_t rate() const { return rate_; }
    uint32_t channels() const { return out_ch_; }
    uint32_t source_channels() const { return src_ch_; }
    uint32_t bits() const { return bits_; }
    uint64_t total_frames() const { return total_; }
    uint64_t position() const { return decoded_frames_; }
    uint32_t bitrate_kbps() const { return kbps_; }
    const Meta& meta() const { return meta_; }
    const char* error() const { return err_ ? err_ : "ok"; }

    // Busca: posicionamento direto quando o codec sabe (rewind_fast); senao, para tras volta
    // ao inicio e para frente continua de onde esta, descartando quadros ate o alvo (preciso).
    bool seek(uint64_t frame) {
        if (!rewind_fast(frame) && frame < decoded_frames_) {
            if (!rewind()) return false;
            reset_pending();
        }
        int16_t tmp[2048];
        while (decoded_frames_ < frame) {
            int want = static_cast<int>(kstd::min_u64(1024, frame - decoded_frames_));
            if (decode(tmp, want) <= 0) break;
        }
        return true;
    }

protected:
    virtual bool next_block() { return false; }
    virtual bool rewind_fast(uint64_t) { return false; }
    void reset_pending() { pend_pos_ = pend_frames_ = 0; decoded_frames_ = 0; }
    bool fail(const char* e) { if (!err_) err_ = e; return false; }

    // Entrega um bloco de amostras (canais planares em float [-1,1) ou int32 com escala).
    bool push_planar_int(int32_t* const* chans, int frames, int src_bits) {
        if (!pend_.reserve(static_cast<size_t>(frames) * out_ch_)) return fail("sem memoria");
        int16_t* o = pend_.data;
        int sh = src_bits - 16;
        for (int i = 0; i < frames; ++i) {
            for (uint32_t c = 0; c < out_ch_; ++c) {
                int32_t v = chans[c][i];
                if (src_ch_ > 2 && c < 2) { // downmix simples para estereo
                    int64_t acc = 0;
                    for (uint32_t k = c; k < src_ch_; k += 2) acc += chans[k][i];
                    v = static_cast<int32_t>(acc / static_cast<int64_t>((src_ch_ + 1 - c) / 2));
                }
                int32_t s = sh > 0 ? (v >> sh) : (v << -sh);
                *o++ = kmath::clip16(s);
            }
        }
        pend_frames_ = frames;
        pend_pos_ = 0;
        pend_.size = static_cast<size_t>(frames) * out_ch_;
        return true;
    }
    static int16_t safe_float_to_i16(double f) {
        // NaN (f != f) ou +/-Inf (f - f != 0) viram silencio seguro (sem UB de float-cast-overflow).
        if (!(f == f) || (f - f) != 0.0) return 0;
        if (f >= 1.0) return 32767;
        if (f <= -1.0) return -32768;
        double s = f * 32768.0;
        return kmath::clip16(static_cast<int32_t>(s >= 0.0 ? s + 0.5 : s - 0.5));
    }
    bool push_planar_float(float* const* chans, int frames) {
        if (!pend_.reserve(static_cast<size_t>(frames) * out_ch_)) return fail("sem memoria");
        int16_t* o = pend_.data;
        for (int i = 0; i < frames; ++i)
            for (uint32_t c = 0; c < out_ch_; ++c) *o++ = safe_float_to_i16(static_cast<double>(chans[c][i]));
        pend_frames_ = frames;
        pend_pos_ = 0;
        pend_.size = static_cast<size_t>(frames) * out_ch_;
        return true;
    }

    uint32_t rate_ = 0, src_ch_ = 0, out_ch_ = 0, bits_ = 16, kbps_ = 0;
    uint64_t total_ = 0;
    uint64_t decoded_frames_ = 0;
    Meta meta_{};
    const char* err_ = nullptr;
    kvec<int16_t> pend_{};
    int pend_frames_ = 0, pend_pos_ = 0;
};

inline void copy_tag(char* dst, size_t cap, const uint8_t* src, size_t n) {
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; ++i) {
        uint8_t c = src[i];
        if (c == 0) break;
        dst[k++] = static_cast<char>(c);
    }
    dst[k] = 0;
}

// Quadros de texto ID3v2 (TIT2/TPE1/TALB) — MP3 e AAC (ADTS) com etiqueta.
inline void id3_text(char* dst, size_t cap, const uint8_t* s, size_t n) {
    if (n < 1 || cap < 5) return;
    uint8_t enc = s[0];
    size_t k = 0;
    if (enc == 0 || enc == 3) { // ISO-8859-1 (convertido) / UTF-8
        for (size_t i = 1; i < n && s[i] && k + 4 < cap; ++i) {
            if (enc == 0 && s[i] >= 0x80) k += static_cast<size_t>(kstd::utf8_encode(s[i], dst + k));
            else dst[k++] = static_cast<char>(s[i]);
        }
    } else { // UTF-16 com/sem BOM
        size_t i = 1;
        bool be = enc == 2;
        if (i + 2 <= n && s[i] == 0xFE && s[i + 1] == 0xFF) { be = true; i += 2; }
        else if (i + 2 <= n && s[i] == 0xFF && s[i + 1] == 0xFE) { be = false; i += 2; }
        for (; i + 1 < n && k + 4 < cap; i += 2) {
            uint32_t cp = be ? (s[i] << 8) | s[i + 1] : s[i] | (s[i + 1] << 8);
            if (!cp) break;
            k += static_cast<size_t>(kstd::utf8_encode(cp, dst + k));
        }
    }
    dst[k] = 0;
}
inline void id3v2_parse(Meta& m, const uint8_t* d, size_t n, uint8_t ver) {
    for (size_t p = 10; p + 10 <= n;) {
        const uint8_t* fr = d + p;
        if (fr[0] == 0) break;
        uint32_t sz = ver >= 4 ? (static_cast<uint32_t>(fr[4] & 0x7F) << 21) | ((fr[5] & 0x7F) << 14) | ((fr[6] & 0x7F) << 7) | (fr[7] & 0x7F)
                               : (static_cast<uint32_t>(fr[4]) << 24) | (static_cast<uint32_t>(fr[5]) << 16) | (static_cast<uint32_t>(fr[6]) << 8) | fr[7];
        if (sz == 0 || sz > n - p - 10) break;
        char* dst = nullptr;
        if (!memcmp(fr, "TIT2", 4)) dst = m.title;
        else if (!memcmp(fr, "TPE1", 4)) dst = m.artist;
        else if (!memcmp(fr, "TALB", 4)) dst = m.album;
        if (dst) id3_text(dst, 96, fr + 10, sz);
        p += 10 + sz;
    }
}

// "TITLE=..." de comentarios Vorbis (FLAC e Ogg Vorbis).
inline void vorbis_comment(Meta& m, const uint8_t* s, size_t n) {
    auto match = [&](const char* key) {
        size_t k = kstd::strlen(key);
        if (n <= k) return false;
        for (size_t i = 0; i < k; ++i) if (kstd::to_lower(static_cast<char>(s[i])) != kstd::to_lower(key[i])) return false;
        return s[k] == '=';
    };
    if (match("title")) copy_tag(m.title, sizeof(m.title), s + 6, n - 6);
    else if (match("artist")) copy_tag(m.artist, sizeof(m.artist), s + 7, n - 7);
    else if (match("album")) copy_tag(m.album, sizeof(m.album), s + 6, n - 6);
}

// ------------------------------------------------------------------ WAV / PCM
class WavDecoder : public Decoder {
public:
    bool open(const uint8_t* d, size_t n) override {
        d_ = d; n_ = n;
        data_ = 0; data_len_ = 0; fmt_ = 0; block_ = 0; frame_ = 0;
        rate_ = 0; src_ch_ = 0; out_ch_ = 0; bits_ = 0; kbps_ = 0; total_ = 0;
        err_ = nullptr; meta_ = Meta{}; reset_pending();
        if (!d || n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) return fail("nao e RIFF/WAVE");
        bool have_fmt = false;
        for (size_t p = 12; p + 8 <= n;) {
            uint32_t sz = rd32(d + p + 4);
            const uint8_t* c = d + p + 8;
            size_t avail = n - (p + 8);
            if (!memcmp(d + p, "fmt ", 4) && sz >= 16 && avail >= 16) {
                fmt_ = rd16(c);
                src_ch_ = rd16(c + 2);
                rate_ = rd32(c + 4);
                block_ = rd16(c + 12);
                bits_ = rd16(c + 14);
                if (fmt_ == 0xFFFE && sz >= 26 && avail >= 26) fmt_ = rd16(c + 24); // WAVE_FORMAT_EXTENSIBLE
                have_fmt = true;
            } else if (!memcmp(d + p, "data", 4)) {
                data_ = p + 8;
                data_len_ = kstd::min_u64(sz, avail);
            } else if (!memcmp(d + p, "LIST", 4) && sz >= 4 && avail >= sz && !memcmp(c, "INFO", 4)) {
                for (size_t q = 4; q + 8 <= sz;) {
                    uint32_t isz = rd32(c + q + 4);
                    if (isz > sz - q - 8) break;
                    if (!memcmp(c + q, "INAM", 4)) copy_tag(meta_.title, sizeof(meta_.title), c + q + 8, isz);
                    if (!memcmp(c + q, "IART", 4)) copy_tag(meta_.artist, sizeof(meta_.artist), c + q + 8, isz);
                    if (!memcmp(c + q, "IPRD", 4)) copy_tag(meta_.album, sizeof(meta_.album), c + q + 8, isz);
                    size_t istep = 8 + static_cast<size_t>(isz) + static_cast<size_t>(isz & 1);
                    if (istep > sz - q) break;
                    q += istep;
                }
            }
            // em 64 bits: com sz perto de 4 GiB a soma em 32 bits dava zero e o laco nao andava
            size_t step = 8 + static_cast<size_t>(sz) + static_cast<size_t>(sz & 1);
            if (step > n - p) break;
            p += step;
        }
        if (!have_fmt || !data_ || data_ > n_ || data_len_ > n_ - data_) return fail("faltam chunks fmt/data");
        bool pcm = fmt_ == 1 && (bits_ == 8 || bits_ == 16 || bits_ == 24 || bits_ == 32);
        bool flt = fmt_ == 3 && (bits_ == 32 || bits_ == 64);
        if (!pcm && !flt) return fail("codificacao WAV nao suportada (use PCM ou float)");
        if (src_ch_ == 0 || src_ch_ > 8 || rate_ == 0 || rate_ > 384000 || block_ == 0 || block_ != src_ch_ * (bits_ / 8))
            return fail("cabecalho fmt invalido");
        out_ch_ = src_ch_ > 2 ? 2 : src_ch_;
        total_ = data_len_ / block_;
        kbps_ = static_cast<uint32_t>(static_cast<uint64_t>(rate_) * block_ * 8 / 1000);
        frame_ = 0;
        return true;
    }
    bool rewind() override { frame_ = 0; reset_pending(); return true; }
    const char* codec_name() const override { return fmt_ == 3 ? "WAV float" : "WAV PCM"; }

protected:
    bool rewind_fast(uint64_t f) override { frame_ = kstd::min_u64(f, total_); reset_pending(); decoded_frames_ = frame_; return true; }
    bool next_block() override {
        if (frame_ >= total_) return false;
        int frames = static_cast<int>(kstd::min_u64(1024, total_ - frame_));
        if (!pend_.reserve(static_cast<size_t>(frames) * out_ch_)) return fail("sem memoria");
        int16_t* o = pend_.data;
        uint32_t bps = bits_ / 8;
        for (int i = 0; i < frames; ++i) {
            uint64_t off = (frame_ + static_cast<uint64_t>(i)) * static_cast<uint64_t>(block_);
            if (off + block_ > data_len_) break;
            const uint8_t* fr = d_ + data_ + static_cast<size_t>(off);
            int32_t acc[2] = {0, 0};
            for (uint32_t c = 0; c < src_ch_; ++c) {
                const uint8_t* s = fr + static_cast<size_t>(c) * bps;
                int32_t v = 0;
                if (fmt_ == 3) {
                    if (bits_ == 32) {
                        float x; memcpy(&x, s, 4);
                        v = safe_float_to_i16(static_cast<double>(x));
                    } else if (bits_ == 64) {
                        double f; memcpy(&f, s, 8);
                        v = safe_float_to_i16(f);
                    } else {
                        v = 0; // bits invalidos -> silencio seguro
                    }
                } else if (bits_ == 8) v = (static_cast<int32_t>(s[0]) - 128) << 8;
                else if (bits_ == 16) v = static_cast<int16_t>(rd16(s));
                else if (bits_ == 24) v = static_cast<int32_t>((static_cast<uint32_t>(s[0]) << 8) | (static_cast<uint32_t>(s[1]) << 16) | (static_cast<uint32_t>(s[2]) << 24)) >> 16;
                else if (bits_ == 32) v = static_cast<int32_t>(rd32(s)) >> 16;
                else v = 0; // bits invalidos -> silencio seguro
                acc[out_ch_ == 2 ? (c & 1) : 0] += v;
            }
            uint32_t per = src_ch_ > 2 ? (src_ch_ + 1) / 2 : 1;
            for (uint32_t c = 0; c < out_ch_; ++c) *o++ = kmath::clip16(acc[c] / static_cast<int32_t>(per));
        }
        frame_ += static_cast<uint64_t>(frames);
        pend_frames_ = frames;
        pend_pos_ = 0;
        return true;
    }

private:
    static uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
    static uint32_t rd32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }
    const uint8_t* d_ = nullptr;
    size_t n_ = 0, data_ = 0, data_len_ = 0;
    uint32_t fmt_ = 0, block_ = 0;
    uint64_t frame_ = 0;
};

// ------------------------------------------------------------------ FLAC
class FlacDecoder : public Decoder {
public:
    bool open(const uint8_t* d, size_t n) override {
        d_ = d; n_ = n;
        if (n < 42 || memcmp(d, "fLaC", 4)) return fail("assinatura fLaC ausente");
        size_t p = 4;
        bool last = false, have_info = false;
        while (!last && p + 4 <= n) {
            last = d[p] & 0x80;
            uint8_t type = d[p] & 0x7F;
            uint32_t len = (static_cast<uint32_t>(d[p + 1]) << 16) | (d[p + 2] << 8) | d[p + 3];
            const uint8_t* b = d + p + 4;
            if (p + 4 + len > n) return fail("metadado truncado");
            if (type == 0 && len >= 34) {
                BitReader br;
                br.init(b, len);
                min_block_ = br.bits(16);
                max_block_ = br.bits(16);
                br.bits(24); br.bits(24);
                rate_ = br.bits(20);
                src_ch_ = br.bits(3) + 1;
                bits_ = br.bits(5) + 1;
                total_ = (static_cast<uint64_t>(br.bits(4)) << 32) | br.bits(32);
                have_info = true;
            } else if (type == 4 && len >= 8) {
                uint32_t vlen = le32(b);
                size_t q = 4 + static_cast<size_t>(vlen);
                if (q + 4 <= len) {
                    uint32_t count = le32(b + q);
                    q += 4;
                    for (uint32_t i = 0; i < count && q + 4 <= len; ++i) {
                        uint32_t cl = le32(b + q);
                        q += 4;
                        if (q + cl > len) break;
                        vorbis_comment(meta_, b + q, cl);
                        q += cl;
                    }
                }
            }
            p += 4 + len;
        }
        if (!have_info || rate_ == 0 || max_block_ == 0 || max_block_ > 65535) return fail("STREAMINFO invalido");
        first_frame_ = pos_ = p;
        out_ch_ = src_ch_ > 2 ? 2 : src_ch_;
        for (uint32_t c = 0; c < 8; ++c) { chan_[c] = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * (max_block_ + 8))); if (!chan_[c]) return fail("sem memoria"); }
        if (total_ && rate_) kbps_ = static_cast<uint32_t>(((n - p) * 8ULL * rate_) / (total_ * 1000));
        return true;
    }
    bool rewind() override { pos_ = first_frame_; reset_pending(); return true; }
    void release() override { for (auto& c : chan_) { kfree(c); c = nullptr; } Decoder::release(); }
    const char* codec_name() const override { return "FLAC"; }
    uint32_t frames_ok() const { return frames_ok_; }

protected:
    bool next_block() override {
        // Procura o proximo sincronismo 0xFFF8/0xFFF9.
        while (pos_ + 2 <= n_ && !(d_[pos_] == 0xFF && (d_[pos_ + 1] & 0xFE) == 0xF8)) ++pos_;
        if (pos_ + 16 > n_) return false;
        size_t start = pos_;
        BitReader br;
        br.init(d_, n_, pos_);
        br.bits(15); br.bit();
        uint32_t bs_code = br.bits(4), sr_code = br.bits(4), ch_code = br.bits(4), ss_code = br.bits(3);
        br.bit();
        // numero do quadro/amostra codificado em "UTF-8"
        uint32_t x = br.bits(8);
        int extra = 0;
        if (x & 0x80) { while (x & (0x40 >> extra)) ++extra; ++extra; if (extra > 6) { ++pos_; return true; } }
        for (int i = 1; i < extra; ++i) br.bits(8);
        uint32_t bs;
        if (bs_code == 1) bs = 192;
        else if (bs_code >= 2 && bs_code <= 5) bs = 576u << (bs_code - 2);
        else if (bs_code == 6) bs = br.bits(8) + 1;
        else if (bs_code == 7) bs = br.bits(16) + 1;
        else if (bs_code >= 8) bs = 256u << (bs_code - 8);
        else { ++pos_; return true; }
        if (sr_code == 12) br.bits(8); else if (sr_code == 13 || sr_code == 14) br.bits(16);
        uint8_t crc8 = static_cast<uint8_t>(br.bits(8));
        size_t hdr_end = br.pos / 8;
        if (crc8 != crc8_calc(d_ + start, hdr_end - 1 - start) || bs > max_block_ + 0u || ch_code > 10) { pos_ = start + 1; return true; }
        uint32_t bps = bits_;
        if (ss_code == 1) bps = 8; else if (ss_code == 2) bps = 12; else if (ss_code == 4) bps = 16; else if (ss_code == 5) bps = 20; else if (ss_code == 6) bps = 24; else if (ss_code == 7) bps = 32;
        uint32_t nch = ch_code < 8 ? ch_code + 1 : 2;
        for (uint32_t c = 0; c < nch; ++c) {
            uint32_t sb = bps;
            if ((ch_code == 8 && c == 1) || (ch_code == 9 && c == 0) || (ch_code == 10 && c == 1)) ++sb;
            if (!subframe(br, chan_[c], bs, sb)) { pos_ = start + 1; return true; }
        }
        // descorrelacao
        // (aritmetica sem sinal/64 bits: um quadro corrompido nao estoura inteiro com sinal)
        int32_t* a = chan_[0];
        int32_t* b = chan_[1];
        if (ch_code == 8) for (uint32_t i = 0; i < bs; ++i) b[i] = static_cast<int32_t>(static_cast<uint32_t>(a[i]) - static_cast<uint32_t>(b[i]));
        else if (ch_code == 9) for (uint32_t i = 0; i < bs; ++i) a[i] = static_cast<int32_t>(static_cast<uint32_t>(a[i]) + static_cast<uint32_t>(b[i]));
        else if (ch_code == 10) for (uint32_t i = 0; i < bs; ++i) {
            int64_t mid = (static_cast<int64_t>(a[i]) * 2) | (b[i] & 1), side = b[i];
            a[i] = static_cast<int32_t>((mid + side) >> 1);
            b[i] = static_cast<int32_t>((mid - side) >> 1);
        }
        br.align();
        uint16_t crc16 = static_cast<uint16_t>(br.bits(16));
        size_t end = br.pos / 8;
        if (end > n_ || crc16 != crc16_calc(d_ + start, end - 2 - start)) { pos_ = start + 1; return true; }
        pos_ = end;
        ++frames_ok_;
        return push_planar_int(chan_, static_cast<int>(bs), static_cast<int>(bps));
    }

private:
    static uint32_t le32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16)) | (static_cast<uint32_t>(p[3]) << 24); }
    static uint8_t crc8_calc(const uint8_t* p, size_t n) {
        uint8_t c = 0;
        for (size_t i = 0; i < n; ++i) { c ^= p[i]; for (int k = 0; k < 8; ++k) c = static_cast<uint8_t>((c & 0x80) ? (c << 1) ^ 0x07 : c << 1); }
        return c;
    }
    static uint16_t crc16_calc(const uint8_t* p, size_t n) {
        uint16_t c = 0;
        for (size_t i = 0; i < n; ++i) { c = static_cast<uint16_t>(c ^ (p[i] << 8)); for (int k = 0; k < 8; ++k) c = static_cast<uint16_t>((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1); }
        return c;
    }

    bool residual(BitReader& br, int32_t* out, uint32_t bs, uint32_t order) {
        uint32_t method = br.bits(2);
        if (method > 1) return false;
        uint32_t pbits = method == 0 ? 4 : 5, esc = method == 0 ? 15 : 31;
        uint32_t porder = br.bits(4);
        uint32_t parts = 1u << porder;
        if ((bs >> porder) < order) return false;
        uint32_t idx = order;
        for (uint32_t p = 0; p < parts; ++p) {
            uint32_t k = br.bits(static_cast<int>(pbits));
            uint32_t count = (bs >> porder) - (p == 0 ? order : 0);
            if (k == esc) {
                uint32_t nb = br.bits(5);
                for (uint32_t i = 0; i < count; ++i) out[idx++] = br.sbits(static_cast<int>(nb));
            } else {
                for (uint32_t i = 0; i < count; ++i) {
                    uint32_t q = br.unary();
                    uint32_t v = (q << k) | br.bits(static_cast<int>(k));
                    out[idx++] = static_cast<int32_t>(v >> 1) ^ -static_cast<int32_t>(v & 1);
                }
            }
            if (br.eof()) return false;
        }
        return true;
    }

    bool subframe(BitReader& br, int32_t* out, uint32_t bs, uint32_t bps) {
        if (br.bit()) return false;
        uint32_t type = br.bits(6);
        uint32_t wasted = 0;
        if (br.bit()) wasted = br.unary() + 1;
        if (wasted >= bps || wasted > 31) return false;              // fluxo invalido
        bps -= wasted;
        if (type == 0) {
            int32_t v = br.sbits(static_cast<int>(bps));
            for (uint32_t i = 0; i < bs; ++i) out[i] = v;
        } else if (type == 1) {
            for (uint32_t i = 0; i < bs; ++i) out[i] = br.sbits(static_cast<int>(bps));
        } else if (type >= 8 && type <= 12) {
            uint32_t order = type - 8;
            for (uint32_t i = 0; i < order; ++i) out[i] = br.sbits(static_cast<int>(bps));
            if (!residual(br, out, bs, order)) return false;
            for (uint32_t i = order; i < bs; ++i) {
                int64_t p = 0;
                switch (order) {
                    case 1: p = out[i - 1]; break;
                    case 2: p = 2LL * out[i - 1] - out[i - 2]; break;
                    case 3: p = 3LL * out[i - 1] - 3LL * out[i - 2] + out[i - 3]; break;
                    case 4: p = 4LL * out[i - 1] - 6LL * out[i - 2] + 4LL * out[i - 3] - out[i - 4]; break;
                    default: break;
                }
                out[i] = static_cast<int32_t>(p + out[i]);
            }
        } else if (type >= 32) {
            uint32_t order = type - 31;
            for (uint32_t i = 0; i < order; ++i) out[i] = br.sbits(static_cast<int>(bps));
            uint32_t prec = br.bits(4) + 1;
            if (prec == 16) return false;
            int32_t shift = br.sbits(5);
            if (shift < 0) return false;
            int32_t coef[32];
            for (uint32_t i = 0; i < order; ++i) coef[i] = br.sbits(static_cast<int>(prec));
            if (!residual(br, out, bs, order)) return false;
            for (uint32_t i = order; i < bs; ++i) {
                int64_t sum = 0;
                for (uint32_t j = 0; j < order; ++j) sum += static_cast<int64_t>(coef[j]) * out[i - 1 - j];
                out[i] = static_cast<int32_t>(static_cast<int64_t>(out[i]) + (sum >> shift));
            }
        } else {
            return false;
        }
        if (wasted) for (uint32_t i = 0; i < bs; ++i) out[i] = static_cast<int32_t>(static_cast<uint32_t>(out[i]) << wasted);
        return true;
    }

    const uint8_t* d_ = nullptr;
    size_t n_ = 0, pos_ = 0, first_frame_ = 0;
    uint32_t min_block_ = 0, max_block_ = 0, frames_ok_ = 0;
    int32_t* chan_[8] = {};
};
} // namespace audio

