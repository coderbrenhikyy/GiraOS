#!/usr/bin/env python3
"""GiraOS Elite v2.1 — regenera os 5 binarios nativos de teste SEM clang/lld.

Complementa `make_fixtures_sem_clang.py` (que pula os 11 comandos
clang/lld e deixa `build/fixtures/disk/binarios/` vazio): este script
constroi os 5 binarios que o `make_fixtures.py` original compilava com
clang/lld, usando apenas ferramentas disponiveis neste ambiente:

  linux_x86_64.elf   gcc   (guests/guest.c, -DGUEST_LINUX_X86)
  macos_x86_64.macho gcc + empacotador Mach-O em Python (guest.c, -DGUEST_DARWIN_X86)
  linux_arm64.elf    keystone-engine (convidado A64 em assembly, embutido)
                      + empacotador ELF em Python
  macos_arm64.macho  keystone-engine + empacotador Mach-O em Python
  windows_x64.exe    gas (`as`) + objcopy + empacotador PE32+ em Python
                      (convidado Windows em assembly, embutido)

Dependencias: gcc, as (binutils), objcopy, python3 e keystone-engine
(`pip install --break-system-packages --user keystone-engine`; se o
`import keystone` falhar, o script procura o pacote em
`~/.local/lib/python*/site-packages` antes de desistir com mensagem clara).

Uso:
    python3 tests/make_binarios_sem_clang.py [build/fixtures]

O argumento e o mesmo diretorio de saida do `make_fixtures.py` /
`make_fixtures_sem_clang.py`; os binarios vao para
`<OUT>/disk/binarios/`. Depois de rodar, regenere `disk.lst` com o
proprio `make_fixtures.py` (ou confira que os nomes/tamanhos nao
mudaram) e rode os grupos compat/archive/fuzz/shell_apps/forge.

Reprodutibilidade (verificado em 2026-12-06, gcc 13.3.0, keystone 0.9.2):
os 5 arquivos regenerados sao byte-identicos aos construidos na sessao
de integracao (mesmos sha256), porque gcc/as sao deterministicos com as
mesmas entradas e os empacotadores Python nao embutem timestamps.
"""

import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = sys.argv[1] if len(sys.argv) > 1 else "build/fixtures"
BINS = os.path.join(OUT, "disk", "binarios")
GUEST_C = os.path.join(HERE, "guests", "guest.c")

BASE = 0x400000
BSS_ADDR = 0x403000
PAGE = 0x1000


def die(msg):
    print("ERRO: %s" % msg, file=sys.stderr)
    sys.exit(1)


def run(cmd, **kw):
    print("+ " + " ".join(map(str, cmd)))
    try:
        subprocess.run(cmd, check=True, **kw)
    except FileNotFoundError as e:
        die("ferramenta nao encontrada: %s (%s)" % (cmd[0], e))
    except subprocess.CalledProcessError as e:
        die("comando falhou (exit %d): %s" % (e.returncode, " ".join(map(str, cmd))))


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def align_up(v, a):
    return (v + a - 1) // a * a


# ------------------------------------------------------------------ ELF (leitura)
def parse_elf(data):
    """Devolve (e_entry, [(p_type, p_flags, p_offset, p_vaddr, p_filesz, p_memsz)])."""
    if data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        die("ELF invalido (nao e ELF64 little-endian)")
    (e_type, e_machine, e_version, e_entry, e_phoff, _shoff, _flags,
     _ehsize, e_phentsize, e_phnum, _shentsize, _shnum,
     _shstrndx) = struct.unpack("<HHIQQQIHHHHHH", data[16:64])
    phdrs = []
    for i in range(e_phnum):
        o = e_phoff + i * e_phentsize
        p_type, p_flags, p_offset, p_vaddr, _paddr, p_filesz, p_memsz, _al = \
            struct.unpack("<IIQQQQQQ", data[o:o + 56])
        phdrs.append((p_type, p_flags, p_offset, p_vaddr, p_filesz, p_memsz))
    return e_entry, phdrs


PT_LOAD = 1


# ------------------------------------------------------------------ Mach-O
def macho_wrap(elf_data, cputype, cpusubtype=3, text_data=None):
    """Envolve um ELF (guest Darwin x86_64 ou guest A64) num Mach-O 64-bit.

    Layout reproduzido do empacotador original da sessao de integracao:
    __TEXT em 0x400000 contem os bytes do ELF ate o fim do ultimo segmento
    PT_LOAD com conteudo (o resto — .comment, section headers — e zerado),
    com zero-padding ate o multiplo de pagina; __DATA em 0x403000 sao os
    128 bytes do BSS (tabela[16] do convidado); LC_MAIN aponta para a
    entrada do ELF. nsects = 0 nos dois segmentos.

    Assimetria real entre os dois Mach-O (verificada por hash):
    o x86_64 usa cpusubtype 3 e __TEXT = bytes do ELF gcc (com o header
    ELF no inicio); o arm64 usa cpusubtype 0 e __TEXT = bytes do BLOB
    keystone (zeros no inicio, sem header ELF). Por isso o arm64 recebe
    `text_data` = blob; sem ele o hash nao reproduz o original.
    """
    entry, phdrs = parse_elf(elf_data)
    loads = [p for p in phdrs if p[0] == PT_LOAD]
    file_backed = [p for p in loads if p[4] > 0]
    if not file_backed:
        die("Mach-O: ELF sem segmento PT_LOAD com conteudo")
    text_end_file = max(p[2] + p[4] for p in file_backed)
    text_end_vaddr = max(p[3] + p[5] for p in file_backed)
    text_vmsize = align_up(text_end_vaddr - BASE, PAGE)
    bss = [p for p in loads if p[4] == 0 and p[5] > 0]
    if not bss:
        die("Mach-O: ELF sem segmento BSS (PT_LOAD filesz=0)")
    bss_vaddr, bss_memsz = bss[0][3], bss[0][5]
    if bss_vaddr != BSS_ADDR:
        die("Mach-O: BSS em 0x%x, esperado 0x%x" % (bss_vaddr, BSS_ADDR))

    header_size = 32 + 72 + 72 + 24  # header + 2x LC_SEGMENT_64 + LC_MAIN
    assert header_size == 200, header_size
    text_fileoff = header_size
    data_fileoff = text_fileoff + text_vmsize

    out = bytearray()
    out += struct.pack("<8I", 0xFEEDFACF, cputype, cpusubtype, 2, 3, 168, 0, 0)
    out += struct.pack("<2I", 0x19, 72)
    out += b"__TEXT" + b"\x00" * 10
    out += struct.pack("<QQQQIIII", BASE, text_vmsize, text_fileoff,
                       text_vmsize, 7, 5, 0, 0)
    out += struct.pack("<2I", 0x19, 72)
    out += b"__DATA" + b"\x00" * 10
    out += struct.pack("<QQQQIIII", bss_vaddr, PAGE, data_fileoff,
                       bss_memsz, 7, 3, 0, 0)
    out += struct.pack("<2I", 0x80000028, 24)
    out += struct.pack("<QQ", entry - BASE, 0)
    assert len(out) == text_fileoff, len(out)
    text = (elf_data if text_data is None else text_data)[:text_end_file]
    text += b"\x00" * (text_vmsize - len(text))
    out += text
    out += b"\x00" * bss_memsz
    return bytes(out)


# ------------------------------------------------------------------ convidado x86_64 (gcc)
GCC_FLAGS = ["-O1", "-nostdlib", "-ffreestanding", "-fno-builtin",
             "-fno-stack-protector", "-fno-pic", "-mno-sse", "-static",
             "-Wl,-e,_start"]


def build_x86_64(tmp):
    """linux_x86_64.elf (gcc direto) e macos_x86_64.macho (gcc + Mach-O)."""
    linux_elf = os.path.join(BINS, "linux_x86_64.elf")
    run(["gcc"] + GCC_FLAGS + ["-DGUEST_LINUX_X86",
                               '-DTARGET_NAME="Linux x86_64"',
                               GUEST_C, "-o", linux_elf])
    darwin_elf = os.path.join(tmp, "guest_darwin_x86.elf")
    run(["gcc"] + GCC_FLAGS + ["-DGUEST_DARWIN_X86",
                               '-DTARGET_NAME="macOS x86_64"',
                               GUEST_C, "-o", darwin_elf])
    with open(darwin_elf, "rb") as f:
        macho = macho_wrap(f.read(), 0x01000007)  # CPU_TYPE_X86_64
    with open(os.path.join(BINS, "macos_x86_64.macho"), "wb") as f:
        f.write(macho)


# ------------------------------------------------------------------ convidado ARM64 (keystone)
A64_ASM = '\n    .space 0x120\nmsg_hello:\n    .ascii "Ola do {OS} ARM64!\\n"\n    .byte 0\nmsg_fib:\n    .ascii "fib(20)="\n    .byte 0\nmsg_nl:\n    .ascii "\\n"\n    .byte 0\nmsg_primos:\n    .ascii "primos<1000="\n    .byte 0\nmsg_tabela:\n    .ascii "tabela="\n    .byte 0\n    .space 0xEAB\n_start:\n    sub sp, sp, #256\n    adr x0, msg_hello\n    bl put\n    adr x0, msg_fib\n    bl put\n    mov x0, #20\n    bl fib\n    bl putnum\n    adr x0, msg_nl\n    bl put\n    mov x19, #0\n    mov x20, #0\nprimo_sum_loop:\n    cmp x20, #1000\n    b.hs primo_sum_done\n    mov x0, x20\n    bl primo\n    cbz x0, primo_next\n    add x19, x19, x20\nprimo_next:\n    add x20, x20, #1\n    b primo_sum_loop\nprimo_sum_done:\n    adr x0, msg_primos\n    bl put\n    mov x0, x19\n    bl putnum\n    adr x0, msg_nl\n    bl put\n    add x21, sp, #0\n    mov x22, #1\ntab_fill:\n    cmp x22, #16\n    b.hs tab_fill_done\n    mov x0, #2148\n    mul x0, x22, x0\n    str x0, [x21, x22, lsl #3]\n    add x22, x22, #1\n    b tab_fill\ntab_fill_done:\n    mov x23, #0\n    mov x22, #1\ntab_sum:\n    cmp x22, #16\n    b.hs tab_sum_done\n    ldr x0, [x21, x22, lsl #3]\n    mov x1, #3\n    udiv x0, x0, x1\n    add x23, x23, x0\n    add x22, x22, #1\n    b tab_sum\ntab_sum_done:\n    adr x0, msg_tabela\n    bl put\n    mov x0, x23\n    bl putnum\n    adr x0, msg_nl\n    bl put\n    mov x0, #42\n    {EXIT}\n    b .\nput:\n    mov x1, x0\n    mov x2, #0\nput_len:\n    ldrb w3, [x1, x2]\n    cbz w3, put_len_done\n    add x2, x2, #1\n    b put_len\nput_len_done:\n    mov x0, #1\n    {WRITE}\n    ret\nputnum:\n    add x1, sp, #128\n    add x2, x1, #31\n    mov x3, x0\n    mov w4, #0\n    strb w4, [x2]\nputnum_loop:\n    mov x5, #10\n    udiv x6, x3, x5\n    msub x7, x6, x5, x3\n    add x7, x7, #\'0\'\n    sub x2, x2, #1\n    strb w7, [x2]\n    mov x3, x6\n    cbnz x3, putnum_loop\n    mov x0, x2\n    b put\nfib:\n    cmp x0, #2\n    b.lo fib_small\n    mov x1, #0\n    mov x2, #1\n    mov x3, #2\nfib_loop:\n    cmp x3, x0\n    b.gt fib_done\n    add x4, x1, x2\n    mov x1, x2\n    mov x2, x4\n    add x3, x3, #1\n    b fib_loop\nfib_done:\n    mov x0, x2\n    ret\nfib_small:\n    ret\nprimo:\n    cmp x0, #2\n    b.lo primo_no\n    mov x1, #2\nprimo_loop:\n    mul x2, x1, x1\n    cmp x2, x0\n    b.gt primo_yes\n    udiv x2, x0, x1\n    msub x3, x2, x1, x0\n    cbz x3, primo_no\n    add x1, x1, #1\n    b primo_loop\nprimo_yes:\n    mov x0, #1\n    ret\nprimo_no:\n    mov x0, #0\n    ret\n'

RODATA_OFF = 0x120   # o .space inicial do template poe as strings em 0x120
CODE_OFF = 0x1000    # o codigo comeca em 0x1000 (verificado por assert no build)


def import_keystone():
    try:
        import keystone
        return keystone
    except ImportError:
        pass
    # pip --user instala em ~/.local/lib/pythonX.Y/site-packages, que nem
    # sempre esta no sys.path deste python; procurar la antes de desistir.
    home = os.path.expanduser("~")
    import glob
    for cand in sorted(glob.glob(os.path.join(
            home, ".local", "lib", "python*", "site-packages"))):
        if os.path.isdir(os.path.join(cand, "keystone")):
            sys.path.insert(0, cand)
            try:
                import keystone
                return keystone
            except ImportError:
                pass
    die("keystone-engine nao encontrado. Instale com:\n"
        "  pip install --break-system-packages --user keystone-engine\n"
        "e rode de novo (o script procura o pacote em "
        "~/.local/lib/python*/site-packages).")


def a64_assemble(keystone, darwin):
    """Monta o convidado A64; devolve (code, rodata, blob) como no build_a64.py.

    O blob e zeros exceto rodata em 0x120 e code em 0x1000 (o template so
    tem .space/.ascii/codigo); o Mach-O arm64 envolve o BLOB, nao o ELF.
    """
    osname = "macOS" if darwin else "Linux"
    if darwin:
        write = "movz x16, #4\n    movk x16, #0x200, lsl #16\n    svc #0x80"
        ex = "movz x16, #1\n    movk x16, #0x200, lsl #16\n    svc #0x80"
    else:
        write = "mov x8, #64\n    svc #0"
        ex = "mov x8, #93\n    svc #0"
    src = A64_ASM.replace("{OS}", osname).replace("{WRITE}", write) \
        .replace("{EXIT}", ex)
    ks = keystone.Ks(keystone.KS_ARCH_ARM64, keystone.KS_MODE_LITTLE_ENDIAN)
    enc, _n = ks.asm(src, addr=BASE)
    blob = bytes(enc)
    assert len(blob) > CODE_OFF, len(blob)
    assert blob[RODATA_OFF:RODATA_OFF + 21] == \
        ("Ola do %s ARM64!\n\x00" % osname).encode(), "rodata fora do lugar"
    code = blob[CODE_OFF:]
    rodata = blob[RODATA_OFF:0x155]
    return code, rodata, blob


def a64_elf(code, rodata):
    """Empacota code/rodata num ELF64 AArch64 minimo (3 PT_LOAD, sem secoes).

    Layout: header (64) + 3 phdrs (168) = 0xE8, zeros ate 0x120, rodata,
    zeros ate 0x1000, code. LOAD0 cobre [0, 0x120+len(rodata)) em 0x400000
    (R X); LOAD1 cobre o code em 0x401000 (R X); LOAD2 e o BSS (128 bytes)
    em 0x403000 (RW, filesz 0). Entrada 0x401000.
    """
    file_len = CODE_OFF + len(code)
    ehsize, phentsize, phnum = 64, 56, 3
    e = bytearray()
    e += b"\x7fELF" + bytes([2, 1, 1, 0]) + b"\x00" * 8
    e += struct.pack("<HHIQQQIHHHHHH", 2, 183, 1, BASE + CODE_OFF,
                     ehsize, 0, 0, ehsize, phentsize, phnum, 0, 0, 0)
    load0_filesz = RODATA_OFF + len(rodata)
    e += struct.pack("<IIQQQQQQ", PT_LOAD, 5, 0, BASE, BASE,
                     load0_filesz, load0_filesz, PAGE)
    e += struct.pack("<IIQQQQQQ", PT_LOAD, 5, CODE_OFF, BASE + CODE_OFF,
                     BASE + CODE_OFF, len(code), len(code), PAGE)
    e += struct.pack("<IIQQQQQQ", PT_LOAD, 6, file_len, BSS_ADDR, BSS_ADDR,
                     0, 0x80, PAGE)
    assert len(e) == ehsize + phnum * phentsize, len(e)
    e += b"\x00" * (RODATA_OFF - len(e))
    e += rodata
    e += b"\x00" * (CODE_OFF - len(e))
    e += code
    assert len(e) == file_len, len(e)
    return bytes(e)


def build_a64(tmp):
    """linux_arm64.elf e macos_arm64.macho (keystone + empacotadores)."""
    keystone = import_keystone()
    code_l, rodata_l, _blob_l = a64_assemble(keystone, False)
    code_d, rodata_d, blob_d = a64_assemble(keystone, True)
    elf_linux = a64_elf(code_l, rodata_l)
    with open(os.path.join(BINS, "linux_arm64.elf"), "wb") as f:
        f.write(elf_linux)
    elf_darwin = a64_elf(code_d, rodata_d)
    # arm64: cpusubtype 0 e __TEXT = blob keystone (ver macho_wrap).
    macho = macho_wrap(elf_darwin, 0x0100000C, 0, blob_d)
    with open(os.path.join(BINS, "macos_arm64.macho"), "wb") as f:
        f.write(macho)


# ------------------------------------------------------------------ convidado Windows (gas + PE32+)
GUEST_WIN_S = '    .intel_syntax noprefix\n    .text\n    .globl start\n    .globl blob_start\nblob_start:\nstart:\n    sub rsp, 56\n    mov qword ptr [rsp+32], 0\n    mov dword ptr [rsp+40], 0\n    mov rcx, -11\n    call qword ptr [rip + imp_GetStdHandle]\n    mov qword ptr [rsp+48], rax\n    mov rcx, qword ptr [rsp+48]\n    lea rdx, [rip + msg_win]\n    mov r8, msg_win_end - msg_win\n    lea r9, [rsp+40]\n    call qword ptr [rip + imp_WriteFile]\n    mov edi, 20\n    call fib\n    lea rcx, [rip + fmt_fib]\n    mov edx, eax\n    call qword ptr [rip + imp_printf]\n    lea rcx, [rip + msg_puts]\n    call qword ptr [rip + imp_puts]\n    lea rcx, [rip + fmt_hex]\n    mov edx, 255\n    lea r8, [rip + str_ok]\n    call qword ptr [rip + imp_printf]\n    xor ecx, ecx\n    lea rdx, [rip + msg_box]\n    lea r8, [rip + msg_title]\n    xor r9d, r9d\n    call qword ptr [rip + imp_MessageBoxA]\n    mov ecx, 7\n    call qword ptr [rip + imp_ExitProcess]\n    int3\n\nfib:\n    cmp edi, 2\n    jl fib_small\n    xor eax, eax\n    mov ecx, 1\n    mov edx, 2\nfib_loop:\n    cmp edx, edi\n    jg fib_done\n    lea esi, [rax+rcx]\n    mov eax, ecx\n    mov ecx, esi\n    inc edx\n    jmp fib_loop\nfib_done:\n    mov eax, ecx\n    ret\nfib_small:\n    mov eax, edi\n    ret\n\n    .balign 8\nmsg_win:      .ascii "Ola do Windows x64 (PE32+)!\\n"\nmsg_win_end:\nfmt_fib:      .asciz "fib(20)=%d\\n"\nmsg_puts:     .asciz "msvcrt puts funcionando"\nfmt_hex:      .asciz "hex=%x str=%s\\n"\nstr_ok:       .asciz "ok"\nmsg_box:      .asciz "Ola GiraOS"\nmsg_title:    .asciz "Titulo"\n    .balign 8\n# IAT (o carregador preenche com as pontes THUNK_BASE+16*i, na ordem dos descritores)\nimp_GetStdHandle: .quad 0\nimp_WriteFile:    .quad 0\nimp_ExitProcess:  .quad 0\nimp_puts:         .quad 0\nimp_printf:       .quad 0\nimp_MessageBoxA:  .quad 0\n# ILT kernel32\nilt_k32: .quad hn_GetStdHandle - blob_start + 0x1000\n         .quad hn_WriteFile - blob_start + 0x1000\n         .quad hn_ExitProcess - blob_start + 0x1000\n         .quad 0\n# ILT msvcrt\nilt_msvcrt: .quad hn_puts - blob_start + 0x1000\n         .quad hn_printf - blob_start + 0x1000\n         .quad 0\n# ILT user32\nilt_user32: .quad hn_MessageBoxA - blob_start + 0x1000\n         .quad 0\n# hint/name\nhn_GetStdHandle: .short 0; .asciz "GetStdHandle"\nhn_WriteFile:    .short 0; .asciz "WriteFile"\nhn_ExitProcess:  .short 0; .asciz "ExitProcess"\nhn_puts:         .short 0; .asciz "puts"\nhn_printf:       .short 0; .asciz "printf"\nhn_MessageBoxA:  .short 0; .asciz "MessageBoxA"\n    .balign 2\ndll_kernel32: .asciz "kernel32.dll"\ndll_msvcrt:   .asciz "msvcrt.dll"\ndll_user32:   .asciz "user32.dll"\n    .balign 4\n# Descritores de importacao (20 bytes cada): ILT, 0, 0, nome DLL, IAT\nimp_desc:\n    .long ilt_k32 - blob_start + 0x1000;  .long 0; .long 0; .long dll_kernel32 - blob_start + 0x1000; .long imp_GetStdHandle - blob_start + 0x1000\n    .long ilt_msvcrt - blob_start + 0x1000; .long 0; .long 0; .long dll_msvcrt - blob_start + 0x1000; .long imp_puts - blob_start + 0x1000\n    .long ilt_user32 - blob_start + 0x1000; .long 0; .long 0; .long dll_user32 - blob_start + 0x1000; .long imp_MessageBoxA - blob_start + 0x1000\n    .long 0; .long 0; .long 0; .long 0; .long 0\nblob_end:\n'

IMAGE_BASE = 0x140000000
TEXT_RVA = 0x1000
FILE_ALIGN = 0x200


def pe_wrap(blob):
    """Envolve o blob .text montado pelo gas num PE32+ minimo (1 secao).

    Reproduz o empacotador original: DOS header com e_lfanew=0x80, COFF
    x86-64 sem timestamp, optional header PE32+ (entry RVA 0x1000,
    ImageBase 0x140000000, SectionAlignment 0x1000, FileAlignment 0x200,
    SizeOfImage arredondado para pagina, subsystem console, resto zero),
    1 secao .text (vsize = len(blob), raw arredondado para 0x200) e o
    diretorio de importacao apontando para os descritores no fim do blob
    (ultimos 80 bytes = 4 descritores de 20 bytes; o .S ja embute os
    RVAs da IAT/ILT/nomes relativos a blob_start + 0x1000).
    """
    vsize = len(blob)
    rawsz = align_up(vsize, FILE_ALIGN)
    size_image = align_up(TEXT_RVA + vsize, PAGE)
    size_headers = FILE_ALIGN
    imp_rva = TEXT_RVA + vsize - 80  # descritores no fim do blob

    out = bytearray()
    dos = bytearray(0x80)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, 0x80)
    out += dos
    out += b"PE\x00\x00"
    out += struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, 240, 0x22)
    opt = bytearray(240)
    struct.pack_into("<HBBIIIIIQ", opt, 0, 0x20B, 0, 0, 0, 0, 0,
                     TEXT_RVA, 0, IMAGE_BASE)
    struct.pack_into("<II", opt, 32, PAGE, FILE_ALIGN)
    struct.pack_into("<HHHHHH", opt, 40, 0, 0, 0, 0, 0, 0)
    struct.pack_into("<I", opt, 52, 0)
    struct.pack_into("<III", opt, 56, size_image, size_headers, 0)
    struct.pack_into("<HH", opt, 68, 3, 0)  # subsystem console
    struct.pack_into("<QQQQ", opt, 72, 0, 0, 0, 0)  # stack/heap
    struct.pack_into("<II", opt, 104, 0, 16)  # LoaderFlags, NumberOfRvaAndSizes
    for i in range(16):
        rva, sz = (imp_rva, 80) if i == 1 else (0, 0)
        struct.pack_into("<II", opt, 112 + i * 8, rva, sz)
    out += opt
    sect = bytearray(40)
    sect[0:8] = b".text\x00\x00\x00"
    struct.pack_into("<IIIIIIHHI", sect, 8, vsize, TEXT_RVA, rawsz,
                     FILE_ALIGN, 0, 0, 0, 0, 0x60000020)
    out += sect
    assert len(out) < FILE_ALIGN, len(out)
    out += b"\x00" * (FILE_ALIGN - len(out))  # headers ocupam 0x200 (SizeOfHeaders)
    assert len(out) == FILE_ALIGN, len(out)
    out += blob
    out += b"\x00" * (rawsz - vsize)
    return bytes(out)


def build_windows(tmp):
    """windows_x64.exe (gas + objcopy + PE32+)."""
    src = os.path.join(tmp, "guest_win.S")
    obj = os.path.join(tmp, "guest_win.o")
    blob_path = os.path.join(tmp, "guest_win.blob")
    with open(src, "w") as f:
        f.write(GUEST_WIN_S)
    run(["as", "--64", "-o", obj, src])
    run(["objcopy", "-O", "binary", "--only-section=.text", obj, blob_path])
    with open(blob_path, "rb") as f:
        blob = f.read()
    pe = pe_wrap(blob)
    with open(os.path.join(BINS, "windows_x64.exe"), "wb") as f:
        f.write(pe)


def main():
    for tool in ("gcc", "as", "objcopy"):
        if shutil.which(tool) is None:
            die("ferramenta nao encontrada no PATH: %s" % tool)
    if not os.path.isfile(GUEST_C):
        die("fonte do convidado nao encontrado: %s" % GUEST_C)
    os.makedirs(BINS, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="giraos-binarios-") as tmp:
        build_x86_64(tmp)
        build_a64(tmp)
        build_windows(tmp)
    print("binarios em %s:" % BINS)
    for name in ("linux_x86_64.elf", "macos_x86_64.macho", "linux_arm64.elf",
                 "macos_arm64.macho", "windows_x64.exe"):
        p = os.path.join(BINS, name)
        print("  %-18s %6d bytes  sha256=%s" % (name, os.path.getsize(p),
                                                sha256(p)))


if __name__ == "__main__":
    main()
