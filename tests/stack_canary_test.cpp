#include "../include/types.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

__attribute__((noinline)) static char trigger_overflow(int len) {
    char buf[16];
    volatile char* p = buf;
    for (int i = 0; i < len; ++i) p[i] = static_cast<char>(0x41 + (i & 15));
    return p[0];
}

int main() {
    pid_t pid = fork();
    if (pid == 0) {
        volatile char r = trigger_overflow(48);
        (void)r;
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFSIGNALED(status)) {
        printf("PASS: T-24 stack canary disparou e abortou processo filho (signal=%d)\n", WTERMSIG(status));
        return 0;
    }
    printf("FAIL: estouro de pilha nao acionou canario (status=%d)\n", status);
    return 1;
}
