"""Leitura do .md de entrada: prompt + blocos '## `caminho`' (mesmo formato de tools/master_md.py)
e das respostas do modelo (arquivo inteiro ou blocos BUSCAR/SUBSTITUIR)."""
import re
from dataclasses import dataclass
from typing import List, Optional, Tuple

HDR = re.compile(r"^## `([^`\n]+)`[ \t]*(?:\((?:editar|editar-parcial)\))?[ \t]*$")
FENCE = re.compile(r"^(`{3,})[\w+.-]*[ \t]*$")
S_MARK, M_MARK, E_MARK = "<<<<<<< BUSCAR", "=======", ">>>>>>> SUBSTITUIR"


@dataclass
class Edit:
    path: str
    content: Optional[str] = None                       # arquivo inteiro
    pairs: Optional[List[Tuple[str, str]]] = None       # (buscar, substituir)


def _blocks(text: str):
    """Devolve (edits_brutos, texto_fora_dos_blocos)."""
    lines = text.split("\n")
    i, out, outside = 0, [], []
    while i < len(lines):
        m = HDR.match(lines[i])
        if m and i + 1 < len(lines):
            j = i + 1
            while j < len(lines) and lines[j].strip() == "":
                j += 1
            f = FENCE.match(lines[j]) if j < len(lines) else None
            if f:
                fence, k = f.group(1), j + 1
                body = []
                while k < len(lines) and lines[k] != fence:
                    body.append(lines[k]); k += 1
                if k < len(lines):                      # fechou
                    out.append((m.group(1), "\n".join(body)))
                    i = k + 1
                    continue
        outside.append(lines[i]); i += 1
    return out, "\n".join(outside)


def _pairs(body: str):
    pairs, st, buf, a = [], 0, [], []
    for ln in body.split("\n"):
        if ln.startswith(S_MARK) and st == 0: st, a = 1, []
        elif ln == M_MARK and st == 1: st, buf = 2, []
        elif ln.startswith(E_MARK) and st == 2:
            pairs.append(("\n".join(a), "\n".join(buf))); st = 0
        elif st == 1: a.append(ln)
        elif st == 2: buf.append(ln)
    return pairs if st == 0 else None


def parse(text: str) -> Tuple[List[Edit], str]:
    raw, outside = _blocks(text)
    edits = []
    for path, body in raw:
        if S_MARK in body:
            p = _pairs(body)
            if p: edits.append(Edit(path, pairs=p))
        else:
            edits.append(Edit(path, content=body + ("\n" if body and not body.endswith("\n") else "")))
    return edits, outside


def prompt_of(outside: str) -> str:
    """Remove a lista de arquivos do apendice ('- `caminho`') e linhas vazias repetidas."""
    keep = [l for l in outside.split("\n") if not re.match(r"^- `[^`]+`\s*$", l)]
    return re.sub(r"\n{3,}", "\n\n", "\n".join(keep)).strip()


def research_requests(text: str) -> List[str]:
    return [m.group(1).strip() for m in re.finditer(r"^PESQUISAR:\s*(.+)$", text, re.M)][:3]


def read_requests(text: str) -> List[str]:
    return [m.group(1).strip() for m in re.finditer(r"^LER:\s*(https?://\S+)$", text, re.M)][:3]
