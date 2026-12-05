/* arch/x86_64/user_entry.S — CPL3 entry, syscall, exception and PIT stubs.
 *
 * The kernel uses a dedicated TSS.RSP0 stack for user->kernel transitions.
 * User FP/SSE state is saved per thread; kernel C handlers run on the saved
 * kernel FP state and the selected user's state is restored before IRETQ.
 */
.section .bss
.align 8
.global x86_64_user_fs_base
x86_64_user_fs_base:
    .quad 0
.align 8
.global x86_64_kernel_saved_fs_base
x86_64_kernel_saved_fs_base:
    .quad 0
.align 8
.global x86_64_user_saved_kernel_rsp
x86_64_user_saved_kernel_rsp:
    .quad 0
.align 16
.global x86_64_kernel_fpu_state
x86_64_kernel_fpu_state:
    .skip 512

.section .rodata
.align 4
x86_64_default_mxcsr:
    .long 0x1f80

.section .text
.code64

.extern x86_64_timer_interrupt_dispatch
.extern x86_64_syscall_dispatch
.extern x86_64_user_signal_deliver
.extern x86_64_exception_dispatch
.extern x86_64_user_exit_code
.extern x86_64_user_fs_base
.extern x86_64_kernel_saved_fs_base
.extern x86_64_user_fpu_state

/* FS.base is an MSR in long mode; changing the visible FS selector does not
 * change it. Keep the kernel value while CPL3 code owns FS.base. */
.macro LOAD_KERNEL_FS_BASE
    movl $0xC0000100, %ecx
    movq x86_64_kernel_saved_fs_base(%rip), %rax
    movq %rax, %rdx
    shrq $32, %rdx
    wrmsr
.endm
.macro LOAD_USER_FS_BASE
    movl $0xC0000100, %ecx
    movq x86_64_user_fs_base(%rip), %rax
    movq %rax, %rdx
    shrq $32, %rdx
    wrmsr
.endm

/* Saved-register layout, from current RSP upwards:
 * r15,r14,r13,r12,r11,r10,r9,r8,rbp,rdi,rsi,rdx,rcx,rbx,rax,vector,error,...
 */
.macro PUSH_GPRS
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm

.macro POP_GPRS
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
.endm

/* Enter user code. The C caller has already activated the process CR3. */
.global x86_64_enter_user
.type x86_64_enter_user,@function
x86_64_enter_user:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, x86_64_user_saved_kernel_rsp(%rip)

    /* Preserve the kernel FP environment; user threads use independent FXSAVE areas. */
    fxsave64 x86_64_kernel_fpu_state(%rip)
    fninit
    ldmxcsr x86_64_default_mxcsr(%rip)
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 13f
    fxrstor64 (%rax)
13:
    /* Save the kernel's FS.base before installing the initial TLS pointer. */
    movl $0xC0000100, %ecx
    rdmsr
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, x86_64_kernel_saved_fs_base(%rip)

    /* Load user data selectors before IRETQ lowers CPL. */
    movw $0x1b, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    LOAD_USER_FS_BASE

    /* IRETQ frame: enable maskable IRQs in CPL3; kernel interrupt gates clear IF. */
    pushq $0x1b
    pushq %rsi
    pushq $0x202
    pushq $0x23
    pushq %rdi

    /* Do not leak kernel register contents into the new user context. */
    xorq %rax, %rax
    xorq %rbx, %rbx
    xorq %rcx, %rcx
    xorq %rdx, %rdx
    xorq %rdi, %rdi
    xorq %rsi, %rsi
    xorq %rbp, %rbp
    xorq %r8, %r8
    xorq %r9, %r9
    xorq %r10, %r10
    xorq %r11, %r11
    xorq %r12, %r12
    xorq %r13, %r13
    xorq %r14, %r14
    xorq %r15, %r15
    iretq
.size x86_64_enter_user,.-x86_64_enter_user

/* Leave CPL3 without returning to the user frame. Called only after C has
 * restored the kernel CR3. It abandons the TSS interrupt stack and resumes
 * the original kernel caller with the process status in EAX. */
/* Correct non-returning leave path. */
.global x86_64_user_resume_kernel
.type x86_64_user_resume_kernel,@function
x86_64_user_resume_kernel:
    LOAD_KERNEL_FS_BASE
    fxrstor64 x86_64_kernel_fpu_state(%rip)
    movq x86_64_user_saved_kernel_rsp(%rip), %rsp
    movq $0, x86_64_user_saved_kernel_rsp(%rip)
    movq x86_64_user_exit_code(%rip), %rax
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
.size x86_64_user_resume_kernel,.-x86_64_user_resume_kernel

/* User-callable software interrupt. */
.global x86_64_int80_entry
.type x86_64_int80_entry,@function
x86_64_int80_entry:
    cld
    /* Match the common trap-frame layout: vector, error, CPU IRET frame. */
    pushq $0                  /* synthetic error code */
    pushq $0x80               /* syscall vector */
    PUSH_GPRS

    /* Kernel C code always runs with kernel data selectors. */
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movq 144(%rsp), %rax
    andq $3, %rax
    jz 3f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 14f
    fxsave64 (%rax)
14:
    fxrstor64 x86_64_kernel_fpu_state(%rip)
    LOAD_KERNEL_FS_BASE
3:
    movq %rsp, %r12
    andq $-16, %rsp
    subq $16, %rsp
    movq %r12, (%rsp)
    movq %r12, %rdi
    call x86_64_syscall_dispatch
    testl %eax, %eax
    jnz x86_64_user_resume_kernel
    /* Deliver one pending signal before returning to CPL3. */
    movq 144(%r12), %rax
    andq $3, %rax
    jz 7f
    movq %r12, %rdi
    call x86_64_user_signal_deliver
    testl %eax, %eax
    jnz x86_64_user_resume_kernel
7:
    movq %r12, %rsp
    /* Restore the selected thread's FP state after a possible context switch. */
    movq 144(%r12), %rax
    andq $3, %rax
    jz 4f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 15f
    fxrstor64 (%rax)
15:
    /* Restore user FS.base only for a CPL3 caller (execve may have changed it). */
    /* Restore user selectors before IRETQ; RAX is restored afterward. */
    movw $0x1b, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    LOAD_USER_FS_BASE
    jmp 6f
4:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
6:
    POP_GPRS
    addq $16, %rsp          /* discard synthetic vector + error code */
    iretq
.size x86_64_int80_entry,.-x86_64_int80_entry

/* Common CPU exception entry. Each stub normalizes the stack to
 * [vector,error,RIP,CS,RFLAGS,(RSP,SS)]. */
.global x86_64_exception_common_entry
.type x86_64_exception_common_entry,@function
x86_64_exception_common_entry:
    cld
    PUSH_GPRS
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movq 144(%rsp), %rax
    andq $3, %rax
    jz 5f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 16f
    fxsave64 (%rax)
16:
    fxrstor64 x86_64_kernel_fpu_state(%rip)
    LOAD_KERNEL_FS_BASE
5:
    movq %rsp, %r12
    andq $-16, %rsp
    subq $16, %rsp
    movq %r12, (%rsp)
    movq %r12, %rdi
    call x86_64_exception_dispatch
    /* User exceptions are translated into pending signals by C. */
    movq 144(%r12), %rax
    andq $3, %rax
    jz 8f
    movq %r12, %rdi
    call x86_64_user_signal_deliver
    testl %eax, %eax
    jnz x86_64_user_resume_kernel
8:
    movq %r12, %rsp
    /* Restore the interrupted privilege level's data selectors. */
    movq 144(%r12), %rax  /* saved CS after 15 GPRs + vector/error + RIP */
    andq $3, %rax
    testq %rax, %rax
    jz 17f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 17f
    fxrstor64 (%rax)
17:
    movq 144(%r12), %rax
    andq $3, %rax
    movw $0x10, %dx
    testq %rax, %rax
    jz 1f
    movw $0x1b, %dx
1:
    movw %dx, %ds
    movw %dx, %es
    movw %dx, %fs
    movw %dx, %gs
    testq %rax, %rax
    jz 2f
    LOAD_USER_FS_BASE
2:
    POP_GPRS
    addq $16, %rsp          /* discard normalized vector + error code */
    iretq
.size x86_64_exception_common_entry,.-x86_64_exception_common_entry


/* PIT IRQ0. The normalized frame is identical to the syscall frame when
 * interrupted from CPL3, so the scheduler can save/replace it transparently. */
.global x86_64_timer_irq_entry
.type x86_64_timer_irq_entry,@function
x86_64_timer_irq_entry:
    cld
    pushq $0
    pushq $0x20
    PUSH_GPRS
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movq 144(%rsp), %rax
    andq $3, %rax
    jz 9f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 18f
    fxsave64 (%rax)
18:
    fxrstor64 x86_64_kernel_fpu_state(%rip)
    LOAD_KERNEL_FS_BASE
9:
    movq %rsp, %r12
    andq $-16, %rsp
    subq $16, %rsp
    movq %r12, (%rsp)
    movq %r12, %rdi
    call x86_64_timer_interrupt_dispatch
    movq 144(%r12), %rax
    andq $3, %rax
    jz 10f
    movq %r12, %rdi
    call x86_64_user_signal_deliver
    testl %eax, %eax
    jnz x86_64_user_resume_kernel
10:
    movq %r12, %rsp
    movq 144(%r12), %rax
    andq $3, %rax
    jz 11f
    movq x86_64_user_fpu_state(%rip), %rax
    testq %rax, %rax
    jz 19f
    fxrstor64 (%rax)
19:
    movw $0x1b, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    LOAD_USER_FS_BASE
    jmp 12f
11:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
12:
    POP_GPRS
    addq $16, %rsp
    iretq
.size x86_64_timer_irq_entry,.-x86_64_timer_irq_entry

.macro ISR_NOERR n
.global x86_64_isr_\n
.type x86_64_isr_\n,@function
x86_64_isr_\n:
    pushq $0
    pushq $\n
    jmp x86_64_exception_common_entry
.endm

.macro ISR_ERR n
.global x86_64_isr_\n
.type x86_64_isr_\n,@function
x86_64_isr_\n:
    /* The CPU has already pushed the exception error code. */
    pushq $\n
    jmp x86_64_exception_common_entry
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

.section .rodata
.align 8
.global x86_64_isr_stub_table
x86_64_isr_stub_table:
    .quad x86_64_isr_0,  x86_64_isr_1,  x86_64_isr_2,  x86_64_isr_3
    .quad x86_64_isr_4,  x86_64_isr_5,  x86_64_isr_6,  x86_64_isr_7
    .quad x86_64_isr_8,  x86_64_isr_9,  x86_64_isr_10, x86_64_isr_11
    .quad x86_64_isr_12, x86_64_isr_13, x86_64_isr_14, x86_64_isr_15
    .quad x86_64_isr_16, x86_64_isr_17, x86_64_isr_18, x86_64_isr_19
    .quad x86_64_isr_20, x86_64_isr_21, x86_64_isr_22, x86_64_isr_23
    .quad x86_64_isr_24, x86_64_isr_25, x86_64_isr_26, x86_64_isr_27
    .quad x86_64_isr_28, x86_64_isr_29, x86_64_isr_30, x86_64_isr_31

.section .note.GNU-stack,"",@progbits
