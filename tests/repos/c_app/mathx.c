#include "mathx.h"

int mdc(int a, int b) {
    while (b != 0) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int eh_primo(int n) {
    int d;
    if (n < 2) return 0;
    for (d = 2; d * d <= n; d++) {
        if (n % d == 0) return 0;
    }
    return 1;
}

long soma_primos(int limite) {
    long s = 0;
    int i;
    for (i = 2; i < limite; i++) {
        if (eh_primo(i)) s += i;
    }
    return s;
}

