# GCC 14.2 cross toolchain for proshivkaOS C++ runtime

The repository supplied by the user, musl-cross-make 0.9.11, is vendored in
`musl-cross-make/`. Its own `hashes/gcc-14.2.0.tar.xz.sha1` and
`patches/gcc-14.2.0/` confirm that GCC 14.2.0 is a supported source version.
The GCC source archive does **not** need to be attached: musl-cross-make
downloads it from the GNU mirror and verifies the recorded SHA-1.

## Configuration

The tracked configuration lives in `ports/toolchain/config.mak`;
`build.sh` copies it to `musl-cross-make/config.mak` before building (that
checkout's upstream `.gitignore` excludes `config.mak`). It selects:

- target: `x86_64-linux-musl`;
- GCC: `14.2.0`;
- binutils: `2.33.1` (version available in this checkout);
- bootstrap musl: `1.2.5` (version available in this checkout);
- C and C++ languages;
- static/multilib-disabled cross toolchain.

This is a conventional Linux/musl compiler toolchain used as a code generator
and source of GCC C++ runtime archives. It is **not** the proshivkaOS target
ABI by itself. In particular, do not boot or execute its Linux/musl test
programs on proshivkaOS and do not replace the custom proshivkaOS libc with
the bootstrap musl 1.2.5.

## Build and deploy

From the project root:

```sh
make toolchain-build
make toolchain-install
make libstdcxx-check
```

`toolchain-build` fetches and verifies GCC and prerequisites automatically.
`toolchain-install` copies the GCC 14.2 C++ headers and static runtime archives
into `ports/musl/install-x86_64/usr/`, while preserving the existing custom
`libc.a`. The toolchain itself stays under
`ports/toolchain/musl-cross-make/output/`.

The C++ runtime is built by upstream musl-cross-make against generic Linux
musl. Its object format and x86_64 SysV C++ ABI match the target architecture,
but individual library facilities may depend on libc functions or Linux
semantics not yet implemented by proshivkaOS. The static smoke link is a
link-time compatibility check only; execution on proshivkaOS/QEMU is a
separate required validation.

## Why GCC source need not be uploaded

The provided musl-cross-make checkout includes the GCC 14.2.0 source hash and
patch series. Its top-level Makefile downloads the archive into `sources/`,
checks the hash, extracts and patches it. This avoids transferring the large
GCC tarball through chat.

## Limitations

- This does not yet create a native `x86_64-proshivkaos` GCC target.
- The generic toolchain's C compiler and linker can emit x86_64 ELF, but its
  default specs/sysroot describe Linux/musl. Always pass the proshivkaOS
  sysroot and use the explicit static link configuration for target programs.
- `std::thread`, locales, filesystem, process, and terminal APIs still depend
  on the actual musl/kernel API surface.
- Runtime tests under the OS are not claimed until QEMU or hardware execution
  is performed.
