/* Minimal System V x86_64 process entry for the proshivkaOS ELF loader. */
.global _start
.type _start, @function
.extern main
_start:
    xorq %rbp, %rbp
    movq (%rsp), %rdi          /* argc */
    leaq 8(%rsp), %rsi         /* argv */
    andq $-16, %rsp
    call main
    movl %eax, %edi
    movl $2, %eax          /* POS_SYS_EXIT */
    int $0x80
1:
    hlt
    jmp 1b
.size _start, .-_start
.section .note.GNU-stack,"",@progbits
