ENTRY(_start)
PHDRS
{
    text PT_LOAD FLAGS(5); /* R | X */
}
SECTIONS
{
    . = 0x00400000;
    .text : ALIGN(0x1000) {
        *(.text .text.*)
        *(.rodata .rodata.*)
    } :text
    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
