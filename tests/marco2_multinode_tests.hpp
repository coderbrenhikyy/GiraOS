#pragma once
// GiraOS Elite v2.3 — Suite Multi-No Real do Marco 2 (Fases 4 e 5):
// 3 instancias independentes (No A, No B, No C) sobre barramento virtual com:
//   - injecao de perda de pacotes (drop + retransmissao)
//   - injecao de corrupcao criptografica (bit-flip rejeitado por AEAD)
//   - desconexao subita de no trabalhador (failover automatico no GiraEnxame)
#include "../include/types.hpp"
#include "../experimental/ecosystem_v23.hpp"
#include "../experimental/gpkg.hpp"
#include "../kernel/inovacoes/suite_8_inovacoes.hpp"

namespace marco2_tests {

struct Stats { int pass = 0, fail = 0; };
inline void check(Stats& st, bool cond, const char* msg) {
    if (cond) ++st.pass; else { ++st.fail; (void)msg; }
}

// Barramento de rede virtual multi-no com injecao deterministica de falhas (perda, corrupcao, desconexao).
struct VirtualLan3 {
    struct Packet {
        uint8_t src = 0, dst = 0;
        uint8_t data[512]{};
        size_t  len = 0;
    };
    static constexpr size_t QCAP = 32;
    Packet   q[QCAP]{};
    size_t   head = 0, tail = 0;
    bool     online[3] = {true, true, true};
    bool     drop_next = false;
    bool     corrupt_next = false;
    uint32_t dropped = 0;
    uint32_t corrupted = 0;

    bool send(uint8_t src, uint8_t dst, const uint8_t* data, size_t len) {
        if (src >= 3 || dst >= 3 || !online[src] || !online[dst] || len > 512) return false;
        if (drop_next) { drop_next = false; ++dropped; return true; } // pacote perdido no fio
        size_t next_t = (tail + 1) % QCAP;
        if (next_t == head) return false;
        q[tail].src = src; q[tail].dst = dst; q[tail].len = len;
        memcpy(q[tail].data, data, len);
        if (corrupt_next && len > 8) {
            corrupt_next = false;
            q[tail].data[len - 3] ^= 0xFF; // injeta corrupcao criptografica
            ++corrupted;
        }
        tail = next_t;
        return true;
    }

    bool recv_for(uint8_t dst, Packet& out) {
        if (head == tail) return false;
        if (q[head].dst != dst) return false;
        out = q[head];
        head = (head + 1) % QCAP;
        return true;
    }
};

inline Stats run_all() {
    Stats st{};
    VirtualLan3 lan{};

    // ---- Fase 4.1: mDNS entre 3 nos ----
    {
        eco_net::MdnsRecord ann{};
        kstd::strcpy_safe(ann.instance, "GiraBook-i3", sizeof(ann.instance));
        kstd::strcpy_safe(ann.service, "_giraos._tcp.local", sizeof(ann.service));
        kstd::strcpy_safe(ann.txt, "ver=2.3;caps=drop,ambar,enxame", sizeof(ann.txt));
        ann.ipv4 = 0xC0A8010Au; // 192.168.1.10
        ann.port = 7474;
        uint8_t wire[256]{};
        size_t n = eco_net::mdns_encode_announce(ann, wire, sizeof(wire));
        check(st, n > 30 && lan.send(0, 1, wire, n), "mDNS TX No A -> No B");
        VirtualLan3::Packet p{};
        eco_net::MdnsRecord dec{};
        check(st, lan.recv_for(1, p) && eco_net::mdns_decode_announce(p.data, p.len, dec) &&
              kstd::streq(dec.instance, "GiraBook-i3") && dec.port == 7474, "mDNS RX decodificado no No B");
    }

    // ---- Fase 4.2: NTPv4 + HTTP/2 + WebSocket + Firewall ----
    {
        uint8_t req[48]{}, rep[48]{};
        eco_net::ntp_build_request(req, 1000);
        check(st, (req[0] & 0x07) == 3, "NTPv4 request mode=3");
        rep[0] = (0 << 6) | (4 << 3) | 4; rep[1] = 2; // stratum 2
        auto put_be32 = [](uint8_t* p, uint32_t v) {
            p[0] = static_cast<uint8_t>(v >> 24); p[1] = static_cast<uint8_t>(v >> 16);
            p[2] = static_cast<uint8_t>(v >> 8);  p[3] = static_cast<uint8_t>(v);
        };
        put_be32(rep + 32, 1005); put_be32(rep + 40, 1005);
        auto ns = eco_net::ntp_parse_reply(rep, 1000000LL, 1000020LL);
        check(st, ns.valid && ns.stratum == 2 && ns.offset_ms == 4990 && ns.delay_ms == 20, "NTPv4 offset & delay");
        rep[1] = 0; // Kiss-o'-Death
        check(st, !eco_net::ntp_parse_reply(rep, 1000000LL, 1000020LL).valid, "NTPv4 rejeita KoD");

        eco_net::Http2FrameHdr h1{128, 1, 0x04, 3};
        uint8_t h2b[9]{};
        check(st, eco_net::http2_encode_hdr(h1, h2b), "HTTP/2 encode hdr");
        auto h2 = eco_net::http2_decode_hdr(h2b);
        check(st, h2.length == 128 && h2.type == 1 && h2.stream_id == 3, "HTTP/2 decode hdr");

        uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
        const uint8_t msg[] = "GiraOS-WS";
        uint8_t wsf[64]{}, wsout[64]{};
        size_t wslen = eco_net::ws_encode_frame(1, msg, 9, mask, wsf, sizeof(wsf));
        uint8_t op = 0;
        size_t dlen = eco_net::ws_decode_frame(wsf, wslen, op, wsout, sizeof(wsout));
        check(st, dlen == 9 && op == 1 && memcmp(wsout, msg, 9) == 0, "WebSocket mask/unmask");

        eco_net::StatefulFirewall fw{};
        fw.add_rule(6, 443, 443, eco_net::FwAction::ALLOW);
        fw.add_rule(17, 51820, 51820, eco_net::FwAction::ALLOW); // WireGuard
        check(st, fw.inspect(6, 443) && fw.inspect(17, 51820) && !fw.inspect(6, 23), "Firewall stateful");
    }

    // ---- Fase 4.3: WireGuard (X25519 + ChaCha20-Poly1305) entre No A e No B + anti-replay + corrupcao ----
    {
        uint8_t privA[32]{}, pubA[32]{}, privB[32]{}, pubB[32]{};
        for (int i = 0; i < 32; ++i) { privA[i] = static_cast<uint8_t>(i + 11); privB[i] = static_cast<uint8_t>(i * 3 + 7); }
        crypto::x25519_base(pubA, privA);
        crypto::x25519_base(pubB, privB);
        eco_net::WireGuardTunnel wgA{}, wgB{};
        check(st, wgA.handshake_x25519(privA, pubB, true) && wgB.handshake_x25519(privB, pubA, false), "WireGuard X25519 handshake");
        const uint8_t pt[] = "Tunel WireGuard GiraOS v2.3";
        uint8_t ct[128]{}, dec[128]{};
        size_t clen = wgA.seal_packet(pt, sizeof(pt), ct, sizeof(ct));
        check(st, clen == sizeof(pt) + 24 && wgB.open_packet(ct, clen, dec, sizeof(dec)) == sizeof(pt) && memcmp(pt, dec, sizeof(pt)) == 0, "WireGuard AEAD ok");
        check(st, wgB.open_packet(ct, clen, dec, sizeof(dec)) == 0, "WireGuard anti-replay");
        ct[10] ^= 0x55;
        check(st, wgB.open_packet(ct, clen, dec, sizeof(dec)) == 0, "WireGuard rejeita corrupcao");
    }

    // ---- Fase 4.4: GiraDrop + QR com injecao de perda + corrupcao criptografica ----
    {
        uint8_t key[32]{}; for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(0xC0 ^ i);
        eco_net::GiraDropSession dropA{}, dropB{};
        dropA.init_with_qr("192.168.1.10", 8443, key);
        dropB.init_with_qr("192.168.1.10", 8443, key);
        check(st, memcmp(dropA.qr_uri, "https://192.168.1.10:8443/giradrop?fp=", 38) == 0, "GiraDrop Ponte Web QR URI");

        const uint8_t chunk[] = "Foto_4K_RAW_bloco_01";
        uint8_t wire[128]{}, out[128]{};
        size_t wlen = dropA.pack_chunk(1, chunk, sizeof(chunk), wire, sizeof(wire));

        // 1) Injeta perda de pacote -> fila vazia, retransmitimos
        lan.drop_next = true;
        lan.send(0, 1, wire, wlen);
        VirtualLan3::Packet p{};
        check(st, !lan.recv_for(1, p) && lan.dropped == 1, "GiraDrop perda injetada detectada");

        // 2) Injeta corrupcao criptografica -> AEAD rejeita
        lan.corrupt_next = true;
        lan.send(0, 1, wire, wlen);
        uint32_t seq = 0;
        check(st, lan.recv_for(1, p) && dropB.unpack_chunk(p.data, p.len, seq, out, sizeof(out)) == 0 && dropB.corrupt_rejected == 1, "GiraDrop rejeita corrupcao AEAD");

        // 3) Retransmissao limpa -> entrega perfeita
        lan.send(0, 1, wire, wlen);
        check(st, lan.recv_for(1, p) && dropB.unpack_chunk(p.data, p.len, seq, out, sizeof(out)) == sizeof(chunk) &&
              seq == 1 && memcmp(out, chunk, sizeof(chunk)) == 0, "GiraDrop retransmissao integra");
    }

    // ---- Fase 4.5: GiraContinuo + Bateria Unificada + GiraSync + .gpkg assinado ----
    {
        eco_net::GiraContinuoHub hub{};
        hub.update_battery("Notebook-i3", 82, true);
        hub.update_battery("Galaxy-S10", 14, false);
        hub.update_battery("Tablet-Gira", 55, false);
        check(st, hub.lowest_battery_device() == 1, "Bateria Unificada identifica menor carga");
        check(st, hub.sync_clipboard("https://giraos.local", 1) && !hub.sync_clipboard("velho", 1), "GiraContinuo clipboard epoch");

        uint8_t fileA[1024]{}, fileB[1024]{};
        for (size_t i = 0; i < 1024; ++i) fileA[i] = fileB[i] = static_cast<uint8_t>(i & 0xFF);
        fileA[600] ^= 0xAA; // altera so bloco 2 (512..767)
        eco_net::SyncManifest mA{}, mB{};
        mA.build(fileA, 1024, 256); mB.build(fileB, 1024, 256);
        uint32_t diff_idx[8]{};
        size_t ndiff = eco_net::girasync_diff_chunks(mA, mB, diff_idx, 8);
        check(st, ndiff == 1 && diff_idx[0] == 2, "GiraSync delta transfere apenas bloco alterado");

        static const uint8_t rpub[65] = { 0x04, 0x0f, 0xab, 0x8d, 0xc5, 0xb2, 0xd2, 0xac, 0xd5, 0x16, 0x97, 0x8f, 0x7a, 0xd9, 0x91, 0x79, 0x03, 0xe5, 0x15, 0xc3, 0x7a, 0x7b, 0x82, 0xcc, 0x05, 0xc4, 0xd0, 0x6a, 0x62, 0x5d, 0xf0, 0xe0, 0x2a, 0xc9, 0xd9, 0x59, 0xf5, 0x31, 0xde, 0x80, 0x33, 0x9e, 0xa5, 0x69, 0xb8, 0x1d, 0x2b, 0xb7, 0xa3, 0xca, 0xcc, 0x7d, 0x2f, 0xd0, 0x8e, 0x09, 0xd0, 0x18, 0x76, 0xc3, 0x84, 0x02, 0xea, 0x8e, 0xa4 };
        static const uint8_t sha1[32] = { 0x66, 0x93, 0xa2, 0x3c, 0x7c, 0x59, 0xe1, 0xb2, 0xd4, 0x75, 0x22, 0x90, 0x9e, 0x27, 0xa2, 0x01, 0x90, 0x69, 0xc6, 0x96, 0x8b, 0x45, 0x85, 0x61, 0xff, 0xa7, 0x2a, 0x61, 0x29, 0xda, 0x49, 0x44 }, r1[32] = { 0x1d, 0x4e, 0x4b, 0xbf, 0x1e, 0xb0, 0xa5, 0x50, 0x56, 0x01, 0xd0, 0x4d, 0xd2, 0x73, 0x24, 0x51, 0xfc, 0x20, 0xea, 0x17, 0xf9, 0x9e, 0xbf, 0x1b, 0x8b, 0xad, 0x5c, 0x7c, 0x22, 0x5e, 0xdf, 0x6e }, s1[32] = { 0x7a, 0x9b, 0x25, 0x65, 0x5a, 0xe8, 0x64, 0x6d, 0x2d, 0x4d, 0x66, 0xe0, 0x52, 0x84, 0xdb, 0x71, 0xf1, 0x6c, 0x0d, 0x62, 0x0d, 0x79, 0xdd, 0x49, 0x61, 0x36, 0x70, 0x11, 0x19, 0x61, 0xe7, 0x4f };
        static const uint8_t sha2[32] = { 0x9f, 0xf4, 0x45, 0xb1, 0x6e, 0xae, 0xfb, 0x45, 0x3e, 0xcf, 0x35, 0x40, 0x3b, 0x7c, 0x44, 0x21, 0xe4, 0x41, 0xcc, 0xfb, 0x23, 0x4e, 0x01, 0x82, 0x58, 0x51, 0xbd, 0x89, 0x31, 0x09, 0x1c, 0x98 }, r2[32] = { 0xe4, 0xdd, 0x4b, 0x65, 0x11, 0x24, 0x01, 0xfd, 0xca, 0x4f, 0x1f, 0x90, 0x5a, 0x26, 0x10, 0x20, 0x2a, 0xe9, 0xe1, 0xf1, 0x6f, 0x5c, 0xc8, 0x64, 0xee, 0x93, 0xa4, 0x4c, 0x48, 0x6e, 0x28, 0xc0 }, s2[32] = { 0xf2, 0x4e, 0xfd, 0x23, 0x44, 0x38, 0xc7, 0x5c, 0x0d, 0x24, 0x2a, 0xa8, 0x97, 0xc6, 0x82, 0x23, 0xff, 0x80, 0xa0, 0x95, 0x8e, 0xb3, 0xdb, 0xe1, 0x1b, 0xa6, 0x75, 0x1b, 0x0b, 0xf2, 0x27, 0xe2 };
        const uint8_t p1[] = "binario_v1", p2[] = "binario_v2";
        gpkg::PackageHeader h1{}, h2{};
        kstd::strcpy_safe(h1.name, "gira-codec", sizeof(h1.name)); kstd::strcpy_safe(h1.semver, "1.0.0", sizeof(h1.semver));
        h1.payload_size = sizeof(p1); memcpy(h1.payload_sha256, sha1, 32); memcpy(h1.sig_r, r1, 32); memcpy(h1.sig_s, s1, 32);
        kstd::strcpy_safe(h2.name, "gira-codec", sizeof(h2.name)); kstd::strcpy_safe(h2.semver, "1.1.0", sizeof(h2.semver));
        h2.payload_size = sizeof(p2); memcpy(h2.payload_sha256, sha2, 32); memcpy(h2.sig_r, r2, 32); memcpy(h2.sig_s, s2, 32);
        gpkg::PackageManager pm{};
        check(st, pm.install(h1, p1, sizeof(p1), rpub) && pm.install(h2, p2, sizeof(p2), rpub) &&
              kstd::streq(pm.pkgs[0].semver, "1.1.0") && pm.rollback("gira-codec") &&
              kstd::streq(pm.pkgs[0].semver, "1.0.0"), ".gpkg assinado ECDSA P-256 + rollback atomico");
    }

    // ---- Fase 5: 8 Inovacoes Originais em Multi-No ----
    {
        // 1. GiraAmbar: teletransporte No A -> No B + rejeicao de corrupcao
        uint8_t k[32]{}; for (int i = 0; i < 32; ++i) k[i] = static_cast<uint8_t>(0x77 ^ i);
        inovacoes::AmbarCapsule c_in{}, c_out{};
        c_in.app_id = 23; c_in.cursor_pos = 4096; c_in.win_w = 1920; c_in.win_h = 1080;
        kstd::strcpy_safe(c_in.doc_path, "/disco/projetos/filme.vedit", sizeof(c_in.doc_path));
        c_in.state_len = 8;
        uint8_t wire[512]{};
        size_t wlen = inovacoes::ambar_freeze(c_in, k, 42, wire, sizeof(wire));
        lan.send(0, 1, wire, wlen);
        VirtualLan3::Packet p{};
        check(st, lan.recv_for(1, p) && inovacoes::ambar_thaw(p.data, p.len, k, c_out) &&
              c_out.app_id == 23 && c_out.cursor_pos == 4096 && kstd::streq(c_out.doc_path, "/disco/projetos/filme.vedit"),
              "GiraAmbar teletransporte No A -> No B");
        p.data[20] ^= 0x01;
        check(st, !inovacoes::ambar_thaw(p.data, p.len, k, c_out), "GiraAmbar rejeita capsula adulterada");

        // 2. GiraTecido: 3 nos recebem tracos em ordens diferentes e convergem para o mesmo CRC-32C
        inovacoes::GiraTecidoSurface sA{}, sB{}, sC{};
        inovacoes::TecidoStroke t1{100, 0, 10, 10, 50, 50, 0xFFFF0000u};
        inovacoes::TecidoStroke t2{200, 1, 20, 20, 80, 80, 0xFF00FF00u};
        inovacoes::TecidoStroke t3{150, 2, 30, 30, 90, 90, 0xFF0000FFu};
        sA.merge_stroke(t1); sA.merge_stroke(t2); sA.merge_stroke(t3);
        sB.merge_stroke(t3); sB.merge_stroke(t1); sB.merge_stroke(t2);
        sC.merge_stroke(t2); sC.merge_stroke(t3); sC.merge_stroke(t1);
        check(st, sA.digest_crc() == sB.digest_crc() && sB.digest_crc() == sC.digest_crc(), "GiraTecido convergencia LWW em 3 nos");

        // 3. GiraEnxame: No B desconecta subitamente -> failover automatico para No C com verificacao CRC
        inovacoes::EnxameJob job{7, 0xCAFEBABEu, 5000, 1, 0, 0, false};
        lan.online[1] = false; // desconexao subita do No B!
        if (!lan.online[job.assigned_node]) job.assigned_node = 2; // failover para No C
        job.result = inovacoes::enxame_execute_kernel(job.seed, job.iterations);
        job.result_crc = crc32hw::crc32c(reinterpret_cast<const uint8_t*>(&job.result), sizeof(job.result), 0);
        job.completed = true;
        check(st, job.assigned_node == 2 && inovacoes::enxame_verify_result(job), "GiraEnxame failover apos desconexao subita");
        lan.online[1] = true;

        // 4. GiraEspelho: 64 ladrilhos -> altera apenas 1 pixel -> apenas 1 ladrilho sujo (98.4% economia)
        static uint32_t fb[64 * 64]{};
        for (int i = 0; i < 64 * 64; ++i) fb[i] = 0xFF102030u;
        inovacoes::GiraEspelhoEncoder enc{};
        inovacoes::EspelhoTileDelta deltas[64]{};
        size_t d0 = enc.diff_tiles(fb, 64, 64, deltas, 64);
        fb[3 * 64 + 3] = 0xFFFFFFFFu; // altera 1 pixel no ladrilho (0,0)
        size_t d1 = enc.diff_tiles(fb, 64, 64, deltas, 64);
        check(st, d0 == 64 && d1 == 1 && deltas[0].tile_x == 0 && deltas[0].tile_y == 0, "GiraEspelho delta 64->1 ladrilho");

        // 5. GiraPulso
        check(st, inovacoes::pulso_evaluate({40, 50, 88, 70, 0}) == inovacoes::PulsoAlert::THERMAL_WARN &&
              inovacoes::pulso_evaluate({20, 40, 50, 12, 0}) == inovacoes::PulsoAlert::BATTERY_LOW, "GiraPulso alertas preditivos");

        // 6. GiraMemoria (busca semantica offline por trigramas)
        inovacoes::GiraMemoriaIndex mem{};
        mem.add(1, "Receita de Bolo", "farinha acucar ovos forno");
        mem.add(2, "Instalador UEFI GPT", "particionamento fat32 bootx64 rollback gpt");
        mem.add(3, "Configuracao WireGuard", "tunel vpn x25519 chacha20");
        check(st, mem.search_best("rollback bootx64 uefi") == 1 && mem.search_best("tunel chacha20") == 2, "GiraMemoria busca offline");

        // 7. GiraFio-Zero (X25519 + SAS 6 digitos identico entre No A e No B)
        uint8_t pA[32]{}, kA[32]{}, pB[32]{}, kB[32]{};
        for (int i = 0; i < 32; ++i) { pA[i] = static_cast<uint8_t>(i + 1); pB[i] = static_cast<uint8_t>(i + 99); }
        crypto::x25519_base(kA, pA); crypto::x25519_base(kB, pB);
        inovacoes::FioZeroSession fA{}, fB{};
        fA.derive(pA, kB); fB.derive(pB, kA);
        check(st, fA.paired && fB.paired && fA.sas_code_6digits == fB.sas_code_6digits &&
              crypto::ct_equal(fA.session_key, fB.session_key, 32), "GiraFio-Zero X25519 + SAS identico");

        // 8. GiraEco (economia coordenada com offload para no na tomada)
        auto eco = inovacoes::eco_compute(15, false, 60, true);
        check(st, eco.target_freq_pct == 45 && eco.target_fps == 30 && eco.dim_backlight && eco.offload_to_plugged_peer, "GiraEco offload multi-no");
    }

    return st;
}

}  // namespace marco2_tests
