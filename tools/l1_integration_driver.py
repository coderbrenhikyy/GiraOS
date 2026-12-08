#!/usr/bin/env python3
"""GiraLink L1 — passo 11: driver do loop completo (operador).

O binario C++ (tests/giralink_integration_test) e o aparelho: roda o
agente com relogio real e um transporte sobre um diretorio local. Este
driver e o operador: le device.json, pareia com sealed box real (X25519
+ HKDF + AES-GCM, via l1_sealedbox.py — NUNCA a mascara PBKDF2 do
mailbox.py), escreve jobs, confere os resultados assinados e mede
latencia + contagens. Uso:

    /home/hatch/.venv-l1/bin/python l1_integration_driver.py [binario] [dir-trabalho]

O diretorio de trabalho e criado do zero a cada execucao. Saida: resumo
com latencias e PASS/FAIL por fase; exit 0 so se tudo verificar.
"""
import base64
import json
import os
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from l1_sealedbox import canonical, make_job, sealed_seal, verify_result  # noqa: E402

DEVICE_ID = "gira-5558-01"
BIN = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    HERE, "l1-src", "build", "host", "giralink_integration_test")
WORK = sys.argv[2] if len(sys.argv) > 2 else tempfile.mkdtemp(prefix="giralink-int-")

MAILBOX = os.path.join(WORK, "mailbox")
DEVDIR = os.path.join(MAILBOX, "devices", DEVICE_ID)
CODE_FILE = os.path.join(WORK, "code.txt")

FAILS = []


def check(cond, msg):
    print(("PASS: " if cond else "FAIL: ") + msg)
    if not cond:
        FAILS.append(msg)


def wait_for(path, timeout=60.0, desc="arquivo"):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if os.path.exists(path):
            return True
        time.sleep(0.2)
    print("TIMEOUT esperando %s (%s)" % (desc, path))
    return False


def read_put_body(path):
    """Le um arquivo escrito pelo transporte (corpo PUT decodificado)."""
    with open(path, "rb") as f:
        return f.read()


def decode_put_file(path):
    """Um arquivo de resultado/device.json pode ser corpo PUT cru ou JSON decodificado.

    O transporte do teste grava o conteudo decodificado; se o arquivo for
    um corpo PUT ({"content": b64, ...}), decodifica.
    """
    raw = read_put_body(path)
    try:
        doc = json.loads(raw.decode("utf-8"))
    except Exception:
        return raw
    if isinstance(doc, dict) and "content" in doc:
        return base64.b64decode(doc["content"])
    return raw


def main():
    for sub in ("pair", "jobs", "results", "chunks"):
        os.makedirs(os.path.join(DEVDIR, sub), exist_ok=True)
    print("work dir: %s" % WORK)
    print("binario: %s" % BIN)
    if not os.path.exists(BIN):
        print("FAIL: binario nao existe — compile com make test-giralink-integration")
        return 1

    t_start = time.time()
    proc = subprocess.Popen(
        [BIN, MAILBOX, DEVICE_ID, CODE_FILE],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    # ---- 1. device.json -------------------------------------------------
    dev_json = os.path.join(DEVDIR, "device.json")
    check(wait_for(dev_json, 60, "device.json"), "aparelho publicou device.json")
    if FAILS:
        proc.kill()
        return 1
    t_device = time.time()
    device_doc = json.loads(decode_put_file(dev_json).decode("utf-8"))
    pub = base64.b64decode(device_doc["pubkey_b64"])
    check(device_doc["device_id"] == DEVICE_ID, "device.json tem o device_id certo")
    print("device.json em %.1f s; pubkey=%s..." % (t_device - t_start, device_doc["pubkey_b64"][:16]))

    # ---- 2. pareamento ----------------------------------------------------
    check(wait_for(CODE_FILE, 30, "codigo de pareamento"), "codigo de pareamento exposto (harness)")
    if FAILS:
        proc.kill()
        return 1
    with open(CODE_FILE) as f:
        code = int(f.read().strip())
    print("codigo: %06d" % code)
    session_key = os.urandom(32)
    pt = session_key + code.to_bytes(4, "little")
    blob = sealed_seal(pub, pt, aad=DEVICE_ID.encode())
    pair_doc = {
        "v": "1",
        "device_id": DEVICE_ID,
        "operator_pubkey_b64": base64.b64encode(blob[:32]).decode(),
        "sealed_b64": base64.b64encode(blob).decode(),
    }
    t_pair_sent = time.time()
    pair_name = "pair-%d.json" % int(t_pair_sent * 1000)
    with open(os.path.join(DEVDIR, "pair", pair_name), "w") as f:
        f.write(json.dumps(pair_doc))
    print("pair file enviado: %s" % pair_name)

    hb = os.path.join(DEVDIR, "heartbeat.json")
    check(wait_for(hb, 60, "heartbeat.json (pareado)"), "aparelho pareou (heartbeat.json)")
    t_paired = time.time()
    print("pareado em %.1f s apos o pair file" % (t_paired - t_pair_sent))

    # ---- 3. jobs ------------------------------------------------------------
    jobs = [
        (1, "ping", "job-ping0001", {}),
        (2, "status", "job-status0002", {}),
        (3, "log.read", "job-log0003", {"lines": 50, "path": "/gira/logs/gira-link-audit.log"}),
        (4, "screenshot", "job-shot0004", {"quality": 80}),
    ]
    latencies = {}
    for seq, op, job_id, args in jobs:
        job = make_job(session_key, DEVICE_ID, job_id, seq, op, args)
        name = "%06d-%s.json" % (seq, job_id)
        t_sent = time.time()
        with open(os.path.join(DEVDIR, "jobs", name), "w") as f:
            f.write(canonical(job))
        result_name = "%06d-%s.result.json" % (seq, job_id)
        result_path = os.path.join(DEVDIR, "results", result_name)
        ok = wait_for(result_path, 60, "resultado de %s" % op)
        check(ok, "job %s (seq %d) tem resultado" % (op, seq))
        if not ok:
            continue
        latencies[op] = time.time() - t_sent
        result = json.loads(decode_put_file(result_path).decode("utf-8"))
        check(verify_result(session_key, result), "resultado de %s tem sig valida" % op)
        check(result.get("ok") is True, "resultado de %s ok=true" % op)
        data = result.get("data", {})
        if op == "ping":
            check(data.get("pong") is True, "ping: pong=true")
        elif op == "status":
            check("procs" in data and "ip" in data, "status: procs/ip presentes")
        elif op == "log.read":
            check(isinstance(data.get("lines"), list) and len(data["lines"]) >= 1,
                  "log.read: linhas devolvidas (%d)" % len(data.get("lines", [])))
            check(any("paired" in line for line in data.get("lines", [])),
                  "log.read: linha de auditoria 'paired' presente")
        elif op == "screenshot":
            check(data.get("format") == "jpeg", "screenshot: formato jpeg inline")
            img = base64.b64decode(data.get("image_b64", ""))
            check(img[:2] == b"\xff\xd8" and len(img) <= 512 * 1024,
                  "screenshot: JPEG valido (%d B, <= 512 KiB)" % len(img))
        print("job %-10s latencia %.1f s" % (op, latencies[op]))

    # ---- 4. agent.off ---------------------------------------------------------
    off_id = "job-off00001"
    job = make_job(session_key, DEVICE_ID, off_id, 5, "agent.off", {})
    with open(os.path.join(DEVDIR, "jobs", "000005-%s.json" % off_id), "w") as f:
        f.write(canonical(job))
    off_result = os.path.join(DEVDIR, "results", "000005-%s.result.json" % off_id)
    check(wait_for(off_result, 60, "resultado de agent.off"), "agent.off tem resultado")
    if os.path.exists(off_result):
        result = json.loads(decode_put_file(off_result).decode("utf-8"))
        check(verify_result(session_key, result), "agent.off: sig valida")
        check(result.get("data", {}).get("agent") == "off", "agent.off: data.agent=off")
    try:
        out, _ = proc.communicate(timeout=60)
    except subprocess.TimeoutExpired:
        proc.kill()
        out, _ = proc.communicate()
        check(False, "aparelho desligou apos agent.off (timeout)")
    else:
        check(proc.returncode == 0, "aparelho saiu com rc=0 apos agent.off (rc=%s)" % proc.returncode)
    print("--- saida do aparelho ---")
    print(out)
    print("--- fim da saida ---")

    # ---- 5. session_key nunca em claro -----------------------------------------
    leaked = []
    for root, _dirs, files in os.walk(MAILBOX):
        for fn in files:
            p = os.path.join(root, fn)
            with open(p, "rb") as f:
                if session_key in f.read():
                    leaked.append(p)
    check(not leaked, "session_key NAO aparece em claro em nenhum arquivo da mailbox")
    if leaked:
        print("vazou em: %s" % leaked)

    total = time.time() - t_start
    print("RESUMO: pareamento %.1f s; latencias %s; total %.1f s" % (
        t_paired - t_pair_sent,
        {k: round(v, 1) for k, v in latencies.items()}, total))
    print("RESULT: %s (%d falhas)" % ("PASS" if not FAILS else "FAIL", len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
