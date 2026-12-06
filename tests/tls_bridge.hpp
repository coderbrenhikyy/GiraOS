// Ponte do roteador virtual para o servidor TLS de teste (ver tests/sock_bridge.cpp).
// Incluido por host_sim.cpp logo no inicio do namespace dos testes.
extern "C" int bridge_connect(int port);
extern "C" long bridge_send(int fd, const void* d, unsigned long n);
extern "C" long bridge_recv(int fd, void* d, unsigned long n, int wait_ms);
extern "C" void bridge_close(int fd);

struct SockBackend : vnet::Backend {
    int  open(int port) override { return bridge_connect(port); }
    long send(int fd, const uint8_t* d, size_t n) override { return bridge_send(fd, d, n); }
    long recv(int fd, uint8_t* d, size_t n, int wait_ms) override { return bridge_recv(fd, d, n, wait_ms); }
    void close(int fd) override { bridge_close(fd); }
};
SockBackend g_bridge;

// Porta do servidor TLS de teste (tls/portas.txt gravado por tests/tls_server.py).
int tls_port(const char* name) {
    kbuf f;
    if (!host_read("tls/portas.txt", f)) return 0;
    f.push(0);
    const char* p = f.data;
    int port = 0;
    size_t nl = kstd::strlen(name);
    while (*p) {
        if (!memcmp(p, name, nl) && p[nl] == ' ') { int64_t v = 0; char num[8] = {}; for (int i = 0; i < 7 && p[nl + 1 + i] >= '0' && p[nl + 1 + i] <= '9'; ++i) num[i] = p[nl + 1 + i]; kstd::parse_i64(num, v); port = static_cast<int>(v); break; }
        while (*p && *p != '\n') ++p;
        if (*p) ++p;
    }
    f.release();
    return port;
}


