/* One big driver: what nobody writes, what runs, what changes. The kernel gives each part only the rights it needs. */
ENTRY(head)
PHDRS { ro PT_LOAD FLAGS(4); tx PT_LOAD FLAGS(5); rw PT_LOAD FLAGS(6); }
SECTIONS
{
    . = 0xFFFFFFFFC0000000;
    .rodata : { KEEP(*(.modhead)) *(.rodata .rodata.*) } :ro
    .init_array : { *(.init_array .init_array.* .ctors) } :ro
    . = ALIGN(4096);
    .text : { *(.text .text.*) } :tx
    . = ALIGN(4096);
    .data : { *(.data .data.*) } :rw
    .bss : { *(COMMON) *(.bss .bss.*) } :rw
    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame) *(.eh_frame_hdr) *(.debug*) }
}
