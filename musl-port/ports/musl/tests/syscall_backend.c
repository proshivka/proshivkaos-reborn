#include "../arch/proshivkaos/syscall_arch.h"
#include "../include/proshivkaos/abi.h"
long probe0(void) { return __syscall0(POS_NR_GETPID); }
long probe1(long a) { return __syscall1(POS_NR_CLOSE, a); }
long probe2(long a, long b) { return __syscall2(POS_NR_CLOCK_GETTIME, a, b); }
long probe3(long a, long b, long c) { return __syscall3(POS_NR_READ, a, b, c); }
long probe4(long a, long b, long c, long d) { return __syscall4(POS_NR_MMAP, a, b, c, d); }
long probe5(long a, long b, long c, long d, long e) { return __syscall5(POS_NR_CLONE, a, b, c, d, e); }
long probe6(long a, long b, long c, long d, long e, long f) { return __syscall6(POS_NR_MMAP, a, b, c, d, e, f); }
extern long __syscall_cp(long, long, long, long, long, long, long);
long probe_cp(long a, long b, long c, long d, long e, long f) { return __syscall_cp(POS_NR_FUTEX, a, b, c, d, e, f); }
_Static_assert(sizeof(struct pos_timespec) == 16, "POS timespec ABI");
_Static_assert(sizeof(struct pos_sigaction) == 32, "POS sigaction ABI");
