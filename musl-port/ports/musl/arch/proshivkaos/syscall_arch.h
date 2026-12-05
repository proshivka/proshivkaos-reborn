#ifndef _PROSHIVKAOS_SYSCALL_ARCH_H
#define _PROSHIVKAOS_SYSCALL_ARCH_H

#define __SYSCALL_LL_E(x) (x)
#define __SYSCALL_LL_O(x) (x)

/*
 * musl syscall backend for proshivkaOS x86_64.
 * Unlike Linux x86_64, the kernel entry is int $0x80 and syscall numbers
 * come from bits/syscall.h. Arguments 4..6 use r10/r8/r9.
 */
static inline long __syscall0(long n)
{
    register long rax __asm__("rax") = n;
    __asm__ volatile ("int $0x80" : "+a"(rax) : : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall1(long n, long a)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi) : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall2(long n, long a, long b)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    register long rsi __asm__("rsi") = b;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi) : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall3(long n, long a, long b, long c)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    register long rsi __asm__("rsi") = b;
    register long rdx __asm__("rdx") = c;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx) : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall4(long n, long a, long b, long c, long d)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    register long rsi __asm__("rsi") = b;
    register long rdx __asm__("rdx") = c;
    register long r10 __asm__("r10") = d;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10) : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall5(long n, long a, long b, long c, long d, long e)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    register long rsi __asm__("rsi") = b;
    register long rdx __asm__("rdx") = c;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10), "r"(r8) : "rcx", "r11", "memory", "cc");
    return rax;
}
static inline long __syscall6(long n, long a, long b, long c, long d, long e, long f)
{
    register long rax __asm__("rax") = n;
    register long rdi __asm__("rdi") = a;
    register long rsi __asm__("rsi") = b;
    register long rdx __asm__("rdx") = c;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10), "r"(r8), "r"(r9) : "rcx", "r11", "memory", "cc");
    return rax;
}

#endif
