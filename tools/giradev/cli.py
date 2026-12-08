"""CLI:  python3 -m tools.giradev <comando>   (rodar a partir da raiz do repositorio)"""
import argparse, os, shutil, sys, time
from . import engine, backend, autonomous


def make_llm(a):
    return backend.LlamaServer(url=a.url, model=a.model)


def main(argv=None):
    p = argparse.ArgumentParser(prog="giradev")
    sp = p.add_subparsers(dest="cmd", required=True)
    for n in ("run", "watch"):
        s = sp.add_parser(n)
        s.add_argument("alvo")
        s.add_argument("--repo", default=".")
        s.add_argument("--url", default="http://127.0.0.1:8080/v1/chat/completions")
        s.add_argument("--model", default="local")
        s.add_argument("--sem-web", action="store_true")
    for n in ("approve", "rollback", "report"):
        s = sp.add_parser(n)
        s.add_argument("job")
        s.add_argument("--repo", default=".")
    for n in ("audit", "doctor"):
        s = sp.add_parser(n)
        s.add_argument("--repo", default=".")
        s.add_argument("--out", default="")
        s.add_argument("--json", default="")
        s.add_argument("--full-telq", action="store_true")
    s = sp.add_parser("verify")
    s.add_argument("--repo", default=".")
    s = sp.add_parser("stop")
    s.add_argument("--repo", default=".")

    a = p.parse_args(argv)
    repo = os.path.abspath(a.repo)
    work = os.path.join(repo, ".giradev")

    if a.cmd in ("audit", "doctor"):
        rep = autonomous.run_autonomous_audit(repo, run_slow_telq=a.full_telq)
        out_md = a.out or os.path.join(work, "relatorio_autonomo.md")
        out_json = a.json or os.path.join(work, "relatorio_autonomo.json")
        autonomous.save_report(rep, out_md, out_json)
        print(f"GiraDev Autonomo: {'APROVADO' if rep.passed else 'COM FALHAS'} | arquivos={rep.total_files_scanned} | achados={len(rep.findings)} | relatorio={out_md}")
        return 0 if rep.passed else 1

    if a.cmd in ("run", "watch"):
        cfg = engine.load_cfg(repo)
        res = None if a.sem_web else backend.Researcher(os.path.join(work, "cache"), cfg["allow_domains"])
        if a.cmd == "run":
            j = engine.run_job(a.alvo, repo, make_llm(a), res, cfg)
            print(j.id, j.status)
            return 0 if j.status in ("ok", "aguardando_aprovacao", "nada_a_fazer") else 1
        inbox = a.alvo
        for d in ("feito", "falhou"):
            os.makedirs(os.path.join(inbox, d), exist_ok=True)
        print("vigiando", inbox, "(crie .giradev/STOP para parar)")
        while not os.path.exists(os.path.join(work, "STOP")):
            for f in sorted(os.listdir(inbox)):
                fp = os.path.join(inbox, f)
                if f.endswith(".md") and os.path.isfile(fp) and time.time() - os.path.getmtime(fp) > 2:
                    j = engine.run_job(fp, repo, make_llm(a), res, cfg)
                    print(f, "->", j.status)
                    shutil.move(fp, os.path.join(inbox, "falhou" if j.status in ("falhou", "tempo_esgotado") else "feito", f))
            time.sleep(5)
        return 0
    if a.cmd == "approve":
        print("promovido" if engine.promote(repo, a.job, humano=True) else "CONFLITO: o repositorio mudou desde o staging")
        return 0
    if a.cmd == "rollback":
        print(engine.rollback(repo, a.job), "arquivo(s) restaurado(s)")
        return 0
    if a.cmd == "report":
        with open(os.path.join(work, "jobs", a.job, "relatorio.md"), encoding="utf-8") as fh:
            print(fh.read())
        return 0
    if a.cmd == "verify":
        ok = engine.Journal.verify(os.path.join(work, "diario.jsonl"))
        print("diario integro" if ok else "DIARIO ADULTERADO")
        return 0 if ok else 2
    if a.cmd == "stop":
        os.makedirs(work, exist_ok=True)
        with open(os.path.join(work, "STOP"), "w", encoding="utf-8"):
            pass
        print("STOP criado")
        return 0


if __name__ == "__main__":
    sys.exit(main())
