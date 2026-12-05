# Подготовка syscall/memory ABI для musl (x86_64)

Этот этап расширяет собственный ABI proshivkaOS. Он **не является Linux syscall ABI** и не делает готовую musl совместимой без адаптации `arch/x86_64/syscall_arch.h` и libc syscall glue.

## Добавленные вызовы

| Номер | Вызов | Ограничения текущей реализации |
|---:|---|---|
| 9 | `brk` | Куча процесса ограничена диапазоном starts at the page after the highest loaded image page (minimum `0x20000000`) and ends before `0x40000000`; при нехватке возвращается прежний break |
| 10 | `mmap` | Только `MAP_PRIVATE | MAP_ANONYMOUS`, `fd=-1`, `offset=0`; адресный диапазон `0x40000000..0x60000000` |
| 11 | `munmap` | Только полностью отображённые страницы из anonymous mmap-диапазона |
| 12 | `mprotect` | Меняет RW/NX для уже отображённых страниц; `PROT_NONE` пока не поддержан |

Размеры округляются до 4 KiB. Все диапазоны и пользовательские указатели проверяются до копирования/изменения таблиц страниц. `mmap` откатывает частично созданное отображение при ошибке.

## Публичные wrappers

`userland/include/proshivkaos/syscall.h` предоставляет `pos_brk`, `pos_mmap`, `pos_munmap` и `pos_mprotect`, а также шестипараметрический вызов `pos_syscall6` (аргументы 4–6 передаются в R10/R8/R9).

## Текущие ограничения перед musl

- ABI остаётся собственным (`int 0x80`, номера POS_SYS_*), не Linux x86_64 ABI.
- Нет file-backed mmap, `MAP_SHARED`, `MAP_FIXED`, demand paging и copy-on-write.
- Нет `PROT_NONE`, `mremap`, `msync`, `mincore`.
- Нет `fstat/stat`, `getrandom`, `gettimeofday`, `uname`, `fcntl`, `ioctl`, `access`, `readlink`, `getdents`, `exit_group`, сигналов и `futex`.
- Нет потоков и блокировок между процессами.
- VMP всё ещё использует ограниченный статический page pool и фиксированное число user mappings; это прототип, не production VM.

Для upstream musl нужен портированный syscall backend: либо реализовать совместимый Linux syscall ABI, либо написать адаптацию musl под POS ABI. Нельзя просто подключить готовую Linux-сборку musl.

## Проверки

```sh
make ARCH=x86_64 text
make ARCH=x86_64 user-abi-check
make test-elf
make test-mem
```

Эти проверки подтверждают компиляцию/линковку и host unit tests. Они не заменяют запуск Ring 3 в QEMU/на реальном оборудовании.

## Additional libc-facing calls (current increment)

The x86_64 POS ABI now also exposes:

- `stat` / `fstat` for RamFS entries and the three console descriptors;
- `access` (existence checks; the permission model is still simplified);
- `uname` with the current kernel/ABI identity;
- `gettimeofday` and `clock_gettime(CLOCK_MONOTONIC)` based on the monotonic
  millisecond HAL clock. `gettimeofday` is currently an uptime-derived clock,
  not wall-clock UTC;
- `getrandom` backed by `hal_entropy`; failure is reported rather than falling
  back to predictable bytes;
- `dup`, `dup2`, and a limited `fcntl` (`F_GETFD`, `F_SETFD`, `F_GETFL`).

These are POS-specific syscall numbers, not Linux syscall numbers. The stat
layout and uname fields are defined in `userland/include/proshivkaos/syscall.h`.
The current descriptor implementation is still single-task and has no shared
open-file-description object: duplicated descriptors copy the current offset.
`fcntl` does not yet support nonblocking, status-flag mutation, or locks.

This increment still does not make musl directly usable. Major missing pieces
include shared open-file descriptions, `fork`/`execve`/`wait`, signal delivery,
threads and TLS/thread-pointer setup, futexes, `ioctl`/`getdents64` refinements,
working symbolic links, wall-clock time, and a Linux-compatible syscall backend
(or a musl port configured for the POS ABI).

## Filesystem syscall layer (bootstrap)

The x86_64 user ABI now also exposes `openat`, `getdents`, `readlink`,
`fstatat`, and `unlinkat` (syscall numbers 22–26). `openat` supports
`POS_AT_FDCWD` and directory descriptors, canonicalizes `.`/`..`, and accepts
read-only, write-only and read/write access plus create/exclusive/truncate/
append/directory flags. `getdents` returns aligned Linux-style `dirent64`
records for direct children. `fstatat` supports `AT_SYMLINK_NOFOLLOW` as a
flag value, but RamFS currently has no symlink objects. Accordingly,
`readlink` returns `ENOENT` for missing paths and `EINVAL` for existing
non-symlinks; it is an ABI placeholder until symlink storage and resolution
are added.

RamFS file descriptors can write, append and truncate files. The filesystem
uses a 16-KiB inline window and persistent 1-MiB clusters; with a mounted disk,
files can reach 256 MiB + 16 KiB. Large random writes and truncate operations
use copy-on-write so a previous committed version remains available after an
interrupted update. A large rewrite temporarily needs free space for the full
new tail. `ftruncate` is exposed as POS syscall 27. `unlinkat` removes files
and empty directories. File descriptor offsets remain per-descriptor copies
rather than shared POSIX open-file descriptions.


## Process lifecycle milestone (syscalls 28–30)

The x86_64 runtime supports `execve` for static ELF64 `ET_EXEC` images
stored in RamFS. It copies path/argv/envp from the old address space using
the VM copy-in routine, creates and activates a replacement address space,
builds the initial process stack, and releases the previous image. Open file
descriptors are preserved across exec. `exit` terminates the calling thread;
`exit_group` terminates the process. `wait4` remains present but returns
`ECHILD`, because `fork` and separate child processes are not implemented.
Dynamic ELF and child-process reaping remain future work.


## TLS milestone (stage 2, x86_64)

The ELF loader now accepts one `PT_TLS` program header for static `ET_EXEC`
images. It validates the template bounds/alignment, copies `p_filesz` bytes,
and zero-fills the `p_memsz - p_filesz` tail. `elf_image_t` owns this template
and releases it with the rest of the image.

The x86_64 runtime instantiates the template using the Variant-II layout:
TLS data is placed immediately below the aligned thread pointer, and a minimal
TCB/DTV bootstrap is placed at `FS.base`. The address space stores this pointer
in `vm_space_t.fs_base`. The entry/interrupt assembly saves the kernel
`FS.base`, installs the user value before entering CPL3, switches back to the
kernel value before C syscall/exception handlers, and restores the current
user value before returning to CPL3. `execve` updates the user FS pointer when
it replaces the image.

Current scope and limitations:

- The initial image gets static TLS; additional threads may supply their own
  prepared TLS/TCB pointer through `CLONE_SETTLS`. The kernel does not build a
  complete musl `struct pthread` or allocate the TLS block itself.
- Only one `PT_TLS` template is accepted. `PT_INTERP`/`PT_DYNAMIC`, dynamic TLS
  module registration, TLS relocations, `dlopen`, and a dynamic linker remain
  unsupported.
- The TCB/DTV is a minimal bootstrap, not yet a complete musl `struct pthread`
  or full DTV lifecycle. pthread must wait for the thread/clone/futex stage.
- TLS is reserved at `0x60000000`, above the current anonymous mmap arena.
- The host ELF test validates PT_TLS template loading and BSS zero-fill; it
  does not execute user TLS instructions in QEMU.

Validation performed for this increment:

```sh
make ARCH=x86_64 text -j2
make ARCH=x86_64 user-abi-check
make ARCH=x86_64 user-test-elf
make test-elf
make test-mem
make test-fs
```


## Threading milestone (stage 3, x86_64)

The runtime now has a small cooperative thread model sharing one process
address space, descriptor table, and filesystem context. The first thread has
TID 1; newly-created threads receive monotonically increasing TIDs. The
following private-ABI calls are available:

- `clone` (31): creates a thread when `CLONE_VM | CLONE_FS | CLONE_FILES |
  CLONE_SIGHAND | CLONE_THREAD` are all set. Optional supported flags are
  `CLONE_SETTLS`, `CLONE_PARENT_SETTID`, `CLONE_CHILD_SETTID`, and
  `CLONE_CHILD_CLEARTID`. The child stack must already be mapped, writable,
  and 16-byte aligned. A supplied TLS pointer becomes that thread's FS.base.
- `gettid` (32): returns the current thread ID.
- `set_tid_address` (33): registers the address to clear and futex-wake when
  the calling thread exits.
- `futex` (34): supports `FUTEX_WAIT` and `FUTEX_WAKE`, including the private
  flag. Waits with a timeout and other futex operations are not supported.
- `sched_yield` (35): cooperatively yields to another runnable thread.

Each thread has a saved user trap frame and its own FS.base/TCB pointer. `exit`
terminates only the calling thread; `exit_group` terminates the whole process.
`execve` discards sibling threads and creates a fresh single-thread image.

Important limitations: this is a cooperative scheduler, not preemptive
multitasking. Threads switch only at supported syscalls (`sched_yield`, futex
wait/wake and thread exit); a CPU-bound thread that makes no syscall can starve
all others. There is no timer IRQ scheduling, signal delivery, cancellation,
robust-list handling, timed futex wait, or process creation. The implementation
is a bring-up foundation for testing pthread primitives, not yet sufficient to
claim full musl pthread compatibility. The runtime has a fixed limit of eight
threads per process.


## Signal milestone (stage 4, x86_64)

The private ABI now includes `rt_sigaction` (36), `rt_sigprocmask` (37),
`rt_sigreturn` (38), `kill` (39), and `tgkill` (40). The signal set is a
single 64-bit mask. Dispositions are process-wide; pending signals and masks
are per-thread. Delivery occurs only on syscall and exception return paths.
Caught handlers require a POS restorer (`POS_SA_RESTORER`) which invokes
`pos_rt_sigreturn`; the runtime saves/restores the complete general-purpose
register and IRET context. Default dispositions terminate the process except
SIGCHLD and SIGCONT, which default to ignored. User exceptions map to SIGFPE,
SIGTRAP, SIGILL, or SIGSEGV. `SA_SIGINFO` is rejected with `ENOTSUP`; sending
SIGSTOP returns `ENOSYS` because job-control stopping is not implemented.

This is a minimal bring-up layer, not a Linux signal ABI implementation.
`SA_SIGINFO` arguments, alternate signal stacks, real-time queued signals,
process groups, `sigsuspend`, `sigpending`, and job-control stop/continue are
not implemented. Because IRQs remain disabled in CPL3, externally generated
signals are not asynchronously delivered while a thread runs without making
a syscall. The ABI remains POS-specific and requires musl syscall glue.


## Threading milestone (stage 5, x86_64)

The cooperative runtime's thread table is expanded from 8 to 16 slots. Futex
support now includes `FUTEX_WAIT`, `FUTEX_WAKE`, `FUTEX_WAIT_BITSET`,
`FUTEX_WAKE_BITSET`, `FUTEX_REQUEUE`, and `FUTEX_CMP_REQUEUE`, including the
private flag. Wait queues track a bitset and an optional monotonic deadline;
`FUTEX_WAIT` timeouts are relative and `FUTEX_WAIT_BITSET` deadlines are
absolute monotonic timespecs. Expired waits are changed to runnable and their
saved syscall result becomes `-ETIMEDOUT` when the cooperative scheduler next
runs. Requeue operations can wake a requested number of waiters and move
additional waiters to a second futex address; compare-requeue checks the
expected value before changing the queue.

The public ABI header provides bitset and requeue wrappers. The scheduler
continues to use round-robin cooperative switching. There is still no timer
interrupt preemption: a deadline cannot wake a thread while another thread
executes indefinitely without entering the kernel or yielding. If all threads
block, the current runtime still returns `EAGAIN` rather than sleeping the
whole process until a timer event. Futex PI/robust operations, `WAKE_OP`,
process-shared futexes, cancellation cleanup, priority inheritance, and
preemptive scheduling are not implemented. This is not yet a complete musl
NPTL implementation.

## Этап 6A: вытесняющее планирование x86_64

Для пользовательских потоков добавлен периодический PIT IRQ0 (100 Гц),
переназначение PIC на векторы 0x20/0x28 и отдельный IDT-вход IRQ0. При входе
из CPL3 обработчик сохраняет полный trap frame, запускает Round-Robin выбор
готового потока и может вернуть управление с контекстом другого потока.
`FS.base` обновляется вместе с выбранным TLS-контекстом.

Состояния потоков на этом этапе: RUNNABLE, WAITING и DEAD. Если блокирующий
поток не находит готового кандидата, ядро засыпает через `sti; hlt` и ждёт
таймерного IRQ; истёкшие futex-дедлайны переводят ожидающие потоки обратно в
RUNNABLE. Таймерный IRQ также обслуживает истечение дедлайнов, когда прерывание
застало ядро, а не пользовательский код.

Ограничения: это однопроцессорный планировщик для существующей общей адресной
области потоков; IRQ0/PIC используется как временный источник тиков. Нет SMP,
приоритетов, вытеснения ядра, сохранения полного FPU/SIMD-состояния и полноценной
интеграции с внешними IRQ-источниками. Проверка загрузки и реального переключения
Ring 3 в QEMU не выполнена в среде разработки.

## Stage 6B — POSIX-facing time, scheduling and descriptor polling (initial status; superseded below)

The x86_64 user ABI now exposes `nanosleep`, `clock_nanosleep`,
`clock_getres`, the basic `sched_*` query/update calls, process/user/group ID
queries, and a nonblocking `poll` readiness snapshot. Sleep requests use the
existing PIT-driven scheduler wait queue and are resumed by the timer tick.
The current timer granularity is 10 ms.

The scheduler policy is currently only `SCHED_OTHER`, priority is fixed at
zero, and CPU affinity is the single available CPU (mask bit 0). User and
group IDs are all zero because credentials and permission isolation are not
yet implemented. Only `CLOCK_MONOTONIC` is supported; there is no wall-clock
UNIX epoch provider in this ABI yet. `poll` only snapshots current readiness;
blocking timeouts are not implemented. `pipe2` and non-empty supplementary
group operations currently return unsupported/permission errors. These
interfaces are ABI groundwork, not a claim of full POSIX conformance.


## Stage 6C — pipes, polling ABI and realtime clock (initial status; superseded below)

The x86_64 ABI now provides `pipe`/`pipe2` (a 4 KiB in-kernel ring buffer per
pipe, up to eight pipe objects), `O_NONBLOCK`, `O_CLOEXEC`, `F_SETFL`, and
readiness reporting for pipe endpoints in `poll`. `ppoll` is exposed and
validates its timespec argument, but nonzero timeouts and signal-mask changes
are not yet supported. Pipe reads on an empty pipe return `EAGAIN` even when
`O_NONBLOCK` is clear; writes with no readers return `EPIPE` (without queuing
SIGPIPE). Blocking pipe I/O and blocking `poll`/`ppoll` therefore remain work
items. Pipe storage is process-local and not shared between processes.

`CLOCK_REALTIME` is now derived from the platform CMOS/RTC calendar date and
`CLOCK_MONOTONIC` remains based on uptime. The RTC interface does not expose a
timezone or century register here, so the calendar value is interpreted as
UTC and the year is limited by the existing RTC implementation. A missing or
invalid RTC returns `ENODATA`. `clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME)`
converts the wall-clock deadline to a monotonic scheduler deadline at call
entry; wall-clock adjustments after the call are not tracked.

## Stage 7 — file descriptor ABI improvements (partial)

`dup`/`dup2` now share a reference-counted open-description offset for regular
files and directories, so reads, writes, `lseek`, and `getdents` through a
duplicate descriptor observe the same file position. `fcntl` supports
`F_GETFD`, `F_SETFD`, `F_GETFL`, and `F_SETFL`; append and nonblocking flags are
tracked. `O_CLOEXEC` is recorded on descriptors, but `execve` close-on-exec
processing is not yet complete.

The filesystem still has no symbolic-link inode/target representation, so
`readlink` remains unsupported for ordinary RamFS entries. File ownership and
permission checks, advisory record locks, `ioctl`, `pread`/`pwrite`, `readv`/
`writev`, `select`/`pselect`, and complete POSIX open-file-description semantics
remain outstanding. These changes are an ABI increment, not a finished POSIX
filesystem layer.

## Этапы 6C/7 — дополнительные файловые интерфейсы (первый проход; дополнено ниже)

Добавлены POS ABI вызовы `pread64`, `pwrite64`, `readv`, `writev`, `ioctl` и `symlinkat`.
`pread64`/`pwrite64` используют позиционное смещение и не меняют общую позицию open-file-description;
для каналов позиционные операции возвращают `ESPIPE`. Векторные операции принимают до 16 iovec
и ограничивают суммарный объём одним `USER_IO_MAX`. Неизвестные ioctl-запросы возвращают `ENOTTY`.

RamFS получил тип символьной ссылки с хранением цели в inline-данных и флагом в заголовке
постоянного формата. Добавлены `ramfs_symlink`, `ramfs_readlink`, syscall `symlinkat`, а также
следование конечной ссылке в `openat`, `stat`, `access` и `execve`; `fstatat(AT_SYMLINK_NOFOLLOW)`
и `readlink` работают с самой ссылкой. Глубина цепочки ограничена восемью ссылками.

`fcntl` дополнен `F_DUPFD` и `F_DUPFD_CLOEXEC`. `dup`/`dup2` сбрасывают `FD_CLOEXEC`, а успешный
`execve` закрывает дескрипторы с этим флагом. Ошибка подготовки нового ELF не меняет открытые
дескрипторы.

Ограничения остаются: `read`/`write` на пустом/полном pipe не блокируются (возвращают `EAGAIN`),
`poll`/`ppoll` пока являются снимком готовности и не ждут событий/тайм-аутов; `ppoll` не применяет
маску сигналов. Следование ссылкам реализовано для конечного компонента пути, но не для ссылок
в промежуточных компонентах. `ioctl` пока не имеет драйверных запросов и возвращает `ENOTTY`.


## Stage 6C/7 — completion pass

Pipe endpoints now block in `read`/`write` when the ring buffer is empty/full,
unless `O_NONBLOCK` is set. Read waiters wake on new data or EOF; write waiters
wake when the required room is available or the last reader closes. Writes up
to `PIPE_BUF` (4096 bytes) wait for enough room and are inserted atomically;
larger writes may complete partially. Writing after the final reader closes
queues `SIGPIPE` and returns `EPIPE`. Zero-length pipe writes remain no-ops.

`poll` and `ppoll` now block on readiness and support finite or infinite waits.
Waiters are rescanned on the 100-Hz PIT tick and after descriptor/pipe state
changes. `ppoll` applies its temporary 64-bit POS signal mask before blocking,
returns `EINTR` for an unblocked signal, and restores the previous mask on every
wake path. Readiness is available for console descriptors, pipes, regular files
and directories. The current poll implementation uses a timer scan rather than per-object wait
queues; timeout precision is 10 ms. Process-aware poll waiter address-space
tracking remains incomplete.

Path resolution now follows relative and absolute symlinks in every component,
not only the final component; `readlink`, `unlinkat`, `fstatat` with
`AT_SYMLINK_NOFOLLOW`, and `symlinkat` retain final-component no-follow
semantics where required. Traversal is capped at eight links. The normalizer
implements the common `.`/`..` cases; it is not a full VFS namei implementation.

The ioctl subset now includes `FIONREAD`, `FIONBIO`, `FIOCLEX`, `FIONCLEX`,
`TIOCGWINSZ` for the console, and `TIOCOUTQ` for pipes. Unknown/device-specific
requests return `ENOTTY`. `F_GETLK`, `F_SETLK`, and `F_SETLKW` implement
process-associated advisory byte-range locks (including unlock, overlap
splitting and replacement of overlapping ranges). File-lock ownership is keyed by process ID. Blocking `F_SETLKW` and full
cross-process lock wait queues remain incomplete.

`FD_CLOEXEC` applies to ordinary and standard descriptors after a successful
`execve`; failed image preparation leaves all descriptors unchanged. Closing
standard descriptors 0..2 is supported. Pipe storage and open-file descriptions
are shared kernel objects while descriptor tables are process-local. These
facilities improve the bootstrap ABI but do not make it Linux ABI-compatible
or sufficient for upstream musl without the remaining VM/TLS and syscall-backend work.


## Этап 8 — TLS/Futex/Pthread infrastructure (x86_64)

### Per-thread FP/SIMD state

The x86_64 CPU setup enables the legacy FXSAVE/FXRSTOR state model
(`CR0.MP/NE`, clears `CR0.EM/TS`, and enables `CR4.OSFXSR/OSXMMEXCPT`). Every
user thread owns a 16-byte-aligned 512-byte FXSAVE area. User state is saved on
`int 0x80`, user exceptions, and the 100-Hz timer IRQ; the state of the
selected thread is restored before returning to CPL3. The kernel's FPU state
is preserved around the entire user-mode session. The signal frame now also
preserves the thread's FXSAVE area, and `rt_sigreturn` validates/sanitizes the
MXCSR and x87 control-word fields before restoring it.

This covers x87, MMX and legacy SSE/XMM state. AVX/AVX-512/AMX extended state
is not enabled: there is no XSAVE/XRSTOR or XCR0 management. Kernel C remains
compiled with `-mgeneral-regs-only` and must not use the FPU/SIMD registers.

### Robust futex lists

New private ABI calls:

- 64 `set_robust_list(head, len)` — registers the calling thread's robust-list
  head. The accepted x86_64 head size is 24 bytes.
- 65 `get_robust_list(tid, head**, len*)` — queries a live thread in the
  current process; `tid=0` means the caller.

On thread exit, the kernel walks at most 2048 nodes, processes
`list_op_pending`, validates each node/futex address, and for futexes owned by
that TID sets `FUTEX_OWNER_DIED` while preserving `FUTEX_WAITERS`. If waiters
were marked, one matching waiter is woken. The same cleanup runs for every
live thread during `exit_group` and for old threads during successful
`execve`.

The runtime is uniprocessor; stage 9 adds a bounded process table. The robust-futex update is
therefore serialized by the interrupt-gate/UP execution model; it is not an
SMP-safe atomic robust-list implementation. `FUTEX_LOCK_PI` and priority
inheritance remain unsupported.

### Thread pointer access

Syscall 66 `arch_prctl(code, address)` supports `ARCH_SET_FS` and `ARCH_GET_FS`.
The FS base is tracked per thread and follows the selected thread during a
context switch. `clone(CLONE_SETTLS)` continues to install a prebuilt child
thread pointer. This allows a libc thread runtime to own the TCB allocation
and initialization rather than requiring the kernel to know the layout of
`struct pthread`.

Only the existing static `PT_TLS` template is supported. Dynamic TLS module
registration, TLS relocations, a complete DTV lifecycle, `dlopen`, and a
musl-compatible `struct pthread` allocator are not implemented.

### Futex extensions

`FUTEX_WAKE_OP` is added, including the SET/ADD/OR/ANDN/XOR operations,
shifted operation arguments and EQ/NE/LT/LE/GT/GE comparisons. The operation
updates the second futex word and conditionally wakes the requested waiters.
Existing WAIT/WAKE, bitset and requeue operations remain supported.

The POS signal bitset now spans signal numbers 1–64, including reserved
numbers 32 and 33 used by some libc thread runtimes. Pending signals are still
represented as one bit per signal: this is not queued real-time signal
semantics. `SA_SIGINFO` remains unsupported, so this is not by itself a claim
of drop-in musl cancellation compatibility.

### Remaining pthread/musl limitations

- No AVX-family state, XSAVE, SMP or kernel preemption.
- No PI futexes, robust-list synchronization between processes, or process-
  shared futexes.
- No full `SA_SIGINFO`/`ucontext`, queued RT signals, or cancellation ABI
  guarantees.
- Kernel does not allocate musl TCB/`struct pthread`; userspace must prepare
  a thread's TLS/TCB and pass it with `CLONE_SETTLS`.
- Dynamic TLS and dynamic ELF loading remain future work.
- Runtime verification of FP/SIMD switching, robust mutex owner-death, and
  pthread primitives in QEMU/hardware has not been performed in this build
  environment.

The ABI is still a private proshivkaOS ABI. Stage 8 makes it more suitable for
an adapted musl pthread backend, but does not establish upstream musl
compatibility by itself.

## Process support (stage 9, initial implementation)

The x86_64 user runtime now has a small process table (8 slots) and syscall
67 `fork()`. `fork` creates a child with a deep copy of the parent's tracked
user pages and page tables; the child returns zero and the parent receives the
child PID. The child starts with only the calling thread, as required by the
usual fork model. Address spaces are switched together with the saved user
trap frame, FS.base, FPU state, `brk`/`mmap` cursors, signal dispositions and
per-process descriptor table. Open-file descriptions and pipe objects remain
shared across the fork, with reference counts adjusted so file offsets and pipe
endpoints have shared semantics.

`wait4(pid, status, options, rusage)` can reap children by PID or `-1`, writes
an encoded normal-exit status, blocks and is restarted when a child exits, and
supports `WNOHANG`. `getpid`, `getppid`, `kill` and `tgkill` now use process IDs.
`execve` replaces only the calling process image, discards its sibling threads,
resets caught signal dispositions, preserves ignored dispositions and
FD_CLOEXEC behavior, and no longer resets unrelated process threads.

This is a first process layer, not a complete Unix process model. Fork uses
full page copying rather than copy-on-write and is constrained by a fixed
8,192-page (32 MiB) x86_64 VM frame pool and the per-address-space page limit.
The implementation is uniprocessor and has a fixed process table. There is no
`vfork`, `posix_spawn`, process groups/sessions, credentials, `setpgid`,
`setsid`, `waitid`, stopped/continued child reporting, rusage accounting,
shared-memory mapping, or COW. `wait4` supports only `WNOHANG`; process-wide
poll waiter bookkeeping and some device/console state are not yet fully
isolated between processes. Runtime fork/exec/wait stress testing under QEMU
or hardware remains required.

## Stage 10 — VM expansion (x86_64)

Implemented in the current preparation branch:

- Reference-counted physical pages and copy-on-write cloning for private writable
  mappings during `fork`. Parent and child PTEs are made read-only; a user write
  page fault resolves the COW mapping by either restoring write permission when
  the page has become exclusive or allocating/copying a private frame.
- `MAP_SHARED | MAP_ANONYMOUS` mappings retain the same frames across `fork`.
  This is fork-inherited shared memory, not a general named/shared-object facility.
- `MAP_PRIVATE` file-backed mappings are populated from readable RamFS file
  descriptors. They are private copies and are not written back to the file.
- `mremap` is available through syscall 68 for in-place growth and shrinkage.
  It preserves the first page's protection; growth is allowed only when the
  adjacent virtual range is free. It does not relocate mappings even when
  `MREMAP_MAYMOVE` is supplied.
- `mmap` accepts `PROT_READ`, `PROT_WRITE`, and `PROT_EXEC` combinations other
  than `PROT_NONE`; supported flags are `MAP_PRIVATE`, `MAP_SHARED`,
  `MAP_ANONYMOUS`, and a non-overwriting `MAP_FIXED` placement.

Known limitations:

- File-backed `MAP_SHARED` and writeback are not implemented.
- `MAP_FIXED` does not replace existing mappings; the requested range must be free.
- No lazy demand paging, swap, page cache, huge pages, `mremap` relocation,
  `MAP_GROWSDOWN`, `MAP_STACK`, `MAP_NORESERVE`, or userfault handling.
- The VM remains bounded by the fixed early page pool and per-address-space
  mapping metadata limits. COW has build-time validation but still needs runtime
  stress tests under QEMU, especially fork/write/exit races.


## Stage 11 — POSIX signal expansion (x86_64)

Added syscalls 69–73: `rt_sigpending`, `rt_sigsuspend`, `sigaltstack`,
`rt_sigqueueinfo`, and `rt_tgsigqueueinfo`. `SA_SIGINFO` now passes a POS-specific
128-byte `siginfo` and `pos_ucontext` containing the saved register context.
`rt_sigreturn` applies edited GPR/RIP/RSP/RFLAGS and signal-mask fields, while
retaining validation of user RIP/RSP and sanitization of RFLAGS/MXCSR.

Alternate signal stacks are per-thread, support enable/disable and
`SA_ONSTACK`, and enforce a 2048-byte minimum. `sigsuspend` installs a
temporary mask until a caught signal is delivered; `sigpending` reports
blocked pending signals. `SA_NODEFER`, `SA_RESETHAND`, and limited `SA_RESTART`
semantics are implemented. Standard signals coalesce; real-time signals 34–64
are queued FIFO per thread (32 queue entries per thread). `SIGSTOP` and the
default stop signals suspend all threads in the process; `SIGCONT` resumes
them.

This remains a POS-specific signal ABI, not a Linux/glibc signal ABI. The
`pos_ucontext` layout must be mapped by the future musl backend. Pending RT
signals are per-thread rather than process-wide; process groups, sessions,
`SA_NOCLDWAIT`, `SA_NOCLDSTOP`, `sigwaitinfo`, `sigtimedwait`, timer signals,
complete job-control child notifications and credential-based permission
checks remain future work. Signal delivery is performed at kernel/user return
boundaries, and runtime delivery tests require QEMU or hardware.

## Stage 12 — initial musl architecture adaptation layer (x86_64)

Added `ports/musl/` as an overlay for a dedicated `proshivkaOS` musl
architecture port. The raw syscall backend uses `int $0x80`, POS syscall
numbers, and the six-register POS argument convention. It returns raw negative
errno values for musl's normal `__syscall_ret` conversion. A compile-only
probe validates the 0–6 argument entry points and the ABI declaration sizes.

This is not yet a complete musl source port: upstream musl sources were not
present in the project archive and could not be fetched in the build
environment. The overlay therefore does not include upstream libc sources or
claim a successful `libc.a` build. It deliberately disables raw syscall
numbers whose Linux argument order or structures are incompatible (including
stat-family, clone, and signal-frame calls) rather than silently routing them
to the wrong kernel operation. Dedicated translation shims, startup objects,
complete pthread/TLS integration, and dynamic linking remain subsequent work.

Validation: `make musl-port-check` compiles the syscall backend with
`-Wall -Wextra -Werror`; this is a host compile test, not a runtime test on
proshivkaOS.

## Stage 15 — initial C++ ABI bootstrap (x86_64)

Added `ports/cxxabi/`, a small static Itanium C++ ABI runtime layer for
programs linked against the musl port. It provides the guard-word operations
for function-local statics, pure/deleted virtual-call fail-stop handlers,
`__dso_handle`, scalar/array allocation and deallocation operators, sized
delete, C++17 aligned allocation, and nothrow allocation. Destructor
registration and process-exit finalization are supplied by musl's existing
`__cxa_atexit`/`__cxa_finalize`.

The `cxxabi-smoke.elf` link test exercises global constructors/destructors,
function-local static initialization, virtual dispatch, and new/delete. It is
statically linked against the proshivkaOS musl archive and checked for missing
symbols. This test does not execute the ELF in the kernel.

This is only the C++ ABI bootstrap, not a C++ standard library. Exception
unwinding, RTTI/dynamic_cast, `thread_local` destructors, `std::thread`, and
standard C++ headers/containers/iostreams are not provided. The current smoke
profile uses `-fno-exceptions -fno-rtti`; throwing allocation failure aborts.
The guard wait is a spin loop and still needs scheduler/futex integration and
multithreaded runtime testing. A matching GCC `libsupc++`/`libstdc++` or LLVM
`libc++abi`/`libc++`, plus libgcc unwinding, is required before attempting
applications with broad STL and exception usage.

## Stage 16 — C++-capable userspace (syscalls 74–82, limits)

The static C++ runtime (`libstdc++` 14.2 + `libsupc++` + `libgcc_eh`) is now
usable from Ring 3. The changes below were validated by compiling an unmodified
`cppfetch` tree (C++23, `<iostream>`, `<format>`, `<expected>`,
`<filesystem>`) against `ports/musl/install-x86_64` and linking it statically
into a 1.6-MiB `ET_EXEC` image that the ELF loader accepts.

### Syscall table policy

`ports/musl/arch/proshivkaos/bits/syscall.h.in` no longer sets `__NR_*` to `-1`
for calls that upstream musl implements through a portable fallback guarded by
`#ifdef SYS_<name>`. With `-1` the fallback is compiled out and the libc call
silently hits an unknown syscall number. Entries are therefore omitted for
`unlink`, `rmdir`, `mkdir`, `symlink`, `pipe`, `lstat`, `rename` and `select`,
so musl uses `unlinkat`, `mkdirat`, `symlinkat`, `pipe2`, `fstatat`,
`renameat` and `pselect6` respectively. `__NR_getdents` now points at syscall
23: the kernel's `dirent64` records have the same layout as x86_64
`struct dirent`, so `readdir()` works.

### New calls

`statfs` (74), `fstatfs` (75), `sysinfo` (76), `readlinkat` (77), `getcwd`
(78), `chdir` (79), `fchdir` (80), `mkdirat` (81) and `renameat` (82). These
give `std::filesystem::space()`, directory iteration, `mkdir`/`rename`/
`unlink`/`rmdir`, relative paths and `sysinfo()` a working kernel side. The
exact layouts and semantics are in [SYSCALL_ABI.md](SYSCALL_ABI.md).

### Limits and environment

- ELF images may now map up to 8 MiB (`ELF64_MAX_IMAGE_BYTES`).
- The x86_64 page-frame pool is 64 MiB (16384 pages), with up to 2048 user
  pages per address space and 256 page-table pages per space.
- The kernel heap grew to 8 MiB; `hal_mem_phys_total()`/`hal_mem_phys_avail()`
  expose the boot memory map for `sysinfo`.
- `elf run` now passes a minimal environment (`PATH`, `HOME`, `USER`,
  `LOGNAME`, `SHELL`, `TERM`, `PWD`).
- `ramfs_init()` seeds `/etc/os-release` and `/etc/passwd` when they are
  missing, so `getpwuid_r()` and distro detection work out of the box.

This is still a POS-specific ABI: `pos_ucontext`, `pos_statfs` and
`pos_sysinfo` are kernel-defined layouts that happen to match musl's x86_64
structures, not Linux's syscall interface.
