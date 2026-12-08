/* "Gerenciador de Inicializacao do Windows" simulado, so para testar o dual boot do GiraOS
   no QEMU. App UEFI minimo (sem bibliotecas): limpa a tela, escreve e fica parado. */
typedef unsigned long long u64; typedef unsigned short u16; typedef u64 st;
typedef struct Out { st (*Reset)(struct Out*, int); st (*OutputString)(struct Out*, const u16*); void* Test; void* Query; void* SetMode;
                     st (*SetAttribute)(struct Out*, u64); st (*ClearScreen)(struct Out*); st (*SetCursor)(struct Out*, u64, u64); } Out;
typedef struct { char hdr[24]; void* vendor; unsigned rev; void* inh; void* in; void* outh; Out* out; void* eh; void* err; void* rt; void** bs; } SysTab;
static void put(Out* o, const char* s) { u16 b[256]; int i = 0; while (*s && i < 255) b[i++] = (u16)(unsigned char)*s++; b[i] = 0; o->OutputString(o, b); }
st efi_main(void* img, SysTab* t) {
    (void)img; Out* o = t->out;
    st (*stall)(u64) = (st (*)(u64))t->bs[3 + 28];   /* BootServices->Stall: cabecalho 24 B = 3 ponteiros */
    o->SetAttribute(o, 0x1F); o->ClearScreen(o);
    o->SetCursor(o, 18, 8);  put(o, "Gerenciador de Inicializacao do Windows (SIMULADO)");
    o->SetCursor(o, 18, 10); put(o, "Este e o bootmgfw.efi falso do teste de dual boot do GiraOS.");
    o->SetCursor(o, 18, 11); put(o, "Se voce esta lendo isto, o GiraOS encadeou o Windows corretamente.");
    o->SetCursor(o, 18, 13); put(o, "WINDOWS_BOOT_OK");
    for (;;) stall(1000000);
}
