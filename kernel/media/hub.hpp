#pragma once
// GiraOS Elite v1.9 — central de midia ao vivo: um Radio e uma TV globais, que continuam
// tocando com a janela fechada e podem ser controlados pelo app Conectividade e pelos
// comandos `radio` e `tv` do terminal. A saida de audio e exclusiva: iniciar o radio
// para a TV e a musica local (e vice-versa), para nao misturar fluxos no mesmo DMA.
#include "../audio/radio.hpp"
#include "../audio/player.hpp"
#include "iptv.hpp"

namespace media {

class Hub {
public:
    void init(audio::Player* music, audio::Sink* sink) { music_ = music; sink_ = sink; radio_.set_sink(sink); tv_.set_sink(sink); }
    audio::RadioPlayer& radio() { return radio_; }
    iptv::TvPlayer&     tv() { return tv_; }
    audio::Sink*        sink() const { return sink_; }

    void play_radio(net::Stack& s, const char* url, const char* name = nullptr) {
        tv_.stop(s);
        if (music_) music_->stop();
        radio_.play(s, url, name);
    }
    void play_tv(net::Stack& s, const char* url, const char* name = nullptr) {
        radio_.stop(s);
        if (music_) music_->stop();
        tv_.play(s, url, name);
    }
    void stop_all(net::Stack& s) { radio_.stop(s); tv_.stop(s); }
    bool active() const { return radio_.state() != audio::RadioState::STOPPED || tv_.state() != iptv::TvState::STOPPED; }

    void poll(net::Stack& s, uint64_t now_us) {
        if (radio_.state() != audio::RadioState::STOPPED) radio_.poll(s, now_us);
        if (tv_.state() != iptv::TvState::STOPPED) tv_.poll(s, now_us);
    }
private:
    audio::RadioPlayer radio_{};
    iptv::TvPlayer     tv_{};
    audio::Player*     music_ = nullptr;
    audio::Sink*       sink_ = nullptr;
};

// Construido sob demanda em armazenamento estatico (o kernel nao roda construtores
// globais; o decodificador H.264 guarda ponteiros para si e nao e constinit).
inline Hub& hub() {
    alignas(Hub) static unsigned char mem[sizeof(Hub)];
    static Hub* h = nullptr;
    if (!h) h = new (mem) Hub();
    return *h;
}

} // namespace media

