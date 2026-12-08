#!/usr/bin/env python3
"""GiraOS Elite v4.4 (R3-A1 / GIRA-36) — Gerador de RevocationDenylist assinada com ECDSA P-256.

Formato binario GDL1 (little-endian):
  - magic[4]      = b"GDL1"
  - version (u32) = 1
  - seq (u32)     = numero monotonico anti-rollback (>= 1)
  - not_after(i64)= timestamp Unix de expiracao da lista
  - count (u32)   = numero de hashes SHA-256 (0..64)
  - entries       = count * 32 bytes (SHA-256 do DER do certificado revogado)
  - sig_r (32 B)  = ECDSA P-256 r (big-endian) sobre SHA-256(header || entries)
  - sig_s (32 B)  = ECDSA P-256 s (big-endian)

Fontes publicas de referencia registradas (acesso 2026-12-07):
  - Mozilla OneCRL (intermediarios/incidentes): https://wiki.mozilla.org/CA/Revocation_Checking_in_Firefox
  - Mozilla CRLite (Web PKI completa):          https://hacks.mozilla.org/2025/08/crlite-fast-private-and-comprehensive-certificate-revocation-checking-in-firefox/
  - Chromium CRLSets:                           https://www.chromium.org/Home/chromium-security/crlsets/
"""

import argparse
import hashlib
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gira_sign  # noqa: E402


def ecdsa_sign_raw64(priv: int, digest: bytes) -> bytes:
    z = int.from_bytes(digest, "big")
    k = gira_sign.rfc6979_k(priv, digest)
    x1, _ = gira_sign.scalar_mul(k)
    r = x1 % gira_sign.N
    s = (pow(k, -1, gira_sign.N) * (z + r * priv)) % gira_sign.N
    if s > gira_sign.N // 2:
        s = gira_sign.N - s
    return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def build_signed_denylist(priv: int, seq: int, not_after: int, sha256_hashes: list[bytes]) -> bytes:
    if len(sha256_hashes) > 64:
        raise ValueError("max 64 entries supported in GDL1")
    header = struct.pack("<4sIIqI", b"GDL1", 1, seq, not_after, len(sha256_hashes))
    payload = header + b"".join(sha256_hashes)
    digest = hashlib.sha256(payload).digest()
    sig64 = ecdsa_sign_raw64(priv, digest)
    return payload + sig64


def write_test_fixture(out_hpp: str) -> None:
    priv = 0x112233445566778899AABBCCDDEEFF00112233445566778899AABBCCDDEEFF00
    pub65 = gira_sign.pubkey_from_priv(priv)
    leaf_der = bytes([0x30, 0x06, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06])
    root_der = bytes([0x30, 0x06, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF])
    h_leaf = hashlib.sha256(leaf_der).digest()
    h_root = hashlib.sha256(root_der).digest()

    blob_v1 = build_signed_denylist(priv, seq=1, not_after=1850000000, sha256_hashes=[h_leaf])
    blob_v2 = build_signed_denylist(priv, seq=2, not_after=1850000000, sha256_hashes=[h_leaf, h_root])

    def fmt_arr(name: str, data: bytes) -> str:
        vals = ", ".join(f"0x{b:02X}" for b in data)
        return f"inline constexpr uint8_t {name}[{len(data)}] = {{{vals}}};\n"

    content = (
        "#pragma once\n"
        "// Gerado por tools/gen_denylist.py --gen-test-fixture (chave de teste apenas, NAO producao)\n"
        "#include <stdint.h>\n\n"
        + fmt_arr("kTestPub65", pub65)
        + fmt_arr("kRevokedLeafDer", leaf_der)
        + fmt_arr("kRevokedRootDer", root_der)
        + fmt_arr("kTestSignedBlobV1", blob_v1)
        + fmt_arr("kTestSignedBlobV2", blob_v2)
    )
    with open(out_hpp, "w", encoding="utf-8") as f:
        f.write(content)
    print(f"OK: generated {out_hpp} (v1={len(blob_v1)}B, v2={len(blob_v2)}B)")


def main() -> int:
    ap = argparse.ArgumentParser(description="Gera RevocationDenylist GDL1 assinada com ECDSA P-256")
    ap.add_argument("--gen-test-fixture", metavar="OUT_HPP", help="Gera header de fixture de teste")
    ap.add_argument("--seq", type=int, default=1)
    ap.add_argument("--not-after", type=int, default=1850000000)
    ap.add_argument("--hashes-file", help="Arquivo texto com um SHA-256 hex por linha")
    ap.add_argument("--key-file", help="Arquivo com chave privada hex (32 bytes)")
    ap.add_argument("--out", help="Arquivo binario GDL1 de saida")
    args = ap.parse_args()

    if args.gen_test_fixture:
        write_test_fixture(args.gen_test_fixture)
        return 0

    if not args.hashes_file or not args.out:
        ap.error("--hashes-file e --out sao obrigatorios sem --gen-test-fixture")

    key_hex = os.environ.get("GIRA_SIGN_KEY", "").strip()
    if args.key_file:
        with open(args.key_file, "r", encoding="utf-8") as f:
            key_hex = f.read().strip()
    if not key_hex:
        print("ERRO: forneca --key-file ou GIRA_SIGN_KEY", file=sys.stderr)
        return 1

    priv = int(key_hex, 16)
    hashes: list[bytes] = []
    with open(args.hashes_file, "r", encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            hashes.append(bytes.fromhex(line))
    blob = build_signed_denylist(priv, args.seq, args.not_after, hashes)
    with open(args.out, "wb") as f:
        f.write(blob)
    print(f"OK: {args.out} ({len(blob)} bytes, seq={args.seq}, entries={len(hashes)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
