#pragma once
// GiraOS Elite v1.9 — testes da Central de Conectividade (ASan + UBSan, -Werror).
// Incluido por tests/host_sim.cpp dentro do namespace anonimo: usa CHECK, has_c,
// host_read (fixtures reais do ffmpeg), net_until e o roteador virtual (vnet::Bench).
//
//   1. IcyDemux: metadados ICY partidos em qualquer ponto (fluxo byte a byte)
//   2. Playlist: M3U/IPTV (BOM, CRLF, aspas, tvg-*, group-title), PLS, HLS mestra/midia,
//      URLs relativas, AES-128/fMP4 recusados, limite de entradas, fuzzing
//   3. CRC-32/MPEG-2 (vetor de verificacao "123456789" = 0x0376E6E7) e demux MPEG-TS
//      (PAT/PMT com CRC, CC, ressincronismo, descontinuidade, HEVC recusado)
//   4. TV: TS real do ffmpeg (H.264 + AAC/MP3) -> 50 quadros 160x96, quadros B reordenados por PTS
//   5. MP3 continuo: decodificacao byte a byte == decodificacao do arquivo inteiro
//   6. Reamostrador Q32: rampa continua nas fronteiras de bloco (44,1/96/8 kHz -> 48 kHz)
//   7. Radio pela rede: ICY real (cabecalho ICY 200 OK, metaint, titulo), PLS, M3U, lista sem
//      extensao, formato recusado, 404, gravacao sem metadados, reconexao
//   8. TV pela rede: HLS mestra -> variante -> segmentos; TS direto; HLS criptografado recusado
//   9. Deteccao de Wi-Fi/Bluetooth/TV/radio por USB (VID:PID e classe) sem duplicatas
//  10. Bateria: estimativa por potencia (E = pct*C, P = |I|*V), por tendencia (minimos
//      quadrados), alertas, economia automatica
//  11. App Conectividade: diretorio, grupos, foto do quadro (PPM), comandos do terminal
#include "../kernel/media/broadcast.hpp"
#include "../kernel/media/iptv.hpp"
#include "../kernel/media/hub.hpp"
#include "../kernel/audio/radio.hpp"
#include "../kernel/audio/resample.hpp"
#include "../arch/wireless_db.hpp"
#include "../arch/hw_detect.hpp"
#include "../arch/power.hpp"
#include "../ui/apps/app_connect.hpp"

namespace v19 {

// Saida de audio de teste: aceita ate CAP quadros por chamada e guarda tudo (48 kHz estereo).
class CaptureSink final : public audio::Sink {
public:
    explicit CaptureSink(uint32_t rate = 48000) : rate_(rate) {}
    const char* name() const override { return "captura de teste"; }
    uint32_t rate() const override { return rate_; }
    uint32_t writable() override { return room_; }
    void write(const int16_t* p, uint32_t n) override { if (keep_) pcm.append(p, static_cast<size_t>(n) * 4); frames += n; }
    bool running() const override { return true; }
    void set_room(uint32_t r) { room_ = r; }
    void set_keep(bool k) { keep_ = k; }
    kbuf pcm{};
    uint64_t frames = 0;
    const int16_t* s16() const { return reinterpret_cast<const int16_t*>(pcm.data); }
private:
    uint32_t rate_, room_ = 4096;
    bool keep_ = true;
};

// Decoder sintetico: rampa x[n] = n (mono ou estereo) para medir a interpolacao.
class RampDecoder final : public audio::Decoder {
public:
    RampDecoder(uint32_t rate, uint32_t ch, int total) : total_frames_(total) { rate_ = rate; out_ch_ = ch; src_ch_ = ch; }
    int decode(int16_t* out, int max_frames) override {
        int n = 0;
        // entrega em pedacos irregulares (como um decoder real) para exercitar as fronteiras
        int lim = 1 + (next_ * 7919) % 1100;
        while (n < max_frames && n < lim && next_ < total_frames_) {
            for (uint32_t c = 0; c < out_ch_; ++c) out[n * static_cast<int>(out_ch_) + static_cast<int>(c)] = static_cast<int16_t>(c ? -next_ : next_);
            ++n; ++next_;
        }
        return n;
    }
    int next_ = 0;
private:
    int total_frames_;
};

inline uint32_t lcg(uint32_t& s) { s = s * 1664525u + 1013904223u; return s >> 8; }

// ---------------------------------------------------------------- MPEG-TS sintetico
inline void ts_packet(kbuf& out, uint16_t pid, bool pusi, uint8_t cc, const uint8_t* pl, size_t n, bool discontinuity = false) {
    uint8_t p[188];
    memset(p, 0xFF, sizeof(p));
    p[0] = 0x47; p[1] = static_cast<uint8_t>((pusi ? 0x40 : 0) | ((pid >> 8) & 0x1F)); p[2] = static_cast<uint8_t>(pid);
    size_t room = 184;
    if (n < room || discontinuity) {
        // campo de adaptacao com enchimento (e o indicador de descontinuidade, se pedido)
        size_t af = room - n;                        // bytes ocupados pelo campo (inclui o byte de tamanho)
        if (af < 2 && discontinuity) af = 2;
        p[3] = static_cast<uint8_t>(0x30 | (cc & 15));
        p[4] = static_cast<uint8_t>(af - 1);
        if (af >= 2) { p[5] = discontinuity ? 0x80 : 0x00; }
        memcpy(p + 4 + af, pl, 184 - af < n ? 184 - af : n);
    } else {
        p[3] = static_cast<uint8_t>(0x10 | (cc & 15));
        memcpy(p + 4, pl, 184);
    }
    out.append(p, 188);
}
// Secao PSI completa (pointer_field + secao + CRC-32/MPEG-2).
inline size_t psi_section(uint8_t* o, uint8_t table, uint16_t ext, const uint8_t* body, size_t bn) {
    o[0] = 0;                                         // pointer_field
    uint8_t* s = o + 1;
    size_t slen = 5 + bn + 4;
    s[0] = table; s[1] = static_cast<uint8_t>(0xB0 | ((slen >> 8) & 0x0F)); s[2] = static_cast<uint8_t>(slen);
    s[3] = static_cast<uint8_t>(ext >> 8); s[4] = static_cast<uint8_t>(ext); s[5] = 0xC1; s[6] = 0; s[7] = 0;
    memcpy(s + 8, body, bn);
    uint32_t c = bcast::crc32_mpeg2(s, 8 + bn);
    s[8 + bn] = static_cast<uint8_t>(c >> 24); s[9 + bn] = static_cast<uint8_t>(c >> 16); s[10 + bn] = static_cast<uint8_t>(c >> 8); s[11 + bn] = static_cast<uint8_t>(c);
    return 1 + 3 + slen;
}
inline void ts_pat_pmt(kbuf& out, uint8_t video_type, uint8_t audio_type, uint8_t cc = 0, bool corrupt_pmt_crc = false) {
    uint8_t sec[184];
    const uint8_t pat[] = {0x00, 0x01, 0xF0, 0x00};               // programa 1 -> PMT 0x1000
    size_t n = psi_section(sec, 0x00, 0x0001, pat, sizeof(pat));
    ts_packet(out, 0, true, cc, sec, n);
    const uint8_t pmt[] = {0xE1, 0x00, 0xF0, 0x00,                // PCR PID 0x100, sem descritores
                           video_type, 0xE1, 0x00, 0xF0, 0x00,     // video PID 0x100
                           audio_type, 0xE1, 0x01, 0xF0, 0x00};    // audio PID 0x101
    n = psi_section(sec, 0x02, 0x0001, pmt, sizeof(pmt));
    if (corrupt_pmt_crc) sec[n - 1] ^= 0x5A;
    ts_packet(out, 0x1000, true, cc, sec, n);
}
// PES com PTS em quantos pacotes for preciso.
inline void ts_pes(kbuf& out, uint16_t pid, uint8_t& cc, uint8_t stream_id, int64_t pts, const uint8_t* es, size_t n) {
    uint8_t hdr[14] = {0, 0, 1, stream_id, 0, 0, 0x80, 0x80, 5,
                       static_cast<uint8_t>(0x21 | ((pts >> 29) & 0x0E)), static_cast<uint8_t>(pts >> 22),
                       static_cast<uint8_t>(0x01 | ((pts >> 14) & 0xFE)), static_cast<uint8_t>(pts >> 7), static_cast<uint8_t>(0x01 | ((pts << 1) & 0xFE))};
    kbuf b; b.append(hdr, sizeof(hdr)); b.append(es, n);
    size_t off = 0; bool first = true;
    while (off < b.size) {
        size_t k = b.size - off < 184 ? b.size - off : 184;
        ts_packet(out, pid, first, cc, reinterpret_cast<const uint8_t*>(b.data) + off, k);
        cc = static_cast<uint8_t>((cc + 1) & 15);
        off += k; first = false;
    }
    b.release();
}

// ---------------------------------------------------------------- servidor (rota de arquivos)
struct Files {
    kbuf radio, radio_aac, radio_octet, pls, m3u, noext, ogg, tv_master, tv_index, seg0, seg1, tsdirect, crypt, fmp4, hevc;
    uint32_t radio_requests = 0;
    // v2.1 (v1.10): rotas extras (caminho -> resposta HTTP completa)
    static constexpr int NX = 32;
    char xpath[NX][64] = {};
    kbuf xbody[NX];
    int  nx = 0;
    void add(const char* path, const char* ctype, const void* body, size_t n) {
        int i = 0; while (i < nx && !kstd::streq(xpath[i], path)) ++i;
        if (i == nx) { if (nx >= NX) return; ++nx; }
        kstd::strcpy_safe(xpath[i], path, sizeof(xpath[i]));
        http(xbody[i], ctype, body, n);
    }
    void release_extra() { for (int i = 0; i < nx; ++i) xbody[i].release(); nx = 0; }
    static void http(kbuf& o, const char* ctype, const void* body, size_t n) {
        o.clear();
        o.append("HTTP/1.1 200 OK\r\nServer: RoteadorVirtual\r\nContent-Type: ");
        o.append(ctype);
        o.append("\r\nContent-Length: "); o.append_u64(n);
        o.append("\r\nConnection: close\r\n\r\n");
        o.append(body, n);
    }
    static const uint8_t* route(void* ctx, const char* path, size_t* len) {
        Files& f = *static_cast<Files*>(ctx);
        const kbuf* r = nullptr;
        if (kstd::streq(path, "/radio")) { r = &f.radio; ++f.radio_requests; }
        else if (kstd::streq(path, "/radio.pls")) r = &f.pls;
        else if (kstd::streq(path, "/radio-aac")) r = &f.radio_aac;
        else if (kstd::streq(path, "/radio-octet")) r = &f.radio_octet;
        else if (kstd::streq(path, "/lista/radio.m3u")) r = &f.m3u;
        else if (kstd::streq(path, "/radio-sem-extensao")) r = &f.noext;
        else if (kstd::streq(path, "/radio-ogg")) r = &f.ogg;
        else if (kstd::streq(path, "/tv/master.m3u8")) r = &f.tv_master;
        else if (kstd::streq(path, "/tv/hls/index.m3u8")) r = &f.tv_index;
        else if (kstd::streq(path, "/tv/hls/seg0.ts")) r = &f.seg0;
        else if (kstd::streq(path, "/tv/hls/seg1.ts")) r = &f.seg1;
        else if (kstd::streq(path, "/tv/direto.ts")) r = &f.tsdirect;
        else if (kstd::streq(path, "/tv/cripto.m3u8")) r = &f.crypt;
        else if (kstd::streq(path, "/tv/fmp4.m3u8")) r = &f.fmp4;
        else if (kstd::streq(path, "/tv/hevc.ts")) r = &f.hevc;
        else for (int i = 0; i < f.nx; ++i) if (kstd::streq(path, f.xpath[i])) { r = &f.xbody[i]; break; }
        if (!r || !r->size) return nullptr;
        *len = r->size;
        return reinterpret_cast<const uint8_t*>(r->data);
    }
};

} // namespace v19

// ====================================================================== v1.10
namespace v110 {
inline bool hexb(const char* h, uint8_t* o, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        auto v = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
        int a = v(h[2 * i]), b = v(h[2 * i + 1]); if (a < 0 || b < 0) return false;
        o[i] = static_cast<uint8_t>(a * 16 + b);
    }
    return true;
}
// Pacote de audio HLS (RFC 8216 3.4): etiqueta ID3v2.4 com quadro PRIV do timestamp + ADTS.
inline void packed_audio(kbuf& o, const uint8_t* adts, size_t n, uint64_t pts90k) {
    const char owner[] = "com.apple.streaming.transportStreamTimestamp";
    uint32_t fsz = static_cast<uint32_t>(sizeof(owner) + 8);           // dono + NUL + 8 bytes
    uint32_t tsz = 10 + fsz;
    uint8_t h[10] = {'I', 'D', '3', 4, 0, 0, static_cast<uint8_t>((tsz >> 21) & 0x7F), static_cast<uint8_t>((tsz >> 14) & 0x7F), static_cast<uint8_t>((tsz >> 7) & 0x7F), static_cast<uint8_t>(tsz & 0x7F)};
    o.append(h, 10);
    uint8_t fh[10] = {'P', 'R', 'I', 'V', static_cast<uint8_t>((fsz >> 21) & 0x7F), static_cast<uint8_t>((fsz >> 14) & 0x7F), static_cast<uint8_t>((fsz >> 7) & 0x7F), static_cast<uint8_t>(fsz & 0x7F), 0, 0};
    o.append(fh, 10);
    o.append(owner, sizeof(owner));
    for (int i = 7; i >= 0; --i) o.push(static_cast<char>((pts90k >> (8 * i)) & 0xFF));
    o.append(adts, n);
}
} // namespace v110

template <class RunTv>
void test_v110_tv(net::Stack& S, v19::Files& F, iptv::TvPlayer& tvp, v19::CaptureSink& snk, RunTv run_tv) {
    using namespace v19;
    cpu::detect(false); // modo unit nao passa pelo hal::init: sem isto o AES-NI nunca seria exercitado
    printf("== v1.10: HLS AES-128 e faixa de audio separada ==\n");
    using namespace v110;
    // ---- AES: vetores oficiais
    {
        uint8_t k[16], pt[16], ct[16], o1[16], o2[16];
        hexb("000102030405060708090a0b0c0d0e0f", k, 16); hexb("00112233445566778899aabbccddeeff", pt, 16); hexb("69c4e0d86a7b0430d8cdb78070b4c55a", ct, 16);
        crypto::AesCbcDecryptor d; d.set_key(k, 16);
        d.block_sw(ct, o1); d.block(ct, o2);
        CHECK(!memcmp(o1, pt, 16) && !memcmp(o2, pt, 16), "v1.10 AES-128 inverso: FIPS 197 C.1 (software e despacho)");
        // NIST SP 800-38A F.2.2 CBC-AES128.Decrypt (4 blocos)
        uint8_t key[16], iv[16], c[64], p[64];
        hexb("2b7e151628aed2a6abf7158809cf4f3c", key, 16); hexb("000102030405060708090a0b0c0d0e0f", iv, 16);
        hexb("7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b273bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7", c, 64);
        hexb("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710", p, 64);
        crypto::AesCbcDecryptor e; e.set_key(key, 16);
        uint8_t b1[64], b2[64], iv1[16], iv2[16]; memcpy(b1, c, 64); memcpy(b2, c, 64); memcpy(iv1, iv, 16); memcpy(iv2, iv, 16);
        e.decrypt(b1, 64, iv1);                                // inteiro
        e.decrypt(b2, 16, iv2); e.decrypt(b2 + 16, 48, iv2);   // em partes (IV encadeado)
        bool hw = e.hardware();
        crypto::Aes::hw_accel_enabled() = false;
        uint8_t b3[64], iv3[16]; memcpy(b3, c, 64); memcpy(iv3, iv, 16); e.decrypt(b3, 64, iv3);
        crypto::Aes::hw_accel_enabled() = true;
        CHECK(!memcmp(b1, p, 64) && !memcmp(b2, p, 64) && !memcmp(b3, p, 64), "v1.10 AES-128-CBC: NIST SP 800-38A F.2.2 (inteiro, em partes, hardware e software)");
        printf("    [diag] AES-CBC hardware=%d\n", hw ? 1 : 0);
        uint8_t pad[32] = {}; for (int i = 16; i < 32; ++i) pad[i] = 16;
        uint8_t bad[32] = {}; bad[31] = 3; bad[30] = 3; bad[29] = 2;
        uint8_t zero[16] = {};
        CHECK(crypto::AesCbcDecryptor::pkcs7_unpad(pad, 32) == 16 && crypto::AesCbcDecryptor::pkcs7_unpad(bad, 32) == static_cast<size_t>(-1) &&
              crypto::AesCbcDecryptor::pkcs7_unpad(zero, 16) == static_cast<size_t>(-1) && crypto::AesCbcDecryptor::pkcs7_unpad(pad, 31) == static_cast<size_t>(-1),
              "v1.10 PKCS#7: bloco inteiro de preenchimento aceito; byte errado, 0 e tamanho nao multiplo recusados");
        uint8_t a[16], b[16];
        crypto::hls_iv_from_sequence(0x0102030405ULL, a);
        bool ivp = crypto::hls_iv_parse("0x0102030405", b) && !memcmp(a, b, 16) && !crypto::hls_iv_parse("0x", b) && !crypto::hls_iv_parse("0102", b) &&
                   !crypto::hls_iv_parse("0x0000000000000000000000000000000001", b) && !crypto::hls_iv_parse("0xZZ", b);
        CHECK(ivp, "v1.10 HLS IV: numero de sequencia big-endian = IV=0x explicito; formatos invalidos recusados");
    }
    // ---- parser: chaves e faixas
    {
        bcast::Playlist pl; bcast::PlaylistGuard g{pl};
        const char m1[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MEDIA-SEQUENCE:7\n#EXTINF:4,\nclaro.ts\n"
                          "#EXT-X-KEY:METHOD=AES-128,URI=\"https://k.tv/k1\",IV=0x10\n#EXTINF:4,\na.ts\n#EXTINF:4,\nb.ts\n"
                          "#EXT-X-KEY:METHOD=AES-128,URI=\"k2\"\n#EXTINF:4,\nc.ts\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:4,\nd.ts\n";
        bool ok = pl.parse(m1, sizeof(m1) - 1, "http://h/canal/x.m3u8") && pl.count() == 5 && pl.encrypted() && !pl.unsupported_encryption() && pl.key_count() == 2 &&
                  pl.at(0).key == -1 && pl.at(1).key == 0 && pl.at(2).key == 0 && pl.at(3).key == 1 && pl.at(4).key == -1 &&
                  pl.key(0).has_iv && pl.key(0).iv[15] == 0x10 && !pl.key(1).has_iv && kstd::streq(pl.key(1).uri, "http://h/canal/k2");
        CHECK(ok, "v1.10 HLS: #EXT-X-KEY por trecho (claro, AES com IV, AES sem IV, NONE) e URI relativa da chave");
        pl.release();
        const char s1[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://x\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\n#EXTINF:4,\na.ts\n";
        const char s2[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\",KEYFORMAT=\"urn:uuid:edef8ba9-79d6-4ace-a3c8-27dcd51d21ed\"\n#EXTINF:4,\na.ts\n";
        const char s3[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\",KEYFORMAT=\"identity\"\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://x\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\n#EXTINF:4,\na.ts\n";
        bool b1 = pl.parse(s1, sizeof(s1) - 1, "http://h/x.m3u8") && pl.unsupported_encryption(); pl.release();
        bool b2 = pl.parse(s2, sizeof(s2) - 1, "http://h/x.m3u8") && pl.unsupported_encryption(); pl.release();
        bool b3 = pl.parse(s3, sizeof(s3) - 1, "http://h/x.m3u8") && !pl.unsupported_encryption() && pl.at(0).key == 0; pl.release();
        CHECK(b1 && b2 && b3, "v1.10 HLS: SAMPLE-AES/FairPlay e Widevine recusados; AES-128 identity ao lado de DRM e aceito");
        const char mm[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"English\",LANGUAGE=\"en\",AUTOSELECT=YES,URI=\"a/en.m3u8\"\n"
                          "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Português\",LANGUAGE=\"pt-BR\",URI=\"a/pt.m3u8\"\n"
                          "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"sub\",NAME=\"pt\",URI=\"s.m3u8\"\n"
                          "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"mux\",NAME=\"junto\",DEFAULT=YES\n"
                          "#EXT-X-STREAM-INF:BANDWIDTH=800000,AUDIO=\"aud\"\nv/800.m3u8\n#EXT-X-STREAM-INF:BANDWIDTH=500000,AUDIO=\"mux\"\nv/500.m3u8\n";
        bool r = pl.parse(mm, sizeof(mm) - 1, "http://h/tv/master.m3u8") && pl.rendition_count() == 3 && kstd::streq(pl.at(0).audio_group, "aud");
        int a = pl.audio_rendition("aud"), b = pl.audio_rendition("mux"), c = pl.audio_rendition("");
        r = r && a == 1 && kstd::streq(pl.rendition(a).uri, "http://h/tv/a/pt.m3u8") && b == -1 && c == -1;
        pl.release();
        const char md[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",NAME=\"A\",LANGUAGE=\"pt\",URI=\"a.m3u8\"\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"g\",NAME=\"B\",DEFAULT=YES,URI=\"b.m3u8\"\n#EXT-X-STREAM-INF:BANDWIDTH=1,AUDIO=\"g\"\nv.m3u8\n";
        r = r && pl.parse(md, sizeof(md) - 1, "http://h/m.m3u8") && pl.audio_rendition("g") == 1;
        pl.release();
        CHECK(r, "v1.10 HLS: #EXT-X-MEDIA TYPE=AUDIO (DEFAULT > idioma pt > AUTOSELECT); grupo sem URI = audio junto do video; legendas ignoradas");
    }
    // ---- reprodutor: canal cifrado
    kbuf idx, s0, s1, key, vi, v0, v1, ai, a0, a1, a2, raac;
    bool have = host_read("v19/hls_aes/index.m3u8", idx) && host_read("v19/hls_aes/seg0.ts.enc", s0) && host_read("v19/hls_aes/seg1.ts.enc", s1) && host_read("v19/hls_aes/chave.key", key) &&
                host_read("v19/hls_v/index.m3u8", vi) && host_read("v19/hls_v/seg0.ts", v0) && host_read("v19/hls_v/seg1.ts", v1) &&
                host_read("v19/hls_a/index.m3u8", ai) && host_read("v19/hls_a/aseg0.ts", a0) && host_read("v19/hls_a/aseg1.ts", a1) && host_read("v19/hls_a/aseg2.ts", a2) &&
                host_read("v19/radio.aac", raac);
    CHECK(have, "v1.10 fixtures (OpenSSL + ffmpeg) presentes");
    if (have) {
        const char* M = "application/vnd.apple.mpegurl";
        F.add("/tv/aes/index.m3u8", M, idx.data, idx.size);
        F.add("/tv/aes/seg0.ts.enc", "video/mp2t", s0.data, s0.size);
        F.add("/tv/aes/seg1.ts.enc", "video/mp2t", s1.data, s1.size);
        F.add("/tv/aes/chave.key", "application/octet-stream", key.data, key.size);
        uint8_t wrong[16]; memcpy(wrong, key.data, 16); wrong[0] ^= 1;
        F.add("/tv/aes/errada.key", "application/octet-stream", wrong, 16);
        F.add("/tv/aes/curta.key", "application/octet-stream", wrong, 15);
        // mesma lista apontando para outra chave
        kbuf alt; for (size_t i = 0; i < idx.size; ++i) alt.push(idx.data[i]);
        auto with_key = [&](const char* nm, kbuf& o) {
            o.clear();
            const char* t = alt.data; size_t n = alt.size;
            for (size_t i = 0; i < n; ++i) {
                if (i + 9 <= n && !memcmp(t + i, "chave.key", 9)) { o.append(nm); i += 8; } else o.push(t[i]);
            }
        };
        kbuf l1, l2; with_key("errada.key", l1); with_key("curta.key", l2);
        F.add("/tv/aes/errada.m3u8", M, l1.data, l1.size);
        F.add("/tv/aes/curta.m3u8", M, l2.data, l2.size);
        const char drm[] = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://abc\",KEYFORMAT=\"com.apple.streamingkeydelivery\"\n#EXTINF:1,\nseg0.ts\n";
        F.add("/tv/drm.m3u8", M, drm, sizeof(drm) - 1);
        for (int pass = 0; pass < 2; ++pass) {
            crypto::Aes::hw_accel_enabled() = pass == 0;
            uint64_t f0 = snk.frames;
            tvp.play(S, "http://servidor.giraos.test/tv/aes/index.m3u8", "Canal cifrado");
            bool ok = run_tv([&] { return tvp.frames() >= 50 || tvp.state() == iptv::TvState::FAILED; }, 12000000) && tvp.frames() >= 50;
            printf("    [diag] AES pass=%d quadros=%llu segs=%u decif=%u chaves=%u hw=%d erro='%s'\n", pass, static_cast<unsigned long long>(tvp.frames()), tvp.segments(), tvp.decrypted_segments(), tvp.keys_loaded(), tvp.key_hardware() ? 1 : 0, tvp.error());
            CHECK(ok && tvp.segments() == 2 && tvp.decrypted_segments() == 2 && tvp.keys_loaded() == 1 && tvp.order_errors() == 0 && snk.frames - f0 > 48000,
                  pass == 0 ? "v1.10 TV HLS AES-128 (cifrado pelo OpenSSL): 2 segmentos decifrados (IV explicito e IV da sequencia), chave baixada 1 vez, video e audio (AES-NI)"
                            : "v1.10 TV HLS AES-128: mesmo canal pelo caminho de software (ARM64/ARMv7/RISC-V)");
        }
        crypto::Aes::hw_accel_enabled() = true;
        tvp.play(S, "http://servidor.giraos.test/tv/aes/errada.m3u8");
        { bool r = run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 6000000); printf("    [diag] errada: r=%d estado=%d quadros=%llu erro='%s'\n", r, static_cast<int>(tvp.state()), static_cast<unsigned long long>(tvp.frames()), tvp.error()); }
        CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 6000000) && has_c(tvp.error(), "inválido") && tvp.frames() == 0,
              "v1.10 TV HLS AES-128: chave errada detectada pelo PKCS#7 (nenhum quadro de lixo exibido)");
        tvp.play(S, "http://servidor.giraos.test/tv/aes/curta.m3u8");
        CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 6000000) && has_c(tvp.error(), "16"), "v1.10 TV HLS AES-128: chave com tamanho errado recusada");
        tvp.play(S, "http://servidor.giraos.test/tv/drm.m3u8");
        CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000) && has_c(tvp.error(), "DRM"), "v1.10 TV: DRM (SAMPLE-AES/FairPlay) recusado com mensagem clara");

        // ---- faixa de audio separada (MPEG-TS so de audio)
        F.add("/tv/alt/v/index.m3u8", M, vi.data, vi.size);
        F.add("/tv/alt/v/seg0.ts", "video/mp2t", v0.data, v0.size);
        F.add("/tv/alt/v/seg1.ts", "video/mp2t", v1.data, v1.size);
        F.add("/tv/alt/a/index.m3u8", M, ai.data, ai.size);
        F.add("/tv/alt/a/aseg0.ts", "video/mp2t", a0.data, a0.size);
        F.add("/tv/alt/a/aseg1.ts", "video/mp2t", a1.data, a1.size);
        F.add("/tv/alt/a/aseg2.ts", "video/mp2t", a2.data, a2.size);
        const char am[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Inglês\",LANGUAGE=\"en\",URI=\"naoexiste.m3u8\"\n"
                          "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Português\",LANGUAGE=\"pt\",DEFAULT=YES,URI=\"a/index.m3u8\"\n"
                          "#EXT-X-STREAM-INF:BANDWIDTH=300000,RESOLUTION=160x96,AUDIO=\"aud\"\nv/index.m3u8\n";
        F.add("/tv/alt/master.m3u8", M, am, sizeof(am) - 1);
        {
            uint64_t f0 = snk.frames;
            tvp.play(S, "http://servidor.giraos.test/tv/alt/master.m3u8", "Canal com faixa");
            bool ok = run_tv([&] { return (tvp.frames() >= 50 && snk.frames - f0 > 48000) || tvp.state() == iptv::TvState::FAILED; }, 15000000);
            printf("    [diag] alt: quadros=%llu audio=%llu asegs=%u nome='%s' codec=%s erro='%s' aerro='%s'\n", static_cast<unsigned long long>(tvp.frames()),
                   static_cast<unsigned long long>(snk.frames - f0), tvp.alt_audio_segments(), tvp.alt_audio_name(), tvp.audio_codec(), tvp.error(), tvp.alt_audio_error());
            CHECK(ok && tvp.alt_audio() && kstd::streq(tvp.alt_audio_name(), "Português") && tvp.alt_audio_segments() >= 2 && tvp.frames() >= 50 && snk.frames - f0 > 48000 &&
                  kstd::streq(tvp.audio_codec(), "AAC"),
                  "v1.10 TV HLS: #EXT-X-MEDIA TYPE=AUDIO -> faixa Português (DEFAULT) baixada em paralelo; video sem audio + audio separado tocam");
        }
        // ---- packed audio (ADTS com ID3, RFC 8216 3.4)
        {
            const uint8_t* A = reinterpret_cast<const uint8_t*>(raac.data);
            size_t half = bcast::adts_cut(A, raac.size / 2), rest = bcast::adts_cut(A + half, raac.size - half);
            kbuf p0, p1;
            packed_audio(p0, A, half, 0); packed_audio(p1, A + half, rest, 360000);
            size_t sk = iptv::id3_skip(reinterpret_cast<const uint8_t*>(p0.data), p0.size);
            CHECK(sk == 10 + 10 + 45 + 8 && bcast::sniff_audio(reinterpret_cast<const uint8_t*>(p0.data) + sk, p0.size - sk) == 2 &&
                  iptv::id3_skip(A, 64) == 0, "v1.10 packed audio: etiqueta ID3v2 (tamanho syncsafe) pulada e ADTS detectado");
            F.add("/tv/pk/p0.aac", "audio/aac", p0.data, p0.size);
            F.add("/tv/pk/p1.aac", "audio/aac", p1.data, p1.size);
            const char pa[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-PLAYLIST-TYPE:VOD\n#EXTINF:4,\np0.aac\n#EXTINF:4,\np1.aac\n#EXT-X-ENDLIST\n";
            F.add("/tv/pk/a.m3u8", M, pa, sizeof(pa) - 1);
            const char pm[] = "#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"Rádio\",DEFAULT=YES,URI=\"pk/a.m3u8\"\n"
                              "#EXT-X-STREAM-INF:BANDWIDTH=300000,AUDIO=\"a\"\nalt/v/index.m3u8\n";
            F.add("/tv/pk.m3u8", M, pm, sizeof(pm) - 1);
            uint64_t f0 = snk.frames;
            tvp.play(S, "http://servidor.giraos.test/tv/pk.m3u8");
            bool ok = run_tv([&] { return (tvp.frames() >= 50 && tvp.alt_audio_segments() >= 2 && snk.frames - f0 > 96000) || tvp.state() == iptv::TvState::FAILED; }, 15000000);
            printf("    [diag] packed: quadros=%llu audio=%llu asegs=%u aerro='%s'\n", static_cast<unsigned long long>(tvp.frames()), static_cast<unsigned long long>(snk.frames - f0), tvp.alt_audio_segments(), tvp.alt_audio_error());
            CHECK(ok && tvp.alt_audio_segments() == 2 && !tvp.alt_audio_error()[0], "v1.10 TV HLS: faixa de audio em packed audio (ADTS + ID3) toca com o video");
            // ruido no lugar do audio: video segue, erro so na faixa
            uint8_t junk[4096]; for (size_t i = 0; i < sizeof(junk); ++i) junk[i] = static_cast<uint8_t>(i * 37 + 11);
            F.add("/tv/pk/p0.aac", "audio/aac", junk, sizeof(junk));
            tvp.play(S, "http://servidor.giraos.test/tv/pk.m3u8");
            bool vk = run_tv([&] { return tvp.frames() >= 50 || tvp.state() == iptv::TvState::FAILED; }, 12000000);
            CHECK(vk && tvp.state() != iptv::TvState::FAILED && has_c(tvp.alt_audio_error(), "não suportado"), "v1.10 TV HLS: faixa de audio invalida nao derruba o video (erro so na faixa)");
            p0.release(); p1.release();
        }
        alt.release(); l1.release(); l2.release();
    }
    idx.release(); s0.release(); s1.release(); key.release(); vi.release(); v0.release(); v1.release(); ai.release(); a0.release(); a1.release(); a2.release(); raac.release();
    F.release_extra();
}

void test_v19() {
    using namespace v19;
    printf("== v1.9: radio, TV, Wi-Fi, Bluetooth, bateria ==\n");

    // ------------------------------------------------------------ 1. IcyDemux
    {
        const char* meta1 = "StreamTitle='Jo\xc3\xa3o Gilberto - Chega de Saudade';StreamUrl='';";
        const char* meta2 = "StreamTitle='It''s ok';";
        // fluxo: 3 blocos de 37 bytes de audio, metadados apos cada bloco (titulo, vazio, outro titulo)
        const uint32_t MI = 37;
        kbuf in, expect;
        uint8_t ab = 0;
        for (int blk = 0; blk < 3; ++blk) {
            for (uint32_t i = 0; i < MI; ++i) { uint8_t c = ab++; in.push(static_cast<char>(c)); expect.push(static_cast<char>(c)); }
            const char* m = blk == 0 ? meta1 : (blk == 2 ? meta2 : "");
            size_t ml = kstd::strlen(m), k = (ml + 15) / 16;
            in.push(static_cast<char>(k));
            in.append(m, ml);
            for (size_t z = ml; z < k * 16; ++z) in.push(0);
        }
        for (uint32_t i = 0; i < 10; ++i) { uint8_t c = ab++; in.push(static_cast<char>(c)); expect.push(static_cast<char>(c)); }
        bool all_ok = true; int titles_ok = 0;
        for (int mode = 0; mode < 3; ++mode) {
            bcast::IcyDemux d; d.reset(MI);
            kbuf out;
            uint32_t seed = 77 + static_cast<uint32_t>(mode);
            size_t i = 0;
            bool changed1 = false, changed2 = false;
            while (i < in.size) {
                size_t n = mode == 0 ? 1 : (mode == 1 ? in.size : 1 + lcg(seed) % 9);
                if (i + n > in.size) n = in.size - i;
                d.feed(reinterpret_cast<const uint8_t*>(in.data) + i, n, [&](const uint8_t* a, size_t k) { out.append(a, k); });
                if (d.take_changed()) { if (has_c(d.title(), "Chega de Saudade")) changed1 = true; if (kstd::streq(d.title(), "It's ok")) changed2 = true; }
                i += n;
            }
            all_ok = all_ok && out.size == expect.size && !memcmp(out.data, expect.data, out.size) && d.meta_blocks() == 2;
            if ((mode == 1 || (changed1 && changed2)) && kstd::streq(d.title(), "It's ok")) ++titles_ok;
            out.release();
        }
        CHECK(all_ok, "v19 ICY: audio sai identico com metadados partidos em qualquer byte (1 a 1, inteiro, aleatorio)");
        CHECK(titles_ok == 3, "v19 ICY: StreamTitle extraido (UTF-8, aspas '' escapadas), bloco vazio nao apaga o titulo");
        in.release(); expect.release();
    }

    // ------------------------------------------------------------ 2. Playlist
    {
        const char m3u[] = "\xEF\xBB\xBF#EXTM3U x-tvg-url=\"http://epg/guia.xml\"\r\n"
                           "#EXTINF:-1 tvg-id=\"Globo.br\" tvg-logo=\"http://logo/g.png\" group-title=\"Abertos\",TV Globo, SP\r\n"
                           "#EXTVLCOPT:http-user-agent=Mozilla\r\n"
                           "canais/globo.m3u8\r\n"
                           "#EXTINF:-1 group-title=\"Not\xc3\xad" "cias\",CNN Brasil\r\n"
                           "/cnn/index.m3u8?token=1\r\n"
                           "#EXTINF:-1 group-title=\"Abertos\",SBT\r\n"
                           "https://cdn.exemplo.com/sbt.m3u8\r\n"
                           "#EXTINF:-1,Canal RTMP\r\n"
                           "rtmp://ao.vivo/canal\r\n"
                           "   \r\n"
                           "http://sem.nome/radio.mp3\n";
        bcast::Playlist pl;
        bool ok = pl.parse(m3u, sizeof(m3u) - 1, "http://servidor.tv/listas/br.m3u");
        CHECK(ok && pl.kind() == bcast::ListKind::M3U && pl.count() == 4 && pl.skipped() == 1,
              "v19 M3U: BOM + CRLF + diretivas ignoradas; rtmp:// contado como ignorado");
        CHECK(pl.count() == 4 && kstd::streq(pl.at(0).url, "http://servidor.tv/listas/canais/globo.m3u8") &&
              kstd::streq(pl.at(1).url, "http://servidor.tv/cnn/index.m3u8?token=1") && kstd::streq(pl.at(2).url, "https://cdn.exemplo.com/sbt.m3u8"),
              "v19 M3U: URLs relativas, absolutas de raiz e com consulta resolvidas pela base (RFC 3986)");
        CHECK(pl.count() == 4 && kstd::streq(pl.at(0).name, "TV Globo, SP") && kstd::streq(pl.at(0).tvg_id, "Globo.br") &&
              kstd::streq(pl.at(0).logo, "http://logo/g.png") && kstd::streq(pl.at(0).group, "Abertos") && kstd::streq(pl.at(1).group, "Not\xc3\xad" "cias") &&
              kstd::streq(pl.at(3).name, "radio.mp3"),
              "v19 M3U: atributos tvg-id/tvg-logo/group-title, virgula dentro do nome, nome pelo arquivo quando falta");
        const char* g[8];
        CHECK(pl.groups(g, 8) == 2 && kstd::streq(g[0], "Abertos") && kstd::streq(g[1], "Not\xc3\xad" "cias"), "v19 M3U: grupos distintos na ordem de aparicao");
        pl.release();

        const char pls[] = "[playlist]\nNumberOfEntries=3\nTitle2=Segunda\nFile2=http://r.br:8000/b\nFile1=/a.mp3\nTitle1=Primeira\nFile3=ftp://x/c\nLength1=-1\nVersion=2\n";
        ok = pl.parse(pls, sizeof(pls) - 1, "http://r.br/dir/lista.pls");
        CHECK(ok && pl.kind() == bcast::ListKind::PLS && pl.count() == 2 && kstd::streq(pl.at(0).url, "http://r.br/a.mp3") && kstd::streq(pl.at(0).name, "Primeira") &&
              kstd::streq(pl.at(1).url, "http://r.br:8000/b") && kstd::streq(pl.at(1).name, "Segunda") && pl.skipped() == 1,
              "v19 PLS: FileN/TitleN em qualquer ordem, ordenados pelo indice, ftp:// ignorado");
        pl.release();

        const char master[] = "#EXTM3U\n#EXT-X-VERSION:4\n"
                              "#EXT-X-STREAM-INF:BANDWIDTH=800000,RESOLUTION=640x360,CODECS=\"avc1.4d401e,mp4a.40.2\"\nbaixo/index.m3u8\n"
                              "#EXT-X-STREAM-INF:PROGRAM-ID=1,BANDWIDTH=2500000,RESOLUTION=1280x720\nmedio/index.m3u8\n"
                              "#EXT-X-STREAM-INF:BANDWIDTH=6000000,RESOLUTION=1920x1080,NAME=\"Full HD\"\nalto/index.m3u8\n";
        ok = pl.parse(master, sizeof(master) - 1, "https://cdn.tv/canal/master.m3u8");
        CHECK(ok && pl.kind() == bcast::ListKind::HLS_MASTER && pl.count() == 3 && pl.at(1).bandwidth == 2500000 && pl.at(1).width == 1280 &&
              pl.at(1).height == 720 && pl.at(0).is_variant && kstd::streq(pl.at(1).name, "720p") && kstd::streq(pl.at(2).name, "Full HD") &&
              kstd::streq(pl.at(2).url, "https://cdn.tv/canal/alto/index.m3u8"),
              "v19 HLS mestra: BANDWIDTH/RESOLUTION/NAME (com virgula dentro de CODECS entre aspas)");
        CHECK(pl.best_variant(3000000) == 1 && pl.best_variant(0) == 2 && pl.best_variant(100000) == 0,
              "v19 HLS mestra: melhor variante <= banda (3 Mbit/s -> 720p; sem limite -> 1080p; nenhuma cabe -> a menor)");
        pl.release();

        const char media[] = "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:1234\n"
                             "#EXTINF:5.005,\nseg1234.ts\n#EXTINF:6.0,\nseg1235.ts\n#EXT-X-ENDLIST\n";
        ok = pl.parse(media, sizeof(media) - 1, "https://cdn.tv/canal/medio/index.m3u8");
        CHECK(ok && pl.kind() == bcast::ListKind::HLS_MEDIA && pl.media_sequence() == 1234 && pl.target_duration_s() == 6 && pl.ended() &&
              pl.count() == 2 && pl.at(0).duration_ms == 5005 && kstd::streq(pl.at(1).url, "https://cdn.tv/canal/medio/seg1235.ts") && !pl.encrypted(),
              "v19 HLS midia: MEDIA-SEQUENCE, TARGETDURATION, EXTINF fracionario (ms) e ENDLIST");
        pl.release();
        const char crypt[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=AES-128,URI=\"k.key\"\n#EXTINF:4,\na.ts\n";
        const char nokey[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-KEY:METHOD=NONE\n#EXTINF:4,\na.ts\n";
        const char fmp4[] = "#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:4,\na.m4s\n";
        bool c1 = pl.parse(crypt, sizeof(crypt) - 1, "http://h/x.m3u8") && pl.encrypted(); pl.release();
        bool c2 = pl.parse(nokey, sizeof(nokey) - 1, "http://h/x.m3u8") && !pl.encrypted(); pl.release();
        bool c3 = pl.parse(fmp4, sizeof(fmp4) - 1, "http://h/x.m3u8") && pl.fmp4(); pl.release();
        CHECK(c1 && c2 && c3, "v19 HLS: AES-128 e fMP4 (#EXT-X-MAP) identificados; METHOD=NONE aceito");

        // limite de entradas + fuzzing
        kbuf big;
        big.append("#EXTM3U\n");
        for (int i = 0; i < 600; ++i) { big.append("#EXTINF:-1,C\nhttp://h/"); big.append_u64(static_cast<uint64_t>(i)); big.append(".ts\n"); }
        ok = pl.parse(big.data, big.size, "http://h/");
        CHECK(ok && pl.count() == bcast::Playlist::MAX && pl.skipped() == 600 - bcast::Playlist::MAX, "v19 Playlist: 600 entradas -> 512 guardadas, excesso contado");
        pl.release();
        uint32_t seed = 4242;
        bool fuzz_ok = true;
        for (int it = 0; it < 3000 && fuzz_ok; ++it) {
            const char* src = it % 3 == 0 ? m3u : (it % 3 == 1 ? master : pls);
            size_t L = it % 3 == 0 ? sizeof(m3u) - 1 : (it % 3 == 1 ? sizeof(master) - 1 : sizeof(pls) - 1);
            char buf[1200];
            memcpy(buf, src, L);
            int muts = 1 + static_cast<int>(lcg(seed) % 12);
            for (int m = 0; m < muts; ++m) buf[lcg(seed) % L] = static_cast<char>(lcg(seed));
            size_t cut = L - lcg(seed) % (L / 2);
            pl.parse(buf, cut, it % 5 ? "http://h/a/b.m3u" : "");
            for (int k = 0; k < pl.count(); ++k) fuzz_ok = fuzz_ok && kstd::strlen(pl.at(k).url) < sizeof(pl.at(k).url) && pl.at(k).url[0] == 'h';
            pl.release();
        }
        CHECK(fuzz_ok && kheap().check(), "v19 Playlist: 3000 listas mutadas sem falha de memoria, URLs sempre http(s)");
        big.release();
    }

    // ------------------------------------------------------------ 3. CRC-32/MPEG-2 + demux sintetico
    {
        const char* v = "123456789";
        CHECK(bcast::crc32_mpeg2(reinterpret_cast<const uint8_t*>(v), 9) == 0x0376E6E7u, "v19 CRC-32/MPEG-2: vetor de verificacao 0x0376E6E7");
        uint8_t sec[64];
        const uint8_t body[] = {0x00, 0x01, 0xF0, 0x00};
        size_t n = psi_section(sec, 0, 1, body, sizeof(body));
        CHECK(bcast::crc32_mpeg2(sec + 1, n - 1) == 0, "v19 CRC-32/MPEG-2: secao com CRC anexado da resto 0 (propriedade do polinomio)");

        // PES sintetico: 5 quadros "AU" com PTS crescentes (conteudo ES arbitrario)
        kbuf ts;
        ts_pat_pmt(ts, 0x1B, 0x0F);
        uint8_t ccv = 0, cca = 0;
        uint8_t es[600];
        for (int i = 0; i < 600; ++i) es[i] = static_cast<uint8_t>(i * 7);
        for (int f = 0; f < 5; ++f) {
            ts_pes(ts, 0x100, ccv, 0xE0, 900000 + f * 3600, es, 400 + static_cast<size_t>(f) * 30);
            ts_pes(ts, 0x101, cca, 0xC0, 900000 + f * 1920, es, 100);
        }
        bcast::TsDemux d;
        int64_t pts[16]; size_t lens[16]; int nv = 0, na = 0;
        auto sink = [&](bcast::EsKind k, const uint8_t* p, size_t len, int64_t t) {
            if (k == bcast::EsKind::H264 && nv < 16) { pts[nv] = t; lens[nv] = len; ++nv; (void)p; }
            if (k == bcast::EsKind::AAC_ADTS) ++na;
        };
        for (size_t i = 0; i < ts.size; ++i) d.feed(reinterpret_cast<const uint8_t*>(ts.data) + i, 1, sink);   // 1 byte por vez
        d.flush(sink);
        bool pts_ok = nv == 5;
        for (int f = 0; f < nv; ++f) pts_ok = pts_ok && pts[f] == 900000 + f * 3600 && lens[f] == 400 + static_cast<size_t>(f) * 30;
        CHECK(pts_ok && na == 5 && d.stats().video_pid == 0x100 && d.stats().audio_pid == 0x101 && d.stats().pmt_pid == 0x1000 &&
              d.stats().cc_errors == 0 && d.stats().sync_lost == 0, "v19 TS: PAT->PMT->PES byte a byte, PTS de 33 bits exato, tamanhos exatos");

        // perda de pacote -> CC detectado e a unidade descartada; lixo entre pacotes -> ressincroniza
        kbuf bad;
        bad.append(ts.data, 188 * 3);                     // PAT, PMT, 1o pacote do 1o PES de video
        bad.append(ts.data + 188 * 4, ts.size - 188 * 4);  // pula 1 pacote
        bad.append("\x12\x34\x47\x00", 4);                 // lixo no fim
        d.reset(); nv = 0; na = 0;
        d.feed(reinterpret_cast<const uint8_t*>(bad.data), bad.size, sink);
        d.flush(sink);
        CHECK(d.stats().cc_errors >= 1 && nv == 4, "v19 TS: pacote perdido detectado pelo continuity_counter; unidade partida descartada");
        kbuf junk;
        junk.append(ts.data, 188 * 2); junk.append("lixo!", 5); junk.append(ts.data + 188 * 2, ts.size - 188 * 2);
        d.reset(); nv = 0;
        d.feed(reinterpret_cast<const uint8_t*>(junk.data), junk.size, sink); d.flush(sink);
        CHECK(d.stats().sync_lost >= 1 && nv == 5, "v19 TS: 5 bytes de lixo -> sincronismo 0x47 reencontrado sem perder quadros");
        // descontinuidade anunciada: CC recomeca sem erro
        kbuf disc;
        ts_pat_pmt(disc, 0x1B, 0x0F);
        uint8_t c2 = 0;
        ts_pes(disc, 0x100, c2, 0xE0, 1000, es, 100);
        uint8_t pes2[120] = {0, 0, 1, 0xE0, 0, 0, 0x80, 0x80, 5, 0x21, 0, 0x01, 0, 0x01};
        ts_packet(disc, 0x100, true, 9, pes2, sizeof(pes2), true);   // CC salta para 9 com discontinuity_indicator
        d.reset(); nv = 0;
        d.feed(reinterpret_cast<const uint8_t*>(disc.data), disc.size, sink); d.flush(sink);
        CHECK(d.stats().discontinuities == 1 && d.stats().cc_errors == 0 && nv == 2, "v19 TS: discontinuity_indicator aceita o salto do CC");
        // PMT com CRC errado ignorada; HEVC identificado
        kbuf hevc;
        ts_pat_pmt(hevc, 0x1B, 0x0F, 0, true);
        d.reset();
        d.feed(reinterpret_cast<const uint8_t*>(hevc.data), hevc.size, sink);
        CHECK(d.stats().crc_errors == 1 && d.stats().video_pid == 0, "v19 TS: PMT com CRC errado recusada");
        hevc.clear();
        ts_pat_pmt(hevc, 0x24, 0x81);
        d.reset();
        d.feed(reinterpret_cast<const uint8_t*>(hevc.data), hevc.size, sink);
        CHECK(d.stats().video == bcast::EsKind::NONE && d.stats().other_video == 0x24 && d.stats().other_audio == 0x81 &&
              kstd::streq(bcast::ts_type_name(0x24), "H.265/HEVC"), "v19 TS: HEVC e AC-3 reconhecidos como nao suportados (mensagem clara)");
        // fuzz do demux
        uint32_t seed = 99;
        for (int it = 0; it < 400; ++it) {
            kbuf f; f.append(ts.data, ts.size);
            for (int m = 0; m < 20; ++m) f.data[lcg(seed) % f.size] = static_cast<char>(lcg(seed));
            d.reset();
            size_t i = 0;
            while (i < f.size) { size_t k = 1 + lcg(seed) % 400; if (i + k > f.size) k = f.size - i; d.feed(reinterpret_cast<const uint8_t*>(f.data) + i, k, sink); i += k; }
            d.flush(sink);
            f.release();
        }
        CHECK(kheap().check(), "v19 TS: 400 fluxos mutados sem falha de memoria");
        d.release(); ts.release(); bad.release(); junk.release(); disc.release(); hevc.release();
    }

    // ------------------------------------------------------------ 4. TV: TS real (ffmpeg)
    static iptv::TvPlayer tvp;
    {
        kbuf ts, tsb, tsm, info, infob;
        bool have = host_read("v19/tv.ts", ts) && host_read("v19/tv_b.ts", tsb) && host_read("v19/tv_mp3.ts", tsm) && host_read("v19/tv.info", info) && host_read("v19/tv_b.info", infob);
        info.push(0); infob.push(0);
        int64_t want = 0, wantb = 0;
        if (have) { while (info.size && (info.data[info.size - 2] == '\n' || info.data[info.size - 2] == '\r')) { info.data[info.size - 2] = 0; --info.size; }
                    while (infob.size && (infob.data[infob.size - 2] == '\n' || infob.data[infob.size - 2] == '\r')) { infob.data[infob.size - 2] = 0; --infob.size; }
                    kstd::parse_i64(info.data, want); kstd::parse_i64(infob.data, wantb); }
        CHECK(have && want == 50 && wantb == 50, "v19 TV: fixtures do ffmpeg presentes (2 s a 25 q/s)");
        if (have) {
            CaptureSink snk;
            tvp.set_sink(&snk);
            net::Stack& s = net::stack();
            tvp.stop(s);
            // em pedacos de 1000 bytes (nao alinhados a 188)
            for (size_t i = 0; i < ts.size; i += 1000) tvp.feed_ts(reinterpret_cast<const uint8_t*>(ts.data) + i, kstd::min_u64(1000, ts.size - i));
            tvp.flush_ts();
            tvp.drain_for_test();
            CHECK(tvp.frames() == static_cast<uint64_t>(want) && tvp.frame_w() == 160 && tvp.frame_h() == 96 && tvp.has_frame() && tvp.order_errors() == 0 &&
                  tvp.ts_stats().cc_errors == 0 && tvp.ts_stats().video == bcast::EsKind::H264 && tvp.ts_stats().audio == bcast::EsKind::AAC_ADTS,
                  "v19 TV: TS H.264+AAC do ffmpeg -> 50 quadros 160x96, sem erro de CC");
            // testsrc: canto superior esquerdo e branco/cinza claro? confere que nao e preto puro
            const uint32_t* px = tvp.frame();
            uint32_t nonblack = 0;
            for (int i = 0; i < 160 * 96; ++i) if ((px[i] & 0xFFFFFF) > 0x202020) ++nonblack;
            CHECK(nonblack > 160 * 96 / 2, "v19 TV: quadro decodificado tem imagem (testsrc colorido, nao preto)");
            CHECK(kstd::streq(tvp.audio_codec(), "AAC") && tvp.audio_blocks_queued() >= 1, "v19 TV: audio AAC enfileirado em blocos alinhados a quadros ADTS");
            // ADTS: o corte acontece exatamente no fim de um quadro
            {
                kbuf aac; host_read("aac/tom96.aac", aac);
                size_t cut = aac.size ? iptv::TvPlayer::adts_cut(reinterpret_cast<const uint8_t*>(aac.data), aac.size - 100) : 0;
                bool ok = cut > 0 && cut <= aac.size - 100 && static_cast<uint8_t>(aac.data[cut]) == 0xFF && (static_cast<uint8_t>(aac.data[cut + 1]) & 0xF6) == 0xF0;
                CHECK(ok && iptv::TvPlayer::adts_cut(reinterpret_cast<const uint8_t*>(aac.data), 6) == 0, "v19 TV: adts_cut para no ultimo quadro ADTS completo");
                aac.release();
            }
            // audio do canal decodificado pela saida (reamostrado a 48 kHz)
            uint64_t f0 = snk.frames;
            for (int k = 0; k < 40; ++k) tvp.pump_audio_for_test();
            CHECK(snk.frames > f0 && snk.frames >= 48000 / 2, "v19 TV: audio AAC do canal chega a saida de 48 kHz");

            // quadros B (b-pyramid): ordem de exibicao por PTS
            tvp.stop(s);
            for (size_t i = 0; i < tsb.size; i += 4096) tvp.feed_ts(reinterpret_cast<const uint8_t*>(tsb.data) + i, kstd::min_u64(4096, tsb.size - i));
            tvp.flush_ts();
            tvp.drain_for_test();
            CHECK(tvp.frames() == static_cast<uint64_t>(wantb) && tvp.order_errors() == 0, "v19 TV: com quadros B, 50 quadros exibidos em ordem crescente de PTS (fila de reordenacao)");
            // MP3 dentro do TS
            tvp.stop(s);
            tvp.feed_ts(reinterpret_cast<const uint8_t*>(tsm.data), tsm.size);
            tvp.flush_ts();
            tvp.drain_for_test();
            snk.frames = 0;
            for (int k = 0; k < 40; ++k) tvp.pump_audio_for_test();
            CHECK(tvp.frames() == static_cast<uint64_t>(want) && kstd::streq(tvp.audio_codec(), "MP3") && snk.frames > 0, "v19 TV: TS com audio MP3 (stream_type 0x03/0x04) toca");
            tvp.stop(s);
            tvp.set_sink(nullptr);
        }
        ts.release(); tsb.release(); tsm.release(); info.release(); infob.release();
    }

    // ------------------------------------------------------------ 5. MP3 continuo
    {
        kbuf mp3;
        if (host_read("v19/radio.mp3", mp3)) {
            audio::Mp3Decoder whole, st;
            bool o1 = whole.open(reinterpret_cast<const uint8_t*>(mp3.data), mp3.size);
            bool o2 = st.open_stream();
            kbuf a, b;
            int16_t tmp[2304];
            for (;;) { int n = whole.decode(tmp, 1152); if (n <= 0) break; a.append(tmp, static_cast<size_t>(n) * 4); }
            // alimenta em pedacos irregulares (1..700 bytes), decodificando no meio
            uint32_t seed = 5;
            size_t i = 0;
            while (i < mp3.size) {
                size_t k = 1 + lcg(seed) % 700;
                if (i + k > mp3.size) k = mp3.size - i;
                size_t took = st.stream_feed(reinterpret_cast<const uint8_t*>(mp3.data) + i, k);
                i += took;
                for (;;) { int n = st.decode(tmp, 1152); if (n <= 0) break; b.append(tmp, static_cast<size_t>(n) * 4); }
            }
            for (;;) { int n = st.decode(tmp, 1152); if (n <= 0) break; b.append(tmp, static_cast<size_t>(n) * 4); }
            // o ultimo quadro do fluxo so sai quando o proximo cabecalho chega (ou no fim do arquivo)
            size_t cmp = kstd::min_u64(a.size, b.size);
            bool same = o1 && o2 && cmp > 44100 * 4 * 7 && !memcmp(a.data, b.data, cmp) && a.size - cmp <= 1152 * 4;
            CHECK(same && st.stream_dropped() == 0 && st.rate() == 44100 && st.channels() == 2,
                  "v19 MP3 continuo: decodificacao em pedacos aleatorios == arquivo inteiro (amostra por amostra)");
            // com lixo no meio (metadado mal removido): ressincroniza e continua
            audio::Mp3Decoder g;
            g.open_stream();
            g.stream_feed(reinterpret_cast<const uint8_t*>(mp3.data), 20000);
            uint8_t junk[333]; uint32_t sj = 1; for (auto& j : junk) j = static_cast<uint8_t>(lcg(sj));
            g.stream_feed(junk, sizeof(junk));
            g.stream_feed(reinterpret_cast<const uint8_t*>(mp3.data) + 20000, 40000);
            int total = 0;
            for (;;) { int n = g.decode(tmp, 1152); if (n <= 0) break; total += n; }
            CHECK(total > 1152 * 40 && g.stream_dropped() >= 1, "v19 MP3 continuo: lixo no meio do fluxo descartado, decodificacao segue");
            // falso sincronismo: dados aleatorios nao sincronizam (exige 3 cabecalhos coerentes)
            audio::Mp3Decoder r;
            r.open_stream();
            uint8_t rnd[8192]; uint32_t sr = 31337;
            int synced = 0;
            for (int rep = 0; rep < 12; ++rep) {
                for (auto& x : rnd) x = static_cast<uint8_t>(lcg(sr));
                r.stream_feed(rnd, sizeof(rnd));
                while (r.decode(tmp, 1152) > 0) {}
                if (r.stream_synced()) ++synced;
            }
            CHECK(synced == 0, "v19 MP3 continuo: 96 KiB aleatorios nao produzem falso sincronismo");
            whole.release(); st.release(); g.release(); r.release(); a.release(); b.release();
        }
        mp3.release();
    }

    // ------------------------------------------------------------ 6. Reamostrador Q32
    {
        struct Case { uint32_t rate, ch; };
        const Case cs[] = {{44100, 2}, {96000, 2}, {8000, 1}, {48000, 2}};
        bool all = true; char why[96] = "";
        for (const Case& c : cs) {
            RampDecoder dec(c.rate, c.ch, 20000);
            CaptureSink snk;
            audio::Resampler rs;
            bool starved = false;
            uint32_t seed = c.rate;
            for (int it = 0; it < 4000 && !starved; ++it) { snk.set_room(1 + lcg(seed) % 3000); rs.pump(dec, snk, 100, starved); }
            const int16_t* o = snk.s16();
            double ratio = static_cast<double>(c.rate) / 48000.0;
            uint64_t n = snk.frames;
            uint64_t expect = static_cast<uint64_t>((20000 - 1) / ratio);
            bool ok = n + 2 >= expect && n <= expect + 2;
            for (uint64_t k = 0; k < n && ok; ++k) {
                double x = static_cast<double>(k) * ratio;          // posicao exata na rampa
                double l = o[k * 2], r = o[k * 2 + 1];
                ok = l > x - 1.01 && l < x + 1.01 && (c.ch == 1 ? r == l : (r > -x - 1.01 && r < -x + 1.01));
                if (!ok) { kstd::strcpy_safe(why, "erro na amostra ", sizeof(why)); kstd::cat_u64(why, k, sizeof(why)); }
            }
            if (!ok) { all = false; printf("  reamostrador %u Hz: %s (n=%llu esperado~%llu)\n", c.rate, why, static_cast<unsigned long long>(n), static_cast<unsigned long long>(expect)); }
        }
        CHECK(all, "v19 Reamostrador: rampa interpolada com erro <= 1 LSB em todas as fronteiras (44,1/96/8/48 kHz -> 48 kHz, saida em pedacos aleatorios)");
    }

    // ------------------------------------------------------------ 7/8. Radio e TV pela rede (roteador virtual)
    static vnet::Bench B;
    static net::Stack S;
    static Files F;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x19};
    vnet::Router& R = B.dev.router;
    B.init(&net_clock, mac);
    S.attach(&B.nic);
    net_until(S, [&] { return S.up(); }, 200000);
    R.file_route = &Files::route;
    R.file_route_ctx = &F;
    {
        kbuf mp3;
        host_read("v19/radio.mp3", mp3);
        // fluxo ICY: metaint 8192, titulo muda no 3o bloco
        const uint32_t MI = 8192;
        F.radio.clear();
        F.radio.append("ICY 200 OK\r\nicy-notice1: <BR>Servidor de teste<BR>\r\nicy-name: R\xc3\xa1" "dio Teste GiraOS\r\nicy-genre: MPB\r\n"
                       "icy-br: 128\r\nicy-metaint: 8192\r\nContent-Type: audio/mpeg\r\n\r\n");
        size_t off = 0; int blk = 0;
        while (off < mp3.size) {
            size_t k = kstd::min_u64(MI, mp3.size - off);
            F.radio.append(mp3.data + off, k);
            off += k;
            if (k < MI) break;
            const char* m = blk == 0 ? "StreamTitle='Tom Jobim - Wave';" : (blk == 2 ? "StreamTitle='Elis Regina - Como Nossos Pais';" : "");
            size_t ml = kstd::strlen(m), nb = (ml + 15) / 16;
            F.radio.push(static_cast<char>(nb)); F.radio.append(m, ml);
            for (size_t z = ml; z < nb * 16; ++z) F.radio.push(0);
            ++blk;
        }
        const char pls[] = "[playlist]\nFile1=http://servidor.giraos.test/radio\nTitle1=Esta\xc3\xa7\xc3\xa3o PLS\nNumberOfEntries=1\n";
        Files::http(F.pls, "audio/x-scpls", pls, sizeof(pls) - 1);
        const char m3u[] = "#EXTM3U\n#EXTINF:-1,Esta\xc3\xa7\xc3\xa3o M3U\n../radio\n";
        Files::http(F.m3u, "audio/x-mpegurl", m3u, sizeof(m3u) - 1);
        Files::http(F.noext, "audio/x-mpegurl", m3u, sizeof(m3u) - 1);
        Files::http(F.ogg, "application/ogg", "OggS", 4);

        CaptureSink snk;
        snk.set_keep(false);
        audio::RadioPlayer rp;
        rp.set_sink(&snk);
        rp.set_volume(100);
        auto run_until = [&](auto cond, uint64_t max_us) { return net_until(S, [&] { rp.poll(S, host_now_us()); return cond(); }, max_us, 500); };

        rp.play(S, "http://servidor.giraos.test/radio");
        bool playing = run_until([&] { return rp.state() == audio::RadioState::PLAYING; }, 8000000);
        CHECK(playing && rp.sample_rate() == 44100 && rp.channels() == 2 && rp.bitrate() == 128 && kstd::streq(rp.station(), "R\xc3\xa1" "dio Teste GiraOS") &&
              kstd::streq(rp.genre(), "MPB"), "v19 Radio: ICY 200 OK + icy-name/genre/br; pre-buffer de 64 KiB e toca a 44,1 kHz estereo");
        run_until([&] { return rp.metadata_blocks() >= 2 && snk.frames > 48000; }, 8000000);
        printf("    [diag] titulo='%s' blocos=%u descartados=%llu quadros=%llu\n", rp.title(), static_cast<unsigned>(rp.metadata_blocks()), static_cast<unsigned long long>(rp.dropped_bytes()), static_cast<unsigned long long>(snk.frames));
        CHECK(has_c(rp.title(), "Como Nossos Pais") && rp.metadata_blocks() >= 2 && rp.dropped_bytes() == 0,
              "v19 Radio: titulo do StreamTitle atualizado; metadados removidos sem nenhum byte descartado pelo decoder");
        // gravacao enquanto toca
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        int dir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/M\xc3\xbasicas");
        CHECK(rp.start_recording(&fs, dir, "radio_1.mp3"), "v19 Radio: gravacao iniciada");
        run_until([&] { return rp.recorded_bytes() > 20000; }, 4000000);
        int nd = rp.finish_recording();
        bool rec_ok = nd >= 0 && fs.node(nd).size_bytes > 20000;
        if (rec_ok) {
            const char* c = fs.node(nd).content;
            for (size_t i = 0; i + 11 < fs.node(nd).size_bytes && rec_ok; ++i) if (!memcmp(c + i, "StreamTitle", 11)) rec_ok = false;
            audio::Mp3Decoder chk;
            rec_ok = rec_ok && chk.open(reinterpret_cast<const uint8_t*>(c), fs.node(nd).size_bytes);
            int16_t tmp[2304]; int tot = 0;
            for (;;) { int n = chk.decode(tmp, 1152); if (n <= 0) break; tot += n; }
            rec_ok = rec_ok && tot > 1152 * 10;
            chk.release();
        }
        CHECK(rec_ok, "v19 Radio: gravacao salva MP3 puro (sem metadados ICY) e tocavel");
        // fim da transmissao -> reconexao automatica (1 s)
        uint32_t req0 = F.radio_requests;
        run_until([&] { return rp.retries() >= 1 && F.radio_requests > req0; }, 30000000);
        CHECK(rp.retries() >= 1 && F.radio_requests > req0, "v19 Radio: estacao encerrou -> reconecta sozinha (espera 1/2/4 s)");
        rp.stop(S);
        CHECK(rp.state() == audio::RadioState::STOPPED, "v19 Radio: parar");

        rp.play(S, "http://servidor.giraos.test/radio.pls");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::PLAYING; }, 8000000) && kstd::streq(rp.station(), "Esta\xc3\xa7\xc3\xa3o PLS") &&
              kstd::streq(rp.stream_url(), "http://servidor.giraos.test/radio"), "v19 Radio: lista .pls resolvida e tocada (nome da lista)");
        rp.play(S, "http://servidor.giraos.test/lista/radio.m3u");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::PLAYING; }, 8000000) && kstd::streq(rp.station(), "Esta\xc3\xa7\xc3\xa3o M3U"),
              "v19 Radio: lista .m3u com URL relativa (../radio) resolvida");
        rp.play(S, "http://servidor.giraos.test/radio-sem-extensao");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::PLAYING; }, 8000000), "v19 Radio: URL sem extensao com Content-Type audio/x-mpegurl tratada como lista");
        rp.play(S, "http://servidor.giraos.test/radio-ogg");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::FAILED; }, 4000000) && has_c(rp.error(), "application/ogg"),
              "v19 Radio: formato nao suportado recusado com mensagem");
        rp.play(S, "http://servidor.giraos.test/naoexiste");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::FAILED; }, 4000000) && has_c(rp.error(), "404"), "v19 Radio: HTTP 404 informado");
        rp.play(S, "http://naoexiste.giraos.test/radio");
        CHECK(run_until([&] { return rp.state() == audio::RadioState::FAILED; }, 40000000) && rp.retries() == audio::RadioPlayer::MAX_RETRIES,
              "v19 Radio: servidor inexistente -> 3 tentativas e falha");
        CHECK(audio::RadioPlayer::looks_like_list("http://a/b.M3U8?x=1") && audio::RadioPlayer::looks_like_list("http://a/b.pls") &&
              !audio::RadioPlayer::looks_like_list("http://a/stream.mp3") && !audio::RadioPlayer::looks_like_list("http://a/live?f=.pls"),
              "v19 Radio: deteccao de lista pela extensao (ignora consulta)");
        rp.stop(S);
        mp3.release();

        // ---------------------------------------------------- AAC (ADTS) no radio
        kbuf aacf;
        if (host_read("v19/radio.aac", aacf)) {
            const uint8_t* A = reinterpret_cast<const uint8_t*>(aacf.data);
            // 1) emenda de blocos: open_next preserva a sobreposicao MDCT -> PCM identico ao arquivo inteiro
            auto decode_all = [](audio::AacDecoder& d, kbuf& out) { int16_t t[2048 * 2]; for (;;) { int n = d.decode(t, 1024); if (n <= 0) break; out.append(t, static_cast<size_t>(n) * 4); } };
            kbuf ref, cont, plain;
            audio::AacDecoder d0; bool o0 = d0.open(A, aacf.size); if (o0) decode_all(d0, ref); d0.release();
            audio::AacDecoder d1, d2;
            size_t off = 0; int blocks = 0;
            while (off < aacf.size) {
                size_t lim = kstd::min_u64(aacf.size - off, 7000 + static_cast<size_t>(blocks) * 1311);
                size_t cut = bcast::adts_cut(A + off, lim);
                if (!cut) cut = aacf.size - off;
                bool ok1 = blocks == 0 ? d1.open(A + off, cut) : d1.open_next(A + off, cut);
                bool ok2 = d2.open(A + off, cut);
                if (ok1) decode_all(d1, cont);
                if (ok2) decode_all(d2, plain);
                off += cut; ++blocks;
            }
            size_t diff_cont = 0, diff_plain = 0;
            size_t ns = kstd::min_u64(ref.size, kstd::min_u64(cont.size, plain.size)) / 2;
            const int16_t* r16 = reinterpret_cast<const int16_t*>(ref.data); const int16_t* c16 = reinterpret_cast<const int16_t*>(cont.data); const int16_t* p16 = reinterpret_cast<const int16_t*>(plain.data);
            for (size_t i = 0; i < ns; ++i) { if (r16[i] != c16[i]) ++diff_cont; if (r16[i] != p16[i]) ++diff_plain; }
            printf("    [diag] AAC emenda: blocos=%d amostras=%zu diferencas open_next=%zu open=%zu continuados=%u\n", blocks, ns, diff_cont, diff_plain, d1.continued_blocks());
            CHECK(o0 && blocks >= 10 && ref.size == cont.size && diff_cont == 0 && d1.continued_blocks() == static_cast<uint32_t>(blocks - 1),
                  "v19 AAC: blocos emendados com open_next = PCM identico bit a bit ao arquivo inteiro");
            CHECK(diff_plain > 0, "v19 AAC: sem preservar a sobreposicao (open a cada bloco) a emenda diverge (prova do defeito antigo)");
            d1.release(); d2.release(); ref.release(); cont.release(); plain.release();

            // 2) radio AAC por ICY (Content-Type audio/aac) e por deteccao de bytes (octet-stream)
            auto icy_wrap = [&](kbuf& o, const char* ctype) {
                o.clear();
                o.append("ICY 200 OK\r\nicy-name: R\xc3\xa1" "dio AAC\r\nicy-metaint: 4096\r\nContent-Type: "); o.append(ctype); o.append("\r\n\r\n");
                size_t q = 0; int b = 0;
                while (q < aacf.size) {
                    size_t k = kstd::min_u64(4096, aacf.size - q);
                    o.append(aacf.data + q, k); q += k;
                    if (k < 4096) break;
                    const char* m = b == 1 ? "StreamTitle='Caetano Veloso - Sampa';" : "";
                    size_t ml = kstd::strlen(m), nb = (ml + 15) / 16;
                    o.push(static_cast<char>(nb)); o.append(m, ml);
                    for (size_t z = ml; z < nb * 16; ++z) o.push(0);
                    ++b;
                }
            };
            icy_wrap(F.radio_aac, "audio/aacp");
            icy_wrap(F.radio_octet, "application/octet-stream");
            snk.frames = 0;
            rp.play(S, "http://servidor.giraos.test/radio-aac");
            bool pa = run_until([&] { return rp.state() == audio::RadioState::PLAYING && snk.frames > 96000; }, 12000000);
            printf("    [diag] radio AAC: estado=%d codec=%s taxa=%u canais=%u quadros=%llu continuados=%u erro='%s'\n", static_cast<int>(rp.state()), rp.codec(), rp.sample_rate(), rp.channels(),
                   static_cast<unsigned long long>(snk.frames), rp.aac_continued_blocks(), rp.error());
            CHECK(pa && kstd::streq(rp.codec(), "AAC") && rp.sample_rate() == 44100 && rp.channels() == 2 && rp.aac_continued_blocks() >= 1 && has_c(rp.title(), "Sampa"),
                  "v19 Radio AAC: audio/aacp toca (44,1 kHz estereo, blocos emendados, titulo ICY)");
            int rdir = fs.mkdirs(OmniFS::ROOT, "/usuarios/admin/M\xc3\xbasicas");
            rp.start_recording(&fs, rdir, "radio_2.mp3");
            run_until([&] { return rp.recorded_bytes() > 16000; }, 4000000);
            int rn = rp.finish_recording();
            bool aac_rec = rn >= 0 && kstd::streq(fs.node(rn).name, "radio_2.aac");
            if (aac_rec) { audio::AacDecoder chk; aac_rec = chk.open(reinterpret_cast<const uint8_t*>(fs.node(rn).content), fs.node(rn).size_bytes); chk.release(); }
            CHECK(aac_rec, "v19 Radio AAC: gravacao vira .aac (ADTS puro, tocavel)");
            snk.frames = 0;
            rp.play(S, "http://servidor.giraos.test/radio-octet");
            CHECK(run_until([&] { return rp.state() == audio::RadioState::PLAYING && snk.frames > 48000; }, 12000000) && kstd::streq(rp.codec(), "AAC"),
                  "v19 Radio: application/octet-stream -> AAC detectado pelos bytes (ADTS)");
            CHECK(bcast::sniff_audio(reinterpret_cast<const uint8_t*>(F.radio.data), 8192) == 1 && bcast::sniff_audio(A, 4096) == 2,
                  "v19 Radio: detector distingue MP3 (layer 3) de ADTS (layer 0)");
            rp.stop(S);
        }
        aacf.release();
    }
    {
        kbuf idx, s0, s1, tsd;
        bool have = host_read("v19/hls/index.m3u8", idx) && host_read("v19/hls/seg0.ts", s0) && host_read("v19/hls/seg1.ts", s1) && host_read("v19/tv.ts", tsd);
        if (have) {
            const char master[] = "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=9000000,RESOLUTION=3840x2160\nuhd/index.m3u8\n"
                                  "#EXT-X-STREAM-INF:BANDWIDTH=200000,RESOLUTION=160x96\nhls/index.m3u8\n";
            Files::http(F.tv_master, "application/vnd.apple.mpegurl", master, sizeof(master) - 1);
            Files::http(F.tv_index, "application/vnd.apple.mpegurl", idx.data, idx.size);
            Files::http(F.seg0, "video/mp2t", s0.data, s0.size);
            Files::http(F.seg1, "video/mp2t", s1.data, s1.size);
            Files::http(F.tsdirect, "video/mp2t", tsd.data, tsd.size);
            const char crypt[] = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:1,\nhls/seg0.ts\n";
            Files::http(F.crypt, "application/vnd.apple.mpegurl", crypt, sizeof(crypt) - 1);
            const char fm[] = "#EXTM3U\n#EXT-X-TARGETDURATION:1\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:1,\na.m4s\n";
            Files::http(F.fmp4, "application/vnd.apple.mpegurl", fm, sizeof(fm) - 1);
            kbuf hv; ts_pat_pmt(hv, 0x24, 0x0F);
            for (int i = 0; i < 80; ++i) { uint8_t z[184] = {}; ts_packet(hv, 0x1FFF, false, 0, z, 184); }
            Files::http(F.hevc, "video/mp2t", hv.data, hv.size);
            hv.release();

            CaptureSink snk; snk.set_keep(false);
            tvp.set_sink(&snk);
            auto run_tv = [&](auto cond, uint64_t max_us) { return net_until(S, [&] { tvp.poll(S, host_now_us()); return cond(); }, max_us, 500); };
            tvp.play(S, "http://servidor.giraos.test/tv/master.m3u8", "Canal de teste");
            bool ok = run_tv([&] { return tvp.frames() >= 50; }, 12000000);
            CHECK(ok && tvp.variant_bw() == 200000 && tvp.segments() == 2 && tvp.frame_w() == 160 && !tvp.live() && tvp.order_errors() == 0,
                  "v19 TV HLS: mestra -> variante que cabe em 3 Mbit/s -> 2 segmentos -> 50 quadros no relogio do PTS");
            CHECK(snk.frames > 48000, "v19 TV HLS: audio AAC do canal tocou");
            tvp.play(S, "http://servidor.giraos.test/tv/direto.ts");
            bool dok = run_tv([&] { return tvp.frames() >= 40; }, 12000000);
            printf("    [diag] direto: quadros=%llu estado=%d erro='%s'\n", static_cast<unsigned long long>(tvp.frames()), static_cast<int>(tvp.state()), tvp.error());
            CHECK(dok && tvp.state() == iptv::TvState::PLAYING, "v19 TV: MPEG-TS direto por HTTP em fluxo continuo");
            tvp.play(S, "http://servidor.giraos.test/tv/cripto.m3u8");
            CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000) && has_c(tvp.error(), "criptografado") && has_c(tvp.error(), "chave"), "v2.1 TV: HLS AES-128 com chave inexistente falha com mensagem da chave (contem criptografado e chave)");
            tvp.play(S, "http://servidor.giraos.test/tv/fmp4.m3u8");
            CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000) && has_c(tvp.error(), "fMP4"), "v19 TV: HLS fMP4/CMAF recusado com mensagem clara");
            tvp.play(S, "http://servidor.giraos.test/tv/hevc.ts");
            CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000) && has_c(tvp.error(), "HEVC"), "v19 TV: canal H.265/HEVC recusado com mensagem clara");
            tvp.play(S, "http://servidor.giraos.test/tv/naoexiste.m3u8");
            CHECK(run_tv([&] { return tvp.state() == iptv::TvState::FAILED; }, 4000000) && has_c(tvp.error(), "404"), "v19 TV: lista inexistente (404)");
            test_v110_tv(S, F, tvp, snk, run_tv);
            tvp.stop(S);
            tvp.set_sink(nullptr);
            tvp.release();
        }
        idx.release(); s0.release(); s1.release(); tsd.release();
    }
    R.file_route = nullptr;

    // ------------------------------------------------------------ 9. deteccao USB/PCI
    {
        UsbDevRecord r{};
        r.vid = 0x0BDA; r.pid = 0x2838;
        const wdb::Chip* c = nullptr;
        CHECK(wdb::classify_usb(r, &c) == wdb::Kind::SDR && c && has_c(c->name, "RTL2832U"), "v19 USB: RTL2832U = TV digital + radio FM (SDR)");
        UsbDevRecord gen{}; gen.vid = 0x1234; gen.pid = 0x5678; gen.if_class = 0xE0; gen.if_sub = 1; gen.if_proto = 1;
        CHECK(wdb::classify_usb(gen) == wdb::Kind::BLUETOOTH, "v19 USB: Bluetooth generico pela classe E0/01/01 (HCI)");
        CHECK(wdb::classify_pci(0x02, 0x80, 0x8086, 0x2725) == wdb::Kind::WIFI_BT_COMBO && wdb::classify_pci(0x02, 0x80, 0x1AAA, 0x0001) == wdb::Kind::WIFI &&
              wdb::classify_pci(0x02, 0x00, 0x8086, 0x100E) == wdb::Kind::NONE, "v19 PCI: AX210 = Wi-Fi+BT; 02/80 desconhecido = Wi-Fi; Ethernet nao e radio");
        // inventario completo com dispositivos injetados (inclusive repetidos por interface)
        hal::g_host_usb_n = 0;
        auto add = [](uint16_t v, uint16_t p, uint8_t ic, uint8_t is, uint8_t ip) { UsbDevRecord x{}; x.vid = v; x.pid = p; x.if_class = ic; x.if_sub = is; x.if_proto = ip; hal::g_host_usb[hal::g_host_usb_n++] = x; };
        add(0x8087, 0x0032, 0xE0, 1, 1);    // AX210 Bluetooth
        add(0x8087, 0x0032, 0xE0, 1, 1);    // mesma, 2a interface (ISO)
        add(0x0BDA, 0x2838, 0xFF, 0, 0);    // RTL2832U
        add(0x10C4, 0x818A, 0x03, 0, 0);    // Si470x radio FM
        add(0x0BDA, 0x8179, 0xFF, 0xFF, 0xFF);  // RTL8188EUS Wi-Fi
        add(0x046D, 0xC52B, 0x03, 1, 2);    // receptor Logitech (nao e radio)
        BootInfo bi{};
        hw::inventory().scan(bi, false);
        hw::Inventory& inv = hw::inventory();
        CHECK(inv.has_bt() && inv.has_wifi() && inv.has_tv() && inv.radio_count() == 4 && inv.usb_seen() == 5 &&
              inv.radio_count_of(wdb::is_radio) == 2 && inv.radio_count_of(wdb::is_tv) == 1 && inv.radio_count_of(wdb::is_bt) == 1,
              "v19 Deteccao: BT + Wi-Fi USB + RTL2832U + Si470x detectados, interface repetida sem duplicar");
        hal::g_host_usb_n = 0;
        inv.scan(bi, false);
        CHECK(!inv.has_bt() && !inv.has_tv() && inv.radio_count() == 0, "v19 Deteccao: removidos -> nova varredura nao inventa dispositivos");
    }

    // ------------------------------------------------------------ 10. Bateria
    {
        power::Manager& pm = power::manager();
        pm.inject_virtual_battery_for_test(60, false, false, "Celula teste", 50000, 11400);
        pm.set_virtual_current_for_test(-2000);
        pm.tick(1000);
        // E = 0,60 * 50 000 mWh = 30 000 mWh; P = 2,000 A * 11,4 V = 22 800 mW; t = 30000/22800 h = 78,9 min
        CHECK(pm.snapshot().estimate_method == 1 && pm.snapshot().minutes_left == 78, "v19 Bateria: potencia: 60% de 50 Wh a 2 A x 11,4 V = 78 min");
        CHECK(power::minutes_from_power(40, 50000, 2500, 11400, true) == 63, "v19 Bateria: carregando 40% -> 100% a 2,5 A = 63 min");
        // sem corrente: tendencia por minimos quadrados (1 % a cada 6 min = -10 %/h)
        pm.set_virtual_current_for_test(0);
        int64_t t = 2000;
        int pct = 80;
        pm.set_virtual_pct_for_test(static_cast<uint8_t>(pct), false, false);
        pm.set_virtual_current_for_test(0);
        for (int sec = 0; sec <= 3600; ++sec) {
            if (sec && sec % 360 == 0) { --pct; pm.set_virtual_pct_for_test(static_cast<uint8_t>(pct), false, false); pm.set_virtual_current_for_test(0); }
            pm.tick(t + sec);
        }
        int ml = pm.snapshot().minutes_left;
        // 70% a 10 %/h -> 420 min (tolerancia pela quantizacao em degraus inteiros)
        CHECK(pm.snapshot().estimate_method == 2 && ml >= 380 && ml <= 460, "v19 Bateria: tendencia por regressao (sem sensor de corrente): ~7 h a 10 %/h");
        pm.set_auto_saver(true);
        pm.set_profile(power::Profile::BALANCED, nullptr);
        pm.set_virtual_pct_for_test(14, false, false);
        pm.tick(t + 4000);
        CHECK(pm.snapshot().alert_level == 1 && pm.snapshot().auto_saver_active && pm.saver_mode(), "v19 Bateria: 14% -> alerta + Economia automatica");
        pm.set_virtual_pct_for_test(4, false, false);
        pm.tick(t + 4001);
        CHECK(pm.snapshot().alert_level == 3, "v19 Bateria: 4% -> nivel reserva");
        pm.set_virtual_pct_for_test(5, true, true);
        pm.tick(t + 4002);
        CHECK(!pm.snapshot().auto_saver_active && !pm.saver_mode() && pm.snapshot().alert_level == 0, "v19 Bateria: carregador ligado -> volta ao perfil anterior");
        pm.clear_virtual_battery_for_test();
    }

    // ------------------------------------------------------------ 11. App Conectividade
    {
        OmniFS fs; BootInfo bi{}; fs.init(bi, "x86_64", "sim");
        Settings st{}; SystemStats stats{};
        AppEnv env{&fs, &st, &stats, &bi, nullptr};
        static ConnectApp app;
        app.attach(env);
        const char dir[] = "#EXTM3U\n#EXTINF:-1 group-title=\"Esportes\",SporTV\nhttp://a/1.m3u8\n#EXTINF:-1 group-title=\"Not\xc3\xad" "cias\",GloboNews\nhttp://a/2.m3u8\n"
                           "#EXTINF:-1 group-title=\"Esportes\",ESPN\nhttp://a/3.m3u8\n#EXTINF:-1,Sem grupo\nhttp://a/4.m3u8\n";
        CHECK(app.load_directory_text(true, dir, sizeof(dir) - 1, "http://a/") && app.tv_channels().count() == 4 && app.group_count() == 2,
              "v19 App: diretorio de canais carregado com 2 grupos");
        app.set_group(0);
        CHECK(app.channel_filter_count() == 2 && kstd::streq(app.tv_channels().at(app.visible_channel(1)).name, "ESPN"), "v19 App: filtro por grupo (Esportes: 2 canais)");
        app.set_group(-1);
        CHECK(app.channel_filter_count() == 4, "v19 App: Todos mostra os 4 canais");
        // foto do quadro: TV com um quadro decodificado
        kbuf ts;
        if (host_read("v19/tv.ts", ts)) {
            iptv::TvPlayer& tv = media::hub().tv();
            tv.stop(net::stack());
            tv.feed_ts(reinterpret_cast<const uint8_t*>(ts.data), ts.size);
            tv.flush_ts();
            tv.drain_for_test();
            int nd = app.snapshot_frame();
            printf("    [diag] foto nd=%d tem_quadro=%d tam=%llu\n", nd, tv.has_frame() ? 1 : 0, nd >= 0 ? static_cast<unsigned long long>(fs.node(nd).size_bytes) : 0ULL);
            CHECK(nd >= 0 && fs.node(nd).size_bytes == 14 + 160 * 96 * 3 && !memcmp(fs.node(nd).content, "P6\n160 96\n255\n", 14) &&
                  fs.resolve("/usuarios/admin/Imagens/tv_1.ppm", OmniFS::ROOT) == nd, "v19 App: foto do quadro da TV salva em Imagens/tv_1.ppm (P6 160x96)");
            int nd2 = app.snapshot_frame();
            CHECK(nd2 >= 0 && fs.resolve("/usuarios/admin/Imagens/tv_2.ppm", OmniFS::ROOT) == nd2, "v19 App: segunda foto nao sobrescreve (tv_2.ppm)");
            tv.stop(net::stack());
            tv.release();
        }
        ts.release();
        for (int t = 0; t < ConnectApp::TABS; ++t) { app.set_tab(static_cast<ConnectApp::Tab>(t)); }
        CHECK(app.tab() == ConnectApp::T_TV, "v19 App: 5 abas (Bateria, Wi-Fi e rede, Bluetooth, Radio, TV)");
        // v2.1 (integracao M2): WIN_COUNT era 23 na v1.9; cresceu para 25 com
        // os dois editores (WIN_VEDITOR = 23, WIN_PHOTO_EDITOR = 24).
        // v2.6: +6 apps (WIN_CLIMA = 25 ... WIN_ANCORAGEM = 30) -> WIN_COUNT = 31.
        CHECK(WIN_CONNECT == 22 && WIN_COUNT == 32 && WIN_VEDITOR == 23 && WIN_PHOTO_EDITOR == 24, "v19 App: janela Conectividade registrada (WIN_CONNECT)");
        CHECK(kstd::streq(app_info(WIN_VEDITOR).name, "Editor de Vídeo") && kstd::streq(app_info(WIN_PHOTO_EDITOR).name, "Editor de Foto"), "v19 App: editores de video/foto registrados no APPS");
    }
    CHECK(kheap().check(), "v19: heap integro ao final");
}

