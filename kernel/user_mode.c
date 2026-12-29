/*
 * x86_64 preemptive-thread CPL3 runtime and proshivkaOS system-call ABI.
 *
 * The ABI is intentionally small and synchronous. It is not Linux's syscall
 * ABI. Arguments are passed in RDI, RSI and RDX, the number/result in RAX,
 * and callers enter through the DPL3 int 0x80 gate.
 */
#include "user_mode.h"
#include "hal.h"
#include "ramfs.h"
#include "../apps/elf_runtime.h"
#include "hal_time.h"
#include "../arch/x86/ports.h"
#include "../userland/include/proshivkaos/syscall.h"
#include "../net/entropy.h"
#include "../net/tcp.h"
#include "../net/dns.h"
#include "../net/netcore.h"

#if defined(__x86_64__)

#define USER_FD_FIRST   3
#define USER_FD_COUNT   16
#define USER_IO_MAX     65536u
#define USER_PATH_MAX   RAMFS_MAX_PATH_LEN
#define USER_BRK_BASE   0x0000000020000000ULL
#define USER_BRK_LIMIT  0x0000000040000000ULL
#define USER_MMAP_BASE  0x0000000040000000ULL
#define USER_MMAP_LIMIT 0x0000000060000000ULL
#define USER_MAP_SHARED    0x01u
#define USER_MAP_PRIVATE   0x02u
#define USER_MAP_FIXED     0x10u
#define USER_MAP_ANONYMOUS 0x20u
#define USER_MREMAP_MAYMOVE 1u
#define USER_THREAD_MAX 16u
#define USER_THREAD_RUNNABLE 1u
#define USER_THREAD_WAITING  2u
#define USER_THREAD_DEAD     3u
#define USER_CLONE_VM             0x00000100u
#define USER_CLONE_FS             0x00000200u
#define USER_CLONE_FILES          0x00000400u
#define USER_CLONE_SIGHAND        0x00000800u
#define USER_CLONE_THREAD         0x00010000u
#define USER_CLONE_SYSVSEM        0x00040000u
#define USER_CLONE_SETTLS         0x00080000u
#define USER_CLONE_PARENT_SETTID  0x00100000u
#define USER_CLONE_CHILD_CLEARTID 0x00200000u
#define USER_CLONE_CHILD_SETTID   0x01000000u
#define USER_FUTEX_WAIT 0u
#define USER_FUTEX_WAKE 1u
#define USER_FUTEX_REQUEUE 3u
#define USER_FUTEX_CMP_REQUEUE 4u
#define USER_FUTEX_WAKE_OP 5u
#define USER_FUTEX_WAIT_BITSET 9u
#define USER_FUTEX_WAKE_BITSET 10u
#define USER_FUTEX_PRIVATE 128u
#define USER_FUTEX_CLOCK_REALTIME 256u
#define USER_FUTEX_WAITERS 0x80000000u
#define USER_FUTEX_OWNER_DIED 0x40000000u
#define USER_FUTEX_TID_MASK 0x3fffffffu
#define USER_ROBUST_LIST_MAX 2048u
#define USER_ROBUST_LIST_LEN 24u
#define USER_ARCH_SET_FS 0x1002u
#define USER_ARCH_GET_FS 0x1003u
#define USER_FUTEX_BITSET_MATCH_ANY 0xffffffffu
#define USER_WAIT_SLEEP_SENTINEL UINT64_MAX
#define USER_SYSCALL_BLOCKED INT64_MIN
#define USER_WAIT_NONE 0u
#define USER_WAIT_FUTEX 1u
#define USER_WAIT_SLEEP 2u
#define USER_WAIT_PIPE_READ 3u
#define USER_WAIT_PIPE_WRITE 4u
#define USER_WAIT_POLL 5u
#define USER_WAIT_STDIN 6u
#define USER_WAIT_CHILD 7u
#define USER_WAIT_SIGNAL 8u
#define USER_WAIT_STOP 9u
#define USER_PROCESS_MAX 8u
#define USER_PROCESS_FREE 0u
#define USER_PROCESS_LIVE 1u
#define USER_PROCESS_ZOMBIE 2u
#define USER_WNOHANG 1u
#define USER_PIPE_BUF 4096u
#define USER_FILE_LOCK_MAX 64u
#define USER_SIGNAL_MAX 64u
#define USER_SIG_BLOCK 0u
#define USER_SIG_UNBLOCK 1u
#define USER_SIG_SETMASK 2u
#define USER_SA_SIGINFO 0x00000004u
#define USER_SA_RESTART 0x10000000u
#define USER_SA_NODEFER 0x40000000u
#define USER_SA_RESETHAND 0x80000000u
#define USER_SA_ONSTACK 0x08000000u
#define USER_SS_ONSTACK 1u
#define USER_SS_DISABLE 2u
#define USER_MINSIGSTKSZ 2048u
#define USER_SIGQUEUE_MAX 32u
#define USER_SIGINFO_SIZE 128u
#define USER_SA_RESTORER 0x04000000u
#define USER_SIG_DFL 0ULL
#define USER_SIG_IGN 1ULL
#define USER_SIGKILL 9u
#define USER_SIGSEGV 11u
#define USER_SIGPIPE 13u
#define USER_SIGCHLD 17u
#define USER_SIGCONT 18u
#define USER_SIGURG 23u
#define USER_SIGWINCH 28u
#define USER_SIGRTMIN 34u
#define USER_SIGSTOP 19u
#define USER_SIGTSTP 20u
#define USER_SIGTTIN 21u
#define USER_SIGTTOU 22u
#define USER_SIG_MAGIC 0x504F535349474652ULL

typedef struct {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    uint64_t rip, cs, rflags, rsp, ss;
} x86_64_trap_frame_t;

_Static_assert(offsetof(x86_64_trap_frame_t, vector) == 15u * sizeof(uint64_t),
               "assembly/C trap frame GPR layout mismatch");
_Static_assert(offsetof(x86_64_trap_frame_t, rip) == 17u * sizeof(uint64_t),
               "assembly/C trap frame IRET layout mismatch");
_Static_assert(offsetof(x86_64_trap_frame_t, cs) == 18u * sizeof(uint64_t),
               "assembly/C trap frame CS offset mismatch");

typedef struct {
    uint8_t used;
    uint8_t is_dir;
    uint8_t writable;
    uint8_t readable;
    uint8_t append;
    uint8_t pipe_id; /* 1..USER_PIPE_MAX, zero for RamFS */
    uint8_t pipe_end; /* 0 read, 1 write */
    uint8_t nonblock;
    uint8_t cloexec;
    uint8_t description;
    uint8_t socket_id; /* 1 = the single kernel TCP stream control block */
    uint8_t reserved_fd[2];
    char path[RAMFS_MAX_PATH_LEN];
} user_fd_t;

struct user_timespec {
    int64_t tv_sec;
    int64_t tv_nsec;
};

extern void x86_64_enter_user(uint64_t entry, uint64_t user_stack);
extern void x86_64_user_resume_kernel(void) __attribute__((noreturn));
extern volatile uint64_t x86_64_user_fs_base;
volatile uint64_t x86_64_user_fpu_state;

volatile uint64_t x86_64_user_exit_code;
static vm_space_t *g_current_user_space;
static volatile int g_user_active;
static user_fd_t g_user_fds[USER_FD_COUNT];
/* net/tcp.c currently owns one global TCP control block. */
static uint16_t g_user_tcp_socket_refs;
static uint8_t g_user_tcp_socket_connected;
typedef struct { uint8_t used; uint8_t refs; uint16_t reserved; uint64_t offset; } user_open_desc_t;
static user_open_desc_t g_user_open_desc[USER_FD_COUNT];
#define USER_PIPE_MAX 8u
#define USER_PIPE_CAPACITY 4096u
typedef struct { uint8_t used; uint16_t readers, writers; uint32_t head, count; uint8_t data[USER_PIPE_CAPACITY]; } user_pipe_t;
static user_pipe_t g_user_pipes[USER_PIPE_MAX];
typedef struct {
    uint8_t used;
    uint8_t type;
    uint16_t reserved;
    uint32_t owner_pid;
    uint64_t start;
    uint64_t end; /* inclusive; UINT64_MAX means through EOF */
    char path[RAMFS_MAX_PATH_LEN];
} user_file_lock_t;
static user_file_lock_t g_user_file_locks[USER_FILE_LOCK_MAX];
static uint8_t g_user_write_buffer[USER_IO_MAX];
#define USER_STDIN_CAPACITY 256u
static uint8_t g_user_stdin[USER_STDIN_CAPACITY];
static uint32_t g_user_stdin_head, g_user_stdin_count;
static uint8_t g_user_stdio_nonblock[3], g_user_stdio_append[3];
static uint8_t g_user_stdio_cloexec[3], g_user_stdio_open[3];
static uint64_t g_user_brk;
static uint64_t g_user_brk_base;
static uint64_t g_user_mmap_cursor;
/* execve swaps address spaces without a scheduler. Two persistent slots allow
 * repeated execve calls while the original shell-owned space is disposable. */
static vm_space_t g_exec_spaces[2];

typedef struct {
    uint64_t handler;
    uint64_t flags;
    uint64_t restorer;
    uint64_t mask;
} user_sigaction_t;

typedef struct {
    int32_t signo, error, code, pad;
    uint32_t pid, uid;
    int32_t status;
    uint32_t reserved0;
    uint64_t value;
    uint8_t reserved[USER_SIGINFO_SIZE - 40u];
} user_siginfo_t;

typedef struct {
    uint64_t flags;
    uint64_t link;
    uint64_t stack_sp;
    int32_t stack_flags;
    uint32_t stack_pad;
    uint64_t stack_size;
    uint64_t gregs[23];
    uint64_t sigmask;
} user_ucontext_t;

_Static_assert(sizeof(user_siginfo_t) == USER_SIGINFO_SIZE, "siginfo ABI size mismatch");
_Static_assert(sizeof(user_ucontext_t) == 232u, "ucontext ABI size mismatch");

typedef struct {
    uint64_t magic;
    uint64_t old_mask;
    uint32_t altstack_was_active;
    uint32_t reserved_altstack;
    user_siginfo_t info;
    user_ucontext_t context;
    x86_64_trap_frame_t saved;
    uint8_t fpu_state[512] __attribute__((aligned(16)));
} user_signal_frame_t;

typedef struct {
    uint64_t next;
} user_robust_list_t;

typedef struct {
    user_robust_list_t list;
    int64_t futex_offset;
    uint64_t list_op_pending;
} user_robust_list_head_t;

_Static_assert(sizeof(user_robust_list_head_t) == USER_ROBUST_LIST_LEN,
               "x86_64 robust-list head ABI size mismatch");

typedef struct {
    uint8_t state;
    uint8_t reserved[3];
    uint32_t tid;
    uint32_t pid;
    uint32_t exit_signal;
    uint64_t fs_base;
    uint64_t robust_list_head;
    uint64_t robust_list_len;
    uint8_t fpu_state[512] __attribute__((aligned(16)));
    uint64_t clear_child_tid;
    uint64_t waiting_futex;
    uint64_t futex_deadline_ms;
    uint32_t futex_bitset;
    uint32_t reserved_futex;
    uint64_t signal_mask;
    uint64_t pending_signals;
    uint64_t suspend_old_mask;
    uint8_t suspend_active;
    uint8_t altstack_enabled;
    uint8_t altstack_active;
    uint8_t sigqueue_count;
    uint64_t altstack_sp;
    uint64_t altstack_size;
    user_siginfo_t sigqueue[USER_SIGQUEUE_MAX];
    uint64_t synchronous_signals;
    uint8_t wait_kind;
    uint8_t wait_restore_mask;
    uint8_t wait_restart;
    uint8_t wait_reserved;
    uint8_t wait_pipe_id;
    uint8_t wait_reserved2[3];
    int32_t wait_fd;
    uint32_t wait_syscall;
    uint64_t wait_poll_addr;
    uint64_t wait_poll_nfds;
    uint64_t wait_saved_signal_mask;
    uint64_t wait_pipe_need;
    x86_64_trap_frame_t frame;
} user_thread_t;

_Static_assert(sizeof(((user_thread_t *)0)->fpu_state) == 512,
               "FXSAVE image must be 512 bytes");
_Static_assert((offsetof(user_thread_t, fpu_state) & 15u) == 0,
               "per-thread FXSAVE image must be 16-byte aligned");

static user_thread_t g_user_threads[USER_THREAD_MAX];
typedef struct {
    uint8_t state;
    uint8_t owns_space;
    uint16_t reserved;
    uint32_t pid, ppid, exit_status;
    uint8_t exit_signal;
    uint8_t process_reserved[3];
    vm_space_t *space;
    vm_space_t owned_space;
    vm_space_t exec_space;
    uint64_t brk_base, brk_value, mmap_cursor;
    user_fd_t fd_table[USER_FD_COUNT];
    uint8_t stdio_nonblock[3], stdio_append[3], stdio_cloexec[3], stdio_open[3];
    user_sigaction_t signal_actions[USER_SIGNAL_MAX + 1u];
    char cwd[RAMFS_MAX_PATH_LEN]; /* per-process working directory */
} user_process_t;
static user_process_t g_user_processes[USER_PROCESS_MAX];
static uint32_t g_next_pid;
static user_process_t *user_process_by_pid(uint32_t pid);
static int g_current_thread;
static uint32_t g_next_tid;
static user_sigaction_t g_signal_actions[USER_SIGNAL_MAX + 1u];
/* Working directory of the running process. RamFS paths are absolute, so this
 * is the only piece of "current directory" state the kernel keeps. */
static char g_user_cwd[RAMFS_MAX_PATH_LEN] = "/";


static void user_fds_reset(void);
static int user_fd_alloc(void);
static int user_open_desc_alloc(void);
static int user_range_valid(uint64_t address, uint64_t length);
static int user_thread_exit(x86_64_trap_frame_t *frame, uint32_t status, int group);
static void user_waiters_refresh(void);
static void user_console_input_fill(void);
static void user_lock_release_path(const char *path);
static void user_socket_ref_add(void);
static void user_socket_ref_drop(void);
static void user_tcp_socket_reset(void);
static void user_set_status_flags(unsigned idx,int nonblock,int append);
static int64_t user_poll_scan(uint64_t address, uint64_t nfds);
static void user_thread_wake(user_thread_t *thread, int64_t result, int restart);
static int user_thread_schedule(x86_64_trap_frame_t *frame, int block_current);
static int user_thread_find_slot(void);
static int64_t user_close(uint64_t fd);
static void user_pipe_wake_waiters(unsigned pipe_id);
static int user_thread_block_for_syscall(x86_64_trap_frame_t *frame, unsigned wait_kind, int fd, uint64_t deadline_ms);

static void user_threads_reset(void) {
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        g_user_threads[i].state = 0;
        g_user_threads[i].tid = 0;
        g_user_threads[i].pid = 1;
        g_user_threads[i].exit_signal = 0;
        g_user_threads[i].fs_base = 0;
        g_user_threads[i].robust_list_head = 0;
        g_user_threads[i].robust_list_len = 0;
        for (unsigned j = 0; j < sizeof(g_user_threads[i].fpu_state); j++)
            g_user_threads[i].fpu_state[j] = 0;
        /* Architectural reset state: x87 control word 0x037f, MXCSR 0x1f80. */
        g_user_threads[i].fpu_state[0] = 0x7f;
        g_user_threads[i].fpu_state[1] = 0x03;
        g_user_threads[i].fpu_state[24] = 0x80;
        g_user_threads[i].fpu_state[25] = 0x1f;
        g_user_threads[i].fpu_state[28] = 0xbf;
        g_user_threads[i].fpu_state[29] = 0xff;
        g_user_threads[i].clear_child_tid = 0;
        g_user_threads[i].waiting_futex = 0;
        g_user_threads[i].futex_deadline_ms = 0;
        g_user_threads[i].futex_bitset = USER_FUTEX_BITSET_MATCH_ANY;
        g_user_threads[i].signal_mask = 0;
        g_user_threads[i].pending_signals = 0;
        g_user_threads[i].synchronous_signals = 0;
        g_user_threads[i].wait_kind = USER_WAIT_NONE;
        g_user_threads[i].wait_restore_mask = 0;
        g_user_threads[i].wait_restart = 0;
        g_user_threads[i].wait_fd = -1;
        g_user_threads[i].wait_pipe_id = 0;
        g_user_threads[i].wait_syscall = 0;
        g_user_threads[i].wait_poll_addr = 0;
        g_user_threads[i].wait_poll_nfds = 0;
        g_user_threads[i].wait_saved_signal_mask = 0;
        g_user_threads[i].wait_pipe_need = 0;
    }
    for (unsigned i = 0; i <= USER_SIGNAL_MAX; i++) {
        g_signal_actions[i].handler = USER_SIG_DFL;
        g_signal_actions[i].flags = 0;
        g_signal_actions[i].restorer = 0;
        g_signal_actions[i].mask = 0;
    }
    g_current_thread = 0;
    g_next_tid = 2;
    g_user_threads[0].state = USER_THREAD_RUNNABLE;
    g_user_threads[0].tid = 1;
    g_user_threads[0].pid = 1;
    x86_64_user_fpu_state = (uint64_t)(uintptr_t)&g_user_threads[0].fpu_state[0];
}

static uint64_t user_signal_bit(unsigned signo) {
    return (signo >= 1u && signo <= USER_SIGNAL_MAX) ? (1ULL << (signo - 1u)) : 0;
}

static int user_signal_valid_pointer(uint64_t address, size_t size) {
    uint64_t physical;
    if (!address || address < VM_USER_BASE || address > VM_USER_TOP ||
        size > VM_USER_TOP - address) return 0;
    return vm_space_translate(g_current_user_space, address, &physical) == 0 &&
           vm_space_translate(g_current_user_space, address + size - 1u,
                              &physical) == 0;
}

static int64_t user_rt_sigaction(uint64_t signo, uint64_t action,
                                 uint64_t old_action, uint64_t set_size) {
    if (signo == 0 || signo > USER_SIGNAL_MAX || set_size != sizeof(uint64_t) ||
        signo == USER_SIGKILL || signo == USER_SIGSTOP) return -POS_EINVAL;
    user_sigaction_t next;
    if (action) {
        if (!user_signal_valid_pointer(action, sizeof(next)) ||
            vm_space_copy_from_user(g_current_user_space, action, &next,
                                    sizeof(next)) != 0) return -POS_EFAULT;
        if (next.flags & ~(USER_SA_RESTORER | USER_SA_SIGINFO | USER_SA_RESTART |
                           USER_SA_NODEFER | USER_SA_RESETHAND | USER_SA_ONSTACK))
            return -POS_EINVAL;
        if (next.handler > USER_SIG_IGN &&
            (!(next.flags & USER_SA_RESTORER) ||
             !user_signal_valid_pointer(next.handler, 1) ||
             !user_signal_valid_pointer(next.restorer, 1))) return -POS_EINVAL;
        next.mask &= ~user_signal_bit(USER_SIGKILL);
        next.mask &= ~user_signal_bit(USER_SIGSTOP);
    }
    if (old_action) {
        if (!user_signal_valid_pointer(old_action, sizeof(user_sigaction_t)) ||
            vm_space_copy_to_user(g_current_user_space, old_action,
                                  &g_signal_actions[signo], sizeof(user_sigaction_t)) != 0)
            return -POS_EFAULT;
    }
    if (action) g_signal_actions[signo] = next;
    return 0;
}

static int64_t user_rt_sigprocmask(uint64_t how, uint64_t set_address,
                                   uint64_t old_address, uint64_t set_size) {
    if (set_size != sizeof(uint64_t) || how > USER_SIG_SETMASK)
        return -POS_EINVAL;
    user_thread_t *thread = &g_user_threads[g_current_thread];
    uint64_t next_mask = thread->signal_mask;
    if (set_address) {
        uint64_t requested;
        if (!user_signal_valid_pointer(set_address, sizeof(requested)) ||
            vm_space_copy_from_user(g_current_user_space, set_address,
                                    &requested, sizeof(requested)) != 0)
            return -POS_EFAULT;
        requested &= ~user_signal_bit(USER_SIGKILL);
        requested &= ~user_signal_bit(USER_SIGSTOP);
        if (how == USER_SIG_BLOCK) next_mask |= requested;
        else if (how == USER_SIG_UNBLOCK) next_mask &= ~requested;
        else next_mask = requested;
    }
    if (old_address) {
        if (!user_signal_valid_pointer(old_address, sizeof(uint64_t)) ||
            vm_space_copy_to_user(g_current_user_space, old_address,
                                  &thread->signal_mask, sizeof(uint64_t)) != 0)
            return -POS_EFAULT;
    }
    if (set_address) thread->signal_mask = next_mask;
    return 0;
}

static int user_signal_queue_info(unsigned slot, unsigned signo,
                                  const user_siginfo_t *info, int force_queue) {
    if (slot >= USER_THREAD_MAX || signo == 0 || signo > USER_SIGNAL_MAX)
        return -POS_EINVAL;
    user_thread_t *thread = &g_user_threads[slot];
    uint64_t bit = user_signal_bit(signo);
    user_sigaction_t *disposition = &g_signal_actions[signo];
    if (disposition->handler == USER_SIG_IGN ||
        (disposition->handler == USER_SIG_DFL &&
         (signo == USER_SIGCHLD || signo == USER_SIGCONT ||
          signo == USER_SIGURG || signo == USER_SIGWINCH))) return 0;
    /* Standard signals coalesce and retain the first siginfo; RT signals queue FIFO. */
    if (signo >= USER_SIGRTMIN || !(thread->pending_signals & bit)) {
        if (thread->sigqueue_count >= USER_SIGQUEUE_MAX) return -POS_EAGAIN;
        thread->sigqueue[thread->sigqueue_count] = info ? *info : (user_siginfo_t){0};
        thread->sigqueue[thread->sigqueue_count].signo = (int32_t)signo;
        thread->sigqueue_count++;
    }
    (void)force_queue;
    thread->pending_signals |= bit;
    if (thread->state == USER_THREAD_WAITING &&
        (!(thread->signal_mask & bit) || signo == USER_SIGKILL || signo == USER_SIGSTOP)) {
        int restart = (disposition->flags & USER_SA_RESTART) && thread->wait_restart;
        user_thread_wake(thread, -POS_EINTR, restart);
    }
    return 0;
}

static int user_signal_queue(unsigned slot, unsigned signo) {
    user_siginfo_t info = {0};
    info.signo = (int32_t)signo;
    info.code = 0; /* SI_USER */
    if (slot < USER_THREAD_MAX) {
        info.pid = g_user_threads[g_current_thread].pid;
        info.uid = 0;
    }
    return user_signal_queue_info(slot, signo, &info, 0);
}

static int64_t user_rt_sigpending(uint64_t set_address, uint64_t set_size) {
    if (set_size != sizeof(uint64_t)) return -POS_EINVAL;
    if (!user_signal_valid_pointer(set_address, sizeof(uint64_t))) return -POS_EFAULT;
    user_thread_t *t = &g_user_threads[g_current_thread];
    uint64_t pending = t->pending_signals & t->signal_mask;
    return vm_space_copy_to_user(g_current_user_space, set_address, &pending,
                                 sizeof(pending)) ? -POS_EFAULT : 0;
}

static int64_t user_sigaltstack(uint64_t new_address, uint64_t old_address) {
    user_thread_t *t = &g_user_threads[g_current_thread];
    struct { uint64_t sp; int32_t flags; uint32_t pad; uint64_t size; } next;
    struct { uint64_t sp; int32_t flags; uint32_t pad; uint64_t size; } old;
    old.sp = t->altstack_sp; old.flags = !t->altstack_enabled ? USER_SS_DISABLE :
        (t->altstack_active ? USER_SS_ONSTACK : 0); old.pad = 0; old.size = t->altstack_size;
    if (old_address && (!user_signal_valid_pointer(old_address, sizeof(old)) ||
        vm_space_copy_to_user(g_current_user_space, old_address, &old, sizeof(old))))
        return -POS_EFAULT;
    if (!new_address) return 0;
    if (t->altstack_active) return -POS_EPERM;
    if (!user_signal_valid_pointer(new_address, sizeof(next)) ||
        vm_space_copy_from_user(g_current_user_space, new_address, &next, sizeof(next)))
        return -POS_EFAULT;
    if (next.flags == USER_SS_DISABLE) {
        t->altstack_enabled = 0; t->altstack_sp = 0; t->altstack_size = 0; return 0;
    }
    if (next.flags != 0 || next.size < USER_MINSIGSTKSZ ||
        next.sp < VM_USER_BASE || next.sp > VM_USER_TOP ||
        next.size > VM_USER_TOP - next.sp ||
        !user_signal_valid_pointer(next.sp, (size_t)next.size)) return -POS_EINVAL;
    t->altstack_sp = next.sp; t->altstack_size = next.size; t->altstack_enabled = 1;
    return 0;
}

static int64_t user_rt_sigsuspend(x86_64_trap_frame_t *frame, uint64_t set_address,
                                  uint64_t set_size) {
    if (set_size != sizeof(uint64_t)) return -POS_EINVAL;
    if (!user_signal_valid_pointer(set_address, 8)) return -POS_EFAULT;
    uint64_t mask;
    if (vm_space_copy_from_user(g_current_user_space, set_address, &mask, 8))
        return -POS_EFAULT;
    mask &= ~(user_signal_bit(USER_SIGKILL) | user_signal_bit(USER_SIGSTOP));
    user_thread_t *t = &g_user_threads[g_current_thread];
    int already_pending = (t->pending_signals & ~mask) != 0;
    t->suspend_old_mask = t->signal_mask;
    t->suspend_active = 1;
    t->signal_mask = mask;
    if (already_pending) {
        frame->rax = (uint64_t)-(int64_t)POS_EINTR;
        return -POS_EINTR;
    }
    t->wait_kind = USER_WAIT_SIGNAL;
    t->wait_fd = -1;
    t->wait_syscall = (uint32_t)frame->rax;
    t->wait_restart = 0;
    frame->rax = (uint64_t)-(int64_t)POS_EINTR;
    if (user_thread_schedule(frame, 1)) return USER_SYSCALL_BLOCKED;
    t->signal_mask = t->suspend_old_mask; t->suspend_active = 0;
    return -POS_EAGAIN;
}

static int64_t user_rt_sigqueueinfo(uint64_t pid, uint64_t signo, uint64_t info_addr,
                                    uint64_t tid) {
    if (!signo || signo > USER_SIGNAL_MAX || signo == USER_SIGKILL || signo == USER_SIGSTOP)
        return -POS_EINVAL;
    user_siginfo_t info = {0};
    if (info_addr) {
        if (!user_signal_valid_pointer(info_addr, sizeof(info)) ||
            vm_space_copy_from_user(g_current_user_space, info_addr, &info, sizeof(info)))
            return -POS_EFAULT;
    }
    info.signo = (int32_t)signo;
    info.code = -1; /* SI_QUEUE; callers cannot spoof kernel-origin codes */
    info.pid = g_user_threads[g_current_thread].pid;
    info.uid = 0;
    if (pid > UINT32_MAX || tid > UINT32_MAX) return -POS_ESRCH;
    uint32_t target_pid = (uint32_t)pid;
    if (!user_process_by_pid(target_pid)) return -POS_ESRCH;
    for (unsigned i = 0; i < USER_THREAD_MAX; ++i) {
        user_thread_t *t = &g_user_threads[i];
        if (t->pid == target_pid && (!tid || t->tid == (uint32_t)tid) &&
            (t->state == USER_THREAD_RUNNABLE || t->state == USER_THREAD_WAITING))
            return user_signal_queue_info(i, (unsigned)signo, &info, 1);
    }
    return -POS_ESRCH;
}

static void user_process_continue(uint32_t pid) {
    uint64_t stop_bits = user_signal_bit(USER_SIGSTOP) | user_signal_bit(USER_SIGTSTP) |
                         user_signal_bit(USER_SIGTTIN) | user_signal_bit(USER_SIGTTOU);
    for (unsigned i = 0; i < USER_THREAD_MAX; ++i) {
        user_thread_t *t = &g_user_threads[i];
        if (t->pid != pid) continue;
        t->pending_signals &= ~stop_bits;
        if (t->state == USER_THREAD_WAITING && t->wait_kind == USER_WAIT_STOP)
            user_thread_wake(t, 0, 0);
    }
}

static int64_t user_kill(uint64_t pid, uint64_t signo) {
    uint32_t self_pid = g_user_threads[g_current_thread].pid;
    if (pid == 0) pid = self_pid;
    if (pid > UINT32_MAX || !user_process_by_pid((uint32_t)pid) || signo > USER_SIGNAL_MAX) return -POS_ESRCH;
    if (signo == 0) return 0;
    if (signo == USER_SIGCONT) user_process_continue((uint32_t)pid);
    int fallback = -1;
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        user_thread_t *t = &g_user_threads[i];
        if (t->pid != (uint32_t)pid ||
            (t->state != USER_THREAD_RUNNABLE && t->state != USER_THREAD_WAITING)) continue;
        if (fallback < 0) fallback = (int)i;
        if (!(t->signal_mask & user_signal_bit((unsigned)signo)) || signo == USER_SIGKILL)
            return user_signal_queue(i, (unsigned)signo);
    }
    return fallback >= 0 ? user_signal_queue((unsigned)fallback, (unsigned)signo) : -POS_ESRCH;
}

static int64_t user_tgkill(uint64_t tgid, uint64_t tid, uint64_t signo) {
    if (tgid > UINT32_MAX || !user_process_by_pid((uint32_t)tgid) || signo > USER_SIGNAL_MAX) return -POS_ESRCH;
    if (signo == 0) return 0;
    if (signo == USER_SIGCONT) user_process_continue((uint32_t)tgid);
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        if (g_user_threads[i].pid == (uint32_t)tgid && g_user_threads[i].tid == tid &&
            (g_user_threads[i].state == USER_THREAD_RUNNABLE ||
             g_user_threads[i].state == USER_THREAD_WAITING))
            return user_signal_queue(i, (unsigned)signo);
    }
    return -POS_ESRCH;
}

/* Called at every user-return boundary. A caught signal gets a compact
 * POS-specific frame; the user restorer invokes rt_sigreturn to restore it. */
int x86_64_user_signal_deliver(x86_64_trap_frame_t *frame) {
    user_thread_t *thread = &g_user_threads[g_current_thread];
    uint64_t available = thread->pending_signals & ~thread->signal_mask;
    if (!available) return 0;
    unsigned signo = 1;
    while (signo <= USER_SIGNAL_MAX && !(available & user_signal_bit(signo))) signo++;
    if (signo > USER_SIGNAL_MAX) return 0;
    user_siginfo_t delivered_info = {0};
    delivered_info.signo = (int32_t)signo;
    delivered_info.code = (thread->synchronous_signals & user_signal_bit(signo)) ? 1 : 0;
    int queued_index = -1;
    for (unsigned qi = 0; qi < thread->sigqueue_count; ++qi) {
        if ((unsigned)thread->sigqueue[qi].signo == signo) { queued_index = (int)qi; break; }
    }
    if (queued_index >= 0) {
        delivered_info = thread->sigqueue[queued_index];
        for (unsigned qi = (unsigned)queued_index + 1u; qi < thread->sigqueue_count; ++qi)
            thread->sigqueue[qi - 1u] = thread->sigqueue[qi];
        thread->sigqueue_count--;
    }
    int more_queued = 0;
    for (unsigned qi = 0; qi < thread->sigqueue_count; ++qi)
        if ((unsigned)thread->sigqueue[qi].signo == signo) more_queued = 1;
    if (!more_queued) thread->pending_signals &= ~user_signal_bit(signo);
    int synchronous = (thread->synchronous_signals & user_signal_bit(signo)) != 0;
    thread->synchronous_signals &= ~user_signal_bit(signo);
    user_sigaction_t *action = &g_signal_actions[signo];
    if (action->handler == USER_SIG_IGN && !synchronous) return 0;
    if (action->handler == USER_SIG_IGN && synchronous) {
        thread->exit_signal = signo;
        return user_thread_exit(frame, 128u + signo, 1);
    }
    if (action->handler == USER_SIG_DFL && !synchronous &&
        (signo == USER_SIGSTOP || signo == USER_SIGTSTP ||
         signo == USER_SIGTTIN || signo == USER_SIGTTOU)) {
        uint32_t pid = thread->pid;
        for (unsigned i = 0; i < USER_THREAD_MAX; ++i) {
            if (g_user_threads[i].pid == pid)
                g_user_threads[i].pending_signals &= ~user_signal_bit(USER_SIGCONT);
            user_thread_t *t = &g_user_threads[i];
            if (t->pid == pid && (t->state == USER_THREAD_RUNNABLE ||
                                  t->state == USER_THREAD_WAITING)) {
                t->state = USER_THREAD_WAITING;
                t->wait_kind = USER_WAIT_STOP;
                t->wait_restart = 0;
            }
        }
        if (user_thread_schedule(frame, 1)) return 1;
        return 0;
    }
    if (action->handler == USER_SIG_DFL && !synchronous &&
        (signo == USER_SIGCHLD || signo == USER_SIGCONT ||
         signo == USER_SIGURG || signo == USER_SIGWINCH)) return 0;
    if (action->handler == USER_SIG_DFL || signo == USER_SIGKILL ||
        signo == USER_SIGSTOP) {
        thread->exit_signal = signo;
        return user_thread_exit(frame, 128u + signo, 1);
    }
    uint64_t stack_top = frame->rsp;
    int use_altstack = (action->flags & USER_SA_ONSTACK) && thread->altstack_enabled &&
                       !thread->altstack_active;
    if (use_altstack) stack_top = thread->altstack_sp + thread->altstack_size;
    uint64_t new_rsp = ((stack_top - sizeof(uint64_t) - sizeof(user_signal_frame_t)) & ~0xFULL) - 8u;
    uint64_t physical;
    if (new_rsp < VM_USER_BASE || new_rsp >= stack_top ||
        vm_space_translate(g_current_user_space, new_rsp, &physical) != 0 ||
        vm_space_translate(g_current_user_space,
                           new_rsp + sizeof(uint64_t) + sizeof(user_signal_frame_t) - 1u,
                           &physical) != 0) {
        thread->exit_signal = USER_SIGSEGV;
        return user_thread_exit(frame, 128u + USER_SIGSEGV, 1);
    }
    uint64_t restorer = action->restorer;
    user_signal_frame_t signal_frame = {0};
    signal_frame.magic = USER_SIG_MAGIC;
    signal_frame.old_mask = thread->suspend_active ? thread->suspend_old_mask : thread->signal_mask;
    signal_frame.altstack_was_active = thread->altstack_active;
    signal_frame.saved = *frame;
    signal_frame.info = delivered_info;
    signal_frame.context.flags = 0;
    signal_frame.context.link = 0;
    signal_frame.context.stack_sp = thread->altstack_sp;
    signal_frame.context.stack_flags = thread->altstack_enabled ?
        (thread->altstack_active ? USER_SS_ONSTACK : 0) : USER_SS_DISABLE;
    signal_frame.context.stack_size = thread->altstack_size;
    signal_frame.context.gregs[0] = frame->r8;
    signal_frame.context.gregs[1] = frame->r9;
    signal_frame.context.gregs[2] = frame->r10;
    signal_frame.context.gregs[3] = frame->r11;
    signal_frame.context.gregs[4] = frame->r12;
    signal_frame.context.gregs[5] = frame->r13;
    signal_frame.context.gregs[6] = frame->r14;
    signal_frame.context.gregs[7] = frame->r15;
    signal_frame.context.gregs[8] = frame->rdi;
    signal_frame.context.gregs[9] = frame->rsi;
    signal_frame.context.gregs[10] = frame->rbp;
    signal_frame.context.gregs[11] = frame->rbx;
    signal_frame.context.gregs[12] = frame->rdx;
    signal_frame.context.gregs[13] = frame->rax;
    signal_frame.context.gregs[14] = frame->rcx;
    signal_frame.context.gregs[15] = frame->rsp;
    signal_frame.context.gregs[16] = frame->rip;
    signal_frame.context.gregs[17] = frame->rflags;
    signal_frame.context.sigmask = signal_frame.old_mask;
    for (unsigned i = 0; i < sizeof(signal_frame.fpu_state); i++)
        signal_frame.fpu_state[i] = thread->fpu_state[i];
    if (vm_space_copy_to_user(g_current_user_space, new_rsp, &restorer,
                              sizeof(restorer)) != 0 ||
        vm_space_copy_to_user(g_current_user_space, new_rsp + sizeof(restorer),
                              &signal_frame, sizeof(signal_frame)) != 0) {
        thread->exit_signal = USER_SIGSEGV;
        return user_thread_exit(frame, 128u + USER_SIGSEGV, 1);
    }
    int use_siginfo = (action->flags & USER_SA_SIGINFO) != 0;
    uint64_t handler_address = action->handler;
    uint64_t action_flags = action->flags;
    if (use_altstack) thread->altstack_active = 1;
    thread->suspend_active = 0;
    thread->signal_mask |= action->mask;
    if (!(action->flags & USER_SA_NODEFER)) thread->signal_mask |= user_signal_bit(signo);
    if (action_flags & USER_SA_RESETHAND) {
        action->handler = USER_SIG_DFL; action->flags = 0;
        action->restorer = 0; action->mask = 0;
    }
    frame->rip = handler_address;
    frame->rsp = new_rsp;
    frame->rdi = signo;
    frame->rsi = use_siginfo ? new_rsp + sizeof(uint64_t) + offsetof(user_signal_frame_t, info) : 0;
    frame->rdx = use_siginfo ? new_rsp + sizeof(uint64_t) + offsetof(user_signal_frame_t, context) : 0;
    frame->rax = 0;
    return 0;
}

static int64_t user_rt_sigreturn(x86_64_trap_frame_t *frame) {
    user_signal_frame_t signal_frame;
    uint64_t address = frame->rsp;
    uint64_t physical;
    if (vm_space_copy_from_user(g_current_user_space, address, &signal_frame,
                                sizeof(signal_frame)) != 0 ||
        signal_frame.magic != USER_SIG_MAGIC) return -POS_EFAULT;
    signal_frame.saved.r8 = signal_frame.context.gregs[0];
    signal_frame.saved.r9 = signal_frame.context.gregs[1];
    signal_frame.saved.r10 = signal_frame.context.gregs[2];
    signal_frame.saved.r11 = signal_frame.context.gregs[3];
    signal_frame.saved.r12 = signal_frame.context.gregs[4];
    signal_frame.saved.r13 = signal_frame.context.gregs[5];
    signal_frame.saved.r14 = signal_frame.context.gregs[6];
    signal_frame.saved.r15 = signal_frame.context.gregs[7];
    signal_frame.saved.rdi = signal_frame.context.gregs[8];
    signal_frame.saved.rsi = signal_frame.context.gregs[9];
    signal_frame.saved.rbp = signal_frame.context.gregs[10];
    signal_frame.saved.rbx = signal_frame.context.gregs[11];
    signal_frame.saved.rdx = signal_frame.context.gregs[12];
    signal_frame.saved.rax = signal_frame.context.gregs[13];
    signal_frame.saved.rcx = signal_frame.context.gregs[14];
    signal_frame.saved.rsp = signal_frame.context.gregs[15];
    signal_frame.saved.rip = signal_frame.context.gregs[16];
    signal_frame.saved.rflags = signal_frame.context.gregs[17];
    signal_frame.old_mask = signal_frame.context.sigmask;
    if (signal_frame.saved.cs != 0x23u || signal_frame.saved.ss != 0x1Bu ||
        signal_frame.saved.rip < VM_USER_BASE ||
        signal_frame.saved.rip >= VM_USER_TOP ||
        signal_frame.saved.rsp <= VM_USER_BASE ||
        signal_frame.saved.rsp > VM_USER_TOP ||
        vm_space_translate(g_current_user_space, signal_frame.saved.rip,
                           &physical) != 0 ||
        vm_space_translate(g_current_user_space, signal_frame.saved.rsp - 1u,
                           &physical) != 0)
        return -POS_EFAULT;
    *frame = signal_frame.saved;
    user_thread_t *thread = &g_user_threads[g_current_thread];
    for (unsigned i = 0; i < sizeof(thread->fpu_state); i++)
        thread->fpu_state[i] = signal_frame.fpu_state[i];
    /* FXRSTOR faults if reserved MXCSR bits are set in a user-edited frame. */
    uint32_t mxcsr = (uint32_t)thread->fpu_state[24] |
                     ((uint32_t)thread->fpu_state[25] << 8) |
                     ((uint32_t)thread->fpu_state[26] << 16) |
                     ((uint32_t)thread->fpu_state[27] << 24);
    mxcsr &= 0x0000ffbfu;
    thread->fpu_state[24] = (uint8_t)mxcsr;
    thread->fpu_state[25] = (uint8_t)(mxcsr >> 8);
    thread->fpu_state[26] = 0;
    thread->fpu_state[27] = 0;
    thread->fpu_state[28] = 0xbf;
    thread->fpu_state[29] = 0xff;
    thread->fpu_state[30] = 0;
    thread->fpu_state[31] = 0;
    uint16_t fcw = (uint16_t)thread->fpu_state[0] |
                   ((uint16_t)thread->fpu_state[1] << 8);
    fcw = (uint16_t)(fcw & 0x1f3fu);
    thread->fpu_state[0] = (uint8_t)fcw;
    thread->fpu_state[1] = (uint8_t)(fcw >> 8);
    /* Do not let a user-edited signal frame restore privileged RFLAGS bits. */
    frame->rflags = (frame->rflags & 0x0000000000240FD5ULL) | 2u;
    user_thread_t *restoring_thread = &g_user_threads[g_current_thread];
    if (signal_frame.context.stack_flags == USER_SS_DISABLE) {
        restoring_thread->altstack_enabled = 0;
        restoring_thread->altstack_sp = 0;
        restoring_thread->altstack_size = 0;
    } else if (signal_frame.context.stack_size >= USER_MINSIGSTKSZ &&
               signal_frame.context.stack_sp >= VM_USER_BASE &&
               signal_frame.context.stack_sp <= VM_USER_TOP &&
               signal_frame.context.stack_size <= VM_USER_TOP - signal_frame.context.stack_sp &&
               user_signal_valid_pointer(signal_frame.context.stack_sp,
                                         (size_t)signal_frame.context.stack_size)) {
        restoring_thread->altstack_enabled = 1;
        restoring_thread->altstack_sp = signal_frame.context.stack_sp;
        restoring_thread->altstack_size = signal_frame.context.stack_size;
    } else if (signal_frame.context.stack_flags != USER_SS_DISABLE) {
        return -POS_EFAULT;
    }
    restoring_thread->signal_mask = signal_frame.old_mask &
        ~(user_signal_bit(USER_SIGKILL) | user_signal_bit(USER_SIGSTOP));
    restoring_thread->altstack_active = (uint8_t)signal_frame.altstack_was_active;
    return 0;
}

static void user_thread_wake(user_thread_t *thread, int64_t result, int restart) {
    if (!thread) return;
    if (thread->wait_restore_mask) {
        thread->signal_mask = thread->wait_saved_signal_mask;
        thread->wait_restore_mask = 0;
    }
    if (restart && thread->frame.rip >= VM_USER_BASE + 2u) {
        thread->frame.rip -= 2u; /* int $0x80 is a two-byte instruction */
        thread->frame.rax = thread->wait_syscall;
    } else {
        thread->frame.rax = (uint64_t)result;
    }
    thread->wait_kind = USER_WAIT_NONE;
    thread->wait_fd = -1;
    thread->wait_pipe_id = 0;
    thread->wait_syscall = 0;
    thread->wait_poll_addr = 0;
    thread->wait_poll_nfds = 0;
    thread->wait_pipe_need = 0;
    thread->waiting_futex = 0;
    thread->futex_deadline_ms = 0;
    thread->futex_bitset = USER_FUTEX_BITSET_MATCH_ANY;
    thread->state = USER_THREAD_RUNNABLE;
}

static int user_thread_block_for_syscall(x86_64_trap_frame_t *frame,
                                         unsigned wait_kind, int fd,
                                         uint64_t deadline_ms) {
    user_thread_t *self = &g_user_threads[g_current_thread];
    self->wait_kind = (uint8_t)wait_kind;
    self->wait_fd = fd;
    self->wait_syscall = (uint32_t)frame->rax;
    self->wait_restart = 1;
    self->futex_deadline_ms = deadline_ms;
    if (user_thread_schedule(frame, 1)) return 1;
    return 0;
}

static int user_thread_find_slot(void) {
    for (unsigned i = 0; i < USER_THREAD_MAX; i++)
        if (g_user_threads[i].state == 0 ||
            g_user_threads[i].state == USER_THREAD_DEAD)
            return (int)i;
    return -1;
}

static int user_thread_has_live(void) {
    for (unsigned i = 0; i < USER_THREAD_MAX; i++)
        if (g_user_threads[i].state == USER_THREAD_RUNNABLE ||
            g_user_threads[i].state == USER_THREAD_WAITING)
            return 1;
    return 0;
}

/* Save the current ring-3 trap frame and switch to the next runnable thread. */
static void user_futex_expire_waiters(void) {
    uint64_t now = hal_time_ms();
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        user_thread_t *t = &g_user_threads[i];
        if (t->state != USER_THREAD_WAITING || !t->futex_deadline_ms ||
            now < t->futex_deadline_ms) continue;
        if (t->wait_kind == USER_WAIT_SLEEP ||
            t->waiting_futex == USER_WAIT_SLEEP_SENTINEL)
            user_thread_wake(t, 0, 0);
        else if (t->wait_kind == USER_WAIT_FUTEX || t->waiting_futex)
            user_thread_wake(t, -POS_ETIMEDOUT, 0);
    }
}

static user_process_t *user_process_by_pid(uint32_t pid) {
    for (unsigned i = 0; i < USER_PROCESS_MAX; ++i)
        if (g_user_processes[i].state != USER_PROCESS_FREE && g_user_processes[i].pid == pid)
            return &g_user_processes[i];
    return NULL;
}
static int user_process_has_live_threads(uint32_t pid) {
    for (unsigned i = 0; i < USER_THREAD_MAX; ++i)
        if (g_user_threads[i].pid == pid &&
            (g_user_threads[i].state == USER_THREAD_RUNNABLE ||
             g_user_threads[i].state == USER_THREAD_WAITING)) return 1;
    return 0;
}
static void user_process_save_memory_state(uint32_t pid) {
    user_process_t *p = user_process_by_pid(pid);
    if (!p) return;
    p->brk_base = g_user_brk_base; p->brk_value = g_user_brk;
    p->mmap_cursor = g_user_mmap_cursor;
    for (unsigned i = 0; i < USER_FD_COUNT; ++i) p->fd_table[i] = g_user_fds[i];
    for (unsigned i = 0; i < 3; ++i) {
        p->stdio_nonblock[i] = g_user_stdio_nonblock[i];
        p->stdio_append[i] = g_user_stdio_append[i];
        p->stdio_cloexec[i] = g_user_stdio_cloexec[i];
        p->stdio_open[i] = g_user_stdio_open[i];
    }
    for (unsigned i = 0; i <= USER_SIGNAL_MAX; ++i) p->signal_actions[i] = g_signal_actions[i];
    for (size_t i = 0; i < sizeof(p->cwd); i++) p->cwd[i] = g_user_cwd[i];
}
static void user_process_load_fds(const user_process_t *p) {
    for (unsigned i = 0; i < USER_FD_COUNT; ++i) g_user_fds[i] = p->fd_table[i];
    for (unsigned i = 0; i < 3; ++i) {
        g_user_stdio_nonblock[i] = p->stdio_nonblock[i];
        g_user_stdio_append[i] = p->stdio_append[i];
        g_user_stdio_cloexec[i] = p->stdio_cloexec[i];
        g_user_stdio_open[i] = p->stdio_open[i];
    }
    for (unsigned i = 0; i <= USER_SIGNAL_MAX; ++i) g_signal_actions[i] = p->signal_actions[i];
    for (size_t i = 0; i < sizeof(g_user_cwd); i++) g_user_cwd[i] = p->cwd[i];
    if (g_user_cwd[0] != '/') { g_user_cwd[0] = '/'; g_user_cwd[1] = '\0'; }
}
static void user_process_close_fds(void) {
    for (unsigned i = 0; i < USER_FD_COUNT; ++i) {
        user_fd_t *fd = &g_user_fds[i];
        if (!fd->used) continue;
        if (fd->pipe_id) {
            unsigned pi = fd->pipe_id - 1u;
            if (pi < USER_PIPE_MAX && g_user_pipes[pi].used) {
                if (fd->pipe_end) { if (g_user_pipes[pi].writers) --g_user_pipes[pi].writers; }
                else { if (g_user_pipes[pi].readers) --g_user_pipes[pi].readers; }
                user_pipe_wake_waiters((unsigned)fd->pipe_id);
                if (!g_user_pipes[pi].readers && !g_user_pipes[pi].writers) g_user_pipes[pi].used = 0;
            }
        } else if (fd->socket_id) {
            user_socket_ref_drop();
        } else {
            user_lock_release_path(fd->path);
            unsigned od = fd->description;
            if (od < USER_FD_COUNT && g_user_open_desc[od].refs && --g_user_open_desc[od].refs == 0)
                g_user_open_desc[od].used = 0;
        }
        fd->used = 0; fd->path[0] = 0;
    }
    for (unsigned i = 0; i < 3; ++i) g_user_stdio_open[i] = 0;
}
static int user_process_activate(uint32_t pid) {
    user_process_t *p = user_process_by_pid(pid);
    if (!p || p->state != USER_PROCESS_LIVE || !p->space) return -1;
    if (g_current_user_space != p->space) {
        if (vm_space_activate(p->space) != 0) return -1;
        g_current_user_space = p->space;
        g_user_brk_base = p->brk_base; g_user_brk = p->brk_value;
        g_user_mmap_cursor = p->mmap_cursor;
        user_process_load_fds(p);
    }
    return 0;
}
static int64_t user_fork(x86_64_trap_frame_t *frame) {
    if (!frame) return -POS_EINVAL;
    int ps = -1;
    for (unsigned i = 1; i < USER_PROCESS_MAX; ++i)
        if (g_user_processes[i].state == USER_PROCESS_FREE) { ps = (int)i; break; }
    int ts = user_thread_find_slot();
    if (ps < 0 || ts < 0) return -POS_EAGAIN;
    uint32_t parent_pid = g_user_threads[g_current_thread].pid;
    user_process_t *parent = user_process_by_pid(parent_pid);
    if (!parent || !parent->space) return -POS_EIO;
    user_process_t *child = &g_user_processes[ps];
    for (size_t i = 0; i < sizeof(*child); ++i) ((uint8_t *)child)[i] = 0;
    if (vm_space_clone(parent->space, &child->owned_space) != 0) return -POS_ENOMEM;
    child->space = &child->owned_space; child->owns_space = 1;
    child->state = USER_PROCESS_LIVE; child->pid = g_next_pid++;
    if (child->pid < 2) child->pid = g_next_pid = 2;
    child->ppid = parent_pid; child->brk_base = g_user_brk_base;
    child->brk_value = g_user_brk; child->mmap_cursor = g_user_mmap_cursor;
    for (unsigned i = 0; i < USER_FD_COUNT; ++i) {
        child->fd_table[i] = g_user_fds[i];
        if (!child->fd_table[i].used) continue;
        if (child->fd_table[i].pipe_id) {
            unsigned pi = child->fd_table[i].pipe_id - 1u;
            if (pi < USER_PIPE_MAX && g_user_pipes[pi].used) {
                if (child->fd_table[i].pipe_end) g_user_pipes[pi].writers++;
                else g_user_pipes[pi].readers++;
            }
        } else if (child->fd_table[i].socket_id) {
            user_socket_ref_add();
        } else {
            unsigned od = child->fd_table[i].description;
            if (od < USER_FD_COUNT && g_user_open_desc[od].used) g_user_open_desc[od].refs++;
        }
    }
    for (unsigned i = 0; i < 3; ++i) {
        child->stdio_nonblock[i] = g_user_stdio_nonblock[i];
        child->stdio_append[i] = g_user_stdio_append[i];
        child->stdio_cloexec[i] = g_user_stdio_cloexec[i];
        child->stdio_open[i] = g_user_stdio_open[i];
    }
    for (unsigned i = 0; i <= USER_SIGNAL_MAX; ++i) child->signal_actions[i] = g_signal_actions[i];
    for (size_t i = 0; i < sizeof(child->cwd); i++) child->cwd[i] = g_user_cwd[i];
    user_thread_t *t = &g_user_threads[ts];
    for (size_t i = 0; i < sizeof(*t); ++i) ((uint8_t *)t)[i] = 0;
    t->state = USER_THREAD_RUNNABLE; t->tid = child->pid; t->pid = child->pid;
    t->fs_base = g_user_threads[g_current_thread].fs_base;
    t->signal_mask = g_user_threads[g_current_thread].signal_mask;
    t->futex_bitset = USER_FUTEX_BITSET_MATCH_ANY; t->wait_fd = -1;
    for (unsigned i = 0; i < sizeof(t->fpu_state); ++i)
        t->fpu_state[i] = g_user_threads[g_current_thread].fpu_state[i];
    t->frame = *frame; t->frame.rax = 0;
    frame->rax = child->pid;
    return child->pid;
}

static int user_thread_schedule(x86_64_trap_frame_t *frame, int block_current) {
    user_futex_expire_waiters();
    user_thread_t *current = &g_user_threads[g_current_thread];
    current->frame = *frame;
    if (block_current && current->state == USER_THREAD_RUNNABLE)
        current->state = USER_THREAD_WAITING;
    unsigned start = (unsigned)g_current_thread;
    for (unsigned step = 1; step <= USER_THREAD_MAX; step++) {
        unsigned candidate = (start + step) % USER_THREAD_MAX;
        if (g_user_threads[candidate].state == USER_THREAD_RUNNABLE) {
            user_process_save_memory_state(current->pid);
            if (user_process_activate(g_user_threads[candidate].pid) != 0) continue;
            g_current_thread = (int)candidate;
            *frame = g_user_threads[candidate].frame;
            x86_64_user_fs_base = g_user_threads[candidate].fs_base;
            x86_64_user_fpu_state = (uint64_t)(uintptr_t)&g_user_threads[candidate].fpu_state[0];
            return 1;
        }
    }
    if (block_current) {
        /* No runnable thread: sleep in the kernel until the PIT expires a
         * timed wait or another kernel event makes a thread runnable. The
         * timer IRQ can safely run on this kernel stack and only updates
         * waiter state; this loop performs the actual context selection. */
        for (;;) {
            __asm__ volatile ("sti; hlt; cli" ::: "memory");
            user_futex_expire_waiters();
            user_waiters_refresh();
            for (unsigned step = 1; step <= USER_THREAD_MAX; step++) {
                unsigned candidate = (start + step) % USER_THREAD_MAX;
                if (g_user_threads[candidate].state == USER_THREAD_RUNNABLE) {
                    user_process_save_memory_state(current->pid);
                    if (user_process_activate(g_user_threads[candidate].pid) != 0) continue;
                    g_current_thread = (int)candidate;
                    *frame = g_user_threads[candidate].frame;
                    x86_64_user_fs_base = g_user_threads[candidate].fs_base;
                    x86_64_user_fpu_state = (uint64_t)(uintptr_t)&g_user_threads[candidate].fpu_state[0];
                    return 1;
                }
            }
        }
    }
    return 0;
}

/* Called by the 100 Hz PIT IRQ stub. EOI is issued even when the kernel,
 * rather than a user thread, was interrupted. Only CPL3 contexts are scheduled. */
void x86_64_timer_interrupt_dispatch(x86_64_trap_frame_t *frame) {
    outb(0x20, 0x20); /* master PIC EOI */
    if (!g_user_active || !g_current_user_space) return;
    user_futex_expire_waiters();
    user_waiters_refresh();
    if (!frame || (frame->cs & 3u) != 3u) return;
    (void)user_thread_schedule(frame, 0);
}

static int64_t user_clone_thread(x86_64_trap_frame_t *frame,
                                 uint64_t flags, uint64_t child_stack,
                                 uint64_t parent_tid, uint64_t tls,
                                 uint64_t child_tid) {
    const uint64_t required = USER_CLONE_VM | USER_CLONE_FS |
                              USER_CLONE_FILES | USER_CLONE_SIGHAND |
                              USER_CLONE_THREAD;
    const uint64_t optional = USER_CLONE_SYSVSEM | USER_CLONE_SETTLS |
                              USER_CLONE_PARENT_SETTID |
                              USER_CLONE_CHILD_CLEARTID |
                              USER_CLONE_CHILD_SETTID;
    if ((flags & required) != required || (flags & ~(required | optional)))
        return -POS_EINVAL;
    if (!child_stack || child_stack < VM_USER_BASE + 8u ||
        child_stack > VM_USER_TOP || (child_stack & 0xFu))
        return -POS_EFAULT;
    uint64_t physical;
    uint64_t probe = 0;
    if (vm_space_translate(g_current_user_space, child_stack - sizeof(probe),
                           &physical) != 0 ||
        vm_space_copy_from_user(g_current_user_space, child_stack - sizeof(probe),
                                &probe, sizeof(probe)) != 0 ||
        vm_space_copy_to_user(g_current_user_space, child_stack - sizeof(probe),
                              &probe, sizeof(probe)) != 0)
        return -POS_EFAULT;
    uint64_t child_fs = g_user_threads[g_current_thread].fs_base;
    if (flags & USER_CLONE_SETTLS) {
        if (!tls || vm_space_translate(g_current_user_space, tls, &physical) != 0)
            return -POS_EFAULT;
        child_fs = tls;
    }
    if (((flags & USER_CLONE_PARENT_SETTID) && !parent_tid) ||
        ((flags & (USER_CLONE_CHILD_SETTID | USER_CLONE_CHILD_CLEARTID)) &&
         !child_tid))
        return -POS_EFAULT;

    int slot = user_thread_find_slot();
    if (slot < 0) return -POS_EAGAIN;
    uint32_t tid = g_next_tid++;
    if (tid < 2) { tid = 2; g_next_tid = 3; }
    user_thread_t *thread = &g_user_threads[slot];
    thread->state = USER_THREAD_RUNNABLE;
    thread->tid = tid;
    thread->pid = g_user_threads[g_current_thread].pid;
    thread->exit_signal = 0;
    thread->fs_base = child_fs;
    thread->robust_list_head = 0;
    thread->robust_list_len = 0;
    for (unsigned i = 0; i < sizeof(thread->fpu_state); i++)
        thread->fpu_state[i] = g_user_threads[g_current_thread].fpu_state[i];
    thread->clear_child_tid = (flags & USER_CLONE_CHILD_CLEARTID) ? child_tid : 0;
    thread->waiting_futex = 0;
    thread->futex_deadline_ms = 0;
    thread->futex_bitset = USER_FUTEX_BITSET_MATCH_ANY;
    thread->signal_mask = g_user_threads[g_current_thread].signal_mask;
    thread->pending_signals = 0;
    thread->synchronous_signals = 0;
    thread->wait_kind = USER_WAIT_NONE;
    thread->wait_restore_mask = 0;
    thread->wait_restart = 0;
    thread->wait_fd = -1;
    thread->wait_pipe_id = 0;
    thread->wait_syscall = 0;
    thread->wait_poll_addr = 0;
    thread->wait_poll_nfds = 0;
    thread->wait_saved_signal_mask = 0;
    thread->wait_pipe_need = 0;
    thread->frame = *frame;
    thread->frame.rax = 0;
    thread->frame.rsp = child_stack;
    if (flags & USER_CLONE_PARENT_SETTID) {
        if (vm_space_copy_to_user(g_current_user_space, parent_tid,
                                  &tid, sizeof(tid)) != 0) {
            thread->state = 0;
            return -POS_EFAULT;
        }
    }
    if (flags & USER_CLONE_CHILD_SETTID) {
        if (vm_space_copy_to_user(g_current_user_space, child_tid,
                                  &tid, sizeof(tid)) != 0) {
            thread->state = 0;
            return -POS_EFAULT;
        }
    }
    frame->rax = tid;
    return tid;
}

static int64_t user_set_tid_address(uint64_t address) {
    if (address) {
        uint64_t physical;
        uint32_t probe;
        if (vm_space_translate(g_current_user_space, address, &physical) != 0 ||
            vm_space_copy_from_user(g_current_user_space, address, &probe,
                                    sizeof(probe)) != 0)
            return -POS_EFAULT;
    }
    g_user_threads[g_current_thread].clear_child_tid = address;
    return g_user_threads[g_current_thread].tid;
}

static int user_futex_read_timeout(uint64_t address, uint64_t operation,
                                   uint64_t *deadline_ms) {
    struct user_timespec ts;
    if (!address) { *deadline_ms = 0; return 0; }
    if (vm_space_copy_from_user(g_current_user_space, address, &ts, sizeof(ts)) != 0)
        return -POS_EFAULT;
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000LL)
        return -POS_EINVAL;
    if ((uint64_t)ts.tv_sec > UINT64_MAX / 1000u) return -POS_EINVAL;
    uint64_t delta = (uint64_t)ts.tv_sec * 1000u +
                     ((uint64_t)ts.tv_nsec + 999999u) / 1000000u;
    if (delta > UINT64_MAX - hal_time_ms()) return -POS_EINVAL;
    uint64_t now = hal_time_ms();
    if ((operation & 0x7fu) == USER_FUTEX_WAIT_BITSET) {
        /* WAIT_BITSET follows Linux's absolute CLOCK_MONOTONIC deadline. */
        *deadline_ms = delta;
    } else {
        *deadline_ms = now + delta;
    }
    return 0;
}

static int32_t user_sign_extend_12(uint32_t value) {
    value &= 0xfffu;
    return (value & 0x800u) ? (int32_t)(value | 0xfffff000u) : (int32_t)value;
}

static int user_futex_wake_matching(uint64_t address, uint64_t count,
                                    uint32_t bitset) {
    uint32_t pid = g_user_threads[g_current_thread].pid;
    uint64_t woken = 0;
    for (unsigned i = 0; i < USER_THREAD_MAX && woken < count; i++) {
        user_thread_t *t = &g_user_threads[i];
        if (t->pid == pid && t->state == USER_THREAD_WAITING &&
            t->wait_kind == USER_WAIT_FUTEX && t->waiting_futex == address &&
            (t->futex_bitset & bitset)) {
            user_thread_wake(t, 0, 0);
            woken++;
        }
    }
    return (int)woken;
}

static int user_futex_wake_op_apply(uint64_t address, uint32_t encoded,
                                    int *compare_result) {
    unsigned op = (encoded >> 28) & 0xfu;
    unsigned cmp = (encoded >> 24) & 0xfu;
    int32_t oparg = user_sign_extend_12(encoded >> 12);
    int32_t cmparg = user_sign_extend_12(encoded);
    if (op & 8u) {
        if (oparg < 0 || oparg > 31) return -POS_EINVAL;
        oparg = (int32_t)(1u << (unsigned)oparg);
        op &= 7u;
    }
    if (cmp > 5u) return -POS_EINVAL;
    if (op != 0u && op != 1u && op != 2u && op != 3u && op != 4u)
        return -POS_EINVAL;
    uint32_t old_value;
    if (vm_space_copy_from_user(g_current_user_space, address, &old_value,
                                sizeof(old_value)) != 0)
        return -POS_EFAULT;
    int32_t signed_old = (int32_t)old_value;
    uint32_t new_value;
    switch (op) {
        case 0: new_value = (uint32_t)oparg; break; /* SET */
        case 1: new_value = old_value + (uint32_t)oparg; break; /* ADD */
        case 2: new_value = old_value | (uint32_t)oparg; break; /* OR */
        case 3: new_value = old_value & ~(uint32_t)oparg; break; /* ANDN */
        case 4: new_value = old_value ^ (uint32_t)oparg; break; /* XOR */
        default: return -POS_EINVAL;
    }
    if (vm_space_copy_to_user(g_current_user_space, address, &new_value,
                              sizeof(new_value)) != 0)
        return -POS_EFAULT;
    switch (cmp) {
        case 0: *compare_result = signed_old == cmparg; break;
        case 1: *compare_result = signed_old != cmparg; break;
        case 2: *compare_result = signed_old < cmparg; break;
        case 3: *compare_result = signed_old <= cmparg; break;
        case 4: *compare_result = signed_old > cmparg; break;
        case 5: *compare_result = signed_old >= cmparg; break;
        default: return -POS_EINVAL;
    }
    return 0;
}

static int64_t user_futex(x86_64_trap_frame_t *frame, uint64_t address,
                          uint64_t operation, uint64_t value,
                          uint64_t timeout_or_requeue, uint64_t address2,
                          uint64_t value3) {
    uint64_t op = operation & 0x7fu;
    uint64_t flags = operation & ~0x7fu;
    if ((flags & ~USER_FUTEX_PRIVATE) ||
        (address & 3u) || address < VM_USER_BASE || address > VM_USER_TOP - 4u)
        return -POS_EINVAL;
    if (op != USER_FUTEX_WAIT && op != USER_FUTEX_WAKE &&
        op != USER_FUTEX_REQUEUE && op != USER_FUTEX_CMP_REQUEUE &&
        op != USER_FUTEX_WAKE_OP &&
        op != USER_FUTEX_WAIT_BITSET && op != USER_FUTEX_WAKE_BITSET)
        return -POS_ENOSYS;

    uint32_t current_value;
    if (vm_space_copy_from_user(g_current_user_space, address, &current_value,
                                sizeof(current_value)) != 0)
        return -POS_EFAULT;
    if (op == USER_FUTEX_WAIT || op == USER_FUTEX_WAIT_BITSET) {
        uint32_t bitset = op == USER_FUTEX_WAIT ? USER_FUTEX_BITSET_MATCH_ANY :
                                                   (uint32_t)value3;
        if (!bitset) return -POS_EINVAL;
        if (current_value != (uint32_t)value) return -POS_EAGAIN;
        uint64_t deadline = 0;
        int timeout_rc = user_futex_read_timeout(timeout_or_requeue, operation,
                                                &deadline);
        if (timeout_rc < 0) return timeout_rc;
        if (deadline && deadline <= hal_time_ms()) return -POS_ETIMEDOUT;
        user_thread_t *self = &g_user_threads[g_current_thread];
        self->waiting_futex = address;
        self->futex_deadline_ms = deadline;
        self->futex_bitset = bitset;
        self->wait_kind = USER_WAIT_FUTEX;
        frame->rax = 0;
        if (!user_thread_schedule(frame, 1)) return -POS_EAGAIN;
        return 1; /* scheduler replaced the active trap frame */
    }

    if (op == USER_FUTEX_WAKE || op == USER_FUTEX_WAKE_BITSET) {
        uint32_t bitset = op == USER_FUTEX_WAKE ? USER_FUTEX_BITSET_MATCH_ANY :
                                                   (uint32_t)value3;
        if (!bitset) return -POS_EINVAL;
        return user_futex_wake_matching(address, value, bitset);
    }

    if (op == USER_FUTEX_WAKE_OP) {
        uint64_t physical2;
        if (!address2 || (address2 & 3u) || address2 < VM_USER_BASE ||
            address2 > VM_USER_TOP - 4u ||
            vm_space_translate(g_current_user_space, address2, &physical2) != 0)
            return -POS_EFAULT;
        int compare_result = 0;
        int rc = user_futex_wake_op_apply(address2, (uint32_t)value3,
                                          &compare_result);
        if (rc < 0) return rc;
        int first = user_futex_wake_matching(address, value,
                                              USER_FUTEX_BITSET_MATCH_ANY);
        int second = compare_result ? user_futex_wake_matching(address2,
            timeout_or_requeue, USER_FUTEX_BITSET_MATCH_ANY) : 0;
        return first + second;
    }

    uint64_t physical2;
    if (!address2 || (address2 & 3u) || address2 < VM_USER_BASE ||
        address2 > VM_USER_TOP - 4u ||
        vm_space_translate(g_current_user_space, address2, &physical2) != 0)
        return -POS_EFAULT;
    if (op == USER_FUTEX_CMP_REQUEUE && current_value != (uint32_t)value3)
        return -POS_EAGAIN;
    uint32_t pid = g_user_threads[g_current_thread].pid;
    uint64_t woken = 0, moved = 0;
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        user_thread_t *t = &g_user_threads[i];
        if (t->pid != pid || t->state != USER_THREAD_WAITING || t->waiting_futex != address)
            continue;
        if (woken < value) {
            user_thread_wake(t, 0, 0);
            woken++;
        } else if (moved < timeout_or_requeue) {
            t->waiting_futex = address2;
            moved++;
        }
    }
    return (int64_t)(woken + moved);
}


static void user_robust_wake_one(uint64_t futex_address) {
    uint32_t pid = g_user_threads[g_current_thread].pid;
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        user_thread_t *waiter = &g_user_threads[i];
        if (waiter->pid == pid && waiter->state == USER_THREAD_WAITING &&
            waiter->wait_kind == USER_WAIT_FUTEX &&
            waiter->waiting_futex == futex_address) {
            user_thread_wake(waiter, 0, 0);
            break;
        }
    }
}

static void user_robust_process_node(user_thread_t *thread, uint64_t node,
                                     int64_t futex_offset) {
    if (!node) return;
    uint64_t futex_address;
    if (futex_offset >= 0) {
        if (node > UINT64_MAX - (uint64_t)futex_offset) return;
        futex_address = node + (uint64_t)futex_offset;
    } else {
        uint64_t magnitude = (uint64_t)(-(futex_offset + 1)) + 1u;
        if (node < magnitude) return;
        futex_address = node - magnitude;
    }
    if ((futex_address & 3u) || futex_address < VM_USER_BASE ||
        futex_address > VM_USER_TOP - sizeof(uint32_t)) return;

    uint32_t word;
    if (vm_space_copy_from_user(g_current_user_space, futex_address,
                                &word, sizeof(word)) != 0) return;
    if ((word & USER_FUTEX_TID_MASK) != (thread->tid & USER_FUTEX_TID_MASK))
        return;

    /* The UP scheduler runs with interrupts disabled during exit, so the
       read/replace pair is atomic with respect to every other user thread. */
    uint32_t replacement = (word & USER_FUTEX_WAITERS) | USER_FUTEX_OWNER_DIED;
    if (vm_space_copy_to_user(g_current_user_space, futex_address,
                              &replacement, sizeof(replacement)) == 0 &&
        (word & USER_FUTEX_WAITERS))
        user_robust_wake_one(futex_address);
}

static void user_robust_list_cleanup(user_thread_t *thread) {
    if (!thread || !thread->robust_list_head ||
        thread->robust_list_len != sizeof(user_robust_list_head_t)) return;
    user_robust_list_head_t head;
    if (vm_space_copy_from_user(g_current_user_space, thread->robust_list_head,
                                &head, sizeof(head)) != 0) return;

    uint64_t sentinel = thread->robust_list_head;
    uint64_t node = head.list.next;
    int pending_seen = 0;
    for (unsigned count = 0; node && node != sentinel &&
         count < USER_ROBUST_LIST_MAX; count++) {
        user_robust_list_t entry;
        if ((node & 7u) || node < VM_USER_BASE ||
            node > VM_USER_TOP - sizeof(entry) ||
            vm_space_copy_from_user(g_current_user_space, node,
                                    &entry, sizeof(entry)) != 0)
            break;
        if (node == head.list_op_pending) pending_seen = 1;
        user_robust_process_node(thread, node, head.futex_offset);
        node = entry.next;
    }
    if (head.list_op_pending && !pending_seen)
        user_robust_process_node(thread, head.list_op_pending, head.futex_offset);
}

static int64_t user_set_robust_list(uint64_t head_address, uint64_t length) {
    if (!head_address || length != sizeof(user_robust_list_head_t) ||
        (head_address & 7u) || head_address < VM_USER_BASE ||
        head_address > VM_USER_TOP - sizeof(user_robust_list_head_t))
        return -POS_EINVAL;
    user_robust_list_head_t head;
    if (vm_space_copy_from_user(g_current_user_space, head_address,
                                &head, sizeof(head)) != 0)
        return -POS_EFAULT;
    user_thread_t *thread = &g_user_threads[g_current_thread];
    thread->robust_list_head = head_address;
    thread->robust_list_len = length;
    return 0;
}

static int64_t user_get_robust_list(uint64_t tid, uint64_t head_out,
                                   uint64_t length_out) {
    if (!tid) tid = g_user_threads[g_current_thread].tid;
    user_thread_t *target = 0;
    for (unsigned i = 0; i < USER_THREAD_MAX; i++) {
        if (g_user_threads[i].pid == g_user_threads[g_current_thread].pid &&
            g_user_threads[i].tid == tid &&
            g_user_threads[i].state != 0 &&
            g_user_threads[i].state != USER_THREAD_DEAD) {
            target = &g_user_threads[i];
            break;
        }
    }
    if (!target) return -POS_ESRCH;
    if (!head_out || !length_out ||
        vm_space_copy_to_user(g_current_user_space, head_out,
                              &target->robust_list_head,
                              sizeof(target->robust_list_head)) != 0 ||
        vm_space_copy_to_user(g_current_user_space, length_out,
                              &target->robust_list_len,
                              sizeof(target->robust_list_len)) != 0)
        return -POS_EFAULT;
    return 0;
}

static int64_t user_arch_prctl(uint64_t code, uint64_t argument) {
    user_thread_t *thread = &g_user_threads[g_current_thread];
    if (code == USER_ARCH_SET_FS) {
        if (argument && (argument < VM_USER_BASE || argument >= VM_USER_TOP))
            return -POS_EFAULT;
        if (argument) {
            uint64_t physical;
            if (vm_space_translate(g_current_user_space, argument, &physical) != 0)
                return -POS_EFAULT;
        }
        thread->fs_base = argument;
        x86_64_user_fs_base = argument;
        return 0;
    }
    if (code == USER_ARCH_GET_FS) {
        return vm_space_copy_to_user(g_current_user_space, argument,
                                     &thread->fs_base,
                                     sizeof(thread->fs_base)) == 0 ? 0 : -POS_EFAULT;
    }
    return -POS_EINVAL;
}

static int user_thread_exit(x86_64_trap_frame_t *frame, uint32_t status,
                            int whole_group) {
    uint32_t pid = g_user_threads[g_current_thread].pid;
    if (whole_group) {
        for (unsigned i = 0; i < USER_THREAD_MAX; ++i) if (g_user_threads[i].pid == pid) {
            if (g_user_threads[i].state == USER_THREAD_RUNNABLE || g_user_threads[i].state == USER_THREAD_WAITING) {
                user_robust_list_cleanup(&g_user_threads[i]);
                if (g_user_threads[i].clear_child_tid) {
                    uint32_t zero = 0;
                    (void)vm_space_copy_to_user(g_current_user_space,
                        g_user_threads[i].clear_child_tid, &zero, sizeof(zero));
                    for (unsigned w = 0; w < USER_THREAD_MAX; ++w)
                        if (g_user_threads[w].pid == pid && g_user_threads[w].state == USER_THREAD_WAITING &&
                            g_user_threads[w].waiting_futex == g_user_threads[i].clear_child_tid)
                            user_thread_wake(&g_user_threads[w], 0, 0);
                }
            }
            g_user_threads[i].state = USER_THREAD_DEAD;
        }
    } else {
        user_thread_t *t = &g_user_threads[g_current_thread];
        user_robust_list_cleanup(t);
        if (t->clear_child_tid) {
            uint32_t zero = 0;
            (void)vm_space_copy_to_user(g_current_user_space, t->clear_child_tid, &zero, sizeof(zero));
            for (unsigned i = 0; i < USER_THREAD_MAX; ++i)
                if (g_user_threads[i].state == USER_THREAD_WAITING &&
                    g_user_threads[i].pid == pid && g_user_threads[i].waiting_futex == t->clear_child_tid)
                    user_thread_wake(&g_user_threads[i], 0, 0);
        }
        t->state = USER_THREAD_DEAD;
    }
    if (!user_process_has_live_threads(pid)) {
        user_process_t *p = user_process_by_pid(pid);
        if (p) {
            user_process_save_memory_state(pid);
            user_process_close_fds();
            user_waiters_refresh();
            user_process_save_memory_state(pid);
            p->state = USER_PROCESS_ZOMBIE; p->exit_status = status & 0xffu;
            p->exit_signal = (uint8_t)g_user_threads[g_current_thread].exit_signal;
            user_process_t *parent_process = user_process_by_pid(p->ppid);
            int notify_chld = parent_process &&
                parent_process->signal_actions[USER_SIGCHLD].handler != USER_SIG_DFL &&
                parent_process->signal_actions[USER_SIGCHLD].handler != USER_SIG_IGN;
            int chld_target = -1;
            for (unsigned i = 0; i < USER_THREAD_MAX; ++i) {
                user_thread_t *parent_thread = &g_user_threads[i];
                if (parent_thread->pid != p->ppid ||
                    (parent_thread->state != USER_THREAD_RUNNABLE &&
                     parent_thread->state != USER_THREAD_WAITING)) continue;
                if (chld_target < 0) chld_target = (int)i;
                if (parent_thread->state == USER_THREAD_WAITING &&
                    parent_thread->wait_kind == USER_WAIT_CHILD)
                    user_thread_wake(parent_thread, 0, 1);
            }
            if (notify_chld && chld_target >= 0) {
                user_thread_t *parent_thread = &g_user_threads[chld_target];
                uint64_t chld_bit = user_signal_bit(USER_SIGCHLD);
                if (!(parent_thread->pending_signals & chld_bit) &&
                    parent_thread->sigqueue_count < USER_SIGQUEUE_MAX) {
                    user_siginfo_t child_info = {0};
                    child_info.signo = USER_SIGCHLD;
                    child_info.code = 1; /* CLD_EXITED */
                    child_info.pid = pid;
                    child_info.status = (int32_t)(status & 0xffu);
                    parent_thread->sigqueue[parent_thread->sigqueue_count++] = child_info;
                }
                parent_thread->pending_signals |= chld_bit;
            }
        }
    }
    if (!user_thread_has_live()) {
        x86_64_user_exit_code = status & 0xffu; g_user_active = 0; user_fds_reset();
        if (vm_space_deactivate() != 0) { hal_console_write("\n[user] cannot restore kernel address space\n"); hal_cpu_halt(); }
        return 1;
    }
    if (!user_thread_schedule(frame, 1)) {
        x86_64_user_exit_code = status & 0xffu; g_user_active = 0; user_fds_reset();
        (void)vm_space_deactivate(); return 1;
    }
    return 0;
}

static void user_print_hex64(uint64_t value) {
    static const char digits[] = "0123456789ABCDEF";
    for (int shift = 60; shift >= 0; shift -= 4)
        hal_console_putc(digits[(value >> shift) & 0xFu]);
}

static int user_fd_index(uint64_t fd) {
    if (fd < USER_FD_FIRST || fd >= USER_FD_FIRST + USER_FD_COUNT)
        return -1;
    int index = (int)(fd - USER_FD_FIRST);
    return g_user_fds[index].used ? index : -1;
}

static void user_fds_reset(void) {
    user_tcp_socket_reset();
    for (unsigned i = 0; i < USER_FD_COUNT; i++) {
        g_user_fds[i].used = 0;
        g_user_fds[i].is_dir = 0; g_user_fds[i].writable = 0; g_user_fds[i].readable = 0; g_user_fds[i].append = 0;
        g_user_fds[i].description = 0;
        g_user_fds[i].socket_id = 0;
        g_user_open_desc[i].used=0; g_user_open_desc[i].refs=0; g_user_open_desc[i].offset=0;
        g_user_fds[i].path[0] = '\0';
    }
    for (unsigned i=0;i<USER_PIPE_MAX;i++) { g_user_pipes[i].used=0; g_user_pipes[i].readers=0; g_user_pipes[i].writers=0; g_user_pipes[i].head=0; g_user_pipes[i].count=0; }
    g_user_stdin_head=0; g_user_stdin_count=0;
    for(unsigned i=0;i<3;i++){g_user_stdio_nonblock[i]=0;g_user_stdio_append[i]=0;g_user_stdio_cloexec[i]=0;g_user_stdio_open[i]=1;}
    for (unsigned i=0;i<USER_FILE_LOCK_MAX;i++) g_user_file_locks[i].used=0;
}

static int user_copy_string(uint64_t address, char *out, size_t capacity) {
    if (!g_current_user_space || !out || capacity == 0 ||
        address < VM_USER_BASE || address > VM_USER_TOP)
        return -POS_EFAULT;

    for (size_t i = 0; i < capacity; i++) {
        char c;
        if (vm_space_copy_from_user(g_current_user_space, address + i, &c, 1) != 0)
            return -POS_EFAULT;
        out[i] = c;
        if (c == '\0') return 0;
        if (address + i == VM_USER_TOP) break;
    }
    out[capacity - 1] = '\0';
    return -POS_EINVAL; /* path/string was not terminated within the limit */
}

static int user_socket_index(uint64_t fd) {
    int idx = user_fd_index(fd);
    return (idx >= 0 && g_user_fds[idx].socket_id == 1u) ? idx : -1;
}

static void user_tcp_socket_reset(void) {
    if (g_user_tcp_socket_connected) tcp_close();
    g_user_tcp_socket_connected = 0;
    g_user_tcp_socket_refs = 0;
}

static void user_socket_ref_add(void) {
    if (g_user_tcp_socket_refs != UINT16_MAX) g_user_tcp_socket_refs++;
}

static void user_socket_ref_drop(void) {
    if (g_user_tcp_socket_refs && --g_user_tcp_socket_refs == 0)
        user_tcp_socket_reset();
}

static int64_t user_socket_create(uint64_t domain, uint64_t type,
                                  uint64_t protocol) {
    uint64_t base_type = type & 0x0fu;
    const uint64_t type_flags = POS_SOCK_NONBLOCK | POS_SOCK_CLOEXEC;
    if (domain != POS_AF_INET) return -POS_EAFNOSUPPORT;
    if (base_type != POS_SOCK_STREAM) return -POS_EPROTONOSUPPORT;
    if (protocol && protocol != POS_IPPROTO_TCP) return -POS_EPROTONOSUPPORT;
    if (type & ~(0x0fu | type_flags)) return -POS_EINVAL;
    if (g_user_tcp_socket_refs) return -POS_EBUSY;

    int idx = user_fd_alloc();
    if (idx < 0) return -POS_EMFILE;
    user_fd_t *entry = &g_user_fds[idx];
    *entry = (user_fd_t){
        .used = 1,
        .writable = 1,
        .readable = 1,
        .nonblock = (type & POS_SOCK_NONBLOCK) != 0,
        .cloexec = (type & POS_SOCK_CLOEXEC) != 0,
        .socket_id = 1
    };
    g_user_tcp_socket_refs = 1;
    g_user_tcp_socket_connected = 0;
    return USER_FD_FIRST + idx;
}

static int64_t user_socket_connect(uint64_t fd, uint64_t user_address,
                                   uint64_t address_length) {
    struct pos_sockaddr_in address;
    int idx = user_socket_index(fd);
    if (idx < 0) return -POS_ENOTSOCK;
    if (address_length < sizeof(address)) return -POS_EINVAL;
    if (!user_range_valid(user_address, sizeof(address))) return -POS_EFAULT;
    if (vm_space_copy_from_user(g_current_user_space, user_address,
                                &address, sizeof(address)) != 0)
        return -POS_EFAULT;
    if (address.sin_family != POS_AF_INET) return -POS_EAFNOSUPPORT;
    if (!address.sin_port) return -POS_EINVAL;
    if (g_user_tcp_socket_connected) return -POS_EISCONN;

    net_abort_clear();
    int result = tcp_connect(address.sin_addr, address.sin_port);
    if (result == TCP_OK) {
        g_user_tcp_socket_connected = 1;
        return 0;
    }
    if (result == TCP_ERR_ARP) return -POS_EHOSTUNREACH;
    if (result == TCP_ERR_TIMEOUT) return -POS_ETIMEDOUT;
    if (result == TCP_ERR_RESET) return -POS_ECONNREFUSED;
    if (result == TCP_ERR_STATE) return -POS_ENOTCONN;
    return -POS_EIO;
}

static int64_t user_socket_send(uint64_t fd, uint64_t user_buffer,
                                uint64_t length, uint64_t flags) {
    int idx = user_socket_index(fd);
    if (idx < 0) return -POS_ENOTSOCK;
    if (!g_user_tcp_socket_connected || !tcp_connected()) return -POS_ENOTCONN;
    if (flags & ~((uint64_t)POS_MSG_DONTWAIT)) return -POS_EINVAL;
    if (length > USER_IO_MAX) return -POS_EMSGSIZE;
    if (!length) return 0;
    if (!user_range_valid(user_buffer, length)) return -POS_EFAULT;
    if ((flags & POS_MSG_DONTWAIT) || g_user_fds[idx].nonblock)
        return -POS_EAGAIN; /* tcp_send is stop-and-wait and currently blocking */
    if (vm_space_copy_from_user(g_current_user_space, user_buffer,
                                g_user_write_buffer, (size_t)length) != 0)
        return -POS_EFAULT;
    int sent = tcp_send(g_user_write_buffer, (size_t)length);
    if (sent >= 0) return sent;
    if (sent == TCP_ERR_TIMEOUT) return -POS_ETIMEDOUT;
    if (sent == TCP_ERR_RESET) return -POS_ECONNRESET;
    if (sent == TCP_ERR_STATE) return -POS_ENOTCONN;
    return -POS_EIO;
}

static int64_t user_socket_recv(uint64_t fd, uint64_t user_buffer,
                                uint64_t length, uint64_t flags) {
    int idx = user_socket_index(fd);
    if (idx < 0) return -POS_ENOTSOCK;
    if (flags & ~((uint64_t)POS_MSG_DONTWAIT)) return -POS_EINVAL;
    if (length > USER_IO_MAX) return -POS_EMSGSIZE;
    if (!length) return 0;
    if (!user_range_valid(user_buffer, length)) return -POS_EFAULT;
    if (!g_user_tcp_socket_connected && !tcp_peer_closed()) return -POS_ENOTCONN;

    int nonblock = ((flags & POS_MSG_DONTWAIT) != 0) || g_user_fds[idx].nonblock;
    if (nonblock) tcp_poll();
    int received = tcp_recv(g_user_write_buffer, (size_t)length,
                            nonblock ? 0 : NET_POLL_LIMIT);
    if (received > 0) {
        if (vm_space_copy_to_user(g_current_user_space, user_buffer,
                                  g_user_write_buffer, (size_t)received) != 0)
            return -POS_EFAULT;
        return received;
    }
    if (received == 0) return 0;
    if (received == TCP_ERR_TIMEOUT) return nonblock ? -POS_EAGAIN : -POS_ETIMEDOUT;
    if (received == TCP_ERR_RESET) return -POS_ECONNRESET;
    if (received == TCP_ERR_STATE) return -POS_ENOTCONN;
    return -POS_EIO;
}

static int64_t user_socket_shutdown(uint64_t fd, uint64_t how) {
    if (user_socket_index(fd) < 0) return -POS_ENOTSOCK;
    if (how != POS_SHUT_RDWR) return -POS_ENOTSUP;
    if (g_user_tcp_socket_connected) tcp_close();
    g_user_tcp_socket_connected = 0;
    return 0;
}

static int64_t user_net_resolve(uint64_t user_host, uint64_t user_ipv4) {
    char host[256];
    uint8_t address[4];
    int rc = user_copy_string(user_host, host, sizeof(host));
    if (rc) return rc;
    if (!user_range_valid(user_ipv4, sizeof(address))) return -POS_EFAULT;
    int result = dns_resolve(host, address);
    if (result != DNS_OK) {
        if (result == DNS_ERR_TIMEOUT) return -POS_ETIMEDOUT;
        if (result == DNS_ERR_NAME) return -POS_EINVAL;
        if (result == DNS_ERR_NXDOMAIN) return -POS_ENOENT;
        if (result == DNS_ERR_NOADDR) return -POS_ENODATA;
        return -POS_EHOSTUNREACH;
    }
    return vm_space_copy_to_user(g_current_user_space, user_ipv4,
                                 address, sizeof(address)) == 0 ? 0 : -POS_EFAULT;
}

static int64_t user_write(uint64_t fd, uint64_t user_buffer, uint64_t length) {
    if (fd != POS_STDOUT_FILENO && fd != POS_STDERR_FILENO) return -POS_EBADF;
    if (!g_user_stdio_open[fd]) return -POS_EBADF;
    if (length > USER_IO_MAX) return -POS_EINVAL;
    if (length && (user_buffer < VM_USER_BASE || user_buffer > VM_USER_TOP ||
                   length - 1u > VM_USER_TOP - user_buffer))
        return -POS_EFAULT;

    uint8_t buffer[128];
    uint64_t done = 0;
    while (done < length) {
        size_t chunk = (size_t)(length - done);
        if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
        if (vm_space_copy_from_user(g_current_user_space, user_buffer + done,
                                    buffer, chunk) != 0)
            return done ? (int64_t)done : -POS_EFAULT;
        for (size_t i = 0; i < chunk; i++)
            hal_console_putc((char)buffer[i]);
        done += chunk;
    }
    return (int64_t)done;
}

static int user_pipe_for_fd(uint64_t fd, user_fd_t **entry, user_pipe_t **pipe) {
    int idx=user_fd_index(fd); if(idx<0) return -POS_EBADF;
    user_fd_t *e=&g_user_fds[idx]; if(!e->pipe_id) return 0;
    unsigned pi=(unsigned)e->pipe_id-1u; if(pi>=USER_PIPE_MAX || !g_user_pipes[pi].used) return -POS_EBADF;
    if (entry) *entry = e;
    if (pipe) *pipe = &g_user_pipes[pi];
    return 1;
}
static void user_pipe_wake_waiters(unsigned pipe_id) {
    if (!pipe_id || pipe_id > USER_PIPE_MAX) return;
    user_pipe_t *p = &g_user_pipes[pipe_id - 1u];
    for (unsigned i = 0; i < USER_THREAD_MAX; ++i) {
        user_thread_t *t = &g_user_threads[i];
        if (t->state != USER_THREAD_WAITING || t->wait_pipe_id != pipe_id) continue;
        int ready = 0;
        if (t->wait_kind == USER_WAIT_PIPE_READ)
            ready = p->count != 0 || p->writers == 0;
        else if (t->wait_kind == USER_WAIT_PIPE_WRITE) {
            uint64_t need = t->wait_pipe_need ? t->wait_pipe_need : 1u;
            ready = p->readers == 0 || USER_PIPE_CAPACITY - p->count >= need;
        }
        if (ready) user_thread_wake(t, 0, 1);
    }
}

static int64_t user_pipe_read(x86_64_trap_frame_t *frame, uint64_t fd,
                              uint64_t ubuf, uint64_t len, int allow_block) {
    user_fd_t *e; user_pipe_t *p;
    int r=user_pipe_for_fd(fd,&e,&p); if(r<=0)return r<0?r:-POS_EBADF;
    if(e->pipe_end) return -POS_EBADF;
    if (!len) return 0;
    if (!user_range_valid(ubuf,len)) return -POS_EFAULT;
    if(!p->count) {
        if(!p->writers) return 0;
        if(e->nonblock || !allow_block || !frame) return -POS_EAGAIN;
        g_user_threads[g_current_thread].wait_pipe_need = 1u;
        g_user_threads[g_current_thread].wait_pipe_id = e->pipe_id;
        if(user_thread_block_for_syscall(frame, USER_WAIT_PIPE_READ, (int)fd, 0))
            return USER_SYSCALL_BLOCKED;
        return -POS_EAGAIN;
    }
    uint8_t tmp[128]; uint64_t done=0;
    while(done<len && p->count){
        size_t n=(size_t)(len-done); if(n>sizeof(tmp))n=sizeof(tmp); if(n>p->count)n=p->count;
        for(size_t i=0;i<n;i++)tmp[i]=p->data[(p->head+i)%USER_PIPE_CAPACITY];
        if(vm_space_copy_to_user(g_current_user_space,ubuf+done,tmp,n))return done?(int64_t)done:-POS_EFAULT;
        p->head=(p->head+(uint32_t)n)%USER_PIPE_CAPACITY;
        p->count-=(uint32_t)n;
        done+=n;
    }
    user_pipe_wake_waiters(e->pipe_id);
    user_waiters_refresh();
    return (int64_t)done;
}

static int64_t user_pipe_write(x86_64_trap_frame_t *frame, uint64_t fd,
                               uint64_t ubuf, uint64_t len, int allow_block) {
    user_fd_t *e; user_pipe_t *p;
    int r=user_pipe_for_fd(fd,&e,&p); if(r<=0)return r<0?r:-POS_EBADF;
    if (!e->pipe_end) return -POS_EBADF;
    if (!len) return 0;
    if (!p->readers) {
        (void)user_signal_queue((unsigned)g_current_thread, USER_SIGPIPE);
        return -POS_EPIPE;
    }
    if(!user_range_valid(ubuf,len))return -POS_EFAULT;
    uint32_t free_space=USER_PIPE_CAPACITY-p->count;
    if (!free_space || (len <= USER_PIPE_BUF && free_space < len)) {
        if(e->nonblock || !allow_block || !frame) return -POS_EAGAIN;
        g_user_threads[g_current_thread].wait_pipe_need =
            (len <= USER_PIPE_BUF) ? len : 1u;
        g_user_threads[g_current_thread].wait_pipe_id = e->pipe_id;
        if(user_thread_block_for_syscall(frame, USER_WAIT_PIPE_WRITE, (int)fd, 0))
            return USER_SYSCALL_BLOCKED;
        return -POS_EAGAIN;
    }
    if (len <= USER_PIPE_BUF) {
        /* PIPE_BUF writes are committed only after the complete user buffer
         * has been copied successfully, so another writer can never observe
         * a partial small write. */
        uint8_t atomic_buf[USER_PIPE_BUF];
        if (vm_space_copy_from_user(g_current_user_space, ubuf, atomic_buf,
                                    (size_t)len) != 0)
            return -POS_EFAULT;
        for (size_t i = 0; i < (size_t)len; i++) {
            uint32_t tail = (p->head + p->count) % USER_PIPE_CAPACITY;
            p->data[tail] = atomic_buf[i];
            p->count++;
        }
        user_pipe_wake_waiters(e->pipe_id);
        user_waiters_refresh();
        return (int64_t)len;
    }
    size_t n=(size_t)len;
    if(n>free_space)n=free_space;
    uint8_t tmp[128];size_t done=0;
    while(done<n){
        size_t k=n-done;if(k>sizeof(tmp))k=sizeof(tmp);
        if(vm_space_copy_from_user(g_current_user_space,ubuf+done,tmp,k))return done?(int64_t)done:-POS_EFAULT;
        for(size_t i=0;i<k;i++){uint32_t tail=(p->head+p->count)%USER_PIPE_CAPACITY;p->data[tail]=tmp[i];p->count++;}
        done+=k;
    }
    user_pipe_wake_waiters(e->pipe_id);
    user_waiters_refresh();
    return (int64_t)done;
}
static int64_t user_pipe2(uint64_t user_pair,uint64_t flags) {
    if(flags & ~(uint64_t)(POS_O_NONBLOCK|POS_O_CLOEXEC))return -POS_EINVAL;
    if(!user_range_valid(user_pair,sizeof(int)*2))return -POS_EFAULT;
    int a=user_fd_alloc(); if(a<0)return -POS_EMFILE; g_user_fds[a].used=1;
    int b=user_fd_alloc(); if(b<0){g_user_fds[a].used=0;return -POS_EMFILE;}
    unsigned pi;for(pi=0;pi<USER_PIPE_MAX && g_user_pipes[pi].used;pi++);if(pi==USER_PIPE_MAX){g_user_fds[a].used=g_user_fds[b].used=0;return -POS_ENFILE;}
    user_pipe_t *p=&g_user_pipes[pi];p->used=1;p->readers=1;p->writers=1;p->head=0;p->count=0;
    user_fd_t *rd=&g_user_fds[a],*wr=&g_user_fds[b];
    *rd=(user_fd_t){.used=1,.readable=1,.pipe_id=(uint8_t)(pi+1),.pipe_end=0,.nonblock=(flags&POS_O_NONBLOCK)!=0,.cloexec=(flags&POS_O_CLOEXEC)!=0};
    *wr=(user_fd_t){.used=1,.writable=1,.pipe_id=(uint8_t)(pi+1),.pipe_end=1,.nonblock=(flags&POS_O_NONBLOCK)!=0,.cloexec=(flags&POS_O_CLOEXEC)!=0};
    int pair[2]={USER_FD_FIRST+a,USER_FD_FIRST+b};if(vm_space_copy_to_user(g_current_user_space,user_pair,pair,sizeof(pair))) {rd->used=wr->used=0;p->used=0;return -POS_EFAULT;}return 0;
}

static int64_t user_read(x86_64_trap_frame_t *frame, uint64_t fd, uint64_t user_buffer, uint64_t length, int allow_block) {
    if (fd <= POS_STDERR_FILENO && !g_user_stdio_open[fd]) return -POS_EBADF;
    if (length > USER_IO_MAX) return -POS_EINVAL;
    if (length && (user_buffer < VM_USER_BASE || user_buffer > VM_USER_TOP ||
                   length - 1u > VM_USER_TOP - user_buffer))
        return -POS_EFAULT;
    if (length == 0) return 0;
    int pipe_rc=(fd>=USER_FD_FIRST)?user_pipe_for_fd(fd,NULL,NULL):0; if(pipe_rc!=0) return user_pipe_read(frame,fd,user_buffer,length,allow_block);
    if (user_socket_index(fd) >= 0)
        return user_socket_recv(fd, user_buffer, length, 0);

    uint8_t buffer[128];
    uint64_t done = 0;

    if (fd == POS_STDIN_FILENO) {
        user_console_input_fill();
        if (!g_user_stdin_count) {
            if (!allow_block || !frame || g_user_stdio_nonblock[POS_STDIN_FILENO]) return -POS_EAGAIN;
            if (user_thread_block_for_syscall(frame, USER_WAIT_STDIN,
                                              POS_STDIN_FILENO, 0))
                return USER_SYSCALL_BLOCKED;
            return -POS_EAGAIN;
        }
        while (done < length && g_user_stdin_count) {
            uint8_t ch = g_user_stdin[g_user_stdin_head];
            g_user_stdin_head=(g_user_stdin_head+1u)%USER_STDIN_CAPACITY;
            g_user_stdin_count--;
            if (vm_space_copy_to_user(g_current_user_space,user_buffer+done,&ch,1))
                return done ? (int64_t)done : -POS_EFAULT;
            done++;
            if (ch=='\n') break;
        }
        user_waiters_refresh();
        return (int64_t)done;
    }

    int index = user_fd_index(fd);
    if (index < 0) return -POS_EBADF;
    user_fd_t *entry = &g_user_fds[index];
    if (entry->is_dir) return -POS_EISDIR;
    if (!entry->readable) return -POS_EBADF;
    while (done < length) {
        size_t chunk = (size_t)(length - done);
        if (chunk > sizeof(buffer)) chunk = sizeof(buffer);
        long got = ramfs_read(entry->path, (size_t)g_user_open_desc[entry->description].offset, buffer, chunk);
        if (got < 0) return done ? (int64_t)done : -POS_EIO;
        if (got == 0) break;
        if (vm_space_copy_to_user(g_current_user_space, user_buffer + done,
                                  buffer, (size_t)got) != 0)
            return done ? (int64_t)done : -POS_EFAULT;
        g_user_open_desc[entry->description].offset += (uint64_t)got;
        done += (uint64_t)got;
        if ((size_t)got < chunk) break;
    }
    return (int64_t)done;
}

static int user_path_join(int dirfd, const char *input, char *out, size_t cap) {
    char base[USER_PATH_MAX];
    if (!input || !input[0]) return -POS_EINVAL;
    if (input[0] == '/') base[0] = '\0';
    else if (dirfd == POS_AT_FDCWD) {
        size_t j = 0;
        while (g_user_cwd[j] && j < sizeof(base) - 1) { base[j] = g_user_cwd[j]; j++; }
        base[j] = '\0';
        if (j == 0) { base[0] = '/'; base[1] = '\0'; }
    } else {
        int idx = user_fd_index((uint64_t)dirfd);
        if (idx < 0) return -POS_EBADF;
        if (!g_user_fds[idx].is_dir) return -POS_ENOTDIR;
        size_t j=0; while (g_user_fds[idx].path[j] && j<sizeof(base)-1) { base[j]=g_user_fds[idx].path[j]; j++; } base[j]=0;
    }
    size_t n=0;
    if (input[0] != '/') { while (base[n] && n<cap-1) { out[n]=base[n]; n++; } }
    if (n==0 || out[n-1]!='/') { if (n+1>=cap) return -POS_ENAMETOOLONG; out[n++]='/'; }
    size_t i = input[0]=='/' ? 1 : 0;
    while (input[i]) {
        size_t b=i; while(input[i] && input[i]!='/') i++; size_t len=i-b;
        if (len==0 || (len==1 && input[b]=='.')) { if(input[i]) i++; continue; }
        if (len==2 && input[b]=='.' && input[b+1]=='.') {
            if (n>1) { if(out[n-1]=='/') n--; while(n>1 && out[n-1]!='/') n--; }
        } else {
            if (n>1 && out[n-1]!='/') { if(n+1>=cap)return -POS_ENAMETOOLONG; out[n++]='/'; }
            if (len > cap-1-n) return -POS_ENAMETOOLONG;
            for(size_t k=0;k<len;k++) out[n++]=input[b+k];
        }
        if(input[i]=='/') i++;
    }
    if(n>1 && out[n-1]=='/') n--;
    out[n]=0;
    return 0;
}

static int user_fd_alloc(void);
static int user_open_desc_alloc(void);
static int user_fill_stat(const ramfs_file_t *file, struct pos_stat *st);

static int user_path_normalize(const char *input, char *out, size_t cap) {
    if (!input || input[0]!='/') return -POS_EINVAL;
    size_t q=1; out[0]='/';
    for(size_t i=0;input[i];) {
        while(input[i]=='/') i++;
        size_t b=i; while(input[i] && input[i]!='/') i++;
        size_t n=i-b; if(!n) break;
        if(n==1 && input[b]=='.') continue;
        if(n==2 && input[b]=='.' && input[b+1]=='.') {
            if(q>1) { if(out[q-1]=='/') q--; while(q>1 && out[q-1]!='/') q--; }
            continue;
        }
        if(q>1 && out[q-1]!='/') { if(q+1>=cap)return -POS_ENAMETOOLONG;out[q++]='/'; }
        if(n>=cap-q)return -POS_ENAMETOOLONG;
        for(size_t k=0;k<n;k++)out[q++]=input[b+k];
    }
    out[q]=0;
    return 0;
}

static int user_resolve_path_depth(const char *input, char *out, size_t cap,
                                   int follow_final, unsigned depth) {
    if(depth>8) return -POS_ELOOP;
    char normalized[RAMFS_MAX_PATH_LEN];
    int rc=user_path_normalize(input,normalized,sizeof(normalized));
    if(rc) return rc;
    if(normalized[1]==0) { out[0]='/';out[1]=0;return 0; }
    char prefix[RAMFS_MAX_PATH_LEN]="/";
    size_t pos=1;
    while(normalized[pos]) {
        size_t b=pos; while(normalized[pos] && normalized[pos]!='/')pos++;
        size_t seglen=pos-b;
        while(normalized[pos]=='/')pos++;
        int has_remainder=normalized[pos]!=0;
        size_t plen=0; while(prefix[plen])plen++;
        if(plen>1) { if(plen+1>=sizeof(prefix))return -POS_ENAMETOOLONG;prefix[plen++]='/'; }
        if(seglen>=sizeof(prefix)-plen)return -POS_ENAMETOOLONG;
        for(size_t k=0;k<seglen;k++)prefix[plen++]=normalized[b+k];
        prefix[plen]=0;
        const ramfs_file_t *component=ramfs_lookup(prefix);
        if(component && component->is_symlink && (has_remainder || follow_final)) {
            char target[RAMFS_MAX_PATH_LEN];
            long got=ramfs_readlink(prefix,target,sizeof(target)-1);
            if(got<0) return got==-1?-POS_ENOENT:-POS_EIO;
            target[got]=0;
            char combined[RAMFS_MAX_PATH_LEN]; size_t n=0;
            if(target[0]=='/') {
                while(target[n] && n<sizeof(combined)-1){combined[n]=target[n];n++;}
            } else {
                size_t parent_len=plen-seglen;
                if(parent_len==0) parent_len=1;
                while(parent_len>1 && prefix[parent_len-1]=='/') parent_len--;
                for(size_t k=0;k<parent_len;k++) { if(n>=sizeof(combined)-1)return -POS_ENAMETOOLONG;combined[n++]=prefix[k]; }
                if(n>1 && combined[n-1]!='/')combined[n++]='/';
                size_t k=0;while(target[k] && n<sizeof(combined)-1)combined[n++]=target[k++];
                if(target[k])return -POS_ENAMETOOLONG;
            }
            if(has_remainder) {
                if(n && combined[n-1]!='/')combined[n++]='/';
                size_t k=pos;while(normalized[k] && n<sizeof(combined)-1)combined[n++]=normalized[k++];
                if(normalized[k])return -POS_ENAMETOOLONG;
            }
            combined[n]=0;
            return user_resolve_path_depth(combined,out,cap,follow_final,depth+1);
        }
        if(has_remainder && component && !component->is_dir) return -POS_ENOTDIR;
        if(!has_remainder) break;
    }
    size_t n=0;while(normalized[n] && n<cap-1){out[n]=normalized[n];n++;}
    if(normalized[n])return -POS_ENAMETOOLONG;
    out[n]=0;
    return 0;
}

static int user_resolve_path(const char *input,char *out,size_t cap,int follow_final) {
    return user_resolve_path_depth(input,out,cap,follow_final,0);
}
static int user_resolve_symlinks(const char *input,char *out,size_t cap) {
    return user_resolve_path(input,out,cap,1);
}

/* ---------------- Filesystem statistics and directory state ---------------- */

/* Fill musl's x86_64 `struct statfs` for the RamFS tree. Inline windows and the
 * persistent cluster pool are reported as one volume. */
static int64_t user_statfs_fill(uint64_t user_buf) {
    uint64_t capacity = 0, used = 0;
    uint32_t free_entries = 0;
    ramfs_usage(&capacity, &used, &free_entries);
    uint32_t disk_free = 0, disk_total = 0;
    ramfs_space(&disk_free, &disk_total);

    uint64_t total = capacity + (uint64_t)disk_total;
    uint64_t freeb = (capacity >= used ? capacity - used : 0u) + (uint64_t)disk_free;

    struct pos_statfs st;
    for (size_t i = 0; i < sizeof(st); i++) ((uint8_t *)&st)[i] = 0;
    st.f_type = POS_STATFS_MAGIC;
    st.f_bsize = VM_PAGE_SIZE;
    st.f_frsize = VM_PAGE_SIZE;
    st.f_blocks = total / VM_PAGE_SIZE;
    st.f_bfree = freeb / VM_PAGE_SIZE;
    st.f_bavail = st.f_bfree;
    st.f_files = RAMFS_MAX_ENTRIES;
    st.f_ffree = free_entries;
    st.f_namelen = RAMFS_MAX_NAME_LEN - 1u;
    st.f_flags = 0;
    return vm_space_copy_to_user(g_current_user_space, user_buf, &st, sizeof(st)) == 0
           ? 0 : -POS_EFAULT;
}

static int64_t user_statfs(uint64_t user_path, uint64_t user_buf) {
    if (!user_buf) return -POS_EFAULT;
    char path[USER_PATH_MAX];
    int rc = user_copy_string(user_path, path, sizeof(path));
    if (rc) return rc;
    rc = user_resolve_symlinks(path, path, sizeof(path));
    if (rc) return rc;
    if (!ramfs_lookup(path)) return -POS_ENOENT;
    return user_statfs_fill(user_buf);
}

static int64_t user_fstatfs(uint64_t fd, uint64_t user_buf) {
    if (!user_buf) return -POS_EFAULT;
    if (fd > POS_STDERR_FILENO) {
        if (user_fd_index(fd) < 0) return -POS_EBADF;
    } else if (!g_user_stdio_open[fd]) {
        return -POS_EBADF;
    }
    return user_statfs_fill(user_buf);
}

static int64_t user_sysinfo(uint64_t user_addr) {
    if (!user_addr) return -POS_EFAULT;
    struct pos_sysinfo si;
    for (size_t i = 0; i < sizeof(si); i++) ((uint8_t *)&si)[i] = 0;
    si.uptime = (int64_t)(hal_time_ms() / 1000u);
    si.totalram = hal_mem_phys_total();
    si.freeram = hal_mem_phys_avail();
    si.mem_unit = 1;
    uint32_t procs = 0;
    for (unsigned i = 0; i < USER_PROCESS_MAX; i++)
        if (g_user_processes[i].state != USER_PROCESS_FREE) procs++;
    si.procs = (uint16_t)procs;
    return vm_space_copy_to_user(g_current_user_space, user_addr, &si, sizeof(si)) == 0
           ? 0 : -POS_EFAULT;
}

static int64_t user_readlinkat(int dirfd, uint64_t user_path, uint64_t user_buf,
                               uint64_t size) {
    char input[USER_PATH_MAX], path[USER_PATH_MAX];
    int rc = user_copy_string(user_path, input, sizeof(input));
    if (rc) return rc;
    rc = user_path_join(dirfd, input, path, sizeof(path));
    if (rc) return rc;
    rc = user_resolve_path(path, path, sizeof(path), 0);
    if (rc) return rc;
    if (size && !user_range_valid(user_buf, size)) return -POS_EFAULT;
    char target[RAMFS_MAX_PATH_LEN];
    size_t cap = (size > sizeof(target)) ? sizeof(target) : (size_t)size;
    long n = ramfs_readlink(path, target, cap);
    if (n == -1) return -POS_ENOENT;
    if (n == -2) return -POS_EINVAL;
    if (n < 0) return -POS_EIO;
    if (n && vm_space_copy_to_user(g_current_user_space, user_buf, target,
                                   (size_t)n) != 0) return -POS_EFAULT;
    return n;
}

static int64_t user_getcwd(uint64_t user_buf, uint64_t size) {
    size_t len = 0;
    while (g_user_cwd[len]) len++;
    if (len + 1u > size) return -POS_ERANGE;
    if (!user_buf || vm_space_copy_to_user(g_current_user_space, user_buf,
                                           g_user_cwd, len + 1u) != 0)
        return -POS_EFAULT;
    return (int64_t)(len + 1u);
}

static int64_t user_chdir(uint64_t user_path) {
    char input[USER_PATH_MAX], path[USER_PATH_MAX];
    int rc = user_copy_string(user_path, input, sizeof(input));
    if (rc) return rc;
    rc = user_path_join(POS_AT_FDCWD, input, path, sizeof(path));
    if (rc) return rc;
    rc = user_resolve_symlinks(path, path, sizeof(path));
    if (rc) return rc;
    const ramfs_file_t *file = ramfs_lookup(path);
    if (!file) return -POS_ENOENT;
    if (!file->is_dir) return -POS_ENOTDIR;
    size_t n = 0;
    while (path[n] && n < sizeof(g_user_cwd) - 1u) { g_user_cwd[n] = path[n]; n++; }
    g_user_cwd[n] = '\0';
    return 0;
}

static int64_t user_fchdir(uint64_t fd) {
    if (fd <= POS_STDERR_FILENO) return -POS_ENOTDIR;
    int idx = user_fd_index(fd);
    if (idx < 0) return -POS_EBADF;
    if (!g_user_fds[idx].is_dir) return -POS_ENOTDIR;
    size_t n = 0;
    while (g_user_fds[idx].path[n] && n < sizeof(g_user_cwd) - 1u) {
        g_user_cwd[n] = g_user_fds[idx].path[n];
        n++;
    }
    g_user_cwd[n] = '\0';
    return 0;
}

static int64_t user_mkdirat(int dirfd, uint64_t user_path, uint64_t mode) {
    (void)mode;
    char input[USER_PATH_MAX], path[USER_PATH_MAX];
    int rc = user_copy_string(user_path, input, sizeof(input));
    if (rc) return rc;
    rc = user_path_join(dirfd, input, path, sizeof(path));
    if (rc) return rc;
    rc = user_resolve_path(path, path, sizeof(path), 0);
    if (rc) return rc;
    if (ramfs_lookup(path)) return -POS_EEXIST;

    /* The parent component must already exist and be a directory. */
    size_t n = 0;
    while (path[n]) n++;
    while (n > 1 && path[n - 1] != '/') n--;
    if (n > 1) n--;
    char parent[USER_PATH_MAX];
    if (n == 0) { parent[0] = '/'; parent[1] = '\0'; }
    else {
        for (size_t i = 0; i < n; i++) parent[i] = path[i];
        parent[n] = '\0';
    }
    const ramfs_file_t *pdir = ramfs_lookup(parent);
    if (!pdir) return -POS_ENOENT;
    if (!pdir->is_dir) return -POS_ENOTDIR;
    return ramfs_mkdir(path) == 0 ? 0 : -POS_ENOSPC;
}

static int64_t user_renameat(int olddirfd, uint64_t old_path,
                             int newdirfd, uint64_t new_path) {
    char oi[USER_PATH_MAX], ni[USER_PATH_MAX];
    char op[USER_PATH_MAX], np[USER_PATH_MAX];
    int rc = user_copy_string(old_path, oi, sizeof(oi));
    if (rc) return rc;
    rc = user_copy_string(new_path, ni, sizeof(ni));
    if (rc) return rc;
    rc = user_path_join(olddirfd, oi, op, sizeof(op));
    if (rc) return rc;
    rc = user_path_join(newdirfd, ni, np, sizeof(np));
    if (rc) return rc;
    rc = user_resolve_path(op, op, sizeof(op), 0);
    if (rc) return rc;
    rc = user_resolve_path(np, np, sizeof(np), 0);
    if (rc) return rc;
    if (!ramfs_lookup(op)) return -POS_ENOENT;
    if (ramfs_lookup(np)) return -POS_EEXIST;
    return ramfs_rename(op, np) == 0 ? 0 : -POS_EIO;
}

static int64_t user_openat(int dirfd, uint64_t user_path, uint64_t flags, uint64_t mode) {
    (void)mode;
    const uint64_t allowed = POS_O_WRONLY|POS_O_RDWR|POS_O_CREAT|POS_O_EXCL|POS_O_TRUNC|POS_O_APPEND|POS_O_DIRECTORY|POS_O_NONBLOCK|POS_O_CLOEXEC;
    if (flags & ~allowed) return -POS_EINVAL;
    unsigned access = (unsigned)(flags & 3u);
    if (access == 3u) return -POS_EINVAL;
    char input[USER_PATH_MAX], path[USER_PATH_MAX];
    int rc=user_copy_string(user_path,input,sizeof(input)); if(rc)return rc;
    rc=user_path_join(dirfd,input,path,sizeof(path)); if(rc)return rc;
    rc=user_resolve_symlinks(path,path,sizeof(path)); if(rc)return rc;
    const ramfs_file_t *file=ramfs_lookup(path);
    if (!file && (flags & POS_O_CREAT)) {
        if (ramfs_touch(path)!=0) return -POS_ENOMEM;
        file=ramfs_lookup(path);
    } else if (file && (flags & POS_O_CREAT) && (flags & POS_O_EXCL)) return -POS_EEXIST;
    if (!file) return -POS_ENOENT;
    if (file->is_dir && !(flags & POS_O_DIRECTORY) && access != POS_O_RDONLY) return -POS_EISDIR;
    if ((flags & POS_O_DIRECTORY) && !file->is_dir) return -POS_ENOTDIR;
    if (!file->is_dir && (flags & POS_O_TRUNC)) {
        if (access == POS_O_RDONLY) return -POS_EACCES;
        if (ramfs_truncate(path,0)!=0) return -POS_EIO;
    }
    int idx=user_fd_alloc(); if(idx<0)return -POS_EMFILE;
    int od=user_open_desc_alloc(); if(od<0)return -POS_EMFILE;
    user_fd_t *fd=&g_user_fds[idx]; size_t n=0;
    while(path[n] && n<sizeof(fd->path)-1){fd->path[n]=path[n];n++;} fd->path[n]=0;
    fd->description=(uint8_t)od; g_user_open_desc[od].offset=(flags & POS_O_APPEND) && !file->is_dir ? file->size : 0;
    fd->nonblock=(flags & POS_O_NONBLOCK)!=0; fd->cloexec=(flags & POS_O_CLOEXEC)!=0; fd->is_dir=file->is_dir; fd->writable=(access!=POS_O_RDONLY); fd->readable=(access!=POS_O_WRONLY); fd->append=(flags & POS_O_APPEND)!=0; fd->used=1;
    return USER_FD_FIRST+idx;
}

static int64_t user_open(uint64_t user_path, uint64_t flags) {
    return user_openat(POS_AT_FDCWD,user_path,flags,0);
}

static int64_t user_write_file(x86_64_trap_frame_t *frame, uint64_t fd, uint64_t user_buffer, uint64_t length, int allow_block) {
    if (length > USER_IO_MAX) return -POS_EINVAL;
    int pipe_rc=user_pipe_for_fd(fd,NULL,NULL); if(pipe_rc!=0) return user_pipe_write(frame,fd,user_buffer,length,allow_block);
    if (user_socket_index(fd) >= 0)
        return user_socket_send(fd, user_buffer, length, 0);
    int idx = user_fd_index(fd);
    if (idx < 0) return -POS_EBADF;
    user_fd_t *d = &g_user_fds[idx];
    if (d->is_dir) return -POS_EISDIR;
    if (!d->writable) return -POS_EBADF;
    const ramfs_file_t *f = ramfs_lookup(d->path);
    if (!f) return -POS_EIO;
    if (d->append) g_user_open_desc[d->description].offset = f->size;
    if (length == 0) return 0;
    if (g_user_open_desc[d->description].offset > RAMFS_MAX_BIG_SIZE || length > RAMFS_MAX_BIG_SIZE - g_user_open_desc[d->description].offset)
        return -POS_EFBIG;
    if (user_buffer < VM_USER_BASE || user_buffer > VM_USER_TOP ||
        length - 1u > VM_USER_TOP - user_buffer) return -POS_EFAULT;
    if (vm_space_copy_from_user(g_current_user_space, user_buffer,
                                g_user_write_buffer, (size_t)length) != 0)
        return -POS_EFAULT;

    long written = ramfs_write_at(d->path, (size_t)g_user_open_desc[d->description].offset,
                                  g_user_write_buffer, (size_t)length);
    if (written == -2) return -POS_ENOSPC;
    if (written < 0) return -POS_EIO;
    g_user_open_desc[d->description].offset += (uint64_t)written;
    return written;
}

struct user_iovec { uint64_t base; uint64_t len; };
static int64_t user_pread(uint64_t fd,uint64_t ubuf,uint64_t len,uint64_t off) {
    if(len>USER_IO_MAX || (len && !user_range_valid(ubuf,len))) return -POS_EFAULT;
    int idx=user_fd_index(fd); if(idx<0) return -POS_EBADF;
    user_fd_t *d=&g_user_fds[idx]; if(d->pipe_id || d->socket_id || fd<=POS_STDERR_FILENO) return -POS_ESPIPE;
    if(d->is_dir) return -POS_EISDIR;
    if(!d->readable) return -POS_EBADF;
    uint8_t tmp[128]; uint64_t done=0;
    while(done<len){size_t n=(size_t)(len-done);if(n>sizeof(tmp))n=sizeof(tmp);long got=ramfs_read(d->path,(size_t)(off+done),tmp,n);if(got<0)return done?(int64_t)done:-POS_EIO;if(!got)break;if(vm_space_copy_to_user(g_current_user_space,ubuf+done,tmp,(size_t)got))return done?(int64_t)done:-POS_EFAULT;done+=(uint64_t)got;if((size_t)got<n)break;}
    return (int64_t)done;
}
static int64_t user_pwrite(uint64_t fd,uint64_t ubuf,uint64_t len,uint64_t off) {
    if(len>USER_IO_MAX || (len && !user_range_valid(ubuf,len))) return -POS_EFAULT;
    int idx=user_fd_index(fd); if(idx<0)return -POS_EBADF;
    user_fd_t *d=&g_user_fds[idx]; if(d->pipe_id || d->socket_id || fd<=POS_STDERR_FILENO)return -POS_ESPIPE;
    if(d->is_dir)return -POS_EISDIR;
    if(!d->writable)return -POS_EBADF;
    if(off>RAMFS_MAX_BIG_SIZE || len>RAMFS_MAX_BIG_SIZE-off)return -POS_EFBIG;
    if(vm_space_copy_from_user(g_current_user_space,ubuf,g_user_write_buffer,(size_t)len))return -POS_EFAULT;
    long n=ramfs_write_at(d->path,(size_t)off,g_user_write_buffer,(size_t)len);
    return n==-2?-POS_ENOSPC:(n<0?-POS_EIO:n);
}
static int64_t user_readv(x86_64_trap_frame_t *frame,uint64_t fd,uint64_t iov_addr,int iovcnt) {
    if(iovcnt<0 || iovcnt>16)return -POS_EINVAL;
    struct user_iovec v[16]; if(iovcnt && vm_space_copy_from_user(g_current_user_space,iov_addr,v,(size_t)iovcnt*sizeof(v[0])))return -POS_EFAULT;
    int64_t total=0; for(int i=0;i<iovcnt;i++){if(v[i].len>USER_IO_MAX || (uint64_t)total+v[i].len>USER_IO_MAX)return -POS_EINVAL;int64_t n=user_read(frame,fd,v[i].base,v[i].len,total==0);if(n==USER_SYSCALL_BLOCKED)return n;if(n<0)return total?total:n;total+=n;if((uint64_t)n<v[i].len)break;}return total;
}
static int64_t user_writev(x86_64_trap_frame_t *frame,uint64_t fd,uint64_t iov_addr,int iovcnt) {
    if(iovcnt<0 || iovcnt>16)return -POS_EINVAL;
    struct user_iovec v[16]; if(iovcnt && vm_space_copy_from_user(g_current_user_space,iov_addr,v,(size_t)iovcnt*sizeof(v[0])))return -POS_EFAULT;
    int64_t total=0; for(int i=0;i<iovcnt;i++){if(v[i].len>USER_IO_MAX || (uint64_t)total+v[i].len>USER_IO_MAX)return -POS_EINVAL;int64_t n=(fd==POS_STDOUT_FILENO||fd==POS_STDERR_FILENO)?user_write(fd,v[i].base,v[i].len):user_write_file(frame,fd,v[i].base,v[i].len,total==0);if(n==USER_SYSCALL_BLOCKED)return n;if(n<0)return total?total:n;total+=n;if((uint64_t)n<v[i].len)break;}return total;
}
static int64_t user_ioctl(uint64_t fd,uint64_t request,uint64_t arg) {
    int idx=-1;
    if(fd>POS_STDERR_FILENO) { idx=user_fd_index(fd); if(idx<0)return -POS_EBADF; }
    else if(!g_user_stdio_open[fd]) return -POS_EBADF;
    if(request==POS_FIOCLEX || request==POS_FIONCLEX) {
        if(idx<0)g_user_stdio_cloexec[fd]=(request==POS_FIOCLEX);
        else g_user_fds[idx].cloexec=(request==POS_FIOCLEX);
        return 0;
    }
    if(request==POS_FIONBIO) {
        int enabled=0;
        if(!arg || !user_range_valid(arg,sizeof(enabled)) ||
           vm_space_copy_from_user(g_current_user_space,arg,&enabled,sizeof(enabled)))
            return -POS_EFAULT;
        if(idx<0)g_user_stdio_nonblock[fd]=enabled!=0;
        else user_set_status_flags((unsigned)idx,enabled!=0,g_user_fds[idx].append);
        user_waiters_refresh();
        return 0;
    }
    if(request==POS_FIONREAD) {
        int available=0;
        if(fd==POS_STDIN_FILENO) {
            user_console_input_fill();
            available=(int)g_user_stdin_count;
        } else if(fd==POS_STDOUT_FILENO || fd==POS_STDERR_FILENO) {
            available=0;
        } else if(g_user_fds[idx].socket_id) {
            tcp_poll();
            available = (int)tcp_pending();
        } else if(g_user_fds[idx].pipe_id) {
            user_pipe_t *pp=&g_user_pipes[g_user_fds[idx].pipe_id-1u];
            available=(int)pp->count;
        } else if(!g_user_fds[idx].is_dir) {
            const ramfs_file_t *f=ramfs_lookup(g_user_fds[idx].path);
            if(!f)return -POS_EIO;
            uint64_t off=g_user_open_desc[g_user_fds[idx].description].offset;
            available=(int)((f->size>off)?(f->size-off>INT32_MAX?INT32_MAX:f->size-off):0);
        }
        return arg && user_range_valid(arg,sizeof(available)) &&
               vm_space_copy_to_user(g_current_user_space,arg,&available,sizeof(available))==0 ?
               0 : -POS_EFAULT;
    }
    if(request==POS_TIOCGWINSZ) {
        if(fd>POS_STDERR_FILENO)return -POS_ENOTTY;
        struct pos_winsize ws; int rows=25,cols=80;
        hal_console_get_size(&rows,&cols);
        if(rows<1) rows=25;
        if(cols<1) cols=80;
        ws.ws_row=(uint16_t)rows;ws.ws_col=(uint16_t)cols;ws.ws_xpixel=0;ws.ws_ypixel=0;
        return arg && user_range_valid(arg,sizeof(ws)) &&
               vm_space_copy_to_user(g_current_user_space,arg,&ws,sizeof(ws))==0 ?
               0 : -POS_EFAULT;
    }
    if(request==POS_TIOCOUTQ) {
        int queued=0;
        if(idx>=0 && g_user_fds[idx].pipe_id) {
            user_pipe_t *pp=&g_user_pipes[g_user_fds[idx].pipe_id-1u];
            queued=g_user_fds[idx].pipe_end?(int)pp->count:0;
        }
        return arg && user_range_valid(arg,sizeof(queued)) &&
               vm_space_copy_to_user(g_current_user_space,arg,&queued,sizeof(queued))==0 ?
               0 : -POS_EFAULT;
    }
    return idx<0 ? -POS_ENOTTY : -POS_ENOTTY;
}

static int64_t user_ftruncate(uint64_t fd, int64_t length) {
    if (length < 0) return -POS_EINVAL;
    if ((uint64_t)length > RAMFS_MAX_BIG_SIZE) return -POS_EFBIG;
    int idx = user_fd_index(fd);
    if (idx < 0) return -POS_EBADF;
    user_fd_t *d = &g_user_fds[idx];
    if (d->socket_id || d->pipe_id) return -POS_ESPIPE;
    if (d->is_dir) return -POS_EISDIR;
    if (!d->writable) return -POS_EBADF;
    int rc = ramfs_truncate(d->path, (size_t)length);
    if (rc == -2) return -POS_ENOSPC;
    if (rc != 0) return -POS_EIO;
    return 0;
}

static int64_t user_getdents(uint64_t fd, uint64_t user_buf, uint64_t count) {
    int idx=user_fd_index(fd);if(idx<0)return -POS_EBADF;
    user_fd_t *d=&g_user_fds[idx];if(!d->is_dir)return -POS_ENOTDIR;
    if(count>USER_IO_MAX)return -POS_EINVAL;
    const ramfs_file_t *items[RAMFS_MAX_ENTRIES];
    size_t total=ramfs_list_dir(d->path,items,RAMFS_MAX_ENTRIES);
    uint8_t out[512]; size_t used=0; uint64_t pos=g_user_open_desc[d->description].offset;
    while(pos<total){const ramfs_file_t *f=items[pos];size_t namelen=0;while(f->name[namelen])namelen++;
        size_t reclen=(size_t)((offsetof(struct pos_dirent64,d_name)+namelen+1+7)&~7u);
        if(reclen>sizeof(out)-used || reclen>count-used) { if (!used) return -POS_EINVAL; break; }
        struct pos_dirent64 *e=(struct pos_dirent64 *)(out+used);e->d_ino=(uint64_t)(pos+1);e->d_off=(int64_t)(pos+1);e->d_reclen=(uint16_t)reclen;e->d_type=f->is_dir?4:8;
        for(size_t k=0;k<=namelen;k++) e->d_name[k]=f->name[k];
        for(size_t k=offsetof(struct pos_dirent64,d_name)+namelen+1;k<reclen;k++) out[used+k]=0;
        used+=reclen;pos++;
    }
    if(!used)return 0;
    if(vm_space_copy_to_user(g_current_user_space,user_buf,out,used)!=0)return -POS_EFAULT;
    g_user_open_desc[d->description].offset=pos;return (int64_t)used;
}

static int64_t user_fstatat(int dirfd,uint64_t user_path,uint64_t stat_addr,uint64_t flags) {
    if(flags & ~POS_AT_SYMLINK_NOFOLLOW)return -POS_EINVAL;
    char input[USER_PATH_MAX],path[USER_PATH_MAX];int rc=user_copy_string(user_path,input,sizeof(input));if(rc)return rc;
    rc=user_path_join(dirfd,input,path,sizeof(path));if(rc)return rc;
    rc=user_resolve_path(path,path,sizeof(path),!(flags & POS_AT_SYMLINK_NOFOLLOW));if(rc)return rc;
    const ramfs_file_t *f=ramfs_lookup(path);if(!f)return -POS_ENOENT;
    return user_fill_stat(f,(struct pos_stat *)(uintptr_t)stat_addr);
}

static int64_t user_readlink(uint64_t user_path,uint64_t user_buf,uint64_t size) {
    char input[USER_PATH_MAX],path[USER_PATH_MAX];int rc=user_copy_string(user_path,input,sizeof(input));if(rc)return rc;
    rc=user_path_join(POS_AT_FDCWD,input,path,sizeof(path));if(rc)return rc;
    rc=user_resolve_path(path,path,sizeof(path),0);if(rc)return rc;
    if(size && !user_range_valid(user_buf,size)) return -POS_EFAULT;
    char target[RAMFS_MAX_PATH_LEN];
    size_t read_cap=(size>sizeof(target))?sizeof(target):(size_t)size;
    long n=ramfs_readlink(path,target,read_cap);
    if(n==-1) return -POS_ENOENT;
    if(n==-2) return -POS_EINVAL;
    if(n<0) return -POS_EIO;
    if(n && vm_space_copy_to_user(g_current_user_space,user_buf,target,(size_t)n)!=0) return -POS_EFAULT;
    return n;
}


static int64_t user_symlinkat(uint64_t target_addr, int dirfd, uint64_t link_addr) {
    char target[RAMFS_MAX_PATH_LEN], input[USER_PATH_MAX], path[USER_PATH_MAX];
    int rc=user_copy_string(target_addr,target,sizeof(target)); if(rc)return rc;
    rc=user_copy_string(link_addr,input,sizeof(input)); if(rc)return rc;
    rc=user_path_join(dirfd,input,path,sizeof(path)); if(rc)return rc;
    rc=user_resolve_path(path,path,sizeof(path),0); if(rc)return rc;
    if(ramfs_lookup(path)) return -POS_EEXIST;
    return ramfs_symlink(target,path)==0 ? 0 : -POS_ENOSPC;
}

static int64_t user_unlinkat(int dirfd,uint64_t user_path,uint64_t flags) {
    if(flags & ~POS_AT_REMOVEDIR)return -POS_EINVAL;
    char input[USER_PATH_MAX],path[USER_PATH_MAX];int rc=user_copy_string(user_path,input,sizeof(input));if(rc)return rc;
    rc=user_path_join(dirfd,input,path,sizeof(path));if(rc)return rc;
    rc=user_resolve_path(path,path,sizeof(path),0);if(rc)return rc;
    const ramfs_file_t *f=ramfs_lookup(path);if(!f)return -POS_ENOENT;
    if((flags & POS_AT_REMOVEDIR) && !f->is_dir)return -POS_ENOTDIR;
    if(!(flags & POS_AT_REMOVEDIR) && f->is_dir)return -POS_EISDIR;
    int r=ramfs_rm(path);return r==-2?-POS_ENOTEMPTY:(r? -POS_EIO:0);
}

static int64_t user_close(uint64_t fd) {
    if(fd<=POS_STDERR_FILENO) {
        if(!g_user_stdio_open[fd]) return -POS_EBADF;
        g_user_stdio_open[fd]=0;
        g_user_stdio_nonblock[fd]=0;
        g_user_stdio_append[fd]=0;
        g_user_stdio_cloexec[fd]=0;
        user_waiters_refresh();
        return 0;
    }
    int index = user_fd_index(fd);
    if (index < 0) return -POS_EBADF;
    int was_socket = g_user_fds[index].socket_id != 0;
    if(was_socket) {
        user_socket_ref_drop();
        g_user_fds[index].socket_id = 0;
    } else if(g_user_fds[index].pipe_id){unsigned pi=g_user_fds[index].pipe_id-1u;if(pi<USER_PIPE_MAX&&g_user_pipes[pi].used){if(g_user_fds[index].pipe_end){if(g_user_pipes[pi].writers)g_user_pipes[pi].writers--;}else{if(g_user_pipes[pi].readers)g_user_pipes[pi].readers--;}user_pipe_wake_waiters((unsigned)g_user_fds[index].pipe_id);if(!g_user_pipes[pi].readers&&!g_user_pipes[pi].writers)g_user_pipes[pi].used=0;}}
    g_user_fds[index].used = 0;
    if(!g_user_fds[index].pipe_id && !was_socket){
        user_lock_release_path(g_user_fds[index].path);
        unsigned od=g_user_fds[index].description;
        if(od<USER_FD_COUNT&&g_user_open_desc[od].refs){if(--g_user_open_desc[od].refs==0)g_user_open_desc[od].used=0;}
    }
    g_user_fds[index].path[0] = '\0';
    user_waiters_refresh();
    return 0;
}

static int64_t user_lseek(uint64_t fd, int64_t offset, uint64_t whence) {
    int index = user_fd_index(fd);
    if (index < 0) return -POS_EBADF;
    user_fd_t *entry = &g_user_fds[index];
    if (entry->socket_id || entry->pipe_id) return -POS_ESPIPE;
    if (entry->is_dir) return -POS_EISDIR;
    const ramfs_file_t *file = ramfs_lookup(entry->path);
    if (!file) return -POS_EIO;
    if (file->is_dir) return -POS_EISDIR;

    uint64_t base_u;
    if (whence == POS_SEEK_SET) base_u = 0;
    else if (whence == POS_SEEK_CUR) base_u = g_user_open_desc[entry->description].offset;
    else if (whence == POS_SEEK_END) base_u = file->size;
    else return -POS_EINVAL;

    if (base_u > (uint64_t)INT64_MAX) return -POS_EINVAL;
    uint64_t target;
    if (offset >= 0) {
        uint64_t add = (uint64_t)offset;
        if (base_u > (uint64_t)INT64_MAX - add) return -POS_EINVAL;
        target = base_u + add;
    } else {
        uint64_t subtract = (uint64_t)(-(offset + 1)) + 1u;
        if (subtract > base_u) return -POS_EINVAL;
        target = base_u - subtract;
    }
    g_user_open_desc[entry->description].offset = target;
    return (int64_t)target;
}

static int64_t user_clock_gettime(uint64_t clock_id, uint64_t user_timespec) {
    struct user_timespec ts;
    if(clock_id==POS_CLOCK_MONOTONIC){uint64_t ms=hal_time_ms();ts.tv_sec=(int64_t)(ms/1000u);ts.tv_nsec=(int64_t)((ms%1000u)*1000000u);}
    else if(clock_id==POS_CLOCK_REALTIME){int y=0,mo=0,d=0,h=0,mi=0,se=0;hal_time_rtc(&y,&mo,&d,&h,&mi,&se);if(y<1970||mo<1||mo>12||d<1||d>31)return -POS_ENODATA;static const int mdays[]={31,28,31,30,31,30,31,31,30,31,30,31};int64_t days=0;for(int yr=1970;yr<y;yr++)days+=((yr%4==0&&yr%100!=0)||yr%400==0)?366:365;for(int m=1;m<mo;m++){days+=mdays[m-1];if(m==2&&((y%4==0&&y%100!=0)||y%400==0))days++;}days+=d-1;ts.tv_sec=days*86400+h*3600+mi*60+se;ts.tv_nsec=0;}
    else return -POS_EINVAL;
    if (vm_space_copy_to_user(g_current_user_space, user_timespec,
                              &ts, sizeof(ts)) != 0)
        return -POS_EFAULT;
    return 0;
}

static int user_range_valid(uint64_t address, uint64_t length);

static int user_fill_stat(const ramfs_file_t *file, struct pos_stat *st) {
    if (!file || !st) return -POS_EFAULT;
    struct pos_stat out;
    for (size_t i = 0; i < sizeof(out); i++) ((uint8_t *)&out)[i] = 0;
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = 0; file->path[i]; i++) { hash ^= (uint8_t)file->path[i]; hash *= 1099511628211ULL; }
    out.st_ino = hash ? hash : 1;
    out.st_mode = file->is_dir ? (0040000u | 0755u) : (file->is_symlink ? (0120000u | 0777u) : (0100000u | 0644u));
    out.st_nlink = file->is_dir ? 2u : 1u;
    out.st_size = file->is_dir ? 0 : (int64_t)file->size;
    out.st_blksize = 4096;
    out.st_blocks = file->is_dir ? 0 : (int64_t)((file->size + 511u) / 512u);
    if (vm_space_copy_to_user(g_current_user_space, (uint64_t)(uintptr_t)st, &out, sizeof(out)) != 0)
        return -POS_EFAULT;
    return 0;
}

static int64_t user_stat_path(uint64_t path_addr, uint64_t stat_addr) {
    char path[USER_PATH_MAX];
    int rc = user_copy_string(path_addr, path, sizeof(path));
    if (rc) return rc;
    rc=user_resolve_symlinks(path,path,sizeof(path)); if(rc)return rc;
    const ramfs_file_t *file = ramfs_lookup(path);
    if (!file) return -POS_ENOENT;
    return user_fill_stat(file, (struct pos_stat *)(uintptr_t)stat_addr);
}

static int64_t user_fstat(uint64_t fd, uint64_t stat_addr) {
    if (fd <= POS_STDERR_FILENO) {
        struct pos_stat st;
        for (size_t i = 0; i < sizeof(st); i++) ((uint8_t *)&st)[i] = 0;
        st.st_mode = 0020000u | 0620u;
        st.st_nlink = 1; st.st_blksize = 1;
        return vm_space_copy_to_user(g_current_user_space, stat_addr, &st, sizeof(st)) == 0 ? 0 : -POS_EFAULT;
    }
    int idx = user_fd_index(fd);
    if (idx < 0) return -POS_EBADF;
    const ramfs_file_t *file = ramfs_lookup(g_user_fds[idx].path);
    return file ? user_fill_stat(file, (struct pos_stat *)(uintptr_t)stat_addr) : -POS_EIO;
}

static int64_t user_access(uint64_t path_addr, uint64_t mode) {
    if (mode & ~(uint64_t)7u) return -POS_EINVAL;
    char path[USER_PATH_MAX];
    int rc = user_copy_string(path_addr, path, sizeof(path));
    if (rc) return rc;
    rc=user_resolve_symlinks(path,path,sizeof(path)); if(rc)return rc;
    const ramfs_file_t *file = ramfs_lookup(path);
    if (!file) return -POS_ENOENT;
    /* RamFS currently has no per-file ownership/permission model. */
    if ((mode & POS_W_OK) != 0) return -POS_EACCES;
    return 0;
}

static int64_t user_uname(uint64_t address) {
    struct pos_utsname u;
    for (size_t z = 0; z < sizeof(u); z++) ((uint8_t *)&u)[z] = 0;
    const char *values[6] = {"proshivkaOS", "localhost", "0.1", "proshivkaOS user ABI", "x86_64", ""};
    char *fields[6] = {u.sysname, u.nodename, u.release, u.version, u.machine, u.domainname};
    for (unsigned f = 0; f < 6; f++) {
        unsigned i = 0; while (values[f][i] && i < 63) { fields[f][i] = values[f][i]; i++; }
        fields[f][i] = 0;
    }
    return vm_space_copy_to_user(g_current_user_space, address, &u, sizeof(u)) == 0 ? 0 : -POS_EFAULT;
}

static int64_t user_gettimeofday(uint64_t tv_addr, uint64_t tz_addr) {
    if (tz_addr) return -POS_ENOTSUP;
    if (!tv_addr) return 0;
    struct { int64_t tv_sec, tv_usec; } tv;
    uint64_t ms = hal_time_ms();
    tv.tv_sec = (int64_t)(ms / 1000u); tv.tv_usec = (int64_t)((ms % 1000u) * 1000u);
    return vm_space_copy_to_user(g_current_user_space, tv_addr, &tv, sizeof(tv)) == 0 ? 0 : -POS_EFAULT;
}

static int64_t user_getrandom(uint64_t address, uint64_t length, uint64_t flags) {
    if (flags != 0 || length > USER_IO_MAX) return -POS_EINVAL;
    if (!length) return 0;
    if (!user_range_valid(address, length)) return -POS_EFAULT;
    uint8_t buffer[128]; uint64_t done = 0;
    while (done < length) {
        size_t n = (size_t)(length - done); if (n > sizeof(buffer)) n = sizeof(buffer);
        if (hal_entropy(buffer, n) != 0) return done ? (int64_t)done : -POS_EIO;
        if (vm_space_copy_to_user(g_current_user_space, address + done, buffer, n) != 0)
            return done ? (int64_t)done : -POS_EFAULT;
        done += n;
    }
    return (int64_t)done;
}

static int user_fd_alloc(void) { for(unsigned i=0;i<USER_FD_COUNT;i++)if(!g_user_fds[i].used)return (int)i;return -1; }
static int user_open_desc_alloc(void) { for(unsigned i=0;i<USER_FD_COUNT;i++)if(!g_user_open_desc[i].used){g_user_open_desc[i].used=1;g_user_open_desc[i].refs=1;g_user_open_desc[i].offset=0;return (int)i;}return -1; }

static int64_t user_dup(uint64_t oldfd, uint64_t requested_newfd, int exact) {
    int old = user_fd_index(oldfd);
    if (old < 0) return -POS_EBADF;
    int target = -1;
    if (exact) {
        if (requested_newfd < USER_FD_FIRST || requested_newfd >= USER_FD_FIRST + USER_FD_COUNT) return -POS_EBADF;
        target = (int)(requested_newfd - USER_FD_FIRST);
        if (target == old) return (int64_t)requested_newfd;
        if (g_user_fds[target].used) { if(g_user_fds[target].pipe_id){unsigned pi=g_user_fds[target].pipe_id-1u;user_pipe_t *p=&g_user_pipes[pi];if(g_user_fds[target].pipe_end){if(p->writers)p->writers--;}else if(p->readers)p->readers--;if(!p->readers&&!p->writers)p->used=0;}else if(g_user_fds[target].socket_id){user_socket_ref_drop();}else{user_lock_release_path(g_user_fds[target].path);unsigned od=g_user_fds[target].description;if(g_user_open_desc[od].refs&&--g_user_open_desc[od].refs==0)g_user_open_desc[od].used=0;}g_user_fds[target].used=0; }
    } else target = user_fd_alloc();
    if (target < 0) return -POS_EMFILE;
    g_user_fds[target] = g_user_fds[old];
    g_user_fds[target].used = 1;
    g_user_fds[target].cloexec = 0;
    if(g_user_fds[target].pipe_id){user_pipe_t *p=&g_user_pipes[g_user_fds[target].pipe_id-1u];if(g_user_fds[target].pipe_end)p->writers++;else p->readers++;}else if(g_user_fds[target].socket_id){user_socket_ref_add();}else g_user_open_desc[g_user_fds[target].description].refs++;
    return USER_FD_FIRST + target;
}

static int user_lock_path_equal(const char *a,const char *b) {
    size_t i=0;while(a[i] && b[i] && a[i]==b[i])i++;
    return a[i]==0 && b[i]==0;
}

static void user_lock_release_path(const char *path) {
    if(!path)return;
    for(unsigned i=0;i<USER_FILE_LOCK_MAX;i++)
        if(g_user_file_locks[i].used && g_user_file_locks[i].owner_pid==g_user_threads[g_current_thread].pid &&
           user_lock_path_equal(g_user_file_locks[i].path,path))
            g_user_file_locks[i].used=0;
}

static int user_lock_conflicts(const char *path,uint64_t start,uint64_t end,
                               int type,uint32_t owner,user_file_lock_t **found) {
    for(unsigned i=0;i<USER_FILE_LOCK_MAX;i++) {
        user_file_lock_t *l=&g_user_file_locks[i];
        if(!l->used || l->owner_pid==owner ||
           !user_lock_path_equal(l->path,path))continue;
        if(l->type==POS_F_RDLCK && type==POS_F_RDLCK)continue;
        if(start<=l->end && l->start<=end) { if(found)*found=l;return 1; }
    }
    return 0;
}

static int64_t user_fcntl_lock(int idx,uint64_t command,uint64_t user_arg) {
    struct pos_flock fl;
    if(!user_arg || !user_range_valid(user_arg,sizeof(fl)) ||
       vm_space_copy_from_user(g_current_user_space,user_arg,&fl,sizeof(fl)))return -POS_EFAULT;
    if(fl.l_type!=POS_F_RDLCK && fl.l_type!=POS_F_WRLCK && fl.l_type!=POS_F_UNLCK)return -POS_EINVAL;
    user_fd_t *d=&g_user_fds[idx];
    if(d->pipe_id || d->is_dir)return -POS_EBADF;
    if(command!=POS_F_GETLK && fl.l_type==POS_F_RDLCK && !d->readable)return -POS_EBADF;
    if(command!=POS_F_GETLK && fl.l_type==POS_F_WRLCK && !d->writable)return -POS_EBADF;
    int64_t base=0;
    const ramfs_file_t *f=ramfs_lookup(d->path);if(!f)return -POS_EIO;
    if(fl.l_whence==POS_SEEK_SET)base=0;
    else if(fl.l_whence==POS_SEEK_CUR) {
        uint64_t off=g_user_open_desc[d->description].offset;if(off>INT64_MAX)return -POS_EINVAL;base=(int64_t)off;
    } else if(fl.l_whence==POS_SEEK_END) {
        if(f->size>INT64_MAX) return -POS_EINVAL;
        base=(int64_t)f->size;
    } else return -POS_EINVAL;
    if((fl.l_start>0 && base>INT64_MAX-fl.l_start) ||
       (fl.l_start<0 && base<INT64_MIN-fl.l_start))return -POS_EINVAL;
    int64_t signed_start=base+fl.l_start;
    if(signed_start<0)return -POS_EINVAL;
    uint64_t start=(uint64_t)signed_start,end;
    if(fl.l_len==0) end=UINT64_MAX;
    else if(fl.l_len>0) {
        if(start>UINT64_MAX-(uint64_t)fl.l_len+1u)return -POS_EINVAL;
        end=start+(uint64_t)fl.l_len-1u;
    } else {
        uint64_t back=(uint64_t)(-(fl.l_len+1))+1u;
        if(back>start)return -POS_EINVAL;
        end=start?start-1u:0; start-=back;
    }
    user_file_lock_t *conflict=NULL;
    if(command==POS_F_GETLK) {
        if(fl.l_type!=POS_F_UNLCK && user_lock_conflicts(d->path,start,end,fl.l_type,g_user_threads[g_current_thread].pid,&conflict)) {
            fl.l_type=conflict->type;fl.l_whence=POS_SEEK_SET;
            fl.l_start=(int64_t)conflict->start;
            fl.l_len=conflict->end==UINT64_MAX?0:(int64_t)(conflict->end-conflict->start+1u);
            fl.l_pid=(int32_t)conflict->owner_pid;
        } else { fl.l_type=POS_F_UNLCK;fl.l_pid=0; }
        return vm_space_copy_to_user(g_current_user_space,user_arg,&fl,sizeof(fl))==0?0:-POS_EFAULT;
    }
    if(fl.l_type!=POS_F_UNLCK && user_lock_conflicts(d->path,start,end,fl.l_type,g_user_threads[g_current_thread].pid,&conflict))
        return -POS_EAGAIN; /* F_SETLKW becomes blocking once process IDs exist */

    int free_slot=-1;
    for(unsigned i=0;i<USER_FILE_LOCK_MAX;i++)if(!g_user_file_locks[i].used){free_slot=(int)i;break;}
    for(unsigned i=0;i<USER_FILE_LOCK_MAX;i++) {
        user_file_lock_t *l=&g_user_file_locks[i];
        if(!l->used || l->owner_pid!=g_user_threads[g_current_thread].pid || !user_lock_path_equal(l->path,d->path))continue;
        if(start>l->end || l->start>end)continue;
        if(start<=l->start && end>=l->end) {
            l->used=0; if(free_slot<0)free_slot=(int)i;
        } else if(start<=l->start) {
            if(end==UINT64_MAX)l->used=0;else l->start=end+1u;
        } else if(end>=l->end) {
            l->end=start-1u;
        } else {
            if(free_slot<0)return -POS_ENOLCK;
            g_user_file_locks[free_slot]=*l;
            g_user_file_locks[free_slot].start=end+1u;
            l->end=start-1u;
            free_slot=-1;
        }
    }
    if(fl.l_type!=POS_F_UNLCK) {
        if(free_slot<0)for(unsigned i=0;i<USER_FILE_LOCK_MAX;i++)if(!g_user_file_locks[i].used){free_slot=(int)i;break;}
        if(free_slot<0)return -POS_ENOLCK;
        user_file_lock_t *l=&g_user_file_locks[free_slot];
        l->used=1;l->type=(uint8_t)fl.l_type;l->owner_pid=g_user_threads[g_current_thread].pid;l->start=start;l->end=end;
        size_t k=0;while(d->path[k] && k<sizeof(l->path)-1){l->path[k]=d->path[k];k++;}l->path[k]=0;
    }
    return 0;
}

static void user_set_status_flags(unsigned idx,int nonblock,int append) {
    user_fd_t *d=&g_user_fds[idx];
    if(d->socket_id) {
        for(unsigned i=0;i<USER_FD_COUNT;i++)
            if(g_user_fds[i].used && g_user_fds[i].socket_id)
                g_user_fds[i].nonblock=(uint8_t)nonblock;
    } else if(d->pipe_id) {
        uint8_t pipe_id=d->pipe_id,pipe_end=d->pipe_end;
        for(unsigned i=0;i<USER_FD_COUNT;i++)
            if(g_user_fds[i].used && g_user_fds[i].pipe_id==pipe_id &&
               g_user_fds[i].pipe_end==pipe_end) {
                g_user_fds[i].nonblock=(uint8_t)nonblock;
                g_user_fds[i].append=(uint8_t)append;
            }
    } else {
        uint8_t description=d->description;
        for(unsigned i=0;i<USER_FD_COUNT;i++)
            if(g_user_fds[i].used && !g_user_fds[i].pipe_id &&
               g_user_fds[i].description==description) {
                g_user_fds[i].nonblock=(uint8_t)nonblock;
                g_user_fds[i].append=(uint8_t)append;
            }
    }
}

static int64_t user_fcntl(uint64_t fd, uint64_t cmd, uint64_t arg) {
    if(fd<=POS_STDERR_FILENO) {
        if(!g_user_stdio_open[fd]) return -POS_EBADF;
        switch(cmd) {
            case POS_F_GETFD: return g_user_stdio_cloexec[fd] ? POS_FD_CLOEXEC : 0;
            case POS_F_SETFD:
                if(arg & ~(uint64_t)POS_FD_CLOEXEC) return -POS_EINVAL;
                g_user_stdio_cloexec[fd]=(arg&POS_FD_CLOEXEC)!=0;
                return 0;
            case POS_F_GETFL:
                return (fd==POS_STDIN_FILENO ? POS_O_RDONLY : POS_O_WRONLY) |
                       (g_user_stdio_append[fd] ? POS_O_APPEND : 0) |
                       (g_user_stdio_nonblock[fd] ? POS_O_NONBLOCK : 0);
            case POS_F_SETFL:
                if(arg & ~(uint64_t)(POS_O_NONBLOCK|POS_O_APPEND)) return -POS_EINVAL;
                g_user_stdio_nonblock[fd]=(arg&POS_O_NONBLOCK)!=0;
                g_user_stdio_append[fd]=(arg&POS_O_APPEND)!=0;
                user_waiters_refresh();
                return 0;
            default: return -POS_EBADF;
        }
    }
    int idx = user_fd_index(fd); if (idx < 0) return -POS_EBADF;
    switch (cmd) {
        case POS_F_DUPFD: case POS_F_DUPFD_CLOEXEC: {
            if (arg >= USER_FD_FIRST + USER_FD_COUNT) return -POS_EINVAL;
            unsigned first = arg <= USER_FD_FIRST ? 0u : (unsigned)(arg-USER_FD_FIRST);
            int target=-1;
            for(unsigned i=first;i<USER_FD_COUNT;i++) if(!g_user_fds[i].used){target=(int)i;break;}
            if(target<0)return -POS_EMFILE;
            g_user_fds[target]=g_user_fds[idx];g_user_fds[target].used=1;
            g_user_fds[target].cloexec=(cmd==POS_F_DUPFD_CLOEXEC);
            if(g_user_fds[target].pipe_id){user_pipe_t *p=&g_user_pipes[g_user_fds[target].pipe_id-1u];if(g_user_fds[target].pipe_end)p->writers++;else p->readers++;}
            else if(g_user_fds[target].socket_id){user_socket_ref_add();}
            else g_user_open_desc[g_user_fds[target].description].refs++;
            return USER_FD_FIRST+target;
        }
        case POS_F_GETFD: return g_user_fds[idx].cloexec ? POS_FD_CLOEXEC : 0;
        case POS_F_SETFD: if(arg & ~(uint64_t)POS_FD_CLOEXEC)return -POS_EINVAL; g_user_fds[idx].cloexec=(arg&POS_FD_CLOEXEC)!=0; return 0;
        case POS_F_GETFL: return (g_user_fds[idx].readable && g_user_fds[idx].writable ? POS_O_RDWR : (g_user_fds[idx].writable ? POS_O_WRONLY : POS_O_RDONLY)) | (g_user_fds[idx].append?POS_O_APPEND:0) | (g_user_fds[idx].nonblock?POS_O_NONBLOCK:0);
        case POS_F_SETFL:
            if(arg & ~(uint64_t)(POS_O_NONBLOCK|POS_O_APPEND))return -POS_EINVAL;
            user_set_status_flags((unsigned)idx,(arg&POS_O_NONBLOCK)!=0,
                                  (arg&POS_O_APPEND)!=0);
            user_waiters_refresh();
            return 0;
        case POS_F_GETLK: case POS_F_SETLK: case POS_F_SETLKW:
            return user_fcntl_lock(idx,cmd,arg);
        default: return -POS_EINVAL;
    }
}

static int user_range_valid(uint64_t address, uint64_t length) {
    if (!length) return address >= VM_USER_BASE && address <= VM_USER_TOP;
    return address >= VM_USER_BASE && address <= VM_USER_TOP &&
           length - 1u <= VM_USER_TOP - address;
}

static int user_range_free(uint64_t base, uint64_t length) {
    for (uint64_t off = 0; off < length; off += VM_PAGE_SIZE) {
        uint64_t physical;
        if (vm_space_translate(g_current_user_space, base + off, &physical) == 0)
            return 0;
    }
    return 1;
}

static int64_t user_brk(uint64_t requested) {
    if (!requested) return (int64_t)g_user_brk;
    if (requested < g_user_brk_base || requested >= USER_BRK_LIMIT)
        return (int64_t)g_user_brk;
    uint64_t old_page = (g_user_brk + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    uint64_t new_page = (requested + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    if (new_page > USER_BRK_LIMIT || new_page < USER_BRK_BASE)
        return (int64_t)g_user_brk;
    if (new_page > old_page) {
        for (uint64_t va = old_page; va < new_page; va += VM_PAGE_SIZE) {
            if (vm_space_map(g_current_user_space, va,
                             VM_PROT_READ | VM_PROT_WRITE, NULL, 0) != 0) {
                while (va > old_page) { va -= VM_PAGE_SIZE; (void)vm_space_unmap(g_current_user_space, va); }
                return (int64_t)g_user_brk;
            }
        }
    } else if (new_page < old_page) {
        for (uint64_t va = new_page; va < old_page; va += VM_PAGE_SIZE)
            (void)vm_space_unmap(g_current_user_space, va);
    }
    g_user_brk = requested;
    return (int64_t)g_user_brk;
}

static int64_t user_mmap(uint64_t hint, uint64_t length, uint64_t prot,
                         uint64_t flags, uint64_t fd, uint64_t offset) {
    uint64_t kind = flags & (USER_MAP_PRIVATE | USER_MAP_SHARED);
    int anonymous = (flags & USER_MAP_ANONYMOUS) != 0;
    if (!length || length > (USER_MMAP_LIMIT - USER_MMAP_BASE) ||
        (prot & ~(uint64_t)7u) || !(prot & 7u) || (kind != USER_MAP_PRIVATE && kind != USER_MAP_SHARED) ||
        (flags & ~(uint64_t)(USER_MAP_PRIVATE|USER_MAP_SHARED|USER_MAP_ANONYMOUS|USER_MAP_FIXED)) ||
        (offset & (VM_PAGE_SIZE-1u))) return -POS_EINVAL;
    if (length > UINT64_MAX - (VM_PAGE_SIZE - 1u)) return -POS_EOVERFLOW;
    uint64_t rounded = (length + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    if (!anonymous) {
        if (offset > UINT64_MAX - rounded) return -POS_EOVERFLOW;
        if (kind == USER_MAP_SHARED) return -POS_ENOTSUP; /* shared file writeback is a later VM backend */
        if (fd < USER_FD_FIRST || fd >= USER_FD_FIRST + USER_FD_COUNT ||
            !g_user_fds[fd-USER_FD_FIRST].used || !g_user_fds[fd-USER_FD_FIRST].readable ||
            g_user_fds[fd-USER_FD_FIRST].pipe_id || g_user_fds[fd-USER_FD_FIRST].socket_id ||
            g_user_fds[fd-USER_FD_FIRST].is_dir)
            return -POS_EBADF;
    } else if (fd != UINT64_MAX && fd != (uint64_t)-1) return -POS_EINVAL;

    uint64_t base = 0;
    if (flags & USER_MAP_FIXED) {
        if (!hint || (hint & (VM_PAGE_SIZE-1u)) || hint < USER_MMAP_BASE ||
            hint > USER_MMAP_LIMIT-rounded || !user_range_free(hint,rounded)) return -POS_EINVAL;
        base = hint;
    } else if (hint && (hint & (VM_PAGE_SIZE - 1u)) == 0 &&
        hint >= USER_MMAP_BASE && hint <= USER_MMAP_LIMIT - rounded &&
        user_range_free(hint, rounded)) base = hint;
    if (!base) {
        uint64_t start = g_user_mmap_cursor;
        if (start < USER_MMAP_BASE || start >= USER_MMAP_LIMIT) start = USER_MMAP_BASE;
        uint64_t candidate = start;
        for (unsigned pass = 0; pass < 2 && !base; pass++) {
            uint64_t limit = pass == 0 ? USER_MMAP_LIMIT : start;
            for (; candidate <= limit && rounded <= limit - candidate; candidate += VM_PAGE_SIZE)
                if (user_range_free(candidate, rounded)) { base = candidate; break; }
            candidate = USER_MMAP_BASE;
        }
    }
    if (!base) return -POS_ENOMEM;
    user_fd_t *file = (!anonymous) ? &g_user_fds[fd-USER_FD_FIRST] : NULL;
    uint8_t page[VM_PAGE_SIZE];
    uint64_t mapped = 0;
    for (; mapped < rounded; mapped += VM_PAGE_SIZE) {
        int rc;
        if (anonymous && kind == USER_MAP_SHARED)
            rc = vm_space_map_shared(g_current_user_space, base+mapped, (uint32_t)prot);
        else {
            size_t bytes = 0;
            for (size_t z=0;z<VM_PAGE_SIZE;z++) page[z]=0;
            if (file) {
                long got = ramfs_read(file->path, (size_t)(offset+mapped), page, VM_PAGE_SIZE);
                if (got < 0) break;
                bytes = (size_t)got;
            }
            rc = vm_space_map(g_current_user_space, base+mapped, (uint32_t)prot,
                              file ? page : NULL, bytes);
        }
        if (rc != 0) break;
    }
    if (mapped != rounded) {
        while (mapped) { mapped -= VM_PAGE_SIZE; (void)vm_space_unmap(g_current_user_space, base + mapped); }
        return -POS_ENOMEM;
    }
    g_user_mmap_cursor = base + rounded;
    if (g_user_mmap_cursor >= USER_MMAP_LIMIT) g_user_mmap_cursor = USER_MMAP_BASE;
    return (int64_t)base;
}

static int64_t user_mremap(uint64_t old_addr, uint64_t old_len, uint64_t new_len, uint64_t flags) {
    if (!old_len || !new_len || (old_addr & (VM_PAGE_SIZE-1u)) ||
        (flags & ~USER_MREMAP_MAYMOVE) || old_len > UINT64_MAX-(VM_PAGE_SIZE-1u) ||
        new_len > UINT64_MAX-(VM_PAGE_SIZE-1u)) return -POS_EINVAL;
    uint64_t old_size=(old_len+VM_PAGE_SIZE-1u)&~(uint64_t)(VM_PAGE_SIZE-1u);
    uint64_t new_size=(new_len+VM_PAGE_SIZE-1u)&~(uint64_t)(VM_PAGE_SIZE-1u);
    if (old_addr<USER_MMAP_BASE || old_addr>USER_MMAP_LIMIT-old_size) return -POS_EINVAL;
    for(uint64_t off=0;off<old_size;off+=VM_PAGE_SIZE){uint64_t pa;if(vm_space_translate(g_current_user_space,old_addr+off,&pa))return -POS_EFAULT;}
    if(new_size==old_size)return (int64_t)old_addr;
    if(new_size<old_size){for(uint64_t off=new_size;off<old_size;off+=VM_PAGE_SIZE)if(vm_space_unmap(g_current_user_space,old_addr+off))return -POS_EIO;return (int64_t)old_addr;}
    if(new_size>USER_MMAP_LIMIT-old_addr || !user_range_free(old_addr+old_size,new_size-old_size)) return -POS_ENOMEM;
    uint32_t old_prot=VM_PROT_READ|VM_PROT_WRITE;
    if(vm_space_get_prot(g_current_user_space,old_addr,&old_prot)!=0) return -POS_EFAULT;
    uint64_t done=old_size;
    for(;done<new_size;done+=VM_PAGE_SIZE) if(vm_space_map(g_current_user_space,old_addr+done,old_prot,NULL,0))break;
    if(done!=new_size){while(done>old_size){done-=VM_PAGE_SIZE;(void)vm_space_unmap(g_current_user_space,old_addr+done);}return -POS_ENOMEM;}
    (void)flags; return (int64_t)old_addr;
}

static int64_t user_munmap(uint64_t address, uint64_t length) {
    if (!length || (address & (VM_PAGE_SIZE - 1u)) ||
        length > UINT64_MAX - (VM_PAGE_SIZE - 1u)) return -POS_EINVAL;
    uint64_t rounded = (length + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    if (!user_range_valid(address, rounded) || address < USER_MMAP_BASE ||
        address + rounded > USER_MMAP_LIMIT) return -POS_EINVAL;
    /* Validate the whole range first: munmap is all-or-nothing for this ABI. */
    for (uint64_t off = 0; off < rounded; off += VM_PAGE_SIZE) {
        uint64_t physical;
        if (vm_space_translate(g_current_user_space, address + off, &physical) != 0)
            return -POS_EINVAL;
    }
    for (uint64_t off = 0; off < rounded; off += VM_PAGE_SIZE)
        if (vm_space_unmap(g_current_user_space, address + off) != 0) return -POS_EIO;
    return 0;
}

static int64_t user_mprotect(uint64_t address, uint64_t length, uint64_t prot) {
    if (!length || (address & (VM_PAGE_SIZE - 1u)) || (prot & ~7u) || !(prot & 7u) ||
        length > UINT64_MAX - (VM_PAGE_SIZE - 1u))
        return -POS_EINVAL;
    uint64_t rounded = (length + VM_PAGE_SIZE - 1u) & ~(uint64_t)(VM_PAGE_SIZE - 1u);
    if (!user_range_valid(address, rounded)) return -POS_EINVAL;
    for (uint64_t off = 0; off < rounded; off += VM_PAGE_SIZE) {
        uint64_t physical;
        if (vm_space_translate(g_current_user_space, address + off, &physical) != 0)
            return -POS_ENOMEM;
    }
    for (uint64_t off = 0; off < rounded; off += VM_PAGE_SIZE)
        if (vm_space_protect(g_current_user_space, address + off, (uint32_t)prot) != 0)
            return -POS_EINVAL;
    return 0;
}

#define USER_EXEC_MAX_ARGS 32u
#define USER_EXEC_STRING_BYTES 32768u
#define USER_EXEC_STRING_MAX 4096u

static int user_copy_cstring(const vm_space_t *space, uint64_t address,
                             char *out, size_t capacity, size_t *used) {
    if (!space || !address || !out || capacity < 1u) return -POS_EFAULT;
    for (size_t i = 0; i < capacity; i++) {
        if (address > UINT64_MAX - i ||
            vm_space_copy_from_user(space, address + i, &out[i], 1u) != 0)
            return -POS_EFAULT;
        if (out[i] == '\0') {
            if (used) *used = i + 1u;
            return 0;
        }
    }
    return -POS_E2BIG;
}

static int user_copy_string_vector(const vm_space_t *space, uint64_t vector,
                                   char **out, unsigned *count,
                                   char *storage, size_t *storage_used) {
    *count = 0;
    if (!vector) return 0;
    for (unsigned i = 0; i <= USER_EXEC_MAX_ARGS; i++) {
        uint64_t user_string = 0;
        if (vector > UINT64_MAX - (uint64_t)i * sizeof(uint64_t) ||
            vm_space_copy_from_user(space,
                vector + (uint64_t)i * sizeof(uint64_t),
                &user_string, sizeof(user_string)) != 0)
            return -POS_EFAULT;
        if (!user_string) return 0;
        if (*storage_used >= USER_EXEC_STRING_BYTES) return -POS_E2BIG;
        size_t remain = USER_EXEC_STRING_BYTES - *storage_used;
        if (remain > USER_EXEC_STRING_MAX) remain = USER_EXEC_STRING_MAX;
        size_t copied = 0;
        int rc = user_copy_cstring(space, user_string,
                                   storage + *storage_used, remain, &copied);
        if (rc) return rc;
        out[i] = storage + *storage_used;
        *storage_used += copied;
        *count = i + 1u;
    }
    return -POS_E2BIG; /* missing terminating NULL */
}

static void user_reset_memory_break(vm_space_t *space) {
    g_user_brk_base = USER_BRK_BASE;
    if (space) {
        for (unsigned i = 0; i < space->user_count; i++) {
            uint64_t va = space->user_vaddr[i];
            if (va < USER_MMAP_BASE && va >= VM_USER_BASE &&
                va <= UINT64_MAX - VM_PAGE_SIZE &&
                va + VM_PAGE_SIZE > g_user_brk_base)
                g_user_brk_base = va + VM_PAGE_SIZE;
        }
        g_user_brk_base = (g_user_brk_base + VM_PAGE_SIZE - 1u) &
                          ~(uint64_t)(VM_PAGE_SIZE - 1u);
    }
    if (g_user_brk_base >= USER_BRK_LIMIT) g_user_brk_base = USER_BRK_BASE;
    g_user_brk = g_user_brk_base;
    g_user_mmap_cursor = USER_MMAP_BASE;
}

static int64_t user_execve(x86_64_trap_frame_t *frame) {
    char path[RAMFS_MAX_PATH_LEN];
    size_t path_len = 0;
    int path_rc = user_copy_cstring(g_current_user_space, frame->rdi,
                                    path, sizeof(path), &path_len);
    (void)path_len;
    if (path_rc) return path_rc == -POS_E2BIG ? -POS_ENAMETOOLONG : path_rc;

    char *storage = (char *)hal_mem_try_alloc(USER_EXEC_STRING_BYTES);
    if (!storage) return -POS_ENOMEM;
    char *argv[USER_EXEC_MAX_ARGS];
    char *envp[USER_EXEC_MAX_ARGS];
    unsigned argc = 0, envc = 0;
    size_t storage_used = 0;
    int rc = user_copy_string_vector(g_current_user_space, frame->rsi,
                                     argv, &argc, storage, &storage_used);
    if (!rc)
        rc = user_copy_string_vector(g_current_user_space, frame->rdx,
                                     envp, &envc, storage, &storage_used);
    if (rc) { hal_mem_free(storage); return rc; }

    path_rc=user_resolve_symlinks(path,path,sizeof(path));
    if(path_rc){hal_mem_free(storage);return path_rc;}
    const ramfs_file_t *file = ramfs_lookup(path);
    if (!file || file->is_dir || file->is_symlink) {
        hal_mem_free(storage);
        return -POS_ENOENT;
    }

    uint32_t exec_pid = g_user_threads[g_current_thread].pid;
    user_process_t *exec_process = user_process_by_pid(exec_pid);
    vm_space_t *old_space = g_current_user_space;
    vm_space_t *new_space;
    if (exec_process && exec_pid != 1) {
        new_space = old_space == &exec_process->owned_space
                  ? &exec_process->exec_space : &exec_process->owned_space;
    } else {
        new_space = old_space == &g_exec_spaces[0]
                  ? &g_exec_spaces[1] : &g_exec_spaces[0];
    }
    uint64_t new_entry = 0, new_stack = 0;
    rc = elf_runtime_prepare_exec(path, (int)argc,
                                  (const char *const *)argv, (int)envc,
                                  (const char *const *)envp, new_space,
                                  &new_entry, &new_stack);
    hal_mem_free(storage);
    if (rc != 0) {
        if (new_space->valid && !new_space->active) vm_space_destroy(new_space);
        return -POS_ENOEXEC;
    }

    if (vm_space_activate(new_space) != 0) {
        vm_space_destroy(new_space);
        return -POS_ENOMEM;
    }
    /* POSIX exec semantics: close descriptors marked FD_CLOEXEC only after
       the new image has been prepared and activated successfully. */
    for (unsigned i=0;i<USER_FD_COUNT;i++)
        if (g_user_fds[i].used && g_user_fds[i].cloexec)
            (void)user_close((uint64_t)(USER_FD_FIRST+i));
    for (unsigned i=0;i<3;i++) {
        if (g_user_stdio_open[i] && g_user_stdio_cloexec[i])
            g_user_stdio_open[i]=0;
        g_user_stdio_cloexec[i]=0;
    }
    /* exec terminates every old thread. Release robust futex ownership while
       the old address-space metadata is still available. */
    int exec_slot = g_current_thread;
    for (unsigned i = 0; i < USER_THREAD_MAX; ++i)
        if (i != (unsigned)exec_slot && g_user_threads[i].pid == exec_pid &&
            (g_user_threads[i].state == USER_THREAD_RUNNABLE || g_user_threads[i].state == USER_THREAD_WAITING)) {
            user_robust_list_cleanup(&g_user_threads[i]);
            g_user_threads[i].state = USER_THREAD_DEAD;
        }
    user_thread_t *self = &g_user_threads[exec_slot];
    user_robust_list_cleanup(self);
    /* The old CR3 is no longer active; release the replaced image now. */
    if (old_space && old_space != new_space) vm_space_destroy(old_space);
    g_current_user_space = new_space;
    if (exec_process) {
        exec_process->space = new_space;
        exec_process->owns_space = (exec_pid != 1);
    }
    for (size_t i = 0; i < sizeof(*self); ++i) ((uint8_t *)self)[i] = 0;
    self->state = USER_THREAD_RUNNABLE; self->pid = exec_pid; self->tid = exec_pid;
    self->wait_fd = -1; self->futex_bitset = USER_FUTEX_BITSET_MATCH_ANY;
    self->fpu_state[0] = 0x7f; self->fpu_state[1] = 0x03;
    self->fpu_state[24] = 0x80; self->fpu_state[25] = 0x1f;
    self->fpu_state[28] = 0xbf; self->fpu_state[29] = 0xff;
    for (unsigned i = 1; i <= USER_SIGNAL_MAX; ++i)
        if (g_signal_actions[i].handler != USER_SIG_IGN) {
            g_signal_actions[i].handler = USER_SIG_DFL;
            g_signal_actions[i].flags = 0; g_signal_actions[i].restorer = 0;
            g_signal_actions[i].mask = 0;
        }
    g_current_thread = exec_slot; g_next_tid = exec_pid + 1u;
    x86_64_user_fpu_state = (uint64_t)(uintptr_t)&self->fpu_state[0];
    self->fs_base = new_space->fs_base;
    x86_64_user_fs_base = new_space->fs_base;
    user_reset_memory_break(new_space);
    if (exec_process) user_process_save_memory_state(exec_pid);

    /* Replace the interrupted user context. int80_entry will restore these
     * registers and IRETQ directly into the new ELF entry point. */
    frame->r15 = frame->r14 = frame->r13 = frame->r12 = 0;
    frame->r11 = frame->r10 = frame->r9 = frame->r8 = 0;
    frame->rbp = frame->rdi = frame->rsi = frame->rdx = 0;
    frame->rcx = frame->rbx = frame->rax = 0;
    frame->rip = new_entry;
    frame->rsp = new_stack;
    frame->rflags = 0x2u;
    return 0;
}


static int64_t user_sleep_common(uint64_t clock_id, uint64_t flags,
                                 uint64_t req_addr, uint64_t rem_addr,
                                 int relative) {
    struct user_timespec req;
    if ((clock_id != POS_CLOCK_MONOTONIC && clock_id != POS_CLOCK_REALTIME) || (flags & ~1u)) return -POS_EINVAL;
    if (!req_addr || vm_space_copy_from_user(g_current_user_space, req_addr,
                                              &req, sizeof(req)) != 0)
        return -POS_EFAULT;
    if (req.tv_sec < 0 || req.tv_nsec < 0 || req.tv_nsec >= 1000000000LL)
        return -POS_EINVAL;
    if ((uint64_t)req.tv_sec > UINT64_MAX / 1000u) return -POS_EINVAL;
    uint64_t delta = (uint64_t)req.tv_sec * 1000u +
                     ((uint64_t)req.tv_nsec + 999999u) / 1000000u;
    uint64_t now = hal_time_ms();
    if (delta > UINT64_MAX - now) return -POS_EINVAL;
    if(clock_id==POS_CLOCK_REALTIME && !relative && (flags&1u)) {
        int y=0,mo=0,d=0,h=0,mi=0,se=0; hal_time_rtc(&y,&mo,&d,&h,&mi,&se);
        if(y<1970||mo<1||mo>12||d<1||d>31)return -POS_ENODATA;
        static const int mdays[]={31,28,31,30,31,30,31,31,30,31,30,31};
        uint64_t days=0; for(int yr=1970;yr<y;yr++)days+=((yr%4==0&&yr%100!=0)||yr%400==0)?366u:365u;
        for(int m=1;m<mo;m++){days+=mdays[m-1];if(m==2&&((y%4==0&&y%100!=0)||y%400==0))days++;}
        days+=(uint64_t)(d-1); uint64_t wall_ms=(days*86400u+(uint64_t)h*3600u+(uint64_t)mi*60u+(uint64_t)se)*1000u;
        if (delta <= wall_ms) return 0;
        delta = now + (delta - wall_ms);
    }
    uint64_t deadline = relative || !(flags & 1u) ? now + delta : delta;
    if (deadline <= now) return 0;
    user_thread_t *self = &g_user_threads[g_current_thread];
    self->waiting_futex = USER_WAIT_SLEEP_SENTINEL;
    self->wait_kind = USER_WAIT_SLEEP;
    self->futex_deadline_ms = deadline;
    self->futex_bitset = USER_FUTEX_BITSET_MATCH_ANY;
    x86_64_trap_frame_t *frame = &self->frame;
    (void)rem_addr; /* remaining time is only meaningful after interruption. */
    frame->rax = 0;
    if (!user_thread_schedule(frame, 1)) return -POS_EAGAIN;
    return 1;
}

static int64_t user_clock_getres(uint64_t clock_id, uint64_t address) {
    if (clock_id != POS_CLOCK_MONOTONIC && clock_id != POS_CLOCK_REALTIME) return -POS_EINVAL;
    if (!address) return 0;
    struct user_timespec res = {0, 10000000}; /* PIT: 100 Hz */
    return vm_space_copy_to_user(g_current_user_space, address, &res,
                                 sizeof(res)) == 0 ? 0 : -POS_EFAULT;
}

static int64_t user_sched_call(uint32_t call, uint64_t pid, uint64_t arg,
                               uint64_t extra) {
    if (pid != 0 && (pid > UINT32_MAX || !user_process_by_pid((uint32_t)pid))) return -POS_ESRCH;
    switch (call) {
        case POS_SYS_SCHED_GETSCHEDULER: return POS_SCHED_OTHER;
        case POS_SYS_SCHED_GETPARAM: {
            struct pos_sched_param p = {0};
            return vm_space_copy_to_user(g_current_user_space, arg, &p,
                                         sizeof(p)) == 0 ? 0 : -POS_EFAULT;
        }
        case POS_SYS_SCHED_SETPARAM: {
            struct pos_sched_param p;
            if (!arg || vm_space_copy_from_user(g_current_user_space, arg,
                                                 &p, sizeof(p)) != 0)
                return -POS_EFAULT;
            return p.sched_priority == 0 ? 0 : -POS_EINVAL;
        }
        case POS_SYS_SCHED_GETAFFINITY: {
            uint64_t mask = 1;
            if (arg < sizeof(mask)) return -POS_EINVAL;
            return vm_space_copy_to_user(g_current_user_space, extra, &mask,
                                         sizeof(mask)) == 0 ? (int64_t)sizeof(mask) : -POS_EFAULT;
        }
        default: return -POS_ENOSYS;
    }
}

static void user_console_input_fill(void) {
    while (g_user_stdin_count < USER_STDIN_CAPACITY) {
        int ch = hal_console_getc();
        if (ch < 0) break;
        if (ch > 255) continue; /* key navigation codes are not byte-stream input */
        uint32_t tail=(g_user_stdin_head+g_user_stdin_count)%USER_STDIN_CAPACITY;
        g_user_stdin[tail]=(uint8_t)ch;
        g_user_stdin_count++;
    }
}

static int64_t user_poll_scan(uint64_t address, uint64_t nfds) {
    if (nfds > USER_FD_COUNT + 3u || (nfds && !address)) return -POS_EINVAL;
    if (nfds && !user_signal_valid_pointer(address, nfds * sizeof(struct pos_pollfd)))
        return -POS_EFAULT;
    struct pos_pollfd fds[USER_FD_COUNT + 3u];
    if (nfds && vm_space_copy_from_user(g_current_user_space,address,fds,
                                        nfds*sizeof(fds[0])) != 0) return -POS_EFAULT;
    user_console_input_fill();
    int ready=0;
    for(uint64_t i=0;i<nfds;i++) {
        fds[i].revents=0;
        int fd=fds[i].fd;
        if(fd<0) continue;
        if(fd<=POS_STDERR_FILENO && !g_user_stdio_open[fd]) {
            fds[i].revents=POS_POLLNVAL;
        } else if(fd==POS_STDIN_FILENO) {
            if(g_user_stdin_count && (fds[i].events&POS_POLLIN)) fds[i].revents|=POS_POLLIN;
        } else if(fd==POS_STDOUT_FILENO || fd==POS_STDERR_FILENO) {
            if(fds[i].events&POS_POLLOUT) fds[i].revents|=POS_POLLOUT;
        } else {
            int idx=user_fd_index((uint64_t)fd);
            if(idx<0) fds[i].revents=POS_POLLNVAL;
            else if(g_user_fds[idx].socket_id) {
                tcp_poll();
                if ((fds[i].events & POS_POLLIN) &&
                    (tcp_pending() || tcp_peer_closed() || !tcp_connected()))
                    fds[i].revents |= POS_POLLIN;
                if ((fds[i].events & POS_POLLOUT) && tcp_connected())
                    fds[i].revents |= POS_POLLOUT;
                if (!tcp_connected() && tcp_peer_closed())
                    fds[i].revents |= POS_POLLHUP;
            }
            else if(g_user_fds[idx].pipe_id) {
                user_fd_t *pe=&g_user_fds[idx];
                user_pipe_t *pp=&g_user_pipes[pe->pipe_id-1u];
                if(!pe->pipe_end) {
                    if((fds[i].events&POS_POLLIN) && (pp->count || !pp->writers))
                        fds[i].revents|=POS_POLLIN;
                    if(!pp->writers) fds[i].revents|=POS_POLLHUP;
                } else {
                    if((fds[i].events&POS_POLLOUT) && pp->readers && pp->count<USER_PIPE_CAPACITY)
                        fds[i].revents|=POS_POLLOUT;
                    if(!pp->readers) fds[i].revents|=POS_POLLERR;
                }
            } else if(g_user_fds[idx].is_dir) {
                if(fds[i].events&POS_POLLIN) fds[i].revents|=POS_POLLIN;
            } else {
                const ramfs_file_t *f=ramfs_lookup(g_user_fds[idx].path);
                if(!f) fds[i].revents=POS_POLLERR;
                else {
                    /* Regular files are ready immediately, including EOF. */
                    if(g_user_fds[idx].readable && (fds[i].events&POS_POLLIN))
                        fds[i].revents|=POS_POLLIN;
                    if(g_user_fds[idx].writable && (fds[i].events&POS_POLLOUT))
                        fds[i].revents|=POS_POLLOUT;
                }
            }
        }
        if(fds[i].revents) ready++;
    }
    if(nfds && vm_space_copy_to_user(g_current_user_space,address,fds,
                                     nfds*sizeof(fds[0]))!=0) return -POS_EFAULT;
    return ready;
}

static int64_t user_poll_common(x86_64_trap_frame_t *frame, uint64_t address,
                                uint64_t nfds, uint64_t deadline_ms,
                                int immediate, uint64_t signal_mask_addr) {
    int64_t ready=user_poll_scan(address,nfds);
    if(ready<0 || ready>0 || immediate) return ready;
    user_thread_t *self=&g_user_threads[g_current_thread];
    uint64_t requested_mask=self->signal_mask;
    if(signal_mask_addr) {
        if(!user_signal_valid_pointer(signal_mask_addr,sizeof(uint64_t)) ||
           vm_space_copy_from_user(g_current_user_space,signal_mask_addr,
                                   &requested_mask,sizeof(requested_mask))!=0)
            return -POS_EFAULT;
        requested_mask &= ~(user_signal_bit(USER_SIGKILL)|user_signal_bit(USER_SIGSTOP));
    }
    if(self->pending_signals & ~requested_mask) return -POS_EINTR;
    if(deadline_ms && deadline_ms<=hal_time_ms()) return 0;
    self->wait_kind=USER_WAIT_POLL;
    self->wait_fd=-1;
    self->wait_syscall=(uint32_t)frame->rax;
    self->wait_restart=0;
    self->wait_poll_addr=address;
    self->wait_poll_nfds=nfds;
    self->futex_deadline_ms=deadline_ms;
    if(signal_mask_addr) {
        self->wait_saved_signal_mask=self->signal_mask;
        self->wait_restore_mask=1;
        self->signal_mask=requested_mask;
    }
    if(user_thread_schedule(frame,1)) return USER_SYSCALL_BLOCKED;
    return -POS_EAGAIN;
}

static int64_t user_wait4(x86_64_trap_frame_t *frame, int32_t wanted,
                          uint64_t status_address, int options,
                          uint64_t rusage_address) {
    if (options & ~USER_WNOHANG) return -POS_EINVAL;
    if (wanted == 0 || wanted < -1) return -POS_ECHILD;
    uint32_t ppid = g_user_threads[g_current_thread].pid;
    user_process_t *zombie = NULL; int has_child = 0;
    for (unsigned i = 1; i < USER_PROCESS_MAX; ++i) {
        user_process_t *p = &g_user_processes[i];
        if (p->state == USER_PROCESS_FREE || p->ppid != ppid) continue;
        if (wanted > 0 && p->pid != (uint32_t)wanted) continue;
        has_child = 1;
        if (p->state == USER_PROCESS_ZOMBIE) { zombie = p; break; }
    }
    if (!has_child) return -POS_ECHILD;
    if (!zombie) {
        if (options & USER_WNOHANG) return 0;
        if (user_thread_block_for_syscall(frame, USER_WAIT_CHILD, -1, 0)) return USER_SYSCALL_BLOCKED;
        return -POS_EAGAIN;
    }
    int status = zombie->exit_signal ? (int)(zombie->exit_signal & 0x7fu) :
                 (int)((zombie->exit_status & 0xffu) << 8);
    if (status_address && vm_space_copy_to_user(g_current_user_space, status_address, &status, sizeof(status)) != 0)
        return -POS_EFAULT;
    if (rusage_address) {
        uint8_t zero_rusage[144] = {0};
        if (vm_space_copy_to_user(g_current_user_space, rusage_address,
                                  zero_rusage, sizeof(zero_rusage)) != 0)
            return -POS_EFAULT;
    }
    uint32_t reaped = zombie->pid;
    if (zombie->owned_space.valid && !zombie->owned_space.active)
        vm_space_destroy(&zombie->owned_space);
    if (zombie->exec_space.valid && !zombie->exec_space.active)
        vm_space_destroy(&zombie->exec_space);
    for (size_t i = 0; i < sizeof(*zombie); ++i) ((uint8_t *)zombie)[i] = 0;
    return reaped;
}

static void user_waiters_refresh(void) {
    if(!g_user_active || !g_current_user_space) return;
    user_console_input_fill();
    /* TCP is polled from the timer while Ring-3 threads are waiting in poll(). */
    if (g_user_tcp_socket_connected) tcp_poll();
    uint64_t now=hal_time_ms();
    uint32_t active_pid = g_user_threads[g_current_thread].pid;
    for(unsigned i=0;i<USER_THREAD_MAX;i++) {
        user_thread_t *t=&g_user_threads[i];
        if(t->state!=USER_THREAD_WAITING) continue;
        if(t->wait_kind==USER_WAIT_POLL && t->futex_deadline_ms && now>=t->futex_deadline_ms) {
            user_thread_wake(t,0,0);
            continue;
        }
        if(t->wait_kind==USER_WAIT_STDIN && g_user_stdin_count) {
            user_thread_wake(t,0,1);
            continue;
        }
        if (t->wait_kind == USER_WAIT_POLL) {
            int64_t r;
            if (t->pid == active_pid) {
                r = user_poll_scan(t->wait_poll_addr, t->wait_poll_nfds);
            } else {
                user_process_t *active_process = user_process_by_pid(active_pid);
                user_process_t *wait_process = user_process_by_pid(t->pid);
                if (!active_process || active_process->state != USER_PROCESS_LIVE ||
                    !wait_process || wait_process->state != USER_PROCESS_LIVE) continue;
                user_process_save_memory_state(active_pid);
                if (user_process_activate(t->pid) != 0) {
                    (void)user_process_activate(active_pid);
                    continue;
                }
                r = user_poll_scan(t->wait_poll_addr, t->wait_poll_nfds);
                user_process_save_memory_state(t->pid);
                if (user_process_activate(active_pid) != 0) {
                    hal_console_write("\n[user] failed to restore process after poll scan\n");
                    hal_cpu_halt();
                }
            }
            if (r < 0) user_thread_wake(t, r, 0);
            else if (r > 0) user_thread_wake(t, r, 0);
            continue;
        }
        if(t->pid != active_pid) continue;
        if(t->wait_kind==USER_WAIT_PIPE_READ || t->wait_kind==USER_WAIT_PIPE_WRITE) {
            int idx=(t->wait_fd>=0)?user_fd_index((uint64_t)t->wait_fd):-1;
            int ready=idx<0;
            if(idx>=0 && g_user_fds[idx].pipe_id) {
                user_pipe_t *pp=&g_user_pipes[g_user_fds[idx].pipe_id-1u];
                if(t->wait_kind==USER_WAIT_PIPE_READ)
                    ready=(pp->count!=0 || pp->writers==0);
                else {
                    uint64_t need=t->wait_pipe_need ? t->wait_pipe_need : 1u;
                    ready=(pp->readers==0 ||
                           USER_PIPE_CAPACITY-pp->count >= need);
                }
            }
            if(ready) user_thread_wake(t,0,1);
        } else if(t->wait_kind==USER_WAIT_STDIN) {
            if(g_user_stdin_count) user_thread_wake(t,0,1);
        }
    }
}

/* Return 0 to IRETQ to user, 1 to abandon user mode and resume the kernel
 * caller. The assembly entry normalizes every frame to this exact layout. */
int x86_64_syscall_dispatch(x86_64_trap_frame_t *frame) {
    if (!frame) hal_cpu_halt();
    if (!g_user_active || !g_current_user_space || (frame->cs & 3u) != 3u) {
        /* Keep the gate well-defined even if ring-0 code executes int 0x80. */
        frame->rax = (uint64_t)-(int64_t)POS_EPERM;
        return 0;
    }

    user_futex_expire_waiters();

    switch ((uint32_t)frame->rax) {
        case POS_SYS_WRITE: {
            int64_t wr = frame->rdi <= POS_STDERR_FILENO ?
                user_write(frame->rdi, frame->rsi, frame->rdx) :
                user_write_file(frame, frame->rdi, frame->rsi, frame->rdx, 1);
            if (wr != USER_SYSCALL_BLOCKED) frame->rax = (uint64_t)wr;
            return 0;
        }

        case POS_SYS_EXIT:
            return user_thread_exit(frame, (uint32_t)frame->rdi, 0);

        case POS_SYS_EXIT_GROUP:
            return user_thread_exit(frame, (uint32_t)frame->rdi, 1);

        case POS_SYS_READ: {
            int64_t rd = user_read(frame, frame->rdi, frame->rsi, frame->rdx, 1);
            if (rd != USER_SYSCALL_BLOCKED) frame->rax = (uint64_t)rd;
            return 0;
        }
        case POS_SYS_PREAD64: frame->rax=(uint64_t)user_pread(frame->rdi,frame->rsi,frame->rdx,frame->r10);return 0;
        case POS_SYS_PWRITE64: frame->rax=(uint64_t)user_pwrite(frame->rdi,frame->rsi,frame->rdx,frame->r10);return 0;
        case POS_SYS_READV: { int64_t r=user_readv(frame,frame->rdi,frame->rsi,(int)frame->rdx);if(r!=USER_SYSCALL_BLOCKED)frame->rax=(uint64_t)r;return 0; }
        case POS_SYS_WRITEV: { int64_t r=user_writev(frame,frame->rdi,frame->rsi,(int)frame->rdx);if(r!=USER_SYSCALL_BLOCKED)frame->rax=(uint64_t)r;return 0; }
        case POS_SYS_IOCTL: frame->rax=(uint64_t)user_ioctl(frame->rdi,frame->rsi,frame->rdx);return 0;

        case POS_SYS_OPEN:
            frame->rax = (uint64_t)user_open(frame->rdi, frame->rsi);
            return 0;

        case POS_SYS_CLOSE:
            frame->rax = (uint64_t)user_close(frame->rdi);
            return 0;

        case POS_SYS_LSEEK:
            frame->rax = (uint64_t)user_lseek(frame->rdi, (int64_t)frame->rsi,
                                               frame->rdx);
            return 0;

        case POS_SYS_GETPID:
            frame->rax = g_user_threads[g_current_thread].pid;
            return 0;

        case POS_SYS_GETTID:
            frame->rax = g_user_threads[g_current_thread].tid;
            return 0;

        case POS_SYS_FORK:
            frame->rax = (uint64_t)user_fork(frame);
            return 0;

        case POS_SYS_SET_TID_ADDRESS:
            frame->rax = (uint64_t)user_set_tid_address(frame->rdi);
            return 0;

        case POS_SYS_SET_ROBUST_LIST:
            frame->rax = (uint64_t)user_set_robust_list(frame->rdi, frame->rsi);
            return 0;
        case POS_SYS_GET_ROBUST_LIST:
            frame->rax = (uint64_t)user_get_robust_list(frame->rdi, frame->rsi, frame->rdx);
            return 0;
        case POS_SYS_ARCH_PRCTL:
            frame->rax = (uint64_t)user_arch_prctl(frame->rdi, frame->rsi);
            return 0;

        case POS_SYS_CLONE:
            frame->rax = (uint64_t)user_clone_thread(frame, frame->rdi,
                frame->rsi, frame->rdx, frame->r10, frame->r8);
            return 0;

        case POS_SYS_FUTEX: {
            int64_t result = user_futex(frame, frame->rdi, frame->rsi,
                                        frame->rdx, frame->r10, frame->r8,
                                        frame->r9);
            if (result == 1) return 0; /* frame now contains another thread */
            frame->rax = (uint64_t)result;
            return 0;
        }

        case POS_SYS_SCHED_YIELD:
            frame->rax = 0;
            (void)user_thread_schedule(frame, 0);
            return 0;

        case POS_SYS_CLOCK_GETTIME:
            frame->rax = (uint64_t)user_clock_gettime(frame->rdi, frame->rsi);
            return 0;

        case POS_SYS_BRK:
            frame->rax = (uint64_t)user_brk(frame->rdi);
            return 0;

        case POS_SYS_MMAP:
            frame->rax = (uint64_t)user_mmap(frame->rdi, frame->rsi,
                                             frame->rdx, frame->r10,
                                             frame->r8, frame->r9);
            return 0;

        case POS_SYS_MUNMAP:
            frame->rax = (uint64_t)user_munmap(frame->rdi, frame->rsi);
            return 0;

        case POS_SYS_MPROTECT:
            frame->rax = (uint64_t)user_mprotect(frame->rdi, frame->rsi,
                                                 frame->rdx);
            return 0;
        case POS_SYS_MREMAP:
            frame->rax = (uint64_t)user_mremap(frame->rdi, frame->rsi,
                                               frame->rdx, frame->r10);
            return 0;

        case POS_SYS_FSTAT: frame->rax = (uint64_t)user_fstat(frame->rdi, frame->rsi); return 0;
        case POS_SYS_STAT: frame->rax = (uint64_t)user_stat_path(frame->rdi, frame->rsi); return 0;
        case POS_SYS_ACCESS: frame->rax = (uint64_t)user_access(frame->rdi, frame->rsi); return 0;
        case POS_SYS_UNAME: frame->rax = (uint64_t)user_uname(frame->rdi); return 0;
        case POS_SYS_GETTIMEOFDAY: frame->rax = (uint64_t)user_gettimeofday(frame->rdi, frame->rsi); return 0;
        case POS_SYS_GETRANDOM: frame->rax = (uint64_t)user_getrandom(frame->rdi, frame->rsi, frame->rdx); return 0;
        case POS_SYS_DUP: frame->rax = (uint64_t)user_dup(frame->rdi, 0, 0); return 0;
        case POS_SYS_DUP2: frame->rax = (uint64_t)user_dup(frame->rdi, frame->rsi, 1); return 0;
        case POS_SYS_FCNTL: frame->rax = (uint64_t)user_fcntl(frame->rdi, frame->rsi, frame->rdx); return 0;
        case POS_SYS_OPENAT: frame->rax = (uint64_t)user_openat((int)frame->rdi,frame->rsi,frame->rdx,frame->r10); return 0;
        case POS_SYS_GETDENTS: frame->rax = (uint64_t)user_getdents(frame->rdi,frame->rsi,frame->rdx); return 0;
        case POS_SYS_READLINK: frame->rax = (uint64_t)user_readlink(frame->rdi,frame->rsi,frame->rdx); return 0;
        case POS_SYS_SYMLINKAT: frame->rax=(uint64_t)user_symlinkat(frame->rdi,(int)frame->rsi,frame->rdx);return 0;
        case POS_SYS_FSTATAT: frame->rax = (uint64_t)user_fstatat((int)frame->rdi,frame->rsi,frame->rdx,frame->r10); return 0;
        case POS_SYS_UNLINKAT: frame->rax = (uint64_t)user_unlinkat((int)frame->rdi,frame->rsi,frame->rdx); return 0;
        case POS_SYS_FTRUNCATE: frame->rax = (uint64_t)user_ftruncate(frame->rdi, (int64_t)frame->rsi); return 0;
        case POS_SYS_STATFS: frame->rax = (uint64_t)user_statfs(frame->rdi, frame->rsi); return 0;
        case POS_SYS_FSTATFS: frame->rax = (uint64_t)user_fstatfs(frame->rdi, frame->rsi); return 0;
        case POS_SYS_SYSINFO: frame->rax = (uint64_t)user_sysinfo(frame->rdi); return 0;
        case POS_SYS_READLINKAT:
            frame->rax = (uint64_t)user_readlinkat((int)frame->rdi, frame->rsi,
                                                   frame->rdx, frame->r10);
            return 0;
        case POS_SYS_GETCWD: frame->rax = (uint64_t)user_getcwd(frame->rdi, frame->rsi); return 0;
        case POS_SYS_CHDIR: frame->rax = (uint64_t)user_chdir(frame->rdi); return 0;
        case POS_SYS_FCHDIR: frame->rax = (uint64_t)user_fchdir(frame->rdi); return 0;
        case POS_SYS_MKDIRAT:
            frame->rax = (uint64_t)user_mkdirat((int)frame->rdi, frame->rsi, frame->rdx);
            return 0;
        case POS_SYS_RENAMEAT:
            frame->rax = (uint64_t)user_renameat((int)frame->rdi, frame->rsi,
                                                 (int)frame->rdx, frame->r10);
            return 0;
        case POS_SYS_SOCKET:
            frame->rax = (uint64_t)user_socket_create(frame->rdi, frame->rsi,
                                                       frame->rdx);
            return 0;
        case POS_SYS_CONNECT:
            frame->rax = (uint64_t)user_socket_connect(frame->rdi, frame->rsi,
                                                        frame->rdx);
            return 0;
        case POS_SYS_SEND:
            frame->rax = (uint64_t)user_socket_send(frame->rdi, frame->rsi,
                                                    frame->rdx, frame->r10);
            return 0;
        case POS_SYS_RECV:
            frame->rax = (uint64_t)user_socket_recv(frame->rdi, frame->rsi,
                                                    frame->rdx, frame->r10);
            return 0;
        case POS_SYS_SHUTDOWN:
            frame->rax = (uint64_t)user_socket_shutdown(frame->rdi, frame->rsi);
            return 0;
        case POS_SYS_NET_RESOLVE:
            frame->rax = (uint64_t)user_net_resolve(frame->rdi, frame->rsi);
            return 0;
        case POS_SYS_EXECVE: frame->rax = (uint64_t)user_execve(frame); return 0;
        case POS_SYS_RT_SIGACTION:
            frame->rax = (uint64_t)user_rt_sigaction(frame->rdi, frame->rsi,
                                                     frame->rdx, frame->r10);
            return 0;
        case POS_SYS_RT_SIGPROCMASK:
            frame->rax = (uint64_t)user_rt_sigprocmask(frame->rdi, frame->rsi,
                                                       frame->rdx, frame->r10);
            return 0;
        case POS_SYS_RT_SIGRETURN: {
            int64_t sr = user_rt_sigreturn(frame);
            /* On success the routine has replaced the entire trap frame;
               do not overwrite the restored user RAX with syscall result 0. */
            if (sr < 0) frame->rax = (uint64_t)sr;
            return 0;
        }
        case POS_SYS_KILL:
            frame->rax = (uint64_t)user_kill(frame->rdi, frame->rsi);
            return 0;
        case POS_SYS_TGKILL:
            frame->rax = (uint64_t)user_tgkill(frame->rdi, frame->rsi, frame->rdx);
            return 0;
        case POS_SYS_RT_SIGPENDING:
            frame->rax = (uint64_t)user_rt_sigpending(frame->rdi, frame->rsi); return 0;
        case POS_SYS_RT_SIGSUSPEND: {
            int64_t sr = user_rt_sigsuspend(frame, frame->rdi, frame->rsi);
            if (sr != USER_SYSCALL_BLOCKED) frame->rax = (uint64_t)sr;
            return 0;
        }
        case POS_SYS_SIGALTSTACK:
            frame->rax = (uint64_t)user_sigaltstack(frame->rdi, frame->rsi); return 0;
        case POS_SYS_RT_SIGQUEUEINFO:
            frame->rax = (uint64_t)user_rt_sigqueueinfo(frame->rdi, frame->rsi, frame->rdx, 0); return 0;
        case POS_SYS_RT_TGSIGQUEUEINFO:
            frame->rax = (uint64_t)user_rt_sigqueueinfo(frame->rdi, frame->rdx, frame->r10, frame->rsi); return 0;

        case POS_SYS_NANOSLEEP: {
            int64_t r = user_sleep_common(POS_CLOCK_MONOTONIC, 0, frame->rdi,
                                          frame->rsi, 1);
            if (r == 1) return 0;
            frame->rax = (uint64_t)r; return 0;
        }
        case POS_SYS_CLOCK_NANOSLEEP: {
            int64_t r = user_sleep_common(frame->rdi, frame->rsi, frame->rdx,
                                          frame->r10, 0);
            if (r == 1) return 0;
            frame->rax = (uint64_t)r; return 0;
        }
        case POS_SYS_CLOCK_GETRES:
            frame->rax = (uint64_t)user_clock_getres(frame->rdi, frame->rsi); return 0;
        case POS_SYS_SCHED_GETSCHEDULER: case POS_SYS_SCHED_GETPARAM:
        case POS_SYS_SCHED_SETPARAM: case POS_SYS_SCHED_GETAFFINITY:
            frame->rax = (uint64_t)user_sched_call((uint32_t)frame->rax,
                frame->rdi, frame->rsi, frame->rdx); return 0;
        case POS_SYS_GETPPID: {
            user_process_t *p = user_process_by_pid(g_user_threads[g_current_thread].pid);
            frame->rax = p ? p->ppid : 0; return 0;
        }
        case POS_SYS_GETUID: case POS_SYS_GETEUID:
        case POS_SYS_GETGID: case POS_SYS_GETEGID:
            frame->rax = 0; return 0;
        case POS_SYS_GETGROUPS:
            frame->rax = frame->rdi == 0 ? 0 : -POS_EINVAL; return 0;
        case POS_SYS_SETGROUPS:
            frame->rax = (frame->rdi == 0) ? 0 : -POS_EPERM; return 0;
        case POS_SYS_PIPE2:
            frame->rax = (uint64_t)user_pipe2(frame->rdi,frame->rsi); return 0;
        case POS_SYS_POLL: {
            int timeout=(int)frame->rdx;
            uint64_t deadline=0; int immediate=(timeout==0);
            if(timeout>0) deadline=hal_time_ms()+(uint64_t)timeout;
            int64_t r=user_poll_common(frame,frame->rdi,frame->rsi,deadline,immediate,0);
            if(r!=USER_SYSCALL_BLOCKED) frame->rax=(uint64_t)r;
            return 0;
        }
        case POS_SYS_PPOLL: {
            uint64_t deadline=0; int immediate=0;
            if(frame->rdx) {
                struct user_timespec ts;
                if(!user_signal_valid_pointer(frame->rdx,sizeof(ts)) ||
                   vm_space_copy_from_user(g_current_user_space,frame->rdx,&ts,sizeof(ts))) {
                    frame->rax=(uint64_t)-(int64_t)POS_EFAULT;return 0;
                }
                if(ts.tv_sec<0 || ts.tv_nsec<0 || ts.tv_nsec>=1000000000LL ||
                   (uint64_t)ts.tv_sec>UINT64_MAX/1000u) {
                    frame->rax=(uint64_t)-(int64_t)POS_EINVAL;return 0;
                }
                uint64_t delta=(uint64_t)ts.tv_sec*1000u+((uint64_t)ts.tv_nsec+999999u)/1000000u;
                if(!delta) immediate=1;
                else if(delta>UINT64_MAX-hal_time_ms()) { frame->rax=(uint64_t)-(int64_t)POS_EINVAL;return 0; }
                else deadline=hal_time_ms()+delta;
            }
            int64_t r=user_poll_common(frame,frame->rdi,frame->rsi,deadline,immediate,frame->r10);
            if(r!=USER_SYSCALL_BLOCKED) frame->rax=(uint64_t)r;
            return 0;
        }

        case POS_SYS_WAIT4: {
            int64_t wr = user_wait4(frame, (int32_t)frame->rdi, frame->rsi,
                                    (int)frame->rdx, frame->r10);
            if (wr != USER_SYSCALL_BLOCKED) frame->rax = (uint64_t)wr;
            return 0;
        }

        default:
            frame->rax = (uint64_t)-(int64_t)POS_ENOSYS;
            return 0;
    }
}

void x86_64_exception_dispatch(x86_64_trap_frame_t *frame) {
    if (frame && (frame->cs & 3u) == 3u && g_user_active) {
        unsigned signo = 0;
        if (frame->vector == 14u) {
            uint64_t fault_address; __asm__ volatile("mov %%cr2,%0" : "=r"(fault_address));
            if (vm_space_handle_cow_fault(g_current_user_space, fault_address, frame->error_code) == 0)
                return;
        }
        switch (frame->vector) {
            case 0: case 16: case 19: signo = 8; break; /* SIGFPE */
            case 1: case 3: signo = 5; break;          /* SIGTRAP */
            case 6: signo = 4; break;                  /* SIGILL */
            case 13: case 14: signo = USER_SIGSEGV; break;
            default: signo = USER_SIGSEGV; break;
        }
        g_user_threads[g_current_thread].synchronous_signals |= user_signal_bit(signo);
        (void)user_signal_queue((unsigned)g_current_thread, signo);
        for (unsigned qi = 0; qi < g_user_threads[g_current_thread].sigqueue_count; ++qi)
            if ((unsigned)g_user_threads[g_current_thread].sigqueue[qi].signo == signo)
                g_user_threads[g_current_thread].sigqueue[qi].code = 1;
        /* Synchronous faults must not be indefinitely masked. */
        g_user_threads[g_current_thread].signal_mask &= ~user_signal_bit(signo);
        return;
    }

    hal_console_write("\n[x86_64] fatal kernel exception vector=");
    if (frame) {
        static const char hex[] = "0123456789ABCDEF";
        uint64_t v = frame->vector;
        for (int shift = 60; shift >= 0; shift -= 4)
            hal_console_putc(hex[(v >> shift) & 0xFu]);
        hal_console_write(" error=");
        v = frame->error_code;
        for (int shift = 60; shift >= 0; shift -= 4)
            hal_console_putc(hex[(v >> shift) & 0xFu]);
    }
    hal_console_write("\n");
    hal_cpu_halt();
}

int user_mode_run(vm_space_t *space, uint64_t entry, uint64_t user_stack,
                  int *exit_status) {
    uint64_t ignored_physical;
    if (!space || !space->valid || !entry || !user_stack || g_user_active ||
        entry < VM_USER_BASE || entry > VM_USER_TOP ||
        user_stack <= VM_USER_STACK_BASE || user_stack > VM_USER_STACK_TOP ||
        (user_stack & 0xFu) != 0 ||
        vm_space_translate(space, entry, &ignored_physical) != 0 ||
        vm_space_translate(space, user_stack - 1u, &ignored_physical) != 0)
        return -1;

    x86_64_user_exit_code = 0;
    user_reset_memory_break(space);
    user_fds_reset();
    g_current_user_space = space;
    user_threads_reset();
    for (unsigned i = 0; i < USER_PROCESS_MAX; ++i) {
        if (g_user_processes[i].owned_space.valid && !g_user_processes[i].owned_space.active)
            vm_space_destroy(&g_user_processes[i].owned_space);
        if (g_user_processes[i].exec_space.valid && !g_user_processes[i].exec_space.active)
            vm_space_destroy(&g_user_processes[i].exec_space);
        for (size_t j = 0; j < sizeof(g_user_processes[i]); ++j) ((uint8_t *)&g_user_processes[i])[j] = 0;
    }
    g_next_pid = 2;
    g_user_processes[0].state = USER_PROCESS_LIVE; g_user_processes[0].pid = 1;
    g_user_processes[0].space = space;
    g_user_processes[0].brk_base = g_user_brk_base; g_user_processes[0].brk_value = g_user_brk;
    g_user_processes[0].mmap_cursor = g_user_mmap_cursor;
    for (unsigned i = 0; i < USER_FD_COUNT; ++i) g_user_processes[0].fd_table[i] = g_user_fds[i];
    for (unsigned i = 0; i < 3; ++i) {
        g_user_processes[0].stdio_open[i] = g_user_stdio_open[i];
        g_user_processes[0].stdio_nonblock[i] = g_user_stdio_nonblock[i];
        g_user_processes[0].stdio_append[i] = g_user_stdio_append[i];
        g_user_processes[0].stdio_cloexec[i] = g_user_stdio_cloexec[i];
    }
    for (unsigned i = 0; i <= USER_SIGNAL_MAX; ++i) g_user_processes[0].signal_actions[i] = g_signal_actions[i];
    g_user_threads[0].pid = 1;
    g_user_threads[0].fs_base = space->fs_base;
    x86_64_user_fs_base = space->fs_base;
    g_user_cwd[0] = '/'; g_user_cwd[1] = '\0';
    for (size_t i = 0; i < sizeof(g_user_processes[0].cwd); i++)
        g_user_processes[0].cwd[i] = g_user_cwd[i];
    if (vm_space_activate(space) != 0) {
        g_current_user_space = 0;
        return -1;
    }

    g_user_active = 1;
    x86_64_enter_user(entry, user_stack);

    /* The only normal return path is int 0x80 / exit or a recovered user fault. */
    g_user_active = 0;
    user_fds_reset();
    vm_space_t *final_space = g_current_user_space;
    g_current_user_space = 0;
    user_threads_reset();
    x86_64_user_fs_base = 0;
    /* execve may have replaced the caller-owned initial space with one of
     * the persistent exec slots. The active image is now deactivated. */
    if (final_space && final_space != space && final_space->valid && !final_space->active) vm_space_destroy(final_space);
    for (unsigned i = 0; i < USER_PROCESS_MAX; ++i) {
        user_process_t *p = &g_user_processes[i];
        if (p->owned_space.valid && !p->owned_space.active) vm_space_destroy(&p->owned_space);
        if (p->exec_space.valid && !p->exec_space.active) vm_space_destroy(&p->exec_space);
        p->space = NULL; p->state = USER_PROCESS_FREE;
    }
    for (unsigned i = 0; i < 2; ++i)
        if (g_exec_spaces[i].valid && !g_exec_spaces[i].active) vm_space_destroy(&g_exec_spaces[i]);
    if (exit_status) *exit_status = (int)(x86_64_user_exit_code & 0xFFu);
    return 0;
}

void user_mode_abort_from_exception(uint64_t vector, uint64_t error_code,
                                    uint64_t instruction_pointer) {
    hal_console_write("\n[user] exception vector=0x");
    user_print_hex64(vector);
    hal_console_write(" error=0x");
    user_print_hex64(error_code);
    hal_console_write(" rip=0x");
    user_print_hex64(instruction_pointer);
    hal_console_write("\n");
    x86_64_user_exit_code = 128u + (vector & 0x7Fu);
    g_user_active = 0;
    user_fds_reset();
    if (vm_space_deactivate() != 0) {
        hal_console_write("\n[user] fatal fault and failed CR3 restore\n");
        hal_cpu_halt();
    }
    x86_64_user_resume_kernel();
}

#else
int user_mode_run(vm_space_t *space, uint64_t entry, uint64_t user_stack,
                  int *exit_status) {
    (void)space; (void)entry; (void)user_stack; (void)exit_status;
    return -1;
}
void user_mode_abort_from_exception(uint64_t vector, uint64_t error_code,
                                    uint64_t instruction_pointer) {
    (void)vector; (void)error_code; (void)instruction_pointer;
    for (;;) { }
}
#endif
