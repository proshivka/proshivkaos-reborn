# Build validation — 2026-12-05 (filesystem ABI)

Validated in the supplied proshivkaOS source tree with musl 1.2.6:

- `make musl-port-check` — passed, including installed-header `struct stat`
  size/offset and syscall-number assertions.
- `make musl-build` — passed; produced static `libc.a` and installed headers.
- Generated `bits/syscall.h` contains the proshivkaOS numbers for `stat`,
  `fstat`, `newfstatat`, `getdents64`, `unlinkat`, and `ftruncate`.
- `make musl-hello` — passed; linked `tests/hello-musl.elf` as static ELF64
  x86-64 ET_EXEC.
- `make ARCH=x86_64 text -j2` — passed.
- `make ARCH=x86_64 user-abi-check user-test-elf` — passed.
- `make test-elf test-mem test-fs test-api test-cc test-pkg` — passed.

The sample ELF was inspected with `readelf` and `objdump`. It was not executed
inside proshivkaOS; QEMU runtime validation is still outstanding.
