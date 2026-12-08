import math
class Animal:
    def __init__(self, nome, patas=4):
        self.nome = nome
        self.patas = patas
    def descreve(self):
        return f"{self.nome} tem {self.patas} patas"
class Ave(Animal):
    def __init__(self, nome):
        super().__init__(nome, 2)
    def voa(self):
        return self.nome + " voa"
def gerador(n):
    total = 0
    for i in range(n):
        if i % 2 == 0:
            continue
        total += i
    return total
def contador():
    c = {"x": 0}
    def inc(k):
        return k + 1
    return inc
a = Ave("pardal")
print(a.descreve(), "|", a.voa(), "|", Animal("gato").descreve())
print(gerador(10), contador()(41), math.sqrt(16), int("42") + 1, float("2.5") * 2)
pal = "a b c d".split()
print(pal, len(pal), pal[1:3], pal[-2:], "-".join(reversed(pal)))
nums = [5, 3, 8, 1, 9, 2]
print(sorted(nums), sorted(nums, reverse=True), max(nums), min(nums), sum(nums) / len(nums))
print([n for n in nums if n > 4], list(map(lambda x: x * 10, nums[:3])), list(filter(None, [0, 1, 2])))
d = {}
for i, ch in enumerate("banana"):
    d[ch] = d.get(ch, 0) + 1
print(d, sorted(d.items()), "b" in d, "z" not in d)
for a2, b2 in zip([1, 2, 3], "xyz"):
    print(a2, b2, end=";")
print()
x = 7
msg = "impar" if x % 2 else "par"
print(msg, 2 ** 10, 17 // 5, -17 // 5, 17 % -5, 10 / 4, abs(-3), round(2.5), round(3.5), round(3.14159, 3))
s = "  Ola Mundo  "
print(s.strip().lower(), s.count("o"), s.find("Mundo"), s.replace("o", "0"), "abc".upper().startswith("AB"))
print("{} + {} = {}".format(1, 2, 3), f"{3.14159:.2f}", str(True), None, [1, [2, 3]], (1, 2))
w = 0
while True:
    w += 1
    if w > 5:
        break
print("w", w, any([0, 0, 1]), all([1, 1, 0]), isinstance(a, Animal), type(3))

