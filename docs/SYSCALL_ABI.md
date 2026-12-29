# proshivkaOS x86_64 user ABI

The public C wrappers are in `userland/include/proshivkaos/syscall.h`.

## Calling convention

```text
RAX = syscall number
RDI = argument 1
RSI = argument 2
RDX = argument 3
R10 = argument 4 (when used)
R8  = argument 5 (when used)
R9  = argument 6 (when used)
int $0x80
RAX = result; negative values are -errno
```

The assembly entry saves all general-purpose registers and normalizes the
trap frame to `[GPRs, vector, error, RIP, CS, RFLAGS, RSP, SS]`. The synthetic
vector/error words are removed before `iretq`. `exit` instead restores the
saved kernel caller stack and returns to the shell.

## Syscalls

| Number | Name | Arguments |
|---:|---|---|
| 1 | `write` | `fd, buffer, length` |
| 2 | `exit` | `status` |
| 3 | `read` | `fd, buffer, length` |
| 4 | `open` | `path, flags` |
| 5 | `close` | `fd` |
| 6 | `lseek` | `fd, signed_offset, whence` |
| 7 | `getpid` | none |
| 8 | `clock_gettime` | `POS_CLOCK_MONOTONIC, struct pos_timespec *` |
| 9 | `brk` | `new_break` (zero queries current break) |
| 10 | `mmap` | `hint, length, prot, flags, fd, offset` |
| 11 | `munmap` | `address, length` |
| 12 | `mprotect` | `address, length, prot` |
| 36 | `rt_sigaction` | `signo, act*, oldact*, sigsetsize` |
| 37 | `rt_sigprocmask` | `how, set*, oldset*, sigsetsize` |
| 38 | `rt_sigreturn` | restores the signal frame at current user RSP |
| 39 | `kill` | `pid, signo` (current bounded process table) |
| 40 | `tgkill` | `tgid, tid, signo` (thread must belong to tgid) |
| 69 | `rt_sigpending` | `set*, sigsetsize` |
| 70 | `rt_sigsuspend` | `temporary_mask*, sigsetsize` |
| 71 | `sigaltstack` | `new_stack*, old_stack*` |
| 72 | `rt_sigqueueinfo` | `pid, signo, siginfo*` |
| 73 | `rt_tgsigqueueinfo` | `tgid, tid, signo, siginfo*` |

Descriptors 0, 1 and 2 are console input/output; descriptors 3..18 can be
RamFS files, pipe endpoints, or the single system-wide TCP stream descriptor. Standard descriptors can be closed and `FD_CLOEXEC` on them
is applied by a successful `execve`. Regular-file descriptors created by
`open` share a reference-counted open-file description after `dup`/`dup2`,
including the current offset and status flags. `read`/`write` are capped at
65536 bytes per call. Pipe endpoints use a 4-KiB ring buffer and blocking
semantics unless `O_NONBLOCK` is set. Small writes up to `PIPE_BUF` (4096 bytes)
are atomic; larger writes may be partial.

`open` and `openat` resolve symlinks in path components, with a maximum chain
depth of eight. `openat` accepts `POS_AT_FDCWD` or an open directory descriptor;
`.` and `..` are normalized. Supported flags include read/write access, create,
exclusive create, truncate, append, directory-only, nonblocking and close-on-exec.
`ftruncate` (syscall 27) resizes a writable file descriptor, including large
files. `execve` applies close-on-exec only after the new image has loaded
successfully.

## Initial process stack

At `_start`, `RSP` is 16-byte aligned. The stack contains `argc`, a NULL-
terminated `argv`, a NULL-terminated `envp`, and an auxiliary vector with
`AT_PAGESZ`, `AT_ENTRY`, `AT_EXECFN` and `AT_NULL`. Argument/environment strings
are copied into the process's eight-page user stack. The page immediately
below the stack is unmapped.

## Limitations

This is a private proshivkaOS ABI, not a Linux syscall ABI and not a complete
POSIX implementation. `getdents` emits Linux-like `dirent64` records.
`unlinkat` supports files and empty directories. File writes use a 16-KiB inline
window plus persistent 1-MiB clusters; `write` and `ftruncate` support files up
to 256 MiB + 16 KiB when a disk is mounted. Large random writes use
copy-on-write and temporarily require enough free cluster space for the
complete new tail. RamFS stores symbolic-link targets in its persistent record
format; relative and absolute links are followed in intermediate and final
path components with an eight-link traversal limit. `readlink` returns the
stored target without its terminating NUL.

`execve` (syscall 28) replaces the process image with a static ELF64 `ET_EXEC`
loaded from RamFS, discards sibling threads, builds a fresh argc/argv/envp/auxv
stack, resets brk/mmap state and preserves non-CLOEXEC descriptors. It rejects
dynamic ELF (`PT_INTERP`/`PT_DYNAMIC`) and caps argv/envp at 32 entries and
their combined strings at 32 KiB. `exit` terminates the calling thread;
`exit_group` (29) terminates the process. `wait4` (30) can reap children created
by `fork` (67), including blocking waits and `WNOHANG`. Thread syscalls 31–35 provide
`clone`, `gettid`, `set_tid_address`, futex operations and `sched_yield`; the
x86_64 PIT timer provides preemptive scheduling at 100 Hz. The process model is now a bounded multi-process prototype; the scheduler
remains uniprocessor. Legacy x87/MMX/SSE
context switching is supported with per-thread FXSAVE areas; AVX/XSAVE state
is not enabled. `CLOCK_REALTIME` reads the RTC as UTC;
`gettimeofday` remains uptime-derived. The memory calls are limited to
anonymous private mappings and are not yet sufficient for an unmodified musl.


## Memory calls added for libc preparation

See [MUSL_PORT_PREPARATION.md](MUSL_PORT_PREPARATION.md) for `brk`, anonymous `mmap`, `munmap`, `mprotect`, supported flags and limitations. These calls use the native POS ABI and are not Linux syscall-number compatible.

### Additional libc support calls

| Number | Name | Arguments |
|---:|---|---|
| 13 | `fstat` | `fd, stat*` |
| 14 | `stat` | `path*, stat*` |
| 15 | `access` | `path*, mode` |
| 16 | `uname` | `utsname*` |
| 17 | `gettimeofday` | `timeval*, timezone*` |
| 18 | `getrandom` | `buffer*, length, flags` |
| 19 | `dup` | `oldfd` |
| 20 | `dup2` | `oldfd, newfd` |
| 21 | `fcntl` | `fd, command, argument` |
| 22 | `openat` | `dirfd, path*, flags, mode` |
| 23 | `getdents` | `fd, buffer*, count` (dirent64 records) |
| 24 | `readlink` | `path*, buffer*, size` |
| 25 | `fstatat` | `dirfd, path*, stat*, flags` |
| 26 | `unlinkat` | `dirfd, path*, flags` |
| 27 | `ftruncate` | `fd, length` |
| 28 | `execve` | `path, argv, envp` |
| 29 | `exit_group` | `status` |
| 30 | `wait4` | `pid, status, options, rusage` |

`stat`, `fstat`, and `fstatat` use `struct pos_stat`. On x86_64 this is now
exactly 144 bytes and matches musl's `struct stat` layout (including
`st_nlink` before `st_mode`, the alignment word, and three reserved longs).
This permits direct kernel writes into musl's stat buffer. `uname` uses
`struct pos_utsname`. See `userland/include/proshivkaos/syscall.h` for exact
layouts and constants.


### Thread calls (x86_64)

| Number | Name | Arguments |
|---:|---|---|
| 31 | `clone` | `flags, child_stack, parent_tid, tls, child_tid` |
| 32 | `gettid` | — |
| 33 | `set_tid_address` | `clear_child_tid*` |
| 34 | `futex` | `uaddr*, operation, value, timeout*` |
| 35 | `sched_yield` | — |

`clone` creates threads only, not separate processes. The PIT provides
100-Hz preemptive round-robin scheduling. The runtime supports timed futex
waits, bitsets, requeue and `FUTEX_WAKE_OP`, as well as robust-list cleanup.
See `MUSL_PORT_PREPARATION.md` for accepted clone flags and lifecycle details.


## Signal calls (current implementation, x86_64)

The private signal ABI provides `rt_sigaction` (36), `rt_sigprocmask` (37),
`rt_sigreturn` (38), `kill` (39), `tgkill` (40), `rt_sigpending` (69),
`rt_sigsuspend` (70), `sigaltstack` (71), `rt_sigqueueinfo` (72), and
`rt_tgsigqueueinfo` (73). Signal sets are one 64-bit word (`sigsetsize == 8`)
and signal numbering is exposed in `userland/include/proshivkaos/syscall.h`.
Dispositions are process-wide; masks, alternate stacks and pending queues are
per-thread. Standard signals coalesce and retain one `siginfo`; real-time
signals (34–64) are queued FIFO per target thread, with a fixed limit of 32
queued records per thread. Process-directed `kill` selects an unmasked thread
when possible; this implementation does not maintain a separate process-wide
pending queue.

Caught handlers require `POS_SA_RESTORER` and a valid user restorer. With
`POS_SA_SIGINFO`, RDI/RSI/RDX contain signo, `pos_siginfo *`, and
`pos_ucontext *`. The context contains the saved general registers, stack
metadata, and signal mask; edits to its saved GPR/RIP/RSP/RFLAGS and mask are
applied by `rt_sigreturn`. `POS_SA_ONSTACK`, `POS_SA_NODEFER`,
`POS_SA_RESETHAND`, and `POS_SA_RESTART` are supported. Restart is limited to
blocking calls that mark themselves restartable. `sigaltstack` uses a 2048-byte
minimum. `rt_sigsuspend` temporarily installs a mask and returns through the
signal handler with `EINTR`; `rt_sigpending` reports this thread's blocked
pending set.

Default actions include termination, ignored SIGCHLD/SIGCONT/SIGURG/SIGWINCH,
and process stopping for SIGSTOP/SIGTSTP/SIGTTIN/SIGTTOU. SIGCONT resumes
threads stopped by this mechanism. Synchronous x86 exceptions map to SIGFPE,
SIGTRAP, SIGILL, or SIGSEGV and cannot be ignored. Delivery occurs at user
return boundaries (syscall, exception, timer IRQ), not at arbitrary
instruction boundaries. The ABI is POS-specific: `pos_ucontext` is not a
binary-compatible Linux/glibc `ucontext_t`, and this is not yet a complete
POSIX signal implementation.

Remaining limitations include process groups/sessions, `SA_NOCLDWAIT` and
`SA_NOCLDSTOP`, `sigtimedwait`/`sigwaitinfo`, `pause`, timer-generated signals,
full child stop/continue status reporting, per-process RT pending queues,
permission checks based on real credentials, and runtime stress validation in
QEMU or on hardware. Signals cannot preempt a thread between timer interrupts
and are not delivered while the kernel is executing unrelated work.

### Futex extensions (stage 5)

Syscall 34 accepts `WAIT`, `WAKE`, `REQUEUE`, `CMP_REQUEUE`, `WAIT_BITSET`,
and `WAKE_BITSET`, with `PRIVATE_FLAG`. The futex address is argument 1,
operation argument 2, value/wake count argument 3, timeout or requeue count
argument 4, second futex address argument 5, and comparison/bitset argument 6.
`WAIT` uses a relative timespec; `WAIT_BITSET` uses an absolute monotonic
timespec. Timed waits are serviced by the 100-Hz PIT scheduler path. `FUTEX_WAKE_OP`
is added in stage 8; PI futex operations remain unsupported.

### Stage 6B additions (syscalls 41–56)

- 41 `nanosleep(req, rem)` — monotonic timer wait; PIT granularity 10 ms.
- 42 `clock_nanosleep(clock, flags, req, rem)` — `CLOCK_MONOTONIC`, relative
  and absolute (`TIMER_ABSTIME`) waits.
- 43 `clock_getres(clock, res)` — monotonic resolution (10 ms).
- 44–47 `sched_getscheduler`, `sched_getparam`, `sched_setparam`,
  `sched_getaffinity` — `SCHED_OTHER`, priority 0, CPU mask 1 only.
- 48 `getppid`; 49–52 UID/GID queries — return 0 in the single-credential
  environment.
- 53 `getgroups`; 54 `setgroups` — empty groups only; credential mutation is
  denied.
- 55 `pipe2` — creates a 4-KiB pipe ring buffer, with `O_NONBLOCK` and
  `O_CLOEXEC` support.
- 56 `poll` — readiness scan with blocking timeout and signal interruption.
- 57 `ppoll` — blocking poll with a temporary 64-bit POS signal mask.

As with the rest of the POS ABI, errors are returned as negative errno values.


### Stage 6C additions

`pipe2(pipefd, flags)` is syscall 55; `poll(fds, nfds, timeout_ms)` is syscall
56; `ppoll(fds, nfds, timeout, sigmask)` is syscall 57. `pipe()` is the
`pipe2(..., 0)` wrapper. Blocking pipe reads/writes sleep until data, space,
EOF or a broken-pipe condition is available. `poll`/`ppoll` rescan readiness
from the 100-Hz timer path and wake on readiness, timeout, descriptor closure
or an unblocked signal. `ppoll` swaps the calling thread's 64-bit signal mask
for the duration of the wait and restores it before returning. The timer
resolution is 10 ms. `CLOCK_REALTIME` is backed by the RTC calendar and is
interpreted as UTC.

### Дополнительные файловые вызовы

| № | Вызов | Аргументы |
|---:|---|---|
| 58 | `pread64` | `fd, buffer, count, offset` |
| 59 | `pwrite64` | `fd, buffer, count, offset` |
| 60 | `readv` | `fd, iovec, iovcnt` |
| 61 | `writev` | `fd, iovec, iovcnt` |
| 62 | `ioctl` | `fd, request, arg` |
| 63 | `symlinkat` | `target, dirfd, linkpath` |

`ioctl` поддерживает `FIONREAD`, `FIONBIO`, `FIOCLEX`, `FIONCLEX`, `TIOCGWINSZ`
для консоли и `TIOCOUTQ` для pipe; остальные запросы возвращают `ENOTTY`.
`pread64`/`pwrite64` не меняют общую позицию дескриптора. `readv`/`writev`
ограничивают `iovcnt` значением 16 и общий объём `USER_IO_MAX`. `fcntl` включает
`F_GETLK`, `F_SETLK` и `F_SETLKW` с диапазонными advisory-locks; так как ядро
пока имеет только один процесс, конфликтов между разными процессами ещё нет.


### Thread ABI extensions (stage 8)

| Number | Name | Arguments |
|---:|---|---|
| 64 | `set_robust_list` | `head*, len` |
| 65 | `get_robust_list` | `tid, head**, len*` |
| 66 | `arch_prctl` | `ARCH_SET_FS/ARCH_GET_FS, address` |

`set_robust_list` registers a 24-byte x86_64 robust-list head. On thread exit,
owned futexes are marked `FUTEX_OWNER_DIED` and one waiter is awakened when
`FUTEX_WAITERS` was set. `FUTEX_WAKE_OP` (operation 5) supports SET, ADD, OR,
ANDN, XOR and the six standard signed comparisons. The kernel tracks a
separate 512-byte FXSAVE image for each thread and preserves kernel FPU state
around CPL3 execution. `arch_prctl` supports only `ARCH_SET_FS` and
`ARCH_GET_FS`; the value follows the thread during scheduling.

Signals use a 64-bit set and accept signal numbers through 64. Stage 11 adds
queued per-thread real-time signals, `SA_SIGINFO`, alternate stacks, pending
queries and suspend semantics; see the current signal ABI section. The stage-8
baseline was single-process/UP; stage 9 adds a bounded process table. PI futexes, AVX/XSAVE, dynamic
TLS and kernel-side musl TCB allocation are not implemented.

### Process ABI (stage 9)

| Number | Name | Arguments |
|---:|---|---|
| 67 | `fork` | none |

`fork` returns the child PID in the parent and zero in the child. The child
receives a deep copy of the parent's mapped user pages and starts with one
thread. `wait4(pid, status, options, rusage)` supports a positive child PID or
`-1`, `WNOHANG`, and normal-exit status encoding. A blocking wait sleeps and
retries the child table when awakened. `getpid`, `getppid`, `kill` and `tgkill`
are process-aware. `execve` replaces only the calling process image.

The process table is limited to eight entries. Address spaces use eager page
copying, not COW. `wait4` does not yet support `WUNTRACED`, `WCONTINUED` or
rusage; process groups, sessions, credentials, `vfork`, shared mappings and
SMP are not implemented. The syscall ABI remains proshivkaOS-specific.

### VM extension

- Syscall 68: `mremap(old_address, old_size, new_size, flags)`.
- `mmap` supports anonymous private/shared mappings and private RamFS-backed
  mappings. Shared file mappings are currently rejected with `ENOTSUP`.
- `mremap` supports in-place resize; relocation is not implemented.

### Filesystem statistics, working directory, mkdir/rename (74–82)

| Number | Name | Arguments |
|---:|---|---|
| 74 | `statfs` | `path*, struct pos_statfs*` |
| 75 | `fstatfs` | `fd, struct pos_statfs*` |
| 76 | `sysinfo` | `struct pos_sysinfo*` |
| 77 | `readlinkat` | `dirfd, path*, buffer*, size` |
| 78 | `getcwd` | `buffer*, size` |
| 79 | `chdir` | `path*` |
| 80 | `fchdir` | `fd` |
| 81 | `mkdirat` | `dirfd, path*, mode` |
| 82 | `renameat` | `olddirfd, old*, newdirfd, new*` |

`statfs`/`fstatfs` write musl's x86_64 `struct statfs` (120 bytes). The RamFS
inline windows and the persistent cluster pool are reported as one volume with a
4-KiB block size, `f_files = RAMFS_MAX_ENTRIES` and the current number of free
slots; without a disk only the inline capacity is reported. `statvfs()` and
`std::filesystem::space()` are built on top of them.

`sysinfo` fills the kernel-visible prefix of musl's `struct sysinfo` (112 of the
368 bytes; the remaining spare bytes are left untouched): uptime in seconds,
total and available physical RAM taken from the boot memory map, and the number
of live processes. `mem_unit` is 1. Platforms without a memory map report zero.

Each process has a working directory, initially `/`. `chdir` and `fchdir` change
it and `getcwd` copies it out; every other path-taking call resolves relative
paths against it. `mkdirat` requires the parent to be an existing directory and
returns `EEXIST` for an existing name. `renameat` renames files and empty
directories. `readlinkat` is the dirfd form of `readlink`.


### IPv4 TCP client calls (83–88)

| Number | Name | Arguments |
|---:|---|---|
| 83 | `socket` | `domain, type, protocol` |
| 84 | `connect` | `fd, pos_sockaddr_in*, address_length` |
| 85 | `send` | `fd, buffer*, length, flags` |
| 86 | `recv` | `fd, buffer*, length, flags` |
| 87 | `shutdown` | `fd, how` |
| 88 | `net_resolve` | `hostname*, ipv4[4]*` |

Only `AF_INET` + `SOCK_STREAM` + `IPPROTO_TCP` are supported. The
`pos_sockaddr_in.sin_port` field is host byte order (the TCP layer serializes
it in network byte order); this structure and ABI are private to proshivkaOS,
not Linux-compatible. The TCP implementation currently has one global control
block, so only one independent stream can be open system-wide. There is no
UDP socket API, IPv6, `listen`/`accept`, independent concurrent connections,
or asynchronous/nonblocking connect. `send` is synchronous; nonblocking
receive is supported through `POS_MSG_DONTWAIT` or `POS_SOCK_NONBLOCK`, while
nonblocking `send` reports `EAGAIN`.

The `net_resolve` call uses the configured DNS server and resolves IPv4 A
records. The network interface and IPv4 configuration must already be active.
See [USERLAND_NETWORK.md](USERLAND_NETWORK.md) for the `libnet` transport API
and the security limitations of the current experimental TLS wrapper.
