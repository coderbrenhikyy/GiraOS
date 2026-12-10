#!/usr/bin/env python3
# Gera tests/wpa3_sae_vectors.hpp: vetores de WPA3-SAE (H2E, P-256, SHA-256),
# CMAC (RFC 4493) e PTK-SHA256, calculados por uma implementacao Python
# INDEPENDENTE do codigo C++ (aritmetica de inteiros + cryptography para HKDF/CMAC).
#
# Uso:  python3 -I tests/wpa3_sae_gen.py  > tests/wpa3_sae_vectors.hpp
#
# Formulas seguem 802.11-2020 §12.4 / hostap (src/common/sae.c, sha256-prf.c).
# Interoperabilidade com o sae.c ORIGINAL do hostap: tests/interop/ (make test-sae-interop).
# Roteador real: nao validado.
import hashlib
import hmac
import struct
import sys

from cryptography.hazmat.primitives import cmac as _cmac
from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.ciphers import algorithms
from cryptography.hazmat.primitives.kdf.hkdf import HKDFExpand

P = 0xffffffff00000001000000000000000000000000ffffffffffffffffffffffff
N = 0xffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551
B = 0x5ac635d8aa3a93e7b3ebbd55769886bc651d06b0cc53b0f63bce3c3e27d2604b
GX = 0x6b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c296
GY = 0x4fe342e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5
A = P - 3
Z = P - 10  # SSWU para P-256 (group 19): Z = -10


def inv(x):
    return pow(x, P - 2, P)


def padd(p1, p2):
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    x1, y1 = p1
    x2, y2 = p2
    if x1 == x2:
        if (y1 + y2) % P == 0:
            return None
        lam = (3 * x1 * x1 + A) * inv(2 * y1) % P
    else:
        lam = (y2 - y1) * inv(x2 - x1) % P
    x3 = (lam * lam - x1 - x2) % P
    return (x3, (lam * (x1 - x3) - y1) % P)


def pmul(k, pt):
    r = None
    q = pt
    while k:
        if k & 1:
            r = padd(r, q)
        q = padd(q, q)
        k >>= 1
    return r


def pneg(pt):
    return None if pt is None else (pt[0], (P - pt[1]) % P)


def on_curve(x, y):
    return (y * y - (x * x * x + A * x + B)) % P == 0


def sswu(u):
    # Mapeamento SSWU (formulas da referencia sae.c, funcao sswu()).
    u2 = u * u % P
    t1 = Z * u2 % P
    t2 = t1 * t1 % P
    m = (t1 + t2) % P
    t = pow(m, P - 2, P)  # 0 quando m == 0
    x1a = B * inv(Z * A % P) % P
    x1b = ((P - B) * inv(A) % P) * ((1 + t) % P) % P
    x1 = x1a if m == 0 else x1b
    gx1 = (pow(x1, 3, P) + A * x1 + B) % P
    x2 = Z * u2 % P * x1 % P
    gx2 = (pow(x2, 3, P) + A * x2 + B) % P
    is_qr = pow(gx1, (P - 1) // 2, P) in (0, 1)
    v = gx1 if is_qr else gx2
    x = x1 if is_qr else x2
    y = pow(v, (P + 1) // 4, P)          # p == 3 mod 4
    if (u & 1) != (y & 1):
        y = (P - y) % P
    assert on_curve(x, y), "SSWU fora da curva"
    return (x, y)


def hkdf_expand_sha256(prk, info, length):
    return HKDFExpand(hashes.SHA256(), length, info).derive(prk)


def h2e_pwe(ssid, password, mac_a, mac_b):
    # PT = SSWU(u1) + SSWU(u2); PWE = val * PT, val = HKDF-Extract(0^32, MAX(MAC)||MIN(MAC)) mod (N-1) + 1.
    # pwd-seed = HKDF-Extract(salt=ssid, ikm=password)
    seed = hmac.new(ssid, password, hashlib.sha256).digest()
    u1 = int.from_bytes(hkdf_expand_sha256(seed, b"SAE Hash to Element u1 P1", 48), "big") % P
    u2 = int.from_bytes(hkdf_expand_sha256(seed, b"SAE Hash to Element u2 P2", 48), "big") % P
    pt = padd(sswu(u1), sswu(u2))
    val = int.from_bytes(hmac.new(bytes(32), max(mac_a, mac_b) + min(mac_a, mac_b), hashlib.sha256).digest(), "big")
    val = val % (N - 1) + 1
    return pmul(val, pt)


def sha256_prf(key, label, data, bits):
    # sha256-prf.c: T_i = HMAC(key, LE16(i) || label || data || LE16(bits))
    out = b""
    i = 1
    while len(out) < bits // 8:
        msg = struct.pack("<H", i) + label + data + struct.pack("<H", bits)
        out += hmac.new(key, msg, hashlib.sha256).digest()
        i += 1
    return out[: bits // 8]


def be32(v):
    return v.to_bytes(32, "big")


def xy(pt):
    return be32(pt[0]) + be32(pt[1])


def cmac128(key, msg):
    c = _cmac.CMAC(algorithms.AES(key))
    c.update(msg)
    return c.finalize()


def hx(b):
    return b.hex()


def main():
    ssid = b"GiraLab-SAE"
    pw = b"senha-teste-123"
    # Escalares aleatorios fixos (SHA-256 de rotulos); checados < N abaixo.
    ra = hashlib.sha256(b"rand-A").digest()
    ma = hashlib.sha256(b"mask-A").digest()
    rb = hashlib.sha256(b"rand-B").digest()
    mb = hashlib.sha256(b"mask-B").digest()
    ra_i, ma_i, rb_i, mb_i = (int.from_bytes(v, "big") for v in (ra, ma, rb, mb))
    assert all(2 <= v < N for v in (ra_i, ma_i, rb_i, mb_i))

    aa = bytes.fromhex("020000000001")    # AP
    spa = bytes.fromhex("020000000002")   # estacao
    pwe = h2e_pwe(ssid, pw, spa, aa)
    assert on_curve(*pwe)

    sa = (ra_i + ma_i) % N
    sb = (rb_i + mb_i) % N
    ea = pneg(pmul(ma_i, pwe))
    eb = pneg(pmul(mb_i, pwe))

    # K do lado A: rA * (sB*PWE + EB)
    ka = pmul(ra_i, padd(pmul(sb, pwe), eb))
    kb = pmul(rb_i, padd(pmul(sa, pwe), ea))
    assert ka is not None and ka[0] == kb[0], "K assimetrico"
    k_x = be32(ka[0])

    keyseed = hmac.new(bytes(32), k_x, hashlib.sha256).digest()  # salt zero (sem grupos rejeitados)
    val = be32((sa + sb) % N)
    keys = sha256_prf(keyseed, b"SAE KCK and PMK", val, 512)
    kck, pmk = keys[:32], keys[32:]

    conf_a = hmac.new(kck, struct.pack("<H", 1) + be32(sa) + xy(ea) + be32(sb) + xy(eb), hashlib.sha256).digest()

    # PTK (4-way com AKM SAE): KDF-SHA256 de 384 bits, rotulo "Pairwise key expansion"
    an = hashlib.sha256(b"anonce").digest()
    sn = hashlib.sha256(b"snonce").digest()
    data = (min(aa, spa) + max(aa, spa) + min(an, sn) + max(an, sn))
    ptk = sha256_prf(pmk, b"Pairwise key expansion", data, 384)

    # CMAC RFC 4493 (chave 2b7e...) e uma mensagem de EAPOL-Key simulada
    rfc_key = bytes.fromhex("2b7e151628aed2a6abf7158809cf4f3c")
    cmac_msgs = [b"", bytes.fromhex("6bc1bee22e409f96e93d7e117393172a"),
                 bytes(range(20)), bytes(range(40)), bytes(range(64))]
    cmac_out = [cmac128(rfc_key, m) for m in cmac_msgs]

    o = []
    o.append("// GERADO por tests/wpa3_sae_gen.py (Python independente). Nao editar a mao.")
    o.append("#pragma once")
    o.append("// Vetores de WPA3-SAE (H2E, P-256, SHA-256), PTK-SHA256 e AES-CMAC (RFC 4493).")
    o.append("namespace sae_vec {")
    o.append('inline constexpr const char* SSID = "%s";' % ssid.decode())
    o.append('inline constexpr const char* PASSWORD = "%s";' % pw.decode())
    o.append('inline constexpr const char* RAND_A = "%s";' % hx(ra))
    o.append('inline constexpr const char* MASK_A = "%s";' % hx(ma))
    o.append('inline constexpr const char* RAND_B = "%s";' % hx(rb))
    o.append('inline constexpr const char* MASK_B = "%s";' % hx(mb))
    o.append('inline constexpr const char* PWE_X = "%s";' % hx(be32(pwe[0])))
    o.append('inline constexpr const char* PWE_Y = "%s";' % hx(be32(pwe[1])))
    o.append('inline constexpr const char* SCALAR_A = "%s";' % hx(be32(sa)))
    o.append('inline constexpr const char* ELEM_A = "%s";' % hx(xy(ea)))
    o.append('inline constexpr const char* SCALAR_B = "%s";' % hx(be32(sb)))
    o.append('inline constexpr const char* ELEM_B = "%s";' % hx(xy(eb)))
    o.append('inline constexpr const char* K_X = "%s";' % hx(k_x))
    o.append('inline constexpr const char* KCK = "%s";' % hx(kck))
    o.append('inline constexpr const char* PMK = "%s";' % hx(pmk))
    o.append('inline constexpr const char* CONFIRM_A_SC1 = "%s";' % hx(conf_a))
    o.append('inline constexpr const char* PTK_AA = "%s";' % hx(aa))
    o.append('inline constexpr const char* PTK_SPA = "%s";' % hx(spa))
    o.append('inline constexpr const char* PTK_ANONCE = "%s";' % hx(an))
    o.append('inline constexpr const char* PTK_SNONCE = "%s";' % hx(sn))
    o.append('inline constexpr const char* PTK = "%s";' % hx(ptk))
    o.append('inline constexpr const char* CMAC_KEY = "%s";' % hx(rfc_key))
    for i, (m, t) in enumerate(zip(cmac_msgs, cmac_out)):
        o.append('inline constexpr const char* CMAC_MSG_%d = "%s";' % (i, hx(m)))
        o.append('inline constexpr const char* CMAC_TAG_%d = "%s";' % (i, hx(t)))
    o.append("} // namespace sae_vec")
    sys.stdout.write("\n".join(o) + "\n")


if __name__ == "__main__":
    main()
