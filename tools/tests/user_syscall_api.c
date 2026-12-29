/* Compile-only check for the public userland syscall wrapper header. */
#include "proshivkaos/syscall.h"

long user_syscall_api_compile_check(char *path, char *buffer) {
    struct pos_timespec ts;
    long fd = pos_open(path, POS_O_RDONLY);
    if (fd >= 0) {
        (void)pos_read((int)fd, buffer, 8);
        (void)pos_lseek((int)fd, 0, POS_SEEK_SET);
        (void)pos_close((int)fd);
    }
    struct pos_stat st;
    struct pos_utsname uts;
    struct { long sec, usec; } tv;
    (void)pos_stat(path, &st);
    (void)pos_fstat(0, &st);
    (void)pos_access(path, POS_R_OK);
    long dfd = pos_openat(POS_AT_FDCWD, ".", POS_O_RDONLY | POS_O_DIRECTORY, 0);
    if (dfd >= 0) {
        struct pos_dirent64 entries[4];
        (void)pos_getdents((int)dfd, entries, sizeof(entries));
        (void)pos_fstatat((int)dfd, "welcome.txt", &st, 0);
        (void)pos_close((int)dfd);
    }
    (void)pos_readlink(path, buffer, 32);
    (void)pos_unlinkat(POS_AT_FDCWD, "unused.tmp", 0);
    if (fd >= 0) (void)pos_ftruncate((int)fd, 0);
    (void)pos_uname(&uts);
    (void)pos_gettimeofday(&tv, 0);
    (void)pos_getrandom(buffer, 8, 0);
    (void)pos_getpid();
    (void)pos_getppid();
    (void)pos_fork();
    (void)pos_gettid();
    struct pos_robust_list_head robust = {0};
    struct pos_robust_list_head *robust_out = 0;
    size_t robust_len = 0;
    (void)pos_set_robust_list(&robust, sizeof(robust));
    (void)pos_get_robust_list(0, &robust_out, &robust_len);
    void *thread_pointer = 0;
    (void)pos_arch_set_fs(buffer);
    (void)pos_arch_get_fs(&thread_pointer);
    (void)pos_set_tid_address((int *)buffer);
    (void)pos_futex((uint32_t *)buffer, POS_FUTEX_WAKE | POS_FUTEX_PRIVATE_FLAG, 1, 0);
    (void)pos_futex_bitset((uint32_t *)buffer, POS_FUTEX_WAIT_BITSET,
                           0, &ts, POS_FUTEX_BITSET_MATCH_ANY);
    (void)pos_futex_bitset((uint32_t *)buffer, POS_FUTEX_WAKE_BITSET,
                           1, 0, POS_FUTEX_BITSET_MATCH_ANY);
    (void)pos_futex_requeue((uint32_t *)buffer, POS_FUTEX_REQUEUE,
                            1, 2, (uint32_t *)(buffer + 8), 0);
    (void)pos_futex_requeue((uint32_t *)buffer, POS_FUTEX_CMP_REQUEUE,
                            1, 2, (uint32_t *)(buffer + 8), 0);
    (void)pos_futex_requeue((uint32_t *)buffer, POS_FUTEX_WAKE_OP,
                            1, 1, (uint32_t *)(buffer + 8),
                            POS_FUTEX_OP_ENCODE(POS_FUTEX_OP_ADD, 1,
                                                POS_FUTEX_OP_CMP_EQ, 0));
    (void)pos_futex_wake_op((uint32_t *)buffer, 1, (uint32_t *)(buffer + 8),
                            1, POS_FUTEX_OP_ENCODE(POS_FUTEX_OP_ADD, 1,
                                                   POS_FUTEX_OP_CMP_EQ, 0));
    _Static_assert(sizeof(struct pos_robust_list_head) == 24,
                   "robust_list_head ABI size");
    (void)pos_sched_yield();
    (void)pos_nanosleep(&ts, 0);
    (void)pos_clock_nanosleep(POS_CLOCK_MONOTONIC, 0, &ts, 0);
    (void)pos_clock_getres(POS_CLOCK_MONOTONIC, &ts);
    struct pos_sched_param sp = {0};
    uint64_t affinity = 0;
    (void)pos_sched_getscheduler(0);
    (void)pos_sched_getparam(0, &sp);
    (void)pos_sched_setparam(0, &sp);
    (void)pos_sched_getaffinity(0, sizeof(affinity), &affinity);
    (void)pos_poll(0, 0, 0);
    (void)pos_ppoll(0, 0, &ts, 0);
    (void)pos_pipe((int *)buffer);
    (void)pos_pipe2((int *)buffer, POS_O_NONBLOCK | POS_O_CLOEXEC);
    struct pos_sockaddr_in peer = { .sin_family = POS_AF_INET,
                                    .sin_port = 8080,
                                    .sin_addr = {127, 0, 0, 1} };
    long sock = pos_socket(POS_AF_INET, POS_SOCK_STREAM | POS_SOCK_CLOEXEC,
                           POS_IPPROTO_TCP);
    if (sock >= 0) {
        (void)pos_connect((int)sock, &peer);
        (void)pos_send((int)sock, buffer, 1, 0);
        (void)pos_recv((int)sock, buffer, 1, POS_MSG_DONTWAIT);
        (void)pos_shutdown((int)sock, POS_SHUT_RDWR);
        (void)pos_close((int)sock);
    }
    (void)pos_net_resolve("localhost", (uint8_t *)buffer);
    _Static_assert(sizeof(struct pos_sockaddr_in) == 16, "sockaddr_in ABI size");
    _Static_assert(POS_PIPE_BUF == 4096u, "pipe atomic write limit");
    (void)pos_clock_gettime(POS_CLOCK_REALTIME, &ts);
    (void)pos_clock_getres(POS_CLOCK_REALTIME, &ts);
    struct pos_sigaction sa = {0};
    sa.sa_restorer = (uintptr_t)pos_signal_restorer;
    sa.sa_flags = POS_SA_RESTORER;
    pos_sigset_t sigmask = 0, oldmask = 0;
    (void)pos_rt_sigaction(POS_SIGTERM, &sa, 0);
    (void)pos_rt_sigprocmask(POS_SIG_BLOCK, &sigmask, &oldmask);
    (void)pos_kill(1, 0);
    (void)pos_tgkill(1, (int)pos_gettid(), 0);
    struct pos_siginfo si = {0};
    struct pos_stack alt = { .ss_sp = buffer + 256, .ss_size = 4096 };
    struct pos_stack old_alt = {0};
    (void)pos_rt_sigpending(&sigmask);
    (void)pos_rt_sigsuspend(&sigmask);
    (void)pos_sigaltstack(&alt, &old_alt);
    (void)pos_sigaltstack(0, &old_alt);
    (void)pos_rt_sigqueueinfo(1, POS_SIGRTMIN, &si);
    (void)pos_rt_tgsigqueueinfo(1, (int)pos_gettid(), POS_SIGRTMIN, &si);
    sa.sa_flags = POS_SA_RESTORER | POS_SA_SIGINFO | POS_SA_ONSTACK |
                  POS_SA_RESTART | POS_SA_NODEFER | POS_SA_RESETHAND;
    _Static_assert(sizeof(struct pos_siginfo) == 128, "siginfo ABI size");
    _Static_assert(sizeof(struct pos_stack) == 24, "stack_t ABI size");
    _Static_assert(sizeof(struct pos_ucontext) == 232, "ucontext ABI size");
    (void)pos_clone(POS_CLONE_VM | POS_CLONE_FS | POS_CLONE_FILES |
                    POS_CLONE_SIGHAND | POS_CLONE_THREAD | POS_CLONE_SYSVSEM |
                    POS_CLONE_SETTLS,
                    buffer + 64, 0, buffer, 0);
    (void)pos_wait4(-1, 0, 0, 0);
    (void)pos_execve(path, (char *const[]){path, 0}, (char *const[]){0});
    (void)pos_clock_gettime(POS_CLOCK_MONOTONIC, &ts);
    if (fd >= 0) {
        long duplicate = pos_dup((int)fd);
        if (duplicate >= 0) (void)pos_close((int)duplicate);
        (void)pos_fcntl((int)fd, POS_F_GETFL, 0);
        (void)pos_fcntl((int)fd, POS_F_SETFL, POS_O_NONBLOCK);
    }
    (void)pos_brk(0);
    void *mapping = pos_mmap(0, 4096, POS_PROT_READ | POS_PROT_WRITE,
                             POS_MAP_PRIVATE | POS_MAP_ANONYMOUS, -1, 0);
    if (mapping != POS_MAP_FAILED) {
        (void)pos_mprotect(mapping, 4096, POS_PROT_READ);
        (void)pos_mremap(mapping, 4096, 8192, 0);
        (void)pos_munmap(mapping, 8192);
    }
    void *shared_mapping = pos_mmap(0, 4096, POS_PROT_READ | POS_PROT_WRITE,
                                    POS_MAP_SHARED | POS_MAP_ANONYMOUS, -1, 0);
    if (shared_mapping != POS_MAP_FAILED) (void)pos_munmap(shared_mapping, 4096);
    long created = pos_openat(POS_AT_FDCWD, "abi-test.tmp", POS_O_CREAT | POS_O_WRONLY | POS_O_TRUNC, 0644);
    if (created >= 0) { (void)pos_write((int)created, buffer, 1); (void)pos_close((int)created); }
    if (buffer[0] == 0x7f) pos_exit_group(0);
    return pos_write(POS_STDOUT_FILENO, buffer, 1);
    struct pos_iovec iov[2] = {{0, 0}, {0, 0}};
    (void)pos_pread(3, 0, 0, 0);
    (void)pos_pwrite(3, 0, 0, 0);
    (void)pos_readv(3, iov, 2);
    (void)pos_writev(3, iov, 2);
    (void)pos_ioctl(3, POS_FIONREAD, buffer);
    (void)pos_ioctl(1, POS_TIOCGWINSZ, buffer);
    (void)pos_ioctl(3, POS_FIONBIO, buffer);
    (void)pos_fcntl(0, POS_F_GETFD, 0);
    (void)pos_fcntl(1, POS_F_SETFD, POS_FD_CLOEXEC);
    (void)pos_fcntl(0, POS_F_GETFL, 0);
    (void)pos_fcntl(0, POS_F_SETFL, POS_O_NONBLOCK);
    struct pos_winsize ws = {0};
    struct pos_flock fl = { .l_type = POS_F_WRLCK, .l_whence = POS_SEEK_SET,
                             .l_start = 0, .l_len = 16 };
    _Static_assert(sizeof(struct pos_winsize) == 8, "winsize ABI size");
    _Static_assert(sizeof(struct pos_flock) == 32, "flock ABI size");
    (void)pos_ioctl(1, POS_TIOCGWINSZ, &ws);
    (void)pos_fcntl_lock(3, POS_F_GETLK, &fl);
    (void)pos_fcntl_lock(3, POS_F_SETLK, &fl);
    fl.l_type = POS_F_UNLCK;
    (void)pos_fcntl_lock(3, POS_F_SETLKW, &fl);
    (void)pos_symlinkat("target", POS_AT_FDCWD, "/tmp/link");
}
