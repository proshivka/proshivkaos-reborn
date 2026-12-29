#ifndef PROSHIVKAOS_USERLAND_SYSCALL_H
#define PROSHIVKAOS_USERLAND_SYSCALL_H

/*
 * proshivkaOS x86_64 user ABI.
 *
 * Invocation: int $0x80
 *   RAX = syscall number
 *   RDI, RSI, RDX = arguments 1..3
 *   RAX = result (negative errno on failure)
 *
 * This is a deliberately small, synchronous ABI. It is not Linux's syscall
 * ABI and is currently implemented only by the x86_64 Ring-3 runtime.
 */
#include <stdint.h>
#include <stddef.h>

/* Negative syscall results use these Linux-style errno numbers. */
#define POS_EPERM        1
#define POS_ENOENT       2
#define POS_ESRCH        3
#define POS_EINTR        4
#define POS_EIO           5
#define POS_E2BIG         7
#define POS_ENOEXEC       8
#define POS_EBADF         9
#define POS_ECHILD       10
#define POS_EAGAIN       11
#define POS_ENOMEM       12
#define POS_EACCES       13
#define POS_EFAULT       14
#define POS_EBUSY        16
#define POS_EEXIST       17
#define POS_ENOTDIR      20
#define POS_EISDIR       21
#define POS_EINVAL       22
#define POS_ENFILE       23
#define POS_EMFILE       24
#define POS_ENOTTY       25
#define POS_EFBIG        27
#define POS_ENOSPC       28
#define POS_ESPIPE       29
#define POS_EPIPE        32
#define POS_ERANGE       34
#define POS_ENAMETOOLONG 36
#define POS_ENOLCK       37
#define POS_ENOSYS       38
#define POS_ENOTEMPTY    39
#define POS_ELOOP        40
#define POS_ENODATA      61
#define POS_EOVERFLOW    75
#define POS_EMSGSIZE     90
#define POS_EAFNOSUPPORT 97
#define POS_ENOTSOCK     88
#define POS_EPROTONOSUPPORT 93
#define POS_ENOTSUP      95
#define POS_ECONNRESET   104
#define POS_ENOTCONN     107
#define POS_EISCONN      106
#define POS_ECONNREFUSED 111
#define POS_EHOSTUNREACH 113
#define POS_EINPROGRESS  115
#define POS_ETIMEDOUT    110

#define POS_SYS_WRITE          1u
#define POS_SYS_EXIT           2u
#define POS_SYS_READ           3u
#define POS_SYS_OPEN           4u
#define POS_SYS_CLOSE          5u
#define POS_SYS_LSEEK          6u
#define POS_SYS_GETPID         7u
#define POS_SYS_CLOCK_GETTIME  8u
#define POS_SYS_BRK            9u
#define POS_SYS_MMAP           10u
#define POS_SYS_MUNMAP         11u
#define POS_SYS_MPROTECT       12u
#define POS_SYS_FSTAT          13u
#define POS_SYS_STAT           14u
#define POS_SYS_ACCESS         15u
#define POS_SYS_UNAME          16u
#define POS_SYS_GETTIMEOFDAY   17u
#define POS_SYS_GETRANDOM      18u
#define POS_SYS_DUP            19u
#define POS_SYS_DUP2           20u
#define POS_SYS_FCNTL          21u
#define POS_SYS_OPENAT         22u
#define POS_SYS_GETDENTS       23u
#define POS_SYS_READLINK       24u
#define POS_SYS_FSTATAT        25u
#define POS_SYS_UNLINKAT       26u
#define POS_SYS_FTRUNCATE      27u
#define POS_SYS_EXECVE         28u
#define POS_SYS_EXIT_GROUP     29u
#define POS_SYS_WAIT4          30u
#define POS_SYS_CLONE           31u
#define POS_SYS_GETTID          32u
#define POS_SYS_SET_TID_ADDRESS 33u
#define POS_SYS_FUTEX           34u
#define POS_SYS_SCHED_YIELD     35u
#define POS_SYS_RT_SIGACTION    36u
#define POS_SYS_RT_SIGPROCMASK  37u
#define POS_SYS_RT_SIGRETURN    38u
#define POS_SYS_KILL            39u
#define POS_SYS_TGKILL          40u
#define POS_SYS_NANOSLEEP       41u
#define POS_SYS_CLOCK_NANOSLEEP 42u
#define POS_SYS_CLOCK_GETRES    43u
#define POS_SYS_SCHED_GETSCHEDULER 44u
#define POS_SYS_SCHED_GETPARAM  45u
#define POS_SYS_SCHED_SETPARAM  46u
#define POS_SYS_SCHED_GETAFFINITY 47u
#define POS_SYS_GETPPID         48u
#define POS_SYS_GETUID          49u
#define POS_SYS_GETEUID         50u
#define POS_SYS_GETGID          51u
#define POS_SYS_GETEGID         52u
#define POS_SYS_GETGROUPS       53u
#define POS_SYS_SETGROUPS       54u
#define POS_SYS_PIPE2           55u
#define POS_SYS_POLL            56u
#define POS_SYS_PPOLL           57u
#define POS_SYS_PREAD64         58u
#define POS_SYS_PWRITE64        59u
#define POS_SYS_READV           60u
#define POS_SYS_WRITEV          61u
#define POS_SYS_IOCTL           62u
#define POS_SYS_SYMLINKAT       63u
#define POS_SYS_SET_ROBUST_LIST 64u
#define POS_SYS_GET_ROBUST_LIST 65u
#define POS_SYS_ARCH_PRCTL      66u
#define POS_SYS_FORK            67u
#define POS_SYS_MREMAP          68u
#define POS_SYS_RT_SIGPENDING   69u
#define POS_SYS_RT_SIGSUSPEND   70u
#define POS_SYS_SIGALTSTACK     71u
#define POS_SYS_RT_SIGQUEUEINFO 72u
#define POS_SYS_RT_TGSIGQUEUEINFO 73u
#define POS_SYS_STATFS          74u
#define POS_SYS_FSTATFS         75u
#define POS_SYS_SYSINFO         76u
#define POS_SYS_READLINKAT      77u
#define POS_SYS_GETCWD          78u
#define POS_SYS_CHDIR           79u
#define POS_SYS_FCHDIR          80u
#define POS_SYS_MKDIRAT         81u
#define POS_SYS_RENAMEAT        82u
#define POS_SYS_SOCKET          83u
#define POS_SYS_CONNECT         84u
#define POS_SYS_SEND            85u
#define POS_SYS_RECV            86u
#define POS_SYS_SHUTDOWN        87u
#define POS_SYS_NET_RESOLVE     88u
#define POS_WNOHANG             1u

/* Minimal IPv4 stream-socket ABI. This is intentionally not Linux-compatible
 * yet: one kernel TCP control block is available, so only one connected
 * stream exists system-wide. Addresses and ports are host-order fields. */
#define POS_AF_INET             2
#define POS_SOCK_STREAM         1
#define POS_SOCK_NONBLOCK        0x800
#define POS_SOCK_CLOEXEC         0x80000
#define POS_IPPROTO_TCP         6
#define POS_MSG_DONTWAIT        0x40
#define POS_SHUT_RD             0
#define POS_SHUT_WR             1
#define POS_SHUT_RDWR           2
struct pos_sockaddr_in {
    uint16_t sin_family;
    uint16_t sin_port;
    uint8_t  sin_addr[4];
    uint8_t  sin_zero[8];
};
_Static_assert(sizeof(struct pos_sockaddr_in) == 16,
               "pos_sockaddr_in ABI size mismatch");

/* Filesystem statistics. Layout matches musl's x86_64 `struct statfs`, so the
 * kernel can write it directly into a libc buffer (statvfs/statfs and
 * std::filesystem::space read it). */
#define POS_STATFS_MAGIC 0x858458F6u /* RAMFS_MAGIC from Linux */
struct pos_statfs {
    unsigned long f_type, f_bsize;
    uint64_t f_blocks, f_bfree, f_bavail;
    uint64_t f_files, f_ffree;
    int32_t f_fsid[2];
    unsigned long f_namelen, f_frsize, f_flags, f_spare[4];
};
_Static_assert(sizeof(struct pos_statfs) == 120, "pos_statfs must match musl x86_64 statfs");

/* Memory/system statistics. Layout matches musl's x86_64 `struct sysinfo`. */
struct pos_sysinfo {
    int64_t uptime;
    uint64_t loads[3];
    uint64_t totalram, freeram, sharedram, bufferram;
    uint64_t totalswap, freeswap;
    uint16_t procs, pad;
    uint64_t totalhigh, freehigh;
    uint32_t mem_unit;
};
_Static_assert(sizeof(struct pos_sysinfo) == 112, "pos_sysinfo must match musl x86_64 sysinfo");

/* Minimal POS signal ABI (64-bit signal set; Linux-like numbering). */
#define POS_SIGHUP 1
#define POS_SIGINT 2
#define POS_SIGQUIT 3
#define POS_SIGILL 4
#define POS_SIGTRAP 5
#define POS_SIGABRT 6
#define POS_SIGBUS 7
#define POS_SIGFPE 8
#define POS_SIGKILL 9
#define POS_SIGUSR1 10
#define POS_SIGSEGV 11
#define POS_SIGUSR2 12
#define POS_SIGPIPE 13
#define POS_SIGALRM 14
#define POS_SIGTERM 15
#define POS_SIGCHLD 17
#define POS_SIGCONT 18
#define POS_SIGSTOP 19
#define POS_SIGTSTP 20
#define POS_SIGTTIN 21
#define POS_SIGTTOU 22
#define POS_SIGURG 23
#define POS_SIGXCPU 24
#define POS_SIGXFSZ 25
#define POS_SIGVTALRM 26
#define POS_SIGPROF 27
#define POS_SIGWINCH 28
#define POS_SIGSYS 31
#define POS_SIGCANCEL 32
#define POS_SIGSYNCCALL 33
#define POS_SIGRTMIN 34
#define POS_SIGMAX 64
#define POS_SIG_BLOCK 0
#define POS_SIG_UNBLOCK 1
#define POS_SIG_SETMASK 2
#define POS_SA_SIGINFO 0x00000004u
#define POS_SA_RESTORER 0x04000000u
#define POS_SA_ONSTACK  0x08000000u
#define POS_SA_RESTART  0x10000000u
#define POS_SA_NODEFER  0x40000000u
#define POS_SA_RESETHAND 0x80000000u
#define POS_SS_ONSTACK 1u
#define POS_SS_DISABLE 2u
#define POS_MINSIGSTKSZ 2048u
#define POS_SIGQUEUE_MAX 32u
#define POS_SIG_DFL ((uintptr_t)0)
#define POS_SIG_IGN ((uintptr_t)1)
typedef uint64_t pos_sigset_t;
struct pos_sigaction { uintptr_t sa_handler; uint64_t sa_flags; uintptr_t sa_restorer; pos_sigset_t sa_mask; };
struct pos_siginfo {
    int32_t si_signo, si_errno, si_code, si_pad;
    uint32_t si_pid, si_uid;
    int32_t si_status;
    uint32_t reserved0;
    uint64_t si_value;
    uint8_t reserved[88];
};
struct pos_stack { void *ss_sp; int32_t ss_flags; uint32_t _pad; size_t ss_size; };
struct pos_ucontext {
    uint64_t uc_flags;
    struct pos_ucontext *uc_link;
    struct pos_stack uc_stack;
    uint64_t uc_gregs[23];
    pos_sigset_t uc_sigmask;
};
static inline int pos_sigemptyset(pos_sigset_t *set) { if (!set) return -1; *set = 0; return 0; }
static inline int pos_sigfillset(pos_sigset_t *set) { if (!set) return -1; *set = UINT64_MAX; return 0; }
static inline int pos_sigaddset(pos_sigset_t *set, int signo) {
    if (!set || signo < 1 || signo > POS_SIGMAX) return -1;
    *set |= (UINT64_C(1) << (signo - 1)); return 0;
}
static inline int pos_sigdelset(pos_sigset_t *set, int signo) {
    if (!set || signo < 1 || signo > POS_SIGMAX) return -1;
    *set &= ~(UINT64_C(1) << (signo - 1)); return 0;
}
static inline int pos_sigismember(const pos_sigset_t *set, int signo) {
    if (!set || signo < 1 || signo > POS_SIGMAX) return -1;
    return ((*set >> (signo - 1)) & 1u) != 0;
}
/* clone flags accepted by the x86_64 shared-address-space thread runtime. */
#define POS_CLONE_VM             0x00000100u
#define POS_CLONE_FS             0x00000200u
#define POS_CLONE_FILES          0x00000400u
#define POS_CLONE_SIGHAND        0x00000800u
#define POS_CLONE_THREAD         0x00010000u
#define POS_CLONE_SYSVSEM        0x00040000u /* accepted no-op: no SysV semaphores */
#define POS_CLONE_SETTLS         0x00080000u
#define POS_CLONE_PARENT_SETTID  0x00100000u
#define POS_CLONE_CHILD_CLEARTID 0x00200000u
#define POS_CLONE_CHILD_SETTID   0x01000000u
#define POS_FUTEX_WAIT           0u
#define POS_FUTEX_WAKE           1u
#define POS_FUTEX_REQUEUE        3u
#define POS_FUTEX_CMP_REQUEUE    4u
#define POS_FUTEX_WAKE_OP        5u
#define POS_FUTEX_OWNER_DIED     0x40000000u
#define POS_FUTEX_WAITERS        0x80000000u
#define POS_FUTEX_TID_MASK       0x3fffffffu
#define POS_FUTEX_OP_SET         0u
#define POS_FUTEX_OP_ADD         1u
#define POS_FUTEX_OP_OR          2u
#define POS_FUTEX_OP_ANDN        3u
#define POS_FUTEX_OP_XOR         4u
#define POS_FUTEX_OP_OPARG_SHIFT 8u
#define POS_FUTEX_OP_CMP_EQ      0u
#define POS_FUTEX_OP_CMP_NE      1u
#define POS_FUTEX_OP_CMP_LT      2u
#define POS_FUTEX_OP_CMP_LE      3u
#define POS_FUTEX_OP_CMP_GT      4u
#define POS_FUTEX_OP_CMP_GE      5u
#define POS_FUTEX_OP_ENCODE(op, oparg, cmp, cmparg) \
    ((((uint32_t)(op) & 0xfu) << 28) | (((uint32_t)(cmp) & 0xfu) << 24) | \
     (((uint32_t)(oparg) & 0xfffu) << 12) | ((uint32_t)(cmparg) & 0xfffu))
#define POS_FUTEX_WAIT_BITSET    9u
#define POS_FUTEX_WAKE_BITSET    10u
#define POS_FUTEX_PRIVATE_FLAG   128u
#define POS_FUTEX_BITSET_MATCH_ANY 0xffffffffu

#define POS_PROT_READ  0x1u
#define POS_PROT_WRITE 0x2u
#define POS_PROT_EXEC  0x4u
#define POS_MAP_SHARED    0x01u
#define POS_MAP_PRIVATE   0x02u
#define POS_MAP_FIXED     0x10u
#define POS_MAP_ANONYMOUS 0x20u
#define POS_MREMAP_MAYMOVE 1u
#define POS_MAP_FAILED ((void *)(intptr_t)-1)

#define POS_STDIN_FILENO  0
#define POS_STDOUT_FILENO 1
#define POS_STDERR_FILENO 2

#define POS_O_RDONLY 0x0000u
#define POS_O_WRONLY 0x0001u
#define POS_O_RDWR   0x0002u
#define POS_O_CREAT  0x0040u
#define POS_O_EXCL   0x0080u
#define POS_O_TRUNC  0x0200u
#define POS_O_APPEND 0x0400u
#define POS_O_DIRECTORY 0x10000u
#define POS_AT_FDCWD (-100)
#define POS_AT_SYMLINK_NOFOLLOW 0x100u
#define POS_AT_REMOVEDIR 0x200u
#define POS_DT_UNKNOWN 0u
#define POS_DT_DIR 4u
#define POS_DT_REG 8u
struct pos_dirent64 { uint64_t d_ino; int64_t d_off; uint16_t d_reclen; uint8_t d_type; char d_name[]; };

#define POS_SEEK_SET 0
#define POS_SEEK_CUR 1
#define POS_SEEK_END 2

#define POS_CLOCK_REALTIME 0
#define POS_CLOCK_MONOTONIC 1
#define POS_R_OK 4
#define POS_W_OK 2
#define POS_X_OK 1
#define POS_F_DUPFD 0
#define POS_F_DUPFD_CLOEXEC 1030
#define POS_F_GETFD 1
#define POS_F_SETFD 2
#define POS_F_GETFL 3
#define POS_F_SETFL 4
#define POS_FD_CLOEXEC 1
#define POS_F_GETLK 5
#define POS_F_SETLK 6
#define POS_F_SETLKW 7
#define POS_F_RDLCK 0
#define POS_F_WRLCK 1
#define POS_F_UNLCK 2
#define POS_FIONREAD 0x541Bu
#define POS_TIOCOUTQ 0x5411u
#define POS_TIOCGWINSZ 0x5413u
#define POS_FIONBIO 0x5421u
#define POS_FIONCLEX 0x5450u
#define POS_FIOCLEX 0x5451u
#define POS_F_GETFL_RDONLY 0

/* Stable proshivkaOS stat ABI; times are seconds/nanoseconds. */
struct pos_timespec { int64_t tv_sec; int64_t tv_nsec; };
struct pos_iovec { void *iov_base; size_t iov_len; };
struct pos_sched_param { int sched_priority; };
struct pos_robust_list { struct pos_robust_list *next; };
struct pos_robust_list_head {
    struct pos_robust_list list;
    long futex_offset;
    struct pos_robust_list *list_op_pending;
};
#define POS_ARCH_SET_FS 0x1002u
#define POS_ARCH_GET_FS 0x1003u
struct pos_pollfd { int fd; short events; short revents; };
struct pos_flock { int16_t l_type; int16_t l_whence; int32_t __pad; int64_t l_start; int64_t l_len; int32_t l_pid; uint32_t __pad2; };
struct pos_winsize { uint16_t ws_row, ws_col, ws_xpixel, ws_ypixel; };
#define POS_CLOCK_MONOTONIC 1
#define POS_CLOCK_REALTIME 0
#define POS_CLOCK_MONOTONIC_RAW 4
#define POS_TIMER_ABSTIME 1
#define POS_SCHED_OTHER 0
#define POS_POLLIN 0x001
#define POS_POLLOUT 0x004
#define POS_POLLERR 0x008
#define POS_POLLHUP 0x010
#define POS_POLLNVAL 0x020
#define POS_O_CLOEXEC 0x80000
#define POS_O_NONBLOCK 0x800
#define POS_PIPE_BUF 4096u
/* x86_64 stat layout intentionally matches musl's x86_64 struct stat. */
struct pos_stat {
    uint64_t st_dev, st_ino, st_nlink;
    uint32_t st_mode, st_uid, st_gid, __pad0;
    uint64_t st_rdev;
    int64_t st_size, st_blksize, st_blocks;
    struct pos_timespec st_atim, st_mtim, st_ctim;
    int64_t __unused[3];
};
#if defined(__x86_64__)
_Static_assert(sizeof(struct pos_stat) == 144, "pos_stat must match musl x86_64 stat");
_Static_assert(offsetof(struct pos_stat, st_mode) == 24, "pos_stat.st_mode ABI");
_Static_assert(offsetof(struct pos_stat, st_size) == 48, "pos_stat.st_size ABI");
_Static_assert(offsetof(struct pos_stat, st_atim) == 72, "pos_stat.st_atim ABI");
#endif
struct pos_utsname { char sysname[65], nodename[65], release[65], version[65], machine[65], domainname[65]; };

static inline long pos_syscall0(long number) {
    register long rax __asm__("rax") = number;
    __asm__ volatile ("int $0x80" : "+a"(rax) : : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall1(long number, long a1) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi) : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall2(long number, long a1, long a2) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    register long rsi __asm__("rsi") = a2;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi) : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall3(long number, long a1, long a2, long a3) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    register long rsi __asm__("rsi") = a2;
    register long rdx __asm__("rdx") = a3;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx) : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall4(long number, long a1, long a2, long a3, long a4) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    register long rsi __asm__("rsi") = a2;
    register long rdx __asm__("rdx") = a3;
    register long r10 __asm__("r10") = a4;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi), "d"(rdx), "r"(r10) : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall5(long number, long a1, long a2, long a3,
                                long a4, long a5) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    register long rsi __asm__("rsi") = a2;
    register long rdx __asm__("rdx") = a3;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8") = a5;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi),
                      "d"(rdx), "r"(r10), "r"(r8)
                      : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_syscall6(long number, long a1, long a2, long a3,
                                long a4, long a5, long a6) {
    register long rax __asm__("rax") = number;
    register long rdi __asm__("rdi") = a1;
    register long rsi __asm__("rsi") = a2;
    register long rdx __asm__("rdx") = a3;
    register long r10 __asm__("r10") = a4;
    register long r8  __asm__("r8") = a5;
    register long r9  __asm__("r9") = a6;
    __asm__ volatile ("int $0x80" : "+a"(rax) : "D"(rdi), "S"(rsi),
                      "d"(rdx), "r"(r10), "r"(r8), "r"(r9)
                      : "rcx", "r11", "memory", "cc");
    return rax;
}

static inline long pos_write(int fd, const void *buffer, size_t length) {
    return pos_syscall3(POS_SYS_WRITE, fd, (long)(uintptr_t)buffer, (long)length);
}

static inline long pos_read(int fd, void *buffer, size_t length) {
    return pos_syscall3(POS_SYS_READ, fd, (long)(uintptr_t)buffer, (long)length);
}
static inline long pos_pread(int fd, void *buffer, size_t length, int64_t offset) { return pos_syscall4(POS_SYS_PREAD64,fd,(long)(uintptr_t)buffer,(long)length,(long)offset); }
static inline long pos_pwrite(int fd, const void *buffer, size_t length, int64_t offset) { return pos_syscall4(POS_SYS_PWRITE64,fd,(long)(uintptr_t)buffer,(long)length,(long)offset); }
static inline long pos_readv(int fd, const struct pos_iovec *iov, int count) { return pos_syscall3(POS_SYS_READV,fd,(long)(uintptr_t)iov,count); }
static inline long pos_writev(int fd, const struct pos_iovec *iov, int count) { return pos_syscall3(POS_SYS_WRITEV,fd,(long)(uintptr_t)iov,count); }
static inline long pos_ioctl(int fd, unsigned long request, void *arg) { return pos_syscall3(POS_SYS_IOCTL,fd,(long)request,(long)(uintptr_t)arg); }
static inline long pos_symlinkat(const char *target,int dirfd,const char *linkpath) { return pos_syscall3(POS_SYS_SYMLINKAT,(long)(uintptr_t)target,dirfd,(long)(uintptr_t)linkpath); }

static inline long pos_open(const char *path, int flags) {
    return pos_syscall3(POS_SYS_OPEN, (long)(uintptr_t)path, flags, 0);
}

static inline long pos_close(int fd) {
    return pos_syscall1(POS_SYS_CLOSE, fd);
}

static inline long pos_lseek(int fd, int64_t offset, int whence) {
    return pos_syscall3(POS_SYS_LSEEK, fd, (long)offset, whence);
}

static inline long pos_getpid(void) {
    return pos_syscall0(POS_SYS_GETPID);
}
static inline long pos_getppid(void) { return pos_syscall0(POS_SYS_GETPPID); }

static inline long pos_clock_gettime(int clock_id, struct pos_timespec *time) {
    return pos_syscall2(POS_SYS_CLOCK_GETTIME, clock_id, (long)(uintptr_t)time);
}

static inline long pos_fstat(int fd, struct pos_stat *st) { return pos_syscall2(POS_SYS_FSTAT, fd, (long)(uintptr_t)st); }
static inline long pos_stat(const char *path, struct pos_stat *st) { return pos_syscall2(POS_SYS_STAT, (long)(uintptr_t)path, (long)(uintptr_t)st); }
static inline long pos_access(const char *path, int mode) { return pos_syscall2(POS_SYS_ACCESS, (long)(uintptr_t)path, mode); }
static inline long pos_uname(struct pos_utsname *u) { return pos_syscall1(POS_SYS_UNAME, (long)(uintptr_t)u); }
static inline long pos_gettimeofday(void *tv, void *tz) { return pos_syscall2(POS_SYS_GETTIMEOFDAY, (long)(uintptr_t)tv, (long)(uintptr_t)tz); }
static inline long pos_getrandom(void *buf, size_t len, unsigned flags) { return pos_syscall3(POS_SYS_GETRANDOM, (long)(uintptr_t)buf, (long)len, flags); }
static inline long pos_dup(int fd) { return pos_syscall1(POS_SYS_DUP, fd); }
static inline long pos_dup2(int oldfd, int newfd) { return pos_syscall2(POS_SYS_DUP2, oldfd, newfd); }
static inline long pos_fcntl(int fd, int cmd, long arg) { return pos_syscall3(POS_SYS_FCNTL, fd, cmd, arg); }
static inline long pos_fcntl_lock(int fd, int cmd, struct pos_flock *lock) { return pos_fcntl(fd,cmd,(long)(uintptr_t)lock); }
static inline long pos_openat(int dirfd, const char *path, int flags, unsigned mode) { return pos_syscall4(POS_SYS_OPENAT, dirfd, (long)(uintptr_t)path, flags, mode); }
static inline long pos_getdents(int fd, void *buffer, size_t count) { return pos_syscall3(POS_SYS_GETDENTS, fd, (long)(uintptr_t)buffer, (long)count); }
static inline long pos_readlink(const char *path, char *buffer, size_t size) { return pos_syscall3(POS_SYS_READLINK, (long)(uintptr_t)path, (long)(uintptr_t)buffer, (long)size); }
static inline long pos_fstatat(int dirfd, const char *path, struct pos_stat *st, int flags) { return pos_syscall4(POS_SYS_FSTATAT, dirfd, (long)(uintptr_t)path, (long)(uintptr_t)st, flags); }
static inline long pos_unlinkat(int dirfd, const char *path, int flags) { return pos_syscall3(POS_SYS_UNLINKAT, dirfd, (long)(uintptr_t)path, flags); }
static inline long pos_ftruncate(int fd, int64_t length) { return pos_syscall2(POS_SYS_FTRUNCATE, fd, (long)length); }
static inline long pos_execve(const char *path, char *const argv[], char *const envp[]) {
    return pos_syscall3(POS_SYS_EXECVE, (long)(uintptr_t)path,
                        (long)(uintptr_t)argv, (long)(uintptr_t)envp);
}
static inline __attribute__((noreturn)) void pos_exit_group(int status) {
    (void)pos_syscall1(POS_SYS_EXIT_GROUP, status);
    for (;;) __asm__ volatile ("pause");
}
static inline long pos_clone(unsigned flags, void *child_stack, int *parent_tid,
                             void *tls, int *child_tid) {
    return pos_syscall5(POS_SYS_CLONE, flags, (long)(uintptr_t)child_stack,
                        (long)(uintptr_t)parent_tid, (long)(uintptr_t)tls,
                        (long)(uintptr_t)child_tid);
}
static inline long pos_gettid(void) { return pos_syscall0(POS_SYS_GETTID); }
static inline long pos_set_robust_list(struct pos_robust_list_head *head, size_t length) {
    return pos_syscall2(POS_SYS_SET_ROBUST_LIST, (long)(uintptr_t)head, (long)length);
}
static inline long pos_get_robust_list(long tid, struct pos_robust_list_head **head,
                                       size_t *length) {
    return pos_syscall3(POS_SYS_GET_ROBUST_LIST, tid, (long)(uintptr_t)head,
                        (long)(uintptr_t)length);
}
static inline long pos_arch_prctl(unsigned long code, unsigned long address) {
    return pos_syscall2(POS_SYS_ARCH_PRCTL, (long)code, (long)address);
}
static inline long pos_arch_set_fs(void *base) {
    return pos_arch_prctl(POS_ARCH_SET_FS, (unsigned long)(uintptr_t)base);
}
static inline long pos_arch_get_fs(void **base) {
    return pos_arch_prctl(POS_ARCH_GET_FS, (unsigned long)(uintptr_t)base);
}
static inline long pos_set_tid_address(int *tid_address) {
    return pos_syscall1(POS_SYS_SET_TID_ADDRESS, (long)(uintptr_t)tid_address);
}
static inline long pos_futex(uint32_t *uaddr, int op, uint32_t value,
                             const struct pos_timespec *timeout) {
    return pos_syscall4(POS_SYS_FUTEX, (long)(uintptr_t)uaddr, op, value,
                        (long)(uintptr_t)timeout);
}
static inline long pos_futex_bitset(uint32_t *uaddr, int op, uint32_t value,
                                    const struct pos_timespec *timeout,
                                    uint32_t bitset) {
    return pos_syscall6(POS_SYS_FUTEX, (long)(uintptr_t)uaddr, op, value,
                        (long)(uintptr_t)timeout, 0, bitset);
}
static inline long pos_futex_requeue(uint32_t *uaddr, int op, uint32_t wake_count,
                                     uint32_t requeue_count, uint32_t *uaddr2,
                                     uint32_t compare) {
    return pos_syscall6(POS_SYS_FUTEX, (long)(uintptr_t)uaddr, op, wake_count,
                        requeue_count, (long)(uintptr_t)uaddr2, compare);
}
static inline long pos_futex_wake_op(uint32_t *uaddr, uint32_t wake1,
                                     uint32_t *uaddr2, uint32_t wake2,
                                     uint32_t encoded_op) {
    return pos_syscall6(POS_SYS_FUTEX, (long)(uintptr_t)uaddr,
                        POS_FUTEX_WAKE_OP, wake1, wake2,
                        (long)(uintptr_t)uaddr2, encoded_op);
}
static inline long pos_sched_yield(void) { return pos_syscall0(POS_SYS_SCHED_YIELD); }
static inline long pos_nanosleep(const struct pos_timespec *req, struct pos_timespec *rem) { return pos_syscall2(POS_SYS_NANOSLEEP, (long)(uintptr_t)req, (long)(uintptr_t)rem); }
static inline long pos_clock_nanosleep(int clock_id, int flags, const struct pos_timespec *req, struct pos_timespec *rem) { return pos_syscall4(POS_SYS_CLOCK_NANOSLEEP, clock_id, flags, (long)(uintptr_t)req, (long)(uintptr_t)rem); }
static inline long pos_clock_getres(int clock_id, struct pos_timespec *res) { return pos_syscall2(POS_SYS_CLOCK_GETRES, clock_id, (long)(uintptr_t)res); }
static inline long pos_sched_getscheduler(int pid) { return pos_syscall1(POS_SYS_SCHED_GETSCHEDULER, pid); }
static inline long pos_sched_getparam(int pid, struct pos_sched_param *param) { return pos_syscall2(POS_SYS_SCHED_GETPARAM, pid, (long)(uintptr_t)param); }
static inline long pos_sched_setparam(int pid, const struct pos_sched_param *param) { return pos_syscall2(POS_SYS_SCHED_SETPARAM, pid, (long)(uintptr_t)param); }
static inline long pos_sched_getaffinity(int pid, size_t size, uint64_t *mask) { return pos_syscall3(POS_SYS_SCHED_GETAFFINITY, pid, (long)size, (long)(uintptr_t)mask); }
static inline long pos_ppoll(struct pos_pollfd *fds, unsigned long nfds, const struct pos_timespec *timeout, const pos_sigset_t *mask) { return pos_syscall4(POS_SYS_PPOLL,(long)(uintptr_t)fds,(long)nfds,(long)(uintptr_t)timeout,(long)(uintptr_t)mask); }
static inline long pos_pipe2(int pipefd[2], int flags) { return pos_syscall2(POS_SYS_PIPE2, (long)(uintptr_t)pipefd, flags); }
static inline long pos_pipe(int pipefd[2]) { return pos_pipe2(pipefd, 0); }
static inline long pos_poll(struct pos_pollfd *fds, unsigned long nfds, int timeout_ms) { return pos_syscall3(POS_SYS_POLL, (long)(uintptr_t)fds, (long)nfds, timeout_ms); }

static inline long pos_fork(void) { return pos_syscall0(POS_SYS_FORK); }

static inline long pos_wait4(int pid, int *status, int options, void *rusage) {
    return pos_syscall4(POS_SYS_WAIT4, pid, (long)(uintptr_t)status,
                        options, (long)(uintptr_t)rusage);
}

static inline long pos_brk(void *new_break) {
    return pos_syscall1(POS_SYS_BRK, (long)(uintptr_t)new_break);
}

static inline void *pos_mmap(void *address, size_t length, int prot,
                             int flags, int fd, int64_t offset) {
    long r = pos_syscall6(POS_SYS_MMAP, (long)(uintptr_t)address,
                          (long)length, prot, flags, fd, (long)offset);
    return r < 0 ? POS_MAP_FAILED : (void *)(uintptr_t)r;
}

static inline long pos_munmap(void *address, size_t length) {
    return pos_syscall2(POS_SYS_MUNMAP, (long)(uintptr_t)address, (long)length);
}
static inline void *pos_mremap(void *old_address, size_t old_length, size_t new_length, unsigned long flags) {
    long r = pos_syscall4(POS_SYS_MREMAP, (long)(uintptr_t)old_address,
                          (long)old_length, (long)new_length, (long)flags);
    return r < 0 ? POS_MAP_FAILED : (void *)(uintptr_t)r;
}

static inline long pos_mprotect(void *address, size_t length, int prot) {
    return pos_syscall3(POS_SYS_MPROTECT, (long)(uintptr_t)address,
                        (long)length, prot);
}

static inline __attribute__((noreturn)) void pos_exit(int status) {
    (void)pos_syscall1(POS_SYS_EXIT, status);
    for (;;) __asm__ volatile ("pause");
}

static inline long pos_rt_sigaction(int signo, const struct pos_sigaction *act,
                                    struct pos_sigaction *oldact) {
    return pos_syscall4(POS_SYS_RT_SIGACTION, signo, (long)(uintptr_t)act,
                        (long)(uintptr_t)oldact, sizeof(pos_sigset_t));
}
static inline long pos_rt_sigprocmask(int how, const pos_sigset_t *set,
                                      pos_sigset_t *oldset) {
    return pos_syscall4(POS_SYS_RT_SIGPROCMASK, how, (long)(uintptr_t)set,
                        (long)(uintptr_t)oldset, sizeof(pos_sigset_t));
}
static inline long pos_kill(int pid, int signo) { return pos_syscall2(POS_SYS_KILL, pid, signo); }
static inline long pos_tgkill(int tgid, int tid, int signo) { return pos_syscall3(POS_SYS_TGKILL, tgid, tid, signo); }
static inline long pos_rt_sigpending(pos_sigset_t *set) {
    return pos_syscall2(POS_SYS_RT_SIGPENDING, (long)(uintptr_t)set, sizeof(*set));
}
static inline long pos_rt_sigsuspend(const pos_sigset_t *mask) {
    return pos_syscall2(POS_SYS_RT_SIGSUSPEND, (long)(uintptr_t)mask, sizeof(*mask));
}
static inline long pos_sigaltstack(const struct pos_stack *ss, struct pos_stack *old_ss) {
    return pos_syscall2(POS_SYS_SIGALTSTACK, (long)(uintptr_t)ss, (long)(uintptr_t)old_ss);
}
static inline long pos_rt_sigqueueinfo(int pid, int signo, const struct pos_siginfo *info) {
    return pos_syscall3(POS_SYS_RT_SIGQUEUEINFO, pid, signo, (long)(uintptr_t)info);
}
static inline long pos_rt_tgsigqueueinfo(int tgid, int tid, int signo, const struct pos_siginfo *info) {
    return pos_syscall4(POS_SYS_RT_TGSIGQUEUEINFO, tgid, tid, signo, (long)(uintptr_t)info);
}
/* Install this naked entry as sa_restorer. It must not alter RSP before int80:
 * on entry RSP points directly at the kernel-built signal frame. */
static __attribute__((naked, noreturn, unused)) void pos_signal_restorer(void) {
    __asm__ volatile ("mov $38, %rax\n\tint $0x80\n\tud2");
}

/* Filesystem metadata and working-directory calls (74-82). */
static inline long pos_statfs(const char *path, struct pos_statfs *st) {
    return pos_syscall2(POS_SYS_STATFS, (long)(uintptr_t)path, (long)(uintptr_t)st);
}
static inline long pos_fstatfs(int fd, struct pos_statfs *st) {
    return pos_syscall2(POS_SYS_FSTATFS, fd, (long)(uintptr_t)st);
}
static inline long pos_sysinfo(struct pos_sysinfo *info) {
    return pos_syscall1(POS_SYS_SYSINFO, (long)(uintptr_t)info);
}
static inline long pos_readlinkat(int dirfd, const char *path, char *buffer, size_t size) {
    return pos_syscall4(POS_SYS_READLINKAT, dirfd, (long)(uintptr_t)path,
                        (long)(uintptr_t)buffer, (long)size);
}
static inline long pos_getcwd(char *buffer, size_t size) {
    return pos_syscall2(POS_SYS_GETCWD, (long)(uintptr_t)buffer, (long)size);
}
static inline long pos_chdir(const char *path) {
    return pos_syscall1(POS_SYS_CHDIR, (long)(uintptr_t)path);
}
static inline long pos_fchdir(int fd) {
    return pos_syscall1(POS_SYS_FCHDIR, fd);
}
static inline long pos_mkdirat(int dirfd, const char *path, unsigned mode) {
    return pos_syscall3(POS_SYS_MKDIRAT, dirfd, (long)(uintptr_t)path, mode);
}
static inline long pos_mkdir(const char *path, unsigned mode) {
    return pos_mkdirat(POS_AT_FDCWD, path, mode);
}
static inline long pos_renameat(int olddirfd, const char *oldpath,
                                int newdirfd, const char *newpath) {
    return pos_syscall4(POS_SYS_RENAMEAT, olddirfd, (long)(uintptr_t)oldpath,
                        newdirfd, (long)(uintptr_t)newpath);
}
static inline long pos_rename(const char *oldpath, const char *newpath) {
    return pos_renameat(POS_AT_FDCWD, oldpath, POS_AT_FDCWD, newpath);
}

/* IPv4 TCP socket calls. Errors are returned as negative POSIX errno values. */
static inline long pos_socket(int domain, int type, int protocol) {
    return pos_syscall3(POS_SYS_SOCKET, domain, type, protocol);
}
static inline long pos_connect(int fd, const struct pos_sockaddr_in *address) {
    return pos_syscall3(POS_SYS_CONNECT, fd,
                        (long)(uintptr_t)address,
                        (long)sizeof(*address));
}
static inline long pos_send(int fd, const void *buffer, size_t length, int flags) {
    return pos_syscall4(POS_SYS_SEND, fd, (long)(uintptr_t)buffer,
                        (long)length, flags);
}
static inline long pos_recv(int fd, void *buffer, size_t length, int flags) {
    return pos_syscall4(POS_SYS_RECV, fd, (long)(uintptr_t)buffer,
                        (long)length, flags);
}
static inline long pos_shutdown(int fd, int how) {
    return pos_syscall2(POS_SYS_SHUTDOWN, fd, how);
}
static inline long pos_net_resolve(const char *hostname, uint8_t ipv4[4]) {
    return pos_syscall2(POS_SYS_NET_RESOLVE,
                        (long)(uintptr_t)hostname,
                        (long)(uintptr_t)ipv4);
}

#endif
