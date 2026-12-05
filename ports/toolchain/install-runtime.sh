#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MCM="$ROOT/ports/toolchain/musl-cross-make"
TC="$MCM/output"
TARGET=x86_64-linux-musl
CXX="$TC/bin/$TARGET-g++"
SYSROOT="$ROOT/ports/musl/install-x86_64"
[ -x "$CXX" ] || { echo "run make toolchain-build first" >&2; exit 2; }
[ -f "$SYSROOT/lib/libc.a" ] || { echo "run make musl-build first" >&2; exit 2; }
resolve() {
  p=$("$CXX" "-print-file-name=$1")
  [ "$p" != "$1" ] && [ -f "$p" ] || {
    echo "toolchain runtime not found: $1" >&2; exit 1;
  }
  printf '%s\n' "$p"
}
LIBSTDCPP=$(resolve libstdc++.a)
LIBSUPC=$(resolve libsupc++.a)
LIBGCC=$(resolve libgcc.a)
LIBGCC_EH=$(resolve libgcc_eh.a)
INCDIR=$(find "$TC" -type d -path '*/include/c++/14.2.0' -print -quit)
[ -n "$INCDIR" ] || { echo "GCC C++ headers not found" >&2; exit 1; }
mkdir -p "$SYSROOT/usr/lib" "$SYSROOT/usr/include/c++"
cp "$LIBSTDCPP" "$SYSROOT/usr/lib/libstdc++.a"
cp "$LIBSUPC" "$SYSROOT/usr/lib/libsupc++.a"
cp "$LIBGCC" "$SYSROOT/usr/lib/libgcc.a"
cp "$LIBGCC_EH" "$SYSROOT/usr/lib/libgcc_eh.a"
rm -rf "$SYSROOT/usr/include/c++/14.2.0"
cp -R "$INCDIR" "$SYSROOT/usr/include/c++/14.2.0"
mkdir -p "$ROOT/ports/libstdcxx/build-x86_64"
cp "$LIBSTDCPP" "$ROOT/ports/libstdcxx/libstdc++.a"
printf 'Installed GCC 14.2 C++ runtime and headers into %s\n' "$SYSROOT"
printf 'libstdc++: %s\n' "$LIBSTDCPP"
printf 'headers: %s\n' "$INCDIR"
