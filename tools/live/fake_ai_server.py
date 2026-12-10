#!/usr/bin/env python3
"""Servidor de IA FALSO, compativel com /v1/chat/completions, para testar o app Assistente do GiraOS de ponta a ponta
(no QEMU o convidado enxerga este PC em 10.0.2.2). Nao e IA: responde por palavra-chave da ULTIMA mensagem do usuario
e devolve tool_calls reais, para exercitar o laco de ferramentas, a confirmacao e o historico.

  python3 tools/live/fake_ai_server.py [porta=11434]     (registra cada requisicao em stdout)

Palavras-chave: "pasta" -> list_dir /disco ; "log" -> flight_log problems ; "voo" -> flight_log full (fim do log, 12 linhas) ; "shell" -> shell 'ls /disco' (pede permissao) ;
"gravar" -> write_file /disco/assistente-teste.txt (pede permissao) ; "ler" -> read_file /usuarios/admin/assistente.cfg ;
"auditoria completa" -> audit_report, save_update, resumo ; "erro429" -> HTTP 429 ; outra coisa -> resposta de texto. Depois de um role=tool, responde com um resumo do resultado.
"""
import json
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 11434


def call(name, args):
    return {"choices": [{"message": {"role": "assistant", "content": None, "tool_calls": [
        {"id": "call_" + name, "type": "function", "function": {"name": name, "arguments": json.dumps(args)}}]},
        "finish_reason": "tool_calls"}]}


def text(t):
    return {"choices": [{"message": {"role": "assistant", "content": t}, "finish_reason": "stop"}]}


class H(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        req = json.loads(self.rfile.read(n) or b"{}")
        msgs = req.get("messages", [])
        auth = self.headers.get("Authorization", "(sem Authorization)")
        last = msgs[-1] if msgs else {}
        print("REQ %s modelo=%s msgs=%d tools=%d auth=%s ultimo=%s" % (self.path, req.get("model"), len(msgs),
              len(req.get("tools", [])), auth[:14], last.get("role")), flush=True)
        status = 200
        tid = last.get("tool_call_id", "")
        if last.get("role") == "tool" and tid == "call_audit_report":   # auditoria: relatorio -> pacote -> resumo
            body = call("save_update", {"name": "auditoria-001", "content": "# Auditoria\n\n- achado de teste\n\n## `kernel/exemplo.cpp`\n```\n<<<<<<< BUSCAR\na\n=======\nb\n>>>>>>> SUBSTITUIR\n```\n"})
        elif last.get("role") == "tool" and tid == "call_save_update":
            body = text("Auditoria concluida. Pacote salvo: " + last.get("content", ""))
        elif last.get("role") == "tool":
            body = text("Pronto. A ferramenta devolveu %d caracteres:\n%s" % (len(last.get("content", "")), ("\n".join([x for x in last.get("content", "").splitlines() if "cpu=" in x][-6:]) or last.get("content", "")[-700:])))
        else:
            q = (last.get("content") or "").lower()
            if "auditoria completa" in q:
                body = call("audit_report", {})
            elif "erro429" in q:
                status, body = 429, {"error": {"message": "rate limit"}}
            elif "pasta" in q:
                body = call("list_dir", {"path": "/disco"})
            elif "voo" in q:
                body = call("flight_log", {"which": "full", "lines": 200})
            elif "log" in q:
                body = call("flight_log", {"which": "problems", "lines": 20})
            elif "shell" in q:
                body = call("shell", {"command": "ls /disco"})
            elif "gravar" in q:
                body = call("write_file", {"path": "/disco/assistente-teste.txt", "content": "escrito pelo assistente de teste\n"})
            elif "ler" in q:
                body = call("read_file", {"path": "/usuarios/admin/assistente.cfg"})
            else:
                body = text("Ola! Sou o servidor de teste. Voce disse: " + (last.get("content") or "")[:80])
        out = json.dumps(body).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)


if __name__ == "__main__":
    print("servidor de IA falso em 0.0.0.0:%d" % PORT, flush=True)
    HTTPServer(("0.0.0.0", PORT), H).serve_forever()
