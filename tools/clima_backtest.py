#!/usr/bin/env python3
"""Backtest honesto do motor de clima do GiraOS (v2.6).

Compara, contra observacoes METAR reais (arquivo ASOS da Iowa State
Mesonet), as previsoes passadas de 7 modelos globais (Open-Meteo Previous
Runs API: o valor que cada modelo previa 1 e 2 dias antes) e varios metodos
de combinacao. TODOS os metodos sao causais: no instante t so usam erros
observados antes de t (janela movel), como o aparelho faria de verdade.

Metodos
  modelo X ........ saida crua de cada modelo
  media ........... media simples dos modelos
  inv-MSE ......... pesos w_i proporcionais a 1/MSE_i na janela movel
  vies+inv-MSE .... remove o vies medio de cada modelo por hora do dia, depois inv-MSE
  fusao GiraOS .... vies por hora + pesos por MSE com decaimento exponencial
                    (meia-vida H) e encolhimento para pesos iguais (James-Stein):
                    w = (1-a) * w_mse + a * 1/M
  nowcast ......... previsao para t+h ancorada na ultima observacao:
                    f'(t+h) = f(t+h) + (obs(t) - f(t)) * exp(-h/tau)

Saida: tabela em Markdown e JSON com MAE, RMSE e % de horas com erro <= 2 C.

Uso: python3 tools/clima_backtest.py [--dias 90] [--saida docs/clima-backtest]
"""
import argparse, csv, io, json, math, os, sys, time, urllib.request, datetime as dt

MODELOS = ["ecmwf_ifs025", "gfs_seamless", "icon_seamless", "gem_seamless",
           "jma_seamless", "meteofrance_seamless", "ukmo_seamless"]
ESTACOES = [  # ICAO, cidade, lat, lon
    ("SBRJ", "Rio de Janeiro", -22.910, -43.163),
    ("SBGR", "Sao Paulo/Guarulhos", -23.432, -46.469),
    ("SBBR", "Brasilia", -15.869, -47.921),
    ("SBPA", "Porto Alegre", -29.994, -51.171),
    ("SBRF", "Recife", -8.126, -34.923),
    ("SBEG", "Manaus", -3.039, -60.050),
]
VARS = [("temperature_2m", "tmpc", 1.0, 2.0, "C"),
        ("dew_point_2m", "dwpc", 1.0, 2.0, "C"),
        ("wind_speed_10m", "sknt", 1.852, 5.0, "km/h")]   # nos -> km/h; tolerancia 5 km/h


def get(url, tries=4):
    for k in range(tries):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "GiraOS-clima-backtest/2.6"})
            with urllib.request.urlopen(req, timeout=90) as r:
                return r.read().decode()
        except Exception as e:  # rede instavel: tenta de novo com espera crescente
            if k == tries - 1:
                raise
            time.sleep(2 + 3 * k)


def obs_metar(icao, d0, d1):
    url = ("https://mesonet.agron.iastate.edu/cgi-bin/request/asos.py?station=%s&data=tmpc&data=dwpc&data=sknt"
           "&year1=%d&month1=%d&day1=%d&year2=%d&month2=%d&day2=%d&tz=Etc/UTC&format=onlycomma&latlon=no"
           "&missing=M&trace=T&report_type=3&report_type=4") % (icao, d0.year, d0.month, d0.day, d1.year, d1.month, d1.day)
    rows = csv.DictReader(io.StringIO(get(url)))
    out = {}
    for r in rows:
        t = dt.datetime.strptime(r["valid"], "%Y-%m-%d %H:%M")
        if t.minute > 10 and t.minute < 50:   # so relatorios na hora cheia (+-10 min)
            continue
        h = (t + dt.timedelta(minutes=30)).replace(minute=0)
        rec = out.setdefault(h, {})
        for _, col, fator, _, _ in VARS:
            v = r.get(col, "M")
            if v not in ("M", "", None):
                rec.setdefault(col, float(v) * fator)
    return out


def previsoes(lat, lon, d0, d1):
    hourly = []
    for v, *_ in VARS:
        hourly += [v + "_previous_day1", v + "_previous_day2"]
    url = ("https://previous-runs-api.open-meteo.com/v1/forecast?latitude=%.3f&longitude=%.3f&hourly=%s&models=%s"
           "&start_date=%s&end_date=%s&timezone=UTC&cell_selection=nearest") % (
        lat, lon, ",".join(hourly), ",".join(MODELOS), d0.isoformat(), d1.isoformat())
    j = json.loads(get(url))
    H = j["hourly"]
    tempos = [dt.datetime.strptime(s, "%Y-%m-%dT%H:%M") for s in H["time"]]
    f = {}  # (var, lead, modelo) -> {hora: valor}
    for v, *_ in VARS:
        for lead in (1, 2):
            for m in MODELOS:
                serie = H.get("%s_previous_day%d_%s" % (v, lead, m))
                if serie is None:
                    continue
                f[(v, lead, m)] = {t: x for t, x in zip(tempos, serie) if x is not None}
    return f


def metricas(erros, tol):
    if not erros:
        return None
    n = len(erros)
    mae = sum(abs(e) for e in erros) / n
    rmse = math.sqrt(sum(e * e for e in erros) / n)
    dentro = 100.0 * sum(1 for e in erros if abs(e) <= tol) / n
    return {"n": n, "mae": round(mae, 3), "rmse": round(rmse, 3), "acerto": round(dentro, 1)}


def avaliar(obs, f, var, col, tol, janela=21, meia_vida=7.0, alfa=0.25):
    """Avalia todos os metodos para uma estacao/variavel/lead. Causal."""
    res = {}
    for lead in (1, 2):
        mods = [m for m in MODELOS if (var, lead, m) in f]
        horas = sorted(t for t in obs if col in obs[t] and all(t in f[(var, lead, m)] for m in mods))
        if len(horas) < 24 * (janela + 5):
            continue
        hist = {m: [] for m in mods}          # (t, erro) para cada modelo
        err = {k: [] for k in ["media", "inv-MSE", "vies+inv-MSE", "fusao GiraOS"] + mods}
        inicio = horas[0] + dt.timedelta(days=janela)
        for t in horas:
            y = obs[t][col]
            x = {m: f[(var, lead, m)][t] for m in mods}
            if t >= inicio:
                lim = t - dt.timedelta(days=janela)
                # erros passados (ja verificados: so ate t - lead dias, pois a previsao foi feita antes)
                corte = t - dt.timedelta(days=lead)
                mse, mse_w, vies = {}, {}, {}
                for m in mods:
                    e_m = [(tt, e) for tt, e in hist[m] if lim <= tt <= corte]
                    if not e_m:
                        mse[m] = mse_w[m] = 1.0; vies[m] = 0.0; continue
                    mse[m] = sum(e * e for _, e in e_m) / len(e_m)
                    mesma = [e for tt, e in e_m if tt.hour == t.hour]
                    vies[m] = sum(mesma) / len(mesma) if mesma else 0.0
                    # MSE apos remover vies por hora, com decaimento exponencial
                    num = den = 0.0
                    vh = {}
                    for tt, e in e_m:
                        vh.setdefault(tt.hour, []).append(e)
                    vh = {h: sum(v) / len(v) for h, v in vh.items()}
                    for tt, e in e_m:
                        w = 0.5 ** ((corte - tt).total_seconds() / 86400.0 / meia_vida)
                        r = e - vh.get(tt.hour, 0.0)
                        num += w * r * r; den += w
                    mse_w[m] = max(num / den, 1e-3)
                media = sum(x.values()) / len(mods)
                wi = {m: 1.0 / max(mse[m], 1e-3) for m in mods}; s = sum(wi.values())
                inv = sum(wi[m] * x[m] for m in mods) / s
                xc = {m: x[m] - vies[m] for m in mods}
                vinv = sum(wi[m] * xc[m] for m in mods) / s   # pesos crus (antes da correcao)
                wj = {m: 1.0 / mse_w[m] for m in mods}; s2 = sum(wj.values())
                wj = {m: (1 - alfa) * wj[m] / s2 + alfa / len(mods) for m in mods}
                fus = sum(wj[m] * xc[m] for m in mods)
                err["media"].append(media - y); err["inv-MSE"].append(inv - y)
                err["vies+inv-MSE"].append(vinv - y); err["fusao GiraOS"].append(fus - y)
                for m in mods:
                    err[m].append(x[m] - y)
            for m in mods:
                hist[m].append((t, x[m] - y))
        res[lead] = {k: metricas(v, tol) for k, v in err.items()}
    return res


def nowcast(obs, f, var, col, tol, taus=(1, 2, 3, 4, 6, 9, 12)):
    """Ancoragem na observacao: usa a previsao 'day1' do melhor modelo medio como fundo."""
    mods = [m for m in MODELOS if (var, 1, m) in f]
    out = {}
    horas = sorted(t for t in obs if col in obs[t])
    for h in (1, 2, 3, 6):
        best = None
        for tau in taus:
            e_anc, e_mod, e_pers = [], [], []
            for t in horas:
                alvo = t + dt.timedelta(hours=h)
                if alvo not in obs or col not in obs[alvo]:
                    continue
                if not all(t in f[(var, 1, m)] and alvo in f[(var, 1, m)] for m in mods):
                    continue
                ft = sum(f[(var, 1, m)][t] for m in mods) / len(mods)
                fa = sum(f[(var, 1, m)][alvo] for m in mods) / len(mods)
                y = obs[alvo][col]
                e_anc.append(fa + (obs[t][col] - ft) * math.exp(-h / tau) - y)
                e_mod.append(fa - y)
                e_pers.append(obs[t][col] - y)
            m = metricas(e_anc, tol)
            if m and (best is None or m["mae"] < best[1]["mae"]):
                best = (tau, m, metricas(e_mod, tol), metricas(e_pers, tol))
        if best:
            out[h] = {"tau_h": best[0], "ancorado": best[1], "so_modelo": best[2], "persistencia": best[3]}
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dias", type=int, default=90)
    ap.add_argument("--saida", default="docs/clima-backtest")
    a = ap.parse_args()
    d1 = dt.date.today() - dt.timedelta(days=1)
    d0 = d1 - dt.timedelta(days=a.dias)
    total = {"periodo": [d0.isoformat(), d1.isoformat()], "estacoes": {}}
    for icao, nome, lat, lon in ESTACOES:
        print("..", icao, nome, file=sys.stderr, flush=True)
        try:
            o = obs_metar(icao, d0, d1 + dt.timedelta(days=1))
            f = previsoes(lat, lon, d0, d1)
        except Exception as e:
            print("   falhou:", e, file=sys.stderr); continue
        est = {"nome": nome, "obs_horas": len(o), "vars": {}}
        for var, col, _, tol, un in VARS:
            est["vars"][var] = {"unidade": un, "tolerancia": tol,
                                "leads": avaliar(o, f, var, col, tol),
                                "nowcast": nowcast(o, f, var, col, tol) if var == "temperature_2m" else {}}
        total["estacoes"][icao] = est
    os.makedirs(os.path.dirname(a.saida) or ".", exist_ok=True)
    with open(a.saida + ".json", "w") as fp:
        json.dump(total, fp, indent=1, default=str)
    # ---- resumo em Markdown (media das estacoes, ponderada por n)
    L = ["# Backtest do motor de clima — GiraOS 2.6", "",
         "Periodo: %s a %s. Observacoes METAR (IEM ASOS); previsoes passadas Open-Meteo Previous Runs." % tuple(total["periodo"]), ""]
    for var, col, _, tol, un in VARS:
        for lead in (1, 2):
            agg = {}
            for icao, est in total["estacoes"].items():
                r = est["vars"][var]["leads"].get(lead) or est["vars"][var]["leads"].get(str(lead))
                if not r:
                    continue
                for k, m in r.items():
                    if not m:
                        continue
                    g = agg.setdefault(k, [0, 0.0, 0.0, 0.0])
                    g[0] += m["n"]; g[1] += m["mae"] * m["n"]; g[2] += m["rmse"] ** 2 * m["n"]; g[3] += m["acerto"] * m["n"]
            if not agg:
                continue
            L += ["## %s — antecedencia %d dia(s) (tolerancia +-%g %s)" % (var, lead, tol, un), "",
                  "| Metodo | MAE | RMSE | %% horas dentro de +-%g |" % tol, "|---|---|---|---|"]
            for k, g in sorted(agg.items(), key=lambda kv: kv[1][1] / kv[1][0]):
                L.append("| %s | %.2f | %.2f | %.1f%% |" % (k, g[1] / g[0], math.sqrt(g[2] / g[0]), g[3] / g[0]))
            L.append("")
    L += ["## Nowcast de temperatura (ancoragem na ultima observacao)", "",
          "| Estacao | +h | tau otimo | MAE ancorado | MAE so modelo | MAE persistencia | % dentro +-2 C (ancorado) |", "|---|---|---|---|---|---|---|"]
    for icao, est in total["estacoes"].items():
        for h, r in est["vars"]["temperature_2m"]["nowcast"].items():
            L.append("| %s | %s | %s h | %.2f | %.2f | %.2f | %.1f%% |" % (icao, h, r["tau_h"], r["ancorado"]["mae"], r["so_modelo"]["mae"], r["persistencia"]["mae"], r["ancorado"]["acerto"]))
    with open(a.saida + ".md", "w") as fp:
        fp.write("\n".join(L) + "\n")
    print("\n".join(L))


if __name__ == "__main__":
    main()
