// Testes de criptografia, X.509 e TLS 1.3 (v1.2). Incluido por host_sim.cpp
// dentro do namespace anonimo, depois de net_tests.hpp.
//
//  * vetores oficiais: FIPS 180-4 (SHA-2), RFC 4231 (HMAC), RFC 5869 (HKDF),
//    RFC 8439 (ChaCha20-Poly1305), FIPS 197 (AES), GCM (McGrew/Viega),
//    RFC 7748 (X25519, inclusive 1000 iteracoes);
//  * assinaturas ECDSA/RSA geradas pela biblioteca 'cryptography' (OpenSSL);
//  * as 119 raizes reais do pacote do sistema lidas pelo parser X.509 e
//    conferidas na propria assinatura;
//  * cadeias de teste (validas e com um defeito cada);
//  * TLS 1.3 de ponta a ponta contra o servidor Python/OpenSSL, atraves do
//    roteador virtual e da virtio-net simulada.

size_t unhex(const char* h, uint8_t* out, size_t cap) {
    size_t n = 0;
    auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
    while (h[0] && h[1] && n < cap) { out[n++] = static_cast<uint8_t>(v(h[0]) << 4 | v(h[1])); h += 2; }
    return n;
}
bool hex_eq(const uint8_t* d, size_t n, const char* h) { uint8_t b[512]; size_t k = unhex(h, b, sizeof(b)); return k == n && !memcmp(b, d, n); }

// vetores.txt: "nome hex" por linha
struct Vecs {
    kbuf raw;
    bool load() { if (!host_read("tls/vetores.txt", raw)) return false; raw.push(0); return true; }
    size_t get(const char* name, uint8_t* out, size_t cap) {
        const char* p = raw.data;
        size_t nl = kstd::strlen(name);
        while (p && *p) {
            if (!memcmp(p, name, nl) && p[nl] == ' ') {
                const char* h = p + nl + 1;
                size_t n = 0;
                auto v = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
                while (h[0] && h[0] != '\n' && h[1] && n < cap) { out[n++] = static_cast<uint8_t>(v(h[0]) << 4 | v(h[1])); h += 2; }
                return n;
            }
            while (*p && *p != '\n') ++p;
            if (*p) ++p;
        }
        return 0;
    }
};

void test_crypto_vectors() {
    using namespace crypto;
    uint8_t o[64];
    Sha256::hash("abc", 3, o);
    CHECK(hex_eq(o, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256(\"abc\") (FIPS 180-4)");
    const char* two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Sha256::hash(two, kstd::strlen(two), o);
    CHECK(hex_eq(o, 32, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "SHA-256 de 448 bits (dois blocos)");
    Sha256 m;
    for (int i = 0; i < 1000; ++i) { char a[1000]; memset(a, 'a', sizeof(a)); m.update(a, sizeof(a)); }
    m.final(o);
    CHECK(hex_eq(o, 32, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "SHA-256 de um milhao de 'a' (incremental)");
    Sha384::hash("abc", 3, o);
    CHECK(hex_eq(o, 48, "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7"), "SHA-384(\"abc\")");
    Sha512::hash("abc", 3, o);
    CHECK(hex_eq(o, 64, "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"), "SHA-512(\"abc\")");
    const char* d2 = "what do ya want for nothing?";
    Hmac<Sha256>::mac("Jefe", 4, d2, kstd::strlen(d2), o);
    CHECK(hex_eq(o, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"), "HMAC-SHA-256 (RFC 4231 caso 2)");
    Hmac<Sha512>::mac("Jefe", 4, d2, kstd::strlen(d2), o);
    CHECK(hex_eq(o, 64, "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea2505549758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737"), "HMAC-SHA-512 (RFC 4231 caso 2)");
    uint8_t ikm[22], salt[13], info[10], prk[32], okm[42];
    memset(ikm, 0x0b, 22);
    for (int i = 0; i < 13; ++i) salt[i] = static_cast<uint8_t>(i);
    for (int i = 0; i < 10; ++i) info[i] = static_cast<uint8_t>(0xf0 + i);
    hkdf_extract<Sha256>(salt, 13, ikm, 22, prk);
    hkdf_expand<Sha256>(prk, 32, info, 10, okm, 42);
    CHECK(hex_eq(prk, 32, "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5") &&
          hex_eq(okm, 42, "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"), "HKDF-SHA-256 (RFC 5869 caso 1)");
    uint8_t pk[32], tag[16];
    unhex("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b", pk, 32);
    Poly1305 p;
    p.init(pk);
    p.update(reinterpret_cast<const uint8_t*>("Cryptographic Forum Research Group"), 34);
    p.final(tag);
    CHECK(hex_eq(tag, 16, "a8061dc1305136c6c22b8baf0c0127a9"), "Poly1305 (RFC 8439 2.5.2)");
    uint8_t key[32], nonce[12], aad[12];
    for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(0x80 + i);
    unhex("070000004041424344454647", nonce, 12);
    unhex("50515253c0c1c2c3c4c5c6c7", aad, 12);
    const char* pt = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    size_t pl = kstd::strlen(pt);
    uint8_t ct[200], back[200];
    ChaChaPoly::seal(key, nonce, aad, 12, reinterpret_cast<const uint8_t*>(pt), pl, ct);
    CHECK(hex_eq(ct, pl, "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282fafb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116") &&
          hex_eq(ct + pl, 16, "1ae10b594f09e26a7e902ecbd0600691"), "ChaCha20-Poly1305 (RFC 8439 2.8.2)");
    CHECK(ChaChaPoly::open(key, nonce, aad, 12, ct, pl + 16, back) && !memcmp(back, pt, pl), "ChaCha20-Poly1305 decifra o proprio vetor");
    ct[5] ^= 1;
    CHECK(!ChaChaPoly::open(key, nonce, aad, 12, ct, pl + 16, back), "ChaCha20-Poly1305 recusa um bit trocado");
    Aes a;
    uint8_t k16[32], blk[16];
    for (int i = 0; i < 32; ++i) k16[i] = static_cast<uint8_t>(i);
    unhex("00112233445566778899aabbccddeeff", blk, 16);
    a.set_key(k16, 16); a.encrypt(blk, o);
    CHECK(hex_eq(o, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"), "AES-128 (FIPS 197 C.1)");
    a.set_key(k16, 32); a.encrypt(blk, o);
    CHECK(hex_eq(o, 16, "8ea2b7ca516745bfeafc49904b496089"), "AES-256 (FIPS 197 C.3)");
    uint8_t gk[16], giv[12], gp[60], ga[20], gct[80], gb[80];
    unhex("feffe9928665731c6d6a8f9467308308", gk, 16);
    unhex("cafebabefacedbaddecaf888", giv, 12);
    unhex("d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39", gp, 60);
    unhex("feedfacedeadbeeffeedfacedeadbeefabaddad2", ga, 20);
    AesGcm::seal(gk, 16, giv, ga, 20, gp, 60, gct);
    CHECK(hex_eq(gct, 60, "42831ec2217774244b7221b784d0d49ce3aa212f2c02a4e035c17e2329aca12e21d514b25466931c7d8f6a5aac84aa051ba30b396a0aac973d58e091") &&
          hex_eq(gct + 60, 16, "5bc94fbc3221a5db94fae95ae7121a47"), "AES-128-GCM (caso de teste 4 de McGrew/Viega)");
    CHECK(AesGcm::open(gk, 16, giv, ga, 20, gct, 76, gb) && !memcmp(gb, gp, 60), "AES-GCM decifra o proprio vetor");
    gct[70] ^= 0x80;
    CHECK(!AesGcm::open(gk, 16, giv, ga, 20, gct, 76, gb), "AES-GCM recusa tag adulterado");
    uint8_t ap[32], bp[32], apub[32], bpub[32], s1[32], s2[32];
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a", ap, 32);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb", bp, 32);
    x25519_base(apub, ap); x25519_base(bpub, bp);
    x25519(s1, ap, bpub); x25519(s2, bp, apub);
    CHECK(hex_eq(apub, 32, "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a") && hex_eq(bpub, 32, "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f") &&
          hex_eq(s1, 32, "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742") && !memcmp(s1, s2, 32), "X25519 (RFC 7748 6.1: chaves e segredo comum)");
    uint8_t kk[32] = {9}, uu[32] = {9}, rr[32];
    for (int i = 0; i < 1000; ++i) { x25519(rr, kk, uu); memcpy(uu, kk, 32); memcpy(kk, rr, 32); if (i == 0) CHECK(hex_eq(kk, 32, "422c8e7a6227d7bca1350b3e2bb7279f7897b87bb6854b783c60e80311ae3079"), "X25519 iteracao 1 (RFC 7748 5.2)"); }
    CHECK(hex_eq(kk, 32, "684cf59ba83309552800ef566f2f4d3c1c3887c49360e3875f2eb94d99532c51"), "X25519 depois de 1000 iteracoes (RFC 7748 5.2)");
    // gerador aleatorio
    Rng& g = rng();
    g.seed_hardware(nullptr, 0);
    uint8_t r1[64], r2[64];
    g.fill(r1, 64); g.fill(r2, 64);
    int same = 0;
    for (int i = 0; i < 64; ++i) same += r1[i] == r2[i];
    CHECK(g.strength() == Rng::Strength::HARDWARE && same < 8 && memcmp(r1, r2, 64), "gerador aleatorio: semeado por hardware (getentropy no simulador) e saidas distintas");
}

void test_signatures() {
    using namespace crypto;
    Vecs v;
    if (!v.load()) { CHECK(false, "fixture tls/vetores.txt"); return; }
    uint8_t msg[64], pub[100], sig[600], dig[64];
    size_t ml = v.get("msg", msg, sizeof(msg));
    struct E { const char* name; bool p256; HashAlg h; };
    const E ecs[2] = {E{"ec256", true, HashAlg::SHA256}, E{"ec384", false, HashAlg::SHA384}};
    for (const E& e : ecs) {
        char kn[32]; kstd::strcpy_safe(kn, e.name, 32); kstd::strcat_safe(kn, "_pub", 32);
        char sn[32]; kstd::strcpy_safe(sn, e.name, 32); kstd::strcat_safe(sn, "_sig", 32);
        size_t pl = v.get(kn, pub, sizeof(pub)), sl = v.get(sn, sig, sizeof(sig));
        hash_of(e.h, msg, ml, dig);
        Curve c;
        (e.p256 ? c.p256() : c.p384());
        const uint8_t *r, *s; size_t rl, sl2;
        bool ok = ecdsa_der(sig, sl, r, rl, s, sl2) && ecdsa_verify(c, pub, pl, dig, hash_size(e.h), r, rl, s, sl2);
        CHECK(ok, e.p256 ? "ECDSA P-256/SHA-256: assinatura do OpenSSL verificada" : "ECDSA P-384/SHA-384: assinatura do OpenSSL verificada");
        dig[3] ^= 1;
        bool bad = ecdsa_der(sig, sl, r, rl, s, sl2) && ecdsa_verify(c, pub, pl, dig, hash_size(e.h), r, rl, s, sl2);
        pub[pl - 1] ^= 1;                                         // ponto fora da curva
        Jac q;
        CHECK(!bad && !ec_load_point(c, pub, pl, q), "ECDSA: hash adulterado recusado e chave fora da curva recusada");
    }
    struct R { const char* tag; HashAlg h; };
    const R rsas[3] = {R{"rsa2048_sha256", HashAlg::SHA256}, R{"rsa4096_sha384", HashAlg::SHA384}, R{"rsa3072_sha512", HashAlg::SHA512}};
    for (const R& e : rsas) {
        char nn[48], en[48], pn[48], sn[48];
        kstd::strcpy_safe(nn, e.tag, 48); kstd::strcat_safe(nn, "_n", 48);
        kstd::strcpy_safe(en, e.tag, 48); kstd::strcat_safe(en, "_e", 48);
        kstd::strcpy_safe(pn, e.tag, 48); kstd::strcat_safe(pn, "_pkcs1", 48);
        kstd::strcpy_safe(sn, e.tag, 48); kstd::strcat_safe(sn, "_pss", 48);
        uint8_t n[600], ex[8], pss[600];
        size_t nl = v.get(nn, n, sizeof(n)), el = v.get(en, ex, sizeof(ex)), sl = v.get(pn, sig, sizeof(sig)), ql = v.get(sn, pss, sizeof(pss));
        hash_of(e.h, msg, ml, dig);
        bool p1 = rsa_pkcs1_verify(n, nl, ex, el, e.h, dig, sig, sl);
        bool p2 = rsa_pss_verify(n, nl, ex, el, e.h, dig, pss, ql, static_cast<int>(hash_size(e.h)));
        char m[96]; kstd::strcpy_safe(m, "RSA ", 96); kstd::strcat_safe(m, e.tag, 96); kstd::strcat_safe(m, ": PKCS#1 v1.5 e PSS do OpenSSL verificadas", 96);
        CHECK(p1 && p2, m);
        sig[sl / 2] ^= 4; pss[ql / 3] ^= 4;
        CHECK(!rsa_pkcs1_verify(n, nl, ex, el, e.h, dig, sig, sl) && !rsa_pss_verify(n, nl, ex, el, e.h, dig, pss, ql, -1), "RSA: assinaturas adulteradas recusadas");
    }
}

void test_x509() {
    using net::x509::Cert; using net::x509::Anchor; using net::x509::Der;
    using net::x509::parse; using net::x509::signed_by; using net::x509::host_matches; using net::x509::validate;
    kbuf fe, fi, fr, rr, ri, cu, sc, fa, ex, on, aa, so;
    bool ok = host_read("tls/folha_ec.der", fe) && host_read("tls/inter_ec.der", fi) && host_read("tls/raiz_ec.der", fr) && host_read("tls/folha_rsa.der", rr) &&
              host_read("tls/raiz_rsa.der", ri) && host_read("tls/curinga.der", cu) && host_read("tls/sem_ca.der", sc) && host_read("tls/falsa_ac.der", fa) &&
              host_read("tls/expirado.der", ex) && host_read("tls/outro_nome.der", on) && host_read("tls/autoassinado.der", aa) && host_read("tls/so_cliente.der", so);
    if (!ok) { CHECK(false, "fixtures X.509"); return; }
    auto U = [](const kbuf& b) { return reinterpret_cast<const uint8_t*>(b.data); };
    Cert leaf, inter, root, rleaf, rroot;
    CHECK(parse(U(fe), fe.size, leaf) && leaf.key == net::x509::Key::EC256 && leaf.sig_alg == net::x509::Sig::EC256 && leaf.has_eku && leaf.eku_server && !leaf.is_ca &&
          kstd::streq(leaf.cn, "servidor.giraos.test"), "X.509: folha ECDSA lida (chave, algoritmo, EKU, CN)");
    CHECK(parse(U(fi), fi.size, inter) && inter.is_ca && inter.path_len == 0 && inter.ku_cert_sign && parse(U(fr), fr.size, root) && root.key == net::x509::Key::EC384,
          "X.509: intermediaria (CA, pathLen 0) e raiz P-384");
    CHECK(signed_by(leaf, inter) && signed_by(inter, root) && !signed_by(leaf, root), "X.509: assinaturas ECDSA da cadeia (P-256/SHA-256 e P-384/SHA-384)");
    CHECK(parse(U(rr), rr.size, rleaf) && rleaf.key == net::x509::Key::RSA && parse(U(ri), ri.size, rroot) && signed_by(rleaf, rroot), "X.509: folha RSA-2048 assinada por raiz RSA-4096");
    Cert wc;
    parse(U(cu), cu.size, wc);
    CHECK(host_matches(leaf, "servidor.giraos.test") && host_matches(leaf, "SERVIDOR.GiraOS.test") && !host_matches(leaf, "x.servidor.giraos.test") &&
          host_matches(wc, "a.giraos.test") && !host_matches(wc, "giraos.test") && !host_matches(wc, "a.b.giraos.test") && host_matches(rleaf, "198.51.100.10") &&
          !host_matches(rleaf, "198.51.100.11"), "X.509: nome do servidor (exato, maiusculas, curinga de um rotulo, IP)");
    int64_t now = wallclock::days_from_civil(2026, 11, 29) * 86400;
    Anchor anc[2] = {{U(fr), fr.size}, {U(ri), ri.size}};
    auto chain = [&](const kbuf& a, const kbuf* b, const char* host = "servidor.giraos.test", int64_t t = 0) {
        Der d[2] = {{U(a), a.size}, {b ? U(*b) : nullptr, b ? b->size : 0}};
        return validate(d, b ? 2 : 1, host, t ? t : now, nullptr, 0, anc, 2);
    };
    auto says = [](const char* e, const char* n) { return e && has_c(e, n); };
    CHECK(chain(fe, &fi) == nullptr && chain(rr, nullptr) == nullptr && chain(rr, nullptr, "198.51.100.10") == nullptr, "X.509: cadeias ECDSA e RSA validas aceitas");
    CHECK(says(chain(fe, nullptr), "nao chega"), "X.509: cadeia sem a intermediaria recusada");
    CHECK(says(chain(ex, &fi), "expirado"), "X.509: certificado expirado recusado");
    CHECK(says(chain(fe, &fi, "servidor.giraos.test", wallclock::days_from_civil(2024, 6, 1) * 86400), "ainda nao"), "X.509: certificado ainda nao valido recusado");
    CHECK(says(chain(on, &fi), "nao pertence"), "X.509: nome diferente recusado");
    CHECK(says(chain(aa, nullptr), "autoassinado"), "X.509: autoassinado recusado");
    CHECK(says(chain(sc, &fa), "basicConstraints"), "X.509: intermediaria sem CA=true recusada");
    CHECK(says(chain(so, &fi), "servidores web"), "X.509: certificado so para clientes (EKU) recusado");
    Der d1[2] = {{U(fe), fe.size}, {U(fi), fi.size}};
    CHECK(says(validate(d1, 2, "servidor.giraos.test", now, net::roots::ALL, net::roots::COUNT), "nao chega"), "X.509: raiz de teste nao esta nas raizes do sistema");
    // as raizes reais do pacote do sistema
    int parsed = 0, selfok = 0, selftry = 0;
    for (int i = 0; i < net::roots::COUNT; ++i) {
        Cert c;
        if (!parse(net::roots::ALL[i].der, net::roots::ALL[i].len, c)) { printf("  raiz %d nao lida\n", i); continue; }
        ++parsed;
        if (c.sig_alg != net::x509::Sig::NONE) { ++selftry; if (signed_by(c, c)) ++selfok; else printf("  raiz %s: autoassinatura nao confere\n", c.cn); }
    }
    printf("  raizes do sistema: %d lidas, %d/%d autoassinaturas conferidas\n", parsed, selfok, selftry);
    CHECK(parsed == net::roots::COUNT && selftry > 90 && selfok == selftry, "X.509: todas as raizes reais lidas e autoassinaturas SHA-2 conferidas (RSA ate 4096, P-256, P-384)");
    kbuf mut;
    for (int it = 0; it < 20000; ++it) {                          // fuzzing do parser + validacao
        mut.clear();
        mut.append(fe.data, fe.size);
        int flips = 1 + static_cast<int>(fuzz_next() % 6);
        for (int k = 0; k < flips; ++k) mut.data[fuzz_next() % mut.size] = static_cast<char>(fuzz_next());
        Der d[2] = {{U(mut), fuzz_next() % 4 ? mut.size : fuzz_next() % mut.size}, {U(fi), fi.size}};
        const char* e = validate(d, 2, "servidor.giraos.test", now, nullptr, 0, anc, 2);
        if (!e && memcmp(mut.data, fe.data, fe.size)) { CHECK(false, "X.509: certificado adulterado aceito!"); break; }
    }
    CHECK(true, "X.509: 20 000 certificados mutados sem falha de memoria nem aceitacao indevida");
    mut.release(); fe.release(); fi.release(); fr.release(); rr.release(); ri.release(); cu.release(); sc.release(); fa.release(); ex.release(); on.release(); aa.release(); so.release();
}

void test_tls_e2e() {
    static vnet::Bench B;
    static net::Stack S;
    static net::http::Client C;
    const uint8_t mac[6] = {0x52, 0x54, 0x00, 0xaa, 0xbb, 0x04};
    vnet::Router& R = B.dev.router;
    if (!tls_port("ec")) { CHECK(false, "servidor TLS de teste (tests/tls_server.py) nao esta rodando"); return; }
    R.backend = &g_bridge;
    B.init(&net_clock, mac);
    S.attach(&B.nic);
    S.set_epoch_base(wallclock::days_from_civil(2026, 11, 29) * 86400 + 10 * 3600);
    net_until(S, [&] { return S.up(); }, 200000);
    static kbuf re, rr;
    host_read("tls/raiz_ec.der", re);
    host_read("tls/raiz_rsa.der", rr);
    static net::x509::Anchor anc[2];
    anc[0] = {reinterpret_cast<const uint8_t*>(re.data), re.size};
    anc[1] = {reinterpret_cast<const uint8_t*>(rr.data), rr.size};
    net::tls::Config cfg;
    cfg.system_roots = true;
    cfg.extra = anc; cfg.nextra = 2;
    auto fetch = [&](const char* server, const char* url, uint8_t suites = net::tls::OFFER_BOTH, bool extra = true) {
        R.tls_port = tls_port(server);
        net::tls::Config c = cfg;
        c.suites = suites;
        if (!extra) { c.extra = nullptr; c.nextra = 0; }
        C.set_tls_config(c);
        C.start(S, url);
        net_until(S, [&] { C.poll(S); return !C.busy(); }, 20000000, 250);
        return C.state() == net::http::Client::State::DONE;
    };
    auto body_has = [&](const char* n) { kbuf& b = const_cast<kbuf&>(C.body()); b.push(0); b.size--; return has_c(b.data, n); };
    auto err_has = [&](const char* n) { return has_c(C.error(), n); };
    bool ok = fetch("ec", "https://servidor.giraos.test/");
    if (!ok) printf("  erro: %s estado=%d porta=%d syn=%llu rx=%llu tx=%llu tcp_in=%llu tcp_out=%llu proxy=%d\n", C.error(), int(C.state()), R.tls_port,
                    (unsigned long long)R.c.tcp_syn, (unsigned long long)S.stats().rx_frames, (unsigned long long)S.stats().tx_frames,
                    (unsigned long long)S.tcp_stats().segs_in, (unsigned long long)S.tcp_stats().segs_out, R.open_tcp());
    CHECK(ok && C.status() == 200 && C.secure() && body_has("Esta p\xc3\xa1gina veio por TLS 1.3"), "TLS 1.3: pagina HTTPS do OpenSSL (cadeia ECDSA validada)");
    CHECK(has_c(C.tls_signature(), "ECDSA P-256") && kstd::streq(C.tls_peer(), "servidor.giraos.test"), "TLS 1.3: CertificateVerify ECDSA P-256 conferido");
    CHECK(fetch("ec", "https://servidor.giraos.test/", net::tls::OFFER_CHACHA) && kstd::streq(C.tls_suite(), "TLS_CHACHA20_POLY1305_SHA256"), "TLS 1.3 com ChaCha20-Poly1305");
    CHECK(fetch("ec", "https://servidor.giraos.test/", net::tls::OFFER_AES) && kstd::streq(C.tls_suite(), "TLS_AES_128_GCM_SHA256"), "TLS 1.3 com AES-128-GCM");
    ok = fetch("rsa", "https://servidor.giraos.test/sobre");
    if (!ok) printf("  erro: %s\n", C.error());
    CHECK(ok && body_has("Sobre (seguro)") && has_c(C.tls_signature(), "RSA-PSS"), "TLS 1.3: cadeia RSA e CertificateVerify RSA-PSS");
    CHECK(fetch("rsa", "https://198.51.100.10/sobre"), "TLS 1.3 por IP literal (sem SNI, SAN de IP)");
    ok = fetch("ec", "https://servidor.giraos.test/grande");
    bool same = ok && C.body().size == 120000;
    for (size_t i = 0; same && i < 120000; ++i) same = static_cast<uint8_t>(C.body().data[i]) == static_cast<uint8_t>((i * 31 + i / 97) & 0xFF);
    CHECK(same, "TLS 1.3: 120 000 bytes em varios registros, identicos");
    CHECK(fetch("ec", "https://servidor.giraos.test/fecha") && body_has("corpo seguro ate o fechamento"), "TLS: corpo ate o fechamento aceito com close_notify");
    CHECK(!fetch("ec", "https://servidor.giraos.test/trunca") && err_has("truncada"), "TLS: fechamento sem close_notify tratado como truncamento");
    CHECK(!fetch("expirado", "https://servidor.giraos.test/") && err_has("expirado"), "TLS: certificado expirado recusado");
    CHECK(!fetch("outro_nome", "https://servidor.giraos.test/") && err_has("nao pertence"), "TLS: certificado de outro nome recusado");
    CHECK(!fetch("autoassinado", "https://servidor.giraos.test/") && err_has("autoassinado"), "TLS: autoassinado recusado");
    CHECK(!fetch("sem_ca", "https://servidor.giraos.test/") && err_has("basicConstraints"), "TLS: intermediaria sem permissao de CA recusada");
    CHECK(!fetch("so_cliente", "https://servidor.giraos.test/") && err_has("servidores web"), "TLS: certificado so para clientes recusado");
    CHECK(!fetch("ec", "https://servidor.giraos.test/", net::tls::OFFER_BOTH, false) && err_has("autoridade confiavel"), "TLS: raiz desconhecida (so raizes do sistema) recusada");
    CHECK(!fetch("tls12", "https://servidor.giraos.test/") && (err_has("TLS 1.2") || err_has("TLS 1.3")), "TLS: servidor so com TLS 1.2 informado com clareza");
    int64_t keep = S.epoch_now() - static_cast<int64_t>(S.now_us() / net::Stack::SEC);
    S.set_epoch_base(0);
    CHECK(!fetch("ec", "https://servidor.giraos.test/") && err_has("relogio"), "TLS: sem relogio confiavel nao valida certificado");
    S.set_epoch_base(keep);
    const long offsets[2] = {300L, 1500L};
    for (long at : offsets) {                                // adulteracao no caminho (handshake e dados)
        R.corrupt_proxy_at = at;
        bool got = fetch("ec", "https://servidor.giraos.test/grande");
        char m[96] = "TLS: byte adulterado no fluxo do servidor (deslocamento ";
        kstd::cat_u64(m, static_cast<uint64_t>(at), sizeof(m)); kstd::strcat_safe(m, ") e detectado", sizeof(m));
        CHECK(!got && C.state() == net::http::Client::State::FAILED, m);
        R.corrupt_proxy_at = -1;
    }
    CHECK(fetch("ec", "https://servidor.giraos.test/"), "TLS: conexao normal depois das falhas");
    CHECK(R.c.bad_tcp_sum == 0, "TLS: nenhum segmento com soma errada");
    C.release();
    CHECK(kheap().check(), "heap integro apos TLS");
}

void test_tls() {
    test_crypto_vectors();
    test_signatures();
    test_x509();
    test_tls_e2e();
}

