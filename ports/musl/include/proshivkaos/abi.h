#ifndef PROSHIVKAOS_MUSL_ABI_H
#define PROSHIVKAOS_MUSL_ABI_H
#include <stdint.h>
#include <stddef.h>
#define POS_NR_WRITE 1
#define POS_NR_EXIT 2
#define POS_NR_READ 3
#define POS_NR_OPEN 4
#define POS_NR_CLOSE 5
#define POS_NR_LSEEK 6
#define POS_NR_GETPID 7
#define POS_NR_CLOCK_GETTIME 8
#define POS_NR_BRK 9
#define POS_NR_MMAP 10
#define POS_NR_MUNMAP 11
#define POS_NR_MPROTECT 12
#define POS_NR_FSTAT 13
#define POS_NR_STAT 14
#define POS_NR_ACCESS 15
#define POS_NR_UNAME 16
#define POS_NR_GETTIMEOFDAY 17
#define POS_NR_GETRANDOM 18
#define POS_NR_DUP 19
#define POS_NR_DUP2 20
#define POS_NR_FCNTL 21
#define POS_NR_OPENAT 22
#define POS_NR_GETDENTS 23
#define POS_NR_READLINK 24
#define POS_NR_FSTATAT 25
#define POS_NR_UNLINKAT 26
#define POS_NR_FTRUNCATE 27
#define POS_NR_EXECVE 28
#define POS_NR_EXIT_GROUP 29
#define POS_NR_WAIT4 30
#define POS_NR_CLONE 31
#define POS_NR_GETTID 32
#define POS_NR_SET_TID_ADDRESS 33
#define POS_NR_FUTEX 34
#define POS_NR_SCHED_YIELD 35
#define POS_NR_RT_SIGACTION 36
#define POS_NR_RT_SIGPROCMASK 37
#define POS_NR_RT_SIGRETURN 38
#define POS_NR_KILL 39
#define POS_NR_TGKILL 40
#define POS_NR_NANOSLEEP 41
#define POS_NR_CLOCK_NANOSLEEP 42
#define POS_NR_CLOCK_GETRES 43
#define POS_NR_SCHED_GETSCHEDULER 44
#define POS_NR_SCHED_GETPARAM 45
#define POS_NR_SCHED_SETPARAM 46
#define POS_NR_SCHED_GETAFFINITY 47
#define POS_NR_GETPPID 48
#define POS_NR_GETUID 49
#define POS_NR_GETEUID 50
#define POS_NR_GETGID 51
#define POS_NR_GETEGID 52
#define POS_NR_GETGROUPS 53
#define POS_NR_SETGROUPS 54
#define POS_NR_PIPE2 55
#define POS_NR_POLL 56
#define POS_NR_PPOLL 57
#define POS_NR_PREAD64 58
#define POS_NR_PWRITE64 59
#define POS_NR_READV 60
#define POS_NR_WRITEV 61
#define POS_NR_IOCTL 62
#define POS_NR_SYMLINKAT 63
#define POS_NR_SET_ROBUST_LIST 64
#define POS_NR_GET_ROBUST_LIST 65
#define POS_NR_ARCH_PRCTL 66
#define POS_NR_FORK 67
#define POS_NR_MREMAP 68
#define POS_NR_RT_SIGPENDING 69
#define POS_NR_RT_SIGSUSPEND 70
#define POS_NR_SIGALTSTACK 71
#define POS_NR_RT_SIGQUEUEINFO 72
#define POS_NR_RT_TGSIGQUEUEINFO 73
#define POS_NR_STATFS 74
#define POS_NR_FSTATFS 75
#define POS_NR_SYSINFO 76
#define POS_NR_READLINKAT 77
#define POS_NR_GETCWD 78
#define POS_NR_CHDIR 79
#define POS_NR_FCHDIR 80
#define POS_NR_MKDIRAT 81
#define POS_NR_RENAMEAT 82
struct pos_timespec { int64_t tv_sec, tv_nsec; };
struct pos_iovec { void *iov_base; size_t iov_len; };
struct pos_stat { uint64_t st_dev, st_ino, st_nlink; uint32_t st_mode, st_uid, st_gid, __pad0; uint64_t st_rdev; int64_t st_size, st_blksize, st_blocks; struct pos_timespec st_atim, st_mtim, st_ctim; int64_t __unused[3]; };
struct pos_sigaction { uintptr_t sa_handler; uint64_t sa_flags; uintptr_t sa_restorer; uint64_t sa_mask; };
struct pos_stack { void *ss_sp; int32_t ss_flags; uint32_t _pad; size_t ss_size; };
#endif
