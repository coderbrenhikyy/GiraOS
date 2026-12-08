"""Motor autonomo do GiraDev: varre o repositorio, localiza erros/riscos, executa
gates de compilacao (ASan+UBSan, ABI, lint, unitarios) e gera relatorio detalhado."""
from dataclasses import dataclass, field, asdict
import json
import os
import re
import subprocess
import time
from typing import Dict, List, Optional


@dataclass
class Finding:
    severity: str       # "CRITICO", "ALTO", "MEDIO", "INFO"
    category: str       # "32bit_limit", "resource_leak", "exec_tmp", "stub_ui", "build_gate", "abi", "lint"
    path: str
    line: int
    message: str
    recommendation: str = ""


@dataclass
class GateRun:
    name: str
    cmd: List[str]
    ok: bool
    returncode: int
    seconds: float
    summary: str
    tail: str


@dataclass
class AuditReport:
    repo: str
    timestamp: str
    total_files_scanned: int = 0
    total_lines_scanned: int = 0
    findings: List[Finding] = field(default_factory=list)
    gates: List[GateRun] = field(default_factory=list)
    subsystems: Dict[str, str] = field(default_factory=dict)
    duration_seconds: float = 0.0

    @property
    def passed(self) -> bool:
        bad = any(f.severity in ("CRITICO", "ALTO") for f in self.findings)
        gates_ok = all(g.ok for g in self.gates)
        return (not bad) and gates_ok


SKIP_DIRS = {".git", ".giradev", "build", "__pycache__", "release-v2.6", "saida"}
CODE_EXTS = {".hpp", ".cpp", ".h", ".c", ".py", ".sh"}


def _iter_source_files(repo: str) -> List[str]:
    out = []
    for root, dirs, files in os.walk(repo):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for f in sorted(files):
            ext = os.path.splitext(f)[1].lower()
            if ext in CODE_EXTS:
                out.append(os.path.join(root, f))
    return out


def static_scan(repo: str) -> tuple:
    """Analise estatica autonoma em todo o repositorio."""
    findings: List[Finding] = []
    files = _iter_source_files(repo)
    total_lines = 0

    re_unclosed_open = re.compile(r"(?<!with\s)(?<!def\s)\bopen\([^)]+\)\.(read|write)\(")
    re_tmp_exec = re.compile(r"-o\s+/tmp/[A-Za-z0-9_.-]+")
    re_todo_stub = re.compile(r"\b(FIXME|NOT_IMPLEMENTED|STUB_DEAD)\b")
    re_fat32_cap = re.compile(r"0xFFFFFFFFULL?\s*\)\s*plan\.data_sectors\s*=")
    re_freestanding_libc = re.compile(
        r"#include\s*<(string\.h|cstring|stdio\.h|cstdio|stdlib\.h|cstdlib|math\.h|cmath|"
        r"time\.h|ctime|assert\.h|cassert|vector|string|iostream|fstream|memory|algorithm|thread|mutex)>"
    )
    freestanding_roots = ("include/", "kernel/", "arch/", "net/", "ui/", "boot/")

    for full in files:
        rel = os.path.relpath(full, repo).replace(os.sep, "/")
        try:
            with open(full, encoding="utf-8", errors="replace") as fh:
                lines = fh.readlines()
        except OSError:
            continue
        total_lines += len(lines)
        ext = os.path.splitext(full)[1].lower()

        for idx, ln in enumerate(lines, 1):
            if ext == ".py" and rel != "tools/giradev/autonomous.py" and re_unclosed_open.search(ln):
                findings.append(Finding(
                    severity="MEDIO",
                    category="resource_leak",
                    path=rel,
                    line=idx,
                    message="Uso de open(...).read()/write() sem gerenciador de contexto 'with' (gera ResourceWarning).",
                    recommendation="Substituir por bloco 'with open(...) as f:'.",
                ))
            if ext == ".sh" and re_tmp_exec.search(ln):
                findings.append(Finding(
                    severity="ALTO",
                    category="exec_tmp",
                    path=rel,
                    line=idx,
                    message="Binario compilado diretamente em /tmp (falha em sistemas com /tmp montado como noexec).",
                    recommendation="Compilar em build/host/ dentro do repositorio.",
                ))
            if ext in (".hpp", ".cpp", ".h", ".c") and re_todo_stub.search(ln):
                findings.append(Finding(
                    severity="INFO",
                    category="stub_ui",
                    path=rel,
                    line=idx,
                    message=f"Marcador de pendencia encontrado: {ln.strip()[:100]}",
                    recommendation="Revisar e substituir por implementacao definitiva.",
                ))
            if rel.startswith("kernel/installer") and re_fat32_cap.search(ln):
                findings.append(Finding(
                    severity="ALTO",
                    category="32bit_limit",
                    path=rel,
                    line=idx,
                    message="Truncamento de setores em 32 bits (0xFFFFFFFF) no planejamento de particao.",
                    recommendation="Usar enderecamento 64-bit LBA48 com GiraFS/exFAT64 ou streaming em chunks.",
                ))
            if (ext in (".hpp", ".cpp", ".h", ".c")
                    and rel.startswith(freestanding_roots)
                    and not rel.startswith("arch/host/")
                    and re_freestanding_libc.search(ln)):
                findings.append(Finding(
                    severity="CRITICO",
                    category="freestanding_libc",
                    path=rel,
                    line=idx,
                    message=f"Header libc/STL proibido em codigo freestanding: {ln.strip()[:100]}",
                    recommendation="Remover include de libc/STL e usar primitivas freestanding de include/types.hpp / kstd.",
                ))

    return len(files), total_lines, findings


def _run_cmd(name: str, cmd: List[str], cwd: str, timeout: int = 300) -> GateRun:
    t0 = time.time()
    stdout_txt = ""
    try:
        r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, timeout=timeout)
        stdout_txt = r.stdout or ""
        txt = stdout_txt + ("\n" + r.stderr if r.stderr else "")
        ok = r.returncode == 0
        rc = r.returncode
    except subprocess.TimeoutExpired:
        txt = "TEMPO ESGOTADO"
        ok = False
        rc = 124
    except FileNotFoundError as ex:
        txt = f"Comando ausente: {ex}"
        ok = False
        rc = 127
    secs = round(time.time() - t0, 2)
    out_lines = [l for l in stdout_txt.strip().splitlines() if l.strip()]
    last_lines = [l for l in txt.strip().splitlines() if l.strip()]
    chosen = out_lines if (ok and out_lines) else last_lines
    summary = chosen[-1][:140] if chosen else ("OK" if ok else "FALHOU")
    return GateRun(name=name, cmd=cmd, ok=ok, returncode=rc, seconds=secs, summary=summary, tail=txt[-2500:])


def _check_subsystems(repo: str) -> Dict[str, str]:
    checks = {
        "GiraDev Autonomo": ["tools/giradev/autonomous.py", "tools/giradev/engine.py"],
        "Energia & Carga Segura Dell 5558": ["arch/ec_charge.hpp", "arch/intel_pm.hpp", "tools/dell_adaptador_id/dell_id_avr.c"],
        "Instalador >4 GB (64-bit LBA48)": ["kernel/installer_stream64.hpp", "kernel/installer.hpp", "kernel/installer_dual.hpp"],
        "Persistencia Silenciosa (WAL Journal)": ["kernel/persist_journal.hpp"],
        "GPU Intel HD 5500 (Broadwell GT2)": ["arch/intel_hd5500.hpp"],
        "Wi-Fi Atheros QCA9565 (ath9k PCIe)": ["net/wifi_ath9k_pcie.hpp"],
        "Ethernet Realtek RTL8168/RTL810xE": ["net/rtl8168.hpp"],
        "Bluetooth AR3012 + L2CAP/RFCOMM/HID/PAN": ["net/bt_ar3012_stack.hpp"],
        "USB Universal (xHCI/EHCI/BOT/UASP/HID/MTP)": ["arch/usb_universal.hpp"],
        "USB Tethering (RNDIS/CDC-ECM/CDC-NCM)": ["net/usb_tethering.hpp"],
        "UI/UX High-End (Flyouts, Central, Spotlight, Snap)": ["ui/flyouts_v4.hpp", "ui/high_end_ux.hpp", "ui/shell_v4.hpp"],
        "Audio HDA Realtek ALC3234 (Inspiron 5558)": ["arch/inspiron5558_audio_hda.hpp"],
        "Touchpad Multi-Touch & Palm Rejection": ["arch/inspiron5558_touchpad_gestures.hpp"],
        "Brilho PWM Broadwell, Teclas Fn & Ventoinha": ["arch/inspiron5558_backlight_hotkeys.hpp"],
        "Leitor SD RTS5129 & Webcam UVC (Inspiron 5558)": ["arch/inspiron5558_sd_webcam.hpp"],
        "Wi-Fi QCA95xx PCIe (v4.1)": ["net/wifi_qca95xx_pcie.hpp"],
        "OOBE Primeiro Uso (v4.1)": ["ui/oobe_v41.hpp"],
        "Boot Splash Animado (v4.1)": ["ui/boot_splash_v41.hpp"],
        "Sons do Sistema PCM (v4.1)": ["ui/system_sounds_v41.hpp"],
        "Central de Notificacoes (v4.1)": ["ui/notifications_v41.hpp"],
        "Hardening & Regressao v4.1": ["tests/v41_hardening_test.cpp"],
    }
    # Coleta inclusoes reais em arquivos de producao para validar reachability (nao apenas isfile)
    prod_text = []
    for root_dir in ("boot", "kernel", "arch", "net", "ui"):
        base = os.path.join(repo, root_dir)
        if not os.path.isdir(base):
            continue
        for r, _d, fs in os.walk(base):
            for fn in fs:
                if fn.endswith((".hpp", ".cpp", ".h", ".c")):
                    try:
                        with open(os.path.join(r, fn), "r", encoding="utf-8", errors="ignore") as f:
                            prod_text.append(f.read())
                    except OSError:
                        pass
    prod_corpus = "\n".join(prod_text)
    res = {}
    for label, paths in checks.items():
        missing = [p for p in paths if not os.path.isfile(os.path.join(repo, p))]
        if missing:
            res[label] = f"AUSENTE ({', '.join(missing)})"
            continue
        non_empty = all(os.path.getsize(os.path.join(repo, p)) > 64 for p in paths)
        if not non_empty:
            res[label] = "INCOMPLETO (arquivo vazio)"
            continue
        hpp_paths = [p for p in paths if p.endswith(".hpp") and not p.startswith("tests/")]
        if hpp_paths:
            wired = any(os.path.basename(p) in prod_corpus for p in hpp_paths)
            res[label] = "IMPLEMENTADO" if wired else "PARCIAL (nao incluido em producao)"
        else:
            res[label] = "IMPLEMENTADO"
    return res


def run_autonomous_audit(repo: str, run_slow_telq: bool = False) -> AuditReport:
    """Executa auditoria estatica + verificacao de subsistemas + suites de testes."""
    t0 = time.time()
    repo = os.path.abspath(repo)
    # [GIRA-39] Nunca grava caminho absoluto do host/sandbox no relatorio versionavel
    rep = AuditReport(repo=".", timestamp=time.strftime("%Y-%m-%d %H:%M:%S"))
    rep.total_files_scanned, rep.total_lines_scanned, rep.findings = static_scan(repo)
    rep.subsystems = _check_subsystems(repo)

    gate_specs = [
        ("GiraDev Unit Tests", ["python3", "-m", "unittest", "tests.giradev_test"], 120),
        ("Freestanding Lint", ["make", "freestanding-lint"], 60),
        ("ABI Check (C99/C++20)", ["make", "abi-check"], 60),
        ("Design Lint", ["python3", "tools/design_lint.py"], 60),
        ("QEMU Verify Negative/Positive", ["python3", "tests/test_qemu_verify_negative.py"], 60),
    ]
    if os.path.isfile(os.path.join(repo, "Makefile")):
        gate_specs.append(("Suite Host ASan+UBSan (make test-v24)", ["make", "-j4", "test-v24"], 300))
    if os.path.isfile(os.path.join(repo, "tests/v4_master_test.cpp")):
        gate_specs.append(("Suite Major v4.0 (ASan+UBSan)", ["make", "test-v4"], 240))
    if os.path.isfile(os.path.join(repo, "tests/v4_extreme_stress_test.cpp")):
        gate_specs.append(("Suite Extreme Stress/Fuzz v4.0 (ASan+UBSan)", ["make", "test-v4-extreme"], 240))
    if run_slow_telq and os.path.isfile(os.path.join(repo, "tools/giradev/gate_host.sh")):
        gate_specs.append(("Suite Completa _telq (ASan+UBSan)", ["sh", "tools/giradev/gate_host.sh"], 600))

    for name, cmd, timeout in gate_specs:
        g = _run_cmd(name, cmd, repo, timeout=timeout)
        rep.gates.append(g)
        if not g.ok:
            rep.findings.append(Finding(
                severity="CRITICO",
                category="build_gate",
                path=name,
                line=0,
                message=f"Gate '{name}' falhou (rc={g.returncode}): {g.summary}",
                recommendation="Inspecionar log detalhado na secao de Gates abaixo e corrigir antes da promocao.",
            ))

    rep.duration_seconds = round(time.time() - t0, 2)
    return rep


def render_markdown_report(rep: AuditReport) -> str:
    status_txt = "APROVADO (0 erros criticos)" if rep.passed else "COM FALHAS"
    lines = [
        "# Relatorio de Auditoria Autonoma — GiraDev",
        "",
        f"- **Repositorio:** `{rep.repo}`",
        f"- **Data/Hora:** {rep.timestamp}",
        f"- **Veredito:** **{status_txt}**",
        f"- **Escopo varrido:** {rep.total_files_scanned} arquivos-fonte ({rep.total_lines_scanned:,} linhas)",
        f"- **Duracao total:** {rep.duration_seconds:.2f}s",
        "",
        "## 1. Status dos Subsistemas",
        "",
        "| Subsistema | Estado |",
        "| :--- | :--- |",
    ]
    for k, v in rep.subsystems.items():
        lines.append(f"| {k} | {v} |")

    lines += [
        "",
        "## 2. Gates de Compilacao e Testes (ASan + UBSan)",
        "",
        "| Gate | Resultado | Tempo | Resumo |",
        "| :--- | :--- | ---: | :--- |",
    ]
    for g in rep.gates:
        st = "PASS" if g.ok else f"FAIL (rc={g.returncode})"
        lines.append(f"| {g.name} | {st} | {g.seconds:.2f}s | `{g.summary.replace('|', '/')}` |")

    lines += [
        "",
        f"## 3. Achados da Auditoria Estatica e Dinamica ({len(rep.findings)} registros)",
        "",
    ]
    if not rep.findings:
        lines.append("Nenhum erro, vazamento de recurso ou regressao encontrado.")
    else:
        lines += [
            "| Severidade | Categoria | Local | Descricao |",
            "| :--- | :--- | :--- | :--- |",
        ]
        for f in rep.findings[:100]:
            loc = f"`{f.path}:{f.line}`" if f.line else f"`{f.path}`"
            lines.append(f"| {f.severity} | `{f.category}` | {loc} | {f.message.replace('|', '/')} |")

    failed_gates = [g for g in rep.gates if not g.ok]
    if failed_gates:
        lines += ["", "## 4. Logs de Falha", ""]
        for g in failed_gates:
            lines += [f"### {g.name}", "```", g.tail, "```", ""]

    return "\n".join(lines) + "\n"


def save_report(rep: AuditReport, out_md: str, out_json: Optional[str] = None) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(out_md)), exist_ok=True)
    with open(out_md, "w", encoding="utf-8") as fh:
        fh.write(render_markdown_report(rep))
    if out_json:
        os.makedirs(os.path.dirname(os.path.abspath(out_json)), exist_ok=True)
        with open(out_json, "w", encoding="utf-8") as fh:
            json.dump(asdict(rep), fh, indent=2, ensure_ascii=False)
