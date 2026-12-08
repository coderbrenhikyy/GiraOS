#!/usr/bin/env python3
"""Gate automatizado GIRA-34 / R3-A2: verifica alcance E USO REAL de simbolos em producao
(nao basta #include), detecta modulos INCLUIDO-MAS-NUNCA-USADO e proibe wrappers de experimental/."""

import os
import re
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
INC_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
EXP_WRAP_RE = re.compile(r'#\s*include\s*"\.\./experimental/[^"]+"')


def resolve_inc(cur_file: str, inc: str) -> str | None:
    cand = os.path.normpath(os.path.join(os.path.dirname(cur_file), inc))
    if os.path.isfile(cand):
        return cand
    cand2 = os.path.normpath(os.path.join(ROOT, inc))
    if os.path.isfile(cand2):
        return cand2
    return None


def collect_reachable(entrypoints: list[str]) -> set[str]:
    visited: set[str] = set()
    stack = [os.path.join(ROOT, e) for e in entrypoints if os.path.isfile(os.path.join(ROOT, e))]
    while stack:
        cur = stack.pop()
        rel = os.path.relpath(cur, ROOT)
        if rel in visited:
            continue
        visited.add(rel)
        try:
            with open(cur, "r", encoding="utf-8", errors="replace") as f:
                txt = f.read()
        except OSError:
            continue
        for inc in INC_RE.findall(txt):
            nxt = resolve_inc(cur, inc)
            if nxt:
                stack.append(nxt)
    return visited


def strip_comments_and_includes(txt: str) -> str:
    txt = re.sub(r'/\*.*?\*/', '', txt, flags=re.S)
    txt = re.sub(r'//.*', '', txt)
    txt = re.sub(r'^\s*#\s*include\s+.*$', '', txt, flags=re.M)
    return txt


def check_symbol_used_in_prod(module_rel: str, symbols: list[str], prod_files: set[str]) -> tuple[bool, list[str]]:
    """Verifica se ao menos um simbolo publico do modulo e referenciado em outro arquivo de producao."""
    callers: list[str] = []
    pat = re.compile("|".join(re.escape(s) for s in symbols))
    for pf in sorted(prod_files):
        if pf == module_rel:
            continue
        full = os.path.join(ROOT, pf)
        try:
            with open(full, "r", encoding="utf-8", errors="replace") as f:
                body = strip_comments_and_includes(f.read())
        except OSError:
            continue
        if pat.search(body):
            callers.append(pf)
    return (len(callers) > 0, callers)


def run_check(extra_critical: dict[str, list[str]] | None = None, extra_entrypoints: list[str] | None = None) -> tuple[int, list[str], list[str]]:
    errors: list[str] = []
    included_unused: list[str] = []

    # 1) Proibe wrappers de redirecionamento para ../experimental/ em diretorios de producao
    for prod_dir in ("kernel", "arch", "net"):
        base = os.path.join(ROOT, prod_dir)
        for dirpath, _, filenames in os.walk(base):
            for fn in sorted(filenames):
                if not fn.endswith((".hpp", ".h")):
                    continue
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, ROOT)
                with open(full, "r", encoding="utf-8", errors="replace") as f:
                    lines = f.readlines()
                if len(lines) <= 10 and any(EXP_WRAP_RE.search(ln) for ln in lines):
                    errors.append(f"WRAPPER_EXPERIMENTAL_EM_PROD: {rel}")

    # 2) Grafo transitivo a partir dos entrypoints de producao
    entrypoints = [
        "kernel/main.cpp",
        "boot/uefi_boot.cpp",
        "arch/x86_64/kernel_x86.cpp",
        "arch/x86_64/hal_x86.cpp",
        "arch/arm64/kernel_arm64.cpp",
        "arch/arm64/hal_arm64.cpp",
        "arch/armv7/hal_arm32.cpp",
        "arch/riscv64/hal_riscv64.cpp",
    ]
    if extra_entrypoints:
        entrypoints.extend(extra_entrypoints)
    reachable = collect_reachable(entrypoints)

    # 3) Modulos criticos: exige alcance POR INCLUDE + USO REAL DE SIMBOLO em outro arquivo de producao
    critical_symbols: dict[str, list[str]] = {
        "kernel/persist_journal.hpp": ["persist::store()", "attach_disk_backend", "recover_from_disk"],
        "kernel/heap.hpp": ["kheap::", "KHeap", "kmalloc", "kfree"],
        "kernel/diaglog.hpp": ["diaglog::capture", "diaglog::enter_panic", "diaglog::dump"],
        "kernel/crypto/random.hpp": ["crypto::rng()"],
        "kernel/crypto/ecc.hpp": ["ecdsa_verify", "ec_load_point"],
        "net/tls.hpp": ["net::tls::", "tls::Client"],
        "net/x509.hpp": ["x509::validate", "x509::parse"],
        "kernel/pmm.hpp": ["pmm::global_pmm", "PhysicalMemoryManager"],
        "kernel/vmm.hpp": ["vmm::VmmSpace", "verify_wx_invariant"],
        "kernel/page_fault.hpp": ["pf::handle_fault", "pf::FixupTable"],
        "kernel/process.hpp": ["proc::ProcessTable"],
    }
    if extra_critical:
        critical_symbols.update(extra_critical)

    used_count = 0
    for mod, syms in critical_symbols.items():
        if mod not in reachable:
            errors.append(f"MODULO_CRITICO_INALCANCAVEL: {mod}")
            continue
        used, _callers = check_symbol_used_in_prod(mod, syms, reachable)
        if not used:
            included_unused.append(mod)
            errors.append(f"INCLUIDO-MAS-NUNCA-USADO: {mod} (nenhum simbolo {syms} referenciado em prod)")
        else:
            used_count += 1

    # 4) Auditoria informativa de modulos de hardware/seguranca incluidos mas potencialmente subutilizados
    audit_watch = {
        "arch/dell_safe_charge.hpp": ["safe_charger()", "DellSafeCharger"],
        "arch/intel_hd5500.hpp": ["hd5500::", "IntelHd5500"],
        "arch/usb_universal.hpp": ["usb_univ::usb()", "UniversalUsbManager"],
        "kernel/installer_stream64.hpp": ["Stream64Installer"],
    }
    for mod, syms in audit_watch.items():
        if mod in reachable:
            used, _ = check_symbol_used_in_prod(mod, syms, reachable)
            if not used:
                included_unused.append(f"{mod} (alerta: apenas utilitario ou via shell_v4)")

    if errors:
        return (1, errors, included_unused)

    print(
        f"PASS: prod-reachability-check (0 wrappers experimentais, "
        f"{len(reachable)} arquivos alcancaveis, {used_count}/{len(critical_symbols)} criticos COM USO REAL verificado)"
    )
    if included_unused:
        print("INFO INCLUIDO-MAS-NUNCA-USADO (watch): " + ", ".join(included_unused))
    return (0, errors, included_unused)


def main() -> int:
    rc, errors, _ = run_check()
    for e in errors:
        print(f"FAIL: {e}", file=sys.stderr)
    return rc


if __name__ == "__main__":
    raise SystemExit(main())
