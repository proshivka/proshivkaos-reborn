# x86_64 User Mode / Ring 3

This stage provides a bounded multi-process CPL3 execution path on x86_64. It is
the execution foundation for later musl work, not a complete POSIX subsystem.

## CPU privilege setup

- GDT selectors: kernel code `0x08`, kernel data `0x10`, user data `0x1b`,
  user code `0x23`, 64-bit TSS `0x28`.
- TSS.RSP0 points to a dedicated 16 KiB kernel transition stack.
- IDT vectors 0..31 use normalized assembly stubs which preserve a vector and
  error-code slot before entering the common C exception dispatcher.
- IDT vector `0x80` is a DPL3 interrupt gate (`0xEE`).
- User entry and return use `iretq`. The legacy PIC is remapped, PIT IRQ0 is
  enabled, and user mode runs with IF set so the 100-Hz timer can preempt CPL3.

## User address-space and initial stack

The x86_64 VMP/PAS backend gives each process a fresh PML4, private user
mappings, and the shared supervisor-only kernel half. User code and data are
mapped with U/S permissions; writable and executable permissions follow the
ELF PT_LOAD flags, with NX used for non-executable pages when supported.

The runtime maps an eight-page RW/NX stack at the top of the user range and a
static TLS/TCB area at `0x60000000` for the initial thread. The
page immediately below it remains unmapped as a guard. The initial `RSP` is
16-byte aligned and points to this layout:

```text
argc
argv[0] ... argv[argc-1]
NULL
envp[0] ... envp[envc-1]
NULL
AT_PAGESZ, 4096
AT_ENTRY,  ELF entry point
AT_EXECFN, argv[0] (or NULL)
AT_NULL,   0
```

`elf run <file> [args...]` sets `argv[0]` to the resolved executable path and
passes the remaining shell tokens as `argv[1...]`. The runtime API also accepts
a separate environment vector; the shell currently passes an empty one.

## `int 0x80` syscall ABI

This is a private proshivkaOS ABI, **not Linux's syscall ABI**. It uses
`int $0x80`; arguments are passed in `RDI`, `RSI`, `RDX`, and the return value
is in `RAX`. Negative return values are `-errno`.

| RAX | Operation | Arguments | Result / limitations |
|---:|---|---|---|
| `1` | `write` | `RDI=fd`, `RSI=buffer`, `RDX=len` | stdout/stderr (fd 1/2), up to 64 KiB |
| `2` | `exit` | `RDI=status` | Leaves CPL3 and returns the low 8 bits of status |
| `3` | `read` | `RDI=fd`, `RSI=buffer`, `RDX=len` | stdin (fd 0) or an opened RamFS file; up to 64 KiB |
| `4` | `open` | `RDI=path`, `RSI=flags` | RamFS file/directory; read/write access is selected by `O_*` flags; returns fd >= 3 |
| `5` | `close` | `RDI=fd` | Closes a process-local descriptor |
| `6` | `lseek` | `RDI=fd`, `RSI=offset`, `RDX=whence` | `SEEK_SET`, `SEEK_CUR`, `SEEK_END` for opened files |
| `7` | `getpid` | — | Returns the current process ID (initial process is 1) |
| `8` | `clock_gettime` | `RDI=clock_id`, `RSI=timespec*` | Supports `POS_CLOCK_MONOTONIC` only |

Unknown calls return `-38` (`ENOSYS`). Other errors use negative errno values
such as `-EBADF`, `-EFAULT`, `-EINVAL`, `-ENOENT` and `-EMFILE`. Kernel copies
user buffers page by page through the HHDM; copyout additionally requires
writable user PTEs. The syscall layer also exposes `openat`, file writes, `ftruncate`, `getdents`,
`stat`/`fstat`/`fstatat`, `access`, `readlink` (without symlink storage),
`unlinkat`, `dup`/`dup2`, `fcntl`, `uname`, `gettimeofday`, `getrandom`,
`brk`, `mmap`, `munmap` and `mprotect`. The descriptor table is still small and
process-local; shared open-file descriptions, `fork`/`execve`, signals, threads
and `futex` are implemented in the current bootstrap runtime; signals are
now supported in a limited POS-specific form. Filesystem statistics
(`statfs`/`fstatfs`), `sysinfo`, `readlinkat`, `mkdirat`, `renameat` and the
per-process working directory (`getcwd`, `chdir`, `fchdir`) are syscalls 74–82.
See [SYSCALL_ABI.md](SYSCALL_ABI.md) for the
current ABI and [RAMFS_FORMAT_V3.md](RAMFS_FORMAT_V3.md) for filesystem limits.

User programs can include
`userland/include/proshivkaos/syscall.h` for inline C wrappers such as
`pos_write`, `pos_read`, `pos_open`, `pos_lseek`, `pos_getpid`,
`pos_clock_gettime` and `pos_exit`.

## Build and smoke-test payload

```sh
make ARCH=x86_64 text
make ARCH=x86_64 user-test-elf
make ARCH=x86_64 user-abi-check
```

The payload is `build/x86_64-qemu/user_hello.elf`. Copy it to RamFS as
`/user_hello.elf`, then run:

```sh
elf run /user_hello.elf demo argument
```

The test validates `argc/argv`, `getpid`, `clock_gettime`, `open`, `read`,
`close`, `write`, and `exit`. Expected output is:

```text
Hello from proshivkaOS Ring 3 + syscall ABI!
ELF: user process exited, status=42
```

A user exception is contained: it is reported and the shell regains control
with status `128 + vector`.

## Current limitations

- x86_64 only; x86-32 and ARM64 do not yet have equivalent privilege backends.
- One user process at a time. Within it, up to 16 threads share one address
  space. The 100-Hz PIT provides uniprocessor preemptive round-robin scheduling;
  SMP and kernel preemption are not implemented.
- File descriptors are per-process and currently limited to 16 RamFS handles;
  stdin is blocking and stdout/stderr write to the system console.
- This ABI is not yet sufficient for upstream musl: separate-process lifecycle,
  full POSIX signal semantics, timed/advanced futex operations, poll/select, and several filesystem
  and descriptor operations remain missing or incomplete.
- The page-frame allocator remains the existing fixed 32 MiB pool. It is not a
  general physical-memory allocator.
- One static `PT_TLS` template and per-thread `FS.base` pointers are supported.
  `arch_prctl(ARCH_SET_FS/ARCH_GET_FS)` and `clone(CLONE_SETTLS)` expose the
  thread pointer to a libc backend. Userspace must prepare each TCB/TLS block;
  dynamic TLS, a complete DTV, PIE, shared libraries and musl startup remain
  unsupported. Robust futex lists and `FUTEX_WAKE_OP` are supported, but PI
  futexes and cross-process robust locks are not.
- Runtime execution on QEMU or physical hardware still requires verification;
  this environment does not contain QEMU.


## Signals (stage 4)

The x86_64 runtime implements a limited signal path: `rt_sigaction`,
`rt_sigprocmask`, `rt_sigreturn`, `kill`, and `tgkill`. Caught handlers require
a user restorer; signal frames preserve the complete saved user CPU context.
Signals are delivered at kernel return boundaries, not asynchronously during
CPU-bound execution. See `SYSCALL_ABI.md` for the supported subset and limits.


The thread runtime has 16 slots and supports preemptive round-robin scheduling,
futex wait/wake, bitset wait/wake, requeue, `FUTEX_WAKE_OP`, and robust-list
owner-death cleanup. Timed waits are handled by the PIT timer path.

## Timer preemption

On x86_64, user mode is entered with IF enabled. The 8259 PIC is remapped and
PIT channel 0 generates a 100 Hz IRQ0. Its dedicated IDT stub builds the same
GPR/trap-frame layout used by `int 0x80`; when interrupted CPL3 code is active,
the kernel saves that frame and performs a round-robin switch to another
RUNNABLE thread. The per-thread FS.base follows the selected TLS context.

A blocked futex wait sleeps in the kernel with interrupts enabled if no thread
is runnable. Timer IRQs expire timed waits and let the blocked syscall resume
when a waiter becomes runnable. This is still a uniprocessor prototype: kernel
SMP, priorities and kernel preemption are not implemented. FPU/SSE state is
saved/restored per thread using FXSAVE/FXRSTOR; AVX-family state is unsupported.


## Stage 8 thread ABI notes

The kernel accepts a 24-byte x86_64 robust-list head through
`set_robust_list`; it walks at most 2048 nodes at thread exit, sets
`FUTEX_OWNER_DIED` for futexes still owned by that TID, preserves the waiter
bit and wakes one waiter when needed. `get_robust_list` can query another live
thread in the same process. Robust cleanup also runs for `exit_group` and a
successful `execve` that discards old threads.

`arch_prctl` implements `ARCH_SET_FS` and `ARCH_GET_FS`. Per-thread FS.base
and 512-byte FXSAVE state are switched alongside the saved GPR/IRET frame on
syscalls, exceptions and PIT preemption. The kernel's own FPU state is restored
when the user session exits. Signal frames preserve the FXSAVE area as well.

The implementation is still uniprocessor; the process layer is bounded and incomplete. Robust list
updates rely on that execution model; PI futexes, cross-process robust locks,
queued real-time signals, `SA_SIGINFO`, dynamic TLS/DTV, AVX/XSAVE and kernel
allocation of musl's TCB remain unsupported.

## Stage 9 process model

The x86_64 Ring 3 runtime supports a bounded process table and `fork` with a
private deep-copied address space. The child starts with one thread and
returns zero; the parent receives its PID. The scheduler activates the
address space associated with each selected process and restores that
process's memory-break/mmap state, descriptor table, signal dispositions,
thread FS.base and FPU context. Open-file descriptions and pipe objects are
reference-counted shared objects across fork.

`wait4` can wait for a specific child or any child, supports `WNOHANG`, and
reaps zombie children. `execve` is process-local and does not discard other
processes' threads. Limits include eight process slots, eager page copying,
no COW, no process groups/sessions or credentials, no stopped/continued wait
states, and incomplete isolation for poll/console waiter bookkeeping. This
stage requires runtime validation with concurrent fork/exec/wait workloads.

### VM stage 10

The x86_64 user VM now uses reference-counted frames and copy-on-write for
private writable pages cloned by `fork`. A write-protection page fault is
resolved in the page-fault dispatcher when the faulting virtual page is marked
COW. `MAP_SHARED|MAP_ANONYMOUS` pages remain shared across `fork`; private
file mappings are copied from RamFS at map time. `mremap` currently supports
in-place growth/shrink only and does not relocate mappings.


### Signal ABI additions

The x86_64 user runtime supports `SA_SIGINFO`, `SA_ONSTACK`, `SA_NODEFER`,
`SA_RESETHAND`, limited `SA_RESTART`, `sigaltstack`, `rt_sigpending`,
`rt_sigsuspend`, and per-thread queued real-time signals through syscalls
69–73. `pos_ucontext` is an OS-private structure; it must not be passed to
Linux/glibc code without translation. See `SYSCALL_ABI.md` for exact limits.
