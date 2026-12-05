# GCC C++ runtime bootstrap for proshivkaOS x86_64

This stage adds the GCC 14.2 x86_64 `libsupc++`, `libgcc_eh`, and `libgcc`
static runtime archives and a small compatibility layer for the static,
single-image proshivkaOS process model.

## Build and checks

```sh
make gcc-runtime-build
make gcc-runtime-check
```

Artifacts are written to `ports/gcc-runtime/build/`:

- `libsupc++.a` — Itanium C++ ABI, exception objects, RTTI, catch matching,
  `__gxx_personality_v0`, and related support.
- `libgcc_eh.a` — DWARF2 unwinder (`_Unwind_*`).
- `libgcc.a` — compiler helper routines.
- `libproshivkaos_gcc_compat.a` — compatibility shims.
- `cxx-exceptions.elf` — static ELF exercising exception propagation,
  cleanup/destructor unwinding, catch matching, and `dynamic_cast`.

The included archives were built by Debian GCC 14.2 for `x86_64-linux-gnu`.
The x86_64 SysV/Itanium C++ binary interfaces are shared with the static
proshivkaOS ELF target, but these are prebuilt bootstrap archives, not a
reproducible source build of GCC for a dedicated `x86_64-proshivkaos` target.
The build script prefers the bundled archives and falls back to the host
compiler's archives if the bundle is absent.

## Compatibility layer

`src/compat.c` provides:

- `_dl_find_object` for one static ELF image, using the linker's
  `__executable_start`, `_end`, and `__GNU_EH_FRAME_HDR` symbols;
- `__isoc23_strtoul` as a compatibility alias to musl `strtoul` for this
  GCC 14.2 distribution build;
- `__libc_single_threaded = 0`, forcing GCC's conservative thread-safe path.

The `_dl_find_object` implementation deliberately does not support DSOs,
`dlopen`, multiple ELF images, or dynamic loading. It requires the linker to
emit `PT_GNU_EH_FRAME` (`--eh-frame-hdr`).

## Scope and limitations

The check proves static link completeness and ELF metadata, not execution in
the proshivkaOS kernel. QEMU/hardware runtime testing is still required.

Not included yet:

- `libstdc++` and the C++ standard library headers;
- `__cxa_thread_atexit_impl` and destruction of `thread_local` objects;
- full `std::thread`/pthread integration;
- dynamic linking, shared objects, and DSO unwinding;
- a source-built GCC/binutils cross toolchain targeting proshivkaOS.

The bundled GCC runtime binaries are accompanied by Debian's GCC copyright
and GCC Runtime Library Exception text in `vendor/COPYING.GCC-RUNTIME`.
See that file for the applicable licensing terms and notices.
