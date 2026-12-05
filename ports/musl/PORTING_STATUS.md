# musl 1.2.6 integration status — filesystem ABI milestone

- Vendored upstream musl 1.2.6 is built as static x86_64 libc.
- The proshivkaOS syscall table is now copied into the upstream architecture
  include path before musl generates `bits/syscall.h`; the standalone port
  table is no longer merely documentation.
- Implemented file syscall mappings: `open`, `openat`, `close`, `read`, `write`,
  `pread64`, `pwrite64`, `readv`, `writev`, `lseek`, `fstat`, `stat`,
  `newfstatat`/`fstatat`, `access`, `getdents64`, `readlink`, `unlinkat`,
  `ftruncate`, `dup`, `dup2`, `fcntl`, `pipe2`, `poll`, and `ppoll`.
- `struct pos_stat` now has the exact 144-byte musl x86_64 `struct stat` layout,
  including field offsets and trailing reserved words. Kernel writes named
  fields, so the reordered ABI remains source-compatible for kernel code.
- Added compile-time ABI checks against the installed musl headers and syscall
  numbers.

## Remaining filesystem gaps

The file ABI is sufficient for basic RamFS-backed single-process file access,
metadata queries, directory enumeration, symlinks, and unlinking. It is not a
complete POSIX filesystem ABI yet:

- Working directory is per-process: `chdir`, `fchdir` and `getcwd` work, and
  relative paths resolve against it.
- `mkdirat`, `renameat` and `readlinkat` are implemented (syscalls 81, 82, 77).
- `statfs`/`fstatfs` (74, 75) report the RamFS volume; `statvfs()` and
  `std::filesystem::space()` work on top of them.
- `sysinfo` (76) reports uptime, physical RAM from the boot memory map, and the
  live process count.
- Still missing: hard links, chmod/chown, umask, truncate-by-path,
  fsync/fdatasync, and metadata timestamps.
- `AT_EMPTY_PATH`, `AT_NO_AUTOMOUNT`, and other Linux `*at` extensions are not
  supported; only `AT_SYMLINK_NOFOLLOW` is accepted by `fstatat`.
- RamFS permission and ownership semantics are simplified; uid/gid are zero,
  timestamps are zero, and write access checks are coarse.
- Directory enumeration returns the kernel's `dirent64` record format.
- No runtime syscall tests have yet been run inside QEMU or on hardware.

The produced static libc and sample ELF are build/link validated only. This
milestone does not imply full POSIX or Linux ABI compatibility.

## C++ ABI bootstrap (stage 15)

`../cxxabi/` contains the first static Itanium ABI runtime layer. It supports
local-static guards, pure/deleted virtual handlers, DSO handle, new/delete,
sized and aligned delete, and nothrow allocation. Musl supplies `__cxa_atexit`
and `__cxa_finalize`. Build/check with `make cxxabi-build` and
`make cxxabi-check` from the repository root.

This does not provide libstdc++/libc++, RTTI, exception unwinding, `std::thread`,
thread-local destructor registration, or standard C++ headers. Use
`-fno-exceptions -fno-rtti` for the current bootstrap profile. The smoke ELF
is statically linked and symbol-checked, not runtime-executed in proshivkaOS.
