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
    // escada de ponteiros sempre para tras: limite de saltos
    uint8_t lad[64] = {1, 'a', 0};
    size_t pos = 3;
    for (int k = 0; k < 20; ++k) { net::wr16(lad + pos, static_cast<uint16_t>(0xC000 | (k == 0 ? 0 : pos - 2))); pos += 2; }
    size_t nx = 0;
    CHECK(read_name(lad, pos, pos - 2, n, sizeof(n), &nx) == Err::LOOP, "DNS: mais de 16 saltos de compressao recusados");
    CHECK(read_name(lad, pos, 3 + 2 * 9, n, sizeof(n), &nx) == Err::OK && kstd::streq(n, "a") && nx == 3 + 2 * 9 + 2, "DNS: 10 saltos validos aceitos");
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
    run("ping");
    CHECK(said("uso: ping"), "ping sem destino: uso");
}

void test_net() {
    test_net_primitives();
    test_net_dns_parser();
    test_net_dhcp_parser();
    test_net_driver_and_stack();
    test_net_shell();
}
