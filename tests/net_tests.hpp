// Testes da pilha de rede (v1.2). Incluido por tests/host_sim.cpp dentro do
// namespace anonimo dos testes: usa CHECK, has_c, ufs() e o relogio virtual.
//
// Camadas cobertas:
//   1. primitivas: somas RFC 1071 (vetores conhecidos + comparacao com a
//      implementacao independente do roteador virtual), enderecos, mascaras;
//   2. leitores hostis: DNS (compressao, ciclos, truncamento, fuzzing por
//      mutacao) e DHCP (opcoes malformadas, fuzzing);
//   3. driver virtio-net real pelo caminho PCI (FakePci) + virtqueues;
//   4. ponta a ponta contra o roteador virtual: DHCP (retransmissao, NAK,
//      renovacao, expiracao, enlace), ARP (cache, fila, expiracao,
//      desistencia), ICMP (eco nos dois sentidos, inalcancavel, broadcast,
//      soma errada), UDP (multiplexacao, porta inalcancavel, soma), DNS
//      (cache, CNAME, NXDOMAIN, respostas hostis, tempo esgotado), loopback;
//   5. comandos do terminal: rede, ping, dns.
// (arch/host/vnet_sim.hpp e incluido no topo de host_sim.cpp, fora do namespace anonimo)

uint64_t net_clock() { return host_now_us(); }

void net_run(net::Stack& s, uint64_t us, uint64_t step = 200) {
    uint64_t end = host_now_us() + us;
    while (host_now_us() < end) { host_advance_us(step); s.poll(host_now_us()); }
}
template <typename F>
bool net_until(net::Stack& s, F cond, uint64_t max_us, uint64_t step = 200) {
    uint64_t end = host_now_us() + max_us;
    while (!cond()) {
        if (host_now_us() >= end) return false;
        host_advance_us(step);
        s.poll(host_now_us());
    }
    return true;
}

// Quadro Ethernet+IPv4+UDP montado a mao (injecao direta em Stack::input).
size_t mk_udp_frame(uint8_t* f, const uint8_t* dst_mac, uint32_t src, uint32_t dst, uint16_t sp, uint16_t dp,
                    const uint8_t* d, size_t n, bool good_sum) {
    memcpy(f, dst_mac, 6);
    memcpy(f + 6, vnet::Router::MAC, 6);
    net::wr16(f + 12, net::ETH_IPV4);
    uint8_t* ip = f + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45; net::wr16(ip + 2, static_cast<uint16_t>(20 + 8 + n)); ip[8] = 64; ip[9] = net::PROTO_UDP;
    net::wr32(ip + 12, src); net::wr32(ip + 16, dst);
    net::wr16(ip + 10, net::checksum(ip, 20));
    uint8_t* u = ip + 20;
    net::wr16(u, sp); net::wr16(u + 2, dp); net::wr16(u + 4, static_cast<uint16_t>(8 + n)); net::wr16(u + 6, 0);
    memcpy(u + 8, d, n);
    uint16_t c = net::udp_checksum(src, dst, u, 8 + n);
    net::wr16(u + 6, good_sum ? c : static_cast<uint16_t>(c ^ 0x1234));
    return 14 + 20 + 8 + n;
}

// Resposta DNS valida para www.giraos.test: CNAME (comprimido) + A.
size_t mk_dns_cname(uint8_t* r, uint16_t id) {
    size_t i = net::dns::build_query(r, 512, id, "www.giraos.test");
    net::wr16(r + 2, 0x8180);
    net::wr16(r + 6, 2);
    net::wr16(r + i, 0xC00C); net::wr16(r + i + 2, 5); net::wr16(r + i + 4, 1); net::wr32(r + i + 6, 300);
    size_t rdl = i + 10;                                // nome(2) tipo(2) classe(2) ttl(4) -> rdlength
    i += 12;
    size_t cn = i;
    r[i++] = 8; memcpy(r + i, "servidor", 8); i += 8;
    net::wr16(r + i, 0xC010); i += 2;                   // -> "giraos.test" da pergunta
    net::wr16(r + rdl, static_cast<uint16_t>(i - cn));
    net::wr16(r + i, static_cast<uint16_t>(0xC000 | cn)); net::wr16(r + i + 2, 1); net::wr16(r + i + 4, 1);
    net::wr32(r + i + 6, 300); net::wr16(r + i + 10, 4); net::wr32(r + i + 12, net::ipv4(198, 51, 100, 10));
    return i + 16;
}

uint64_t g_fuzz = 0x2545F4914F6CDD1DULL;
uint32_t fuzz_next() { g_fuzz ^= g_fuzz << 13; g_fuzz ^= g_fuzz >> 7; g_fuzz ^= g_fuzz << 17; return static_cast<uint32_t>(g_fuzz); }

void test_net_primitives() {
    // RFC 1071 secao 3: 00 01 f2 03 f4 f5 f6 f7 -> soma ddf2, complemento 220d
    const uint8_t v[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};
    CHECK(net::checksum(v, sizeof(v)) == 0x220D, "soma RFC 1071: vetor do proprio RFC");
    // cabecalho IPv4 classico (soma b861)
    uint8_t h[20] = {0x45, 0x00, 0x00, 0x73, 0x00, 0x00, 0x40, 0x00, 0x40, 0x11, 0xb8, 0x61, 0xc0, 0xa8, 0x00, 0x01, 0xc0, 0xa8, 0x00, 0xc7};
    CHECK(net::checksum(h, 20) == 0, "soma IPv4: cabecalho integro verifica como 0");
    h[10] = h[11] = 0;
    CHECK(net::checksum(h, 20) == 0xB861, "soma IPv4: calculo gera b861");
    // UDP: mesma resposta que a implementacao independente, inclusive tamanhos impares
    bool same = true;
    uint8_t seg[1480];
    for (int t = 0; t < 400 && same; ++t) {
        size_t n = 8 + fuzz_next() % 1400;
        for (size_t i = 0; i < n; ++i) seg[i] = static_cast<uint8_t>(fuzz_next());
        net::wr16(seg + 4, static_cast<uint16_t>(n)); net::wr16(seg + 6, 0);
        uint32_t s = fuzz_next(), d = fuzz_next();
        uint16_t mine = net::udp_checksum(s, d, seg, n);
        uint16_t ref = vnet::inet_sum(seg, n, vnet::pseudo(s, d, 17, n));
        if (mine != (ref ? ref : 0xFFFF)) same = false;
        net::wr16(seg + 6, mine);
        if (!net::udp_checksum_ok(s, d, seg, n)) same = false;
        seg[n - 1] ^= 0x40;
        if (net::udp_checksum_ok(s, d, seg, n)) same = false;     // um bit trocado e detectado
    }
    CHECK(same, "soma UDP (pseudo-cabecalho) identica a implementacao independente em 400 segmentos");
    uint32_t ip = 0;
    CHECK(net::parse_ipv4("10.0.2.15", ip) && ip == net::ipv4(10, 0, 2, 15), "parse_ipv4 aceita endereco valido");
    const char* bad[] = {"256.1.1.1", "1.2.3", "1.2.3.4.5", "01.2.3.4", "a.b.c.d", "", "1..2.3", "1.2.3.4 ", "-1.2.3.4", "1234.1.1.1"};
    bool rej = true;
    for (const char* b : bad) if (net::parse_ipv4(b, ip)) { rej = false; printf("  aceitou %s\n", b); }
    CHECK(rej, "parse_ipv4 recusa 10 formas invalidas");
    CHECK(net::mask_prefix(0xFFFFFF00u) == 24 && net::mask_prefix(0) == 0 && net::mask_prefix(0xFFFFFFFFu) == 32 && net::mask_prefix(0xFF00FF00u) == -1,
          "prefixo de mascara (e mascara nao contigua recusada)");
    char t[24];
    net::format_ip(net::ipv4(198, 51, 100, 10), t, sizeof(t));
    CHECK(kstd::streq(t, "198.51.100.10"), "format_ip");
}

void test_net_dns_parser() {
    using namespace net::dns;
    char n[NAME_MAX + 1];
    CHECK(normalize_name("WWW.GiraOS.test.", n, sizeof(n)) && kstd::streq(n, "WWW.GiraOS.test"), "nome normalizado (ponto final removido)");
    CHECK(!normalize_name("a..b", n, sizeof(n)) && !normalize_name(".a", n, sizeof(n)) && !normalize_name("a b", n, sizeof(n)) &&
          !normalize_name("", n, sizeof(n)), "nomes invalidos recusados");
    char big[300];
    for (int i = 0; i < 64; ++i) big[i] = 'x';
    big[64] = 0;
    CHECK(!normalize_name(big, n, sizeof(n)), "rotulo de 64 bytes recusado");
    for (int i = 0; i < 260; ++i) big[i] = (i % 10 == 9) ? '.' : 'y';
    big[260] = 0;
    CHECK(!normalize_name(big, n, sizeof(n)), "nome acima de 253 bytes recusado");

    uint8_t r[512];
    size_t len = mk_dns_cname(r, 0x1234);
    uint32_t ip = 0, ttl = 0;
    CHECK(parse_a(r, len, 0x1234, "www.giraos.test", ip, ttl) == Result::OK && ip == net::ipv4(198, 51, 100, 10) && ttl == 300,
          "DNS: CNAME comprimido seguido ate o registro A");
    CHECK(parse_a(r, len, 0x1234, "WWW.GIRAOS.TEST", ip, ttl) == Result::OK, "DNS: comparacao de nome sem diferenciar maiusculas");
    CHECK(parse_a(r, len, 0x9999, "www.giraos.test", ip, ttl) == Result::MISMATCH, "DNS: id diferente = MISMATCH");
    CHECK(parse_a(r, len, 0x1234, "outro.giraos.test", ip, ttl) == Result::MISMATCH, "DNS: pergunta diferente = MISMATCH");
    // truncamento em TODAS as posicoes: nunca OK, nunca leitura fora (ASan)
    bool trunc_ok = true;
    for (size_t l = 0; l < len; ++l) if (parse_a(r, l, 0x1234, "www.giraos.test", ip, ttl) == Result::OK) trunc_ok = false;
    CHECK(trunc_ok, "DNS: resposta truncada em cada um dos bytes e recusada");
    // ponteiro para si mesmo e para frente
    uint8_t loop[64];
    memcpy(loop, r, 33);                                   // cabecalho + pergunta
    net::wr16(loop + 6, 1);
    net::wr16(loop + 33, 0xC000 | 33);                     // nome = ponteiro para a propria posicao
    net::wr16(loop + 35, 1); net::wr16(loop + 37, 1); net::wr32(loop + 39, 60); net::wr16(loop + 43, 4); net::wr32(loop + 45, 0x06060606);
    CHECK(parse_a(loop, 49, 0x1234, "www.giraos.test", ip, ttl) == Result::MALFORMED, "DNS: ponteiro de compressao ciclico recusado");
    net::wr16(loop + 33, 0xC000 | 47);
    CHECK(parse_a(loop, 49, 0x1234, "www.giraos.test", ip, ttl) == Result::MALFORMED, "DNS: ponteiro para frente recusado");
    loop[33] = 0x45;                                       // rotulo de tipo reservado (0x40)
    CHECK(parse_a(loop, 49, 0x1234, "www.giraos.test", ip, ttl) == Result::MALFORMED, "DNS: rotulo de tipo reservado recusado");
    // escada de ponteiros sempre para tras: limite de saltos.
    // O rotulo-base fica no offset 12 (>= HDR): ponteiros para dentro do
    // cabecalho (< 12) sao recusados por read_name (endurecimento
    // deliberado), entao a escada nao pode comecar no offset 0.
    uint8_t lad[64] = {};
    lad[12] = 1; lad[13] = 'a'; lad[14] = 0;
    size_t pos = 15;
    for (int k = 0; k < 20; ++k) { net::wr16(lad + pos, static_cast<uint16_t>(0xC000 | (k == 0 ? 12 : pos - 2))); pos += 2; }
    size_t nx = 0;
    CHECK(read_name(lad, pos, pos - 2, n, sizeof(n), &nx) == Err::LOOP, "DNS: mais de 16 saltos de compressao recusados");
    CHECK(read_name(lad, pos, 15 + 2 * 9, n, sizeof(n), &nx) == Err::OK && kstd::streq(n, "a") && nx == 15 + 2 * 9 + 2, "DNS: 10 saltos validos aceitos");
    // NXDOMAIN, TC, SERVFAIL, nao-resposta
    uint8_t q[128];
    size_t ql = build_query(q, sizeof(q), 7, "x.test");
    net::wr16(q + 2, 0x8183);
    CHECK(parse_a(q, ql, 7, "x.test", ip, ttl) == Result::NXDOMAIN, "DNS: NXDOMAIN");
    net::wr16(q + 2, 0x8380);
    CHECK(parse_a(q, ql, 7, "x.test", ip, ttl) == Result::TRUNCATED, "DNS: bit TC");
    net::wr16(q + 2, 0x8182);
    CHECK(parse_a(q, ql, 7, "x.test", ip, ttl) == Result::SERVFAIL, "DNS: SERVFAIL");
    net::wr16(q + 2, 0x0100);
    CHECK(parse_a(q, ql, 7, "x.test", ip, ttl) == Result::MISMATCH, "DNS: consulta (QR=0) nao e aceita como resposta");
    net::wr16(q + 2, 0x8180);
    CHECK(parse_a(q, ql, 7, "x.test", ip, ttl) == Result::NO_ANSWER, "DNS: resposta sem registro A");
    // fuzzing por mutacao: 30000 variantes, sem quebra (ASan/UBSan vigiando)
    int ok_count = 0;
    for (int it = 0; it < 30000; ++it) {
        uint8_t m[512];
        memcpy(m, r, len);
        int flips = 1 + static_cast<int>(fuzz_next() % 6);
        for (int f = 0; f < flips; ++f) m[fuzz_next() % len] = static_cast<uint8_t>(fuzz_next());
        size_t l = (fuzz_next() % 8 == 0) ? fuzz_next() % (len + 1) : len;
        if (parse_a(m, l, 0x1234, "www.giraos.test", ip, ttl) == Result::OK) ++ok_count;
    }
    CHECK(ok_count < 30000, "DNS: 30000 respostas mutadas processadas sem falha de memoria");
}

void test_net_dhcp_parser() {
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x01};
    uint8_t m[400];
    size_t n = net::dhcp::build(m, sizeof(m), net::dhcp::DISCOVER, 0xCAFEBABE, mac, 0, 0, 0, 0, true);
    CHECK(n == 300 && m[0] == 1 && net::rd32(m + 4) == 0xCAFEBABE && net::rd16(m + 10) == 0x8000 && net::rd32(m + 236) == net::dhcp::MAGIC,
          "DHCP: DISCOVER com xid, flag de broadcast e magic cookie");
    // resposta valida montada a mao
    auto mk = [&](uint8_t type) {
        memset(m, 0, sizeof(m));
        m[0] = 2; m[1] = 1; m[2] = 6;
        net::wr32(m + 4, 0xCAFEBABE); net::wr32(m + 16, net::ipv4(10, 0, 2, 15));
        memcpy(m + 28, mac, 6);
        net::wr32(m + 236, net::dhcp::MAGIC);
        size_t i = 240;
        m[i++] = 53; m[i++] = 1; m[i++] = type;
        m[i++] = 1; m[i++] = 4; net::wr32(m + i, 0xFFFFFF00u); i += 4;
        m[i++] = 3; m[i++] = 8; net::wr32(m + i, net::ipv4(10, 0, 2, 2)); net::wr32(m + i + 4, net::ipv4(10, 0, 2, 1)); i += 8;
        m[i++] = 6; m[i++] = 4; net::wr32(m + i, net::ipv4(10, 0, 2, 3)); i += 4;
        m[i++] = 51; m[i++] = 4; net::wr32(m + i, 3600); i += 4;
        m[i++] = 54; m[i++] = 4; net::wr32(m + i, net::ipv4(10, 0, 2, 2)); i += 4;
        m[i++] = 255;
        return i;
    };
    size_t len = mk(net::dhcp::ACK);
    net::dhcp::Reply r;
    CHECK(net::dhcp::parse(m, len, mac, r) && r.type == net::dhcp::ACK && r.yiaddr == net::ipv4(10, 0, 2, 15) && r.mask == 0xFFFFFF00u &&
          r.router == net::ipv4(10, 0, 2, 2) && r.dns == net::ipv4(10, 0, 2, 3) && r.lease == 3600 && r.server_id == net::ipv4(10, 0, 2, 2),
          "DHCP: ACK lido (mascara, primeiro roteador, DNS, concessao, servidor)");
    const uint8_t other[6] = {1, 2, 3, 4, 5, 6};
    CHECK(!net::dhcp::parse(m, len, other, r), "DHCP: resposta para outro chaddr ignorada");
    m[241] = 200;                                          // tamanho da opcao 53 estoura a mensagem
    CHECK(!net::dhcp::parse(m, len, mac, r), "DHCP: opcao com tamanho alem do fim recusada");
    len = mk(net::dhcp::ACK);
    m[len - 1] = 0;                                        // sem OPT_END
    CHECK(!net::dhcp::parse(m, len, mac, r), "DHCP: mensagem sem fim de opcoes recusada");
    len = mk(net::dhcp::ACK);
    m[244] = 3;                                            // mascara com 3 bytes
    CHECK(!net::dhcp::parse(m, len, mac, r), "DHCP: opcao de mascara com tamanho errado recusada");
    len = mk(net::dhcp::ACK);
    uint8_t base[400];
    memcpy(base, m, len);
    for (int it = 0; it < 20000; ++it) {
        memcpy(m, base, len);
        int flips = 1 + static_cast<int>(fuzz_next() % 5);
        for (int f = 0; f < flips; ++f) m[240 + fuzz_next() % (len - 240)] = static_cast<uint8_t>(fuzz_next());
        net::dhcp::parse(m, len - (fuzz_next() % 4 == 0 ? fuzz_next() % 40 : 0), mac, r);
    }
    CHECK(true, "DHCP: 20000 mensagens mutadas processadas sem falha de memoria");
}

void test_net_driver_and_stack() {
    static vnet::Bench B;
    static net::Stack S;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x01};
    vnet::Router& R = B.dev.router;
    using vnet::Router;

    // ------------------------------------------------ driver pelo caminho PCI
    CHECK(B.init(&net_clock, mac), "virtio-net: descoberta PCI + capacidades + filas (Driver::attach real)");
    CHECK(B.status() == 15 && (B.nic.features() & virtio_net::F_MAC) && (B.nic.features() & virtio_net::F_STATUS) && !(B.nic.features() & virtio_net::F_CSUM),
          "virtio-net: DRIVER_OK com MAC+STATUS negociados (sem offload de soma)");
    CHECK(B.pci.command() & 0x4, "virtio-net: bus mastering habilitado para DMA");
    CHECK(!memcmp(B.nic.mac(), mac, 6) && has_c(B.nic.name(), "virtio-net (PCI 00:03.0)"), "virtio-net: MAC lido do espaco do dispositivo");
    CHECK(B.nic.ring_size(virtio_net::RXQ) == 64 && B.nic.rx_ring().avail_idx == 64, "virtio-net: 64 buffers de RX entregues ao dispositivo");

    // ------------------------------------------------ DHCP
    S.attach(&B.nic);
    CHECK(!S.up() && S.dhcp_state() == net::DhcpState::INIT, "pilha comeca sem endereco, DHCP em INIT");
    bool bound = net_until(S, [&] { return S.up(); }, 200000);
    CHECK(bound && S.ip() == Router::CLIENT && S.mask() == Router::MASK && S.gateway() == Router::GW && S.dns() == Router::DNS &&
          S.dhcp_state() == net::DhcpState::BOUND, "DHCP: DISCOVER->OFFER->REQUEST->ACK configura IP, mascara, gateway e DNS");
    CHECK(R.c.dhcp_discover == 1 && R.c.dhcp_request == 1 && R.c.gratuitous_arp == 1, "DHCP: uma troca completa + ARP gratuito de anuncio");
    CHECK(S.lease_remaining_s() >= 86390 && S.renew_in_s() >= 43190 && S.renew_in_s() <= 43200, "DHCP: concessao e T1 = metade da concessao");

    // ------------------------------------------------ ICMP + ARP
    uint16_t seq = 100;
    S.ping_send(Router::GW, seq);
    uint32_t rtt = 0;
    uint8_t ttl = 0;
    CHECK(net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000) &&
          S.ping_state(seq, &rtt, &ttl) == net::PingState::REPLIED && ttl == 64 && rtt >= 1000 && rtt <= 3000,
          "ping no gateway: ARP resolvido, eco respondido (RTT medido no relogio virtual)");
    uint8_t gm[6];
    CHECK(S.arp_lookup(Router::GW, gm) && !memcmp(gm, Router::MAC, 6), "ARP: MAC do gateway no cache");
    uint64_t arp_before = R.c.arp_requests;
    S.ping_send(Router::GW, ++seq);
    net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000);
    CHECK(S.ping_state(seq, &rtt) == net::PingState::REPLIED && R.c.arp_requests == arp_before && rtt < 1500, "ARP: segundo ping usa o cache (sem novo pedido)");
    S.ping_send(Router::REMOTE, ++seq);
    net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000);
    CHECK(S.ping_state(seq, &rtt) == net::PingState::REPLIED && rtt >= 12000, "ping em host remoto: roteado pelo gateway");
    S.ping_send(net::ipv4(203, 0, 113, 9), ++seq);
    net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000);
    CHECK(S.ping_state(seq) == net::PingState::UNREACHABLE, "ICMP destino inalcancavel associado ao ping certo");
    S.ping_send(Router::REMOTE_MUTE, ++seq);
    net_run(S, 3000000, 1000);
    CHECK(S.ping_state(seq) == net::PingState::WAITING, "ping sem resposta continua pendente (o chamador decide o tempo esgotado)");
    R.corrupt_next_echo = true;
    uint64_t bad0 = S.stats().rx_bad_checksum;
    S.ping_send(Router::GW, ++seq);
    net_run(S, 50000);
    CHECK(S.ping_state(seq) == net::PingState::WAITING && S.stats().rx_bad_checksum == bad0 + 1, "eco com soma ICMP errada descartado (sem falso sucesso)");
    S.ping_send(net::ipv4(127, 0, 0, 1), ++seq);
    net_run(S, 2000);
    CHECK(S.ping_state(seq) == net::PingState::REPLIED, "ping 127.0.0.1 (entrega local)");
    S.ping_send(S.ip(), ++seq);
    net_run(S, 2000);
    CHECK(S.ping_state(seq) == net::PingState::REPLIED, "ping no proprio IP");

    // lado servidor: o roteador pergunta por nos e nos pinga
    R.arp_ask_client(host_now_us());
    net_run(S, 5000);
    CHECK(R.last_arp_reply_ip == Router::CLIENT && !memcmp(R.last_arp_reply_mac, mac, 6), "ARP: responde quem pergunta pelo nosso IP");
    uint64_t ans = S.stats().echo_answered;
    R.ping_client(77, host_now_us());
    net_run(S, 5000);
    CHECK(R.c.echo_replies_from_client == 1 && R.last_echo_seq_from_client == 77 && S.stats().echo_answered == ans + 1, "ICMP: responde eco recebido");
    R.ping_broadcast(78, host_now_us());
    net_run(S, 5000);
    CHECK(R.c.echo_replies_from_client == 1, "ICMP: ignora eco enviado para broadcast (anti-smurf)");
    CHECK(R.c.bad_ip_sum == 0 && R.c.bad_icmp_sum == 0 && R.c.bad_udp_sum == 0 && R.c.short_frames == 0,
          "roteador independente nao achou soma errada nem quadro curto em nada que enviamos");

    // ARP: vizinho inexistente, fila curta e desistencia
    uint64_t drop0 = S.stats().arp_dropped;
    for (int k = 0; k < 6; ++k) S.ping_send(net::ipv4(10, 0, 2, 50), ++seq);
    CHECK(S.arp_queue_len() == 4 && S.stats().arp_dropped == drop0 + 2, "ARP: fila de espera limitada a 4 (mais antigos descartados)");
    net_run(S, 3500000, 2000);
    CHECK(S.arp_queue_len() == 0 && S.stats().arp_dropped == drop0 + 6 && !S.arp_lookup(net::ipv4(10, 0, 2, 50), nullptr),
          "ARP: 3 pedidos sem resposta -> desiste e descarta a fila");
    S.set_arp_ttl_us(2 * net::Stack::SEC);
    S.ping_send(Router::GW, ++seq);
    net_run(S, 20000);
    net_run(S, 2500000, 5000);
    CHECK(!S.arp_lookup(Router::GW, nullptr), "ARP: entrada expira");
    arp_before = R.c.arp_requests;
    S.ping_send(Router::GW, ++seq);
    net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000);
    CHECK(S.ping_state(seq) == net::PingState::REPLIED && R.c.arp_requests == arp_before + 1, "ARP: entrada expirada e resolvida de novo");
    S.set_arp_ttl_us(60 * net::Stack::SEC);

    // ------------------------------------------------ UDP
    struct Sink { int hits = 0; uint16_t port = 0, from = 0; char data[64] = {}; };
    static Sink a, b;
    a = Sink{}; b = Sink{};
    auto h = [](void* ctx, uint32_t, uint16_t sp, uint16_t dp, const uint8_t* d, size_t n) {
        Sink* k = static_cast<Sink*>(ctx);
        ++k->hits; k->port = dp; k->from = sp;
        size_t c = n < 63 ? n : 63;
        memcpy(k->data, d, c); k->data[c] = 0;
    };
    CHECK(S.udp_bind(5000, h, &a) && S.udp_bind(5001, h, &b) && !S.udp_bind(5000, h, &b), "UDP: portas ligadas (duplicada recusada)");
    S.udp_send(Router::GW, 5000, 7, reinterpret_cast<const uint8_t*>("para-a"), 6);
    S.udp_send(Router::GW, 5001, 7, reinterpret_cast<const uint8_t*>("para-b"), 6);
    net_run(S, 10000);
    CHECK(a.hits == 1 && b.hits == 1 && kstd::streq(a.data, "para-a") && kstd::streq(b.data, "para-b") && a.from == 7 && R.c.udp_echo == 2,
          "UDP: eco do gateway entregue a porta certa (multiplexacao)");
    R.udp_to_client(9, 6000, "ninguem", host_now_us());
    net_run(S, 5000);
    CHECK(R.c.port_unreach_from_client == 1, "UDP: porta sem dono responde ICMP porta inalcancavel");
    uint8_t f[200];
    size_t fl = mk_udp_frame(f, mac, Router::GW, Router::CLIENT, 7, 5000, reinterpret_cast<const uint8_t*>("x"), 1, false);
    uint64_t bad1 = S.stats().rx_bad_checksum;
    S.input(f, fl);
    CHECK(a.hits == 1 && S.stats().rx_bad_checksum == bad1 + 1, "UDP: soma errada descartada antes do destinatario");
    fl = mk_udp_frame(f, mac, Router::GW, Router::CLIENT, 7, 5000, reinterpret_cast<const uint8_t*>("ok"), 2, true);
    S.input(f, fl);
    CHECK(a.hits == 2 && kstd::streq(a.data, "ok"), "UDP: datagrama integro injetado e entregue");
    uint8_t huge[1500] = {};
    CHECK(S.udp_send(Router::GW, 5000, 7, huge, 1473) == net::SendStatus::TOO_BIG && S.udp_send(Router::GW, 5000, 7, huge, 1472) >= net::SendStatus::SENT,
          "UDP: 1472 bytes cabem num quadro, 1473 recusados (sem fragmentacao)");
    net_run(S, 5000);
    S.udp_unbind(5000); S.udp_unbind(5001);

    // quadros malformados nao derrubam nada
    uint64_t drop1 = S.stats().rx_dropped, frag0 = S.stats().rx_fragments;
    fl = mk_udp_frame(f, mac, Router::GW, Router::CLIENT, 7, 5000, reinterpret_cast<const uint8_t*>("x"), 1, true);
    uint8_t g[200];
    memcpy(g, f, fl); g[14] = 0x44;                               // IHL 4
    S.input(g, fl);
    memcpy(g, f, fl); net::wr16(g + 16, 900);                     // total maior que o quadro
    S.input(g, fl);
    memcpy(g, f, fl); g[14] = 0x65;                               // versao 6
    S.input(g, fl);
    S.input(f, 10);                                               // menor que Ethernet
    memcpy(g, f, fl); net::wr16(g + 20, 0x2000); net::wr16(g + 24, 0); net::wr16(g + 24, net::checksum(g + 14, 20));   // fragmento (MF)
    S.input(g, fl);
    CHECK(S.stats().rx_dropped >= drop1 + 4 && S.stats().rx_fragments == frag0 + 1, "quadros malformados e fragmentos descartados com contagem");
    for (int it = 0; it < 20000; ++it) {                          // fuzzing do caminho de entrada inteiro
        memcpy(g, f, fl);
        int flips = 1 + static_cast<int>(fuzz_next() % 8);
        for (int k = 0; k < flips; ++k) g[fuzz_next() % fl] = static_cast<uint8_t>(fuzz_next());
        S.input(g, fuzz_next() % 4 == 0 ? fuzz_next() % (fl + 1) : fl);
    }
    net_run(S, 10000);
    CHECK(S.up() && S.ip() == Router::CLIENT, "20000 quadros mutados injetados: pilha segue configurada e sem falha de memoria");

    // ------------------------------------------------ DNS
    uint32_t ip = 0;
    const char* err = nullptr;
    auto resolve = [&](const char* name, uint64_t max_us = 200000) {
        net::Resolve r = net::Resolve::PENDING;
        net_until(S, [&] { r = S.resolve(name, ip, &err); return r != net::Resolve::PENDING; }, max_us, 500);
        return r;
    };
    uint64_t q0 = R.c.dns_queries;
    CHECK(resolve("servidor.giraos.test") == net::Resolve::DONE && ip == Router::REMOTE && R.c.dns_queries == q0 + 1, "DNS: consulta A pelo servidor da concessao");
    uint32_t hits = S.dns_cache_hits();
    CHECK(resolve("SERVIDOR.giraos.test") == net::Resolve::DONE && ip == Router::REMOTE && R.c.dns_queries == q0 + 1 && S.dns_cache_hits() == hits + 1,
          "DNS: segunda consulta sai do cache (sem pacote)");
    CHECK(resolve("www.giraos.test") == net::Resolve::DONE && ip == Router::REMOTE, "DNS: CNAME comprimido do servidor seguido ate o A");
    CHECK(resolve("naoexiste.giraos.test") == net::Resolve::FAILED && has_c(err, "inexistente"), "DNS: NXDOMAIN informado");
    uint64_t q1 = R.c.dns_queries;
    CHECK(resolve("naoexiste.giraos.test") == net::Resolve::FAILED && R.c.dns_queries == q1, "DNS: NXDOMAIN fica em cache negativo");
    CHECK(resolve("laco.giraos.test") == net::Resolve::FAILED && has_c(err, "malformada"), "DNS: resposta com ponteiro ciclico recusada");
    CHECK(resolve("truncado.giraos.test") == net::Resolve::FAILED && has_c(err, "malformada"), "DNS: resposta cortada recusada");
    CHECK(resolve("tc.giraos.test") == net::Resolve::FAILED && has_c(err, "truncada"), "DNS: resposta com TC recusada (sem TCP)");
    q1 = R.c.dns_queries;
    uint64_t t0 = host_now_us();
    CHECK(resolve("lento.giraos.test", 10000000) == net::Resolve::FAILED && has_c(err, "tempo esgotado") && R.c.dns_queries == q1 + 3 &&
          host_now_us() - t0 >= 6900000, "DNS: 3 tentativas (1+2+4 s) e tempo esgotado");
    CHECK(S.resolve("a..b", ip, &err) == net::Resolve::FAILED && has_c(err, "invalido"), "DNS: nome invalido recusado sem enviar nada");
    CHECK(S.resolve("10.0.2.2", ip) == net::Resolve::DONE && ip == Router::GW && S.resolve("localhost", ip) == net::Resolve::DONE &&
          ip == net::ipv4(127, 0, 0, 1), "DNS: IP literal e localhost resolvidos localmente");

    // ------------------------------------------------ driver: robustez do anel
    uint64_t bad = B.nic.stats().bad;
    CHECK(B.dev.inject_bad_rx(true, 100) && B.dev.inject_bad_rx(false, 5) && B.dev.inject_bad_rx(false, 5000), "dispositivo devolve 3 buffers invalidos");
    net_run(S, 2000);
    CHECK(B.nic.stats().bad == bad + 3, "virtio-net: indice e tamanhos invalidos vindos do dispositivo descartados");
    S.ping_send(Router::GW, ++seq);
    net_until(S, [&] { return S.ping_state(seq) != net::PingState::WAITING; }, 100000);
    CHECK(S.ping_state(seq) == net::PingState::REPLIED, "virtio-net: trafego normal depois de entradas invalidas");
    B.nic.dev = nullptr;                                            // dispositivo "parado": ninguem consome TX
    uint8_t fr[60] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    memcpy(fr + 6, mac, 6);
    int accepted = 0;
    for (int k = 0; k < 70; ++k) accepted += B.nic.send(fr, sizeof(fr)) ? 1 : 0;
    CHECK(accepted == 64 && B.nic.stats().tx_full == 6, "virtio-net: anel de TX cheio recusa envio sem sobrescrever");
    B.nic.dev = &B.dev;
    B.dev.step(host_now_us());
    CHECK(B.nic.send(fr, sizeof(fr)), "virtio-net: descritores de TX recuperados do anel used");
    net_run(S, 5000);

    // ------------------------------------------------ DHCP: renovacao, forcada, NAK, expiracao, enlace
    S.request_dhcp();
    net_run(S, 20000);
    CHECK(R.c.dhcp_renew_unicast == 1 && S.dhcp_state() == net::DhcpState::BOUND && S.ip() == Router::CLIENT, "DHCP: renovacao forcada (REQUEST unicast ao servidor)");

    CHECK(B.init(&net_clock, mac), "virtio-net: reinicializacao do dispositivo");
    S.attach(&B.nic);
    R.drop_dhcp = 2;                                               // as 2 primeiras mensagens se perdem
    uint64_t t_start = host_now_us();
    net_run(S, 2500000, 2000);
    CHECK(!S.up() && S.dhcp_state() == net::DhcpState::SELECTING, "DHCP: sem OFFER continua em SELECTING");
    CHECK(net_until(S, [&] { return S.up(); }, 3000000, 2000) && host_now_us() - t_start >= 3000000 && R.c.dhcp_discover == 1,
          "DHCP: retransmite DISCOVER (1 s, 2 s) ate ser atendido");

    CHECK(B.init(&net_clock, mac), "virtio-net: reinicializacao (NAK)");
    S.attach(&B.nic);
    R.nak_next_request = true;
    CHECK(net_until(S, [&] { return S.up(); }, 5000000, 2000) && S.dhcp_naks() == 1 && R.c.dhcp_discover == 2, "DHCP: NAK volta ao DISCOVER e obtem endereco");

    CHECK(B.init(&net_clock, mac), "virtio-net: reinicializacao (concessao curta)");
    R.lease_s = 20;
    S.attach(&B.nic);
    net_until(S, [&] { return S.up(); }, 200000);
    net_run(S, 10500000, 5000);
    CHECK(R.c.dhcp_renew_unicast == 1 && S.dhcp_state() == net::DhcpState::BOUND && S.lease_remaining_s() >= 18, "DHCP: renova sozinho em T1 (metade da concessao)");
    R.drop_dhcp = 1000;                                            // servidor some
    net_run(S, 21000000, 10000);
    CHECK(!S.up() && S.ip() == 0 && (S.dhcp_state() == net::DhcpState::SELECTING || S.dhcp_state() == net::DhcpState::INIT),
          "DHCP: concessao expira sem servidor -> endereco removido, volta a procurar");
    R.drop_dhcp = 0;
    CHECK(net_until(S, [&] { return S.up(); }, 40000000, 10000), "DHCP: servidor volta e o endereco e obtido de novo");
    R.link = false;
    net_run(S, 2000);
    CHECK(!S.link() && !S.up() && S.ip() == 0, "enlace caiu: endereco descartado");
    R.link = true;
    CHECK(net_until(S, [&] { return S.up(); }, 500000), "enlace voltou: DHCP refeito");
    CHECK(kheap().check(), "heap integro apos os testes de rede");
}

void test_net_shell() {
    static vnet::Bench B;
    static net::Stack S;
    static Console con;
    static Shell sh;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x02};
    auto said = [&](const char* needle) { for (int32_t i = 0; i < con.line_count(); ++i) { Tone tn; if (has_c(con.text_at(i, tn), needle)) return true; } return false; };
    auto pump = [&](uint64_t us) { uint64_t end = host_now_us() + us; while (host_now_us() < end) { host_advance_us(500); S.poll(host_now_us()); sh.tick(); } };
    auto run = [&](const char* c) { con.clear(); sh.execute(c); };

    ShellContext ctx;
    ctx.fs = &ufs();
    ctx.net = &S;
    S.attach(nullptr);
    sh.init(ctx, &con);
    run("ping 10.0.2.2");
    CHECK(said("nenhuma placa de rede") && !sh.busy(), "ping sem placa: erro claro");
    run("rede");
    CHECK(said("Nenhuma placa de rede"), "rede sem placa: informa a ausencia");

    B.init(&net_clock, mac);
    S.attach(&B.nic);
    pump(100000);
    run("rede");
    CHECK(said("10.0.2.15/24") && said("10.0.2.2") && said("10.0.2.3") && said("52:54:00:aa:bb:02") && said("concedido por 10.0.2.2") && said("enlace ativo"),
          "rede: MAC, IP/prefixo, gateway, DNS e estado do DHCP");
    run("ping 10.0.2.2 -c 2");
    CHECK(sh.busy() && said("PING 10.0.2.2 (10.0.2.2)"), "ping: comeca sem bloquear o terminal");
    pump(2500000);
    CHECK(said("64 bytes de 10.0.2.2: seq=1 ttl=64 tempo=") && said("seq=2") && said("2 enviados, 2 recebidos, 0% de perda") && said("rtt min/med/max") && !sh.busy(),
          "ping no gateway: 2 respostas e estatisticas");
    run("ping servidor.giraos.test -c 1");
    pump(1500000);
    CHECK(said("PING servidor.giraos.test (198.51.100.10)") && said("1 recebidos"), "ping por nome: DNS + ICMP");
    run("ping naoexiste.giraos.test");
    pump(200000);
    CHECK(said("dominio inexistente") && !sh.busy(), "ping: dominio inexistente informado");
    run("ping mudo.giraos.test -c 1");
    pump(3000000);
    CHECK(said("seq=1: tempo esgotado") && said("100% de perda"), "ping: tempo esgotado por pacote e na estatistica");
    run("ping 203.0.113.9 -c 1");
    pump(1500000);
    CHECK(said("destino inalcancavel"), "ping: destino inalcancavel");
    run("ping 10.0.2.2 -c 5");
    pump(1200000);
    sh.execute("ls");
    CHECK(said("aguarde o comando de rede terminar"), "terminal recusa outro comando durante o ping");
    InputEvent cc = make_key(Key::CHAR, Mod::CTRL, 'c');
    sh.handle_key(cc);
    CHECK(!sh.busy() && said("(cancelado)"), "Ctrl+C cancela o ping e mostra o resumo");
    run("dns www.giraos.test");
    pump(200000);
    CHECK(said("www.giraos.test -> 198.51.100.10"), "dns: resolve CNAME");
    run("rede arp");
    CHECK(said("10.0.2.2") && said("52:55:0a:00:02:02"), "rede arp: tabela ARP");
    uint64_t renew = B.dev.router.c.dhcp_renew_unicast;
    run("rede renovar");
    pump(50000);
    CHECK(said("renovando") && B.dev.router.c.dhcp_renew_unicast == renew + 1, "rede renovar: REQUEST de renovacao enviado");
    run("ping -c 99 10.0.2.2");
    CHECK(said("de 1 a 20") && !sh.busy(), "ping: -c fora do limite recusado");
    run("web http://servidor.giraos.test/");
    pump(400000);
    CHECK(said("HTTP 200 · text/html; charset=utf-8") && said("Servidor de teste do GiraOS") && !sh.busy(), "web: status, tipo e comeco do corpo");
    run("web http://servidor.giraos.test/imagem.png");
    pump(400000);
    CHECK(said("image/png") && said("conteudo binario") && !said("PNG"), "web: corpo binario nao e despejado no terminal");
    run("web http://naoexiste.giraos.test/");
    pump(400000);
    CHECK(said("web: nao foi possivel encontrar o servidor"), "web: erro de DNS informado");
    run("navegador https://exemplo.test/");
    CHECK(sh.take_action() == ShellAction::OPEN_URL && kstd::streq(sh.action_url(), "https://exemplo.test/"), "navegador <url> pede para abrir o Navegador no endereco");
    run("ping");
    CHECK(said("uso: ping"), "ping sem destino: uso");
}

void test_net_url() {
    using namespace net::http;
    Url u;
    CHECK(parse_url("http://Servidor.GiraOS.test:8080/a/b?x=1#frag", u) && !u.https && kstd::streq(u.host, "servidor.giraos.test") &&
          u.port == 8080 && kstd::streq(u.path, "/a/b?x=1"), "URL: host em minusculas, porta, consulta e fragmento removido");
    CHECK(parse_url("https://exemplo.test", u) && u.https && u.port == 443 && kstd::streq(u.path, "/"), "URL: https sem caminho");
    CHECK(parse_url("http://10.0.2.2/um caminho", u) && kstd::streq(u.path, "/um%20caminho"), "URL: espaco codificado como %20");
    const char* bad[] = {"ftp://x.test/", "http://", "http://user@x.test/", "http://x.test:0/", "http://x.test:65536/", "http://x..test/", "http://[::1]/", "http://x.test:12ab/"};
    bool rej = true;
    for (const char* b : bad) if (parse_url(b, u)) { rej = false; printf("  aceitou %s\n", b); }
    CHECK(rej, "URL: 8 formas invalidas recusadas (usuario@, porta, IPv6, esquema)");
    char o[600];
    struct C { const char* ref; const char* want; };
    const C cases[] = {
        {"/sobre", "http://h.test/sobre"}, {"pagina2.html", "http://h.test/dir/pagina2.html"}, {"../z", "http://h.test/z"},
        {"./", "http://h.test/dir/"}, {"?q=1", "http://h.test/dir/doc.html?q=1"}, {"//outro.test/p", "http://outro.test/p"},
        {"https://seguro.test/", "https://seguro.test/"}, {"a/../../../b", "http://h.test/b"}, {"#topo", "http://h.test/dir/doc.html?v=2"},
    };
    bool all = true;
    for (const C& c : cases) {
        if (!resolve("http://h.test/dir/doc.html?v=2", c.ref, o, sizeof(o)) || !kstd::streq(o, c.want)) { all = false; printf("  %s -> %s (esperado %s)\n", c.ref, o, c.want); }
    }
    CHECK(all, "URL: 9 referencias relativas resolvidas como na RFC 3986");
}

void test_net_tcp_http() {
    static vnet::Bench B;
    static net::Stack S;
    static net::http::Client C;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x03};
    vnet::Router& R = B.dev.router;
    using vnet::Router;
    B.init(&net_clock, mac);
    S.attach(&B.nic);
    net_until(S, [&] { return S.up(); }, 200000);

    // ------------------------------------------------ TCP direto
    int id = S.tcp_connect(Router::REMOTE, 80);
    CHECK(id >= 0 && S.tcp_state(id) == net::TcpState::SYN_SENT, "TCP: SYN enviado");
    CHECK(net_until(S, [&] { return S.tcp_state(id) != net::TcpState::SYN_SENT; }, 200000) && S.tcp_state(id) == net::TcpState::ESTABLISHED && R.c.tcp_syn == 1,
          "TCP: aperto de mao em tres vias");
    CHECK(S.tcp_rto_us(id) == net::Stack::TCP_RTO_MIN, "TCP: RTO calculado pela RFC 6298 a partir do RTT do SYN (piso de 200 ms)");
    const char* req = "GET / HTTP/1.1\r\nHost: servidor.giraos.test\r\nConnection: close\r\n\r\n";
    CHECK(S.tcp_write(id, req, kstd::strlen(req)) == kstd::strlen(req), "TCP: requisicao aceita no buffer de envio");
    static char resp[8192];
    size_t got = 0;
    net_until(S, [&] { got += S.tcp_read(id, resp + got, sizeof(resp) - 1 - got); return S.tcp_eof(id); }, 500000);
    resp[got] = 0;
    CHECK(kstd::starts_with(resp, "HTTP/1.1 200 OK") && has_c(resp, "Servidor de teste do GiraOS") && S.tcp_state(id) == net::TcpState::CLOSE_WAIT,
          "TCP: resposta completa recebida e FIN do servidor (CLOSE_WAIT)");
    S.tcp_close(id);
    net_run(S, 100000);
    CHECK(S.tcp_state(id) == net::TcpState::CLOSED && R.c.tcp_closed_clean == 1 && R.open_tcp() == 0, "TCP: fechamento limpo nos dois lados (FIN/ACK)");
    CHECK(R.c.bad_tcp_sum == 0 && R.c.bad_ip_sum == 0, "TCP: servidor independente nao achou soma errada");

    id = S.tcp_connect(Router::REMOTE, 81);
    net_until(S, [&] { return S.tcp_state(id) != net::TcpState::SYN_SENT; }, 200000);
    CHECK(S.tcp_state(id) == net::TcpState::CLOSED && has_c(S.tcp_error(id), "recusada"), "TCP: porta fechada -> conexao recusada (RST)");
    S.tcp_close(id);
    uint64_t rtx0 = S.tcp_stats().retransmits;
    id = S.tcp_connect(Router::REMOTE_MUTE, 80);
    uint64_t t0 = host_now_us();
    net_until(S, [&] { return S.tcp_state(id) != net::TcpState::SYN_SENT; }, 40000000, 5000);
    CHECK(S.tcp_state(id) == net::TcpState::CLOSED && has_c(S.tcp_error(id), "tempo esgotado ao conectar") && S.tcp_stats().retransmits == rtx0 + 5 &&
          host_now_us() - t0 >= 30000000, "TCP: SYN sem resposta reenviado 4 vezes (1+2+4+8+16 s) e desiste");
    S.tcp_close(id);

    // controle de fluxo: leitor lento esvazia 4 KiB a cada 10 ms
    id = S.tcp_connect(Router::REMOTE, 80);
    net_until(S, [&] { return S.tcp_state(id) == net::TcpState::ESTABLISHED; }, 200000);
    const char* rq = "GET /grande HTTP/1.1\r\nHost: servidor.giraos.test\r\n\r\n";
    S.tcp_write(id, rq, kstd::strlen(rq));
    static kbuf all;
    all.clear();
    uint8_t chunk[4096];
    net_until(S, [&] {
        static uint64_t last = 0;
        if (host_now_us() - last >= 10000) { last = host_now_us(); size_t n = S.tcp_read(id, chunk, sizeof(chunk)); all.append(chunk, n); }
        return S.tcp_eof(id);
    }, 5000000, 500);
    const char* body = nullptr;
    for (size_t i = 0; i + 3 < all.size; ++i) if (!memcmp(all.data + i, "\r\n\r\n", 4)) { body = all.data + i + 4; break; }
    bool exact = body && all.size - static_cast<size_t>(body - all.data) == Router::BIG_LEN;
    for (size_t i = 0; exact && i < Router::BIG_LEN; ++i) exact = static_cast<uint8_t>(body[i]) == Router::big_byte(i);
    CHECK(exact, "TCP: 200 000 bytes recebidos em ordem e identicos ao gerador do servidor");
    CHECK(R.c.zero_window_seen >= 1, "TCP: janela zero anunciada quando o leitor atrasa e reaberta depois (controle de fluxo)");
    S.tcp_close(id);
    net_run(S, 100000);

    // segmento fora de conexao -> RST do cliente
    uint64_t rst0 = R.c.tcp_rst_from_client;
    R.tcp_stray_to_client(50000, host_now_us());
    net_run(S, 30000);
    CHECK(R.c.tcp_rst_from_client == rst0 + 1, "TCP: segmento para conexao inexistente recebe RST");

    // ------------------------------------------------ HTTP
    auto fetch = [&](const char* url, uint64_t max_us = 3000000) {
        C.start(S, url);
        net_until(S, [&] { C.poll(S); return !C.busy(); }, max_us, 500);
        return C.state() == net::http::Client::State::DONE;
    };
    auto body_has = [&](const char* n) { kbuf& b = const_cast<kbuf&>(C.body()); b.push(0); b.size--; return has_c(b.data, n); };
    CHECK(fetch("http://servidor.giraos.test/") && C.status() == 200 && net::http::starts_ci(C.content_type(), "text/html") &&
          body_has("Ol\xc3\xa1 pela rede!") && C.content_length() == static_cast<int64_t>(C.body().size), "HTTP: GET com Content-Length");
    CHECK(fetch("http://servidor.giraos.test/grande") && C.body().size == Router::BIG_LEN && Router::big_byte(123457) == static_cast<uint8_t>(C.body().data[123457]),
          "HTTP: corpo de 200 000 bytes");
    CHECK(fetch("http://servidor.giraos.test/chunked") && C.was_chunked() && body_has("Corpo enviado em tr\xc3\xaas blocos.") && body_has("</html>") &&
          !body_has("X-Fim"), "HTTP: chunked (com extensao e trailer) decodificado");
    CHECK(fetch("http://servidor.giraos.test/redir") && C.redirects() == 1 && kstd::streq(C.url(), "http://servidor.giraos.test/sobre") && body_has("Sobre"),
          "HTTP: redirecionamento 302 seguido");
    CHECK(!fetch("http://servidor.giraos.test/laco") && has_c(C.error(), "redirecionamentos demais"), "HTTP: laco de redirecionamento interrompido em 5");
    CHECK(!fetch("http://servidor.giraos.test/seguro") && C.redirects() == 1 && has_c(C.error(), "recusada"), "HTTP: redirecionamento para https:// seguido (porta 443 fechada neste roteador)");
    CHECK(!fetch("https://servidor.giraos.test/") && has_c(C.error(), "recusada"), "HTTP: https:// tenta a porta 443");
    CHECK(fetch("http://servidor.giraos.test/fecha") && C.content_length() == -1 && body_has("corpo ate o fechamento"), "HTTP: corpo delimitado pelo fechamento");
    CHECK(!fetch("http://servidor.giraos.test/curto") && has_c(C.error(), "antes do fim"), "HTTP: Content-Length maior que o enviado = erro");
    CHECK(!fetch("http://servidor.giraos.test/reset") && has_c(C.error(), "reiniciada"), "HTTP: RST no meio da resposta = erro");
    CHECK(fetch("http://servidor.giraos.test/naoexiste") && C.status() == 404 && body_has("404"), "HTTP: 404 com corpo");
    CHECK(fetch("http://servidor.giraos.test/imagem.png") && kstd::streq(C.content_type(), "image/png"), "HTTP: tipo de conteudo informado");
    CHECK(!fetch("http://naoexiste.giraos.test/") && has_c(C.error(), "encontrar o servidor"), "HTTP: dominio inexistente");
    CHECK(!fetch("http://servidor.giraos.test:81/") && has_c(C.error(), "recusada"), "HTTP: porta fechada");
    CHECK(!fetch("http://servidor.giraos.test/cl-duplicado") && has_c(C.error(), "malformada"), "HTTP: Content-Length duplicado e divergente recusado");
    CHECK(!fetch("http://servidor.giraos.test/chunk-ruim") && has_c(C.error(), "chunked malformada"), "HTTP: tamanho de bloco invalido recusado");
    CHECK(!fetch("http://servidor.giraos.test/chunk-enorme") && has_c(C.error(), "grande demais"), "HTTP: bloco chunked gigante recusado");
    CHECK(!fetch("http://exa mple.test/") && has_c(C.error(), "invalido"), "HTTP: endereco invalido");
    uint64_t r0 = S.tcp_stats().retransmits;
    R.drop_client_tcp_data = 1;
    CHECK(fetch("http://servidor.giraos.test/", 5000000) && R.c.dropped_client_data == 1 && S.tcp_stats().retransmits > r0, "TCP: requisicao perdida e retransmitida pelo cliente");
    uint64_t ooo = S.tcp_stats().out_of_order;
    R.skip_server_segment = 3;
    CHECK(fetch("http://servidor.giraos.test/grande", 5000000) && C.body().size == Router::BIG_LEN && S.tcp_stats().out_of_order > ooo && R.c.server_retransmits >= 1,
          "TCP: segmento do servidor perdido -> fora de ordem descartado, ACK duplicado e recuperacao");
    bool same = C.body().size == Router::BIG_LEN;
    for (size_t i = 0; same && i < Router::BIG_LEN; ++i) same = static_cast<uint8_t>(C.body().data[i]) == Router::big_byte(i);
    CHECK(same, "TCP: conteudo identico mesmo com perda");
    C.release();

    // fuzzing: segmentos TCP mutados para a porta 80 do cliente
    uint8_t f[200];
    uint8_t seg[40] = {};
    net::wr16(seg, 80); net::wr16(seg + 2, 49999); net::wr32(seg + 4, 1); net::wr32(seg + 8, 2); seg[12] = 5 << 4; seg[13] = 0x18; net::wr16(seg + 14, 1000);
    memcpy(seg + 20, "dados de fuzz", 13);
    for (int it = 0; it < 20000; ++it) {
        uint8_t m[40];
        memcpy(m, seg, 33);
        int flips = 1 + static_cast<int>(fuzz_next() % 6);
        for (int k = 0; k < flips; ++k) m[fuzz_next() % 33] = static_cast<uint8_t>(fuzz_next());
        size_t n = 33;
        memcpy(f, mac, 6); memcpy(f + 6, Router::MAC, 6); net::wr16(f + 12, net::ETH_IPV4);
        uint8_t* ip = f + 14;
        memset(ip, 0, 20); ip[0] = 0x45; net::wr16(ip + 2, static_cast<uint16_t>(20 + n)); ip[8] = 64; ip[9] = net::PROTO_TCP;
        net::wr32(ip + 12, Router::REMOTE); net::wr32(ip + 16, Router::CLIENT); net::wr16(ip + 10, net::checksum(ip, 20));
        net::wr16(m + 16, 0);
        net::wr16(m + 16, net::csum_fold(net::csum_partial(m, n, net::pseudo_sum(Router::REMOTE, Router::CLIENT, net::PROTO_TCP, n))));
        memcpy(ip + 20, m, n);
        S.input(f, 14 + 20 + n);
    }
    net_run(S, 50000);
    CHECK(fetch("http://servidor.giraos.test/sobre") && body_has("Sobre o servidor"), "TCP: 20 000 segmentos mutados sem falha; HTTP segue funcionando");
    C.release();
    CHECK(kheap().check(), "heap integro apos TCP/HTTP");
}

void test_net() {
    test_net_primitives();
    test_net_dns_parser();
    test_net_dhcp_parser();
    test_net_driver_and_stack();
    test_net_shell();
    test_net_url();
    test_net_tcp_http();
}

