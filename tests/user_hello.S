/* Static ELF64 smoke test for proshivkaOS Ring 3, initial stack and syscalls.
 * ABI numbers are documented in userland/include/proshivkaos/syscall.h.
 */
.section .text
.global _start
.type _start,@function
_start:
    /* Initial stack: argc, argv[], NULL, envp[], NULL, auxv[]. */
    cmpq $1, (%rsp)
    jl failed
    cmpq $0, 8(%rsp)
    je failed

    /* getpid() must return the single-task process id 1. */
    movq $7, %rax
    int $0x80
    cmpq $1, %rax
    jne failed

    /* clock_gettime(CLOCK_MONOTONIC, rsp-32). */
    movq $8, %rax
    movq $1, %rdi
    leaq -32(%rsp), %rsi
    int $0x80
    testq %rax, %rax
    jne failed

    /* Open and read the RamFS welcome file to exercise fd + user copyout. */
    movq $4, %rax
    leaq welcome_path(%rip), %rdi
    xorq %rsi, %rsi              /* POS_O_RDONLY */
    xorq %rdx, %rdx
    int $0x80
    cmpq $3, %rax
    jl failed
    movq %rax, %r12              /* fd survives the following syscall */

    movq $3, %rax                /* read(fd, rsp-256, 64) */
    movq %r12, %rdi
    leaq -256(%rsp), %rsi
    movq $64, %rdx
    int $0x80
    testq %rax, %rax
    jle failed

    movq $6, %rax                /* lseek(fd, 0, SEEK_SET) */
    movq %r12, %rdi
    xorq %rsi, %rsi
    xorq %rdx, %rdx
    int $0x80
    testq %rax, %rax
    jne failed

    movq $5, %rax                /* close(fd) */
    movq %r12, %rdi
    int $0x80
    testq %rax, %rax
    jne failed

    movq $1, %rax
    movq $1, %rdi
    leaq message(%rip), %rsi
    movq $(message_end-message), %rdx
    int $0x80

    movq $2, %rax
    movq $42, %rdi
    int $0x80

failed:
    movq $2, %rax
    movq $99, %rdi
    int $0x80
1:  jmp 1b
.size _start,.-_start

.section .rodata
welcome_path:
    .asciz "/welcome.txt"
message:
    .ascii "Hello from proshivkaOS Ring 3 + syscall ABI!\n"
message_end:

.section .note.GNU-stack,"",@progbits
