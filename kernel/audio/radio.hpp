#pragma once
// GiraOS Elite v1.9 — Radio pela Internet (Icecast/SHOUTcast, MP3 e AAC-LC/ADTS).
//
// Cadeia: http::Client (modo streaming, Icy-MetaData: 1, contrapressao TCP)
//   -> bcast::IcyDemux (separa StreamTitle do audio)
//   -> Mp3Decoder::stream_feed (sincronismo com 3 cabecalhos coerentes)
//   -> reamostragem linear Q32 para a taxa da saida -> volume -> audio::Sink.
// Listas .m3u/.pls (ou Content-Type audio/x-mpegurl / audio/x-scpls) sao baixadas,
// interpretadas e a primeira URL de audio e tocada. Queda de conexao: ate 3
// reconexoes com espera crescente (1 s, 2 s, 4 s). Pre-buffer de 64 KiB (~4 s a
// 128 kbit/s) antes de tocar, para absorver a variacao da rede.
// Gravacao opcional: os bytes MP3 recebidos (sem metadados ICY) vao para um
// arquivo .mp3 tocavel, limitado ao tamanho maximo de arquivo do OmniFS.
// AAC (audio/aac, audio/aacp ou ADTS detectado nos bytes): blocos cortados no fim de
// quadros ADTS, tocados em sequencia com AacDecoder::open_next (sobreposicao MDCT
// preservada entre blocos). HE-AAC (SBR implicito) toca so o nucleo AAC-LC.
#include "mp3.hpp"
#include "aac.hpp"
#include "vorbis.hpp"
#include "../crypto/aes.hpp"
#include "sink.hpp"
#include "resample.hpp"
#include "../media/broadcast.hpp"
#include "../vfs.hpp"

namespace audio {

enum class RadioState : uint8_t { STOPPED, RESOLVING_LIST, CONNECTING, BUFFERING, PLAYING, RECONNECTING, FAILED };

inline const char* radio_state_name(RadioState s) {
    switch (s) {
        case RadioState::RESOLVING_LIST: return "lendo lista da estação";
        case RadioState::CONNECTING:     return "conectando";
        case RadioState::BUFFERING:      return "carregando buffer";
        case RadioState::PLAYING:        return "tocando";
        case RadioState::RECONNECTING:   return "reconectando";
        case RadioState::FAILED:         return "falhou";
        default:                         return "parado";
    }
}

class RadioPlayer {
public:
    static constexpr size_t PREBUFFER = 64 * 1024;
    static constexpr int    MAX_RETRIES = 3;

    void set_sink(Sink* s) { sink_ = s; }
    void set_volume(int v) { volume_ = v < 0 ? 0 : (v > 100 ? 100 : v); }
    int  volume() const { return volume_; }

    // Comeca a tocar uma URL (stream direto ou lista .m3u/.pls).
    void play(net::Stack& s, const char* url, const char* station_name = nullptr) {
        stop(s);
        kstd::strcpy_safe(url_, url, sizeof(url_));
        kstd::strcpy_safe(station_, station_name ? station_name : "", sizeof(station_));
        err_[0] = 0; title_[0] = 0; retries_ = 0; bytes_in_ = 0; frames_out_ = 0; underruns_ = 0;
        list_depth_ = 0;
        if (looks_like_list(url)) start_list(s, url);
        else start_stream(s, url);
    }

    void stop(net::Stack& s) {
        http_.cancel(s); hls_http_.cancel(s); hls_mode_ = false; hls_busy_ = false; hls_list_busy_ = false; hls_nseg_ = 0; hls_seg_i_ = 0; hls_have_seq_ = false; hls_next_seq_ = 0; hls_ended_ = false; hls_media_url_[0] = 0; hls_demux_.reset();
        finish_recording();
        dec_.release();
        dec_open_ = false;
        aac_.release(); aac_open_ = false; aac_cont_ = false; acur_.release(); anext_.release(); vorb_.release(); vorb_open_ = false; fmt_ = FMT_UNKNOWN;
        hls_key_http_.cancel(s); hls_need_key_ = false; hls_key_busy_ = false; hls_key_loaded_ = false; hls_key_uri_[0] = 0; hls_dec_buf_.clear();
        state_ = RadioState::STOPPED;
        rs_.reset();
    }

    // Chamado a cada quadro: rede -> decodificador -> saida.
    void poll(net::Stack& s, uint64_t now_us) {
        now_us_ = now_us;
        switch (state_) {
            case RadioState::RESOLVING_LIST: poll_list(s); break;
            case RadioState::CONNECTING: case RadioState::BUFFERING: case RadioState::PLAYING: if (hls_mode_) poll_hls(s); else poll_stream(s); break;
            case RadioState::RECONNECTING:
                if (now_us_ >= retry_at_us_) start_stream(s, stream_url_);
                break;
            default: break;
        }
    }

    // ---- gravacao (MP3 bruto, tocavel no app Musica)
    bool start_recording(OmniFS* fs, int dir_node, const char* name) {
        if (!fs || recording_) return false;
        fs_ = fs; rec_dir_ = dir_node;
        kstd::strcpy_safe(rec_name_, name, sizeof(rec_name_));
        rec_.clear();
        recording_ = true;
        return true;
    }
    // Devolve o no criado (ou -1).
    int finish_recording() {
        if (!recording_) return -1;
        recording_ = false;
        int nd = -1;
        if (fs_ && rec_.size) {
            size_t L = kstd::strlen(rec_name_);
            if (fmt_ == FMT_AAC && L > 4 && kstd::streq(rec_name_ + L - 4, ".mp3")) kstd::strcpy_safe(rec_name_ + L - 4, ".aac", 5);
            else if (fmt_ == FMT_VORBIS && L > 4 && kstd::streq(rec_name_ + L - 4, ".mp3")) kstd::strcpy_safe(rec_name_ + L - 4, ".ogg", 5);
            nd = fs_->create_bin(rec_dir_, rec_name_, false, rec_.data, rec_.size);
            last_rec_bytes_ = rec_.size;
        }
        rec_.release();
        last_rec_node_ = nd;
        return nd;
    }
    bool recording() const { return recording_; }
    size_t recorded_bytes() const { return rec_.size; }
    int last_recording_node() const { return last_rec_node_; }

    // ---- estado
    RadioState  state() const { return state_; }
    const char* error() const { return err_; }
    const char* title() const { return title_[0] ? title_ : ""; }
    const char* station() const { return station_[0] ? station_ : http_.icy_name(); }
    const char* genre() const { return http_.icy_genre(); }
    uint32_t    bitrate() const { return http_.icy_bitrate() ? http_.icy_bitrate() : (fmt_ == FMT_AAC ? (aac_open_ ? aac_.bitrate_kbps() : 0) : (dec_open_ ? dec_.bitrate_kbps() : 0)); }
    uint32_t    sample_rate() const { return fmt_ == FMT_AAC ? (aac_open_ ? aac_.rate() : 0) : (fmt_ == FMT_VORBIS ? (vorb_open_ ? vorb_.rate() : 0) : (dec_open_ && fmt_ == FMT_MP3 ? dec_.rate() : 0)); }
    uint32_t    channels() const { return fmt_ == FMT_AAC ? (aac_open_ ? aac_.channels() : 0) : (fmt_ == FMT_VORBIS ? (vorb_open_ ? vorb_.channels() : 0) : (dec_open_ && fmt_ == FMT_MP3 ? dec_.channels() : 0)); }
    const char* codec() const { return fmt_ == FMT_AAC ? "AAC" : (fmt_ == FMT_VORBIS ? "Vorbis" : (fmt_ == FMT_MP3 ? "MP3" : "")); }
    bool        is_aes128() const { return hls_key_loaded_; }
    uint32_t    aac_continued_blocks() const { return aac_.continued_blocks(); }
    uint64_t    bytes_in() const { return bytes_in_; }
    uint64_t    frames_out() const { return frames_out_; }
    uint32_t    underruns() const { return underruns_; }
    size_t      buffered() const { return fmt_ == FMT_AAC ? anext_.size : (dec_open_ ? dec_.stream_buffered() : 0); }
    uint32_t    metadata_blocks() const { return icy_.meta_blocks(); }
    uint64_t    dropped_bytes() const { return dec_open_ ? dec_.stream_dropped() : 0; }
    int         retries() const { return retries_; }
    const char* stream_url() const { return stream_url_; }
    bool        secure() const { return http_.secure(); }
    bool        is_hls() const { return hls_mode_; }

    static bool looks_like_list(const char* u) {
        const char* q = u; while (*q && *q != '?' && *q != '#') ++q;
        size_t n = static_cast<size_t>(q - u);
        auto ends = [&](const char* suf) { size_t k = kstd::strlen(suf); if (n < k) return false; for (size_t i = 0; i < k; ++i) if (kstd::to_lower(u[n - k + i]) != suf[i]) return false; return true; };
        return ends(".m3u") || ends(".m3u8") || ends(".pls");
    }

private:
    void start_list(net::Stack& s, const char* url) {
        http_.set_streaming(false, false);
        http_.start(s, url);
        state_ = RadioState::RESOLVING_LIST;
    }
    void poll_list(net::Stack& s) {
        http_.poll(s);
        if (http_.state() == net::http::Client::State::FAILED) { set_fail("lista da estação: ", http_.error()); return; }
        if (http_.state() != net::http::Client::State::DONE) return;
        if (http_.status() != 200) { set_fail_code("lista da estação: HTTP ", http_.status()); return; }
        bcast::Playlist pl; bcast::PlaylistGuard pl_guard_{pl};
        const kbuf& b = http_.body();
        if (!pl.parse(b.data ? b.data : "", b.size, http_.url()) || pl.count() == 0) { set_fail("lista da estação vazia ou inválida", nullptr); return; }
        if (pl.kind() == bcast::ListKind::HLS_MASTER) {
            int v = pl.best_variant(256000);
            if (v < 0) { set_fail("nenhuma variante de vídeo utilizável", nullptr); return; }  // [S-05]
            char next[net::http::URL_MAX];
            kstd::strcpy_safe(next, pl.at(v).url, sizeof(next));
            pl.release();
            if (++list_depth_ > 3) { set_fail("listas HLS encadeadas demais", nullptr); return; }
            start_list(s, next);
            return;
        }
        if (pl.kind() == bcast::ListKind::HLS_MEDIA) {
            start_hls(pl, http_.url());
            pl.release();
            return;
        }
        char next[net::http::URL_MAX];
        kstd::strcpy_safe(next, pl.at(0).url, sizeof(next));
        if (!station_[0] && pl.at(0).name[0]) kstd::strcpy_safe(station_, pl.at(0).name, sizeof(station_));
        pl.release();
        if (looks_like_list(next)) {
            if (++list_depth_ > 2) { set_fail("listas encadeadas demais", nullptr); return; }
            start_list(s, next);
            return;
        }
        start_stream(s, next);
    }

    void start_stream(net::Stack& s, const char* url) {
        if (url != stream_url_) kstd::strcpy_safe(stream_url_, url, sizeof(stream_url_));
        dec_.release();
        dec_open_ = dec_.open_stream();
        if (!dec_open_) { set_fail("sem memória para o decodificador", nullptr); return; }
        aac_.release(); aac_open_ = false; aac_cont_ = false; acur_.clear(); anext_.clear(); fmt_ = FMT_UNKNOWN;
        http_.set_streaming(true, true);
        http_.start(s, url);
        head_seen_ = false;
        state_ = RadioState::CONNECTING;
        rs_.reset();
    }

    void poll_stream(net::Stack& s) {
        http_.poll(s);
        if (!head_seen_ && http_.head_received()) {
            head_seen_ = true;
            if (http_.status() != 200) { set_fail_code("estação respondeu HTTP ", http_.status()); http_.cancel(s); return; }
            const char* ct = http_.content_type();
            if (net::http::starts_ci(ct, "audio/x-mpegurl") || net::http::starts_ci(ct, "audio/mpegurl") ||
                net::http::starts_ci(ct, "audio/x-scpls") || net::http::starts_ci(ct, "application/vnd.apple.mpegurl")) {
                // era uma lista sem extensao: refaz como lista
                http_.cancel(s);
                if (++list_depth_ > 2) { set_fail("listas encadeadas demais", nullptr); return; }
                start_list(s, stream_url_);
                return;
            }
            if (net::http::starts_ci(ct, "audio/aac") || net::http::starts_ci(ct, "audio/x-aac") || net::http::starts_ci(ct, "audio/aacp") ||
                net::http::starts_ci(ct, "audio/x-hx-aac-adts")) fmt_ = FMT_AAC;
            else if (net::http::starts_ci(ct, "audio/mpeg") || net::http::starts_ci(ct, "audio/mp3") || net::http::starts_ci(ct, "audio/x-mpeg")) fmt_ = FMT_MP3;
            else if (net::http::starts_ci(ct, "audio/ogg") || net::http::starts_ci(ct, "application/ogg")) { fmt_ = FMT_OGG_PROBE; kstd::strcpy_safe(ogg_ct_, ct, sizeof(ogg_ct_)); }
            else if (ct[0] && !net::http::starts_ci(ct, "application/octet-stream")) {   // vazio/octet-stream: decide pelos bytes
                char m[112] = "formato não suportado: "; kstd::strcat_safe(m, ct, sizeof(m)); kstd::strcat_safe(m, " (só MP3, AAC e Ogg Vorbis)", sizeof(m));
                set_fail(m, nullptr); http_.cancel(s); return;
            }
            icy_.reset(http_.icy_metaint());
            state_ = RadioState::BUFFERING;
        }
        // rede -> demux -> decodificador (respeitando o espaco livre do decodificador)
        if (head_seen_) {
            uint8_t tmp[8192];
            for (int guard = 0; guard < 16; ++guard) {
                size_t room = fmt_ == FMT_MP3 ? dec_.stream_room() : (anext_.size < AAC_CAP ? AAC_CAP - anext_.size : 0);
                if (room < sizeof(tmp)) break;
                size_t n = http_.take(tmp, sizeof(tmp));
                if (!n) break;
                bytes_in_ += n;
                icy_.feed(tmp, n, [&](const uint8_t* a, size_t k) {
                    if (fmt_ == FMT_MP3) dec_.stream_feed(a, k);
                    else anext_.append(a, k);                    // AAC ou ainda sem formato definido
                    if (recording_ && rec_.size + k <= OmniFS::MAX_FILE_BYTES) rec_.append(a, k);
                });
                if (icy_.take_changed()) kstd::strcpy_safe(title_, icy_.title(), sizeof(title_));
                if (fmt_ == FMT_UNKNOWN) sniff();
                else if (fmt_ == FMT_OGG_PROBE) probe_ogg(s);
            }
        }
        if (fmt_ == FMT_OGG_PROBE && http_.state() == net::http::Client::State::DONE) probe_ogg(s);
        bool ready = fmt_ == FMT_MP3 ? (dec_.stream_synced() && dec_.stream_buffered() >= PREBUFFER)
                   : fmt_ == FMT_AAC ? (anext_.size >= PREBUFFER || (http_.state() == net::http::Client::State::DONE && bcast::adts_cut(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size)))
                   : fmt_ == FMT_VORBIS ? (vorb_open_ || (anext_.size >= 8192) || (http_.state() == net::http::Client::State::DONE && anext_.size >= 64))
                   : false;
        if (state_ == RadioState::BUFFERING && ready) {
            if (fmt_ == FMT_AAC && !aac_open_ && !next_aac_block(true)) { if (state_ == RadioState::FAILED) return; }
            else if (fmt_ == FMT_VORBIS && !vorb_open_) {
                if (!vorb_.open(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size)) {
                    char m[128] = "formato não suportado: "; kstd::strcat_safe(m, ogg_ct_[0] ? ogg_ct_ : "application/ogg", sizeof(m));
                    kstd::strcat_safe(m, " (Vorbis inválido)", sizeof(m));
                    set_fail(m, nullptr); http_.cancel(s); return;
                }
                vorb_open_ = true; state_ = RadioState::PLAYING; retries_ = 0;
            }
            else { state_ = RadioState::PLAYING; retries_ = 0; }
        }
        if (state_ == RadioState::PLAYING) pump();
        // fim/queda: reconecta
        auto st = http_.state();
        size_t left = fmt_ == FMT_AAC ? anext_.size + (aac_open_ ? 4096 : 0) : (fmt_ == FMT_MP3 ? dec_.stream_buffered() : anext_.size);
        if (st == net::http::Client::State::FAILED || (st == net::http::Client::State::DONE && http_.pending() == 0 && left < 4096)) {
            if (state_ == RadioState::FAILED) return;
            if (retries_ >= MAX_RETRIES) { set_fail(st == net::http::Client::State::FAILED ? http_.error() : "a estação encerrou a transmissão", nullptr); return; }
            uint64_t wait = 1000000ULL << retries_;
            ++retries_;
            retry_at_us_ = now_us_ + wait;
            state_ = RadioState::RECONNECTING;
        }
    }

    // ----------------------------------------------------------------- radio HLS (.m3u8)
    void start_hls(const bcast::Playlist& pl, const char* url) {
        dec_.release();
        dec_open_ = dec_.open_stream();
        aac_.release(); aac_open_ = false; aac_cont_ = false; acur_.clear(); anext_.clear(); fmt_ = FMT_UNKNOWN;
        hls_demux_.reset();
        hls_mode_ = true; hls_busy_ = false; hls_list_busy_ = false;
        hls_nseg_ = 0; hls_seg_i_ = 0; hls_have_seq_ = false; hls_next_seq_ = 0;
        kstd::strcpy_safe(hls_media_url_, url, sizeof(hls_media_url_));
        kstd::strcpy_safe(stream_url_, url, sizeof(stream_url_));
        queue_hls(pl);
        rs_.reset();
        state_ = RadioState::BUFFERING;
    }
    void queue_hls(const bcast::Playlist& pl) {
        if (pl.key_method() == bcast::Playlist::KeyMethod::UNSUPPORTED) {
            set_fail("rádio HLS criptografada (DRM/SAMPLE-AES) não suportada", nullptr); return;
        }
        bool use_aes = (pl.key_method() == bcast::Playlist::KeyMethod::AES_128);
        if (use_aes) {
            if (!pl.key_uri()[0]) { set_fail("rádio HLS AES-128 sem URI de chave", nullptr); return; }
            if (!hls_key_loaded_ || !kstd::streq(hls_key_uri_, pl.key_uri())) {
                kstd::strcpy_safe(hls_key_uri_, pl.key_uri(), sizeof(hls_key_uri_));
                hls_key_loaded_ = false; hls_need_key_ = true;
            }
        }
        hls_ended_ = pl.ended();
        int32_t td = pl.target_duration_s() > 0 ? pl.target_duration_s() : 6;
        hls_reload_us_ = now_us_ + static_cast<uint64_t>(td) * 500000ULL;
        uint64_t seq = pl.media_sequence();
        int first = 0;
        if (!hls_have_seq_) {
            if (!hls_ended_ && pl.count() > 3) first = pl.count() - 3;
            hls_next_seq_ = seq + static_cast<uint64_t>(first);
            hls_have_seq_ = true;
        }
        for (int i = 0; i < pl.count(); ++i) {
            uint64_t sq = seq + static_cast<uint64_t>(i);
            if (sq < hls_next_seq_) continue;
            if (hls_seg_i_ && hls_nseg_ == HLS_MAX_SEG) {
                int k = 0;
                for (int j = hls_seg_i_; j < hls_nseg_; ++j) hls_segs_[k++] = hls_segs_[j];
                hls_nseg_ = k; hls_seg_i_ = 0;
            }
            if (hls_nseg_ >= HLS_MAX_SEG) break;
            HlsSeg& sg = hls_segs_[hls_nseg_++];
            sg = HlsSeg{};
            kstd::strcpy_safe(sg.url, pl.at(i).url, sizeof(sg.url));
            sg.seq = sq; sg.aes128 = use_aes; sg.has_iv = pl.has_key_iv();
            if (sg.has_iv) memcpy(sg.iv, pl.key_iv(), 16);
            hls_next_seq_ = sq + 1;
        }
        if (hls_next_seq_ < seq) hls_next_seq_ = seq;
    }
    void feed_hls_audio(const uint8_t* d, size_t n) {
        if (!n) return;
        bytes_in_ += n;
        if (recording_ && rec_.size + n <= OmniFS::MAX_FILE_BYTES) rec_.append(d, n);
        if (fmt_ == FMT_UNKNOWN) {
            int k = bcast::sniff_audio(d, n);
            if (k == 2) fmt_ = FMT_AAC;
            else if (k == 1) fmt_ = FMT_MP3;
        }
        if (fmt_ == FMT_MP3) dec_.stream_feed(d, n);
        else anext_.append(d, n);
    }
    void poll_hls(net::Stack& s) {
        // recarrega lista ao vivo periodicamente
        if (hls_list_busy_) {
            http_.poll(s);
            auto st = http_.state();
            if (st == net::http::Client::State::FAILED || (st == net::http::Client::State::DONE && http_.status() != 200)) {
                hls_list_busy_ = false; hls_reload_us_ = now_us_ + 2000000ULL;
            } else if (st == net::http::Client::State::DONE) {
                hls_list_busy_ = false;
                bcast::Playlist pl; bcast::PlaylistGuard pg{pl};
                const kbuf& b = http_.body();
                if (pl.parse(b.data ? b.data : "", b.size, http_.url()) && pl.count() > 0) queue_hls(pl);
            }
        } else if (!hls_ended_ && hls_media_url_[0] && now_us_ >= hls_reload_us_) {
            http_.set_streaming(false, false);
            http_.start(s, hls_media_url_);
            hls_list_busy_ = true;
        }
        // baixa chave AES-128 do HLS se necessario
        if (hls_key_busy_) {
            hls_key_http_.poll(s);
            auto kst = hls_key_http_.state();
            if (kst == net::http::Client::State::FAILED || (kst == net::http::Client::State::DONE && hls_key_http_.status() != 200)) {
                hls_key_busy_ = false; hls_key_http_.release();
                set_fail("rádio HLS AES-128: falha ao obter chave", nullptr); return;
            }
            if (kst == net::http::Client::State::DONE) {
                hls_key_busy_ = false;
                if (hls_key_http_.body().size != 16) { hls_key_http_.release(); set_fail("rádio HLS AES-128: chave inválida", nullptr); return; }
                memcpy(hls_key_, hls_key_http_.body().data, 16);
                hls_key_loaded_ = true; hls_need_key_ = false;
                hls_key_http_.release();
            }
        } else if (hls_need_key_ && hls_key_uri_[0]) {
            hls_key_http_.set_streaming(false, false);
            hls_key_http_.start(s, hls_key_uri_);
            hls_key_busy_ = true;
        }
        // baixa segmentos HLS
        if (hls_busy_) {
            hls_http_.poll(s);
            auto st = hls_http_.state();
            if (st == net::http::Client::State::FAILED || (st == net::http::Client::State::DONE && hls_http_.status() != 200)) {
                hls_busy_ = false; ++hls_seg_i_; hls_http_.release();
            } else if (st == net::http::Client::State::DONE) {
                hls_busy_ = false;
                HlsSeg cur_sg = hls_segs_[hls_seg_i_++];
                const kbuf& b = hls_http_.body();
                const uint8_t* p = reinterpret_cast<const uint8_t*>(b.data);
                size_t len = b.size;
                if (cur_sg.aes128) {
                    if (!hls_key_loaded_) { hls_http_.release(); set_fail("rádio HLS AES-128: chave ausente", nullptr); return; }
                    uint8_t iv[16];
                    if (cur_sg.has_iv) memcpy(iv, cur_sg.iv, 16);
                    else bcast::hls_aes128_iv(cur_sg.seq, iv);
                    hls_dec_buf_.clear();
                    hls_dec_buf_.append(reinterpret_cast<const char*>(p), len);
                    size_t pt_len = 0;
                    if (!crypto::AesCbc::decrypt(hls_key_, 16, iv, reinterpret_cast<const uint8_t*>(hls_dec_buf_.data), hls_dec_buf_.size,
                                                 reinterpret_cast<uint8_t*>(hls_dec_buf_.data), &pt_len, true)) {
                        hls_http_.release(); set_fail("rádio HLS AES-128: falha ao decifrar segmento", nullptr); return;
                    }
                    p = reinterpret_cast<const uint8_t*>(hls_dec_buf_.data);
                    len = pt_len;
                }
                if (len >= 188 && p[0] == 0x47) {
                    hls_demux_.feed(p, len, [&](bcast::EsKind k, const uint8_t* es, size_t el, int64_t) {
                        if (k == bcast::EsKind::AAC_ADTS) { fmt_ = FMT_AAC; feed_hls_audio(es, el); }
                        else if (k == bcast::EsKind::MPEG_AUDIO) { fmt_ = FMT_MP3; feed_hls_audio(es, el); }
                    });
                    hls_demux_.flush([&](bcast::EsKind k, const uint8_t* es, size_t el, int64_t) {
                        if (k == bcast::EsKind::AAC_ADTS) { fmt_ = FMT_AAC; feed_hls_audio(es, el); }
                        else if (k == bcast::EsKind::MPEG_AUDIO) { fmt_ = FMT_MP3; feed_hls_audio(es, el); }
                    });
                } else {
                    feed_hls_audio(p, len);
                }
                hls_http_.release();
                if (fmt_ == FMT_UNKNOWN) sniff();
            }
        }
        size_t cur_buf = fmt_ == FMT_MP3 ? dec_.stream_buffered() : anext_.size;
        if (!hls_busy_ && !hls_need_key_ && !hls_key_busy_ && hls_seg_i_ < hls_nseg_ && cur_buf < AAC_CAP / 2) {
            hls_http_.set_streaming(false, false);
            hls_http_.start(s, hls_segs_[hls_seg_i_].url);
            hls_busy_ = true;
        }
        bool ready = fmt_ == FMT_MP3 ? (dec_.stream_synced() && dec_.stream_buffered() >= 2048)
                   : fmt_ == FMT_AAC ? (anext_.size >= 2048 && bcast::adts_cut(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size) > 0)
                   : false;
        if (state_ == RadioState::BUFFERING && ready) {
            if (fmt_ == FMT_AAC && !aac_open_ && !next_aac_block(true)) { if (state_ == RadioState::FAILED) return; }
            else { state_ = RadioState::PLAYING; retries_ = 0; }
        }
        if (state_ == RadioState::PLAYING) pump();
    }

    void pump() {
        if (!sink_) return;
        bool starved = false;
        if (fmt_ == FMT_AAC) { pump_aac(); return; }
        if (fmt_ == FMT_VORBIS) {
            if (!vorb_open_) return;
            frames_out_ += rs_.pump(vorb_, *sink_, volume_, starved);
            return;
        }
        frames_out_ += rs_.pump(dec_, *sink_, volume_, starved);
        if (starved) { ++underruns_; if (dec_.stream_buffered() < 1024) state_ = RadioState::BUFFERING; }
    }

    void probe_ogg(net::Stack& s) {
        if (anext_.size < 36 && http_.state() != net::http::Client::State::DONE) return;
        bool has_oggs = anext_.size >= 4 && memcmp(anext_.data, "OggS", 4) == 0;
        bool has_vorbis = false;
        for (size_t i = 0; i + 7 <= anext_.size && i < 256; ++i) {
            if (anext_.data[i] == 0x01 && memcmp(anext_.data + i + 1, "vorbis", 6) == 0) { has_vorbis = true; break; }
        }
        if (has_oggs && has_vorbis) {
            fmt_ = FMT_VORBIS;
        } else {
            char m[128] = "formato não suportado: ";
            kstd::strcat_safe(m, ogg_ct_[0] ? ogg_ct_ : "application/ogg", sizeof(m));
            kstd::strcat_safe(m, " (Ogg sem Vorbis válido)", sizeof(m));
            set_fail(m, nullptr);
            http_.cancel(s);
        }
    }

    // ---- AAC: decide o formato pelos bytes quando o Content-Type nao diz
    void sniff() {
        int k = bcast::sniff_audio(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size);
        if (k == 2) fmt_ = FMT_AAC;
        else if (k == 1 || anext_.size >= 64 * 1024) {           // MP3 (ou sem sincronismo: deixa o MP3 ressincronizar)
            fmt_ = FMT_MP3;
            dec_.stream_feed(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size);
            anext_.clear();
        }
    }
    // Move o proximo bloco de quadros ADTS completos para acur_ e abre o decodificador.
    // first = primeiro bloco (open comum); depois open_next mantem a sobreposicao MDCT.
    bool next_aac_block(bool first) {
        size_t lim = anext_.size > AAC_BLOCK ? AAC_BLOCK : anext_.size;
        size_t cut = bcast::adts_cut(reinterpret_cast<const uint8_t*>(anext_.data), lim);
        if (!cut && lim < anext_.size) cut = bcast::adts_cut(reinterpret_cast<const uint8_t*>(anext_.data), anext_.size);
        if (!cut) {
            if (anext_.size >= AAC_CAP) { anext_.clear(); ++bad_blocks_; }
            return false;
        }
        acur_.clear();
        if (!acur_.append(anext_.data, cut)) { set_fail("sem memória para o áudio AAC", nullptr); return false; }
        memmove(anext_.data, anext_.data + cut, anext_.size - cut);
        anext_.size -= cut;
        bool ok = (first || !aac_cont_) ? aac_.open(reinterpret_cast<const uint8_t*>(acur_.data), acur_.size)
                                        : aac_.open_next(reinterpret_cast<const uint8_t*>(acur_.data), acur_.size);
        aac_open_ = ok; aac_cont_ = ok;
        if (!ok) {
            if (++bad_blocks_ >= 3) { set_fail("AAC: ", aac_.error() && aac_.error()[0] ? aac_.error() : "fluxo inválido"); return false; }
        }
        return ok;
    }
    void pump_aac() {
        for (int guard = 0; guard < 3; ++guard) {
            if (!aac_open_ && !next_aac_block(false)) {
                if (state_ == RadioState::FAILED) return;
                ++underruns_; aac_cont_ = false; state_ = RadioState::BUFFERING;   // rede atrasou: volta a encher
                return;
            }
            bool starved = false;
            frames_out_ += rs_.pump(aac_, *sink_, volume_, starved);
            if (!starved) return;
            aac_open_ = false;                                   // bloco acabou: o proximo continua o fluxo
        }
    }

    void set_fail(const char* a, const char* b) {
        kstd::strcpy_safe(err_, a, sizeof(err_));
        if (b) kstd::strcat_safe(err_, b, sizeof(err_));
        state_ = RadioState::FAILED;
        finish_recording();
    }
    void set_fail_code(const char* a, int code) {
        char m[96]; kstd::strcpy_safe(m, a, sizeof(m)); kstd::cat_u64(m, static_cast<uint64_t>(code), sizeof(m));
        set_fail(m, nullptr);
    }

    enum Fmt : uint8_t { FMT_UNKNOWN, FMT_MP3, FMT_AAC, FMT_OGG_PROBE, FMT_VORBIS };
    static constexpr size_t AAC_BLOCK = 32 * 1024, AAC_CAP = 256 * 1024;
    AacDecoder        aac_{};
    kbuf              acur_{}, anext_{};                         // bloco tocando / bytes ainda por tocar
    bool              aac_open_ = false, aac_cont_ = false;
    Fmt               fmt_ = FMT_UNKNOWN;
    uint32_t          bad_blocks_ = 0;
    net::http::Client http_{};
    bcast::IcyDemux   icy_{};
    Mp3Decoder        dec_{};
    bool              dec_open_ = false, head_seen_ = false;
    Sink*             sink_ = nullptr;
    RadioState        state_ = RadioState::STOPPED;
    char url_[net::http::URL_MAX] = "", stream_url_[net::http::URL_MAX] = "";
    char station_[96] = "", title_[160] = "", err_[160] = "";
    int  volume_ = 80, retries_ = 0, list_depth_ = 0;
    uint64_t now_us_ = 0, retry_at_us_ = 0, bytes_in_ = 0, frames_out_ = 0;
    uint32_t underruns_ = 0;
    Resampler rs_{};
    // gravacao
    OmniFS*  fs_ = nullptr;
    int      rec_dir_ = -1, last_rec_node_ = -1;
    char     rec_name_[64] = "";
    kbuf     rec_{};
    bool     recording_ = false;
    size_t   last_rec_bytes_ = 0;
    // radio HLS
    static constexpr int HLS_MAX_SEG = 16;
    net::http::Client hls_http_{};
    bcast::TsDemux    hls_demux_{};
    bool     hls_mode_ = false, hls_busy_ = false, hls_list_busy_ = false, hls_have_seq_ = false, hls_ended_ = false;
    char     hls_media_url_[net::http::URL_MAX] = "";
    struct HlsSeg { char url[net::http::URL_MAX] = ""; uint64_t seq = 0; bool aes128 = false; bool has_iv = false; uint8_t iv[16] = {}; };
    VorbisDecoder     vorb_{};
    bool              vorb_open_ = false;
    char              ogg_ct_[64] = "";
    net::http::Client hls_key_http_{};
    kbuf              hls_dec_buf_{};
    bool              hls_need_key_ = false, hls_key_busy_ = false, hls_key_loaded_ = false;
    char              hls_key_uri_[net::http::URL_MAX] = "";
    uint8_t           hls_key_[16] = {};
    HlsSeg            hls_segs_[HLS_MAX_SEG]{};
    int      hls_nseg_ = 0, hls_seg_i_ = 0;
    uint64_t hls_next_seq_ = 0, hls_reload_us_ = 0;
};

} // namespace audio

