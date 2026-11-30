OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(tbs_start)

SECTIONS
{
    . = 0x8000;
    .text : { *(.text) *(.rodata*) *(.data*) }
    tbs_image_end = .;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.bss*) }
}
