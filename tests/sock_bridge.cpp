// Ponte entre o roteador virtual do simulador e um socket TCP real do Linux
// (para falar com o servidor TLS de teste em Python/OpenSSL). Unidade de
// traducao separada: inclui so cabecalhos do sistema, nunca os do GiraOS.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

extern "C" int bridge_connect(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) { close(fd); return -1; }
    return fd;
}

extern "C" long bridge_send(int fd, const void* d, unsigned long n) {
    unsigned long done = 0;
    while (done < n) {
        ssize_t w = send(fd, static_cast<const char*>(d) + done, n - done, MSG_NOSIGNAL);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; }
        done += static_cast<unsigned long>(w);
    }
    return static_cast<long>(done);
}

// >0 bytes lidos, 0 nada (ainda), -1 conexao fechada pelo servidor.
extern "C" long bridge_recv(int fd, void* d, unsigned long n, int wait_ms) {
    pollfd p{fd, POLLIN, 0};
    int r = poll(&p, 1, wait_ms);
    if (r <= 0) return 0;
    ssize_t k = recv(fd, d, n, 0);
    if (k > 0) return k;
    if (k == 0) return -1;
    return (errno == EAGAIN || errno == EINTR) ? 0 : -1;
}

extern "C" void bridge_close(int fd) { if (fd >= 0) close(fd); }
