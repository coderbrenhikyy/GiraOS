#include <stdio.h>
#include "mathx.h"

int fib(int n) {
    if (n < 2) return n;
    return fib(n - 1) + fib(n - 2);
}

int main(void) {
    int i;
    printf("calc nativo no GiraOS Elite\n");
    for (i = 0; i < 10; i++) {
        printf("fib(%d) = %d\n", i, fib(i));
    }
    printf("mdc(84, 36) = %d\n", mdc(84, 36));
    printf("soma dos primos < %d = %ld\n", LIMITE, soma_primos(LIMITE));
    return 3;
}

