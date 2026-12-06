// Ponte de E/S para installer_audit (so cabecalhos do sistema).
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>

// [SEGURANCA-v2.2 2026-12-06] S-12 (residual): o patch da v2.1 (remover
// MAP_NORESERVE) NAO resolveu o SIGBUS com disco cheio: ftruncate() cria um
// arquivo esparso sem alocar blocos e o mmap() tambem nao aloca; o SIGBUS
// acontece depois, na primeira escrita numa pagina sem bloco no disco. A
// correcao real tem duas camadas, ambas neste arquivo (e uma terceira em
// tests/installer_audit.cpp, que instala um handler de SIGBUS no processo):
//   1. PRE-CHECAGEM: antes de ftruncate/mmap, statvfs() no diretorio de
//      destino mede o espaco LIVRE (f_bavail) e recusa a criacao se ele for
//      menor que o tamanho pedido. O chamador (Img::open) ja sai com codigo
//      2 e mensagem clara nesse caso. A checagem so vale para fill >= 0
//      (imagens que serao totalmente escritas); imagens esparsas (fill < 0,
//      ex.: T11 com 1,2/3,0 TiB) nao passam por ela, pois nunca caberiam no
//      espaco livre e quase nada nelas e escrito de fato.
//   2. FILL PROTEGIDO: entre a pre-checagem e o fill o disco pode encher
//      (condicao de corrida). O fill roda sob um handler de SIGBUS com
//      sigsetjmp/siglongjmp: se uma pagina falhar, o mapeamento e desfeito
//      e audit_map() devolve nullptr (mesmo contrato de "nao foi possivel
//      criar a imagem") em vez de o processo morrer com SIGBUS.
// Nenhuma das camadas muda o contrato de audit_map(): nullptr = "nao foi
// possivel criar a imagem", e o harness trata isso sem SEGV (S-12, falha 1).
static unsigned long long audit_free_bytes(const char* path) {
    char dir[512];
    size_t n = strlen(path);
    const char* slash = nullptr;
    for (size_t i = 0; i < n; ++i) if (path[i] == '/') slash = path + i;
    size_t dn = slash ? static_cast<size_t>(slash - path) : 0;
    if (dn == 0 || dn >= sizeof(dir)) { dir[0] = '.'; dir[1] = 0; }
    else { memcpy(dir, path, dn); dir[dn] = 0; }
    struct statvfs st;
    if (statvfs(dir, &st) != 0) return 0;
    unsigned __int128 freeb = (unsigned __int128)st.f_bavail * st.f_bsize;
    if (freeb > (unsigned __int128)0xFFFFFFFFFFFFFFFFULL) return 0xFFFFFFFFFFFFFFFFULL;
    return (unsigned long long)freeb;
}

static sigjmp_buf g_fill_jmp;
static volatile sig_atomic_t g_fill_active = 0;
static void audit_sigbus_handler(int sig) {
    if (g_fill_active) siglongjmp(g_fill_jmp, 1);
    // Fora da janela do fill o handler nao esta instalado (ver abaixo);
    // se chegar aqui mesmo assim, restaura o comportamento padrao.
    signal(sig, SIG_DFL);
    raise(sig);
}

extern "C" void* audit_map(const char* path, unsigned long long sz, int fill, int* fd_out) {
    if (sz == 0) return nullptr;
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return nullptr;
    if (fill >= 0 && audit_free_bytes(path) < sz) {  // [S-12] camada 1: sem espaco livre, nem tenta
        close(fd);
        unlink(path);
        return nullptr;
    }
    if (ftruncate(fd, (off_t)sz) != 0) { close(fd); return nullptr; }
    void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return nullptr; }
    if (fill >= 0) {
        uint8_t* b = (uint8_t*)p;
        struct sigaction sa, old;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = audit_sigbus_handler;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;
        bool guarded = sigaction(SIGBUS, &sa, &old) == 0;
        if (guarded) {
            g_fill_active = 1;
            if (sigsetjmp(g_fill_jmp, 1) != 0) {  // [S-12] camada 2: SIGBUS no fill (disco encheu na corrida)
                g_fill_active = 0;
                sigaction(SIGBUS, &old, nullptr);
                munmap(p, sz);
                close(fd);
                unlink(path);
                return nullptr;
            }
        }
        uint32_t x = 0x12345678u ^ (uint32_t)fill;
        for (unsigned long long i = 0; i < sz; i += 4) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; memcpy(b + i, &x, 4); }
        if (guarded) {
            g_fill_active = 0;
            sigaction(SIGBUS, &old, nullptr);
        }
    }
    *fd_out = fd;
    return p;
}
extern "C" void audit_unmap(void* p, unsigned long long sz, int fd) { msync(p, sz, MS_SYNC); munmap(p, sz); close(fd); }
extern "C" void audit_unlink(const char* path) { unlink(path); }
extern "C" void* audit_map_existing(const char* path, unsigned long long sz, int* fd_out) {
    int fd = open(path, O_RDWR);
    if (fd < 0) return nullptr;
    void* p = mmap(nullptr, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) { close(fd); return nullptr; }
    *fd_out = fd; return p;
}
#include <stdlib.h>
extern "C" void* audit_read_file(const char* path, unsigned long long* sz) {
    int fd = open(path, O_RDONLY); if (fd < 0) return nullptr;
    off_t n = lseek(fd, 0, SEEK_END); lseek(fd, 0, SEEK_SET);
    void* p = malloc((size_t)n); if (read(fd, p, (size_t)n) != n) { close(fd); return nullptr; }
    close(fd); *sz = (unsigned long long)n; return p;
}
extern "C" unsigned long long audit_file_size(const char* path) {
    int fd = open(path, O_RDONLY); if (fd < 0) return 0;
    off_t n = lseek(fd, 0, SEEK_END); close(fd); return (unsigned long long)n;
}
