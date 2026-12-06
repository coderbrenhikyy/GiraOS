#!/usr/bin/env python3
"""Servidor TLS de teste (Python ssl = OpenSSL) para validar o cliente TLS 1.3
do GiraOS de ponta a ponta. O roteador virtual do simulador encaminha a porta
443 para uma destas portas locais (ver tests/sock_bridge.cpp).

Uso: tls_server.py <pasta_tls>   -> grava <pasta_tls>/portas.txt ("nome porta")
Cada nome usa um certificado diferente; "tls12" so aceita TLS 1.2.
"""
import os, socket, ssl, sys, threading, time

base = sys.argv[1]
GRANDE = 120000

def pagina(path):
    if path == "/":
        b = ("<html><head><title>Servidor seguro de teste</title></head><body><h1>Conexão segura</h1>"
             "<p>Esta página veio por TLS 1.3.</p><a href=\"/sobre\">Sobre</a></body></html>").encode()
        return b"200 OK", b"text/html; charset=utf-8", b, True
    if path == "/sobre":
        return b"200 OK", b"text/html", b"<html><title>Sobre (seguro)</title><p>ok</p></html>", True
    if path == "/grande":
        return b"200 OK", b"text/plain", bytes((i * 31 + i // 97) & 0xFF for i in range(GRANDE)), True
    if path == "/fecha":
        return b"200 OK", b"text/plain", b"corpo seguro ate o fechamento\n", False
    if path == "/trunca":
        return b"200 OK", b"text/plain", b"corpo cortado sem close_notify\n", False
    return b"404 Not Found", b"text/html", b"<html><title>404</title></html>", True

def atende(conn):
    try:
        req = b""
        while b"\r\n\r\n" not in req and len(req) < 8192:
            d = conn.recv(4096)
            if not d: return
            req += d
        path = req.split(b" ")[1].decode() if req.startswith(b"GET ") else "/"
        st, ct, body, length = pagina(path)
        h = b"HTTP/1.1 " + st + b"\r\nContent-Type: " + ct + b"\r\nConnection: close\r\n"
        if length: h += b"Content-Length: " + str(len(body)).encode() + b"\r\n"
        conn.sendall(h + b"\r\n" + body)
        if path == "/trunca":
            return                                                    # close() sem unwrap(): sem close_notify
        try: conn.unwrap()                                            # close_notify
        except Exception: pass
    except Exception:
        pass
    finally:
        try: conn.close()
        except Exception: pass

def servidor(nome, chain, key, tls12=False):
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    if tls12:
        ctx.minimum_version = ctx.maximum_version = ssl.TLSVersion.TLSv1_2
    else:
        ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.load_cert_chain(os.path.join(base, chain), os.path.join(base, key))
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", 0))
    s.listen(16)
    def loop():
        while True:
            c, _ = s.accept()
            try:
                t = ctx.wrap_socket(c, server_side=True)
            except Exception:
                c.close()
                continue
            threading.Thread(target=atende, args=(t,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return s.getsockname()[1]

def http_simples():
    """Mesmas paginas sem TLS (HTTP/1.1, Connection: close)."""
    s = socket.socket()
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", 0))
    s.listen(16)
    def loop():
        while True:
            c, _ = s.accept()
            threading.Thread(target=atende_tcp, args=(c,), daemon=True).start()
    threading.Thread(target=loop, daemon=True).start()
    return s.getsockname()[1]

def atende_tcp(c):
    try:
        req = b""
        while b"\r\n\r\n" not in req and len(req) < 8192:
            d = c.recv(4096)
            if not d: return
            req += d
        path = req.split(b" ")[1].decode() if req.startswith(b"GET ") else "/"
        st, ct, body, length = pagina(path)
        h = b"HTTP/1.1 " + st + b"\r\nContent-Type: " + ct + b"\r\nConnection: close\r\n"
        if length: h += b"Content-Length: " + str(len(body)).encode() + b"\r\n"
        c.sendall(h + b"\r\n" + body)
    except Exception:
        pass
    finally:
        c.close()

portas = {}
for nome, arq in (("ec", "folha_ec"), ("rsa", "folha_rsa"), ("expirado", "expirado"), ("outro_nome", "outro_nome"),
                  ("autoassinado", "autoassinado"), ("sem_ca", "sem_ca"), ("so_cliente", "so_cliente"), ("qemu", "folha_qemu")):
    portas[nome] = servidor(nome, arq + ".chain.pem", arq + ".key")
portas["tls12"] = servidor("tls12", "folha_ec.chain.pem", "folha_ec.key", tls12=True)
portas["http"] = http_simples()
tmp = os.path.join(base, "portas.tmp")
with open(tmp, "w") as f:
    for k, v in portas.items(): f.write("%s %d\n" % (k, v))
os.replace(tmp, os.path.join(base, "portas.txt"))
while True:
    time.sleep(3600)

