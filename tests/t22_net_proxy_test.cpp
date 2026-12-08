#include "../net/tls_proxy.hpp"
#include "../net/ipv4_reasm.hpp"
#include <stdio.h>

int main() {
    // 1. tls_proxy: nao trunca silenciosamente
    tls_proxy::Config cfg{};
    cfg.enabled = true;
    char tiny[70]{};
    if (tls_proxy::build_connect_request("muito-longo-subdominio.exemplo.interno.giraos.local", 443, cfg, tiny, sizeof(tiny)) != 0) {
        printf("FAIL: tls_proxy truncou silenciosamente!\n"); return 1;
    }
    // Recusa Basic sem TLS e sem opt-in
    kstd::strcpy_safe(cfg.basic_auth_b64, "dXNlcjpwYXNz", sizeof(cfg.basic_auth_b64));
    char buf[512]{};
    if (tls_proxy::build_connect_request("example.com", 443, cfg, buf, sizeof(buf)) != 0) {
        printf("FAIL: Basic enviado sem TLS e sem consentimento!\n"); return 1;
    }
    cfg.proxy_uses_tls = true;
    if (tls_proxy::build_connect_request("example.com", 443, cfg, buf, sizeof(buf)) == 0) {
        printf("FAIL: CONNECT valido com TLS falhou!\n"); return 1;
    }
    cfg.wipe_credentials();
    for (size_t i = 0; i < sizeof(cfg.basic_auth_b64); ++i) {
        if (cfg.basic_auth_b64[i] != 0) { printf("FAIL: wipe_credentials incompleto\n"); return 1; }
    }
    // Status estrito
    const char* bad_resp = "HTTP/1.1 2000 OK\r\n\r\n";
    if (tls_proxy::parse_connect_response(reinterpret_cast<const uint8_t*>(bad_resp), kstd::strlen(bad_resp)).ok) {
        printf("FAIL: status 2000 aceito!\n"); return 1;
    }
    const char* ok_resp = "HTTP/1.1 200 Connection Established\r\n\r\n";
    if (!tls_proxy::parse_connect_response(reinterpret_cast<const uint8_t*>(ok_resp), kstd::strlen(ok_resp)).ok) {
        printf("FAIL: status 200 valido rejeitado!\n"); return 1;
    }

    // 2. IPv4 reassembly: fora de ordem OK, sobreposicao REJEITADA, timeout OK
    net_hardening::Ipv4Reassembler r{};
    uint8_t out[64]{};
    const uint8_t f0[8] = {'A','B','C','D','E','F','G','H'};
    const uint8_t f1[8] = {'I','J','K','L','M','N','O','P'};
    if (r.feed(1, 2, 100, 17, 8, false, f1, 8, 1000, out, sizeof(out)) != 0) { printf("FAIL: prematuro\n"); return 1; }
    if (r.feed(1, 2, 100, 17, 0, true, f0, 8, 1010, out, sizeof(out)) != 16) { printf("FAIL: remontagem falhou\n"); return 1; }
    if (memcmp(out, "ABCDEFGHIJKLMNOP", 16) != 0) { printf("FAIL: dados remontados errados\n"); return 1; }
    // Sobreposicao (Teardrop)
    r.feed(1, 2, 101, 17, 0, true, f0, 8, 2000, out, sizeof(out));
    if (r.feed(1, 2, 101, 17, 4, false, f1, 8, 2005, out, sizeof(out)) != 0 || r.rejected_overlap() != 1) {
        printf("FAIL: sobreposicao IPv4 nao bloqueada!\n"); return 1;
    }

    // 3. TCP Listener + SYN cookies
    net_hardening::TcpServerListener srv{};
    uint8_t sec[32]{}; for (int i = 0; i < 32; ++i) sec[i] = uint8_t(i * 11 + 3);
    srv.init(sec, 8080);
    uint32_t cookie = srv.make_syn_cookie(0x0A000001u, 54321, 1000, 7);
    if (srv.accept_ack(0x0A000001u, 54321, 1001, cookie + 2, 7) >= 0) { printf("FAIL: SYN cookie forjado aceito!\n"); return 1; }
    int cid = srv.accept_ack(0x0A000001u, 54321, 1001, cookie + 1, 7);
    if (cid < 0) { printf("FAIL: SYN cookie valido rejeitado!\n"); return 1; }
    srv.on_fin(cid, 5000);
    srv.tick(40000);

    printf("PASS: T-22 tls_proxy + IPv4 reassembly + TCP SYN cookies ok\n");
    return 0;
}
