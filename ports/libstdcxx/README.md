# libstdc++ 14.2 runtime for proshivkaOS x86_64

The previous bootstrap-only recipe has been replaced with an integration of
the supplied `musl-cross-make-0.9.11` source tree.

## Build

No GCC source archive upload is required. musl-cross-make has the GCC 14.2.0
hash and patch series and downloads/verifies the large GCC archive itself.

```sh
make toolchain-build
make toolchain-install
make libstdcxx-check
```

The build produces a generic `x86_64-linux-musl` compiler and runtime.
`toolchain-install` deploys GCC 14.2 C++ headers plus `libstdc++.a`,
`libsupc++.a`, `libgcc_eh.a`, and `libgcc.a` into the custom proshivkaOS musl
sysroot. The existing proshivkaOS `libc.a` is preserved.

The toolchain's bootstrap musl is 1.2.5 because that is the version available
in the supplied musl-cross-make 0.9.11 hash set. It is not copied into the
proshivkaOS sysroot; the project's separately built musl 1.2.6 remains the
C library.

## Important ABI boundary

`x86_64-linux-musl` is not a native `x86_64-proshivkaos` target. It is used
for x86_64 code generation and for GCC's C++ runtime. The generated static
runtime archives use the x86_64 SysV ABI, but library facilities may call
libc APIs or assume Linux semantics that proshivkaOS has not implemented.
A successful link does not prove that the program runs. Runtime validation
under QEMU/hardware is still required.

## Smoke test

`make libstdcxx-check` compiles the C++17 smoke test against the deployed
headers and static archives, using the proshivkaOS musl sysroot. It checks
that the resulting ELF64 has no unresolved symbols. It does not execute the
ELF.
