import util
from util import fatorial, Contador

def main():
    print("py_calc rodando no GiraForge")
    print("fatorial(10) =", fatorial(10))
    ps = util.primos_ate(50)
    print(f"primos ate 50: {len(ps)} -> ultimo {ps[-1]}")
    quadrados = [x * x for x in range(6)]
    print("quadrados:", quadrados)
    c = Contador("pontos")
    for v in [3, 4, 5]:
        c.soma(v)
    print(str(c))
    d = {"a": 1, "b": 2}
    d["c"] = d["a"] + d["b"]
    chaves = sorted(d.keys())
    print("chaves:", ", ".join(chaves), "total", sum(d.values()))
    texto = "GiraOS Elite"
    print(texto.upper(), texto.lower().split(" "), len(texto))
    area = util.PI_APROX * 2 * 2
    print("area aprox:", round(area, 2))

if __name__ == "__main__":
    main()

