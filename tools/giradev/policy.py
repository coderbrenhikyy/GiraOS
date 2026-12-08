"""Politica de seguranca. O agente NUNCA escreve fora do repositorio, nunca edita a si mesmo
e nunca promove sozinho codigo que toca hardware/boot/instalador (aprovacao humana)."""
import fnmatch, os
from typing import List, Tuple

DENY = ["tools/giradev/*", ".giradev/*", "giradev.json", ".git/*", "*.efi", "*.exe", "*.so", "*.bin",
        "*.png", "*.ico", "*.zip", "*.hex", "SECURITY.md", "tools/gira_sign.py", "net/roots.hpp",
        "Makefile", ".github/*", "tools/design_lint.py", "build.sh", "tests/*.py", "tools/*.py"]
# [GIRA-27] Default-approval para todo codigo privilegiado (arch, kernel, net, boot) e instaladores
APPROVAL = ["arch/*", "kernel/*", "net/*", "boot/*",
            "tools/windows_setup/*", "tools/dell_adaptador_id/*", "ui/shell_carga.hpp"]
ALLOWED_EXT = {".hpp", ".cpp", ".h", ".c", ".md", ".py", ".sh", ".json", ".txt", ".cfg", ".yml", ".mk", ""}
MAX_FILE = 2 * 1024 * 1024


def norm(path: str) -> Tuple[str, str]:
    """('caminho_normalizado', '') ou ('', motivo)."""
    p = path.replace("\\", "/").strip()
    if not p or p.startswith("/") or (len(p) > 1 and p[1] == ":") or "\x00" in p:
        return "", "caminho absoluto/invalido"
    q = os.path.normpath(p).replace("\\", "/")
    if q == ".." or q.startswith("../") or q.startswith("./.."):
        return "", "sai do repositorio"
    return q, ""


def _m(path, pats): return any(fnmatch.fnmatch(path, g) for g in pats)


def check(path: str, size: int = 0) -> Tuple[str, str]:
    """('ok'|'approval'|'deny', motivo)."""
    q, why = norm(path)
    if why: return "deny", why
    if _m(q, DENY): return "deny", "caminho protegido contra o agente"
    if os.path.splitext(q)[1].lower() not in ALLOWED_EXT: return "deny", "extensao nao permitida"
    if size > MAX_FILE: return "deny", "arquivo grande demais"
    if _m(q, APPROVAL): return "approval", "toca hardware/boot/instalador/cripto: exige aprovacao humana"
    return "ok", ""


def summarize(paths: List[str]):
    deny, appr = [], []
    for p in paths:
        s, why = check(p)
        if s == "deny": deny.append((p, why))
        elif s == "approval": appr.append(p)
    return deny, appr
