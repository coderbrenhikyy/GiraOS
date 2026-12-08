// Executor minimo dos testes de foto do GiraOS Elite v2.1 (hospedeiro).
// Compilado a partir de work/impl-photo (ver run_tests.sh): inclui o kernel
// REAL da v1.13 (mesmo codigo do EFI) sobre a HAL virtual do host_sim e os
// novos headers (editor2, upscale, heal) mais o app Editor de Foto.
// Uso: ./build/photo_tests   (saida 0 = tudo passou)
#include "../kernel/kernel.hpp"
#include "../arch/host/hal_host.hpp"

extern "C" {
void* malloc(size_t);
void  free(void*);
int   printf(const char*, ...);
int   fflush(void*);
}

namespace {
int g_fail = 0, g_pass = 0;

// fflush: a falha aparece mesmo se um sanitizador abortar logo depois.
#define CHECK(cond, msg) do { if (cond) { ++g_pass; } else { ++g_fail; printf("  [FALHA] %s (linha %d)\n", msg, __LINE__); fflush(nullptr); } } while (0)

#include "../kernel/photo/editor2.hpp"
#include "../kernel/photo/upscale.hpp"
#include "../kernel/photo/heal.hpp"
#include "../ui/apps/app_photo_editor.hpp"
#include "photo_tests.hpp"

} // namespace

int main() {
    static void* arena = malloc(512ULL << 20);
    kheap().init(arena, 512ULL << 20);
    printf("== Testes de foto (editor2 + upscale + heal) ==\n");
    test_photo_editor();
    printf("== Foto: %d passaram, %d falharam ==\n", g_pass, g_fail);
    fflush(nullptr);
    return g_fail ? 1 : 0;
}
