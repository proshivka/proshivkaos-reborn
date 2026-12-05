/* arch/x86_64/boot.S
 * proshivkaOS NEXT — точка входа x86_64 для загрузчика Limine.
 *
 * Limine передаёт управление уже в 64-битном Long Mode с включённой
 * страничной адресацией (higher-half -2 GiB + HHDM), выключенными
 * прерываниями и валидным стеком. Мы переключаемся на собственный стек
 * в .bss и вызываем kmain(0, NULL).
 */
.section .bss
.align 16
stack_bottom:
    .skip 65536                 /* 64 KiB стека ядра */
stack_top:

.section .text
.global _start
.extern kmain

_start:
    cli
    lea stack_top(%rip), %rsp
    xor %rbp, %rbp

    /* System V AMD64 ABI: rdi = boot_magic, rsi = boot_info */
    xor %edi, %edi
    xor %esi, %esi
    call kmain

.hang:
    cli
    hlt
    jmp .hang
