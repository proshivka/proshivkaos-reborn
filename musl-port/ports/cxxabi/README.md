# proshivkaOS x86_64 C++ ABI bootstrap

This directory provides a deliberately small Itanium C++ ABI runtime layer
for static x86_64 user programs linked against the proshivkaOS musl port.

## Build and check

From the repository root:

```sh
make cxxabi-build
make cxxabi-check
```

Outputs:

- `ports/cxxabi/build/libproshivkaos_cxxabi.a`
- `ports/cxxabi/build/cxxabi-smoke.elf`

The smoke ELF exercises global constructor/destructor registration through
musl's `__cxa_atexit`/`__cxa_finalize`, function-local static initialization
through the three `__cxa_guard_*` functions, virtual dispatch, and new/delete.
The ELF is statically linked and checked for unresolved symbols; it is not
executed in the kernel by this host-side test.

## Implemented

- Itanium guard ABI: `__cxa_guard_acquire`, `__cxa_guard_release`,
  `__cxa_guard_abort` (atomic guard word; spin while another initializer runs).
- `__cxa_pure_virtual` and `__cxa_deleted_virtual` fail-stop handlers.
- `__dso_handle`; destructor registration/finalization is supplied by musl
  1.2.6's existing `__cxa_atexit` and `__cxa_finalize` implementation.
- Scalar/array `new` and `delete`, sized delete, C++17 aligned allocation,
  and nothrow allocation overloads using musl malloc/free.

## Explicit limitations

This is an ABI bootstrap, **not libstdc++ or libc++**. Exception propagation,
RTTI (`__dynamic_cast`, `type_info` comparison), `std::exception`, `thread_local`
destructors, `std::thread`, and standard C++ headers/containers/iostreams are
not provided. The smoke build intentionally uses `-fno-exceptions -fno-rtti`.
Allocation failure in throwing `new` currently aborts because no exception
runtime is linked. The guard wait is a pause-loop; cross-thread initialization
must not be considered production-ready until it is integrated with futexes
and tested under the kernel scheduler.

Next required layer for applications such as cppfetch: port a matching GCC
`libsupc++`/`libstdc++` (or LLVM libc++/libc++abi), integrate libgcc unwinding,
then implement the missing thread/TLS and OS interfaces those libraries use.

The next runtime layer is available under `ports/gcc-runtime/`:
`make gcc-runtime-build` prepares GCC 14.2 `libsupc++`, `libgcc_eh`, and
`libgcc`, while `make gcc-runtime-check` links an exception/RTTI test ELF.
This still does not provide libstdc++ or thread-local destructors.
