#pragma once
// Interface de placa de rede (camada de enlace) consumida pela pilha.
// Implementada por virtio_net::Driver (arch/virtio_net.hpp). Os metodos tem
// corpo padrao em vez de serem puros: o kernel e livre de runtime C++ e nao
// fornece __cxa_pure_virtual (mesmo padrao de audio::Sink).
#include "../include/types.hpp"

namespace net {

class Nic {
public:
    virtual const char*    name() const { return "nenhuma"; }
    virtual const uint8_t* mac() const { static constexpr uint8_t z[6] = {}; return z; }
    virtual bool           link_up() const { return false; }
    // Envia um quadro Ethernet completo (sem FCS). false = fila de envio cheia.
    virtual bool           send(const uint8_t*, size_t) { return false; }
    // Copia o proximo quadro recebido para `out`; 0 = nada pendente.
    virtual size_t         recv(uint8_t*, size_t) { return 0; }
};

} // namespace net

