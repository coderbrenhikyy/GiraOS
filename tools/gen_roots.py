#!/usr/bin/env python3
"""Gera net/roots.hpp: raizes confiaveis do GiraOS a partir de um pacote PEM
(padrao: o pacote de CAs do sistema, derivado da lista do Mozilla, licenca
MPL 2.0 — ver docs/licencas/). Mantem so as raizes cujo tipo de chave o
kernel sabe verificar: RSA de 2048 a 4096 bits e ECDSA P-256/P-384.

Uso: gen_roots.py [pacote.pem] [saida.hpp]     (requer o pacote 'cryptography')
"""

def _gira_read(*a, **kw):
    with open(*a, **kw) as _rf:
        return _rf.read()

import hashlib, os, sys, datetime
from cryptography import x509
from cryptography.hazmat.primitives.asymmetric import rsa, ec
from cryptography.hazmat.primitives.serialization import Encoding

src = sys.argv[1] if len(sys.argv) > 1 else "/etc/ssl/certs/ca-certificates.crt"
out = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "net", "roots.hpp")
pem = _gira_read(src, "rb")
def _load_pem_certs(pem_bytes):
    if hasattr(x509, "load_pem_x509_certificates"):
        return x509.load_pem_x509_certificates(pem_bytes)
    certs_out = []
    marker_begin = b"-----BEGIN CERTIFICATE-----"
    marker_end = b"-----END CERTIFICATE-----"
    pos = 0
    while True:
        start = pem_bytes.find(marker_begin, pos)
        if start < 0:
            break
        end = pem_bytes.find(marker_end, start)
        if end < 0:
            break
        end += len(marker_end)
        certs_out.append(x509.load_pem_x509_certificate(pem_bytes[start:end]))
        pos = end
    return certs_out

certs = _load_pem_certs(pem)
keep, skipped = [], []
for c in certs:
    k = c.public_key()
    name = c.subject.rfc4514_string()
    ok = (isinstance(k, rsa.RSAPublicKey) and 2048 <= k.key_size <= 4096) or \
         (isinstance(k, ec.EllipticCurvePublicKey) and k.curve.name in ("secp256r1", "secp384r1"))
    (keep if ok else skipped).append((name, c))
keep.sort(key=lambda t: t[0])
with open(out, "w") as f:
    f.write("#pragma once\n// GERADO por tools/gen_roots.py — nao editar a mao.\n")
    f.write("// Fonte: %s (lista de CAs do Mozilla, MPL 2.0). %d raizes mantidas, %d ignoradas\n" % (os.path.basename(src), len(keep), len(skipped)))
    f.write("// (tipo de chave nao suportado pelo verificador do kernel).\n#include \"x509.hpp\"\n\nnamespace net::roots {\n\n")
    for i, (name, c) in enumerate(keep):
        der = c.public_bytes(Encoding.DER)
        f.write("// %s\n// SHA-256 %s\n" % (name.replace("\\", "/"), hashlib.sha256(der).hexdigest()))
        f.write("inline constexpr uint8_t R%d[] = {" % i)
        f.write(",".join(str(b) for b in der))
        f.write("};\n")
    f.write("\ninline constexpr x509::Anchor ALL[] = {\n")
    for i, _ in enumerate(keep):
        f.write("    {R%d, sizeof(R%d)},\n" % (i, i))
    f.write("};\ninline constexpr int COUNT = %d;\n\n} // namespace net::roots\n" % len(keep))
print("%s: %d raizes (%d ignoradas)" % (out, len(keep), len(skipped)))
for n, _ in skipped: print("  ignorada:", n)

