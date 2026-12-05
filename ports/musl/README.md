# musl 1.2.6 for proshivkaOS x86_64

This port now vendors the supplied upstream musl 1.2.6 source in `upstream/`
and patches its x86_64 low-level syscall entry for the proshivkaOS kernel ABI.
It is built as the normal x86_64 musl ABI (`x86_64-linux-musl`) with a custom
kernel syscall table and `int $0x80` entry. This avoids changing compiler ABI,
ELF machine type, calling convention, or public libc headers just to select a
custom kernel interface.

## Build

From the repository root:

```sh
make musl-port-check
make musl-build
make musl-hello
```

Or run `./ports/musl/build.sh` directly. The build uses host `gcc`, `ar`, and
`ranlib` to produce x86_64 objects. The static library and installed headers
are placed in `ports/musl/build-x86_64/` and `ports/musl/install-x86_64/`.
The build script accepts `CC`, `JOBS`, `BUILD_DIR`, and `PREFIX` overrides.

`make musl-hello` links `tests/hello.c` against the generated static `libc.a`
and emits `ports/musl/tests/hello-musl.elf`. This validates that the complete
musl source compiles and that a real static ELF can be linked; it does not
execute that ELF inside proshivkaOS.

## Kernel ABI wiring

- Syscall number is passed in RAX; arguments are RDI, RSI, RDX, R10, R8, R9.
- Entry is `int $0x80`, not the Linux x86_64 `syscall` instruction.
- Raw negative kernel errors are returned to musl's normal `__syscall_ret`.
- Cancellation-point assembly uses the same interrupt entry and preserves
  musl's cancellation check/trampoline. Full cancellation semantics still
  depend on the kernel's signal and thread behavior.
- All syscall names unknown to proshivkaOS are explicitly mapped to -1, so
  they fail as ENOSYS instead of accidentally issuing Linux syscall numbers.

## Current ABI coverage and remaining gaps

Basic file syscall mappings are connected to the kernel, and the x86_64
`struct stat` layout matches musl exactly. The syscall table is installed into
musl's actual upstream architecture tree by `build.sh` before `bits/syscall.h`
is generated. See `PORTING_STATUS.md` for implemented calls and filesystem
limitations.

Other major porting work remains:

1. musl signal actions, signal sets, siginfo and ucontext need conversion to
   the private proshivkaOS signal frame ABI; raw signal-action and sigreturn
   numbers remain disabled.
2. `clone` needs a musl-specific trampoline and argument/order translation;
   pthreads must remain considered experimental until this is done.
3. TLS/TCB layout and initial thread setup need validation against musl's
   `pthread_arch.h` and runtime startup.
4. The kernel currently lacks a dynamic loader ABI (`PT_INTERP`, dynamic
   relocations and DTV), so only static executables are in scope.
5. Sockets, process groups, several filesystem operations, timers, and many
   Linux-specific calls remain ENOSYS. The working directory (`getcwd`,
   `chdir`, `fchdir`), `mkdirat`, `renameat`, `readlinkat`, `statfs`/`fstatfs`
   and `sysinfo` are implemented (syscalls 74–82).

The produced `libc.a` should therefore be treated as a build milestone and
static single-threaded bring-up base, not as a claim of full POSIX or Linux
compatibility. Runtime testing requires launching the sample ELF through the
proshivkaOS user-mode ELF loader on QEMU or hardware.
