# Funcoes auxiliares do projeto py_calc
PI_APROX = 3.14159

def fatorial(n):
    r = 1
    for i in range(2, n + 1):
        r *= i
    return r

def primos_ate(limite):
    achados = []
    n = 2
    while n <= limite:
        primo = True
        d = 2
        while d * d <= n:
            if n % d == 0:
                primo = False
                break
            d += 1
        if primo:
            achados.append(n)
        n += 1
    return achados

class Contador:
    def __init__(self, nome):
        self.nome = nome
        self.total = 0

    def soma(self, v):
        self.total += v
        return self

    def __str__(self):
        return f"{self.nome}={self.total}"

