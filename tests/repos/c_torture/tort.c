#include <stdio.h>
#include <string.h>

struct Ponto { int x; int y; };

static int quadrado(int v) { return v * v; }

static void ordena(int* v, int n) {
    int i, j;
    for (i = 0; i < n - 1; i++) {
        for (j = 0; j < n - 1 - i; j++) {
            if (v[j] > v[j + 1]) { int t = v[j]; v[j] = v[j + 1]; v[j + 1] = t; }
        }
    }
}

static unsigned colatz(unsigned n) {
    unsigned passos = 0;
    while (n != 1) {
        if (n % 2 == 0) n = n / 2; else n = 3 * n + 1;
        passos++;
    }
    return passos;
}

int main(void) {
    int v[8] = {42, 7, -3, 19, 0, 100, 8, 1};
    char nome[32];
    struct Ponto p;
    long acc = 0;
    unsigned u = 0xF0F0u;
    int i;
    ordena(v, 8);
    for (i = 0; i < 8; i++) printf("%d ", v[i]);
    printf("\n");
    p.x = 3; p.y = 4;
    printf("dist2 = %d\n", quadrado(p.x) + quadrado(p.y));
    strcpy(nome, "GiraOS");
    printf("nome = %s (%d letras)\n", nome, (int)strlen(nome));
    for (i = 1; i <= 20; i++) acc += (long)i * i * (i % 3 == 0 ? -1 : 1);
    printf("acc = %ld\n", acc);
    printf("bits = %x %x %x\n", u >> 4, u & 0xFF, u ^ 0xFFFFu);
    printf("colatz(27) = %u\n", colatz(27));
    printf("div = %d resto = %d\n", -17 / 5, -17 % 5);
    printf("char = %c%c\n", 'O', 'K');
    return 5;
}

