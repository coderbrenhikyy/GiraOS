#pragma once
// MP4 / ISO BMFF (ISO/IEC 14496-12 e 14496-14) e QuickTime (.mov): leitor e gravador.
//
// Leitor: caixas ftyp/moov/trak/mdia/minf/stbl, tabelas de amostras (stts, ctts,
// stss, stsc, stsz/stz2, stco/co64) achatadas em vetores, lista de edicao (elst),
// descricoes avc1/avc3 (avcC), mp4a (esds: MP3 ou AAC-LC), fLaC (dfLa) e PCM
// (sowt, twos, lpcm, in24, in32, fl32, raw). Cada faixa diz qual codec tem e, se nao
// for suportado, por que (nota honesta). MP4 fragmentado (moof) e recusado.
// Gravador: ftyp + moov + mdat ("faststart": o indice vem antes dos dados, o arquivo
// toca enquanto baixa), faixa de video avc1 e faixa de audio fLaC.
// Seguranca: todo tamanho e deslocamento e validado contra o arquivo antes do uso.
#include "../heap.hpp"
#include "../audio/aac.hpp"

namespace mp4 {

enum class Codec : uint8_t { NONE, H264, MP3, AAC, FLAC, PCM, OTHER };

inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
inline uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) | (static_cast<uint32_t>(p[2]) << 8) | p[3]; }
inline uint64_t be64(const uint8_t* p) { return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4); }
constexpr uint32_t fcc(const char* s) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

struct Track {
    uint32_t id = 0, timescale = 0;
    uint64_t duration = 0;              // mdhd, em unidades de timescale
    uint32_t handler = 0;               // 'vide' ou 'soun'
    uint32_t format = 0;                // fourcc da descricao (avc1, mp4a, fLaC, sowt...)
    Codec    codec = Codec::NONE;
    const char* note = nullptr;         // por que a faixa nao pode ser lida (nulo = suportada)
    uint16_t width = 0, height = 0;
    const uint8_t* cfg = nullptr;       // avcC | corpo do dfLa | AudioSpecificConfig
    uint32_t cfg_len = 0;
    uint16_t channels = 0, bits = 16;
    uint32_t rate = 0;
    bool     big_endian = false, is_float = false;
    uint8_t  oti = 0;                   // objectTypeIndication (esds)
    // amostras (para PCM: uma "amostra" por bloco/chunk, com size em bytes)
    uint32_t  n = 0;
    uint64_t* off = nullptr;
    uint32_t* size = nullptr;
    int64_t*  dts = nullptr;
    int32_t*  cto = nullptr;            // ctts (nulo se ausente)
    uint8_t*  sync = nullptr;           // nulo = todas sao quadros-chave
    uint64_t  pcm_frames = 0;           // PCM: total de quadros de audio
    int64_t   media_start = 0;          // elst: primeira amostra apresentada (timescale da faixa)
    int64_t   delay = 0;                // elst: edicao vazia inicial (timescale da faixa)
    int64_t   edit_dur = 0;             // elst: duracao apresentada (timescale da faixa; 0 = toda a midia)

    bool is_video() const { return handler == fcc("vide"); }
    bool is_audio() const { return handler == fcc("soun"); }
    bool supported() const { return note == nullptr && codec != Codec::NONE && codec != Codec::OTHER && n > 0; }
    int64_t pts(uint32_t i) const { if (!n || i >= n) return 0; return dts[i] + (cto ? cto[i] : 0); }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-08: indice sem limite
    bool keyframe(uint32_t i) const { if (!n || i >= n) return false; return !sync || sync[i]; }
    // quadros por segundo x 1000 (pela media dos deltas)
    uint32_t fps_milli() const {
        if (n < 2 || !timescale) return 0;
        int64_t span = dts[n - 1] - dts[0];
        if (span <= 0) return 0;
        // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-01: (n-1)*timescale*1000 estourava int64 com sinal
        // (n ate 8 Mi, timescale ate 2^32-1: ~3,6e19 > 9,2e18). Saturacao em
        // vez de overflow: fps absurdo vira UINT32_MAX, nunca UB.
        uint64_t num = static_cast<uint64_t>(n - 1) * timescale;  // <= ~3,6e16
        if (num > (~static_cast<uint64_t>(0)) / 1000) return 0xFFFFFFFFu;
        uint64_t v = num * 1000 / static_cast<uint64_t>(span);
        return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v);
    }
    double seconds() const { return timescale ? static_cast<double>(duration) / timescale : 0.0; }
    // amostra exibida no instante t (timescale): a ultima com pts <= t
    uint32_t sample_at(int64_t t) const {
        if (!n) return 0;
        uint32_t lo = 0, hi = n;
        if (!cto) {
            while (hi - lo > 1) { uint32_t m = (lo + hi) / 2; if (dts[m] <= t) lo = m; else hi = m; }
            return lo;
        }
        uint32_t best = 0;
        int64_t bt = -(static_cast<int64_t>(1) << 62);
        for (uint32_t i = 0; i < n; ++i) { int64_t p = pts(i); if (p <= t && p > bt) { bt = p; best = i; } }
        return best;
    }
    // quadro-chave anterior ou igual a amostra i (em ordem de decodificacao)
    uint32_t key_before(uint32_t i) const {
        if (!n) return 0;
        if (i >= n) i = n - 1;  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-08: indice sem limite
        if (!sync) return i;
        while (i > 0 && !sync[i]) --i;
        return i;
    }
    void release() {
        if (off) kfree(off);
        if (size) kfree(size);
        if (dts) kfree(dts);
        if (cto) kfree(cto);
        if (sync) kfree(sync);
        off = nullptr; size = nullptr; dts = nullptr; cto = nullptr; sync = nullptr; n = 0;
    }
};

class Demuxer {
public:
    static constexpr int MAX_TRACKS = 8;
    static constexpr uint32_t MAX_SAMPLES = 8u << 20;
    Track tracks[MAX_TRACKS];
    int   ntracks = 0;
    uint32_t movie_timescale = 1000;
    uint64_t movie_duration = 0;
    const char* error = nullptr;
    bool quicktime = false;

    // sem destrutor: pode morar em objetos globais (o kernel nao registra atexit); use release()
    void release() { for (int i = 0; i < ntracks; ++i) tracks[i].release(); ntracks = 0; }

    static bool sniff(const uint8_t* d, size_t n) {
        if (n < 12) return false;
        uint32_t t = be32(d + 4);
        return t == fcc("ftyp") || t == fcc("moov") || t == fcc("mdat") || t == fcc("wide") || t == fcc("free") || t == fcc("skip");
    }
    bool open(const uint8_t* d, size_t n) {
        release();
        d_ = d; n_ = n; error = nullptr; total_entries_ = 0;
        bool have_moov = false;
        size_t p = 0;
        while (p + 8 <= n) {
            uint64_t sz; uint32_t t; size_t h;
            if (!box(p, n, sz, t, h)) return fail("caixa invalida");
            if (t == fcc("ftyp") && sz >= 12) quicktime = be32(d + p + h) == fcc("qt  ");
            if (t == fcc("moov")) { if (!moov(p + h, p + sz)) return false; have_moov = true; }
            if (t == fcc("moof")) return fail("MP4 fragmentado (moof) ainda nao suportado");
            p += sz;
        }
        if (!have_moov) return fail("arquivo sem indice (moov)");
        if (ntracks == 0) return fail("nenhuma faixa de audio ou video");
        return true;
    }
    int video() const { for (int i = 0; i < ntracks; ++i) if (tracks[i].is_video()) return i; return -1; }
    int audio() const { for (int i = 0; i < ntracks; ++i) if (tracks[i].is_audio()) return i; return -1; }
    // dados de uma amostra (nulo se fora do arquivo)
    const uint8_t* sample(const Track& t, uint32_t i, uint32_t& len) const {
        if (i >= t.n) { len = 0; return nullptr; }
        len = t.size[i];
        if (t.off[i] > n_ || len > n_ - t.off[i]) { len = 0; return nullptr; }
        return d_ + t.off[i];
    }

private:
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    uint64_t total_entries_ = 0;   // entradas alocadas somadas em todas as faixas

    bool fail(const char* e) { error = e; return false; }
    bool box(size_t p, size_t end, uint64_t& sz, uint32_t& t, size_t& h) const {
        if (p + 8 > end) return false;
        sz = be32(d_ + p); t = be32(d_ + p + 4); h = 8;
        if (sz == 1) { if (p + 16 > end) return false; sz = be64(d_ + p + 8); h = 16; }
        else if (sz == 0) sz = end - p;
        return sz >= h && sz <= end - p;
    }
    // procura uma caixa filha do tipo t em [s, e)
    bool find(size_t s, size_t e, uint32_t t, size_t& bs, size_t& be) const {
        size_t p = s;
        while (p + 8 <= e) {
            uint64_t sz; uint32_t tt; size_t h;
            if (!box(p, e, sz, tt, h)) return false;
            if (tt == t) { bs = p + h; be = p + sz; return true; }
            p += sz;
        }
        return false;
    }
    bool moov(size_t s, size_t e) {
        size_t bs, be;
        if (find(s, e, fcc("mvhd"), bs, be) && be - bs >= 20) {
            bool v1 = d_[bs] == 1;
            if (v1 && be - bs >= 32) { movie_timescale = be32(d_ + bs + 20); movie_duration = be64(d_ + bs + 24); }
            else { movie_timescale = be32(d_ + bs + 12); movie_duration = be32(d_ + bs + 16); }
            if (!movie_timescale) movie_timescale = 1000;
        }
        size_t p = s;
        while (p + 8 <= e) {
            uint64_t sz; uint32_t t; size_t h;
            if (!box(p, e, sz, t, h)) return fail("caixa invalida em moov");
            if (t == fcc("trak") && ntracks < MAX_TRACKS) {
                Track& tr = tracks[ntracks];
                tr = Track{};
                if (!trak(tr, p + h, p + sz)) { tr.release(); if (error) return false; }
                else ++ntracks;
            }
            p += sz;
        }
        return true;
    }
    bool trak(Track& tr, size_t s, size_t e) {
        size_t bs, be, ms, me;
        if (find(s, e, fcc("tkhd"), bs, be) && be - bs >= 24) tr.id = be32(d_ + bs + (d_[bs] == 1 ? 20 : 12));
        if (!find(s, e, fcc("mdia"), ms, me)) return false;
        if (find(ms, me, fcc("mdhd"), bs, be) && be - bs >= 24) {
            bool v1 = d_[bs] == 1;
            if (v1 && be - bs >= 36) { tr.timescale = be32(d_ + bs + 20); tr.duration = be64(d_ + bs + 24); }
            else { tr.timescale = be32(d_ + bs + 12); tr.duration = be32(d_ + bs + 16); }
        }
        if (find(ms, me, fcc("hdlr"), bs, be) && be - bs >= 12) tr.handler = be32(d_ + bs + 8);
        if (!tr.is_video() && !tr.is_audio()) return false;           // legendas, timecode...
        if (!tr.timescale) return fail("faixa sem escala de tempo");
        size_t is, ie, ss, se;
        if (!find(ms, me, fcc("minf"), is, ie) || !find(is, ie, fcc("stbl"), ss, se)) return fail("faixa sem tabela de amostras");
        if (!stsd(tr, ss, se)) return false;
        if (!samples(tr, ss, se)) return false;
        // lista de edicao: edicao vazia (atraso) e inicio da midia
        size_t es, ee, ls, le;
        if (find(s, e, fcc("edts"), es, ee) && find(es, ee, fcc("elst"), ls, le) && le - ls >= 8) {
            bool v1 = d_[ls] == 1;
            uint32_t cnt = be32(d_ + ls + 4);
            size_t q = ls + 8, step = v1 ? 20 : 12;
            for (uint32_t i = 0; i < cnt && q + step <= le; ++i, q += step) {
                uint64_t dur = v1 ? be64(d_ + q) : be32(d_ + q);
                int64_t mt = v1 ? static_cast<int64_t>(be64(d_ + q + 8)) : static_cast<int32_t>(be32(d_ + q + 4));
                // duracao convertida de movie_timescale para timescale da faixa sem estourar 64 bits
                uint64_t ms_ = movie_timescale ? movie_timescale : 1;
                uint64_t ts_ = tr.timescale;
                uint64_t hi = dur / ms_, lo = dur % ms_;
                bool ovf = ts_ && hi > (1ull << 62) / ts_;
                uint64_t ed = ovf ? (1ull << 62) + 1 : hi * ts_ + lo * ts_ / ms_;
                if (mt == -1) {
                    int64_t add = ed > (1ull << 62) ? (static_cast<int64_t>(1) << 62) : static_cast<int64_t>(ed);
                    tr.delay = tr.delay > (static_cast<int64_t>(1) << 62) - add ? (static_cast<int64_t>(1) << 62) : tr.delay + add;
                    continue;
                }
                tr.media_start = mt;
                tr.edit_dur = ed > (1ull << 62) ? 0 : static_cast<int64_t>(ed);
                break;
            }
        }
        return true;
    }
    bool stsd(Track& tr, size_t s, size_t e) {
        size_t bs, be;
        if (!find(s, e, fcc("stsd"), bs, be) || be - bs < 16) return fail("faixa sem descricao (stsd)");
        size_t q = bs + 8;                                   // versao/flags + contagem
        uint64_t sz; uint32_t fmt; size_t h;
        if (!box(q, be, sz, fmt, h)) return fail("descricao invalida");
        tr.format = fmt;
        size_t body = q + h, end = q + sz;
        if (tr.is_video()) {
            if (end - body < 78) return fail("descricao de video curta");
            tr.width = be16(d_ + body + 24);
            tr.height = be16(d_ + body + 26);
            size_t cs, ce;
            if (fmt == fcc("avc1") || fmt == fcc("avc3")) {
                tr.codec = Codec::H264;
                if (find(body + 78, end, fcc("avcC"), cs, ce)) { tr.cfg = d_ + cs; tr.cfg_len = static_cast<uint32_t>(ce - cs); }
                else tr.note = "H.264 sem configuracao (avcC)";
            } else if (fmt == fcc("hvc1") || fmt == fcc("hev1")) { tr.codec = Codec::OTHER; tr.note = "video HEVC (H.265) nao suportado"; }
            else if (fmt == fcc("av01")) { tr.codec = Codec::OTHER; tr.note = "video AV1 nao suportado"; }
            else if (fmt == fcc("vp09")) { tr.codec = Codec::OTHER; tr.note = "video VP9 nao suportado"; }
            else if (fmt == fcc("mp4v")) { tr.codec = Codec::OTHER; tr.note = "video MPEG-4 Parte 2 nao suportado"; }
            else { tr.codec = Codec::OTHER; tr.note = "codec de video desconhecido"; }
            return true;
        }
        // audio (SampleEntry + AudioSampleEntry; QuickTime v1/v2 tem campos extras)
        if (end - body < 28) return fail("descricao de audio curta");
        uint16_t ver = be16(d_ + body + 8);
        tr.channels = be16(d_ + body + 16);
        tr.bits = be16(d_ + body + 18);
        tr.rate = be32(d_ + body + 24) >> 16;
        size_t kids = body + 28;
        if (ver == 1) kids += 16;
        else if (ver == 2) {
            if (end - body < 64) return fail("descricao de audio v2 curta");
            // v2: taxa em double (64 bits), canais, bits por canal, flags
            uint64_t bitsd = be64(d_ + body + 32);
            int ex = static_cast<int>((bitsd >> 52) & 0x7FF) - 1023;
            uint64_t man = (bitsd & ((1ull << 52) - 1)) | (1ull << 52);
            tr.rate = ex >= 0 && ex < 52 ? static_cast<uint32_t>(man >> (52 - ex)) : 0;
            tr.channels = static_cast<uint16_t>(be32(d_ + body + 40));
            tr.bits = static_cast<uint16_t>(be32(d_ + body + 48));
            uint32_t flags = be32(d_ + body + 52);
            tr.is_float = flags & 1;
            tr.big_endian = (flags & 2) != 0;
            kids = body + 64;
        }
        if (kids > end) kids = end;
        size_t cs, ce;
        if (fmt == fcc("mp4a")) {
            if (find(kids, end, fcc("esds"), cs, ce) || (find(kids, end, fcc("wave"), cs, ce) && find(cs, ce, fcc("esds"), cs, ce))) esds(tr, cs, ce);
            if (tr.oti == 0x6B || tr.oti == 0x69) tr.codec = Codec::MP3;
            else if (tr.oti == 0x40 || tr.oti == 0x67) {            // AAC MPEG-4 / AAC-LC MPEG-2
                tr.codec = Codec::AAC;
                if (tr.cfg && tr.cfg_len >= 2) { audio::aacd::Asc a = audio::aacd::parse_asc(tr.cfg, tr.cfg_len); if (a.err) tr.note = a.err; }
                else if (tr.oti == 0x40) tr.note = "AAC sem configuracao (esds)";
            }
            else if (tr.oti == 0x66 || tr.oti == 0x68) { tr.codec = Codec::AAC; tr.note = tr.oti == 0x66 ? "AAC Main (MPEG-2) nao suportado" : "AAC SSR (MPEG-2) nao suportado"; }
            else { tr.codec = Codec::OTHER; tr.note = "audio MPEG-4 desconhecido"; }
        } else if (fmt == fcc(".mp3")) {
            tr.codec = Codec::MP3;
        } else if (fmt == fcc("fLaC")) {
            tr.codec = Codec::FLAC;
            if (find(kids, end, fcc("dfLa"), cs, ce) && ce - cs > 4) { tr.cfg = d_ + cs + 4; tr.cfg_len = static_cast<uint32_t>(ce - cs - 4); }
            else tr.note = "FLAC sem configuracao (dfLa)";
        } else if (fmt == fcc("sowt") || fmt == fcc("twos") || fmt == fcc("lpcm") || fmt == fcc("in24") || fmt == fcc("in32") || fmt == fcc("fl32") || fmt == fcc("raw ") || fmt == fcc("ipcm")) {
            tr.codec = Codec::PCM;
            if (fmt == fcc("twos")) tr.big_endian = true;
            if (fmt == fcc("sowt")) tr.big_endian = false;
            if (fmt == fcc("in24")) { tr.bits = 24; tr.big_endian = true; }
            if (fmt == fcc("in32")) { tr.bits = 32; tr.big_endian = true; }
            if (fmt == fcc("fl32")) { tr.bits = 32; tr.is_float = true; tr.big_endian = true; }
            if (fmt == fcc("raw ")) { tr.bits = 8; }
            if (fmt == fcc("ipcm")) tr.big_endian = true;
            if (!(tr.bits == 8 || tr.bits == 16 || tr.bits == 24 || tr.bits == 32) || tr.channels == 0 || tr.channels > 8) { tr.codec = Codec::OTHER; tr.note = "PCM em formato nao suportado"; }
        } else if (fmt == fcc("Opus")) { tr.codec = Codec::OTHER; tr.note = "audio Opus nao suportado"; }
        else if (fmt == fcc("ac-3") || fmt == fcc("ec-3")) { tr.codec = Codec::OTHER; tr.note = "audio Dolby (AC-3) nao suportado"; }
        else if (fmt == fcc("alac")) { tr.codec = Codec::OTHER; tr.note = "audio ALAC nao suportado"; }
        else { tr.codec = Codec::OTHER; tr.note = "codec de audio desconhecido"; }
        if (tr.codec != Codec::OTHER && (tr.rate == 0 || tr.rate > 384000)) { tr.codec = Codec::OTHER; tr.note = "taxa de amostragem invalida"; }
        return true;
    }
    static size_t desc_len(const uint8_t* d, size_t& p, size_t e) {
        size_t len = 0;
        for (int i = 0; i < 4 && p < e; ++i) { uint8_t b = d[p++]; len = (len << 7) | (b & 0x7F); if (!(b & 0x80)) break; }
        return len;
    }
    void esds(Track& tr, size_t s, size_t e) {
        size_t p = s + 4;                                    // versao/flags
        if (p >= e || d_[p++] != 0x03) return;
        size_t l = desc_len(d_, p, e);
        (void)l;
        if (p + 3 > e) return;
        uint8_t flags = d_[p + 2];
        p += 3;
        if (flags & 0x80) p += 2;
        if (flags & 0x40) { if (p >= e) return; p += 1 + d_[p]; }
        if (flags & 0x20) p += 2;
        if (p >= e || d_[p++] != 0x04) return;
        desc_len(d_, p, e);
        if (p + 13 > e) return;
        tr.oti = d_[p];
        p += 13;
        if (p < e && d_[p] == 0x05) {
            ++p;
            size_t dl = desc_len(d_, p, e);
            if (p + dl <= e) { tr.cfg = d_ + p; tr.cfg_len = static_cast<uint32_t>(dl); }
        }
    }
    bool samples(Track& tr, size_t s, size_t e) {
        size_t zs, ze, cs, ce, os, oe, ts, te;
        bool z2 = false;
        if (!find(s, e, fcc("stsz"), zs, ze)) { if (!find(s, e, fcc("stz2"), zs, ze)) return fail("faixa sem tamanhos (stsz)"); z2 = true; }
        if (!find(s, e, fcc("stsc"), cs, ce)) return fail("faixa sem stsc");
        bool co64 = false;
        if (!find(s, e, fcc("stco"), os, oe)) { if (!find(s, e, fcc("co64"), os, oe)) return fail("faixa sem deslocamentos (stco)"); co64 = true; }
        if (!find(s, e, fcc("stts"), ts, te)) return fail("faixa sem tempos (stts)");
        if (ze - zs < 12 || ce - cs < 8 || oe - os < 8 || te - ts < 8) return fail("tabela de amostras curta");
        uint32_t nchunks = be32(d_ + os + 4);
        size_t cstep = co64 ? 8 : 4;
        if (nchunks > MAX_SAMPLES || (oe - os - 8) / cstep < nchunks) return fail("stco invalido");
        uint32_t nstsc = be32(d_ + cs + 4);
        if ((ce - cs - 8) / 12 < nstsc || nstsc == 0) return fail("stsc invalido");
        uint32_t uni = 0, count = 0;
        int fbits = 32;
        if (!z2) { uni = be32(d_ + zs + 4); count = be32(d_ + zs + 8); }
        else { fbits = d_[zs + 7]; count = be32(d_ + zs + 8); if (fbits != 4 && fbits != 8 && fbits != 16) return fail("stz2 invalido"); }
        if (count > MAX_SAMPLES) return fail("amostras demais");
        if (!z2 && uni == 0 && (ze - zs - 12) / 4 < count) return fail("stsz truncado");
        if (z2 && (ze - zs - 12) * 8 / static_cast<size_t>(fbits) < count) return fail("stz2 truncado");
        auto size_of = [&](uint32_t i) -> uint32_t {
            if (!z2) return uni ? uni : be32(d_ + zs + 12 + static_cast<size_t>(i) * 4);
            if (fbits == 16) return be16(d_ + zs + 12 + static_cast<size_t>(i) * 2);
            if (fbits == 8) return d_[zs + 12 + i];
            uint8_t b = d_[zs + 12 + i / 2];
            return (i & 1) ? (b & 15u) : (b >> 4);
        };
        auto chunk_off = [&](uint32_t c) -> uint64_t { return co64 ? be64(d_ + os + 8 + static_cast<size_t>(c) * 8) : be32(d_ + os + 8 + static_cast<size_t>(c) * 4); };
        // PCM: uma entrada por chunk (amostras de 1 quadro de audio sao pequenas demais)
        bool pcm = tr.codec == Codec::PCM;
        uint32_t frame_bytes = pcm ? static_cast<uint32_t>(tr.channels) * (tr.bits / 8u) : 0;
        uint32_t entries = pcm ? nchunks : count;
        if (entries == 0) return fail("faixa vazia");
        if (entries > n_ || total_entries_ + entries > MAX_SAMPLES) return fail("amostras demais");
        total_entries_ += entries;
        tr.off = static_cast<uint64_t*>(kmalloc(sizeof(uint64_t) * entries));
        tr.size = static_cast<uint32_t*>(kmalloc(sizeof(uint32_t) * entries));
        tr.dts = static_cast<int64_t*>(kmalloc(sizeof(int64_t) * entries));
        if (!tr.off || !tr.size || !tr.dts) return fail("memoria insuficiente");
        tr.n = entries;
        // percorre os chunks pela stsc
        uint32_t si = 0;
        uint64_t pcm_total = 0;
        uint32_t prev_first = 0;
        for (uint32_t k = 0; k < nstsc; ++k) {
            size_t q = cs + 8 + static_cast<size_t>(k) * 12;
            uint32_t first = be32(d_ + q), per = be32(d_ + q + 4);
            uint32_t last = k + 1 < nstsc ? be32(d_ + q + 12) : nchunks + 1;
            if (first < 1 || first <= prev_first || last < first || per > MAX_SAMPLES) return fail("stsc invalido");
            prev_first = first;
            for (uint32_t c = first; c < last && c <= nchunks; ++c) {
                uint64_t o = chunk_off(c - 1);
                if (pcm) {
                    uint64_t bytes = static_cast<uint64_t>(per) * frame_bytes;
                    if (bytes > 0xFFFFFFFFu || o > n_ || bytes > n_ - o) return fail("chunk PCM fora do arquivo");
                    tr.off[c - 1] = o; tr.size[c - 1] = static_cast<uint32_t>(bytes); tr.dts[c - 1] = static_cast<int64_t>(pcm_total);
                    pcm_total += per;
                    continue;
                }
                for (uint32_t j = 0; j < per && si < count; ++j, ++si) {
                    uint32_t z = size_of(si);
                    if (o > n_ || z > n_ - o) return fail("amostra fora do arquivo");
                    tr.off[si] = o; tr.size[si] = z;
                    o += z;
                }
            }
        }
        if (pcm) { tr.pcm_frames = pcm_total; return true; }
        if (si != count) return fail("stsc nao cobre todas as amostras");
        // tempos (stts)
        uint32_t nstts = be32(d_ + ts + 4);
        if ((te - ts - 8) / 8 < nstts) return fail("stts truncado");
        int64_t t = 0;
        uint32_t i = 0;
        for (uint32_t k = 0; k < nstts && i < count; ++k) {
            uint32_t c = be32(d_ + ts + 8 + static_cast<size_t>(k) * 8), dl = be32(d_ + ts + 12 + static_cast<size_t>(k) * 8);
            for (uint32_t j = 0; j < c && i < count; ++j) { tr.dts[i++] = t; t += dl; }
        }
        while (i < count) tr.dts[i++] = t;
        // ctts (ordem de composicao)
        if (find(s, e, fcc("ctts"), zs, ze) && ze - zs >= 8) {
            bool v1 = d_[zs] == 1;
            uint32_t nc = be32(d_ + zs + 4);
            if ((ze - zs - 8) / 8 >= nc) {
                tr.cto = static_cast<int32_t*>(kmalloc(sizeof(int32_t) * count));
                if (!tr.cto) return fail("memoria insuficiente");
                uint32_t k2 = 0;
                for (uint32_t k = 0; k < nc && k2 < count; ++k) {
                    uint32_t c = be32(d_ + zs + 8 + static_cast<size_t>(k) * 8);
                    uint32_t raw = be32(d_ + zs + 12 + static_cast<size_t>(k) * 8);
                    int32_t v = v1 ? static_cast<int32_t>(raw) : static_cast<int32_t>(raw & 0x7FFFFFFF);
                    for (uint32_t j = 0; j < c && k2 < count; ++j) tr.cto[k2++] = v;
                }
                while (k2 < count) tr.cto[k2++] = 0;
            }
        }
        // quadros-chave (stss)
        if (find(s, e, fcc("stss"), zs, ze) && ze - zs >= 8) {
            uint32_t ns = be32(d_ + zs + 4);
            if ((ze - zs - 8) / 4 >= ns) {
                tr.sync = static_cast<uint8_t*>(kmalloc(count));
                if (!tr.sync) return fail("memoria insuficiente");
                memset(tr.sync, 0, count);
                for (uint32_t k = 0; k < ns; ++k) { uint32_t v = be32(d_ + zs + 8 + static_cast<size_t>(k) * 4); if (v >= 1 && v <= count) tr.sync[v - 1] = 1; }
            }
        }
        return true;
    }
};

// ------------------------------------------------------------------ gravador
class Writer {
public:
    struct Sample { uint64_t off; uint32_t size, dur; uint8_t sync; };
    struct Out {
        uint32_t handler = 0, timescale = 0;
        uint16_t width = 0, height = 0, channels = 0;
        uint32_t rate = 0;
        kbuf     cfg;                    // avcC ou corpo do dfLa (blocos de metadados FLAC)
        kvec<Sample> s;
        uint64_t total = 0;
    };
    Out tracks[2];
    int ntracks = 0;
    kbuf mdat;                           // dados das amostras (sem o cabecalho)

    // sem destrutor (ver Demuxer); use release()
    // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-04: a v2.0 perdeu o zeramento da v1.13 (total/handler/
    // timescale/dimensoes sobreviviam entre gravacoes e a segunda gravacao
    // somava a duracao da primeira no mvhd/stts). Restaurado.
    void release() { for (auto& t : tracks) { t.cfg.release(); t.s.release(); t.total = 0; t.handler = 0; t.timescale = 0; t.width = t.height = t.channels = 0; t.rate = 0; } mdat.release(); ntracks = 0; }

    int add_video(uint16_t w, uint16_t h, uint32_t timescale, const uint8_t* avcc, size_t n) {
        if (ntracks >= 2) return -1;
        Out& t = tracks[ntracks];
        t.handler = fcc("vide"); t.timescale = timescale; t.width = w; t.height = h;
        t.cfg.append(avcc, n);
        return ntracks++;
    }
    int add_flac(uint32_t rate, uint16_t channels, const uint8_t* meta_blocks, size_t n) {
        if (ntracks >= 2) return -1;
        Out& t = tracks[ntracks];
        t.handler = fcc("soun"); t.timescale = rate; t.rate = rate; t.channels = channels;
        t.cfg.append(meta_blocks, n);
        return ntracks++;
    }
    bool add_sample(int tr, const void* data, size_t n, uint32_t dur, bool sync) {
        if (tr < 0 || tr >= ntracks || n > 0xFFFFFFFFu) return false;
        Sample s{mdat.size, static_cast<uint32_t>(n), dur, static_cast<uint8_t>(sync)};
        if (!mdat.append(data, n) || !tracks[tr].s.push(s)) return false;
        tracks[tr].total += dur;
        return true;
    }
    // Monta o arquivo final: ftyp + moov + mdat.
    bool finish(kbuf& out) {
        out.clear();
        kbuf ftyp;
        put_box_begin(ftyp, "ftyp");
        put4(ftyp, "isom"); put32(ftyp, 0x200); put4(ftyp, "isom"); put4(ftyp, "iso2"); put4(ftyp, "avc1"); put4(ftyp, "mp41");
        put_box_end(ftyp, 0);
        // duas passadas: o tamanho do moov define onde o mdat comeca
        kbuf moov;
        uint64_t base = 0;
        for (int pass = 0; pass < 2; ++pass) {
            moov.clear();
            bool big = mdat.size + 16 > 0xFFFFFFFFull;
            base = ftyp.size + (pass ? moov_size_ : 0) + (big ? 16 : 8);
            if (!build_moov(moov, base)) { ftyp.release(); moov.release(); return false; }
            moov_size_ = moov.size;
        }
        bool big = mdat.size + 16 > 0xFFFFFFFFull;
        bool ok = out.append(ftyp.data, ftyp.size) && out.append(moov.data, moov.size);
        uint8_t h[16];
        if (big) { wr32(h, 1); memcpy(h + 4, "mdat", 4); wr64(h + 8, mdat.size + 16); ok = ok && out.append(h, 16); }
        else { wr32(h, static_cast<uint32_t>(mdat.size + 8)); memcpy(h + 4, "mdat", 4); ok = ok && out.append(h, 8); }
        ok = ok && out.append(mdat.data, mdat.size);
        ftyp.release(); moov.release();
        return ok;
    }

private:
    size_t moov_size_ = 0;
    static void wr32(uint8_t* p, uint32_t v) { p[0] = static_cast<uint8_t>(v >> 24); p[1] = static_cast<uint8_t>(v >> 16); p[2] = static_cast<uint8_t>(v >> 8); p[3] = static_cast<uint8_t>(v); }
    static void wr64(uint8_t* p, uint64_t v) { wr32(p, static_cast<uint32_t>(v >> 32)); wr32(p + 4, static_cast<uint32_t>(v)); }
    static void put8(kbuf& b, uint8_t v) { b.append(&v, 1); }
    static void put16(kbuf& b, uint16_t v) { uint8_t t[2] = {static_cast<uint8_t>(v >> 8), static_cast<uint8_t>(v)}; b.append(t, 2); }
    static void put32(kbuf& b, uint32_t v) { uint8_t t[4]; wr32(t, v); b.append(t, 4); }
    static void put64(kbuf& b, uint64_t v) { uint8_t t[8]; wr64(t, v); b.append(t, 8); }
    static void put4(kbuf& b, const char* s) { b.append(s, 4); }
    static void zeros(kbuf& b, size_t n) { for (size_t i = 0; i < n; ++i) put8(b, 0); }
    // pilha de caixas abertas (posicao do campo de tamanho)
    size_t stack_[16] = {};
    int sp_ = 0;
    void open(kbuf& b, const char* t) { if (sp_ >= 16) return; stack_[sp_++] = b.size; put32(b, 0); put4(b, t); }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-05: sp_ sem limite estourava stack_[16]
    void open_full(kbuf& b, const char* t, uint8_t ver, uint32_t flags) { open(b, t); put32(b, (static_cast<uint32_t>(ver) << 24) | flags); }
    void close(kbuf& b) { if (sp_ <= 0 || !b.data) return; size_t at = stack_[--sp_]; if (at > b.size) return; wr32(reinterpret_cast<uint8_t*>(b.data) + at, static_cast<uint32_t>(b.size - at)); }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-05: --sp_ sem guarda + escrita em b.data nulo (OOM)
    static void put_box_begin(kbuf& b, const char* t) { put32(b, 0); put4(b, t); }
    static void put_box_end(kbuf& b, size_t at) { if (!b.data || at > b.size) return; wr32(reinterpret_cast<uint8_t*>(b.data) + at, static_cast<uint32_t>(b.size - at)); }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-05: idem close()
    static void matrix(kbuf& b) {
        const uint32_t m[9] = {0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000};
        for (uint32_t v : m) put32(b, v);
    }
    uint64_t movie_ms() const {
        uint64_t d = 0;
        for (int i = 0; i < ntracks; ++i) if (tracks[i].timescale) { uint64_t ms = tracks[i].total > (~static_cast<uint64_t>(0)) / 1000 ? ~static_cast<uint64_t>(0) : tracks[i].total * 1000 / tracks[i].timescale; if (ms > d) d = ms; }  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-01b: total*1000 podia dar a volta em uint64
        return d;
    }
    bool build_moov(kbuf& b, uint64_t base) {
        sp_ = 0;
        open(b, "moov");
        open_full(b, "mvhd", 0, 0);
        put32(b, 0); put32(b, 0); put32(b, 1000); put32(b, static_cast<uint32_t>(movie_ms()));
        put32(b, 0x00010000); put16(b, 0x0100); zeros(b, 10); matrix(b); zeros(b, 24); put32(b, static_cast<uint32_t>(ntracks + 1));
        close(b);
        for (int i = 0; i < ntracks; ++i) trak(b, tracks[i], static_cast<uint32_t>(i + 1), base);
        close(b);
        return b.data != nullptr;
    }
    void trak(kbuf& b, const Out& t, uint32_t id, uint64_t base) {
        bool vid = t.handler == fcc("vide");
        uint64_t ms = t.timescale ? (t.total > (~static_cast<uint64_t>(0)) / 1000 ? ~static_cast<uint64_t>(0) : t.total * 1000 / t.timescale) : 0;  // [AUDITORIA-SEGURANCA-v2.1 2026-12-06] A-01b: idem movie_ms
        open(b, "trak");
        open_full(b, "tkhd", 0, 3);
        put32(b, 0); put32(b, 0); put32(b, id); put32(b, 0); put32(b, static_cast<uint32_t>(ms));
        zeros(b, 8); put16(b, 0); put16(b, vid ? 0 : 1); put16(b, vid ? 0 : 0x0100); put16(b, 0); matrix(b);
        put32(b, vid ? static_cast<uint32_t>(t.width) << 16 : 0); put32(b, vid ? static_cast<uint32_t>(t.height) << 16 : 0);
        close(b);
        open(b, "mdia");
        open_full(b, "mdhd", 0, 0);
        put32(b, 0); put32(b, 0); put32(b, t.timescale); put32(b, static_cast<uint32_t>(t.total)); put16(b, 0x55C4); put16(b, 0);
        close(b);
        open_full(b, "hdlr", 0, 0);
        put32(b, 0); put4(b, vid ? "vide" : "soun"); zeros(b, 12);
        const char* nm = vid ? "GiraOS Video" : "GiraOS Audio";
        b.append(nm, kstd::strlen(nm) + 1);
        close(b);
        open(b, "minf");
        if (vid) { open_full(b, "vmhd", 0, 1); zeros(b, 8); close(b); }
        else { open_full(b, "smhd", 0, 0); zeros(b, 4); close(b); }
        open(b, "dinf"); open_full(b, "dref", 0, 0); put32(b, 1); open_full(b, "url ", 0, 1); close(b); close(b); close(b);
        open(b, "stbl");
        open_full(b, "stsd", 0, 0);
        put32(b, 1);
        if (vid) {
            open(b, "avc1");
            zeros(b, 6); put16(b, 1); zeros(b, 16); put16(b, t.width); put16(b, t.height);
            put32(b, 0x00480000); put32(b, 0x00480000); put32(b, 0); put16(b, 1);
            uint8_t name[32] = {};
            const char* cn = "GiraOS H.264";
            name[0] = static_cast<uint8_t>(kstd::strlen(cn));
            memcpy(name + 1, cn, name[0]);
            b.append(name, 32);
            put16(b, 0x18); put16(b, 0xFFFF);
            open(b, "avcC"); b.append(t.cfg.data, t.cfg.size); close(b);
            close(b);
        } else {
            open(b, "fLaC");
            zeros(b, 6); put16(b, 1); zeros(b, 8); put16(b, t.channels); put16(b, 16); put16(b, 0); put16(b, 0);
            put32(b, t.rate <= 65535 ? t.rate << 16 : 0);
            open_full(b, "dfLa", 0, 0); b.append(t.cfg.data, t.cfg.size); close(b);
            close(b);
        }
        close(b);
        // stts (run-length das duracoes)
        open_full(b, "stts", 0, 0);
        size_t at = b.size;
        put32(b, 0);
        uint32_t runs = 0;
        for (size_t i = 0; i < t.s.size;) {
            size_t j = i;
            while (j < t.s.size && t.s.data[j].dur == t.s.data[i].dur) ++j;
            put32(b, static_cast<uint32_t>(j - i)); put32(b, t.s.data[i].dur);
            ++runs; i = j;
        }
        wr32(reinterpret_cast<uint8_t*>(b.data) + at, runs);
        close(b);
        if (vid) {
            uint32_t ns = 0;
            for (size_t i = 0; i < t.s.size; ++i) ns += t.s.data[i].sync;
            if (ns != t.s.size) {
                open_full(b, "stss", 0, 0);
                put32(b, ns);
                for (size_t i = 0; i < t.s.size; ++i) if (t.s.data[i].sync) put32(b, static_cast<uint32_t>(i + 1));
                close(b);
            }
        }
        open_full(b, "stsc", 0, 0); put32(b, 1); put32(b, 1); put32(b, 1); put32(b, 1); close(b);
        open_full(b, "stsz", 0, 0); put32(b, 0); put32(b, static_cast<uint32_t>(t.s.size));
        for (size_t i = 0; i < t.s.size; ++i) put32(b, t.s.data[i].size);
        close(b);
        bool big = base + mdat.size > 0xFFFFFFFFull;
        open_full(b, big ? "co64" : "stco", 0, 0); put32(b, static_cast<uint32_t>(t.s.size));
        for (size_t i = 0; i < t.s.size; ++i) { if (big) put64(b, base + t.s.data[i].off); else put32(b, static_cast<uint32_t>(base + t.s.data[i].off)); }
        close(b);
        close(b);   // stbl
        close(b);   // minf
        close(b);   // mdia
        close(b);   // trak
    }
};

} // namespace mp4

