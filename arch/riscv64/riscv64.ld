/* GiraOS Elite v1.8 — Linker script RISC-V 64 (RV64GC / OpenSBI virt 0x80200000) */
OUTPUT_ARCH(riscv)
ENTRY(_start)

SECTIONS {
    . = 0x80200000;

    .text : ALIGN(4096) {
        __text_start = .;
        *(.text.boot .text.boot.*)
        *(.text .text.*)
        __text_end = .;
    }

    .rodata : ALIGN(4096) {
        __rodata_start = .;
        *(.rodata .rodata.* .srodata .srodata.*)
        __rodata_end = .;
    }

    .data : ALIGN(4096) {
        __data_start = .;
        *(.data .data.* .sdata .sdata.*)
        __data_end = .;
        __global_pointer$ = . + 0x800;
    }

    .bss : ALIGN(4096) {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(16);
        __bss_end = .;
    }

    . = ALIGN(4096);
    __stack_bottom = .;
    . += 1M;
    __stack_top = .;
    __kernel_end = .;
}

