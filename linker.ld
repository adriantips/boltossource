ENTRY(_start)

KERNEL_VBASE = 0xFFFFFFFF80000000;

SECTIONS
{
    . = 0xFFFFFFFF80100000;

    .text : AT(ADDR(.text) - KERNEL_VBASE) {
        *(.text.boot)
        *(.text .text.*)
    }

    .rodata : AT(ADDR(.rodata) - KERNEL_VBASE) { *(.rodata .rodata.*) }

    . = ALIGN(8);
    .drivers : AT(ADDR(.drivers) - KERNEL_VBASE) {
        __drivers_start = .;
        KEEP(*(.drivers))
        __drivers_end = .;
    }

    .data   : AT(ADDR(.data)   - KERNEL_VBASE) { *(.data .data.*) }

    . = ALIGN(16);
    __bss_start = .;
    .bss (NOLOAD) : AT(ADDR(.bss) - KERNEL_VBASE) {
        *(COMMON)
        *(.bss .bss.*)
    }
    __bss_end = .;

    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame) *(.eh_frame_hdr) }
}
