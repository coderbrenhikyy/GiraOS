#pragma once
#include "decoder.hpp"
#include "aac.hpp"
#include "mp3.hpp"
#include "../media/mp4.hpp"

// GiraAudio — audio em contêiner MP4 (.m4a, .m4b, .mp4/.mov so de audio).
// A faixa de audio vira um fluxo elementar entregue ao decodificador certo:
// AAC-LC -> quadros ADTS, MP3 concatenado, FLAC com cabecalho (dfLa), PCM -> WAV.
// A lista de edicao e respeitada (atraso do codificador no inicio e duracao exata no
// fim: sem estalos nem silencio extra, igual ao ffmpeg) e os metadados iTunes
// (titulo, artista, album) sao lidos de moov/udta/meta/ilst.
namespace audio {

// Monta o fluxo elementar; retorna nulo em sucesso ou o motivo da recusa.
inline const char* mp4_audio_es(const mp4::Demuxer& dm, const mp4::Track& t, kbuf& es) {
    es.clear();
    if (t.codec == mp4::Codec::AAC) {
        aacd::Asc a = aacd::asc_for(t.cfg, t.cfg_len, t.rate, t.channels);
        if (a.err) return a.err;
        for (uint32_t i = 0; i < t.n; ++i) {
            uint32_t len;
            const uint8_t* s = dm.sample(t, i, len);
            if (!s || !len) continue;
            if (len + 7 > 8191) return "quadro AAC grande demais";
            if (!aacd::adts_wrap(es, a, s, len)) return "memoria insuficiente";
        }
        return nullptr;
    }
    if (t.codec == mp4::Codec::FLAC) {
        if (!es.append("fLaC", 4) || !es.append(t.cfg, t.cfg_len)) return "memoria insuficiente";
    } else if (t.codec == mp4::Codec::PCM) {
        // cabecalho WAV (PCM inteiro ou float, little-endian) + amostras convertidas
        uint32_t bps = t.bits / 8u, ch = t.channels, block = bps * ch;
        uint64_t bytes = 0;
        for (uint32_t i = 0; i < t.n; ++i) bytes += t.size[i];
        bytes -= bytes % (block ? block : 1);
        if (!block || bytes > 0xFFFFFF00u) return "PCM invalido ou grande demais";
        uint8_t h[44];
        auto le32 = [&](int o, uint32_t v) { h[o] = static_cast<uint8_t>(v); h[o + 1] = static_cast<uint8_t>(v >> 8); h[o + 2] = static_cast<uint8_t>(v >> 16); h[o + 3] = static_cast<uint8_t>(v >> 24); };
        memcpy(h, "RIFF", 4); le32(4, static_cast<uint32_t>(36 + bytes)); memcpy(h + 8, "WAVEfmt ", 8); le32(16, 16);
        h[20] = t.is_float ? 3 : 1; h[21] = 0; h[22] = static_cast<uint8_t>(ch); h[23] = 0;
        le32(24, t.rate); le32(28, t.rate * block); h[32] = static_cast<uint8_t>(block); h[33] = 0; h[34] = static_cast<uint8_t>(t.bits); h[35] = 0;
        memcpy(h + 36, "data", 4); le32(40, static_cast<uint32_t>(bytes));
        if (!es.append(h, 44)) return "memoria insuficiente";
        uint64_t left = bytes;
        for (uint32_t i = 0; i < t.n && left; ++i) {
            uint32_t len;
            const uint8_t* s = dm.sample(t, i, len);
            if (!s) continue;
            if (len > left) len = static_cast<uint32_t>(left);
            size_t at = es.size;
            if (!es.append(s, len)) return "memoria insuficiente";
            if (t.big_endian && bps > 1)
                for (size_t q = at; q + bps <= es.size; q += bps)
                    for (uint32_t a = 0, b = bps - 1; a < b; ++a, --b) { char x = es.data[q + a]; es.data[q + a] = es.data[q + b]; es.data[q + b] = x; }
            left -= len;
        }
        return nullptr;
    } else if (t.codec != mp4::Codec::MP3) return "codec de audio nao suportado";
    for (uint32_t i = 0; i < t.n; ++i) {
        uint32_t len;
        const uint8_t* s = dm.sample(t, i, len);
        if (s && !es.append(s, len)) return "memoria insuficiente";
    }
    return nullptr;
}

// Metadados iTunes: moov/udta/meta/ilst/{©nam,©ART,©alb}/data.
inline void mp4_itunes_meta(const uint8_t* d, size_t n, Meta& m) {
    auto find = [&](size_t s, size_t e, uint32_t type, size_t& bs, size_t& be) {
        size_t p = s;
        while (p + 8 <= e) {
            uint64_t sz = mp4::be32(d + p);
            size_t h = 8;
            if (sz == 1) { if (p + 16 > e) return false; sz = mp4::be64(d + p + 8); h = 16; }
            else if (sz == 0) sz = e - p;
            if (sz < h || sz > e - p) return false;
            if (mp4::be32(d + p + 4) == type) { bs = p + h; be = p + static_cast<size_t>(sz); return true; }
            p += static_cast<size_t>(sz);
        }
        return false;
    };
    size_t ms, me, us, ue, ts, te, ls, le;
    if (!find(0, n, mp4::fcc("moov"), ms, me) || !find(ms, me, mp4::fcc("udta"), us, ue) || !find(us, ue, mp4::fcc("meta"), ts, te)) return;
    if (te - ts >= 8 && mp4::be32(d + ts + 4) != mp4::fcc("hdlr")) ts += 4;      // ISO: caixa completa (versao/flags)
    if (!find(ts, te, mp4::fcc("ilst"), ls, le)) return;
    struct Key { uint32_t type; char* dst; };
    const Key keys[3] = {{0xA96E616Du, m.title}, {0xA9415254u, m.artist}, {0xA9616C62u, m.album}};
    for (const Key& k : keys) {
        size_t is, ie, ds, de;
        if (!find(ls, le, k.type, is, ie) || !find(is, ie, mp4::fcc("data"), ds, de) || de - ds < 8) continue;
        copy_tag(k.dst, 96, d + ds + 8, de - ds - 8);
    }
}

class M4aDecoder : public Decoder {
public:
    bool open(const uint8_t* d, size_t n) override {
        release_inner();
        mp4::Demuxer dm;
        if (!dm.open(d, n)) { const char* e = dm.error ? dm.error : "MP4 invalido"; dm.release(); return fail(e); }
        int ai = dm.audio();
        if (ai < 0) { dm.release(); return fail("MP4 sem faixa de audio"); }
        const mp4::Track& t = dm.tracks[ai];
        if (!t.supported()) { const char* e = t.note ? t.note : "audio nao suportado"; dm.release(); return fail(e); }
        const char* e = mp4_audio_es(dm, t, es_);
        if (e) { dm.release(); return fail(e); }
        codec_ = t.codec;
        uint64_t skip = t.media_start > 0 && t.timescale ? static_cast<uint64_t>(t.media_start) * t.rate / t.timescale : 0;
        uint64_t dur = t.edit_dur > 0 && t.timescale ? static_cast<uint64_t>(t.edit_dur) * t.rate / t.timescale : 0;
        dm.release();
        mp4_itunes_meta(d, n, meta_);
        size_t sz = codec_ == mp4::Codec::AAC ? sizeof(AacDecoder) : codec_ == mp4::Codec::MP3 ? sizeof(Mp3Decoder) : codec_ == mp4::Codec::FLAC ? sizeof(FlacDecoder) : sizeof(WavDecoder);
        mem_ = kmalloc(sz);
        if (!mem_) return fail("sem memoria");
        if (codec_ == mp4::Codec::AAC) inner_ = new (mem_) AacDecoder();
        else if (codec_ == mp4::Codec::MP3) inner_ = new (mem_) Mp3Decoder();
        else if (codec_ == mp4::Codec::FLAC) inner_ = new (mem_) FlacDecoder();
        else inner_ = new (mem_) WavDecoder();
        if (!inner_->open(reinterpret_cast<const uint8_t*>(es_.data), es_.size)) { const char* ie = inner_->error(); release_inner(); return fail(ie); }
        rate_ = inner_->rate();
        src_ch_ = inner_->source_channels();
        out_ch_ = inner_->channels();
        bits_ = inner_->bits();
        kbps_ = inner_->bitrate_kbps();
        if (!meta_.title[0]) meta_ = inner_->meta();
        skip_ = skip;                                       // atraso do codificador (MP3 em MP4 nao traz Xing/LAME)
        uint64_t avail = inner_->total_frames() > skip_ ? inner_->total_frames() - skip_ : 0;
        total_ = dur && (!avail || dur < avail) ? dur : avail;
        rewind();
        return true;
    }
    int decode(int16_t* out, int max_frames) override {
        if (!inner_) return 0;
        int16_t tmp[1024 * 2];
        while (pend_skip_ > 0) {
            int got = inner_->decode(tmp, static_cast<int>(kstd::min_u64(pend_skip_, 1024)));
            if (got <= 0) return 0;
            pend_skip_ -= static_cast<uint64_t>(got);
        }
        int lim = max_frames;
        if (total_ && decoded_frames_ + static_cast<uint64_t>(lim) > total_) lim = static_cast<int>(total_ - decoded_frames_);
        if (lim <= 0) return 0;
        int got = inner_->decode(out, lim);
        if (got <= 0) return 0;
        decoded_frames_ += static_cast<uint64_t>(got);
        return got;
    }
    bool rewind() override {
        if (!inner_ || !inner_->rewind()) return false;
        pend_skip_ = skip_;
        reset_pending();
        return true;
    }
    void release() override { release_inner(); es_.release(); Decoder::release(); }
    const char* codec_name() const override {
        switch (codec_) {
            case mp4::Codec::AAC: return "AAC-LC em MP4 (M4A)";
            case mp4::Codec::MP3: return "MP3 em MP4";
            case mp4::Codec::FLAC: return "FLAC em MP4";
            default: return "PCM em MP4/MOV";
        }
    }
    const Decoder* inner() const { return inner_; }

protected:
    bool rewind_fast(uint64_t f) override {
        if (!inner_ || (total_ && f > total_)) return false;
        if (!inner_->seek(f + skip_)) return false;
        pend_skip_ = 0;
        pend_pos_ = pend_frames_ = 0;
        decoded_frames_ = f;
        return true;
    }

private:
    void release_inner() {
        if (inner_) { inner_->release(); inner_ = nullptr; }
        if (mem_) { kfree(mem_); mem_ = nullptr; }
    }
    kbuf es_{};
    void* mem_ = nullptr;
    Decoder* inner_ = nullptr;
    mp4::Codec codec_ = mp4::Codec::NONE;
    uint64_t skip_ = 0, pend_skip_ = 0;
};

} // namespace audio

