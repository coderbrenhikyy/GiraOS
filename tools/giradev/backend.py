def open_read_safe(p):
    with open(p, encoding="utf-8") as _f: return _f.read()

"""Backends de modelo e de pesquisa. Qualquer servidor compativel com OpenAI serve para o GGUF:
  llama-server -m modelo.gguf -c 16384 --port 8080   (llama.cpp)
O texto pesquisado e DADO NAO CONFIAVEL: entra cercado e nunca vira instrucao."""
import json, re, time, urllib.request, urllib.parse, hashlib, os
from typing import List, Dict, Callable, Optional


class LlamaServer:
    def __init__(self, url="http://127.0.0.1:8080/v1/chat/completions", model="local", temperature=0.2, timeout=900):
        self.url, self.model, self.temp, self.timeout = url, model, temperature, timeout

    def chat(self, messages: List[Dict[str, str]]) -> str:
        body = json.dumps({"model": self.model, "messages": messages, "temperature": self.temp, "stream": False}).encode()
        req = urllib.request.Request(self.url, body, {"Content-Type": "application/json"})
        with urllib.request.urlopen(req, timeout=self.timeout) as r:
            return json.load(r)["choices"][0]["message"]["content"]


class Scripted:
    """Modelo de mentira para testes: responde na ordem."""
    def __init__(self, replies: List[str]): self.replies, self.calls = list(replies), []
    def chat(self, messages):
        self.calls.append([dict(m) for m in messages])
        return self.replies.pop(0) if self.replies else ""


def strip_html(h: str) -> str:
    h = re.sub(r"(?is)<(script|style|noscript).*?</\1>", " ", h)
    return re.sub(r"\s+", " ", re.sub(r"(?s)<[^>]+>", " ", h)).strip()


class Researcher:
    """Pesquisa com allowlist de dominios, cache em disco e limite de tamanho."""
    def __init__(self, cache_dir: str, allow: List[str], fetch: Optional[Callable[[str], str]] = None, max_chars=6000,
                 search_host: str = "duckduckgo.com"):
        self.cache, self.allow, self.max, self.search_host = cache_dir, allow, max_chars, search_host
        self.fetch = fetch or self._http
        os.makedirs(cache_dir, exist_ok=True)

    def _http(self, url: str) -> str:
        req = urllib.request.Request(url, headers={"User-Agent": "giradev/0.1"})
        with urllib.request.urlopen(req, timeout=20) as r:
            return r.read(2_000_000).decode("utf-8", "replace")

    def _ok(self, url: str) -> bool:
        h = urllib.parse.urlparse(url).hostname or ""
        return any(h == d or h.endswith("." + d) for d in self.allow)

    def search(self, query: str) -> str:
        url = "https://duckduckgo.com/html/?q=" + urllib.parse.quote(query)
        return self.get(url, query, is_search=True)

    def get(self, url: str, label: str = "", is_search: bool = False) -> str:
        if not (self._ok(url) or (is_search and urllib.parse.urlparse(url).hostname == self.search_host)): return "[pesquisa bloqueada: dominio fora da allowlist]"
        key = os.path.join(self.cache, hashlib.sha256(url.encode()).hexdigest()[:24] + ".txt")
        if os.path.exists(key):
            txt = open_read_safe(key)
        else:
            try: txt = strip_html(self.fetch(url))
            except Exception as e: return f"[pesquisa falhou: {type(e).__name__}]"
            with open(key, "w", encoding="utf-8") as _kf: _kf.write(txt)
        return ("<<DADO_NAO_CONFIAVEL fonte=%s>>\n%s\n<<FIM_DADO_NAO_CONFIAVEL>>" % (url, txt[: self.max]))
