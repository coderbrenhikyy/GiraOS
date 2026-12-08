#!/usr/bin/env python3
"""GiraOS Elite v2.4 (T-08) — Ferramenta de host para assinatura ECDSA P-256 + SHA-256.
A chave privada NUNCA entra no binario do kernel/firmware; apenas a chave publica
(65 bytes nao-comprimida: 0x04 || X || Y) e incorporada para verificacao.
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import hashlib, hmac, json, os, struct, sys

# NIST P-256 (secp256r1)
P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
A = P - 3
B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
GX = 0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296
GY = 0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5

def point_add(p1, p2):
    if p1 is None: return p2
    if p2 is None: return p1
    x1, y1 = p1
    x2, y2 = p2
    if x1 == x2 and (y1 + y2) % P == 0:
        return None
    if p1 == p2:
        lam = (3 * x1 * x1 + A) * pow(2 * y1, -1, P) % P
    else:
        lam = (y2 - y1) * pow(x2 - x1, -1, P) % P
    x3 = (lam * lam - x1 - x2) % P
    y3 = (lam * (x1 - x3) - y1) % P
    return (x3, y3)

def scalar_mul(k, pt=(GX, GY)):
    res = None
    addend = pt
    while k:
        if k & 1:
            res = point_add(res, addend)
        addend = point_add(addend, addend)
        k >>= 1
    return res

def pubkey_from_priv(d: int) -> bytes:
    x, y = scalar_mul(d)
    return b"\x04" + x.to_bytes(32, "big") + y.to_bytes(32, "big")

def rfc6979_k(priv: int, digest: bytes) -> int:
    x = priv.to_bytes(32, "big")
    h1 = digest
    v = b"\x01" * 32
    k = b"\x00" * 32
    k = hmac.new(k, v + b"\x00" + x + h1, hashlib.sha256).digest()
    v = hmac.new(k, v, hashlib.sha256).digest()
    k = hmac.new(k, v + b"\x01" + x + h1, hashlib.sha256).digest()
    v = hmac.new(k, v, hashlib.sha256).digest()
    while True:
        v = hmac.new(k, v, hashlib.sha256).digest()
        cand = int.from_bytes(v, "big")
        if 1 <= cand < N:
            return cand
        k = hmac.new(k, v + b"\x00", hashlib.sha256).digest()
        v = hmac.new(k, v, hashlib.sha256).digest()

def ecdsa_sign_hash(priv: int, digest: bytes) -> tuple[bytes, bytes]:
    z = int.from_bytes(digest, "big") % N
    k = rfc6979_k(priv, digest)
    rx, _ = scalar_mul(k)
    r = rx % N
    s = (pow(k, -1, N) * (z + r * priv)) % N
    assert r != 0 and s != 0
    return r.to_bytes(32, "big"), s.to_bytes(32, "big")

def sign_fw_manifest(priv: int, driver_name: str, payload: bytes) -> dict:
    dn = driver_name.encode("utf-8")[:31].ljust(32, b"\x00")
    psh = hashlib.sha256(payload).digest()
    msg = dn + struct.pack("<I", len(payload)) + psh
    digest = hashlib.sha256(msg).digest()
    r, s = ecdsa_sign_hash(priv, digest)
    return {"pubkey": pubkey_from_priv(priv).hex(), "payload_sha256": psh.hex(), "r": r.hex(), "s": s.hex()}

def main():
    if len(sys.argv) < 2 or sys.argv[1] == "keygen":
        d = int.from_bytes(os.urandom(32), "big") % (N - 1) + 1
        print(json.dumps({"priv_hex": f"{d:064x}", "pub_hex": pubkey_from_priv(d).hex()}, indent=2))
    elif sys.argv[1] == "sign-fw" and len(sys.argv) == 6 and sys.argv[2] == "--key-file":
        priv_hex = _gira_read(sys.argv[3], "r", encoding="utf-8").strip()
        priv = int(priv_hex, 16)
        payload = _gira_read(sys.argv[5], "rb")
        print(json.dumps(sign_fw_manifest(priv, sys.argv[4], payload), indent=2))
    elif sys.argv[1] == "sign-fw" and len(sys.argv) == 4 and os.environ.get("GIRA_SIGN_KEY"):
        priv = int(os.environ["GIRA_SIGN_KEY"].strip(), 16)
        payload = _gira_read(sys.argv[3], "rb")
        print(json.dumps(sign_fw_manifest(priv, sys.argv[2], payload), indent=2))
    else:
        print("Uso: gira_sign.py keygen | sign-fw --key-file <arquivo_chave> <driver_name> <payload_file> | GIRA_SIGN_KEY=<hex> gira_sign.py sign-fw <driver_name> <payload_file>", file=sys.stderr)
        sys.exit(1)

if __name__ == "__main__":
    main()
