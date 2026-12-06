/* Convidado Win32 (PE32+) dos testes do GiraCompat: kernel32, msvcrt e user32.
 * Reconstruido na v1.2 (o original nao veio no pacote da v1.1). */
typedef void* HANDLE;
typedef unsigned int DWORD;
__declspec(dllimport) HANDLE GetStdHandle(DWORD);
__declspec(dllimport) int WriteFile(HANDLE, const void*, DWORD, DWORD*, void*);
__declspec(dllimport) void ExitProcess(unsigned);
__declspec(dllimport) int puts(const char*);
__declspec(dllimport) int printf(const char*, ...);
__declspec(dllimport) int MessageBoxA(void*, const char*, const char*, unsigned);

static DWORD slen(const char* s) { DWORD n = 0; while (s[n]) ++n; return n; }
static void put(const char* s) { DWORD w; WriteFile(GetStdHandle((DWORD)-11), s, slen(s), &w, 0); }
static int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

void start(void) {
    put("Ola do Windows x64 (PE32+)!\n");
    printf("fib(20)=%d\n", fib(20));
    puts("msvcrt puts funcionando");
    printf("hex=%x str=%s\n", 255, "ok");
    MessageBoxA(0, "Ola GiraOS", "Titulo", 0);
    ExitProcess(7);
}

