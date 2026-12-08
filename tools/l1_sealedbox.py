"""GiraLink L1 — sealed box + JSON canonico + HMAC (lado Python).

Espelho byte-exato de net/giralink/sealed.hpp, sig.hpp e json_min.hpp.

DIVERGENCIA REGISTRADA (codigo manda, texto da analise perde): o texto da
L1-ANALISE.md diz "AES-128-GCM", mas sealed.hpp passa a chave HKDF inteira
(32 bytes) para crypto::AesGcm::seal(key, 32, ...) — ou seja, o cifrador
real e AES-256-GCM. Este modulo usa AESGCM com a chave de 32 bytes (mais
forte; o interop C++ <-> Python so funciona assim — verificado no teste
do passo 3, giralink_sealed_test, vetor fixo).

Construcao (sealed.hpp):
  eph_priv <- aleatorio (32 B), eph_pub = X25519(eph_priv, base)
  shared   = X25519(eph_priv, pub)              [recusado se == 0]
  prk      = HKDF-Extract(salt=eph_pub, ikm=shared)
  key      = HKDF-Expand(prk, info="gira-link/sealed-box/v1", 32)
  ct||tag  = AES-256-GCM(key, nonce[12], aad, pt)
  saida    = eph_pub || nonce || ct||tag

JSON canonico (json_min.hpp): chaves ordenadas por byte, sem espacos;
escapes: '"' -> '\"', '\\' -> '\\\\', '\n', '\r', '\t'; outros < 0x20 ->
'\\u00xx' (hex minusculo); bytes >= 0x20 crus (UTF-8 nao e escapado).
DIFERE de mailbox.py::canonical (json.dumps, ensure_ascii=True, que escapa
>= 0x7f como \\uXXXX): para payloads ASCII os dois coincidem; os testes
de interop usam ASCII. Nao usar mailbox.canonical para assinar jobs.

HMAC (sig.hpp): job = HMAC(session_key, canonico(
  {v,type,id,seq,device_id,op,args,sha256})); resultado = HMAC(session_key,
  canonico({v,type,id,seq,device_id,ok,error,data})).
  `args`/`error`/`data` entram como fragmentos JSON ja renderizados.
"""
from __future__ import annotations

import base64
import hashlib
import hmac as hmac_mod
import json
import os

from cryptography.hazmat.primitives.asymmetric.x25519 import (
    X25519PrivateKey,
    X25519PublicKey,
)
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

SEALED_INFO = b"gira-link/sealed-box/v1"
SEALED_OVERHEAD = 32 + 12 + 16  # eph_pub || nonce || tag


# ---------------------------------------------------------------- sealed box
def sealed_seal_with(eph_priv_bytes: bytes, nonce: bytes, pub: bytes,
                     pt: bytes, aad: bytes | None = None) -> bytes:
    """Variante deterministica (so p/ vetor de teste): eph_priv e nonce fixos."""
    eph_priv = X25519PrivateKey.from_private_bytes(eph_priv_bytes)
    eph_pub = eph_priv.public_key().public_bytes_raw()
    shared = eph_priv.exchange(X25519PublicKey.from_public_bytes(pub))
    if shared == bytes(32):
        raise ValueError("shared zero")
    prk = hmac_mod.new(eph_pub, shared, hashlib.sha256).digest()
    key = _hkdf_expand(prk)
    return eph_pub + nonce + AESGCM(key).encrypt(nonce, pt, aad or b"")


def sealed_seal(pub: bytes, pt: bytes, aad: bytes | None = None) -> bytes:
    """Sela pt para pub. Retorna eph_pub || nonce || ct||tag."""
    if len(pub) != 32 or pub == bytes(32):
        raise ValueError("pub invalida")
    eph_priv = X25519PrivateKey.generate()
    eph_pub = eph_priv.public_key().public_bytes_raw()
    shared = eph_priv.exchange(X25519PublicKey.from_public_bytes(pub))
    if shared == bytes(32):
        raise ValueError("shared zero")
    # HKDF-Extract(salt=eph_pub, ikm=shared) == HMAC(eph_pub, shared).
    prk = hmac_mod.new(eph_pub, shared, hashlib.sha256).digest()
    key = _hkdf_expand(prk)
    nonce = os.urandom(12)
    ct_tag = AESGCM(key).encrypt(nonce, pt, aad or b"")
    return eph_pub + nonce + ct_tag


def _hkdf_expand(prk: bytes) -> bytes:
    """HKDF-Expand(prk, info=SEALED_INFO, 32) manual (RFC 5869)."""
    out = b""
    t = b""
    i = 1
    while len(out) < 32:
        t = hmac_mod.new(prk, t + SEALED_INFO + bytes([i]), hashlib.sha256).digest()
        out += t
        i += 1
    return out[:32]


def sealed_open(priv: bytes, blob: bytes, aad: bytes | None = None) -> bytes:
    """Abre eph_pub || nonce || ct||tag com priv. Levanta excecao se adulterado."""
    if len(priv) != 32 or len(blob) < SEALED_OVERHEAD:
        raise ValueError("blob/priv invalido")
    eph_pub, nonce, ct_tag = blob[:32], blob[32:44], blob[44:]
    if eph_pub == bytes(32):
        raise ValueError("eph_pub zero")
    shared = X25519PrivateKey.from_private_bytes(priv).exchange(
        X25519PublicKey.from_public_bytes(eph_pub))
    if shared == bytes(32):
        raise ValueError("shared zero")
    prk = hmac_mod.new(eph_pub, shared, hashlib.sha256).digest()
    key = _hkdf_expand(prk)
    return AESGCM(key).decrypt(nonce, ct_tag, aad or b"")


# ---------------------------------------------------------------- JSON canonico
def _escape_str(s: str) -> str:
    out = ['"']
    for ch in s:
        o = ord(ch)
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\r":
            out.append("\\r")
        elif ch == "\t":
            out.append("\\t")
        elif o < 0x20:
            out.append("\\u%04x" % o)
        else:
            out.append(ch)
    out.append('"')
    return "".join(out)


def canonical(obj) -> str:
    """Renderiza obj em JSON canonico (== json_min.hpp::json_object)."""
    if obj is None:
        return "null"
    if obj is True:
        return "true"
    if obj is False:
        return "false"
    if isinstance(obj, int):
        return str(obj)
    if isinstance(obj, str):
        return _escape_str(obj)
    if isinstance(obj, (list, tuple)):
        return "[" + ",".join(canonical(v) for v in obj) + "]"
    if isinstance(obj, dict):
        keys = sorted(obj.keys(), key=lambda k: k.encode("utf-8"))
        return "{" + ",".join(_escape_str(k) + ":" + canonical(obj[k]) for k in keys) + "}"
    raise TypeError("tipo nao suportado em JSON canonico: %r" % type(obj))


def canonical_str(s: str) -> str:
    return _escape_str(s)


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def b64(data: bytes) -> str:
    return base64.b64encode(data).decode("ascii")


def unb64(text: str) -> bytes:
    return base64.b64decode(text.encode("ascii"))


# ---------------------------------------------------------------- HMAC / jobs
def sign_job(session_key: bytes, v: str, type_: str, job_id: str, seq: int,
             device_id: str, op: str, args_json: str, sha256: str) -> str:
    """== giralink::sign_job. args_json e sha256 ja renderizados."""
    canon = ("{\"args\":" + args_json
             + ",\"device_id\":" + _escape_str(device_id)
             + ",\"id\":" + _escape_str(job_id)
             + ",\"op\":" + _escape_str(op)
             + ",\"seq\":" + str(seq)
             + ",\"sha256\":" + _escape_str(sha256)
             + ",\"type\":" + _escape_str(type_)
             + ",\"v\":" + _escape_str(v) + "}")
    return hmac_mod.new(session_key, canon.encode("utf-8"), hashlib.sha256).hexdigest()


def sign_result(session_key: bytes, v: str, type_: str, job_id: str, seq: int,
                device_id: str, ok: bool, error_json: str, data_json: str) -> str:
    """== giralink::sign_result. error_json = objeto ou "null"."""
    canon = ("{\"data\":" + data_json
             + ",\"device_id\":" + _escape_str(device_id)
             + ",\"error\":" + error_json
             + ",\"id\":" + _escape_str(job_id)
             + ",\"ok\":" + ("true" if ok else "false")
             + ",\"seq\":" + str(seq)
             + ",\"type\":" + _escape_str(type_)
             + ",\"v\":" + _escape_str(v) + "}")
    return hmac_mod.new(session_key, canon.encode("utf-8"), hashlib.sha256).hexdigest()


def make_job(session_key: bytes, device_id: str, job_id: str, seq: int,
             op: str, args: dict) -> dict:
    """Monta um job assinado (dicionario pronto p/ Mailbox.write_job)."""
    args_json = canonical(args)
    sha = sha256_hex(args_json.encode("utf-8"))
    sig = sign_job(session_key, "gira-link/1.0", "job", job_id, seq, device_id, op,
                   args_json, sha)
    return {"v": "gira-link/1.0", "type": "job", "id": job_id, "seq": seq,
            "device_id": device_id, "op": op, "args": args,
            "sha256": sha, "sig": sig}


def verify_result(session_key: bytes, result: dict) -> bool:
    """Confere a assinatura de um resultado lido da mailbox."""
    error_json = "null" if result.get("error") is None else canonical(result["error"])
    data_json = canonical(result["data"])
    expect = sign_result(session_key, result["v"], result["type"], result["id"],
                         result["seq"], result["device_id"], result["ok"],
                         error_json, data_json)
    return hmac_mod.compare_digest(expect, result["sig"])
